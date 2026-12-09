#include "text3d/bevel.hpp"

// Clipper2 のヘッダは MSVC の /W4 で C4702 (到達しないコード) を出す。SYSTEM 指定でも
// 自分の翻訳単位で展開されるコードの警告は止まらないので、include の範囲だけ止める
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4702)
#endif
#include <clipper2/clipper.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
#include <tesselator.h>

#include "clipper_transpose.hpp"

#include "text3d/parallel.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <unordered_map>
#include <utility>

namespace text3d {

namespace {

// 押し出しの側面 (extrude.cpp) と同じ値。段 0 の輪郭を側面と同じ頂点にそろえるため
constexpr float kMinEdgeLength = 1e-5f;
// 段どうしの inset の最小の差 (px)。これより近い段は飛ばす
constexpr float kMinInsetStep = 0.01f;
// Clipper2 の座標の精度 (小数点以下の桁数)。0.001px 単位に丸める
constexpr int kClipperPrecision = 3;
// 内側の段の輪郭で詰める短い辺 (Clipper2 の丸めの数倍)。丸めで 0.001px だけずれた点の組を1つにする
constexpr float kMinRingEdgeLength = 0.0025f;
// 尖った角を伸ばす上限 (ずらす量の何倍まで)。これより鋭い角は平らに切る
constexpr double kMiterLimit = 4.0;
constexpr float kMinTriangleArea = 1e-6f;
// tessellate.cpp と同じ値
constexpr float kCollinearSin = 1.0e-5f;

struct TessDeleter {
    void operator()(TESStesselator* t) const { tessDeleteTess(t); }
};
using TessPtr = std::unique_ptr<TESStesselator, TessDeleter>;

Vec2 normalize2(Vec2 v) {
    const float len = length(v);
    return len > 0.0f ? v * (1.0f / len) : Vec2{};
}

// 辺 a→b の外向き法線 (塗りつぶし領域は進行方向の右 → 外側は左)。extrude.cpp と同じ
Vec2 edge_outward_normal(Vec2 a, Vec2 b) {
    const Vec2 d = b - a;
    const float len = length(d);
    if (len < kMinEdgeLength) return {};
    return Vec2{d.y, -d.x} * (1.0f / len);
}

// 段の輪郭の1頂点の情報
struct RingVertex {
    Vec2 pos;
    std::uint16_t level = 0;
    bool smooth = false;
    Vec2 normal_prev;  // 前の辺 (prev → this) の外向き法線
    Vec2 normal_next;  // 次の辺 (this → next) の外向き法線
    Vec2 normal_avg;
    Vec2 dir_prev;  // この頂点から前の頂点への向き
    Vec2 dir_next;  // この頂点から次の頂点への向き
};

std::uint64_t key_of(Vec2 p) {
    // -0.0 と 0.0 を同じキーにする
    const float x = p.x == 0.0f ? 0.0f : p.x;
    const float y = p.y == 0.0f ? 0.0f : p.y;
    return (static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(x)) << 32) | std::bit_cast<std::uint32_t>(y);
}

using RingMap = std::unordered_map<std::uint64_t, RingVertex>;

void add_ring(RingMap& map, const std::vector<Contour>& ring, std::uint16_t level, float cos_limit) {
    for (const auto& c : ring) {
        const size_t n = c.size();
        for (size_t i = 0; i < n; ++i) {
            const Vec2 prev = c[(i + n - 1) % n];
            const Vec2 cur = c[i];
            const Vec2 next = c[(i + 1) % n];
            RingVertex v;
            v.pos = cur;
            v.level = level;
            v.normal_prev = edge_outward_normal(prev, cur);
            v.normal_next = edge_outward_normal(cur, next);
            v.normal_avg = normalize2(v.normal_prev + v.normal_next);
            v.smooth = dot(v.normal_prev, v.normal_next) >= cos_limit && length(v.normal_avg) > 0.0f;
            v.dir_prev = normalize2(prev - cur);
            v.dir_next = normalize2(next - cur);
            map[key_of(cur)] = v;
        }
    }
}

// 段の輪郭を規約の向き (外側の輪郭が signed_area > 0) にそろえる。
// Clipper2 の出力は外側と穴で向きが逆にそろっているので、全体の符号で判定できる
void orient(std::vector<Contour>& ring) {
    double total = 0.0;
    for (const auto& c : ring) total += signed_area(c);
    if (total < 0.0) {
        for (auto& c : ring) std::reverse(c.begin(), c.end());
    }
}

std::vector<Contour> clean(const std::vector<Contour>& contours, float min_edge) {
    std::vector<Contour> out;
    for (const auto& raw : contours) {
        // tessellate() と同じ整理。段 0 (すでに整理済みの境界輪郭) には何もしない
        Contour c = remove_collinear_points(remove_short_edges(raw, min_edge), kCollinearSin);
        if (c.size() < 3 || std::abs(signed_area(c)) < kMinTriangleArea) continue;
        out.push_back(std::move(c));
    }
    return out;
}

// base: 段 0 の輪郭。transposed なら x と y を入れ替えたもの (横長の形を速く処理するため。clipper_transpose.hpp)
std::vector<Contour> inset_ring(const Clipper2Lib::PathsD& base, bool transposed, float inset) {
    Clipper2Lib::PathsD result =
        Clipper2Lib::InflatePaths(base, -static_cast<double>(inset), Clipper2Lib::JoinType::Miter,
                                  Clipper2Lib::EndType::Polygon, kMiterLimit, kClipperPrecision);
    if (transposed) detail::clipper_transpose(result, true);
    std::vector<Contour> ring;
    ring.reserve(result.size());
    for (const auto& path : result) {
        Contour c;
        c.reserve(path.size());
        for (const auto& p : path) c.push_back({static_cast<float>(p.x), static_cast<float>(p.y)});
        ring.push_back(std::move(c));
    }
    ring = clean(ring, kMinRingEdgeLength);
    orient(ring);
    return ring;
}

// 三角形分割で新しくできた頂点 (本来は出ない) は、最も近い段の頂点の情報を使う
const RingVertex& nearest(const RingMap& map, Vec2 p) {
    const RingVertex* best = nullptr;
    float best_d = std::numeric_limits<float>::max();
    for (const auto& [k, v] : map) {
        const Vec2 d = v.pos - p;
        const float dd = dot(d, d);
        if (dd < best_d) {
            best_d = dd;
            best = &v;
        }
    }
    return *best;
}

// 三角形の頂点 v での外向き法線。角が滑らかなら平均、鋭ければ前後の辺の法線のうち
// 三角形が沿っている側のものを使い、角をくっきり見せる。
// どちらの辺に沿うかは、三角形の上で inset が減る向き (= 斜面が下る外向き) outward_dir で決める。
// 三角形が 1 つの段だけに乗っていて向きが決まらない場合は、重心が伸びている側の辺を使う
Vec2 corner_outward(const RingVertex& v, Vec2 centroid, Vec2 outward_dir) {
    if (v.smooth) return v.normal_avg;
    Vec2 n;
    if (length(outward_dir) > 0.0f) {
        n = dot(v.normal_prev, outward_dir) > dot(v.normal_next, outward_dir) ? v.normal_prev : v.normal_next;
    } else {
        const Vec2 to_c = centroid - v.pos;
        n = dot(v.dir_prev, to_c) > dot(v.dir_next, to_c) ? v.normal_prev : v.normal_next;
    }
    if (length(n) > 0.0f) return n;
    return length(v.normal_avg) > 0.0f ? v.normal_avg : (length(v.normal_prev) > 0.0f ? v.normal_prev : v.normal_next);
}

// 三角形の上で inset を線形に補間したときに、inset が減る向き (単位ベクトル)。決まらなければ 0
Vec2 descent_direction(const Vec2 (&p)[3], const float (&inset)[3]) {
    const Vec2 e1 = p[1] - p[0];
    const Vec2 e2 = p[2] - p[0];
    const float det = cross(e1, e2);
    const float d1 = inset[1] - inset[0];
    const float d2 = inset[2] - inset[0];
    if (std::abs(det) < kMinTriangleArea || (d1 == 0.0f && d2 == 0.0f)) return {};
    const Vec2 grad{(d1 * e2.y - d2 * e1.y) / det, (d2 * e1.x - d1 * e2.x) / det};
    return normalize2(grad * -1.0f);
}

bool add_contours(TESStesselator* tess, const std::vector<Contour>& contours) {
    bool any = false;
    for (const auto& c : contours) {
        if (c.size() < 3) continue;
        static_assert(sizeof(Vec2) == sizeof(TESSreal) * 2, "Vec2 must be two packed floats");
        tessAddContour(tess, 2, c.data(), static_cast<int>(sizeof(Vec2)), static_cast<int>(c.size()));
        any = true;
    }
    return any;
}

// 外側の段 outer と内側の段 inner の間の帯を三角形に分割して shape に足す。
// inner は outer の内側に含まれるので、偶奇規則で「outer の中で inner の外」だけが残る
bool add_band(BevelShape& shape, const std::vector<float>& insets, const std::vector<Contour>& outer,
              std::uint16_t outer_level, const std::vector<Contour>& inner, std::uint16_t inner_level,
              std::uint8_t segment, float cos_limit) {
    RingMap map;
    add_ring(map, outer, outer_level, cos_limit);
    add_ring(map, inner, inner_level, cos_limit);  // 同じ位置なら内側の段を優先 (起きない想定)

    TessPtr tess(tessNewTess(nullptr));
    if (!tess) return false;
    bool any = add_contours(tess.get(), outer);
    any = add_contours(tess.get(), inner) || any;
    if (!any || tessGetStatus(tess.get()) != TESS_STATUS_OK) return false;
    const TESSreal normal[3] = {0.0f, 0.0f, 1.0f};
    if (!tessTesselate(tess.get(), TESS_WINDING_ODD, TESS_POLYGONS, 3, 2, normal)) return false;

    const TESSreal* verts = tessGetVertices(tess.get());
    const TESSindex* elems = tessGetElements(tess.get());
    const int nelems = tessGetElementCount(tess.get());
    for (int i = 0; i < nelems; ++i) {
        const TESSindex* tri = &elems[i * 3];
        if (tri[0] == TESS_UNDEF || tri[1] == TESS_UNDEF || tri[2] == TESS_UNDEF) continue;
        Vec2 p[3];
        for (int k = 0; k < 3; ++k) {
            const size_t idx = static_cast<size_t>(tri[k]) * 2;
            p[k] = {verts[idx], verts[idx + 1]};
        }
        const float area2 = cross(p[1] - p[0], p[2] - p[0]);
        // 面積ゼロの三角形も T字接合を作らないよう残す (tessellate.cpp と同じ)
        // 規約: y 下向き画面で時計回り (2D 外積が正)
        if (area2 < 0.0f) std::swap(p[1], p[2]);
        const Vec2 centroid = (p[0] + p[1] + p[2]) * (1.0f / 3.0f);
        const RingVertex* v[3];
        float inset[3];
        for (int k = 0; k < 3; ++k) {
            const auto it = map.find(key_of(p[k]));
            v[k] = it != map.end() ? &it->second : &nearest(map, p[k]);
            inset[k] = insets[v[k]->level];
        }
        const Vec2 outward_dir = descent_direction(p, inset);
        for (int k = 0; k < 3; ++k) {
            shape.band.push_back({p[k], v[k]->level, corner_outward(*v[k], centroid, outward_dir)});
        }
        shape.band_segment.push_back(segment);
    }
    return true;
}

}  // namespace

namespace {

struct ProfileCorner {
    float inset;
    float rise;
};

// 角のある形の角 (inset は増えていく、端は (0,0) と (1,1))。幅・深さを掛ける前の 0〜1 の値
std::vector<ProfileCorner> faceted_corners(BevelProfile profile, int segments) {
    switch (profile) {
        case BevelProfile::Step: {
            // 段ごとに「急に上がる (幅の 10% で高さの 60%) → ゆるい踏み面 (残り 40%)」。
            // 踏み面を少し傾けて、段ごとに映り込みが変わるようにする (真っ平らだと前面と区別がつかない)
            const int k = std::clamp(segments, 1, kMaxBevelSteps);
            std::vector<ProfileCorner> c{{0.0f, 0.0f}};
            for (int i = 0; i < k; ++i) {
                const float x0 = static_cast<float>(i) / static_cast<float>(k);
                const float x1 = static_cast<float>(i + 1) / static_cast<float>(k);
                c.push_back({x0 + (x1 - x0) * 0.1f, x0 + (x1 - x0) * 0.6f});
                c.push_back({x1, x1});
            }
            return c;
        }
        case BevelProfile::Double:
            return {{0.0f, 0.0f}, {0.3f, 0.7f}, {1.0f, 1.0f}};
        case BevelProfile::Groove:
        default:
            return {{0.0f, 0.0f}, {0.4f, 0.55f}, {0.5f, 0.35f}, {0.6f, 0.65f}, {1.0f, 1.0f}};
    }
}

bool is_faceted(BevelProfile p) {
    return p == BevelProfile::Step || p == BevelProfile::Double || p == BevelProfile::Groove;
}

// 滑らかな形の点 t (0〜1) の位置と接線 (幅・深さを掛けた値)
void smooth_point(BevelProfile profile, float t, float w, float d, float& inset, float& rise, float& di, float& dr) {
    constexpr float kPi = std::numbers::pi_v<float>;
    const float theta = t * kPi * 0.5f;
    switch (profile) {
        case BevelProfile::Round:
            inset = w * (1.0f - std::cos(theta));
            rise = d * std::sin(theta);
            di = w * std::sin(theta);
            dr = d * std::cos(theta);
            return;
        case BevelProfile::Concave:
            inset = w * std::sin(theta);
            rise = d * (1.0f - std::cos(theta));
            di = w * std::cos(theta);
            dr = d * std::sin(theta);
            return;
        case BevelProfile::Ogee:
            // rise = t - sin(2πt)/(2π): 端はゆるく、真ん中が急 (S字)
            inset = w * t;
            rise = d * (t - std::sin(2.0f * kPi * t) / (2.0f * kPi));
            di = w;
            dr = d * (1.0f - std::cos(2.0f * kPi * t));
            return;
        case BevelProfile::Bead: {
            // 平らな面取り + t = 0.25〜0.75 に半円に近い山 (高さは深さの 25%)
            inset = w * t;
            rise = d * t;
            di = w;
            dr = d;
            if (t > 0.25f && t < 0.75f) {
                const float u = (t - 0.25f) / 0.5f;
                rise += d * 0.25f * std::sin(kPi * u);
                dr += d * 0.25f * kPi / 0.5f * std::cos(kPi * u);
            }
            return;
        }
        case BevelProfile::Flat:
        default:
            inset = w * t;
            rise = d * t;
            di = w;
            dr = d;
            return;
    }
}

void set_normal(BevelProfilePoint& pt, float di, float dr) {
    // 断面の接線 (di, dr) に垂直な向き = (外向き dr, 前向き di)。前向きは負にしない (裏返った面は作らない)
    float out = dr;
    float up = std::max(di, 0.0f);
    const float len = std::sqrt(out * out + up * up);
    if (len > 0.0f) {
        pt.normal_out = out / len;
        pt.normal_up = up / len;
    } else {
        pt.normal_out = 0.0f;
        pt.normal_up = 1.0f;
    }
}

}  // namespace

float bevel_quality_curve_tolerance(BevelQuality quality) {
    switch (quality) {
        case BevelQuality::High:
            return 0.1f;
        case BevelQuality::Highest:
            return 0.04f;
        case BevelQuality::Standard:
        case BevelQuality::Count:
            break;
    }
    return 0.25f;
}

int auto_bevel_segments(BevelProfile profile, float width, float depth, BevelQuality quality, int fallback) {
    if (profile == BevelProfile::Flat) return 1;
    if (is_faceted(profile)) return std::clamp(fallback, 1, kMaxBevelSegments);
    // 断面全体の曲がり (度)。丸み・くぼみは 90 度、S字・玉縁は曲がりが 2 回あるので 180 度として数える
    const float turn = profile == BevelProfile::Ogee || profile == BevelProfile::Bead ? 180.0f : 90.0f;
    const float step = quality == BevelQuality::Highest ? 6.0f : quality == BevelQuality::High ? 9.0f : 22.5f;
    int n = static_cast<int>(std::ceil(turn / step - 1e-3f));
    // 断面の長さ (1/4 円の弧の長さの近似) を 1 段の最小の長さで割った数まで
    const float w = std::isfinite(width) ? std::max(width, 0.0f) : 0.0f;
    const float d = std::isfinite(depth) ? std::max(depth, 0.0f) : 0.0f;
    const float arc_len = (w + d) * 0.79f * (turn / 90.0f);
    const int by_length = static_cast<int>(std::floor(arc_len / kMinAutoSegmentLength));
    n = std::min(n, std::max(by_length, profile == BevelProfile::Ogee || profile == BevelProfile::Bead ? 4 : 2));
    return std::clamp(n, 1, kMaxBevelSegments);
}

int bevel_profile_point_count(BevelProfile profile, int segments) {
    if (is_faceted(profile)) return static_cast<int>(faceted_corners(profile, segments).size() - 1) * 2;
    return std::clamp(segments, 1, kMaxBevelSegments) + 1;
}

std::vector<BevelProfilePoint> sample_bevel_profile(BevelProfile profile, int segments, float width, float depth) {
    const float w = std::isfinite(width) ? std::max(width, 0.0f) : 0.0f;
    const float d = std::isfinite(depth) ? std::max(depth, 0.0f) : 0.0f;
    std::vector<BevelProfilePoint> points;

    if (is_faceted(profile)) {
        // 面ごとに両端の 2 点 (同じ法線)。面と面の間は inset で幅の 1% (面の幅の 1/4 まで) の帯
        const std::vector<ProfileCorner> c = faceted_corners(profile, segments);
        const size_t faces = c.size() - 1;
        points.reserve(faces * 2);
        for (size_t f = 0; f < faces; ++f) {
            const ProfileCorner a{c[f].inset * w, c[f].rise * d};
            const ProfileCorner b{c[f + 1].inset * w, c[f + 1].rise * d};
            const float span = b.inset - a.inset;
            const float gap = std::min(w * 0.01f, span * 0.25f);
            const float g0 = f == 0 ? 0.0f : (span > 0.0f ? gap / span : 0.0f);
            const float g1 = f + 1 == faces ? 0.0f : (span > 0.0f ? gap / span : 0.0f);
            BevelProfilePoint p0, p1;
            p0.inset = a.inset + span * g0;
            p0.rise = a.rise + (b.rise - a.rise) * g0;
            p1.inset = b.inset - span * g1;
            p1.rise = b.rise - (b.rise - a.rise) * g1;
            set_normal(p0, span, b.rise - a.rise);
            p1.normal_out = p0.normal_out;
            p1.normal_up = p0.normal_up;
            points.push_back(p0);
            points.push_back(p1);
        }
        points.front().inset = 0.0f;
        points.front().rise = 0.0f;
        points.back().inset = w;
        points.back().rise = d;
        return points;
    }

    const int n = std::clamp(segments, 1, kMaxBevelSegments);
    points.reserve(static_cast<size_t>(n) + 1);
    for (int i = 0; i <= n; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(n);
        BevelProfilePoint pt;
        float di = 0.0f, dr = 0.0f;
        smooth_point(profile, t, w, d, pt.inset, pt.rise, di, dr);
        if (i == 0) pt.inset = 0.0f, pt.rise = 0.0f;
        if (i == n) pt.inset = w, pt.rise = d;
        // 丸み・くぼみは cos(π/2) などの丸め誤差で負にならないようにする (外向きの成分は常に 0 以上の形)
        if (profile == BevelProfile::Round || profile == BevelProfile::Concave || profile == BevelProfile::Flat) {
            dr = std::max(dr, 0.0f);
        }
        set_normal(pt, std::max(di, 0.0f), dr);
        points.push_back(pt);
    }
    return points;
}

BevelShape build_bevel_shape(const FlatShape& shape, const std::vector<float>& insets, float smooth_angle_deg) {
    BevelShape bevel;
    if (shape.empty() || insets.size() < 2 || insets.size() > static_cast<size_t>(kMaxBevelSegments) + 1) return bevel;
    const float last_inset = insets.back();
    if (!std::isfinite(last_inset) || last_inset < kMinInsetStep) return bevel;

    const float cos_limit =
        std::cos(std::clamp(smooth_angle_deg, 0.0f, 180.0f) * std::numbers::pi_v<float> / 180.0f);
    const auto levels = static_cast<std::uint16_t>(insets.size());

    // 段 0 = 元の境界輪郭 (側面と同じ頂点)
    std::vector<Contour> outer = clean(shape.boundaries, kMinEdgeLength);
    if (outer.empty()) return bevel;
    Clipper2Lib::PathsD base;
    base.reserve(outer.size());
    for (const auto& c : outer) {
        Clipper2Lib::PathD path;
        path.reserve(c.size());
        for (const auto& p : c) path.emplace_back(static_cast<double>(p.x), static_cast<double>(p.y));
        base.push_back(std::move(path));
    }
    // 横長なら x と y を入れ替えて渡す (Clipper2 の走査線が横切る辺が減って速い。形は同じ)
    const bool transposed = detail::clipper_wide(base);
    if (transposed) detail::clipper_transpose(base, false);

    // 使う段 (近すぎる段は飛ばす。最後の段との間も空ける)。どの段を使うかは insets だけで決まる
    std::vector<std::uint16_t> used_levels;
    {
        float outer_inset = 0.0f;
        for (std::uint16_t level = 1; level < levels; ++level) {
            const float inset = insets[level];
            if (!std::isfinite(inset)) return {};
            const bool is_last = level + 1 == levels;
            if (!is_last && (inset - outer_inset < kMinInsetStep || last_inset - inset < kMinInsetStep)) continue;
            used_levels.push_back(level);
            outer_inset = inset;
        }
    }
    // 段ごとの輪郭は元の輪郭から直接ずらすので、互いに独立。コアに分けて作る
    const size_t n = used_levels.size();
    std::vector<std::vector<Contour>> rings(n);
    parallel_for(n, [&](size_t i) { rings[i] = inset_ring(base, transposed, insets[used_levels[i]]); });
    // 線が細くて消えた段まで使う (そこで帯は平らな山として閉じている)
    size_t band_count = n;
    for (size_t i = 0; i < n; ++i) {
        if (rings[i].empty()) {
            band_count = i + 1;
            break;
        }
    }
    // 隣り合う段の間の帯も互いに独立。帯ごとに作ってから、外側から順につなぐ (1 つずつ作ったときと同じ並び)
    std::vector<BevelShape> bands(band_count);
    std::vector<char> band_ok(band_count, 0);
    parallel_for(band_count, [&](size_t i) {
        const std::vector<Contour>& outer_ring = i == 0 ? outer : rings[i - 1];
        const std::uint16_t outer_level = i == 0 ? 0 : used_levels[i - 1];
        const auto segment = static_cast<std::uint8_t>(std::min<int>(outer_level, 255));
        band_ok[i] = static_cast<char>(
            add_band(bands[i], insets, outer_ring, outer_level, rings[i], used_levels[i], segment, cos_limit));
    });
    for (size_t i = 0; i < band_count; ++i) {
        if (!band_ok[i]) return {};
        bevel.band.insert(bevel.band.end(), bands[i].band.begin(), bands[i].band.end());
        bevel.band_segment.insert(bevel.band_segment.end(), bands[i].band_segment.begin(), bands[i].band_segment.end());
    }
    // 最後の段まで残っていれば、その輪郭で前面を作る
    if (band_count == n && n > 0 && !rings[n - 1].empty() && used_levels[n - 1] + 1 == levels) {
        Outline o;
        o.contours = rings[n - 1];
        o.fill_rule = FillRule::NonZero;
        bevel.face = tessellate(o);
    }
    if (bevel.band.empty()) return {};
    bevel.levels = levels;
    return bevel;
}

}  // namespace text3d
