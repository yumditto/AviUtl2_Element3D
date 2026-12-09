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
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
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
// 凹んだ角の円弧を折れ線にするときの最大のずれ (px)
constexpr float kArcTolerance = 0.15f;
// 凹んだ角をこの角度 (度) より大きく曲がるときだけ円弧にする。これより浅い角は角を伸ばしてもほぼ円弧と同じ
constexpr float kRoundCornerDeg = 100.0f;
// 段の輪郭で、内側へずらしたときに角が届く距離の目安 (ずらす量の何倍まで)。外側と内側の角を対応させるのに使う
constexpr float kCornerReach = 16.0f;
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

RingVertex make_ring_vertex(Vec2 prev, Vec2 cur, Vec2 next, std::uint16_t level, float cos_limit) {
    RingVertex v;
    v.pos = cur;
    v.level = level;
    v.normal_prev = edge_outward_normal(prev, cur);
    v.normal_next = edge_outward_normal(cur, next);
    v.normal_avg = normalize2(v.normal_prev + v.normal_next);
    v.smooth = dot(v.normal_prev, v.normal_next) >= cos_limit && length(v.normal_avg) > 0.0f;
    v.dir_prev = normalize2(prev - cur);
    v.dir_next = normalize2(next - cur);
    return v;
}

void add_ring(RingMap& map, const std::vector<Contour>& ring, std::uint16_t level, float cos_limit) {
    for (const auto& c : ring) {
        const size_t n = c.size();
        for (size_t i = 0; i < n; ++i) {
            map[key_of(c[i])] = make_ring_vertex(c[(i + n - 1) % n], c[i], c[(i + 1) % n], level, cos_limit);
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

// 段 0 の輪郭の凹んだ角 (塗りの側から見て内側へ曲がる角) のうち、kRoundCornerDeg より大きく曲がるもの
struct ReflexCorner {
    Vec2 pos;
    Vec2 in_prev, in_next;  // 前後の辺の内向き単位法線
    Vec2 dir_prev, dir_next;  // 前の辺・次の辺の進む向き (単位ベクトル)
    float angle = 0.0f;       // 円弧の角度 (ラジアン)
    int steps = 1;            // 円弧を何本の線にするか (全部の段で同じ角度で分け、段どうしの線が交わらないようにする)
};

// max_inset: 最も内側の段の inset。円弧の分け方はこの半径での許容誤差で決める
std::vector<ReflexCorner> find_reflex_corners(const std::vector<Contour>& contours, float max_inset) {
    const float cos_limit = std::cos(kRoundCornerDeg * std::numbers::pi_v<float> / 180.0f);
    const float arc_step =
        2.0f * std::acos(std::clamp(1.0f - kArcTolerance / std::max(max_inset, kArcTolerance), -1.0f, 1.0f));
    std::vector<ReflexCorner> corners;
    for (const auto& c : contours) {
        const size_t n = c.size();
        for (size_t i = 0; i < n; ++i) {
            const Vec2 prev = c[(i + n - 1) % n];
            const Vec2 cur = c[i];
            const Vec2 next = c[(i + 1) % n];
            const Vec2 d1 = normalize2(cur - prev);
            const Vec2 d2 = normalize2(next - cur);
            // 塗りは進む向きの右。y 下向きで外積が負なら左へ曲がる = 凹んだ角
            if (cross(d1, d2) >= 0.0f || dot(d1, d2) > cos_limit) continue;
            ReflexCorner rc;
            rc.pos = cur;
            rc.in_prev = edge_outward_normal(prev, cur) * -1.0f;
            rc.in_next = edge_outward_normal(cur, next) * -1.0f;
            rc.dir_prev = d1;
            rc.dir_next = d2;
            if (length(rc.in_prev) == 0.0f || length(rc.in_next) == 0.0f) continue;
            rc.angle = std::acos(std::clamp(dot(rc.in_prev, rc.in_next), -1.0f, 1.0f));
            rc.steps = std::clamp(static_cast<int>(std::ceil(rc.angle / std::max(arc_step, 1e-3f))), 1, 64);
            corners.push_back(rc);
        }
    }
    return corners;
}

// Clipper2 が凹んだ角を平らに切った 2 点 (角から inset の所で二等分線に垂直な線と、前後の辺をずらした線の交点)
// を、角を中心とする半径 inset の円弧に置き換える。2 点が見つからない (線が細くて切り取られた) 角はそのまま
// round_reflex_corners で、平らに切った点を段の頂点から探す距離。Clipper2 の丸め (0.001px) より十分大きく、辺の長さより十分小さい
constexpr float kFind = 0.01f;

struct CornerTarget {
    Vec2 pos;
    std::uint32_t corner = 0;
    std::uint32_t which = 0;  // 0 = C1, 1 = C2
};

struct CornerFound {
    float dist2 = kFind * kFind;
    std::uint32_t contour = UINT32_MAX;
    std::uint32_t vertex = 0;
};

void round_reflex_corners(std::vector<Contour>& ring, const std::vector<ReflexCorner>& corners, float inset) {
    if (corners.empty()) return;
    // 角ごとに、Clipper2 が平らに切った 2 点 (C1・C2) の位置を計算し、x の順に並べて段の頂点から探す
    std::vector<CornerTarget> targets;
    targets.reserve(corners.size() * 2);
    for (std::uint32_t i = 0; i < corners.size(); ++i) {
        const ReflexCorner& rc = corners[i];
        const Vec2 foot1 = rc.pos + rc.in_prev * inset;
        const Vec2 foot2 = rc.pos + rc.in_next * inset;
        const Vec2 bis = normalize2(rc.in_prev + rc.in_next);
        const float u1 = dot(rc.dir_prev, bis);
        const float u2 = dot(rc.dir_next, bis);
        if (length(bis) == 0.0f || std::abs(u1) < 1e-4f || std::abs(u2) < 1e-4f) continue;
        const Vec2 q = rc.pos + bis * inset;
        targets.push_back({foot1 + rc.dir_prev * (dot(q - foot1, bis) / u1), i, 0});
        targets.push_back({foot2 + rc.dir_next * (dot(q - foot2, bis) / u2), i, 1});
    }
    if (targets.empty()) return;
    std::sort(targets.begin(), targets.end(), [](const CornerTarget& l, const CornerTarget& r) { return l.pos.x < r.pos.x; });
    std::vector<std::array<CornerFound, 2>> found(corners.size());
    for (std::uint32_t ci = 0; ci < ring.size(); ++ci) {
        for (std::uint32_t vi = 0; vi < ring[ci].size(); ++vi) {
            const Vec2 p = ring[ci][vi];
            auto it = std::lower_bound(targets.begin(), targets.end(), p.x - kFind,
                                       [](const CornerTarget& t, float x) { return t.pos.x < x; });
            for (; it != targets.end() && it->pos.x <= p.x + kFind; ++it) {
                const Vec2 d = it->pos - p;
                CornerFound& f = found[it->corner][it->which];
                if (dot(d, d) <= f.dist2) f = CornerFound{dot(d, d), ci, vi};
            }
        }
    }
    // 置き換え: contour ごとに (C1 の番号 → 円弧の点) を集めてから作り直す
    std::vector<std::unordered_map<std::uint32_t, std::vector<Vec2>>> replace(ring.size());
    for (std::uint32_t i = 0; i < corners.size(); ++i) {
        const ReflexCorner& rc = corners[i];
        const CornerFound& f1 = found[i][0];
        const CornerFound& f2 = found[i][1];
        if (f1.contour == UINT32_MAX || f1.contour != f2.contour) continue;
        const Contour& c = ring[f1.contour];
        const auto n = static_cast<std::uint32_t>(c.size());
        if (n < 4 || (f1.vertex + 1) % n != f2.vertex) continue;
        // 円弧の端 (辺をずらした線の上の足) が、前後の点と C1・C2 の間にあること
        const Vec2 foot1 = rc.pos + rc.in_prev * inset;
        const Vec2 foot2 = rc.pos + rc.in_next * inset;
        const Vec2 before = c[(f1.vertex + n - 1) % n];
        const Vec2 after = c[(f2.vertex + 1) % n];
        if (dot(foot1 - before, rc.dir_prev) <= 0.0f || dot(after - foot2, rc.dir_next) <= 0.0f) continue;
        // in_prev から in_next へ、短い向きに回す (どの段でも同じ角度で分ける)
        const float turn = cross(rc.in_prev, rc.in_next) >= 0.0f ? 1.0f : -1.0f;
        std::vector<Vec2> arc;
        arc.reserve(static_cast<size_t>(rc.steps) + 1);
        for (int k = 0; k <= rc.steps; ++k) {
            const float a = rc.angle * static_cast<float>(k) / static_cast<float>(rc.steps) * turn;
            const float ca = std::cos(a);
            const float sa = std::sin(a);
            const Vec2 dir{rc.in_prev.x * ca - rc.in_prev.y * sa, rc.in_prev.x * sa + rc.in_prev.y * ca};
            arc.push_back(rc.pos + dir * inset);
        }
        replace[f1.contour][f1.vertex] = std::move(arc);
    }
    for (size_t ci = 0; ci < ring.size(); ++ci) {
        if (replace[ci].empty()) continue;
        const Contour& c = ring[ci];
        const auto n = static_cast<std::uint32_t>(c.size());
        // C1 → 円弧、C2 は円弧の終わり (foot2) に置き換わるので飛ばす。C2 が先頭 (番号 0) の場合も扱う
        std::vector<char> drop(n, 0);
        for (const auto& [vi1, arc] : replace[ci]) drop[(vi1 + 1) % n] = 1;
        Contour out;
        out.reserve(n + replace[ci].size() * 8);
        for (std::uint32_t vi = 0; vi < n; ++vi) {
            const auto it = replace[ci].find(vi);
            if (it != replace[ci].end()) {
                out.insert(out.end(), it->second.begin(), it->second.end());
            } else if (!drop[vi]) {
                out.push_back(c[vi]);
            }
        }
        ring[ci] = std::move(out);
    }
}

// base: 段 0 の輪郭。transposed なら x と y を入れ替えたもの (横長の形を速く処理するため。clipper_transpose.hpp)。
// 凹んだ角 (「3」「8」の真ん中のくびれなど) は、角を伸ばさず角の点から一定の距離の円弧でつなぐ
// (Miter だと角の二等分線に沿った長い折り目や平らに切った面ができていた。12/09 ゆむさん報告)。
// 輪郭からの距離が等しい線になり、2D のベベルと同じく幅を上げても破綻しにくい。
// Clipper2 の Round はゆるい凹んだ曲線の点ごとにも 2 点ずつ出して重くなるので、Clipper2 では浅い角は伸ばし、
// 深い角だけ平らに切ってもらい (Miter の上限で Square になる)、切った 2 点をあとから円弧に置き換える
// notch が Sharp なら角はすべて伸ばす (上限なし。以前は上限 4 倍を超えた角を平らに切っていて、くびれに平らな面が
// できていた)。伸びた角は線の反対側まで届くこともあるが、Clipper2 が重なりを取り除く
std::vector<Contour> inset_ring(const Clipper2Lib::PathsD& base, bool transposed, float inset,
                                const std::vector<ReflexCorner>& corners, BevelNotch notch) {
    // Miter の上限 1/cos(角度/2): これより深く曲がる角は Square (平らに切る)
    static const double round_miter_limit =
        1.0 / std::cos(static_cast<double>(kRoundCornerDeg) * std::numbers::pi / 360.0);
    constexpr double kSharpMiterLimit = 1.0e4;
    const double miter_limit = notch == BevelNotch::Sharp ? kSharpMiterLimit : round_miter_limit;
    Clipper2Lib::PathsD result =
        Clipper2Lib::InflatePaths(base, -static_cast<double>(inset), Clipper2Lib::JoinType::Miter,
                                  Clipper2Lib::EndType::Polygon, miter_limit, kClipperPrecision);
    if (transposed) detail::clipper_transpose(result, true);
    std::vector<Contour> ring;
    ring.reserve(result.size());
    for (const auto& path : result) {
        Contour c;
        c.reserve(path.size());
        for (const auto& p : path) c.push_back({static_cast<float>(p.x), static_cast<float>(p.y)});
        ring.push_back(std::move(c));
    }
    orient(ring);  // 円弧に置き換える角を、段 0 と同じ回る向きで探す
    if (notch == BevelNotch::Round) round_reflex_corners(ring, corners, inset);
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

// 輪郭ごとの「順に結んだ組の番号」(stitch_band)。-1 は結んでいない輪郭
struct BandPairs {
    std::vector<int> outer;
    std::vector<int> inner;
};

enum class BandResult { Ok, Failed, Mixed };

// 頂点の位置 → その頂点が乗る輪郭の組の番号。違う組の輪郭が同じ位置を持つなら kSharedPoint
constexpr int kSharedPoint = -2;
void add_pair_ids(std::unordered_map<std::uint64_t, int>& ids, const std::vector<Contour>& ring,
                  const std::vector<int>& pair) {
    for (size_t c = 0; c < ring.size(); ++c) {
        const int id = c < pair.size() ? pair[c] : -1;
        for (const Vec2 p : ring[c]) {
            const auto [it, added] = ids.emplace(key_of(p), id);
            if (!added && it->second != id) it->second = kSharedPoint;
        }
    }
}

// 外側の段 outer と内側の段 inner の間の帯を三角形に分割して shape に足す。
// inner は outer の内側に含まれるので、偶奇規則で「outer の中で inner の外」だけが残る。
// skip があれば、順に結び済みの組 (skip の番号が 0 以上の輪郭) の帯の三角形は足さない。
// 結び済みの組の輪郭と、ほかの輪郭をまたぐ三角形があれば (組の帯が独立していない) Mixed を返す
BandResult add_band(BevelShape& shape, const std::vector<float>& insets, const std::vector<Contour>& outer,
                    std::uint16_t outer_level, const std::vector<Contour>& inner, std::uint16_t inner_level,
                    std::uint8_t segment, float cos_limit, const BandPairs* skip) {
    std::unordered_map<std::uint64_t, int> pair_ids;
    if (skip) {
        add_pair_ids(pair_ids, outer, skip->outer);
        add_pair_ids(pair_ids, inner, skip->inner);
    }
    RingMap map;
    add_ring(map, outer, outer_level, cos_limit);
    add_ring(map, inner, inner_level, cos_limit);  // 同じ位置なら内側の段を優先 (起きない想定)

    TessPtr tess(tessNewTess(nullptr));
    if (!tess) return BandResult::Failed;
    bool any = add_contours(tess.get(), outer);
    any = add_contours(tess.get(), inner) || any;
    if (!any || tessGetStatus(tess.get()) != TESS_STATUS_OK) return BandResult::Failed;
    const TESSreal normal[3] = {0.0f, 0.0f, 1.0f};
    if (!tessTesselate(tess.get(), TESS_WINDING_ODD, TESS_POLYGONS, 3, 2, normal)) return BandResult::Failed;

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
        if (skip) {
            int id[3];
            for (int k = 0; k < 3; ++k) {
                const auto it = pair_ids.find(key_of(p[k]));
                id[k] = it != pair_ids.end() ? it->second : -1;
            }
            if (id[0] >= 0 && id[0] == id[1] && id[0] == id[2]) continue;  // 順に結んだ帯の中
            for (int k = 0; k < 3; ++k) {
                if (id[k] != -1) return BandResult::Mixed;
            }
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
        // 3 頂点とも同じ段なら平らな三角形 (段の輪郭のくびれの中)。外向きは 0 = 前面の向きにする
        const bool flat = v[0]->level == v[1]->level && v[0]->level == v[2]->level;
        for (int k = 0; k < 3; ++k) {
            shape.band.push_back({p[k], v[k]->level, flat ? Vec2{} : corner_outward(*v[k], centroid, outward_dir)});
        }
        shape.band_segment.push_back(segment);
    }
    return BandResult::Ok;
}

// ---- 段どうしを順に結ぶ帯 (stitch_band) ----
//
// libtess2 は帯 (細い環) を走査線の向きで区切って三角形にするので、帯が走査線と平行に近い所では
// 帯に沿って遠く離れた頂点を結ぶ細長い三角形ができる。頂点の法線はその三角形の中で直線的に補間されるので、
// 曲線の上で法線がずれ、映り込みや光沢がジャギジャギに見える (12/09 ゆむさん報告)。
// そこで、外側の段と内側の段の輪郭が 1 対 1 に対応するときは、2 本の輪郭を先頭から順に (ジッパーのように)
// 結ぶ。三角形は常に隣り合う 2 頂点 + 向かいの 1 頂点になり、帯に沿って長く伸びない。
// 角 (法線を平均しない頂点) は、外側と内側で同じ角どうしを必ず結ぶ (角の両側で法線がくっきり分かれる)。
// 対応が取れない帯 (線が細くて輪郭が分かれた・消えたなど) は今までどおり libtess2 で分割する。

struct RingLoop {
    std::vector<RingVertex> v;
    double area = 0.0;
    Vec2 lo, hi;  // 外接矩形
};

RingLoop make_loop(const Contour& c, std::uint16_t level, float cos_limit) {
    RingLoop loop;
    const size_t n = c.size();
    loop.v.reserve(n);
    loop.lo = loop.hi = c.empty() ? Vec2{} : c[0];
    for (size_t i = 0; i < n; ++i) {
        loop.v.push_back(make_ring_vertex(c[(i + n - 1) % n], c[i], c[(i + 1) % n], level, cos_limit));
        loop.lo = {std::min(loop.lo.x, c[i].x), std::min(loop.lo.y, c[i].y)};
        loop.hi = {std::max(loop.hi.x, c[i].x), std::max(loop.hi.y, c[i].y)};
    }
    loop.area = signed_area(c);
    return loop;
}

// 辺 (外向き法線 ref) に沿う三角形での、頂点 v の外向き法線。角では ref に近い側の辺の法線を使う。
// 凹んだ角の内側は円弧でつないだ扇形になるので、ref が角の前後の辺の法線の間にあれば ref をそのまま使う
// (円錐の頂点のように、扇の三角形ごとに向きが回る)
Vec2 outward_along(const RingVertex& v, Vec2 ref) {
    if (v.smooth) return v.normal_avg;
    const float turn = cross(v.normal_prev, v.normal_next);
    if (length(ref) > 0.0f && dot(ref, v.normal_prev + v.normal_next) > 0.0f &&
        cross(v.normal_prev, ref) * turn >= 0.0f && cross(ref, v.normal_next) * turn >= 0.0f) {
        return ref;
    }
    const Vec2 n = dot(v.normal_prev, ref) >= dot(v.normal_next, ref) ? v.normal_prev : v.normal_next;
    if (length(n) > 0.0f) return n;
    return length(v.normal_avg) > 0.0f ? v.normal_avg : (length(v.normal_prev) > 0.0f ? v.normal_prev : v.normal_next);
}

void push_triangle(BevelShape& shape, std::uint8_t segment, const RingVertex& a, const RingVertex& b,
                   const RingVertex& c, Vec2 ref) {
    shape.band.push_back({a.pos, a.level, outward_along(a, ref)});
    shape.band.push_back({b.pos, b.level, outward_along(b, ref)});
    shape.band.push_back({c.pos, c.level, outward_along(c, ref)});
    shape.band_segment.push_back(segment);
}

// 外側 o の oi から osteps 辺、内側 in の ii から isteps 辺を、短い対角線を選びながら結ぶ。
// 裏返った三角形しか作れなくなったら false
bool zip(BevelShape& shape, std::uint8_t segment, const RingLoop& o, size_t oi, size_t osteps, const RingLoop& in,
         size_t ii, size_t isteps) {
    const size_t n = o.v.size();
    const size_t m = in.v.size();
    while (osteps > 0 || isteps > 0) {
        const RingVertex& a = o.v[oi];
        const RingVertex& b = in.v[ii];
        const RingVertex& a2 = o.v[(oi + 1) % n];
        const RingVertex& b2 = in.v[(ii + 1) % m];
        // 外側を進める三角形 (a, a2, b) と内側を進める三角形 (a, b2, b)。どちらも y 下向きで時計回り (外積が正)
        const bool ok_outer = osteps > 0 && cross(a2.pos - a.pos, b.pos - a.pos) >= -kMinTriangleArea;
        const bool ok_inner = isteps > 0 && cross(b2.pos - a.pos, b.pos - a.pos) >= -kMinTriangleArea;
        bool advance_outer;
        if (ok_outer && ok_inner) {
            const Vec2 d_outer = a2.pos - b.pos;
            const Vec2 d_inner = b2.pos - a.pos;
            advance_outer = dot(d_outer, d_outer) <= dot(d_inner, d_inner);
        } else if (ok_outer || ok_inner) {
            advance_outer = ok_outer;
        } else {
            return false;
        }
        if (advance_outer) {
            push_triangle(shape, segment, a, a2, b, a.normal_next);
            oi = (oi + 1) % n;
            --osteps;
        } else {
            push_triangle(shape, segment, a, b2, b, b.normal_next);
            ii = (ii + 1) % m;
            --isteps;
        }
    }
    return true;
}

std::int64_t cell_key(Vec2 p, float cell) {
    const auto cx = static_cast<std::int64_t>(std::floor(p.x / cell));
    const auto cy = static_cast<std::int64_t>(std::floor(p.y / cell));
    return (cx << 32) ^ (cy & 0xffffffffLL);
}

// 外側の角に対応する内側の角 (前後の辺の向きがそろっていて、ずらした距離から届く範囲で最も近いもの)。
// 対応は輪郭を回る順にそろっていなければならない (そろわなければ角の対応は使わない)
std::vector<std::pair<size_t, size_t>> match_corners(const RingLoop& o, const RingLoop& in, float max_dist) {
    constexpr float kSameDirection = 0.98f;
    std::vector<std::pair<size_t, size_t>> anchors;
    std::unordered_map<std::int64_t, std::vector<size_t>> grid;
    for (size_t j = 0; j < in.v.size(); ++j) {
        if (!in.v[j].smooth) grid[cell_key(in.v[j].pos, max_dist)].push_back(j);
    }
    if (grid.empty()) return anchors;
    std::vector<char> used(in.v.size(), 0);
    for (size_t i = 0; i < o.v.size(); ++i) {
        const RingVertex& a = o.v[i];
        if (a.smooth) continue;
        const auto cx = static_cast<std::int64_t>(std::floor(a.pos.x / max_dist));
        const auto cy = static_cast<std::int64_t>(std::floor(a.pos.y / max_dist));
        size_t best = SIZE_MAX;
        float best_d = max_dist * max_dist;
        for (std::int64_t dx = -1; dx <= 1; ++dx) {
            for (std::int64_t dy = -1; dy <= 1; ++dy) {
                const auto it = grid.find(((cx + dx) << 32) ^ ((cy + dy) & 0xffffffffLL));
                if (it == grid.end()) continue;
                for (const size_t j : it->second) {
                    const RingVertex& b = in.v[j];
                    if (used[j] || dot(a.normal_prev, b.normal_prev) < kSameDirection ||
                        dot(a.normal_next, b.normal_next) < kSameDirection) {
                        continue;
                    }
                    const Vec2 d = b.pos - a.pos;
                    const float dd = dot(d, d);
                    if (dd <= best_d) {
                        best_d = dd;
                        best = j;
                    }
                }
            }
        }
        if (best != SIZE_MAX) {
            used[best] = 1;
            anchors.emplace_back(i, best);
        }
    }
    // 内側の番号も (1 周で) 増えていく順になっているか
    const size_t m = in.v.size();
    if (anchors.size() >= 2) {
        size_t total = 0;
        for (size_t k = 0; k < anchors.size(); ++k) {
            const size_t a = anchors[k].second;
            const size_t b = anchors[(k + 1) % anchors.size()].second;
            const size_t step = (b + m - a) % m;
            if (step == 0) return {};
            total += step;
        }
        if (total != m) return {};
    }
    return anchors;
}

// 外側の輪郭 o と内側の輪郭 in (o を内側へずらしたもの) の間を結ぶ
bool stitch_loops(BevelShape& shape, std::uint8_t segment, const RingLoop& o, const RingLoop& in, float max_dist) {
    const size_t n = o.v.size();
    const size_t m = in.v.size();
    const auto anchors = match_corners(o, in, max_dist);
    if (anchors.empty()) {
        // 角がなければ、外側の先頭に最も近い内側の頂点から始める
        size_t start = 0;
        float best = std::numeric_limits<float>::max();
        for (size_t j = 0; j < m; ++j) {
            const Vec2 d = in.v[j].pos - o.v[0].pos;
            if (dot(d, d) < best) {
                best = dot(d, d);
                start = j;
            }
        }
        return zip(shape, segment, o, 0, n, in, start, m);
    }
    for (size_t k = 0; k < anchors.size(); ++k) {
        const auto [oa, ia] = anchors[k];
        const auto [ob, ib] = anchors[(k + 1) % anchors.size()];
        const size_t osteps = anchors.size() == 1 ? n : (ob + n - oa) % n;
        const size_t isteps = anchors.size() == 1 ? m : (ib + m - ia) % m;
        if (!zip(shape, segment, o, oa, osteps, in, ia, isteps)) return false;
    }
    return true;
}

// 外側の段 outer と内側の段 inner の輪郭のうち、1 対 1 に対応する組を順に結んで shape に足す。
// pairs に輪郭ごとの組の番号 (結べなかった輪郭は -1) を入れ、全部の輪郭を結べたら true
bool stitch_band(BevelShape& shape, BandPairs& pairs, const std::vector<Contour>& outer, std::uint16_t outer_level,
                 float outer_inset, const std::vector<Contour>& inner, std::uint16_t inner_level, float inner_inset,
                 std::uint8_t segment, float cos_limit) {
    pairs.outer.assign(outer.size(), -1);
    pairs.inner.assign(inner.size(), -1);
    std::vector<RingLoop> o, in;
    o.reserve(outer.size());
    in.reserve(inner.size());
    for (const auto& c : outer) o.push_back(make_loop(c, outer_level, cos_limit));
    for (const auto& c : inner) in.push_back(make_loop(c, inner_level, cos_limit));
    // 内側の輪郭ごとに、外側の輪郭を選ぶ: 向き (外周か穴か) が同じで、外周なら外側の矩形の中に、
    // 穴なら外側の矩形を含む (穴はずらすと広がる) もののうち、矩形の差が最も小さいもの。
    // 2 つ以上の内側の輪郭が同じ外側の輪郭を選んだら (線が細くて分かれた)、その輪郭は結ばない
    constexpr float kEps = 1e-3f;
    std::vector<size_t> pair_of(in.size(), SIZE_MAX);
    std::vector<int> chosen(o.size(), 0);
    for (size_t j = 0; j < in.size(); ++j) {
        const RingLoop& b = in[j];
        float best = std::numeric_limits<float>::max();
        for (size_t i = 0; i < o.size(); ++i) {
            const RingLoop& a = o[i];
            if ((a.area > 0.0) != (b.area > 0.0)) continue;
            const RingLoop& big = a.area > 0.0 ? a : b;
            const RingLoop& small = a.area > 0.0 ? b : a;
            if (small.lo.x < big.lo.x - kEps || small.lo.y < big.lo.y - kEps || small.hi.x > big.hi.x + kEps ||
                small.hi.y > big.hi.y + kEps) {
                continue;
            }
            const float diff = (small.lo.x - big.lo.x) + (small.lo.y - big.lo.y) + (big.hi.x - small.hi.x) +
                               (big.hi.y - small.hi.y);
            if (diff < best) {
                best = diff;
                pair_of[j] = i;
            }
        }
        if (pair_of[j] != SIZE_MAX) ++chosen[pair_of[j]];
    }
    // 角どうしが届く距離の目安 (これより鋭い角は対応させずに結ぶ)
    const float max_dist = std::max((inner_inset - outer_inset) * kCornerReach * 1.05f, 0.0f) + 0.01f;
    bool all = true;
    int next_id = 0;
    for (size_t j = 0; j < in.size(); ++j) {
        const size_t i = pair_of[j];
        if (i == SIZE_MAX || chosen[i] != 1) {
            all = false;
            continue;
        }
        // 結べなかった (輪郭の一部が細くて消えたなど) ときは、途中まで足した三角形を戻す
        const size_t tris_before = shape.band_segment.size();
        if (!stitch_loops(shape, segment, o[i], in[j], max_dist)) {
            shape.band.resize(tris_before * 3);
            shape.band_segment.resize(tris_before);
            all = false;
            continue;
        }
        pairs.outer[i] = next_id;
        pairs.inner[j] = next_id;
        ++next_id;
    }
    for (const int id : pairs.outer) all = all && id >= 0;
    return all;
}

// 外側の段と内側の段の間の帯を作る。対応する輪郭の組は順に結び、残りを libtess2 で分割する
bool build_band(BevelShape& shape, const std::vector<float>& insets, const std::vector<Contour>& outer,
                std::uint16_t outer_level, const std::vector<Contour>& inner, std::uint16_t inner_level,
                std::uint8_t segment, float cos_limit) {
    BandPairs pairs;
    BevelShape stitched;
    if (stitch_band(stitched, pairs, outer, outer_level, insets[outer_level], inner, inner_level, insets[inner_level],
                    segment, cos_limit)) {
        shape = std::move(stitched);
        return true;
    }
    BevelShape rest;
    BandResult r = add_band(rest, insets, outer, outer_level, inner, inner_level, segment, cos_limit, &pairs);
    if (r == BandResult::Mixed) {
        // 結んだ組の帯がほかの輪郭とつながっていた。帯全体を libtess2 で作り直す
        rest = {};
        stitched = {};
        r = add_band(rest, insets, outer, outer_level, inner, inner_level, segment, cos_limit, nullptr);
    }
    if (r != BandResult::Ok) return false;
    shape.band = std::move(stitched.band);
    shape.band_segment = std::move(stitched.band_segment);
    shape.band.insert(shape.band.end(), rest.band.begin(), rest.band.end());
    shape.band_segment.insert(shape.band_segment.end(), rest.band_segment.begin(), rest.band_segment.end());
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

BevelShape build_bevel_shape(const FlatShape& shape, const std::vector<float>& insets, float smooth_angle_deg,
                             BevelNotch notch) {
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
    const std::vector<ReflexCorner> corners =
        notch == BevelNotch::Round ? find_reflex_corners(outer, last_inset) : std::vector<ReflexCorner>{};
    parallel_for(n, [&](size_t i) {
        rings[i] = inset_ring(base, transposed, insets[used_levels[i]], corners, notch);
    });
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
            build_band(bands[i], insets, outer_ring, outer_level, rings[i], used_levels[i], segment, cos_limit));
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
