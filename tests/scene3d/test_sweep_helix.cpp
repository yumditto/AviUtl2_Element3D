// スイープの奥行き・巻き数 (12/22 螺旋)
#include <doctest.h>

#include <algorithm>
#include <cmath>

#include "../test_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/boolean.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/sweep.hpp"

using namespace scene3d;
using text3d::MeshVertex;
using text3d::TriangleList;
using text3d::Vec2;
using text3d::Vec3;

namespace {

constexpr double kPi = 3.14159265358979;

PathContour line(std::initializer_list<Vec2> pts, bool closed = false) {
    PathContour c;
    c.closed = closed;
    for (const Vec2 p : pts) c.points.push_back({p, {}, {}, false});
    return c;
}

SweepParams tube(ProfilePath rail, float radius) {
    SweepParams p;
    p.section_kind = SweepSectionKind::Circle;
    p.radius = radius;
    p.rail = std::move(rail);
    return p;
}

// 点 p から、a を通り向き d (単位) の直線までの距離
float distance_to_line(Vec3 p, Vec3 a, Vec3 d) {
    const Vec3 v = p - a;
    return text3d::length(v - d * text3d::dot(v, d));
}

}  // namespace

TEST_CASE("スイープの奥行き: まっすぐなレールは奥へ傾いた管 (断面は進む向きに垂直・法線は外向き)") {
    // (0,0) → (100,0) を進む間に奥へ 100: 軸は (0,0,0) → (100,0,100)
    SweepParams p = tube({line({{0.0f, 0.0f}, {100.0f, 0.0f}})}, 10.0f);
    p.depth = 100.0f;
    const text3d::TextMesh m = build_sweep_mesh(p, 0.05f);
    REQUIRE(m.glyphs.size() == 2);  // まわり + 両端の切り口
    const Vec3 axis = text3d::normalize(Vec3{1.0f, 0.0f, 1.0f});
    const TriangleList t = text3d::concat_triangles(m);
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    // 体積: 断面 (π r²) × 3D の長さ (100√2)。円は折れ線なので少し小さい
    CHECK(-text3d::test::signed_volume(t) == doctest::Approx(kPi * 100.0 * 100.0 * std::sqrt(2.0)).epsilon(5e-3));
    for (const MeshVertex& v : m.glyphs[0].walls) {
        CHECK(distance_to_line(v.pos, {0.0f, 0.0f, 0.0f}, axis) == doctest::Approx(10.0f).epsilon(1e-3));
        CHECK(text3d::dot(v.normal, axis) == doctest::Approx(0.0f).scale(1.0));
        const Vec3 out = v.pos - axis * text3d::dot(v.pos, axis);
        CHECK(text3d::dot(v.normal, text3d::normalize(out)) == doctest::Approx(1.0f).epsilon(1e-2));
    }
    // 切り口は 3D の進む向き
    for (const MeshVertex& v : m.glyphs[1].walls) CHECK(std::abs(text3d::dot(v.normal, axis)) == doctest::Approx(1.0f));
    // UV: u はレールに沿った 3D の長さ (画像 1 枚 = 断面の線の長さ)
    float umax = 0.0f;
    for (const MeshVertex& v : m.glyphs[0].walls) umax = std::max(umax, v.uv.x);
    CHECK(umax == doctest::Approx(100.0 * std::sqrt(2.0) / (2.0 * kPi * 10.0)).epsilon(2e-2));
}

TEST_CASE("スイープの巻き数: 円のレール + 巻き数 + 奥行き = 螺旋 (端は切り口・大きさ)") {
    // 半径 200 の輪 (正方形でなく多角形で近い円)、3 周、1 周で奥へ 100
    ProfilePath rail;
    PathContour c;
    c.closed = true;
    for (int i = 0; i < 64; ++i) {
        const float a = static_cast<float>(i) * 2.0f * static_cast<float>(kPi) / 64.0f;
        c.points.push_back({{200.0f * std::cos(a), 200.0f * std::sin(a)}, {}, {}, false});
    }
    rail.push_back(c);
    SweepParams p = tube(rail, 20.0f);
    p.turns = 3.0f;
    p.depth = 100.0f;
    const text3d::TextMesh m = build_sweep_mesh(p, 0.1f);
    REQUIRE(m.glyphs.size() == 2);  // 一周でつながらないので切り口がある
    CHECK(m.bounds.min.z == doctest::Approx(-20.0f).epsilon(2e-2));
    CHECK(m.bounds.max.z == doctest::Approx(320.0f).epsilon(2e-2));
    CHECK(m.bounds.max.x == doctest::Approx(220.0f).epsilon(1e-2));
    CHECK(m.bounds.min.y == doctest::Approx(-220.0f).epsilon(1e-2));
    const TriangleList t = text3d::concat_triangles(m);
    CHECK(text3d::test::is_closed_manifold(t));
    // 体積 ≒ 断面 × 3D の長さ (3 周 × √((2π200)² + 100²))
    const double lap = std::sqrt(std::pow(2.0 * kPi * 200.0, 2.0) + 100.0 * 100.0);
    CHECK(-text3d::test::signed_volume(t) == doctest::Approx(kPi * 400.0 * 3.0 * lap).epsilon(2e-2));

    // 1.5 周: 半分で終わる (奥行きは 150)
    p.turns = 1.5f;
    const text3d::TextMesh half = build_sweep_mesh(p, 0.1f);
    CHECK(half.bounds.max.z == doctest::Approx(170.0f).epsilon(2e-2));
    // 奥行き 0 でも巻き数があれば重なった輪 (つながらない)。巻き数 1・奥行き 0 は今まで通り輪でつながる
    p.depth = 0.0f;
    p.turns = 1.0f;
    CHECK(build_sweep_mesh(p, 0.1f).glyphs.size() == 1);
    p.turns = 2.0f;
    CHECK(build_sweep_mesh(p, 0.1f).glyphs.size() == 2);
}

TEST_CASE("スイープの奥行き・巻き数: 初めの値なら形の鍵・シーンデータは前と同じ。キーを打てる") {
    Scene scene;
    const std::string id = add_sweep(scene);
    Object& o = scene.objects.back();
    CHECK(o.sweep.depth == 0.0f);
    CHECK(o.sweep.turns == 1.0f);
    std::string k0;
    append_sweep_key(k0, make_sweep_shape_request(o, ShapeQuality::Final).params);
    CHECK(k0.find('Z') == std::string::npos);
    std::string text = write_scene(scene);
    CHECK(text.find("\"depth\"") == std::string::npos);
    CHECK(text.find("\"turns\"") == std::string::npos);

    o.sweep.depth = 120.0f;
    o.sweep.turns = 2.5f;
    std::string k1;
    append_sweep_key(k1, make_sweep_shape_request(o, ShapeQuality::Final).params);
    CHECK(k1 != k0);
    text = write_scene(scene);
    Scene back;
    REQUIRE(parse_scene(text, back).ok);
    CHECK(back.objects.at(0).sweep.depth == 120.0f);
    CHECK(back.objects.at(0).sweep.turns == 2.5f);

    // 巻き数は 1〜100 に収める
    o.sweep.turns = 0.2f;
    CHECK(make_sweep_shape_request(o, ShapeQuality::Final).params.turns == 1.0f);

    for (const char* name : {".sweep.depth", ".sweep.turns"}) {
        const PropertyInfo info = property_info(back, id + name);
        CHECK(info.dims == 1);
        CHECK(info.affects_shape);
        const std::vector<std::string> props = list_properties(back);
        CHECK(std::find(props.begin(), props.end(), id + name) != props.end());
    }
}

TEST_CASE("螺旋を足す: 円の断面・円のレール・4 周・閉じた立体") {
    Scene scene;
    const std::string id = add_helix(scene);
    const Object& o = scene.objects.back();
    CHECK(o.id == id);
    CHECK(o.type == ObjectType::Sweep);
    CHECK(o.name == "螺旋");
    CHECK(o.sweep.section_kind == SweepSectionKind::Circle);
    CHECK(o.sweep.turns == 4.0f);
    CHECK(o.sweep.depth == 80.0f);
    const SweepShapeRequest r = make_sweep_shape_request(o, ShapeQuality::Final);
    const text3d::TextMesh m = build_sweep_mesh(r.params, r.curve_tolerance);
    REQUIRE(m.glyphs.size() == 2);
    CHECK(text3d::test::is_closed_manifold(text3d::concat_triangles(m)));
    CHECK(m.bounds.min.z == doctest::Approx(-16.0f).epsilon(2e-2));
    CHECK(m.bounds.max.z == doctest::Approx(4.0f * 80.0f + 16.0f).epsilon(2e-2));
    CHECK(m.bounds.max.x == doctest::Approx(176.0f).epsilon(1e-2));
}

namespace {

// 形の頂点の法線と、まわりの三角形の面の向きの差の最大 (度)。面の向きは頂点ごとに面積の重みで合わせる
float worst_normal_angle(const text3d::ExtrudedGlyph& g) {
    std::vector<Vec3> sum(g.walls.size());
    for (std::size_t i = 0; i + 2 < g.indices.size(); i += 3) {
        const Vec3 a = g.walls[g.indices[i]].pos, b = g.walls[g.indices[i + 1]].pos, c = g.walls[g.indices[i + 2]].pos;
        const Vec3 n = text3d::cross(c - a, b - a);
        for (int k = 0; k < 3; ++k) {
            Vec3& q = sum[g.indices[i + static_cast<std::size_t>(k)]];
            q = q + n;
        }
    }
    float worst = 1.0f;
    for (std::size_t i = 0; i < sum.size(); ++i) {
        if (text3d::length(sum[i]) < 1e-3f) continue;
        worst = std::min(worst, text3d::dot(text3d::normalize(sum[i]), g.walls[i].normal));
    }
    return std::acos(std::clamp(worst, -1.0f, 1.0f)) * 180.0f / static_cast<float>(kPi);
}

// 奥行き z の所の、螺旋の軸 (x = y = 0) からの距離の範囲
struct Reach {
    float lo = 1e9f, hi = 0.0f;
};
Reach reach_at(const text3d::TextMesh& m, float z, float half) {
    Reach r;
    for (const MeshVertex& v : m.glyphs[0].walls) {
        if (std::abs(v.pos.z - z) > half) continue;
        const float d = std::hypot(v.pos.x, v.pos.y);
        r.lo = std::min(r.lo, d);
        r.hi = std::max(r.hi, d);
    }
    return r;
}

}  // namespace

TEST_CASE("巻く半径の倍率: 始め・終わりの範囲で比例して変わり、間は 1。範囲が重なる所は掛け合わせる") {
    SweepParams p;
    CHECK(sweep_coil_factor(p, 0.0f) == 1.0f);
    CHECK(sweep_coil_factor(p, 1.0f) == 1.0f);
    p.coil_start = 0.0f;
    p.coil_end = 20.0f;
    p.coil_start_range = 25.0f;
    p.coil_end_range = 50.0f;
    CHECK(sweep_coil_factor(p, 0.0f) == 0.0f);
    CHECK(sweep_coil_factor(p, 0.125f) == doctest::Approx(0.5f));
    CHECK(sweep_coil_factor(p, 0.25f) == doctest::Approx(1.0f));
    CHECK(sweep_coil_factor(p, 0.4f) == doctest::Approx(1.0f));
    CHECK(sweep_coil_factor(p, 0.75f) == doctest::Approx(0.6f));
    CHECK(sweep_coil_factor(p, 1.0f) == doctest::Approx(0.2f));
    p.coil_start_range = p.coil_end_range = 100.0f;
    CHECK(sweep_coil_factor(p, 0.5f) == doctest::Approx(0.5f * 0.6f));
}

TEST_CASE("巻く半径: 終わりを 0・長さ 100% にすると円すい (奥行き・断面の太さは変わらない)") {
    Scene scene;
    add_helix(scene);
    Object& o = scene.objects.back();
    o.sweep.coil_end = 0.0f;
    o.sweep.coil_end_range = 100.0f;
    const SweepShapeRequest r = make_sweep_shape_request(o, ShapeQuality::Final);
    const text3d::TextMesh m = build_sweep_mesh(r.params, r.curve_tolerance);
    REQUIRE(m.glyphs.size() == 2);
    CHECK(text3d::test::is_closed_manifold(text3d::concat_triangles(m)));
    // 半径 160 の輪 4 周・1 周で奥へ 80: 奥行き z の所の輪の半径は 160 × (1 - z / 320)、管の半径は 16
    // (円すいの面が 160 / 320 だけ傾いているので、同じ z で一番外・内の点は 16 × √(1 + 0.5²) 離れる)
    const float tube = 16.0f * std::sqrt(1.25f);
    for (const float z : {80.0f, 160.0f, 240.0f}) {
        const Reach q = reach_at(m, z, 1.5f);
        const float ring = 160.0f * (1.0f - z / 320.0f);
        CHECK(q.hi == doctest::Approx(ring + tube).epsilon(3e-2));
        CHECK(q.lo == doctest::Approx(ring - tube).epsilon(6e-2));
    }
    CHECK(m.bounds.max.z == doctest::Approx(4.0f * 80.0f).epsilon(6e-2));

    // 法線は面の向きに合う (中心で管が自分と重なる所は除いて、終わりの 30% を切る。一番ずれるのは片側にしか面が無い
    // 切り口の輪で、縮めない螺旋でも 5.8 度)
    SweepParams cut = r.params;
    cut.end = 70.0f;
    CHECK(worst_normal_angle(build_sweep_mesh(cut, r.curve_tolerance).glyphs[0]) < 7.0f);
    // 範囲 (終わり) で切っても、残った所の形は動かない
    const Reach half = reach_at(build_sweep_mesh(cut, r.curve_tolerance), 160.0f, 1.5f);
    CHECK(half.hi == doctest::Approx(80.0f + tube).epsilon(3e-2));
}

TEST_CASE("巻く半径: 始めと終わりを 0 にすると真ん中が太い形、奥行き 0 なら平らなうずまき") {
    Scene scene;
    add_helix(scene);
    Object& o = scene.objects.back();
    o.sweep.coil_start = 0.0f;
    o.sweep.coil_end = 0.0f;
    SweepShapeRequest r = make_sweep_shape_request(o, ShapeQuality::Final);
    const text3d::TextMesh spindle = build_sweep_mesh(r.params, r.curve_tolerance);
    CHECK(text3d::test::is_closed_manifold(text3d::concat_triangles(spindle)));
    CHECK(reach_at(spindle, 160.0f, 3.0f).hi == doctest::Approx(176.0f).epsilon(3e-2));
    // 半分の所は半径 80 (面の傾きは 45 度)
    const float side = 80.0f + 16.0f * std::sqrt(2.0f);
    CHECK(reach_at(spindle, 80.0f, 1.5f).hi == doctest::Approx(side).epsilon(3e-2));
    CHECK(reach_at(spindle, 240.0f, 1.5f).hi == doctest::Approx(side).epsilon(3e-2));

    // うずまき: 平ら (z は管の太さだけ)。4 周で 160 縮むので輪の間は 40
    o.sweep.coil_start = 100.0f;
    o.sweep.coil_end_range = 100.0f;
    o.sweep.depth = 0.0f;
    r = make_sweep_shape_request(o, ShapeQuality::Final);
    const text3d::TextMesh flat = build_sweep_mesh(r.params, r.curve_tolerance);
    CHECK(text3d::test::is_closed_manifold(text3d::concat_triangles(flat)));
    CHECK(flat.bounds.min.z == doctest::Approx(-16.0f).epsilon(1e-2));
    CHECK(flat.bounds.max.z == doctest::Approx(16.0f).epsilon(1e-2));
    CHECK(flat.bounds.max.x <= 176.5f);
    CHECK(flat.bounds.max.x > 165.0f);
}

TEST_CASE("巻く半径: 終わりの大きさも 0 にした先の尖った形も閉じた立体") {
    Scene scene;
    add_helix(scene);
    Object& o = scene.objects.back();
    o.sweep.coil_end_range = 100.0f;
    o.sweep.scale = 0.0f;
    for (const float coil_start : {0.0f, 100.0f}) {
        for (const float coil_end : {0.0f, 100.0f}) {
            for (const bool round_ends : {false, true}) {
                CAPTURE(coil_start);
                CAPTURE(coil_end);
                CAPTURE(round_ends);
                o.sweep.coil_start = coil_start;
                o.sweep.coil_end = coil_end;
                o.sweep.round_ends = round_ends;
                const SweepShapeRequest r = make_sweep_shape_request(o, ShapeQuality::Final);
                const text3d::TextMesh m = build_sweep_mesh(r.params, r.curve_tolerance);
                CHECK(text3d::test::is_closed_manifold(text3d::concat_triangles(m)));
                CHECK(is_closed_solid(m));
            }
        }
    }
}

TEST_CASE("巻く半径: 四角いレール・四角い断面・ねじり。まっすぐな辺も分けて曲げる・法線は面に合う・閉じた立体") {
    SweepParams p;
    p.section = {line({{-12.0f, -12.0f}, {12.0f, -12.0f}, {12.0f, 12.0f}, {-12.0f, 12.0f}}, true)};
    p.rail = {line({{100.0f, 50.0f}, {500.0f, 50.0f}, {500.0f, 450.0f}, {100.0f, 450.0f}}, true)};
    p.turns = 3.0f;
    p.depth = 90.0f;
    p.coil_end = 40.0f;
    p.coil_end_range = 100.0f;
    const text3d::TextMesh m = build_sweep_mesh(p, 0.1f);
    CHECK(text3d::test::is_closed_manifold(text3d::concat_triangles(m)));
    // 角の近くは断面の向きの差で少しずれる (縮めなくても 3 度・ねじると 16 度)。裏返った面 (90 度〜) が無いこと
    CHECK(worst_normal_angle(m.glyphs[0]) < 20.0f);
    // 中心は四角の真ん中 (300, 250)。終わりの切り口は中心から (200, 200) の 40% の所
    Vec3 mid{};
    std::size_t n = 0;
    for (const MeshVertex& v : m.glyphs[1].walls) {
        if (v.pos.z < 200.0f) continue;
        mid = mid + v.pos;
        ++n;
    }
    REQUIRE(n > 0);
    mid = mid * (1.0f / static_cast<float>(n));
    CHECK(mid.x == doctest::Approx(300.0f - 80.0f).epsilon(3e-2));
    CHECK(mid.y == doctest::Approx(250.0f - 80.0f).epsilon(3e-2));

    p.twist = 720.0f;
    const text3d::TextMesh twisted = build_sweep_mesh(p, 0.1f);
    CHECK(text3d::test::is_closed_manifold(text3d::concat_triangles(twisted)));
    CHECK(worst_normal_angle(twisted.glyphs[0]) < 45.0f);

    // 開いた線では使わない
    SweepParams open = p;
    open.rail = {line({{0.0f, 0.0f}, {300.0f, 0.0f}})};
    SweepParams plain = open;
    plain.coil_end = 100.0f;
    CHECK(build_sweep_mesh(open, 0.1f).bounds.max.x == build_sweep_mesh(plain, 0.1f).bounds.max.x);
    CHECK(build_sweep_mesh(open, 0.1f).triangle_count == build_sweep_mesh(plain, 0.1f).triangle_count);
}

TEST_CASE("巻く半径: 初めの値なら鍵・シーンデータは前と同じ。保存・範囲・キー") {
    Scene scene;
    const std::string id = add_helix(scene);
    Object& o = scene.objects.back();
    const auto key = [&] { return make_sweep_shape_request(o, ShapeQuality::Final).key; };
    const std::string k0 = key();
    CHECK(write_scene(scene).find("coil") == std::string::npos);
    // 半径が 100% のままなら、長さを変えても同じ形
    o.sweep.coil_end_range = 80.0f;
    CHECK(key() == k0);
    o.sweep.coil_start = 30.0f;
    o.sweep.coil_end = 10.0f;
    o.sweep.coil_start_range = 20.0f;
    CHECK(key() != k0);
    Scene back;
    REQUIRE(parse_scene(write_scene(scene), back).ok);
    const SweepProps& w = back.objects.at(0).sweep;
    CHECK(w.coil_start == 30.0f);
    CHECK(w.coil_end == 10.0f);
    CHECK(w.coil_start_range == 20.0f);
    CHECK(w.coil_end_range == 80.0f);

    o.sweep.coil_end = -5.0f;
    o.sweep.coil_start_range = 0.0f;
    const SweepParams clamped = make_sweep_shape_request(o, ShapeQuality::Final).params;
    CHECK(clamped.coil_end == 0.0f);
    CHECK(clamped.coil_start_range == kMinSweepCoilRange);

    const std::vector<std::string> props = list_properties(back);
    for (const char* name : {".sweep.coil_start", ".sweep.coil_end", ".sweep.coil_start_range", ".sweep.coil_end_range"}) {
        const PropertyInfo info = property_info(back, id + name);
        CHECK(info.dims == 1);
        CHECK(info.affects_shape);
        CHECK(std::find(props.begin(), props.end(), id + name) != props.end());
    }
}
