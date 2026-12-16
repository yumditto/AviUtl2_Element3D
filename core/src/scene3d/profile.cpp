// モデリングの 2D の形 (S6-1)。角の丸め・枠は Clipper2 の offset で作る:
//   角の丸め = 内へ r 縮めて外へ r 戻す (出た角が半径 r の円弧になる) → 外へ r 広げて内へ r 戻す (凹んだ角も)
//   枠 = 外の輪郭から、内へ太さだけ縮めた輪郭を引く
// パス (S6-2) は 3 次ベジェを折れ線にして、Clipper2 の Union (偶奇) で向きをそろえる (重なった所は穴、交差も直す)
// Clipper2 のヘッダは MSVC の /W4 で C4702 (到達しないコード) を出すので、include の範囲だけ止める (bevel.cpp と同じ)
#ifdef _MSC_VER
#pragma warning(push, 0)
#pragma warning(disable : 4702)
#endif
#include <clipper2/clipper.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include "scene3d/profile.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace scene3d {

namespace {

using text3d::Contour;
using text3d::Vec2;

constexpr float kPi = 3.14159265358979f;
constexpr int kClipperPrecision = 3;  // 0.001px (border.cpp と同じ)
constexpr float kMinSize = 0.1f;
constexpr float kMaxSize = 100000.0f;

float sane_size(float v, float fallback) {
    if (!std::isfinite(v)) return fallback;
    return std::clamp(std::abs(v), kMinSize, kMaxSize);
}

float sane_nonneg(float v) { return std::isfinite(v) ? std::max(v, 0.0f) : 0.0f; }

// 半径 r の円を tolerance 以内のずれで折れ線にするときの分割数
int circle_segments(float r, float tolerance) {
    const float tol = std::clamp(tolerance, 0.001f, std::max(r, 0.001f));
    const float c = std::clamp(1.0f - tol / std::max(r, 1e-3f), -1.0f, 1.0f);
    const float step = std::acos(c);  // 1 区間の半分の角
    const int n = step > 1e-6f ? static_cast<int>(std::ceil(kPi / step)) : 1024;
    return std::clamp(n, 12, 1024);
}

Contour rectangle(float hw, float hh) { return {{-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}}; }

Contour ellipse(float hw, float hh, float tolerance) {
    const int n = circle_segments(std::max(hw, hh), tolerance);
    Contour c;
    c.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(n);
        c.push_back({hw * std::sin(a), -hh * std::cos(a)});  // 真上から時計回り
    }
    return c;
}

// 多角形 (inner < 0) か星 (inner = 内側の半径の割合)。頂点は外接円 (楕円) の上、最初が真上
Contour polygon(float hw, float hh, int sides, float inner) {
    const bool star = inner >= 0.0f;
    const int n = star ? sides * 2 : sides;
    Contour c;
    c.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(n);
        const float k = star && (i % 2) ? inner : 1.0f;
        c.push_back({hw * k * std::sin(a), -hh * k * std::cos(a)});
    }
    return c;
}

// ハート: 2 つの山と下の先。単位の形 (幅 2 × 高さ 2 程度) の 3 次ベジェを折れ線にし、外接矩形を幅 × 高さに合わせる
Contour heart(float hw, float hh, float tolerance) {
    // (始点, 制御 1, 制御 2, 終点) の並び。上の谷 → 右の山 → 下の先 → 左の山 → 上の谷
    static const Vec2 kPts[] = {
        {0.0f, -0.55f},
        {0.12f, -0.95f}, {0.55f, -1.05f}, {0.82f, -0.88f},
        {1.12f, -0.68f}, {1.05f, -0.15f}, {0.72f, 0.22f},
        {0.45f, 0.52f}, {0.15f, 0.72f}, {0.0f, 1.0f},
        {-0.15f, 0.72f}, {-0.45f, 0.52f}, {-0.72f, 0.22f},
        {-1.05f, -0.15f}, {-1.12f, -0.68f}, {-0.82f, -0.88f},
        {-0.55f, -1.05f}, {-0.12f, -0.95f}, {0.0f, -0.55f},
    };
    constexpr std::size_t kCount = sizeof(kPts) / sizeof(kPts[0]);
    const float s = std::max(hw, hh);  // 分割数を決める大きさ
    Contour c;
    for (std::size_t i = 0; i + 3 < kCount; i += 3) {
        const Vec2 p0 = kPts[i] * s, c1 = kPts[i + 1] * s, c2 = kPts[i + 2] * s, p1 = kPts[i + 3] * s;
        const int n = text3d::cubic_segments(p0, c1, c2, p1, tolerance);
        for (int k = 0; k < n; ++k) {  // 終点は次の区間の始点 (最後は最初の点) なので入れない
            const float t = static_cast<float>(k) / static_cast<float>(n);
            const float u = 1.0f - t;
            c.push_back(p0 * (u * u * u) + c1 * (3.0f * u * u * t) + c2 * (3.0f * u * t * t) + p1 * (t * t * t));
        }
    }
    // 外接矩形を幅 × 高さに合わせ、中心を原点へ
    Vec2 lo{1e30f, 1e30f}, hi{-1e30f, -1e30f};
    for (const Vec2& p : c) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
    const Vec2 mid = (lo + hi) * 0.5f;
    const float sx = 2.0f * hw / std::max(hi.x - lo.x, 1e-6f), sy = 2.0f * hh / std::max(hi.y - lo.y, 1e-6f);
    for (Vec2& p : c) p = {(p.x - mid.x) * sx, (p.y - mid.y) * sy};
    return c;
}

Clipper2Lib::PathsD to_paths(const Contour& c) {
    Clipper2Lib::PathD p;
    p.reserve(c.size());
    for (const Vec2& v : c) p.emplace_back(v.x, v.y);
    return {p};
}

bool finite2(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }
bool is_zero(Vec2 v) { return v.x == 0.0f && v.y == 0.0f; }

// 区間 i の 4 つの制御点 (直線ならハンドルは端の点と同じ)
void segment_controls(const PathContour& c, std::size_t i, Vec2& p0, Vec2& c1, Vec2& c2, Vec2& p1) {
    const std::size_t n = c.points.size();
    const PathPoint& a = c.points[i % n];
    const PathPoint& b = c.points[(i + 1) % n];
    p0 = a.p;
    p1 = b.p;
    if (is_zero(a.out) && is_zero(b.in)) {
        // 直線: 3 等分の点をハンドルにして、t と位置が比例するようにする (点を足す所が見た目どおりになる)
        c1 = p0 + (p1 - p0) * (1.0f / 3.0f);
        c2 = p0 + (p1 - p0) * (2.0f / 3.0f);
        return;
    }
    c1 = a.p + a.out;
    c2 = b.p + b.in;
}

Vec2 cubic_at(Vec2 p0, Vec2 c1, Vec2 c2, Vec2 p1, float t) {
    const float u = 1.0f - t;
    return p0 * (u * u * u) + c1 * (3.0f * u * u * t) + c2 * (3.0f * u * t * t) + p1 * (t * t * t);
}

Vec2 normalized(Vec2 v) {
    const float l = text3d::length(v);
    return l > 1e-12f ? v * (1.0f / l) : Vec2{0.0f, 0.0f};
}

// パス: 折れ線にして Union (偶奇)。向きのそろった輪郭 (外 = 正の面積) になる
Clipper2Lib::PathsD path_region(const ProfilePath& path, float tolerance) {
    using namespace Clipper2Lib;
    const text3d::Outline flat = flatten_profile_path(path, tolerance);
    PathsD in;
    in.reserve(flat.contours.size());
    for (const Contour& c : flat.contours) {
        PathD p;
        p.reserve(c.size());
        for (const Vec2& v : c) p.emplace_back(v.x, v.y);
        in.push_back(std::move(p));
    }
    if (in.empty()) return {};
    // Wang の式の分割数は多めなので (1 区間に 4〜5 点)、ずれの許容の半分で間引く (点の数がそのまま形を作る重さになる)
    return SimplifyPaths(Union(in, FillRule::EvenOdd, kClipperPrecision), static_cast<double>(tolerance) * 0.5, true);
}

}  // namespace

bool profile_uses_sides(ProfileKind kind) { return kind == ProfileKind::Polygon || kind == ProfileKind::Star; }
bool profile_uses_inner(ProfileKind kind) { return kind == ProfileKind::Star; }
bool profile_uses_corner(ProfileKind kind) { return kind != ProfileKind::Ellipse; }
bool profile_uses_size(ProfileKind kind) { return kind != ProfileKind::Path; }

text3d::Outline build_profile_outline(const ProfileParams& params, float tolerance) {
    using namespace Clipper2Lib;
    const float size_hw = sane_size(params.width, 240.0f) * 0.5f;
    const float size_hh = sane_size(params.height, 240.0f) * 0.5f;
    const float tol = std::isfinite(tolerance) ? std::clamp(tolerance, 0.01f, 10.0f) : 0.1f;
    const int sides = std::clamp(params.sides, kMinProfileSides, kMaxProfileSides);
    Contour base;
    PathsD region;
    float hw = 0.0f, hh = 0.0f;  // 角の丸めの上限を決める半分の大きさ
    if (params.kind == ProfileKind::Path) {
        region = path_region(params.path, tol);
        Vec2 lo{1e30f, 1e30f}, hi{-1e30f, -1e30f};
        for (const PathD& p : region) {
            for (const PointD& q : p) {
                lo = {std::min(lo.x, static_cast<float>(q.x)), std::min(lo.y, static_cast<float>(q.y))};
                hi = {std::max(hi.x, static_cast<float>(q.x)), std::max(hi.y, static_cast<float>(q.y))};
            }
        }
        if (region.empty()) return {};  // 面積のある輪郭が無い (点を全部消した・一直線)
        hw = (hi.x - lo.x) * 0.5f;
        hh = (hi.y - lo.y) * 0.5f;
    } else {
        hw = size_hw;
        hh = size_hh;
    }
    switch (params.kind) {
        case ProfileKind::Rectangle: base = rectangle(hw, hh); break;
        case ProfileKind::Ellipse: base = ellipse(hw, hh, tol); break;
        case ProfileKind::Polygon: base = polygon(hw, hh, sides, -1.0f); break;
        case ProfileKind::Path: break;
        case ProfileKind::Star: {
            const float inner = std::isfinite(params.inner) ? std::clamp(params.inner, 1.0f, 100.0f) : 45.0f;
            base = polygon(hw, hh, sides, inner / 100.0f);
            break;
        }
        case ProfileKind::Heart: base = heart(hw, hh, tol); break;
    }
    if (params.kind != ProfileKind::Path) region = to_paths(base);
    const PathsD original = region;  // 丸め・枠で消えたときに使う
    const double arc = static_cast<double>(tol);
    // 角の丸め (半径は形の短い方の半分まで)
    // (ちょうど半分だと内へ縮めたときに消えるので、ほんの少し小さくする)
    const float corner =
        profile_uses_corner(params.kind) ? std::min(sane_nonneg(params.corner), std::min(hw, hh) * 0.999f) : 0.0f;
    if (corner > 0.0f) {
        const double r = static_cast<double>(corner);
        PathsD opened = InflatePaths(region, -r, JoinType::Round, EndType::Polygon, 2.0, kClipperPrecision, arc);
        if (!opened.empty()) {
            opened = InflatePaths(opened, r, JoinType::Round, EndType::Polygon, 2.0, kClipperPrecision, arc);
            PathsD closed = InflatePaths(opened, r, JoinType::Round, EndType::Polygon, 2.0, kClipperPrecision, arc);
            closed = InflatePaths(closed, -r, JoinType::Round, EndType::Polygon, 2.0, kClipperPrecision, arc);
            // offset は折れ線の点ごとに小さな円弧を足すので、曲線 (ハート・楕円) の点が増える。ずれの許容の半分で間引く
            if (!closed.empty()) region = SimplifyPaths(closed, arc * 0.5, true);
        }
    }
    // 枠: 内へ縮めた形を引く (角を丸めていれば内側の角も丸く、そうでなければとがったまま)
    const float frame = sane_nonneg(params.frame);
    if (frame > 0.0f) {
        const PathsD hole = InflatePaths(region, -static_cast<double>(frame), corner > 0.0f ? JoinType::Round : JoinType::Miter,
                                         EndType::Polygon, 8.0, kClipperPrecision, arc);
        if (!hole.empty()) {
            region = Difference(region, SimplifyPaths(hole, arc * 0.5, true), FillRule::NonZero, kClipperPrecision);
        }
    }
    const auto to_outline = [](const PathsD& paths) {
        text3d::Outline out;
        out.fill_rule = text3d::FillRule::NonZero;
        for (const PathD& p : paths) {
            if (p.size() < 3) continue;
            Contour c;
            c.reserve(p.size());
            for (const PointD& q : p) c.push_back({static_cast<float>(q.x), static_cast<float>(q.y)});
            out.contours.push_back(std::move(c));
        }
        return out;
    };
    text3d::Outline out = to_outline(region);
    if (out.contours.empty()) out = to_outline(original);  // 丸め・枠で消えたときは元の形
    return out;
}

text3d::Vec2 profile_half_extent(const text3d::Outline& outline) {
    Vec2 h{0.0f, 0.0f};
    for (const Contour& c : outline.contours) {
        for (const Vec2& p : c) h = {std::max(h.x, std::abs(p.x)), std::max(h.y, std::abs(p.y))};
    }
    return h;
}

void append_profile_key(std::string& key, const ProfileParams& p) {
    char buf[160];
    const bool sized = profile_uses_size(p.kind);
    std::snprintf(buf, sizeof(buf), "P%d|%.9g|%.9g|%d|%.9g|%.9g|%.9g|", static_cast<int>(p.kind),
                  static_cast<double>(sized ? p.width : 0.0f), static_cast<double>(sized ? p.height : 0.0f), profile_uses_sides(p.kind) ? p.sides : 0,
                  static_cast<double>(profile_uses_inner(p.kind) ? p.inner : 0.0f),
                  static_cast<double>(profile_uses_corner(p.kind) ? p.corner : 0.0f), static_cast<double>(p.frame));
    key += buf;
    if (p.kind != ProfileKind::Path) return;
    // パスの点は数が多いので、数をそのままのバイトで足す (smooth は形に関係ないので入れない)
    const auto add = [&key](const void* data, std::size_t size) { key.append(static_cast<const char*>(data), size); };
    for (const PathContour& c : p.path) {
        const std::uint32_t n = static_cast<std::uint32_t>(c.points.size());
        add(&n, sizeof(n));
        for (const PathPoint& q : c.points) {
            const float v[6] = {q.p.x, q.p.y, q.in.x, q.in.y, q.out.x, q.out.y};
            add(v, sizeof(v));
        }
    }
    key += '|';
}

//---------------------------------------------------------------------
// パス (S6-2)
//---------------------------------------------------------------------
ProfilePath default_profile_path() {
    // 盾: 上の 2 つの角 → 右の肩から下の先へ丸く絞る → 左の肩へ
    PathContour c;
    c.points = {
        {{-120.0f, -120.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}, false},
        {{120.0f, -120.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}, false},
        {{120.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 70.0f}, false},
        {{0.0f, 130.0f}, {70.0f, -30.0f}, {-70.0f, -30.0f}, false},
        {{-120.0f, 0.0f}, {0.0f, 70.0f}, {0.0f, 0.0f}, false},
    };
    return {c};
}

Vec2 path_segment_point(const PathContour& c, std::size_t segment, float t) {
    if (c.points.empty()) return {};
    Vec2 p0, c1, c2, p1;
    segment_controls(c, segment, p0, c1, c2, p1);
    return cubic_at(p0, c1, c2, p1, std::clamp(t, 0.0f, 1.0f));
}

std::size_t path_segment_count(const PathContour& c) {
    const std::size_t n = c.points.size();
    if (n < 2) return 0;
    return c.closed ? n : n - 1;
}

Contour flatten_path_contour(const PathContour& c, float tolerance) {
    const float tol = std::isfinite(tolerance) ? std::clamp(tolerance, 0.01f, 10.0f) : 0.1f;
    Contour out;
    const std::size_t segments = path_segment_count(c);
    if (segments == 0) return out;
    const std::size_t n = c.points.size();
    out.push_back(c.points[0].p);
    for (std::size_t i = 0; i < segments; ++i) {
        Vec2 p0, c1, c2, p1;
        segment_controls(c, i, p0, c1, c2, p1);
        if (!finite2(p1)) continue;
        if (!(is_zero(c.points[i].out) && is_zero(c.points[(i + 1) % n].in)) && finite2(c1) && finite2(c2)) {
            const int k = text3d::cubic_segments(p0, c1, c2, p1, tol);
            for (int j = 1; j < k; ++j) out.push_back(cubic_at(p0, c1, c2, p1, static_cast<float>(j) / static_cast<float>(k)));
        }
        out.push_back(p1);
    }
    if (c.closed && out.size() > 1) out.pop_back();  // 最後 = 最初の点
    // 同じ点が続く所 (長さ 0 の区間) を詰める
    out.erase(std::unique(out.begin(), out.end(), [](Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; }), out.end());
    if (c.closed && out.size() > 1 && out.front().x == out.back().x && out.front().y == out.back().y) out.pop_back();
    return out;
}

text3d::Outline flatten_profile_path(const ProfilePath& path, float tolerance) {
    text3d::OutlineBuilder b(std::isfinite(tolerance) ? std::clamp(tolerance, 0.01f, 10.0f) : 0.1f);
    b.set_fill_rule(text3d::FillRule::EvenOdd);
    for (const PathContour& c : path) {
        const std::size_t n = c.points.size();
        if (n < 2) continue;
        b.move_to(c.points[0].p);
        for (std::size_t i = 0; i < n; ++i) {
            Vec2 p0, c1, c2, p1;
            segment_controls(c, i, p0, c1, c2, p1);
            if (!finite2(c1) || !finite2(c2)) continue;
            if (is_zero(c.points[i].out) && is_zero(c.points[(i + 1) % n].in)) b.line_to(p1);
            else b.cubic_to(c1, c2, p1);
        }
        b.close();
    }
    return b.finish();
}

PathHit nearest_path_segment(const ProfilePath& path, Vec2 q) {
    PathHit best;
    constexpr int kSamples = 48;  // 区間ごとに調べる数 (その後、近い所を細かく)
    for (std::size_t ci = 0; ci < path.size(); ++ci) {
        const PathContour& c = path[ci];
        const std::size_t segments = path_segment_count(c);
        for (std::size_t s = 0; s < segments; ++s) {
            Vec2 p0, c1, c2, p1;
            segment_controls(c, s, p0, c1, c2, p1);
            float bt = 0.0f, bd = std::numeric_limits<float>::infinity();
            for (int k = 0; k <= kSamples; ++k) {
                const float t = static_cast<float>(k) / kSamples;
                const float d = text3d::length(cubic_at(p0, c1, c2, p1, t) - q);
                if (d < bd) {
                    bd = d;
                    bt = t;
                }
            }
            // 近い所の前後を半分ずつ狭めて詰める
            float step = 1.0f / kSamples;
            for (int it = 0; it < 12; ++it) {
                step *= 0.5f;
                for (const float t : {bt - step, bt + step}) {
                    if (t < 0.0f || t > 1.0f) continue;
                    const float d = text3d::length(cubic_at(p0, c1, c2, p1, t) - q);
                    if (d < bd) {
                        bd = d;
                        bt = t;
                    }
                }
            }
            if (bd < best.distance) best = {static_cast<int>(ci), static_cast<int>(s), bt, bd};
        }
    }
    return best;
}

std::size_t insert_path_point(PathContour& c, std::size_t segment, float t) {
    const std::size_t n = c.points.size();
    if (n == 0) return 0;
    segment %= n;
    t = std::clamp(t, 0.0f, 1.0f);
    Vec2 p0, c1, c2, p1;
    segment_controls(c, segment, p0, c1, c2, p1);
    PathPoint& a = c.points[segment];
    PathPoint& b = c.points[(segment + 1) % n];
    const bool straight = is_zero(a.out) && is_zero(b.in);
    PathPoint m;
    if (straight) {
        m.p = p0 + (p1 - p0) * t;
    } else {
        // de Casteljau で 2 つの 3 次ベジェに分ける
        const Vec2 q0 = p0 + (c1 - p0) * t, q1 = c1 + (c2 - c1) * t, q2 = c2 + (p1 - c2) * t;
        const Vec2 r0 = q0 + (q1 - q0) * t, r1 = q1 + (q2 - q1) * t;
        const Vec2 s = r0 + (r1 - r0) * t;
        a.out = q0 - p0;
        b.in = q2 - p1;
        m.p = s;
        m.in = r0 - s;
        m.out = r1 - s;
        m.smooth = true;  // 曲線の途中は一直線のハンドル
    }
    const std::size_t at = segment + 1;
    c.points.insert(c.points.begin() + static_cast<std::ptrdiff_t>(at), m);
    return at;
}

void set_path_point_smooth(PathContour& c, std::size_t index, bool smooth) {
    const std::size_t n = c.points.size();
    if (index >= n) return;
    PathPoint& p = c.points[index];
    p.smooth = smooth;
    if (!smooth) {
        p.in = {};
        p.out = {};
        return;
    }
    if (n < 2) return;
    // 開いた輪郭の端: 無い側は自分の位置 (その側のハンドルは長さ 0)
    const bool first = !c.closed && index == 0, last = !c.closed && index + 1 == n;
    const Vec2 prev = first ? p.p : c.points[(index + n - 1) % n].p;
    const Vec2 next = last ? p.p : c.points[(index + 1) % n].p;
    Vec2 dir = normalized(!is_zero(p.out) ? p.out : (!is_zero(p.in) ? p.in * -1.0f : next - prev));
    if (is_zero(dir)) dir = {1.0f, 0.0f};
    // 長さは前後の点までの 1/3 (片方だけあれば、その長さを残す)
    const float li = !is_zero(p.in) ? text3d::length(p.in) : text3d::length(p.p - prev) / 3.0f;
    const float lo = !is_zero(p.out) ? text3d::length(p.out) : text3d::length(next - p.p) / 3.0f;
    p.in = dir * -li;
    p.out = dir * lo;
}

void move_path_handle(PathPoint& p, bool out, Vec2 offset) {
    (out ? p.out : p.in) = offset;
    if (!p.smooth) return;
    Vec2& other = out ? p.in : p.out;
    const Vec2 dir = normalized(offset);
    if (is_zero(dir)) return;
    const float l = text3d::length(other);
    other = dir * -(l > 1e-6f ? l : text3d::length(offset));
}

bool path_bounds(const ProfilePath& path, Vec2& lo, Vec2& hi) {
    const text3d::Outline flat = flatten_profile_path(path, 0.25f);
    lo = {1e30f, 1e30f};
    hi = {-1e30f, -1e30f};
    bool any = false;
    for (const Contour& c : flat.contours) {
        for (const Vec2& p : c) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
            any = true;
        }
    }
    return any;
}

}  // namespace scene3d
