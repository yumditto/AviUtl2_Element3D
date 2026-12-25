#include "scene3d/gem_shape.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

#include "manifold/manifold.h"
#include "scene3d/convex_solid.hpp"

namespace scene3d {

using text3d::MeshVertex;
using text3d::TriangleList;
using text3d::Vec2;
using text3d::Vec3;

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kMinSize = 0.01;

double radians(double deg) { return deg * kPi / 180.0; }
double sane(float v, double fallback) { return std::isfinite(v) ? std::max(std::abs(static_cast<double>(v)), kMinSize) : fallback; }
double finite_or(float v, double fallback) { return std::isfinite(v) ? static_cast<double>(v) : fallback; }
double fraction(float percent, double lo, double hi, double fallback) {
    return std::clamp(finite_or(percent, fallback) * 0.01, lo, hi);
}
DVec3 polar(double radius, double angle) { return {radius * std::cos(angle), radius * std::sin(angle), 0.0}; }
Vec3 to_f(DVec3 v) { return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)}; }

// 画像を平らに貼る向き (u 右・v 下)。面を外から見て左右が裏返らない。画像の下は世界の下 (上下を向いた面では手前か奥)
std::pair<DVec3, DVec3> face_axes(DVec3 n) {
    const DVec3 down = std::abs(n.y) < 0.999 ? DVec3{0.0, 1.0, 0.0} : DVec3{0.0, 0.0, n.y < 0.0 ? -1.0 : 1.0};
    const DVec3 v = normalize(down - n * dot(down, n));
    return {cross(n, v), v};
}

// 三角形を 1 枚足す。a, b, c は外から見て右手系の反時計回り (文字と同じ規約の頂点の順は、その逆)
void add_triangle(TriangleList& out, const DVec3 (&p)[3], const DVec3 (&n)[3], const Vec2 (&uv)[3]) {
    Vec3 f[3];
    for (int i = 0; i < 3; ++i) f[i] = to_f(p[i]);
    const auto same = [](Vec3 a, Vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    if (same(f[0], f[1]) || same(f[1], f[2]) || same(f[2], f[0])) return;  // 単精度で点になった (隣の三角形がつながる)
    for (const int i : {0, 2, 1}) {
        MeshVertex v;
        v.pos = f[i];
        v.normal = to_f(n[i]);
        v.color = {1.0f, 1.0f, 1.0f, 1.0f};
        v.uv = uv[i];
        out.push_back(v);
    }
}

Vec2 flat_uv(DVec3 p, const std::pair<DVec3, DVec3>& axes, double image) {
    return {static_cast<float>(0.5 + dot(p, axes.first) / image), static_cast<float>(0.5 + dot(p, axes.second) / image)};
}

//---------------------------------------------------------------------
//	宝石: 輪郭 (正面から見た形)
//---------------------------------------------------------------------
// 円弧。角度は x 右・y 下の画面で時計回り (0 = 右、90 度 = 下)。外向きの法線の角度と同じ
struct Arc {
    double cx, cy, r, a0, a1;
};

// 輪郭 = 円弧を時計回りに並べたもの。2 本で 1 組 (大きな面の頂点 → 間の頂点 → 次の大きな面の頂点)
struct Outline {
    std::vector<Arc> arcs;
    double center_x = 0.0, center_y = 0.0;  // キューレット (とがった先) の場所
    double lo_x = -1.0, lo_y = -1.0, hi_x = 1.0, hi_y = 1.0;  // 外接矩形 (大きさに合わせる)
    bool half = false;  // 右半分だけ (x >= 0)。左は裏返して作る (ハートの上のへこみのため)
};

// 同じ円の弧 a0〜a1 を n 等分して足す
void add_arcs(Outline& o, double cx, double cy, double r, double a0, double a1, int n) {
    for (int i = 0; i < n; ++i) {
        o.arcs.push_back({cx, cy, r, a0 + (a1 - a0) * i / n, a0 + (a1 - a0) * (i + 1) / n});
    }
}

Outline round_outline() {
    Outline o;
    add_arcs(o, 0.0, 0.0, 1.0, 0.0, 2.0 * kPi, 16);
    return o;
}

// 丸みのある正方形: 辺は半径 side の大きな弧、角は半径 corner の弧。2 つは接線がつながる
Outline cushion_outline() {
    constexpr double side = 3.0, corner = 0.4;
    const double join = std::acos((side - 1.0) / ((side - corner) * std::numbers::sqrt2)) - kPi / 4.0;
    const double e = (side - corner) * std::sin(join);
    Outline o;
    for (int q = 0; q < 4; ++q) {
        const double turn = kPi / 2.0 * q, c = std::cos(turn), s = std::sin(turn);
        const auto add = [&](double x, double y, double r, double a0, double a1) {
            o.arcs.push_back({x * c - y * s, x * s + y * c, r, a0 + turn, a1 + turn});
        };
        add(1.0 - side, 0.0, side, 0.0, join);
        add(e, e, corner, join, kPi / 4.0);
        add(e, e, corner, kPi / 4.0, kPi / 2.0 - join);
        add(0.0, 1.0 - side, side, kPi / 2.0 - join, kPi / 2.0);
    }
    return o;
}

// 半分の幅 1・半分の長さ 2 の、2 本の弧 (半径 2.5) の舟形
constexpr double kPointedRadius = 2.5;
const double kPointedAngle = std::asin(2.0 / kPointedRadius);

Outline marquise_outline() {
    Outline o;
    o.lo_y = -2.0;
    o.hi_y = 2.0;
    add_arcs(o, 1.0 - kPointedRadius, 0.0, kPointedRadius, -kPointedAngle, kPointedAngle, 8);
    add_arcs(o, kPointedRadius - 1.0, 0.0, kPointedRadius, kPi - kPointedAngle, kPi + kPointedAngle, 8);
    return o;
}

// 上がとがり下が丸いしずく形。上はマーキスの半分、下は半円
Outline pear_outline() {
    Outline o;
    o.lo_y = -1.5;
    o.hi_y = 1.5;
    o.center_y = 0.35;
    add_arcs(o, 1.0 - kPointedRadius, 0.5, kPointedRadius, -kPointedAngle, 0.0, 4);
    add_arcs(o, 0.0, 0.5, 1.0, 0.0, kPi, 8);
    add_arcs(o, kPointedRadius - 1.0, 0.5, kPointedRadius, kPi, kPi + kPointedAngle, 4);
    return o;
}

// 辺のふくらんだ正三角形 (角が上)
Outline trilliant_outline() {
    constexpr double r = 2.2;
    const double half = std::asin(std::sqrt(0.75) / r);
    const double from_center = r * std::cos(half) - 0.5;  // 弧の中心は、辺の反対側
    Outline o;
    for (int i = 0; i < 3; ++i) {
        const double mid = radians(-30.0 + 120.0 * i);
        add_arcs(o, -from_center * std::cos(mid), -from_center * std::sin(mid), r, mid - half, mid + half, 4);
    }
    o.hi_x = std::sqrt(0.75);
    o.lo_x = -o.hi_x;
    o.hi_y = r - from_center;
    return o;
}

// ハートの右半分。上のふくらみ (半径 lobe の円) から大きな弧で下の先へ。円は x = 0 を越えないので、上の真ん中がへこむ
Outline heart_outline() {
    constexpr double lobe = 0.55, lobe_x = 0.45, tip = 1.25;
    const double turn = radians(35.0);
    // 大きな弧: 円に接し、下の先 (0, tip) を通る
    const double grow = (lobe_x * lobe_x + tip * tip - lobe * lobe) /
                        (2.0 * (lobe + lobe_x * std::cos(turn) - tip * std::sin(turn)));
    const double cx = lobe_x - grow * std::cos(turn), cy = -grow * std::sin(turn), r = lobe + grow;
    const double end = std::atan2(tip - cy, -cx);
    const double cleft = std::atan2(-std::sqrt(lobe * lobe - lobe_x * lobe_x), -lobe_x);
    Outline o;
    o.half = true;
    add_arcs(o, lobe_x, 0.0, lobe, cleft, -kPi / 2.0, 2);
    add_arcs(o, lobe_x, 0.0, lobe, -kPi / 2.0, -kPi / 4.0, 2);
    add_arcs(o, lobe_x, 0.0, lobe, -kPi / 4.0, 0.0, 2);
    o.arcs.push_back({lobe_x, 0.0, lobe, 0.0, turn});
    add_arcs(o, cx, cy, r, turn, end, 3);
    o.center_y = 0.22;
    o.lo_y = -lobe;
    o.hi_y = tip;
    return o;
}

//---------------------------------------------------------------------
//	宝石: 切り落とし
//---------------------------------------------------------------------
constexpr int kFacet = 1 << 20;  // これ以上の番号は平らな面。小さい番号はガードル (輪郭の帯) の区切り

// ガードルの区切り 1 つ (a → b)。輪郭が丸い所は、法線をつないでなめらかに見せる
struct GirdleStep {
    DVec3 a, b, na, nb;
    double along = 0.0;  // a までの輪郭の長さ (uv)
};

struct Cutter {
    ConvexSolid solid;
    DVec3 inside;  // 立体の中の点 (面の表と裏を決める)
    std::vector<GirdleStep> girdle;
    int facets = 0;

    void facet(DVec3 a, DVec3 b, DVec3 c) { solid.cut(a, b, c, inside, kFacet + facets++); }
    // z の面 (テーブル・裏の平らな面)。sign: 外の向き
    void flat(double z, double sign) { solid.cut({0.0, 0.0, sign}, sign * z, kFacet + facets++); }
    void wall(DVec3 a, DVec3 b, DVec3 na, DVec3 nb) {
        const double along = girdle.empty() ? 0.0 : girdle.back().along + length(girdle.back().b - girdle.back().a);
        solid.cut(a, b, a + DVec3{0.0, 0.0, 1.0}, inside, static_cast<int>(girdle.size()));
        girdle.push_back({a, b, na, nb, along});
    }
};

// 奥行きの割り振り (z): テーブル・ガードルの上・ガードルの下・キューレット
struct Levels {
    double table, top, bottom, culet;
};

DVec3 at_z(DVec3 p, double z) { return {p.x, p.y, z}; }
DVec3 tangent(DVec3 n) { return {-n.y, n.x, 0.0}; }

// 大きな面の頂点 (輪郭の上の点と、そこの外向きの法線)
struct Key {
    DVec3 p, n;
};
// 隣の Key までの間: 真ん中の点と、細かく分けた輪郭
struct Span {
    DVec3 mid;
    std::vector<GirdleStep> steps;
};
struct PlacedOutline {
    std::vector<Key> keys;    // half なら spans より 1 つ多い
    std::vector<Span> spans;  // spans[i] = keys[i] → 次の key
    DVec3 center;
};

// 輪郭を大きさ (半分の幅 ax・高さ ay) に合わせて置く。segments: 一周の分割
PlacedOutline place(const Outline& o, double ax, double ay, int segments) {
    const double sx = 2.0 * ax / (o.half ? 2.0 * o.hi_x : o.hi_x - o.lo_x), sy = 2.0 * ay / (o.hi_y - o.lo_y);
    const double mx = o.half ? 0.0 : (o.hi_x + o.lo_x) * 0.5, my = (o.hi_y + o.lo_y) * 0.5;
    const auto point = [&](const Arc& a, double angle) {
        return DVec3{(a.cx + a.r * std::cos(angle) - mx) * sx, (a.cy + a.r * std::sin(angle) - my) * sy, 0.0};
    };
    const auto normal = [&](double angle) { return normalize({std::cos(angle) / sx, std::sin(angle) / sy, 0.0}); };
    PlacedOutline out;
    out.center = {(o.center_x - mx) * sx, (o.center_y - my) * sy, 0.0};
    const std::size_t n = o.arcs.size() / 2;
    for (std::size_t i = 0; i < n; ++i) {
        const Arc* pair[2] = {&o.arcs[i * 2], &o.arcs[i * 2 + 1]};
        // 角 (舟形の先など) では、前後の法線の真ん中
        const Arc& before = o.arcs[(i * 2 + o.arcs.size() - 1) % o.arcs.size()];
        const bool open_start = o.half && i == 0;
        out.keys.push_back({point(*pair[0], pair[0]->a0),
                            open_start ? normal(pair[0]->a0) : normalize(normal(before.a1) + normal(pair[0]->a0))});
        Span span;
        span.mid = point(*pair[1], pair[1]->a0);
        for (const Arc* a : pair) {
            // 大きな弧ほど、同じ角度でも角張って見えるので細かくする
            const double turn = (a->a1 - a->a0) * std::sqrt(std::max(a->r, 1.0));
            const int steps = std::max(1, static_cast<int>(std::ceil(turn * segments / (2.0 * kPi) - 1e-6)));
            for (int k = 0; k < steps; ++k) {
                const double g0 = a->a0 + (a->a1 - a->a0) * k / steps, g1 = a->a0 + (a->a1 - a->a0) * (k + 1) / steps;
                span.steps.push_back({point(*a, g0), point(*a, g1), normal(g0), normal(g1)});
            }
        }
        out.spans.push_back(std::move(span));
    }
    if (o.half) {  // 下の先: 左半分とつながる 1 枚の面にする
        const Arc& last = o.arcs.back();
        out.keys.push_back({point(last, last.a1), {0.0, 1.0, 0.0}});
    }
    return out;
}

// from から dir (単位ベクトル) へ進んで、線分 a-b に当たるまでの長さ
std::optional<double> hit(DVec3 from, DVec3 dir, DVec3 a, DVec3 b) {
    const DVec3 e = b - a, w = a - from;
    const double den = dir.x * e.y - dir.y * e.x;
    if (std::abs(den) < 1e-12) return std::nullopt;
    const double s = (w.x * e.y - w.y * e.x) / den, t = (w.x * dir.y - w.y * dir.x) / den;
    if (s <= 0.0 || t < -1e-6 || t > 1.0 + 1e-6) return std::nullopt;
    return s;
}

// ブリリアントカット (57 面の仲間)。上: テーブル・スター・ベゼル (大きな面)・アッパーガードル、下: パビリオンメイン・ローワーガードル。
// ベゼルとメインは「輪郭に接する平面が 1 点に集まる円錐」なので、輪郭がどんな形でも 4 点がぴったり平らな凧形になる
void cut_brilliant(Cutter& c, const PlacedOutline& o, const Levels& z, double table) {
    const std::size_t n = o.spans.size();
    const auto key = [&](std::size_t i) -> const Key& { return o.keys[i % o.keys.size()]; };
    // 隣り合う大きな面の境目の線の向きと、その上の長さ
    struct Ridge {
        DVec3 dir;
        double corner;  // 接線どうしの交点まで
        double edge;    // 輪郭まで
    };
    std::vector<Ridge> ridges;
    double limit = 0.95;
    for (std::size_t i = 0; i < n; ++i) {
        const Key &a = key(i), &b = key(i + 1);
        const DVec3 ta = tangent(a.n), w = b.p - a.p;
        const double den = dot(ta, b.n);
        const DVec3 corner = std::abs(den) > 1e-9 ? a.p + ta * (dot(w, b.n) / den) : o.spans[i].mid;
        Ridge r{normalize(corner - o.center), length(corner - o.center), 0.0};
        for (const GirdleStep& s : o.spans[i].steps) {
            if (const auto d = hit(o.center, r.dir, s.a, s.b)) r.edge = std::max(r.edge, *d);
        }
        if (r.edge <= 0.0) r.edge = length(o.spans[i].mid - o.center);
        limit = std::min(limit, 0.92 * r.edge / r.corner);
        ridges.push_back(r);
    }
    const double t = std::clamp(table, 0.05, limit);
    const auto table_point = [&](std::size_t i) { return at_z(o.center + (key(i).p - o.center) * t, z.table); };
    constexpr double kStar = 0.38;   // スターの先: テーブルの縁から輪郭までの割合
    constexpr double kLower = 0.24;  // ローワーガードルの先: キューレットから輪郭までの割合

    for (const Span& s : o.spans) {
        for (const GirdleStep& g : s.steps) c.wall(g.a, g.b, g.na, g.nb);
    }
    c.flat(z.table, -1.0);
    const DVec3 culet = at_z(o.center, z.culet);
    for (std::size_t i = 0; i < o.keys.size(); ++i) {
        const Key& k = o.keys[i];
        const DVec3 along = tangent(k.n) * length(k.p - o.center);
        c.facet(at_z(k.p, z.top), at_z(k.p + along, z.top), table_point(i));
        c.facet(at_z(k.p, z.bottom), at_z(k.p + along, z.bottom), culet);
    }
    for (std::size_t i = 0; i < n; ++i) {
        const Ridge& r = ridges[i];
        const DVec3 a = key(i).p, b = key(i + 1).p, mid = o.spans[i].mid;
        const double from = t * r.corner, star_at = from + kStar * (r.edge - from);
        const DVec3 star = at_z(o.center + r.dir * star_at, z.table + (star_at - from) / (r.corner - from) * (z.top - z.table));
        c.facet(table_point(i), table_point(i + 1), star);
        c.facet(at_z(a, z.top), star, at_z(mid, z.top));
        c.facet(at_z(b, z.top), star, at_z(mid, z.top));
        const double low_at = kLower * r.edge;
        const DVec3 low = at_z(o.center + r.dir * low_at, z.culet + low_at / r.corner * (z.bottom - z.culet));
        c.facet(at_z(a, z.bottom), low, at_z(mid, z.bottom));
        c.facet(at_z(b, z.bottom), low, at_z(mid, z.bottom));
    }
}

// プリンセスカット: 正方形の輪郭。下は、角から辺の真ん中の線へ扇のように並ぶ面 (シェブロン)
void cut_princess(Cutter& c, double ax, double ay, const Levels& z, double table) {
    const double t = std::clamp(table, 0.05, 0.95);
    constexpr int kRows = 3;
    constexpr double kAt[kRows + 1] = {0.0, 0.33, 0.68, 1.0};    // 真ん中の線の上の点 (中心から辺まで)
    constexpr double kDepth[kRows + 1] = {1.0, 0.73, 0.40, 0.0};  // その深さ
    const double ridge = t + (1.0 - t) * 0.5, ridge_z = z.top + (z.table - z.top) * 0.62;
    for (int q = 0; q < 4; ++q) {
        constexpr double kCos[4] = {1.0, 0.0, -1.0, 0.0};
        constexpr double kSin[4] = {0.0, 1.0, 0.0, -1.0};
        const auto at = [&](double x, double y, double depth) {
            return DVec3{(x * kCos[q] - y * kSin[q]) * ax, (x * kSin[q] + y * kCos[q]) * ay, depth};
        };
        const DVec3 n = normalize({kCos[q], kSin[q], 0.0});
        c.wall(at(1.0, -1.0, 0.0), at(1.0, 1.0, 0.0), n, n);
        const DVec3 peak = at(ridge, 0.0, ridge_z);
        c.facet(at(t, -t, z.table), at(t, t, z.table), peak);
        c.facet(at(1.0, -1.0, z.top), at(1.0, 1.0, z.top), peak);
        for (const double side : {-1.0, 1.0}) {
            c.facet(at(1.0, side, z.top), at(t, side * t, z.table), peak);
            for (int k = 0; k < kRows; ++k) {
                c.facet(at(1.0, side, z.bottom), at(kAt[k], 0.0, z.bottom + (z.culet - z.bottom) * kDepth[k]),
                        at(kAt[k + 1], 0.0, z.bottom + (z.culet - z.bottom) * kDepth[k + 1]));
            }
        }
    }
    c.flat(z.table, -1.0);
}

// エメラルドカット: 角を落とした長方形を、段々 (ステップ) に削る。段の幅は辺ごとにそろい、下は 1 本の線 (キール) に集まる
void cut_emerald(Cutter& c, double ax, double ay, const Levels& z, double table) {
    const double t = std::clamp(table, 0.05, 0.95);
    const double narrow = std::min(ax, ay);
    const double cut = narrow * 0.3;  // 落とす角の長さ
    constexpr int kTiers = 3;
    // 輪郭から内側へ進む割合と、そこまでの高さの割合 (輪郭に近いほど急)
    constexpr double kIn[kTiers + 1] = {0.0, 0.34, 0.68, 1.0};
    constexpr double kUp[kTiers + 1] = {0.0, 0.46, 0.80, 1.0};
    const DVec3 corners[8] = {{ax, -ay + cut, 0}, {ax, ay - cut, 0},  {ax - cut, ay, 0},  {-ax + cut, ay, 0},
                              {-ax, ay - cut, 0}, {-ax, -ay + cut, 0}, {-ax + cut, -ay, 0}, {ax - cut, -ay, 0}};
    for (int i = 0; i < 8; ++i) {
        const DVec3 a = corners[i], b = corners[(i + 1) % 8];
        const DVec3 n = normalize({b.y - a.y, a.x - b.x, 0.0});
        c.wall(a, b, n, n);
        // 辺からキールまでの距離。角の面も、キールの端へ向けて細くなる
        const DVec3 keel{n.x == 0.0 ? 0.0 : std::copysign(ax - narrow, n.x), n.y == 0.0 ? 0.0 : std::copysign(ay - narrow, n.y), 0.0};
        const double reach = dot(n, a - keel);
        const DVec3 along = b - a;
        for (int k = 0; k < kTiers; ++k) {
            const auto step = [&](double in, double depth) { return at_z(a - n * (reach * in), depth); };
            const double up0 = z.top + (z.table - z.top) * kUp[k], up1 = z.top + (z.table - z.top) * kUp[k + 1];
            const DVec3 u = step(kIn[k] * (1.0 - t), up0);
            c.facet(u, u + along, step(kIn[k + 1] * (1.0 - t), up1));
            const double down0 = z.bottom + (z.culet - z.bottom) * kUp[k], down1 = z.bottom + (z.culet - z.bottom) * kUp[k + 1];
            const DVec3 d = step(kIn[k], down0);
            c.facet(d, d + along, step(kIn[k + 1], down1));
        }
    }
    c.flat(z.table, -1.0);
}

// ローズカット: 裏が平らで、表は 24 枚の三角形のドーム (テーブルは無い)
void cut_rose(Cutter& c, const PlacedOutline& o, double ax, double ay, double front, double girdle, double back) {
    for (const Span& s : o.spans) {
        for (const GirdleStep& g : s.steps) c.wall(g.a, g.b, g.na, g.nb);
    }
    c.flat(back, 1.0);
    const auto at = [&](double r, int twelfth, double z) {
        const DVec3 p = polar(r, kPi / 6.0 * twelfth);
        return DVec3{p.x * ax, p.y * ay, z};
    };
    const DVec3 top{0.0, 0.0, front};
    const double ring_z = girdle + (front - girdle) * 0.66;
    for (int i = 0; i < 12; i += 2) {
        const DVec3 a = at(0.6, i, ring_z), b = at(0.6, i + 2, ring_z), mid = at(1.0, i + 1, girdle);
        c.facet(top, a, b);
        c.facet(a, b, mid);
        c.facet(a, mid, at(1.0, i, girdle));
        c.facet(b, mid, at(1.0, i + 2, girdle));
    }
}

// ブリオレット: しずくの形の全面に三角形の面 (y が軸、とがった先が上)。点を互い違いに並べた輪を重ねる
void cut_briolette(Cutter& c, double ax, double ay, double az) {
    constexpr int kAround = 10;
    struct Ring {
        double r, y;
    };
    std::vector<Ring> rings;
    for (const double a : {-40.0, -27.0, -13.0}) {  // 上: ペアシェイプの弧
        rings.push_back({1.0 - kPointedRadius + kPointedRadius * std::cos(radians(a)), 0.5 + kPointedRadius * std::sin(radians(a))});
    }
    for (const double a : {4.0, 32.0, 60.0}) rings.push_back({std::cos(radians(a)), 0.5 + std::sin(radians(a))});
    const auto at = [&](std::size_t ring, int i) {
        const double angle = kPi / kAround * (2 * i + static_cast<int>(ring % 2)) - kPi / 2.0;
        return DVec3{rings[ring].r * std::cos(angle) * ax, rings[ring].y / 1.5 * ay, rings[ring].r * std::sin(angle) * az};
    };
    const DVec3 top{0.0, -ay, 0.0}, bottom{0.0, ay, 0.0};
    for (int i = 0; i < kAround; ++i) {
        c.facet(top, at(0, i), at(0, i + 1));
        c.facet(bottom, at(rings.size() - 1, i), at(rings.size() - 1, i + 1));
        for (std::size_t j = 0; j + 1 < rings.size(); ++j) {
            const int shift = static_cast<int>(j % 2);  // 次の輪は半分ずれている
            c.facet(at(j, i), at(j, i + 1), at(j + 1, i + shift));
            c.facet(at(j + 1, i), at(j + 1, i + 1), at(j, i + 1 - shift));
        }
    }
}

// 切り落とした立体を三角形にする。mirror: 左半分も裏返して足す (x = 0 の切り口は出さない)
void emit(const Cutter& c, bool mirror, double image, TriangleList& out) {
    const double around = c.girdle.empty() ? 0.0 : c.girdle.back().along + length(c.girdle.back().b - c.girdle.back().a);
    for (const ConvexSolid::Face& f : c.solid.faces) {
        if (f.id < 0) continue;  // x = 0 の切り口
        std::vector<int> tris;
        triangulate_convex(c.solid.verts, f.loop, tris);
        const GirdleStep* step = f.id < kFacet ? &c.girdle[static_cast<std::size_t>(f.id)] : nullptr;
        for (int side = 0; side < (mirror ? 2 : 1); ++side) {
            const auto flip = [side](DVec3 v) { return side == 0 ? v : DVec3{-v.x, v.y, v.z}; };
            const DVec3 fn = flip(f.normal);
            const auto axes = face_axes(fn);
            for (std::size_t i = 0; i < tris.size(); i += 3) {
                DVec3 p[3], n[3];
                Vec2 uv[3];
                for (std::size_t k = 0; k < 3; ++k) {
                    // 裏返した側は、頂点の回り方も逆にする
                    const DVec3 q = c.solid.verts[static_cast<std::size_t>(tris[i + (side == 0 ? k : 2 - k)])];
                    p[k] = flip(q);
                    n[k] = fn;
                    uv[k] = flat_uv(p[k], axes, image);
                    if (!step) continue;
                    const DVec3 e = step->b - step->a;
                    const double t = std::clamp(dot(q - step->a, e) / std::max(dot(e, e), 1e-30), 0.0, 1.0);
                    n[k] = flip(normalize(step->na * (1.0 - t) + step->nb * t));
                    // 帯に沿って貼る。u = 輪郭に沿った長さ (外から見て右へ増える向き)、v = 奥行き
                    const double along = step->along + length(e) * t;
                    uv[k] = {static_cast<float>((side == 0 ? around - along : along) / image),
                             static_cast<float>(0.5 + q.z / image)};
                }
                add_triangle(out, p, n, uv);
            }
        }
    }
}

//---------------------------------------------------------------------
//	水晶
//---------------------------------------------------------------------
// 種・結晶の番号・使い道から決まる 0〜1 の数。本数を増やしても、前からある結晶の形は変わらない
double random01(int seed, int crystal, int use) {
    std::uint64_t h = static_cast<std::uint32_t>(seed) * 0x9E3779B97F4A7C15ull;
    h ^= static_cast<std::uint32_t>(crystal) * 0xBF58476D1CE4E5B9ull;
    h ^= static_cast<std::uint32_t>(use) * 0x94D049BB133111EBull;
    h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ull;
    h = (h ^ (h >> 27)) * 0x94D049BB133111EBull;
    h ^= h >> 31;
    return static_cast<double>(h >> 11) * 0x1.0p-53;
}

struct CrystalSize {
    double rx, rz;  // 軸から面までの距離 (x・z の向き)
    double height;
    double root = 0.0;  // 根元を下へ伸ばす長さ (傾けた後に底の面で切りそろえるため)
};

// 結晶 1 本。根元 (y = 0) から上 (-y) へ伸びる。両端なら下の先が y = 0
ConvexSolid make_crystal(const QuartzShape& q, int index, const CrystalSize& s, double eps) {
    const int sides = std::clamp(q.sides, kMinQuartzSides, kMaxQuartzSides);
    const double irregular = fraction(q.irregular, 0.0, 1.0, 0.0);
    const double tip = s.height * fraction(q.tip, 0.01, q.double_ended ? 0.5 : 0.99, 22.0);
    const double reach = 4.0 * std::max(s.rx, s.rz);
    ConvexSolid solid({-reach, -1.5 * s.height, -reach}, {reach, 1.5 * s.height + 2.0 * s.root, reach}, eps);
    const DVec3 inside{0.0, -0.5 * s.height, 0.0};
    int id = 0;
    if (!q.double_ended) solid.cut({0.0, 1.0, 0.0}, s.root, id++);
    for (int k = 0; k < sides; ++k) {
        const double angle = 2.0 * kPi * k / sides - kPi / 2.0;  // 1 つめの面がカメラ (-z) を向く
        const auto at = [&](double r, double y) { return DVec3{r * std::cos(angle) * s.rx, y, r * std::sin(angle) * s.rz}; };
        const auto beside = [&](DVec3 p) { return p + DVec3{-std::sin(angle) * s.rx, 0.0, std::cos(angle) * s.rz}; };
        const auto rnd = [&](int use) { return random01(q.seed, index, k * 8 + use); };
        // 側面: 面ごとに軸からの距離を変え、上へ行くほど少し細くする
        const double r0 = 1.0 + irregular * 0.35 * (2.0 * rnd(0) - 1.0);
        const double narrow = q.double_ended ? 0.0 : irregular * 0.12 * rnd(1);
        const auto radius = [&](double y) { return r0 * (1.0 + narrow * y / s.height); };
        const DVec3 foot = at(r0, 0.0);
        solid.cut(foot, beside(foot), at(radius(-s.height), -s.height), inside, id++);
        // 先の面: 1 つおきに低くする (水晶は 3 枚ずつ大きさが違う)。残りは面ごとにばらつかせる
        const auto slope = [&](double end, double toward, int use) {
            const double shift = std::min(irregular * (0.5 * (k % 2) + 0.7 * rnd(use)), 0.9) * tip * toward;
            const double shoulder_y = end + toward * tip;
            const DVec3 shoulder = at(radius(shoulder_y), shoulder_y + shift);
            solid.cut(shoulder, beside(shoulder), {0.0, end + shift, 0.0}, inside, id++);
        };
        slope(-s.height, 1.0, 2);
        if (q.double_ended) slope(0.0, -1.0, 3);
    }
    return solid;
}

struct Extent {
    DVec3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
};
Extent extent_of(const ConvexSolid& s) {
    Extent e;
    for (const ConvexSolid::Face& f : s.faces) {
        for (const int i : f.loop) {
            const DVec3 v = s.verts[static_cast<std::size_t>(i)];
            e.lo = {std::min(e.lo.x, v.x), std::min(e.lo.y, v.y), std::min(e.lo.z, v.z)};
            e.hi = {std::max(e.hi.x, v.x), std::max(e.hi.y, v.y), std::max(e.hi.z, v.z)};
        }
    }
    return e;
}

// 外接の箱を中心 0・大きさ size にそろえる
void fit(ConvexSolid& s, DVec3 size) {
    const Extent e = extent_of(s);
    const auto scale = [](double want, double lo, double hi) { return want / std::max(hi - lo, 1e-9); };
    const DVec3 k{scale(size.x, e.lo.x, e.hi.x), scale(size.y, e.lo.y, e.hi.y), scale(size.z, e.lo.z, e.hi.z)};
    const DVec3 mid = (e.lo + e.hi) * 0.5;
    s.transform([&](DVec3 v) { return DVec3{(v.x - mid.x) * k.x, (v.y - mid.y) * k.y, (v.z - mid.z) * k.z}; });
}

void add_flat_triangle(DVec3 a, DVec3 b, DVec3 c, DVec3 normal, double image, TriangleList& out) {
    const auto axes = face_axes(normal);
    add_triangle(out, {a, b, c}, {normal, normal, normal}, {flat_uv(a, axes, image), flat_uv(b, axes, image), flat_uv(c, axes, image)});
}

void emit_flat(const ConvexSolid& s, double image, TriangleList& out) {
    for (const ConvexSolid::Face& f : s.faces) {
        std::vector<int> tris;
        triangulate_convex(s.verts, f.loop, tris);
        const auto v = [&](std::size_t i) { return s.verts[static_cast<std::size_t>(tris[i])]; };
        for (std::size_t i = 0; i < tris.size(); i += 3) add_flat_triangle(v(i), v(i + 1), v(i + 2), f.normal, image, out);
    }
}

// 重なった結晶を 1 つの閉じた立体に合わせる (中に面が残ると、クリスタルの光がそこでも曲がってしまう)。合わせられなければ false
bool emit_union(const std::vector<ConvexSolid>& crystals, double image, TriangleList& out) {
    const std::uint32_t first = manifold::Manifold::ReserveIDs(static_cast<std::uint32_t>(crystals.size()));
    std::vector<manifold::Manifold> parts;
    parts.reserve(crystals.size());
    for (std::size_t c = 0; c < crystals.size(); ++c) {
        const ConvexSolid& s = crystals[c];
        manifold::MeshGL64 gl;
        gl.numProp = 3;
        std::vector<int> index(s.verts.size(), -1);
        for (std::size_t f = 0; f < s.faces.size(); ++f) {
            std::vector<int> tris;
            triangulate_convex(s.verts, s.faces[f].loop, tris);
            for (const int v : tris) {
                int& at = index[static_cast<std::size_t>(v)];
                if (at < 0) {
                    at = static_cast<int>(gl.vertProperties.size() / 3);
                    const DVec3 p = s.verts[static_cast<std::size_t>(v)];
                    gl.vertProperties.insert(gl.vertProperties.end(), {p.x, p.y, p.z});
                }
                gl.triVerts.push_back(static_cast<std::uint64_t>(at));
            }
            gl.faceID.insert(gl.faceID.end(), tris.size() / 3, f);
        }
        gl.runOriginalID = {first + static_cast<std::uint32_t>(c)};
        gl.runIndex = {0, gl.triVerts.size()};
        manifold::Manifold m(gl);
        if (m.Status() != manifold::Manifold::Error::NoError) return false;
        parts.push_back(std::move(m));
    }
    const manifold::Manifold all = manifold::Manifold::BatchBoolean(parts, manifold::OpType::Add);
    if (all.Status() != manifold::Manifold::Error::NoError || all.IsEmpty()) return false;
    const manifold::MeshGL64 gl = all.GetMeshGL64();
    if (gl.faceID.size() * 3 != gl.triVerts.size()) return false;
    const auto vertex = [&](std::size_t i) {
        const std::size_t at = static_cast<std::size_t>(gl.triVerts[i]) * gl.numProp;
        return DVec3{gl.vertProperties[at], gl.vertProperties[at + 1], gl.vertProperties[at + 2]};
    };
    for (std::size_t run = 0; run < gl.runOriginalID.size(); ++run) {
        const std::size_t owner = gl.runOriginalID[run] - first;
        if (owner >= crystals.size()) return false;
        for (std::size_t i = static_cast<std::size_t>(gl.runIndex[run]); i < static_cast<std::size_t>(gl.runIndex[run + 1]); i += 3) {
            const DVec3 n = crystals[owner].faces[static_cast<std::size_t>(gl.faceID[i / 3])].normal;
            add_flat_triangle(vertex(i), vertex(i + 1), vertex(i + 2), n, image, out);
        }
    }
    return true;
}

}  // namespace

GemDefaults gem_defaults(GemCut cut) {
    const auto make = [cut](Vec3 size, float table, float crown, float girdle) {
        return GemDefaults{size, {cut, table, crown, girdle}};
    };
    switch (cut) {
        case GemCut::Round: return make({200.0f, 200.0f, 122.0f}, 57.0f, 25.0f, 5.0f);
        case GemCut::Princess: return make({180.0f, 180.0f, 130.0f}, 70.0f, 15.0f, 5.0f);
        case GemCut::Emerald: return make({150.0f, 210.0f, 100.0f}, 62.0f, 22.0f, 5.0f);
        case GemCut::Cushion: return make({190.0f, 190.0f, 124.0f}, 58.0f, 24.0f, 5.0f);
        case GemCut::Marquise: return make({120.0f, 240.0f, 76.0f}, 57.0f, 25.0f, 5.0f);
        case GemCut::Pear: return make({150.0f, 225.0f, 94.0f}, 57.0f, 25.0f, 5.0f);
        case GemCut::Heart: return make({200.0f, 180.0f, 118.0f}, 57.0f, 25.0f, 5.0f);
        case GemCut::Trilliant: return make({200.0f, 194.0f, 88.0f}, 55.0f, 27.0f, 6.0f);
        case GemCut::Rose: return make({200.0f, 200.0f, 60.0f}, 57.0f, 25.0f, 8.0f);
        case GemCut::Briolette: return make({120.0f, 210.0f, 120.0f}, 57.0f, 25.0f, 5.0f);
    }
    return {};
}

const char* gem_cut_label(GemCut cut) {
    switch (cut) {
        case GemCut::Round: return "ラウンドブリリアント";
        case GemCut::Princess: return "プリンセス";
        case GemCut::Emerald: return "エメラルド";
        case GemCut::Cushion: return "クッション";
        case GemCut::Marquise: return "マーキス";
        case GemCut::Pear: return "ペアシェイプ";
        case GemCut::Heart: return "ハート";
        case GemCut::Trilliant: return "トリリアント";
        case GemCut::Rose: return "ローズカット";
        case GemCut::Briolette: return "ブリオレット";
    }
    return "";
}

bool gem_uses_table(GemCut cut) { return cut != GemCut::Rose && cut != GemCut::Briolette; }
bool gem_uses_girdle(GemCut cut) { return cut != GemCut::Briolette; }
bool gem_uses_segments(GemCut cut) {
    return cut != GemCut::Princess && cut != GemCut::Emerald && cut != GemCut::Briolette;
}

TriangleList build_gem(const GemShape& gem, Vec3 size, int segments) {
    const double ax = sane(size.x, 200.0) * 0.5, ay = sane(size.y, 200.0) * 0.5, az = sane(size.z, 120.0) * 0.5;
    const double longest = std::max({ax, ay, az}), image = 2.0 * longest;
    segments = std::clamp(segments, 3, 256);
    const double table = fraction(gem.table, 0.05, 0.95, 57.0);
    double crown = fraction(gem.crown, 0.01, 0.95, 25.0), girdle = fraction(gem.girdle, 0.0, 0.95, 5.0);
    if (const double sum = crown + girdle; sum > 0.96) {  // パビリオンを少しは残す
        crown *= 0.96 / sum;
        girdle *= 0.96 / sum;
    }
    const Levels z{-az, -az + 2.0 * az * crown, -az + 2.0 * az * (crown + girdle), az};
    const bool heart = gem.cut == GemCut::Heart;
    const double margin = 1.5;
    Cutter c{ConvexSolid({heart ? 0.0 : -ax * margin, -ay * margin, -az * margin}, {ax * margin, ay * margin, az * margin}, longest * 1e-5),
             {0.0, 0.0, (z.top + z.bottom) * 0.5},
             {}};
    const auto brilliant = [&](const Outline& o) {
        const PlacedOutline placed = place(o, ax, ay, segments);
        c.inside = at_z(placed.center, c.inside.z);
        if (o.half) c.inside.x = ax * 0.1;
        cut_brilliant(c, placed, z, table);
    };
    switch (gem.cut) {
        case GemCut::Round: brilliant(round_outline()); break;
        case GemCut::Princess: cut_princess(c, ax, ay, z, table); break;
        case GemCut::Emerald: cut_emerald(c, ax, ay, z, table); break;
        case GemCut::Cushion: brilliant(cushion_outline()); break;
        case GemCut::Marquise: brilliant(marquise_outline()); break;
        case GemCut::Pear: brilliant(pear_outline()); break;
        case GemCut::Heart: brilliant(heart_outline()); break;
        case GemCut::Trilliant: brilliant(trilliant_outline()); break;
        case GemCut::Rose: {
            const double band = az - 2.0 * az * std::min(girdle, 0.9);
            c.inside.z = az * 0.98 - (az - band) * 0.5;
            cut_rose(c, place(round_outline(), ax, ay, segments), ax, ay, -az, band, az);
            break;
        }
        case GemCut::Briolette:
            c.inside = {};
            cut_briolette(c, ax, ay, az);
            fit(c.solid, {ax * 2.0, ay * 2.0, az * 2.0});
            break;
    }
    TriangleList out;
    emit(c, heart, image, out);
    return out;
}

TriangleList build_quartz(const QuartzShape& q, Vec3 size) {
    const DVec3 full{sane(size.x, 120.0), sane(size.y, 260.0), sane(size.z, 104.0)};
    const double image = std::max({full.x, full.y, full.z}), eps = image * 1e-5;
    const int sides = std::clamp(q.sides, kMinQuartzSides, kMaxQuartzSides);
    const int count = std::clamp(q.count, 1, kMaxQuartzCount);
    // 正多角形 (軸から面まで 1) の幅。大きさをこれで割ると、軸から面までの距離になる
    double wide = 0.0, deep = 0.0;
    for (int k = 0; k < sides; ++k) {
        const double angle = 2.0 * kPi * (k + 0.5) / sides - kPi / 2.0, r = 1.0 / std::cos(kPi / sides);
        wide = std::max(wide, r * std::abs(std::cos(angle)));
        deep = std::max(deep, r * std::abs(std::sin(angle)));
    }
    const double rx = full.x * 0.5 / wide, rz = full.z * 0.5 / deep;
    std::vector<ConvexSolid> crystals;
    crystals.reserve(static_cast<std::size_t>(count));
    crystals.push_back(make_crystal(q, 0, {rx, rz, full.y}, eps));
    fit(crystals[0], full);
    const double spread = radians(std::clamp(finite_or(q.spread, 45.0), 0.0, 85.0));
    const double floor = full.y * 0.5, thick = (rx + rz) * 0.5;
    for (int i = 1; i < count; ++i) {
        const auto rnd = [&](int use) { return random01(q.seed, i, 1000 + use); };
        const double out = std::sqrt(static_cast<double>(i) / (count - 1));  // 0 = 真ん中、1 = 一番外
        const double azimuth = i * kPi * (3.0 - std::sqrt(5.0)) + 0.6 * (rnd(0) - 0.5);  // 黄金角: どの本数でもまんべんなく並ぶ
        // 両端のものは真ん中の結晶と重なるので、内側のものも傾けて突き出させる
        const double lean = spread * (q.double_ended ? 0.4 + 0.6 * out : out) * (0.8 + 0.2 * rnd(1));
        const double grow = q.double_ended ? 0.25 + 0.25 * rnd(2) : 0.35 + 0.4 * rnd(2);
        // 根元から生えるものは外ほど短く、両端のものは真ん中の結晶から突き出る長さに
        const double height = full.y * (q.double_ended ? 0.9 + 0.4 * rnd(3) : (0.95 - 0.45 * out) * (0.7 + 0.45 * rnd(3)));
        CrystalSize s{rx * grow, rz * grow, height, 0.0};
        const double c = std::cos(lean), sn = std::sin(lean);
        if (!q.double_ended) s.root = 1.3 * std::max(wide * s.rx, deep * s.rz) * sn / c;
        ConvexSolid crystal = make_crystal(q, i, s, eps);
        const double spin = 2.0 * kPi * rnd(4), cs = std::cos(spin), ss = std::sin(spin);
        const DVec3 away{std::cos(azimuth), 0.0, std::sin(azimuth)}, beside{-away.z, 0.0, away.x};
        const double from = q.double_ended ? 0.0 : thick * 0.7 * std::sqrt(static_cast<double>(i)) * (0.8 + 0.4 * rnd(5));
        const double lift = q.double_ended ? height * 0.5 : 0.0;  // 両端は真ん中どうしを重ねる
        const DVec3 at{away.x * from, q.double_ended ? full.y * 0.2 * (rnd(5) - 0.5) : floor, away.z * from};
        crystal.transform([&](DVec3 v) {
            const DVec3 t{v.x * cs - v.z * ss, v.y + lift, v.x * ss + v.z * cs};
            const double u = dot(t, away), w = dot(t, beside), up = -t.y;
            const double u2 = u * c + up * sn, up2 = up * c - u * sn;
            return at + away * u2 + beside * w + DVec3{0.0, -up2, 0.0};
        });
        if (!q.double_ended) crystal.cut({0.0, 1.0, 0.0}, floor, 1 << 20);
        if (!crystal.empty()) crystals.push_back(std::move(crystal));
    }
    TriangleList out;
    if (crystals.size() > 1 && emit_union(crystals, image, out)) return out;
    out.clear();
    for (const ConvexSolid& s : crystals) emit_flat(s, image, out);
    return out;
}

}  // namespace scene3d
