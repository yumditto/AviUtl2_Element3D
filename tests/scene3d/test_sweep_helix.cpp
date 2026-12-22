// スイープの奥行き・巻き数 (12/22 螺旋)
#include <doctest.h>

#include <algorithm>
#include <cmath>

#include "../test_helpers.hpp"
#include "scene3d/animation.hpp"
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
