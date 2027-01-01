#include "scene3d/path_union.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <unordered_map>

#ifdef _MSC_VER
#pragma warning(push, 0)
#pragma warning(disable : 4702)
#endif
#include <clipper2/clipper.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace scene3d {

namespace {

using text3d::Vec2;
using Clipper2Lib::Path64;
using Clipper2Lib::Paths64;
using Clipper2Lib::Point64;

constexpr double kScale = 4096.0;       // Clipper2 の整数の座標 = px × kScale
constexpr float kFlatten = 0.02f;       // 合わせる計算のための折れ線の細かさ (px)
constexpr double kOnEdge = 2.5;         // 点が辺の上にあるとみなす距離 (整数の座標)
constexpr float kShortRun = 0.01f;      // これより短い切れ端は捨てる (px)

// 3 次ベジェ 1 区間
struct Cubic {
    Vec2 a, b, c, d;
    bool line = false;
    Vec2 at(float t) const {
        const float u = 1.0f - t;
        return a * (u * u * u) + b * (3.0f * u * u * t) + c * (3.0f * u * t * t) + d * (t * t * t);
    }
    Vec2 slope(float t) const {
        const float u = 1.0f - t;
        return (b - a) * (3.0f * u * u) + (c - b) * (6.0f * u * t) + (d - c) * (3.0f * t * t);
    }
    // t0 → t1 の部分 (t0 > t1 なら逆向き)
    Cubic part(float t0, float t1) const {
        if (line) {
            const Vec2 p = a + (d - a) * t0, q = a + (d - a) * t1;
            return {p, p, q, q, true};
        }
        const Vec2 p = at(t0), q = at(t1);
        const float k = (t1 - t0) / 3.0f;
        return {p, p + slope(t0) * k, q - slope(t1) * k, q, false};
    }
};

Cubic segment_of(const PathContour& c, std::size_t i) {
    const PathPoint& p = c.points[i];
    const PathPoint& q = c.points[(i + 1) % c.points.size()];
    const bool line = p.out.x == 0.0f && p.out.y == 0.0f && q.in.x == 0.0f && q.in.y == 0.0f;
    if (line) return {p.p, p.p, q.p, q.p, true};
    return {p.p, p.p + p.out, q.p + q.in, q.p, false};
}

// 折れ線にした点。次の点までの辺は、区間 segment の t0 → t1
struct FlatPoint {
    Point64 p;
    std::size_t segment = 0;
    float t0 = 0.0f, t1 = 1.0f;
};
struct FlatContour {
    std::vector<Cubic> segments;
    std::vector<FlatPoint> points;
};

Point64 snap(Vec2 p) { return {static_cast<double>(p.x) * kScale, static_cast<double>(p.y) * kScale}; }
Vec2 unsnap(const Point64& p) { return {static_cast<float>(static_cast<double>(p.x) / kScale), static_cast<float>(static_cast<double>(p.y) / kScale)}; }

FlatContour flatten(const PathContour& c) {
    FlatContour out;
    for (std::size_t i = 0; i < c.points.size(); ++i) {
        const Cubic s = segment_of(c, i);
        const int n = s.line ? 1 : text3d::cubic_segments(s.a, s.b, s.c, s.d, kFlatten);
        for (int k = 0; k < n; ++k) {
            const float t0 = static_cast<float>(k) / static_cast<float>(n), t1 = static_cast<float>(k + 1) / static_cast<float>(n);
            const Point64 p = snap(s.at(t0));
            if (!out.points.empty() && out.points.back().p == p) {  // 長さの無い辺は、前の点へまとめる
                if (out.points.back().segment == i) {
                    out.points.back().t1 = t1;
                    continue;
                }
                out.points.back() = {p, i, t0, t1};
                continue;
            }
            out.points.push_back({p, i, t0, t1});
        }
        out.segments.push_back(s);
    }
    while (out.points.size() > 1 && out.points.back().p == out.points.front().p) out.points.pop_back();
    return out;
}

// 合わせた輪郭の辺 1 つが、元のどの曲線のどこか
struct Run {
    std::size_t contour = 0, segment = 0;
    float t0 = 0.0f, t1 = 1.0f;
    bool follows(const Run& before) const {
        return contour == before.contour && segment == before.segment && std::abs(t0 - before.t1) < 1e-3f && (t1 > t0) == (before.t1 > before.t0);
    }
};

struct Edge {
    std::size_t contour = 0, point = 0;
};

double cross(double ax, double ay, double bx, double by) { return ax * by - ay * bx; }

// p が辺 a→b のどこか (0〜1)。離れていれば空
std::optional<double> along(const Point64& a, const Point64& b, const Point64& p) {
    const double dx = static_cast<double>(b.x - a.x), dy = static_cast<double>(b.y - a.y);
    const double px = static_cast<double>(p.x - a.x), py = static_cast<double>(p.y - a.y);
    const double len = std::hypot(dx, dy);
    if (len <= 0.0) return std::nullopt;
    if (std::abs(cross(dx, dy, px, py)) > kOnEdge * len) return std::nullopt;
    const double s = (px * dx + py * dy) / (len * len);
    const double slack = kOnEdge / len;
    if (s < -slack || s > 1.0 + slack) return std::nullopt;
    return std::clamp(s, 0.0, 1.0);
}

struct PointHash {
    std::size_t operator()(const Point64& p) const {
        return std::hash<std::int64_t>()(p.x * 73856093 ^ p.y * 19349663);
    }
};

class Tracer {
public:
    explicit Tracer(std::vector<FlatContour> contours) : contours_(std::move(contours)) {
        for (std::size_t c = 0; c < contours_.size(); ++c) {
            for (std::size_t i = 0; i < contours_[c].points.size(); ++i) at_[contours_[c].points[i].p].push_back({c, i});
        }
    }

    const Cubic& curve(const Run& r) const { return contours_[r.contour].segments[r.segment]; }

    // 合わせた輪郭の辺 a→b の元
    std::optional<Run> find(const Point64& a, const Point64& b) const {
        for (const Point64* p : {&a, &b}) {  // 元の点なら、その両隣の辺
            const auto it = at_.find(*p);
            if (it == at_.end()) continue;
            for (const Edge& e : it->second) {
                const std::size_t n = contours_[e.contour].points.size();
                for (const std::size_t i : {e.point, (e.point + n - 1) % n}) {
                    if (const std::optional<Run> r = on({e.contour, i}, a, b)) return r;
                }
            }
        }
        // 両端とも交わった所: 全部の辺から探す (めったに無い)
        for (std::size_t c = 0; c < contours_.size(); ++c) {
            for (std::size_t i = 0; i < contours_[c].points.size(); ++i) {
                if (const std::optional<Run> r = on({c, i}, a, b)) return r;
            }
        }
        return std::nullopt;
    }

private:
    std::optional<Run> on(const Edge& e, const Point64& a, const Point64& b) const {
        const std::vector<FlatPoint>& pts = contours_[e.contour].points;
        const FlatPoint& p = pts[e.point];
        const Point64& q = pts[(e.point + 1) % pts.size()].p;
        const std::optional<double> sa = along(p.p, q, a), sb = along(p.p, q, b);
        if (!sa || !sb || *sa == *sb) return std::nullopt;
        const auto t = [&](double s) { return p.t0 + (p.t1 - p.t0) * static_cast<float>(s); };
        return Run{e.contour, p.segment, t(*sa), t(*sb)};
    }

    std::vector<FlatContour> contours_;
    std::unordered_map<Point64, std::vector<Edge>, PointHash> at_;
};

// 2 本の曲線の交わる所へ、t を寄せる (折れ線どうしの交点は、曲線の上から少しずれている)
void refine(const Cubic& p, float& s, const Cubic& q, float& t) {
    float a = s, b = t;
    for (int i = 0; i < 6; ++i) {
        const Vec2 gap = q.at(b) - p.at(a);
        const Vec2 dp = p.slope(a), dq = q.slope(b);
        const float det = dq.x * dp.y - dp.x * dq.y;
        if (std::abs(det) < 1e-6f * (text3d::length(dp) * text3d::length(dq) + 1e-12f)) return;
        a += (dq.x * gap.y - gap.x * dq.y) / det;
        b += (dp.x * gap.y - dp.y * gap.x) / det;
        if (!(a >= 0.0f && a <= 1.0f && b >= 0.0f && b <= 1.0f)) return;
    }
    const Vec2 from = p.at(s);
    if (text3d::length(p.at(a) - q.at(b)) > 0.01f || text3d::length(p.at(a) - from) > 0.5f) return;
    s = a;
    t = b;
}

bool same_point(Vec2 a, Vec2 b) { return text3d::length(a - b) <= 1e-3f; }

// 線分の区間は、ベジェの形でも at・slope が使えるように、ハンドルを 1/3 に置く
Cubic even(const Cubic& c) {
    if (!c.line) return c;
    return {c.a, c.a + (c.d - c.a) * (1.0f / 3.0f), c.a + (c.d - c.a) * (2.0f / 3.0f), c.d, true};
}

// 合わせた輪郭 1 つを、元の曲線でつなぎ直す。できなければ空
std::optional<PathContour> rebuild(const Path64& out, const Tracer& tracer, const ProfilePath& path) {
    std::vector<Run> runs;
    for (std::size_t i = 0; i < out.size(); ++i) {
        const std::optional<Run> r = tracer.find(out[i], out[(i + 1) % out.size()]);
        if (!r) return std::nullopt;
        if (!runs.empty() && r->follows(runs.back())) runs.back().t1 = r->t1;
        else runs.push_back(*r);
    }
    if (runs.size() > 1 && runs.front().follows(runs.back())) {  // 始めの点は、曲線の途中のことがある
        runs.front().t0 = runs.back().t0;
        runs.pop_back();
    }
    // 区間の端にごく近い所は、端にそろえる
    for (Run& r : runs) {
        for (float* t : {&r.t0, &r.t1}) {
            if (*t < 1e-4f) *t = 0.0f;
            if (*t > 1.0f - 1e-4f) *t = 1.0f;
        }
    }
    std::erase_if(runs, [&](const Run& r) {
        const Cubic c = tracer.curve(r).part(r.t0, r.t1);
        return text3d::length(c.b - c.a) + text3d::length(c.c - c.b) + text3d::length(c.d - c.c) < kShortRun;
    });
    if (runs.size() < 2) return std::nullopt;
    const std::size_t n = runs.size();
    const auto end_index = [&](const Run& r, float t) -> std::optional<std::size_t> {  // 区間の端なら、元の点の番号
        const std::size_t count = path[r.contour].points.size();
        if (t == 0.0f) return r.segment;
        if (t == 1.0f) return (r.segment + 1) % count;
        return std::nullopt;
    };
    PathContour made;
    made.points.resize(n);
    std::vector<Cubic> parts(n);
    for (std::size_t i = 0; i < n; ++i) {
        Run& r = runs[i];
        Run& next = runs[(i + 1) % n];
        const bool joined = r.contour == next.contour && end_index(r, r.t1) && end_index(r, r.t1) == end_index(next, next.t0);
        if (!joined) refine(even(tracer.curve(r)), r.t1, even(tracer.curve(next)), next.t0);
        made.points[(i + 1) % n].smooth = joined && path[r.contour].points[*end_index(r, r.t1)].smooth;
    }
    for (std::size_t i = 0; i < n; ++i) parts[i] = tracer.curve(runs[i]).part(runs[i].t0, runs[i].t1);
    for (std::size_t i = 0; i < n; ++i) {
        const Cubic& before = parts[(i + n - 1) % n];
        const Cubic& after = parts[i];
        PathPoint& p = made.points[i];
        p.p = same_point(before.d, after.a) ? after.a : (before.d + after.a) * 0.5f;
        p.in = before.line ? Vec2{} : before.c - before.d;
        p.out = after.line ? Vec2{} : after.b - after.a;
    }
    return made;
}

PathContour straight(const Path64& out) {
    PathContour c;
    for (const Point64& p : out) c.points.push_back({unsnap(p), {}, {}, false});
    return c;
}

double area_px(const Paths64& paths) { return std::abs(Clipper2Lib::Area(paths)) / (kScale * kScale); }

Paths64 fill(const Paths64& paths, Clipper2Lib::FillRule rule) {
    Clipper2Lib::Clipper64 clipper;
    clipper.PreserveCollinear(true);
    clipper.AddSubject(paths);
    Paths64 out;
    clipper.Execute(Clipper2Lib::ClipType::Union, rule, out);
    return out;
}

// 囲む箱 (ハンドルまで含めるので、曲線は必ず中にある)
struct Box {
    Vec2 lo{std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    Vec2 hi{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};
    void add(Vec2 p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
};

// 箱が重なる (触れる) 輪郭どうしを 1 組にする。組の番号 = その組の始めの輪郭の番号。
// 長い文字列では字が離れているので、組ごとに合わせれば、全部を一度に合わせるよりずっと軽い
std::vector<std::size_t> overlap_groups(const ProfilePath& path) {
    std::vector<Box> box(path.size());
    for (std::size_t i = 0; i < path.size(); ++i) {
        for (const PathPoint& p : path[i].points) {
            box[i].add(p.p);
            box[i].add(p.p + p.in);
            box[i].add(p.p + p.out);
        }
    }
    std::vector<std::size_t> group(path.size()), order(path.size());
    for (std::size_t i = 0; i < path.size(); ++i) group[i] = order[i] = i;
    const auto root = [&](std::size_t i) {
        while (group[i] != i) i = group[i] = group[group[i]];
        return i;
    };
    // 左の端の順に見て、まだ右の端が残っている箱とだけ比べる
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return box[a].lo.x < box[b].lo.x; });
    std::vector<std::size_t> open;
    for (const std::size_t i : order) {
        std::erase_if(open, [&](std::size_t k) { return !(box[k].hi.x >= box[i].lo.x); });
        for (const std::size_t k : open) {
            if (!(box[k].hi.y >= box[i].lo.y && box[i].hi.y >= box[k].lo.y)) continue;
            const std::size_t a = root(i), b = root(k);
            group[std::max(a, b)] = std::min(a, b);
        }
        open.push_back(i);
    }
    for (std::size_t i = 0; i < path.size(); ++i) group[i] = root(i);
    return group;
}

// 1 組を合わせる
ProfilePath merge_group(const ProfilePath& path) {
    std::vector<FlatContour> flat;
    Paths64 in;
    flat.reserve(path.size());
    for (const PathContour& c : path) {
        flat.push_back(c.points.size() >= 2 ? flatten(c) : FlatContour{});
        Path64 p;
        for (const FlatPoint& q : flat.back().points) p.push_back(q.p);
        if (p.size() >= 3) in.push_back(std::move(p));
    }
    const Paths64 merged = fill(in, Clipper2Lib::FillRule::NonZero);
    const double area = area_px(merged);
    // 重なりが無ければ (偶奇で塗っても同じ広さなら)、元の輪郭のまま
    if (std::abs(area - area_px(fill(in, Clipper2Lib::FillRule::EvenOdd))) <= 0.05 + area * 1e-6) return path;
    const Tracer tracer(std::move(flat));
    ProfilePath out;
    for (const Path64& p : merged) {
        if (p.size() < 3 || std::abs(Clipper2Lib::Area(p)) / (kScale * kScale) < 1e-3) continue;
        std::optional<PathContour> c = rebuild(p, tracer, path);
        if (c) {  // つなぎ違いが無いか、広さで確かめる
            Path64 check;
            for (const FlatPoint& q : flatten(*c).points) check.push_back(q.p);
            const double want = std::abs(Clipper2Lib::Area(p)), got = std::abs(Clipper2Lib::Area(check));
            const double tolerance = std::max(want * 1e-3, kScale * kScale * (0.05 + 0.02 * Clipper2Lib::Length(p, true) / kScale));
            if (std::abs(want - got) > tolerance) c.reset();
        }
        out.push_back(c ? std::move(*c) : straight(p));
    }
    return out;
}

}  // namespace

ProfilePath merge_path_overlaps(const ProfilePath& path) {
    const std::vector<std::size_t> group = overlap_groups(path);
    std::vector<ProfilePath> parts(path.size());
    for (std::size_t i = 0; i < path.size(); ++i) parts[group[i]].push_back(path[i]);
    ProfilePath out;
    for (ProfilePath& part : parts) {
        if (part.empty()) continue;
        for (PathContour& c : merge_group(part)) out.push_back(std::move(c));
    }
    return out;
}

}  // namespace scene3d
