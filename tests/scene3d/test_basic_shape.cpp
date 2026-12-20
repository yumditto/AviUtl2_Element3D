#include <doctest.h>

#include <cmath>

#include "../test_helpers.hpp"
#include "camera_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/basic_shape.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"

using namespace scene3d;
using text3d::TriangleList;

namespace {

constexpr double kPi = 3.14159265358979;

TriangleList triangles(const BasicShape& s) {
    const text3d::TextMesh m = build_basic_shape_mesh(s);
    REQUIRE(m.glyphs.size() == 1);
    return m.glyphs[0].walls;
}

BasicShape make(BasicShapeKind kind, text3d::Vec3 size, float roundness = 0.0f) {
    BasicShape s;
    s.kind = kind;
    s.size = size;
    s.roundness = roundness;
    s.segments = 96;
    s.rings = 48;
    return s;
}

// 閉じた立体で、頂点の順・法線の向きが文字と同じ規約か。体積を返す (規約上、符号付き体積は負)
double check_solid(const BasicShape& s) {
    const TriangleList t = triangles(s);
    REQUIRE_FALSE(t.empty());
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    for (const text3d::MeshVertex& v : t) {
        CHECK(text3d::length(v.normal) == doctest::Approx(1.0f).epsilon(1e-3));
        // 法線は外向き (中心から頂点への向きと同じ側。円環は輪の芯から)
        if (s.kind != BasicShapeKind::Torus && s.kind != BasicShapeKind::Plane && text3d::length(v.pos) > 1.0f) {
            CHECK(text3d::dot(v.normal, v.pos) > 0.0f);
        }
    }
    return -text3d::test::signed_volume(t);
}

}  // namespace

TEST_CASE("基本図形: 立方体は閉じた立体で、大きさと体積が合う (角の丸みあり・なし)") {
    const BasicShape box = make(BasicShapeKind::Box, {200.0f, 100.0f, 50.0f});
    CHECK(check_solid(box) == doctest::Approx(200.0 * 100.0 * 50.0).epsilon(1e-4));
    const text3d::TextMesh m = build_basic_shape_mesh(box);
    CHECK(m.bounds.min.x == doctest::Approx(-100.0f));
    CHECK(m.bounds.max.y == doctest::Approx(50.0f));
    CHECK(m.bounds.max.z == doctest::Approx(25.0f));
    CHECK(m.triangle_count == 12);

    // 角の丸み r: 体積 = 箱 − 削れた分 (辺の 1/4 円柱 + 角の 1/8 球)
    const float r = 10.0f;
    BasicShape round = make(BasicShapeKind::Box, {200.0f, 100.0f, 50.0f}, r);
    round.round_segments = 16;
    const double a = 200.0 - 2 * r, b = 100.0 - 2 * r, c = 50.0 - 2 * r;
    const double expect = a * b * c + 2 * r * (a * b + b * c + c * a) + kPi * r * r * (a + b + c) + 4.0 / 3.0 * kPi * r * r * r;
    CHECK(check_solid(round) == doctest::Approx(expect).epsilon(2e-3));
    const text3d::TextMesh rm = build_basic_shape_mesh(round);
    CHECK(rm.bounds.max.x == doctest::Approx(100.0f));
    // 丸みは短い辺の半分まで (それより大きい値は縮める)
    CHECK(check_solid(make(BasicShapeKind::Box, {200.0f, 100.0f, 50.0f}, 999.0f)) > 0.0);
}

TEST_CASE("基本図形: 球・円柱・円錐・円環の体積が式に近い") {
    CHECK(check_solid(make(BasicShapeKind::Sphere, {200.0f, 100.0f, 60.0f})) ==
          doctest::Approx(4.0 / 3.0 * kPi * 100.0 * 50.0 * 30.0).epsilon(5e-3));
    CHECK(check_solid(make(BasicShapeKind::Cylinder, {100.0f, 300.0f, 100.0f})) ==
          doctest::Approx(kPi * 50.0 * 50.0 * 300.0).epsilon(2e-3));
    CHECK(check_solid(make(BasicShapeKind::Cylinder, {100.0f, 300.0f, 100.0f}, 20.0f)) <
          kPi * 50.0 * 50.0 * 300.0);
    CHECK(check_solid(make(BasicShapeKind::Cone, {100.0f, 300.0f, 100.0f})) ==
          doctest::Approx(kPi * 50.0 * 50.0 * 300.0 / 3.0).epsilon(2e-3));
    CHECK(check_solid(make(BasicShapeKind::Cone, {100.0f, 300.0f, 100.0f}, 15.0f)) <
          kPi * 50.0 * 50.0 * 300.0 / 3.0);
    // 円環: 外の直径 200、太さ 40 → 芯の半径 80、輪の半径 20
    CHECK(check_solid(make(BasicShapeKind::Torus, {200.0f, 200.0f, 40.0f})) ==
          doctest::Approx(2.0 * kPi * kPi * 80.0 * 20.0 * 20.0).epsilon(5e-3));
}

TEST_CASE("基本図形: 円柱は y が軸、円錐の先は上 (-y)、円環と平面はカメラ (-z) を向く") {
    const text3d::TextMesh cyl = build_basic_shape_mesh(make(BasicShapeKind::Cylinder, {100.0f, 300.0f, 60.0f}));
    CHECK(cyl.bounds.min.y == doctest::Approx(-150.0f));
    CHECK(cyl.bounds.max.x == doctest::Approx(50.0f));
    CHECK(cyl.bounds.max.z == doctest::Approx(30.0f).epsilon(1e-3));
    const TriangleList cone = triangles(make(BasicShapeKind::Cone, {100.0f, 300.0f, 100.0f}));
    float top_width = 0.0f;
    for (const auto& v : cone) {
        if (v.pos.y < -149.0f) top_width = std::max(top_width, std::abs(v.pos.x));
    }
    CHECK(top_width < 1e-3f);  // 上は点
    const text3d::TextMesh torus = build_basic_shape_mesh(make(BasicShapeKind::Torus, {200.0f, 200.0f, 40.0f}));
    CHECK(torus.bounds.max.x == doctest::Approx(100.0f).epsilon(1e-3));
    CHECK(torus.bounds.max.z == doctest::Approx(20.0f).epsilon(1e-3));
    // 平面: 表 (-z を向く) と裏の 2 枚
    const BasicShape plane = make(BasicShapeKind::Plane, {300.0f, 200.0f, 0.0f});
    const TriangleList p = triangles(plane);
    CHECK(p.size() == 12);
    text3d::test::check_triangle_winding(p);
    int front = 0;
    for (std::size_t i = 0; i < p.size(); i += 3) front += p[i].normal.z < 0.0f ? 1 : 0;
    CHECK(front == 2);
    CHECK(p[0].normal.z == doctest::Approx(-1.0f));
}

TEST_CASE("基本図形: 文字の効果を当てない印 (文字ではない) と鍵") {
    const text3d::TextMesh m = build_basic_shape_mesh(make(BasicShapeKind::Sphere, {100.0f, 100.0f, 100.0f}));
    for (const auto& v : m.glyphs[0].walls) CHECK(v.letter == text3d::kNoLetter);
    BasicShape a = make(BasicShapeKind::Box, {100.0f, 100.0f, 100.0f});
    BasicShape b = a;
    CHECK(basic_shape_key(a) == basic_shape_key(b));
    b.roundness = 5.0f;
    CHECK(basic_shape_key(a) != basic_shape_key(b));
    // 壊れた値でも作れる
    BasicShape bad = a;
    bad.size = {std::nanf(""), -50.0f, 0.0f};
    bad.segments = -3;
    CHECK_FALSE(build_basic_shape_mesh(bad).empty());
}

TEST_CASE("基本図形: シーンデータに書いて読み戻せ、形の作り置きで作られる") {
    Scene s = test::stage_without_camera();
    Object o;
    o.id = make_unique_id(s, "o");
    o.name = "球";
    o.type = ObjectType::Shape;
    o.shape = make(BasicShapeKind::Torus, {300.0f, 200.0f, 50.0f}, 0.0f);
    o.shape.round_segments = 3;
    s.objects.push_back(o);
    Scene back;
    const LoadResult r = parse_scene(write_scene(s), back);
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(r.warnings.empty());
    REQUIRE(back.objects.size() == 1);
    const Object& b = back.objects[0];
    CHECK(b.type == ObjectType::Shape);
    CHECK(b.shape.kind == BasicShapeKind::Torus);
    CHECK(b.shape.size.y == doctest::Approx(200.0f));
    CHECK(b.shape.segments == 96);
    CHECK(b.shape.round_segments == 3);
    CHECK_FALSE(b.shape.size_link);
    CHECK(write_scene(back) == write_scene(s));
    CHECK(write_scene(s).find("size_link") == std::string::npos);  // オフなら書かない (前の版と同じ文字)

    // 大きさのリンク (M2-11): オンなら書いて読み戻せる。形の鍵には入らない (作り直さない)
    {
        Scene linked = s;
        linked.objects[0].shape.size_link = true;
        Scene lb;
        REQUIRE(parse_scene(write_scene(linked), lb).ok);
        CHECK(lb.objects[0].shape.size_link);
        CHECK(basic_shape_key(linked.objects[0].shape) == basic_shape_key(s.objects[0].shape));
    }

    // 大きさ・丸みはキーを打てる
    s.animation.push_back(Track{o.id + ".shape.size", {Key{0.0, {100.0f, 100.0f, 100.0f}, Ease::Linear, {}, {}},
                                                       Key{1.0, {300.0f, 100.0f, 100.0f}, Ease::Linear, {}, {}}}});
    CHECK(validate(s).empty());
    CHECK(evaluate(s, 0.5).objects[0].shape.size.x == doctest::Approx(200.0f));

    // 形の作り置き: 同じ値なら作り直さない
    struct NoFonts : GlyphSourceFactory {
        std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
    } fonts;
    ShapeBuilder builder;
    const auto first = builder.get(o, ShapeQuality::Final, fonts);
    REQUIRE(first.get() != nullptr);  // shared_ptr のままでは MSVC で doctest が文字にできない
    CHECK(first->ok);
    CHECK(builder.get(o, ShapeQuality::Draft, fonts)->version == first->version);
    CHECK(builder.built == 1);
    o.shape.size.x = 400.0f;
    CHECK(builder.get(o, ShapeQuality::Final, fonts)->version != first->version);
    CHECK(builder.built == 2);
}
