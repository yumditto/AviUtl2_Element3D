// スイープ (S6-4)。断面を折れ線の「行」にし、レールの折れ線の点ごとに置いた「輪」でつなぐ。
//   断面の閉じた輪郭: Clipper2 で Union (偶奇) → 間引き → 三角形分割 (tessellate) で向きのそろった境界と、ふたの三角形を得る
//   断面の開いた輪郭: 間引いた折れ線 (表と裏)
//   レール: 線ごとに折れ線にし、長さで範囲 (始め〜終わり) を切り出し、ねじるときは細かく分ける
// 輪 × 行を頂点にし、輪と輪の間を四角形 (三角形 2 枚) でつなぐ。頂点は共有する (indices)。
// Clipper2 のヘッダは MSVC の /W4 で C4702 (到達しないコード) を出すので、include の範囲だけ止める (bevel.cpp と同じ)
#ifdef _MSC_VER
#pragma warning(push, 0)
#pragma warning(disable : 4702)
#endif
#include <clipper2/clipper.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include "scene3d/sweep.hpp"

#include "section_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "text3d/math.hpp"
#include "text3d/mesh.hpp"
#include "text3d/tessellate.hpp"

namespace scene3d {

namespace {

using section::add_triangle;
using section::normalized;
using section::Row;
using section::segment_normal;
using section::Strip;
using text3d::Contour;
using text3d::MeshVertex;
using text3d::Vec2;
using text3d::Vec3;

constexpr float kPi = 3.14159265358979f;
constexpr int kClipperPrecision = 3;  // 0.001px (profile.cpp と同じ)
constexpr float kMinRailLength = 1e-3f;

float sane_tolerance(float t) { return std::isfinite(t) ? std::clamp(t, 0.01f, 10.0f) : 0.1f; }
float finite_or(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

Clipper2Lib::PathD to_path(const Contour& c) {
    Clipper2Lib::PathD p;
    p.reserve(c.size());
    for (const Vec2& v : c) p.emplace_back(v.x, v.y);
    return p;
}

Contour from_path(const Clipper2Lib::PathD& p) {
    Contour c;
    c.reserve(p.size());
    for (const Clipper2Lib::PointD& q : p) c.push_back({static_cast<float>(q.x), static_cast<float>(q.y)});
    return c;
}

// 開いた断面の表の向き: 法線が原点から外を向く方 (長さの重み)。外とも言えなければ上 (-y = 手前) を向く方
void orient_open(Strip& s) {
    float radial = 0.0f, up = 0.0f, total = 0.0f;
    for (std::size_t i = 0; i + 1 < s.points.size(); ++i) {
        const Vec2 a = s.points[i], b = s.points[i + 1];
        const float l = text3d::length(b - a);
        const Vec2 n = segment_normal(a, b);
        radial += text3d::dot(n, normalized((a + b) * 0.5f)) * l;
        up -= n.y * l;
        total += l;
    }
    const float score = std::abs(radial) > total * 0.05f ? radial : up;
    if (score < 0.0f) std::reverse(s.points.begin(), s.points.end());
}

// 2D の回転
Vec2 rotate(Vec2 v, float c, float s) { return {v.x * c - v.y * s, v.x * s + v.y * c}; }

// レールの上の点 1 つ (長さ s の所)。tin / tout: 入る・出る区間の向き (端は片方だけ)
struct RailSample {
    Vec2 p;
    float s = 0.0f;
    Vec2 tin, tout;
    bool has_in = false, has_out = false;
    // 巻く半径を変えたとき (M2-16) だけ使う
    float z = 0.0f;    // 奥行き
    float len = 0.0f;  // レールの始めからの 3D の長さ
    float slope_in = 0.0f, slope_out = 0.0f;  // 入る・出る区間の傾き (平面の長さあたりの奥行き)
    float rate_in = 1.0f, rate_out = 1.0f;    // 同じく、s 1px あたりの 3D の長さ
    float roll = 0.0f;    // 向きが変わることで断面が回る割合 (rad / s 1px)
    bool corner = false;  // レールの角
};

// レールの線 1 本の折れ線と範囲から、点を並べる。wrap: 閉じた輪を一周 (最後の点から最初の点へもつなぐ)
struct RailRun {
    std::vector<RailSample> samples;
    bool wrap = false;
    float length = 0.0f;  // 線の全体の長さ (範囲で切る前。巻き数があれば 1 周の長さ × 巻き数)
    float lap = 0.0f;     // 1 周 (開いた線は全体) の長さ。奥行きはこの長さで depth だけ進む (12/22 螺旋)
    bool coiled = false;  // 巻く半径を変えた (M2-16)。samples の s は縮める前のレールの長さのまま
};

// 奥行きのあるレール: 平面の進む向き t と、平面の長さあたりの奥行き m から、3D の進む向きと up (断面の y の向き)。
// 奥行きは長さに比例するので、どこでも同じ傾き (t, m) / √(1 + m²)。up = (-t m, 1) / √(1 + m²) (進む向きと横に垂直)
Vec3 spiral_forward(Vec2 t, float m) {
    const float k = 1.0f / std::sqrt(1.0f + m * m);
    return {t.x * k, t.y * k, m * k};
}
Vec3 spiral_up(Vec2 t, float m) {
    const float k = 1.0f / std::sqrt(1.0f + m * m);
    return {-t.x * m * k, -t.y * m * k, k};
}

// 輪の中心 (巻く半径を縮める先)。囲む面積の重心。面積がほとんど無い輪 (8 の字など) は外接する四角の中心
Vec2 loop_center(const Contour& pts) {
    Vec2 lo = pts.front(), hi = pts.front();
    double area = 0.0, cx = 0.0, cy = 0.0;
    const Vec2 o = pts.front();
    for (std::size_t i = 0; i < pts.size(); ++i) {
        const Vec2 a = pts[i] - o, b = pts[(i + 1) % pts.size()] - o;
        const double w = static_cast<double>(a.x) * b.y - static_cast<double>(a.y) * b.x;
        area += w;
        cx += w * (static_cast<double>(a.x) + b.x);
        cy += w * (static_cast<double>(a.y) + b.y);
        lo = {std::min(lo.x, pts[i].x), std::min(lo.y, pts[i].y)};
        hi = {std::max(hi.x, pts[i].x), std::max(hi.y, pts[i].y)};
    }
    const double box = static_cast<double>(hi.x - lo.x) * (hi.y - lo.y);
    if (!(std::abs(area) * 0.5 > box * 0.05)) return (lo + hi) * 0.5f;
    return o + Vec2{static_cast<float>(cx / (3.0 * area)), static_cast<float>(cy / (3.0 * area))};
}

bool coil_active(const SweepParams& p) { return p.coil_start != 100.0f || p.coil_end != 100.0f; }
float coil_range(float percent) { return std::clamp(finite_or(percent, 50.0f), kMinSweepCoilRange, 100.0f) * 0.01f; }
float coil_scale(float percent) { return std::clamp(finite_or(percent, 100.0f), 0.0f, kMaxSweepCoil) * 0.01f; }

// 巻く半径を変えたレール (M2-16)。並べ直した折れ線 pts (長さ cum、使うのは total まで) の点を中心 center から縮め、
// 奥行き (s 1px あたり rise) を付けた 3D の折れ線。s は縮める前の長さのまま (範囲・ねじり・奥行きは巻いた角度に合う)
struct CoiledRail {
    Contour pts;
    std::vector<float> s, z, len, roll;
    std::vector<bool> corner;
    std::vector<Vec2> dir;       // 区間の平面の向き
    std::vector<float> slope;    // 区間の傾き (平面の長さあたりの奥行き)
    std::vector<float> rate;     // 区間の s 1px あたりの 3D の長さ
};

// 折れる所 (bisector_cos: 曲がる角の半分の cos) で断面を角の二等分の面に置いたとき、内側が区間へはみ出す長さ (半径 × tan(曲がる角 / 2))。
// 1.5: 触れて面が重ならないように余裕
float corner_reach(float bisector_cos, float section_radius) {
    const float m = std::min(1.0f / std::max(bisector_cos, 1e-6f), kMaxSweepMiter);
    return section_radius * std::sqrt(std::max(m * m - 1.0f, 0.0f)) * 1.5f;
}

CoiledRail coil_rail(const Contour& pts, const std::vector<float>& cum, const std::vector<Vec2>& dir, float total,
                     Vec2 center, float rise, const SweepParams& p, float section_radius, float tol) {
    CoiledRail r;
    const auto factor = [&](float s) { return sweep_coil_factor(p, s / total); };
    const auto push = [&](Vec2 q, float s, bool corner) {
        r.pts.push_back(center + (q - center) * factor(s));
        r.s.push_back(s);
        r.corner.push_back(corner);
    };
    const float cos_limit = std::cos(kSweepSmoothAngle * kPi / 180.0f);
    // 倍率の変わり方が折れる所 (変わり終わる・変わり始める所と、巻き終わり)
    float breaks[3] = {coil_range(p.coil_start_range) * total, (1.0f - coil_range(p.coil_end_range)) * total, total};
    std::sort(std::begin(breaks), std::end(breaks));
    const auto is_corner = [&](std::size_t i) {
        return i > 0 && i < dir.size() && text3d::dot(dir[i - 1], dir[i]) < cos_limit;
    };
    // 角の近くには点を置かない (置くと内側が折り返して面が裏返る)。s は縮める前の長さなので、縮めた分だけ長く取る
    const auto keep_out = [&](std::size_t i) {
        if (!is_corner(i)) return 0.0f;
        const float half = std::sqrt(std::max((1.0f + text3d::dot(dir[i - 1], dir[i])) * 0.5f, 0.0f));
        return corner_reach(half, section_radius) / std::max(factor(cum[i]), 1e-3f);
    };
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        push(pts[i], cum[i], is_corner(i));
        const float l = cum[i + 1] - cum[i];
        const float lo = cum[i] + std::max(keep_out(i), kMinRailLength);
        const float hi = cum[i + 1] - std::max(keep_out(i + 1), kMinRailLength);
        const auto at = [&](float s) { return pts[i] + (pts[i + 1] - pts[i]) * ((s - cum[i]) / l); };
        // まっすぐな区間も縮めると曲がる (中心からの点 × 倍率。どちらも長さに比例 = 2 次の曲線)。弦のずれは
        // 区間の長さ × 倍率の変わり ÷ 4 なので、それが tol 以下になるように分ける
        const auto divide = [&](float s0, float s1) {
            const float bend = (s1 - s0) * std::abs(factor(s1) - factor(s0)) * 0.25f;
            const int k = std::clamp(static_cast<int>(std::ceil(std::sqrt(bend / tol))), 1, 256);
            for (int j = 1; j < k; ++j) {
                const float s = s0 + (s1 - s0) * static_cast<float>(j) / static_cast<float>(k);
                if (s > lo && s < hi) push(at(s), s, false);
            }
        };
        float from = cum[i];
        for (const float b : breaks) {
            if (b <= from + kMinRailLength || b <= lo || b >= hi) continue;
            divide(from, b);
            push(at(b), b, false);
            from = b;
        }
        divide(from, cum[i + 1]);
    }
    push(pts.back(), cum.back(), false);

    const std::size_t n = r.pts.size();
    r.z.resize(n);
    r.len.assign(n, 0.0f);
    r.roll.assign(n, 0.0f);
    r.dir.resize(n - 1);
    r.slope.resize(n - 1);
    r.rate.resize(n - 1);
    for (std::size_t i = 0; i < n; ++i) r.z[i] = rise * r.s[i];
    for (std::size_t i = 0; i + 1 < n; ++i) {
        const Vec2 d = r.pts[i + 1] - r.pts[i];
        const float l = text3d::length(d), dz = r.z[i + 1] - r.z[i];
        const bool flat = l > 1e-6f;  // 中心で真奥へ進む区間は、前の区間の向きのまま
        r.dir[i] = flat ? d * (1.0f / l) : i > 0 ? r.dir[i - 1] : Vec2{1.0f, 0.0f};
        r.slope[i] = std::clamp(dz / std::max(l, 1e-6f), -1e6f, 1e6f);
        const float l3 = std::sqrt(l * l + dz * dz);
        r.rate[i] = l3 / std::max(r.s[i + 1] - r.s[i], 1e-6f);
        r.len[i + 1] = r.len[i] + l3;
    }
    // 向きが変わると、断面の横 (いつも平面の上) と縦の組が進む向きのまわりに回る: 平面で曲がる角 × 傾きの sin
    for (std::size_t i = 1; i + 1 < n; ++i) {
        if (r.corner[i]) continue;
        const Vec2 a = r.dir[i - 1], b = r.dir[i];
        const float turn = std::atan2(a.x * b.y - a.y * b.x, text3d::dot(a, b));
        const float m = (r.slope[i - 1] + r.slope[i]) * 0.5f;
        r.roll[i] = turn * m / std::sqrt(1.0f + m * m) / std::max((r.s[i + 1] - r.s[i - 1]) * 0.5f, 1e-6f);
    }
    if (n > 2) {
        r.roll.front() = r.roll[1];
        r.roll.back() = r.roll[n - 2];
    }
    return r;
}

// section_radius: 断面の原点から一番遠い点 (大きさを含む。ねじりの分け方に使う)。
// unroll: 閉じた輪を laps 周ぶん開いた線に並べ直す (奥行き・巻き数のある螺旋。輪としてはつながない。12/22)。
// 巻く半径 (M2-16) があれば、並べ直した線を縮めて 3D の折れ線にする (depth: 1 周の奥行き、tol: そのときのずれの上限)
bool make_run(Contour pts, bool closed, const SweepParams& p, float twist_rad, float twist_step, float scale_end,
              float section_radius, bool unroll, float laps, float depth, float tol, RailRun& run) {
    if (pts.size() < 2) return false;
    if (closed) {
        if (pts.size() < 3) closed = false;
        else pts.push_back(pts.front());
    }
    float limit = -1.0f;  // 並べ直したときの長さ (1 周の長さ × 巻き数)
    Vec2 center{};
    if (closed && unroll) {
        run.coiled = coil_active(p);
        if (run.coiled) center = loop_center(pts);
        float lap = 0.0f;
        for (std::size_t i = 0; i + 1 < pts.size(); ++i) lap += text3d::length(pts[i + 1] - pts[i]);
        const int k = std::max(static_cast<int>(std::ceil(laps - 1e-4f)), 1);
        const Contour loop = pts;
        for (int j = 1; j < k; ++j) pts.insert(pts.end(), loop.begin() + 1, loop.end());
        closed = false;
        limit = lap * laps;
        run.lap = lap;
    }
    std::size_t nseg = pts.size() - 1;
    std::vector<float> cum(pts.size(), 0.0f);
    std::vector<Vec2> dir(nseg);
    for (std::size_t i = 0; i < nseg; ++i) {
        const Vec2 d = pts[i + 1] - pts[i];
        const float l = text3d::length(d);
        cum[i + 1] = cum[i] + l;
        dir[i] = l > 0.0f ? d * (1.0f / l) : Vec2{1.0f, 0.0f};
    }
    const float total = limit > 0.0f ? std::min(limit, cum.back()) : cum.back();
    if (!(total > kMinRailLength)) return false;
    run.length = total;
    if (!(run.lap > 0.0f)) run.lap = total;
    CoiledRail coil;
    if (run.coiled) {
        coil = coil_rail(pts, cum, dir, total, center, depth / run.lap, p, section_radius, tol);
        pts = coil.pts;
        cum = coil.s;
        dir = coil.dir;
        nseg = pts.size() - 1;
    }
    // 区間 seg の中の長さ s の点に、巻く半径のときの値を入れる (向きは入る区間 in・出る区間 out)
    const auto fill = [&](RailSample& q, std::size_t seg, std::size_t in, std::size_t out) {
        if (!run.coiled) return;
        const float l = cum[seg + 1] - cum[seg];
        const float t = l > 0.0f ? std::clamp((q.s - cum[seg]) / l, 0.0f, 1.0f) : 0.0f;
        const auto mix = [t](float a, float b) { return a + (b - a) * t; };
        q.z = mix(coil.z[seg], coil.z[seg + 1]);
        q.len = mix(coil.len[seg], coil.len[seg + 1]);
        q.roll = mix(coil.roll[seg], coil.roll[seg + 1]);
        q.slope_in = coil.slope[in];
        q.slope_out = coil.slope[out];
        q.rate_in = coil.rate[in];
        q.rate_out = coil.rate[out];
        q.corner = in != out && coil.corner[out];
    };
    const float a = std::clamp(finite_or(p.start, 0.0f), 0.0f, 100.0f) * 0.01f * total;
    const float b = std::clamp(finite_or(p.end, 100.0f), 0.0f, 100.0f) * 0.01f * total;
    if (!(b - a > kMinRailLength)) return false;
    // 閉じた輪を一周作るときは輪のままつなぐ (ねじり・大きさで最初と最後の断面が違うときは、そこで切ってふたをする)
    const float turns = twist_rad / (2.0f * kPi);
    const bool seamless = std::abs(turns - std::round(turns)) < 1e-4f && std::abs(scale_end - 1.0f) < 1e-5f;
    run.wrap = closed && a <= 0.0f && b >= total && seamless;
    std::vector<RailSample>& out = run.samples;
    if (run.wrap) {
        for (std::size_t i = 0; i < nseg; ++i) {
            out.push_back({pts[i], cum[i], dir[(i + nseg - 1) % nseg], dir[i], true, true});
        }
    } else {
        // 始め: a を含む区間
        std::size_t i0 = 0;
        while (i0 + 1 < nseg && cum[i0 + 1] <= a) ++i0;
        const auto at = [&](std::size_t seg, float s) {
            const float l = cum[seg + 1] - cum[seg];
            const float t = l > 0.0f ? std::clamp((s - cum[seg]) / l, 0.0f, 1.0f) : 0.0f;
            return pts[seg] + (pts[seg + 1] - pts[seg]) * t;
        };
        out.push_back({at(i0, a), a, dir[i0], dir[i0], false, true});
        fill(out.back(), i0, i0, i0);
        // 間の点 (範囲の中の折れ線の点)
        std::size_t seg = i0;
        for (std::size_t k = i0 + 1; k < nseg && cum[k] < b; ++k) {
            seg = k;
            if (cum[k] <= a + kMinRailLength * 0.5f) {
                out.back().tout = dir[k];  // 始めが折れ線の点の上
                if (run.coiled) {
                    out.back().slope_out = coil.slope[k];
                    out.back().rate_out = coil.rate[k];
                }
                continue;
            }
            out.push_back({pts[k], cum[k], dir[k - 1], dir[k], true, true});
            fill(out.back(), k, k - 1, k);
        }
        RailSample last{at(seg, b), b, dir[seg], dir[seg], true, false};
        fill(last, seg, seg, seg);
        const float gap = run.coiled ? last.len - out.back().len : text3d::length(last.p - out.back().p);
        if (gap <= kMinRailLength * 0.5f) {
            // 終わりが最後の点と重なる (長さ 0 の区間) ときは、その点を終わりにする
            out.back().has_out = false;
            if (out.size() == 1) return false;
        } else {
            out.push_back(last);
        }
    }
    // ねじるときは、1 区間の回る角度が twist_step (rad) 以下になるように分ける (同じ区間の中なので向きはそのまま)。
    // 折れる点の近く (断面を角の二等分の面に置いたときに内側が区間へはみ出す長さ = 半径 × tan(曲がる角 / 2)) には
    // 点を置かない (置くと内側が折り返して面が裏返る)
    if (twist_rad != 0.0f) {
        const float step_len = total * twist_step / std::abs(twist_rad);
        const auto reach = [&](const RailSample& q) {
            if (!q.has_in || !q.has_out || (q.tin.x == q.tout.x && q.tin.y == q.tout.y)) return 0.0f;
            const float plan = corner_reach(text3d::dot(normalized(q.tin + q.tout), q.tin), section_radius);
            if (!run.coiled) return plan;
            // 巻く半径を変えると傾きも区間ごとに変わるので、3D の曲がる角でも見る。ごく小さい角は丸めの誤差の分だけ空ける
            const Vec3 in = spiral_forward(q.tin, q.slope_in), way = in + spiral_forward(q.tout, q.slope_out);
            const float space = corner_reach(text3d::length(way) > 1e-3f ? text3d::dot(text3d::normalize(way), in) : 0.0f, section_radius);
            return std::max({plan, space, section_radius * 2e-3f});
        };
        std::vector<RailSample> fine;
        fine.reserve(out.size());
        const std::size_t n = out.size();
        const std::size_t spans = run.wrap ? n : n - 1;
        for (std::size_t i = 0; i < n; ++i) {
            fine.push_back(out[i]);
            if (i >= spans) continue;
            const RailSample& u = out[i];
            const RailSample& v = out[(i + 1) % n];
            const float s1 = run.wrap && i + 1 == n ? total : v.s;
            const float len = s1 - u.s;
            // 巻く半径を変えたときの s は縮める前の長さなので、はみ出す長さを s に直す
            const float shrink = run.coiled ? std::max(text3d::length(v.p - u.p) / std::max(len, 1e-6f), 1e-6f) : 1.0f;
            const float lo = std::min(reach(u) / shrink, len), hi = std::max(len - reach(v) / shrink, 0.0f);
            if (!(hi > lo)) continue;
            const int k = std::min(static_cast<int>(std::ceil((hi - lo) / step_len)), 4096);
            for (int j = 0; j <= k; ++j) {
                const float d = lo + (hi - lo) * static_cast<float>(j) / static_cast<float>(k);
                if (d < kMinRailLength || d > len - kMinRailLength) continue;
                const float t = d / len;
                RailSample m;
                m.p = u.p + (v.p - u.p) * t;
                m.s = u.s + d;
                m.tin = m.tout = u.tout;
                m.has_in = m.has_out = true;
                m.z = u.z + (v.z - u.z) * t;
                m.len = u.len + (v.len - u.len) * t;
                m.roll = u.roll + (v.roll - u.roll) * t;
                m.slope_in = m.slope_out = u.slope_out;
                m.rate_in = m.rate_out = u.rate_out;
                fine.push_back(m);
            }
        }
        out = std::move(fine);
    }
    return out.size() >= 2;
}

// 断面を置く 1 つの輪 (位置の向きと法線の向き)
struct Ring {
    Vec2 p;          // レールの上の点
    Vec2 pos_n;      // 断面の x を置く向き (角では二等分の向き)
    float miter = 1.0f;  // 断面の x の伸ばし (角の二等分の面に置くため)
    Vec2 t;          // 法線の向きに使う進む向き
    Vec2 n;          // 法線の向きに使う断面の x の向き
    float c = 1.0f, s = 0.0f;  // ねじりの回転 (cos, sin)
    float k = 1.0f;  // 大きさ
    float s_len = 0.0f;  // レールの始めからの長さ (px。UV。奥行きがあれば 3D の長さ)
    // 奥行きのあるレール (12/22 螺旋): 奥行き z と、断面の y (下) を置く向き up (進む向きに垂直、平らなら +z)
    bool spiral = false;
    float z = 0.0f;
    Vec3 up{0.0f, 0.0f, 1.0f};
    float slope = 0.0f;    // 法線の向きに使う傾き (平面の長さあたりの奥行き。t と組)
    float stretch = 1.0f;  // レールの長さ s → 3D の長さ
    float roll = 0.0f;     // 断面の組が回る割合 (rad / s。巻く半径を変えたときだけ。M2-16)
};

Vec2 right_of(Vec2 t) { return {-t.y, t.x}; }  // y 下の画面で、進む向きを時計回りに 90 度

Vec3 place(const Ring& r, Vec2 q) {
    const Vec2 qr = rotate(q, r.c, r.s) * r.k;
    const Vec2 xy = r.p + r.pos_n * (qr.x * r.miter);
    if (!r.spiral) return {xy.x, xy.y, qr.y};
    return {xy.x + r.up.x * qr.y, xy.y + r.up.y * qr.y, r.z + r.up.z * qr.y};
}

// first 番目からの三角形の並び順を、法線に合う方へまとめてそろえる。巻く半径を中心まで縮めると、管が中心に重なって
// 折り返す三角形が出る。1 枚ずつ法線に合わせると (add_triangle) そこで辺の向きが食い違い、閉じた立体でなくなる
void orient_together(std::vector<std::uint32_t>& idx, std::size_t first, const std::vector<MeshVertex>& v) {
    double agree = 0.0;
    for (std::size_t i = first; i + 2 < idx.size(); i += 3) {
        const MeshVertex &a = v[idx[i]], &b = v[idx[i + 1]], &c = v[idx[i + 2]];
        agree += text3d::dot(text3d::cross(b.pos - a.pos, c.pos - a.pos), a.normal + b.normal + c.normal);
    }
    if (agree <= 0.0) return;
    for (std::size_t i = first; i + 2 < idx.size(); i += 3) std::swap(idx[i + 1], idx[i + 2]);
}

}  // namespace

float sweep_coil_factor(const SweepParams& p, float u) {
    const float a = std::clamp(u / coil_range(p.coil_start_range), 0.0f, 1.0f);
    const float b = std::clamp((1.0f - u) / coil_range(p.coil_end_range), 0.0f, 1.0f);
    const float start = coil_scale(p.coil_start), end = coil_scale(p.coil_end);
    return (start + (1.0f - start) * a) * (end + (1.0f - end) * b);
}

text3d::TextMesh build_sweep_mesh(const SweepParams& params, float tolerance) {
    using namespace Clipper2Lib;
    text3d::TextMesh mesh;
    const float tol = sane_tolerance(tolerance);
    const float twist_rad = finite_or(params.twist, 0.0f) * kPi / 180.0f;
    const float scale_end = std::clamp(finite_or(params.scale, 100.0f), 0.0f, 10000.0f) * 0.01f;
    const float depth = std::clamp(finite_or(params.depth, 0.0f), -1000000.0f, 1000000.0f);
    const float turns = std::clamp(finite_or(params.turns, 1.0f), 1.0f, kMaxSweepTurns);

    // 断面: 閉じた輪郭 (領域) と開いた輪郭 (線)。円 (M2-7) なら半径の円
    const ProfilePath circle =
        params.section_kind == SweepSectionKind::Circle ? sweep_circle_section(params.radius) : ProfilePath{};
    const ProfilePath& section = params.section_kind == SweepSectionKind::Circle ? circle : params.section;
    std::vector<Strip> strips;
    PathsD closed_in;
    for (const PathContour& c : section) {
        Contour flat = flatten_path_contour(c, tol);
        if (flat.size() < 2) continue;
        if (c.closed) {
            if (flat.size() >= 3) closed_in.push_back(to_path(flat));
            continue;
        }
        const PathD simple = SimplifyPath(to_path(flat), static_cast<double>(tol) * 0.5, false);
        Strip s;
        s.points = simple.size() >= 2 ? from_path(simple) : std::move(flat);
        s.two_sided = true;
        orient_open(s);
        strips.push_back(std::move(s));
    }
    text3d::FlatShape region;
    if (!closed_in.empty()) {
        const PathsD united =
            SimplifyPaths(Union(closed_in, FillRule::EvenOdd, kClipperPrecision), static_cast<double>(tol) * 0.5, true);
        text3d::Outline outline;
        outline.fill_rule = text3d::FillRule::NonZero;
        for (const PathD& p : united) {
            if (p.size() >= 3) outline.contours.push_back(from_path(p));
        }
        if (!outline.contours.empty()) region = text3d::tessellate(outline);
        for (const Contour& b : region.boundaries) {
            if (b.size() < 3) continue;
            Strip s;
            s.points = b;
            s.closed = true;
            strips.push_back(std::move(s));
        }
    }
    if (strips.empty()) return mesh;

    // 断面の行 (ねじり・大きさの法線の傾きに使う)
    struct StripRows {
        std::vector<Row> rows;
        section::Segments segs;
        bool two_sided = false;
        float radius = 0.0f;  // この輪郭の原点から一番遠い点
        float length = 0.0f;  // 断面の線の長さ (UV: 画像 1 枚の大きさ)
    };
    std::vector<StripRows> sections;
    float radius = 0.0f;  // 断面の原点から一番遠い点
    std::size_t closed_count = 0, dome = 0;  // 閉じた輪郭の数と、最後の閉じた輪郭 (端を丸めるときに使う)
    for (const Strip& s : strips) {
        StripRows sr;
        sr.length = section::strip_rows(s, kSweepSmoothAngle, false, 0.0f, sr.rows, sr.segs);
        if (sr.segs.empty()) continue;
        sr.two_sided = s.two_sided;
        for (const Row& r : sr.rows) sr.radius = std::max(sr.radius, text3d::length(r.p));
        radius = std::max(radius, sr.radius);
        if (s.closed) {
            ++closed_count;
            dome = sections.size();
        }
        sections.push_back(std::move(sr));
    }
    if (sections.empty()) return mesh;
    // 端を丸める: 断面が閉じた輪郭 1 つ (穴なし) のときだけ (M2-7)
    const bool round_ends = params.round_ends && closed_count == 1 && sections[dome].radius > 1e-4f;

    // レールの細かさ: 曲がる所の外側は断面の大きさの分だけ大きくずれるので、細かくする
    // (半径 ρ の曲がりの弦のずれは外側 ρ + R で (1 + R/ρ) 倍。ρ = 10px を目安に)
    const float rail_tol = std::clamp(tol * 10.0f / (10.0f + radius * std::max(1.0f, scale_end)), 0.01f, tol);
    const float cos_limit = std::cos(kSweepSmoothAngle * kPi / 180.0f);
    // ねじりの 1 区間の角度: 四角形を三角形 2 枚に分けたときの面のずれ (ほぼ 半径 × 角度 / 2) がずれの許容を
    // 大きく超えないように。細かすぎると重いので kMinSweepTwistStep〜kSweepTwistStep 度の間
    const float twist_step = std::clamp(2.0f * tol / std::max(radius * std::max(1.0f, scale_end), 1e-3f),
                                        kMinSweepTwistStep * kPi / 180.0f, kSweepTwistStep * kPi / 180.0f);

    text3d::ExtrudedGlyph surface;
    std::vector<MeshVertex>& verts = surface.walls;
    std::vector<std::uint32_t>& idx = surface.indices;
    text3d::ExtrudedGlyph caps;
    MeshVertex base;
    base.letter = text3d::kNoLetter;  // 文字ではない (文字ごとの質感を当てない)

    for (const PathContour& rc : params.rail) {
        // 巻く半径 (M2-16) で広げるときは、その分だけ細かくする
        const bool coiled = rc.closed && coil_active(params);
        const float line_tol =
            coiled ? std::max(rail_tol / std::max({1.0f, coil_scale(params.coil_start), coil_scale(params.coil_end)}), 0.001f) : rail_tol;
        Contour pts = flatten_path_contour(rc, line_tol);
        if (pts.size() >= 2) {
            const PathD simple = SimplifyPath(to_path(pts), static_cast<double>(line_tol) * 0.5, rc.closed);
            if (simple.size() >= 2) pts = from_path(simple);
        }
        RailRun run;
        // 奥行き・巻き数 (12/22 螺旋)・巻く半径。どれも初めの値なら今まで通り (平面のレール)
        const bool spiral = depth != 0.0f || (rc.closed && turns != 1.0f) || coiled;
        if (!make_run(std::move(pts), rc.closed, params, twist_rad, twist_step, scale_end, radius * std::max(1.0f, scale_end),
                      spiral, turns, depth, rail_tol, run)) {
            continue;
        }
        const float dk = (scale_end - 1.0f) / run.length;  // 長さあたりの大きさの変わり
        const float dtheta = twist_rad / run.length;        // 長さあたりの回る角度
        const float slope = spiral ? depth / run.lap : 0.0f;  // 平面の長さあたりの奥行き
        const float stretch = std::sqrt(1.0f + slope * slope);  // 平面の長さ → 3D の長さ

        // 輪: 点ごとに 1 つ (なめらか) か 2 つ (角: 入る側と出る側で法線を分ける)
        std::vector<Ring> rings;
        std::vector<std::uint32_t> ring_in, ring_out;
        for (const RailSample& sm : run.samples) {
            Ring r;
            r.p = sm.p;
            r.s_len = sm.s;
            if (spiral) {
                r.spiral = true;
                r.z = slope * sm.s;
                r.s_len = sm.s * stretch;
                r.slope = slope;
                r.stretch = stretch;
            }
            if (run.coiled) {
                r.z = sm.z;
                r.s_len = sm.len;
                r.roll = sm.roll;
            }
            const float f = sm.s / run.length;
            r.c = std::cos(twist_rad * f);
            r.s = std::sin(twist_rad * f);
            r.k = 1.0f + (scale_end - 1.0f) * f;
            const Vec2 t_in = sm.has_in ? sm.tin : sm.tout;
            const Vec2 t_out = sm.has_out ? sm.tout : sm.tin;
            const float m_in = !run.coiled ? slope : sm.has_in ? sm.slope_in : sm.slope_out;
            const float m_out = !run.coiled ? slope : sm.has_out ? sm.slope_out : sm.slope_in;
            float mb = m_out;  // tb と組の傾き
            Vec2 tb = t_out;  // 端・まっすぐな所はそのままの向き (切り口と同じ位置になるように、計算で丸めない)
            if (t_in.x != t_out.x || t_in.y != t_out.y) {
                tb = normalized(t_in + t_out);
                if (text3d::length(tb) < 0.5f) tb = t_out;  // 折り返し (180 度)
                if (run.coiled) {
                    // 傾きが区間ごとに違うので、3D の進む向きの真ん中を取る
                    const Vec3 mid = spiral_forward(t_in, m_in) + spiral_forward(t_out, m_out);
                    const float l = std::sqrt(mid.x * mid.x + mid.y * mid.y);
                    if (l > 1e-5f) {
                        tb = {mid.x / l, mid.y / l};
                        mb = std::clamp(mid.z / l, -1e6f, 1e6f);
                    }
                }
                r.miter = std::min(1.0f / std::max(text3d::dot(tb, t_in), 1e-6f), kMaxSweepMiter);
            }
            r.pos_n = right_of(tb);
            if (spiral) r.up = spiral_up(tb, mb);
            // 角かどうかは描いたレールで決める (巻く半径を縮めた中心の近くは、なめらかな曲線でも急に曲がる)
            if (run.coiled ? !sm.corner : text3d::dot(t_in, t_out) >= cos_limit) {
                r.t = tb;
                r.n = r.pos_n;
                if (run.coiled) {
                    r.slope = mb;
                    r.stretch = std::max((sm.rate_in + sm.rate_out) * 0.5f, 1e-6f);
                }
                rings.push_back(r);
                ring_in.push_back(static_cast<std::uint32_t>(rings.size() - 1));
                ring_out.push_back(ring_in.back());
            } else {
                r.t = t_in;
                r.n = right_of(t_in);
                if (run.coiled) {
                    r.slope = m_in;
                    r.stretch = std::max(sm.rate_in, 1e-6f);
                }
                rings.push_back(r);
                ring_in.push_back(static_cast<std::uint32_t>(rings.size() - 1));
                r.t = t_out;
                r.n = right_of(t_out);
                if (run.coiled) {
                    r.slope = m_out;
                    r.stretch = std::max(sm.rate_out, 1e-6f);
                }
                rings.push_back(r);
                ring_out.push_back(static_cast<std::uint32_t>(rings.size() - 1));
            }
        }
        const std::size_t ns = run.samples.size();
        std::vector<std::pair<std::uint32_t, std::uint32_t>> spans;
        for (std::size_t i = 0; i + 1 < ns; ++i) spans.emplace_back(ring_out[i], ring_in[i + 1]);
        if (run.wrap) {
            // 一周して戻る輪: 位置・法線は最初の輪と同じで、UV だけ違う (継ぎ目)
            Ring last = rings[ring_in[0]];
            last.s_len = run.length;
            rings.push_back(last);
            spans.emplace_back(ring_out[ns - 1], static_cast<std::uint32_t>(rings.size() - 1));
        }
        // UV (M1-4): v = 断面の線に沿って 0〜1、u = レールに沿った長さ (画像 1 枚 = 断面の線の長さ = 縦横が同じ)。
        // 始め・終わりを動かしても画像は動かない。閉じたレールは一周がちょうど画像の枚数になるように丸める
        const auto rail_scale = [&](const StripRows& sr) {
            const float tile = std::max(sr.length, 1e-3f);
            return rc.closed && !spiral ? std::max(std::round(run.length / tile), 1.0f) / run.length : 1.0f / tile;
        };

        // まわりの面
        for (const StripRows& sr : sections) {
            const std::size_t nrows = sr.rows.size();
            const float u_scale = rail_scale(sr);
            for (int side = 0; side < (sr.two_sided ? 2 : 1); ++side) {
                const float flip = side == 0 ? 1.0f : -1.0f;
                base.face.group = side == 0 ? text3d::FaceGroup::Front : text3d::FaceGroup::Back;
                const std::size_t first = verts.size();
                for (const Ring& r : rings) {
                    for (const Row& row : sr.rows) {
                        MeshVertex v = base;
                        v.pos = place(r, row.p);
                        // 断面の法線を回して置き、ねじり・大きさの変わりで進む向きへ傾ける
                        const Vec2 n2 = rotate(row.n, r.c, r.s);
                        const Vec2 q = rotate(row.p, r.c, r.s);
                        // 長さあたりの断面の点の動き
                        const Vec2 dq = q * dk + Vec2{-q.y, q.x} * (r.k * (r.spiral ? dtheta + r.roll : dtheta));
                        const float tilt = text3d::dot(n2, dq);
                        if (r.spiral) {
                            // 3D: 横 (r.n, 0)・up・進む向き。傾きは 3D の長さあたりにする
                            const Vec3 f = spiral_forward(r.t, r.slope), u = spiral_up(r.t, r.slope);
                            const float tl = tilt / r.stretch;
                            const Vec3 n3{r.n.x * n2.x + u.x * n2.y - f.x * tl, r.n.y * n2.x + u.y * n2.y - f.y * tl,
                                          u.z * n2.y - f.z * tl};
                            v.normal = text3d::normalize(n3) * flip;
                        } else {
                            const Vec3 n3{r.n.x * n2.x - r.t.x * tilt, r.n.y * n2.x - r.t.y * tilt, n2.y};
                            v.normal = text3d::normalize(n3) * flip;
                        }
                        v.uv = {r.s_len * u_scale, row.v};
                        verts.push_back(v);
                    }
                }
                const auto at = [&](std::uint32_t ring, std::uint32_t row) {
                    return static_cast<std::uint32_t>(first + static_cast<std::size_t>(ring) * nrows + row);
                };
                const std::size_t first_index = idx.size();
                // 終わりの大きさ 0% の尖った先で、点につぶれた三角形は足さない
                const auto add_unless_point = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
                    const auto same = [&](std::uint32_t i, std::uint32_t j) {
                        const Vec3 &p = verts[i].pos, &q = verts[j].pos;
                        return p.x == q.x && p.y == q.y && p.z == q.z;
                    };
                    if (!same(a, b) && !same(b, c) && !same(c, a)) idx.insert(idx.end(), {a, b, c});
                };
                for (const auto& [ra, rb] : sr.segs) {
                    for (const auto& [u, w] : spans) {
                        if (run.coiled) {
                            add_unless_point(at(u, ra), at(w, ra), at(w, rb));
                            add_unless_point(at(u, ra), at(w, rb), at(u, rb));
                            continue;
                        }
                        add_triangle(idx, verts, at(u, ra), at(w, ra), at(w, rb));
                        add_triangle(idx, verts, at(u, ra), at(w, rb), at(u, rb));
                    }
                }
                if (run.coiled) orient_together(idx, first_index, verts);
            }
        }

        // 端を丸める (M2-7): 断面を cos φ に縮めながら、進む向き t へ 半径 × sin φ だけ出す (φ = 0〜90 度)。
        // 円の断面なら半球。法線は (断面の法線 × 半径 × cos φ, t × sin φ × (断面の法線・断面の点)) (面の 2 つの接線に垂直)
        // UV はレールの続き (丸い頭に沿った長さの分だけ先へ)
        const auto add_dome = [&](const Ring& r, Vec2 t, float way) {
            const StripRows& sr = sections[dome];
            const std::size_t nrows = sr.rows.size();
            const float big = sr.radius * r.k;
            if (!(big > 1e-4f)) return;
            const float u_scale = rail_scale(sr);
            const float step = 2.0f * std::acos(std::clamp(1.0f - tol / big, -1.0f, 1.0f));
            const int m = std::clamp(static_cast<int>(std::ceil(0.5f * kPi / std::max(step, 1e-3f))), 3, 64);
            // 進む向き (奥行きがあれば 3D。t は平面の向きで、終わりは +・始めは -)
            const Vec3 t3 = r.spiral ? spiral_forward(t, way * r.slope) : Vec3{t.x, t.y, 0.0f};
            const Vec3 up3 = r.spiral ? spiral_up(r.t, r.slope) : Vec3{0.0f, 0.0f, 1.0f};
            base.face.group = text3d::FaceGroup::Front;
            const std::size_t first = verts.size();
            for (int j = 0; j <= m; ++j) {
                const float phi = 0.5f * kPi * static_cast<float>(j) / static_cast<float>(m);
                // 両端はちょうどの値 (切り口の輪と同じ位置・頭の先が 1 点に集まるように)
                const float c = j == 0 ? 1.0f : j == m ? 0.0f : std::cos(phi);
                const float s = j == 0 ? 0.0f : j == m ? 1.0f : std::sin(phi);
                for (const Row& row : sr.rows) {
                    MeshVertex v = base;
                    v.pos = place(r, row.p * c) + t3 * (big * s);
                    const Vec2 n2 = rotate(row.n, r.c, r.s);
                    const Vec3 side{r.n.x * n2.x + up3.x * n2.y, r.n.y * n2.x + up3.y * n2.y, up3.z * n2.y};
                    const Vec3 n3 = side * (big * c) + t3 * (s * text3d::dot(row.n, row.p) * r.k);
                    v.normal = text3d::length(n3) > 1e-6f ? text3d::normalize(n3) : t3;
                    v.uv = {(r.s_len + way * big * phi) * u_scale, row.v};
                    verts.push_back(v);
                }
            }
            const auto at = [&](int ring, std::uint32_t row) {
                return static_cast<std::uint32_t>(first + static_cast<std::size_t>(ring) * nrows + row);
            };
            for (const auto& [ra, rb] : sr.segs) {
                for (int j = 0; j < m; ++j) {
                    add_triangle(idx, verts, at(j, ra), at(j + 1, ra), at(j + 1, rb));
                    add_triangle(idx, verts, at(j, ra), at(j + 1, rb), at(j, rb));
                }
            }
        };
        if (!run.wrap && round_ends) {
            add_dome(rings.front(), rings.front().t * -1.0f, -1.0f);
            add_dome(rings.back(), rings.back().t, 1.0f);
        }

        // 切り口のふた (閉じた断面で、輪がつながっていないとき。端を丸めるときは無し)
        if (!run.wrap && !region.empty() && !round_ends) {
            const section::CapFrame frame(region.cap_vertices);
            MeshVertex cap = base;
            cap.face.group = text3d::FaceGroup::Side;
            for (int end = 0; end < 2; ++end) {
                const Ring& r = rings[end == 0 ? 0 : rings.size() - 1];  // 端は進む向きに垂直 (角の広げなし)
                const Vec2 t = end == 0 ? r.t * -1.0f : r.t;
                cap.normal = r.spiral ? spiral_forward(t, end == 0 ? -r.slope : r.slope) : Vec3{t.x, t.y, 0.0f};
                for (std::size_t i = 0; i + 2 < region.cap_indices.size(); i += 3) {
                    MeshVertex tv[3] = {cap, cap, cap};
                    for (int k = 0; k < 3; ++k) {
                        const Vec2 p = region.cap_vertices[region.cap_indices[i + static_cast<std::size_t>(k)]];
                        tv[k].pos = place(r, p);
                        tv[k].uv = frame.uv(p, end == 1);
                    }
                    const Vec3 w = text3d::cross(tv[1].pos - tv[0].pos, tv[2].pos - tv[0].pos);
                    if (!(text3d::length(w) > 1e-6f)) continue;
                    if (text3d::dot(w, cap.normal) > 0.0f) std::swap(tv[1], tv[2]);
                    caps.walls.insert(caps.walls.end(), {tv[0], tv[1], tv[2]});
                }
            }
        }
    }
    if (idx.empty() && caps.walls.empty()) return mesh;

    // 外接直方体は三角形の頂点で
    bool any = false;
    Vec3 lo{}, hi{};
    const auto grow = [&](Vec3 p) {
        if (!any) {
            lo = hi = p;
            any = true;
        }
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    };
    for (const std::uint32_t i : idx) grow(verts[i].pos);
    for (const MeshVertex& v : caps.walls) grow(v.pos);
    surface.center = caps.center = (lo + hi) * 0.5f;
    mesh.bounds = {lo, hi};
    mesh.triangle_count = idx.size() / 3 + caps.walls.size() / 3;
    if (!idx.empty()) mesh.glyphs.push_back(std::move(surface));
    if (!caps.walls.empty()) mesh.glyphs.push_back(std::move(caps));
    text3d::stamp_rest_positions(mesh);
    for (text3d::ExtrudedGlyph& g : mesh.glyphs) {
        for (MeshVertex& v : g.walls) v.letter = text3d::kNoLetter;
    }
    return mesh;
}

void append_sweep_key(std::string& key, const SweepParams& p) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "W%.9g|%.9g|%.9g|%.9g|", static_cast<double>(p.start), static_cast<double>(p.end),
                  static_cast<double>(p.twist), static_cast<double>(p.scale));
    key += buf;
    if (p.section_kind == SweepSectionKind::Circle || p.round_ends) {
        // 円・端の丸め (M2-7)。どちらも使わないときは前と同じ鍵 (作り置きを捨てない)
        std::snprintf(buf, sizeof(buf), "C%d|%.9g|%d|", static_cast<int>(p.section_kind), static_cast<double>(p.radius),
                      p.round_ends ? 1 : 0);
        key += buf;
    }
    if (p.depth != 0.0f || p.turns != 1.0f) {
        // 奥行き・巻き数 (12/22 螺旋)。使わないときは前と同じ鍵
        std::snprintf(buf, sizeof(buf), "Z%.9g|%.9g|", static_cast<double>(p.depth), static_cast<double>(p.turns));
        key += buf;
    }
    if (coil_active(p)) {
        // 巻く半径 (M2-16)。使わないときは前と同じ鍵 (範囲だけ変えても形は変わらない)
        std::snprintf(buf, sizeof(buf), "O%.9g|%.9g|%.9g|%.9g|", static_cast<double>(p.coil_start),
                      static_cast<double>(p.coil_end), static_cast<double>(p.coil_start_range),
                      static_cast<double>(p.coil_end_range));
        key += buf;
    }
    const auto add = [&key](const void* data, std::size_t size) { key.append(static_cast<const char*>(data), size); };
    for (const ProfilePath* path : {&p.section, &p.rail}) {
        for (const PathContour& c : *path) {
            const std::uint32_t n = static_cast<std::uint32_t>(c.points.size()) * 2u + (c.closed ? 1u : 0u);
            add(&n, sizeof(n));
            for (const PathPoint& q : c.points) {
                const float v[6] = {q.p.x, q.p.y, q.in.x, q.in.y, q.out.x, q.out.y};
                add(v, sizeof(v));
            }
        }
        key += '|';
    }
}

ProfilePath default_sweep_section() { return sweep_circle_section(24.0f); }

ProfilePath sweep_circle_section(float radius) {
    // 円 (4 点のベジェ。ハンドルの長さ = 半径 × 0.5523)
    const float r = std::isfinite(radius) ? std::clamp(radius, 0.01f, 100000.0f) : 24.0f, h = r * 0.5523f;
    PathContour c;
    c.points = {
        {{0.0f, -r}, {-h, 0.0f}, {h, 0.0f}, true},
        {{r, 0.0f}, {0.0f, -h}, {0.0f, h}, true},
        {{0.0f, r}, {h, 0.0f}, {-h, 0.0f}, true},
        {{-r, 0.0f}, {0.0f, h}, {0.0f, -h}, true},
    };
    return {c};
}

ProfilePath default_sweep_rail() {
    // 左から右へ流れる S 字 (なめらかな 3 点の開いた線)
    PathContour c;
    c.closed = false;
    c.points = {
        {{-300.0f, 80.0f}, {0.0f, 0.0f}, {110.0f, 0.0f}, false},
        {{0.0f, 0.0f}, {-120.0f, -140.0f}, {120.0f, 140.0f}, true},
        {{300.0f, -80.0f}, {-110.0f, 0.0f}, {0.0f, 0.0f}, false},
    };
    return {c};
}

}  // namespace scene3d
