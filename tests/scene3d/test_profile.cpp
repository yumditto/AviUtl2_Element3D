#include <doctest.h>

#include <algorithm>
#include <cmath>

#include "../test_helpers.hpp"
#include "shape_string_maker.hpp"
#include "material_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/profile.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"

using namespace scene3d;
using text3d::Outline;

namespace {

constexpr double kPi = 3.14159265358979;

// 塗る面積 (外の輪郭は正、穴は負で足す)
double area(const Outline& o) {
    double a = 0.0;
    for (const text3d::Contour& c : o.contours) a += text3d::signed_area(c);
    return a;
}

struct Box2 {
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
};
Box2 bounds(const Outline& o) {
    Box2 b;
    for (const text3d::Contour& c : o.contours) {
        for (const text3d::Vec2& p : c) {
            b.x0 = std::min(b.x0, p.x);
            b.y0 = std::min(b.y0, p.y);
            b.x1 = std::max(b.x1, p.x);
            b.y1 = std::max(b.y1, p.y);
        }
    }
    return b;
}

ProfileParams make(ProfileKind kind, float w, float h) {
    ProfileParams p;
    p.kind = kind;
    p.width = w;
    p.height = h;
    return p;
}

Object extrude_object(ProfileKind kind, text3d::Vec3 size) {
    Object o;
    o.id = "o1";
    o.type = ObjectType::Extrude;
    o.extrude = default_extrude(kind);
    o.extrude.size = size;
    return o;
}

}  // namespace

TEST_CASE("押し出しの 2D の形: 長方形・楕円・ハートは幅 × 高さに収まり、面積が合う") {
    const Outline rect = build_profile_outline(make(ProfileKind::Rectangle, 200.0f, 100.0f), 0.1f);
    REQUIRE(rect.contours.size() == 1);
    CHECK(area(rect) == doctest::Approx(200.0 * 100.0).epsilon(1e-4));
    Box2 b = bounds(rect);
    CHECK(b.x0 == doctest::Approx(-100.0f));
    CHECK(b.y1 == doctest::Approx(50.0f));

    const Outline ell = build_profile_outline(make(ProfileKind::Ellipse, 200.0f, 100.0f), 0.05f);
    CHECK(area(ell) == doctest::Approx(kPi * 100.0 * 50.0).epsilon(2e-3));
    b = bounds(ell);
    CHECK(b.y0 == doctest::Approx(-50.0f).epsilon(1e-3));

    const Outline heart = build_profile_outline(make(ProfileKind::Heart, 240.0f, 220.0f), 0.1f);
    REQUIRE(heart.contours.size() == 1);
    b = bounds(heart);
    CHECK(b.x0 == doctest::Approx(-120.0f).epsilon(1e-3));
    CHECK(b.x1 == doctest::Approx(120.0f).epsilon(1e-3));
    CHECK(b.y0 == doctest::Approx(-110.0f).epsilon(1e-3));
    CHECK(b.y1 == doctest::Approx(110.0f).epsilon(1e-3));
    CHECK(area(heart) > 0.5 * 240.0 * 220.0);
}

TEST_CASE("押し出しの 2D の形: 多角形・星は外接円に乗り、外接円の中心が原点") {
    ProfileParams hex = make(ProfileKind::Polygon, 200.0f, 200.0f);
    hex.sides = 6;
    const Outline h = build_profile_outline(hex, 0.1f);
    CHECK(area(h) == doctest::Approx(1.5 * std::sqrt(3.0) * 100.0 * 100.0).epsilon(1e-4));
    ProfileParams star = make(ProfileKind::Star, 200.0f, 200.0f);
    star.sides = 5;
    star.inner = 40.0f;
    const Outline s = build_profile_outline(star, 0.1f);
    REQUIRE(s.contours.size() == 1);
    CHECK(s.contours[0].size() == 10);
    const Box2 b = bounds(s);
    CHECK(b.y0 == doctest::Approx(-100.0f));  // 一番上の頂点が外接円の上
    CHECK(b.y1 < 90.0f);                      // 下は外接円より内側 (5 角)
    // 星の面積 = 10 個の三角形 (中心・外の頂点・内の頂点)
    const double tri = 0.5 * 100.0 * 40.0 * std::sin(kPi / 5.0);
    CHECK(area(s) == doctest::Approx(10.0 * tri).epsilon(1e-4));
}

TEST_CASE("押し出しの 2D の形: 角の丸め") {
    ProfileParams p = make(ProfileKind::Rectangle, 200.0f, 100.0f);
    p.corner = 20.0f;
    const Outline r = build_profile_outline(p, 0.01f);
    REQUIRE(r.contours.size() == 1);
    // 4 つの角が半径 20 の 1/4 円になる
    CHECK(area(r) == doctest::Approx(200.0 * 100.0 - (4.0 - kPi) * 20.0 * 20.0).epsilon(1e-4));
    const Box2 b = bounds(r);
    CHECK(b.x0 == doctest::Approx(-100.0f).epsilon(1e-3));
    CHECK(b.y0 == doctest::Approx(-50.0f).epsilon(1e-3));

    // 大きすぎる丸めは短い辺の半分まで (正方形 → 円)
    ProfileParams sq = make(ProfileKind::Rectangle, 100.0f, 100.0f);
    sq.corner = 1000.0f;
    CHECK(area(build_profile_outline(sq, 0.01f)) == doctest::Approx(kPi * 50.0 * 50.0).epsilon(1e-3));

    // 星: 出た角は面積が減り、凹んだ角は増える。合わせて形は 1 つのまま、外接円の中
    ProfileParams star = make(ProfileKind::Star, 200.0f, 200.0f);
    const double sharp = area(build_profile_outline(star, 0.05f));
    star.corner = 6.0f;
    const Outline rs = build_profile_outline(star, 0.05f);
    REQUIRE(rs.contours.size() == 1);
    CHECK(area(rs) != doctest::Approx(sharp).epsilon(1e-3));
    for (const text3d::Vec2& v : rs.contours[0]) CHECK(text3d::length(v) <= 100.0f + 1e-3f);

    // 楕円は角が無いので変わらない
    ProfileParams e = make(ProfileKind::Ellipse, 200.0f, 100.0f);
    const double before = area(build_profile_outline(e, 0.1f));
    e.corner = 30.0f;
    CHECK(area(build_profile_outline(e, 0.1f)) == doctest::Approx(before));
}

TEST_CASE("押し出しの 2D の形: 枠は外から太さだけ残して中を抜く") {
    ProfileParams p = make(ProfileKind::Rectangle, 200.0f, 100.0f);
    p.frame = 10.0f;
    const Outline f = build_profile_outline(p, 0.1f);
    REQUIRE(f.contours.size() == 2);
    CHECK(area(f) == doctest::Approx(200.0 * 100.0 - 180.0 * 80.0).epsilon(1e-4));
    // 外と穴で向きが逆
    CHECK(text3d::signed_area(f.contours[0]) * text3d::signed_area(f.contours[1]) < 0.0f);
    // 太すぎる枠は中まで塗る (穴が無くなる)
    p.frame = 60.0f;
    CHECK(area(build_profile_outline(p, 0.1f)) == doctest::Approx(200.0 * 100.0).epsilon(1e-4));
    // 壊れた値でも空にしない
    ProfileParams bad = make(ProfileKind::Star, NAN, -5.0f);
    bad.corner = INFINITY;
    bad.frame = NAN;
    bad.sides = 1000;
    CHECK_FALSE(build_profile_outline(bad, NAN).contours.empty());
}

TEST_CASE("押し出し: 閉じた立体で、形の中心が原点・奥行きの真ん中が z = 0") {
    Object o = extrude_object(ProfileKind::Rectangle, {200.0f, 100.0f, 40.0f});
    const ExtrudeShapeRequest req = make_extrude_shape_request(o, ShapeQuality::Final);
    const text3d::TextMesh m = build_extrude_mesh(req);
    REQUIRE(m.glyphs.size() == 1);
    const text3d::TriangleList t = text3d::concat_triangles(m);
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    CHECK(-text3d::test::signed_volume(t) == doctest::Approx(200.0 * 100.0 * 40.0).epsilon(1e-4));
    CHECK(m.bounds.min.x == doctest::Approx(-100.0f).epsilon(1e-4));
    CHECK(m.bounds.max.x == doctest::Approx(100.0f).epsilon(1e-4));
    CHECK(m.bounds.min.y == doctest::Approx(-50.0f).epsilon(1e-4));
    CHECK(m.bounds.max.y == doctest::Approx(50.0f).epsilon(1e-4));
    CHECK(m.bounds.min.z == doctest::Approx(-20.0f).epsilon(1e-4));
    CHECK(m.bounds.max.z == doctest::Approx(20.0f).epsilon(1e-4));

    // 星: 外接円の中心が原点 (外接矩形の中心ではない)
    Object s = extrude_object(ProfileKind::Star, {200.0f, 200.0f, 40.0f});
    const text3d::TextMesh sm = build_extrude_mesh(make_extrude_shape_request(s, ShapeQuality::Final));
    CHECK(sm.bounds.min.y == doctest::Approx(-100.0f).epsilon(1e-4));
    CHECK(sm.bounds.max.y < 90.0f);
}

TEST_CASE("押し出し: ベベル・縁取り・枠も文字と同じ部品で作る") {
    Object o = extrude_object(ProfileKind::Heart, {240.0f, 220.0f, 40.0f});
    o.bevel.sides = text3d::BevelSides::Front;
    o.bevel.width = 5.0f;
    o.bevel.depth = 5.0f;
    o.extrude.corner = 10.0f;
    Border b;
    b.width = 12.0f;
    o.borders.push_back(b);
    const text3d::TextMesh m = build_extrude_mesh(make_extrude_shape_request(o, ShapeQuality::Final));
    REQUIRE(m.glyphs.size() == 1);
    REQUIRE(m.borders.size() == 1);
    bool has_bevel = false;
    for (const text3d::MeshVertex& v : m.glyphs[0].walls) has_bevel = has_bevel || v.face.group == text3d::FaceGroup::FrontBevel;
    CHECK(has_bevel);
    for (const text3d::MeshVertex& v : m.borders[0].walls) CHECK(v.face.layer == 1u);
    // 縁取りの分だけ外へ広がる
    CHECK(m.bounds.max.x == doctest::Approx(132.0f).epsilon(1e-2));

    Object ring = extrude_object(ProfileKind::Ellipse, {200.0f, 200.0f, 30.0f});
    ring.extrude.frame = 20.0f;
    const text3d::TriangleList t = text3d::concat_triangles(build_extrude_mesh(make_extrude_shape_request(ring, ShapeQuality::Final)));
    CHECK(text3d::test::is_closed_manifold(t));
    CHECK(-text3d::test::signed_volume(t) == doctest::Approx(kPi * (100.0 * 100.0 - 80.0 * 80.0) * 30.0).epsilon(3e-3));
}

TEST_CASE("押し出し: ベベルが前後なら縁取りの背面もベベル (M2-8)、前面だけなら今まで通り") {
    const auto count_back_bevel = [](const text3d::TextMesh& m) {
        int n = 0;
        for (const text3d::ExtrudedGlyph& l : m.borders) {
            for (const text3d::MeshVertex& v : l.walls) n += v.face.group == text3d::FaceGroup::BackBevel ? 1 : 0;
        }
        return n;
    };
    Object o = extrude_object(ProfileKind::Rectangle, {200.0f, 120.0f, 40.0f});
    o.bevel.width = 4.0f;
    o.bevel.depth = 4.0f;
    Border b;
    b.width = 10.0f;
    b.bevel = 3.0f;
    o.borders.push_back(b);
    o.bevel.sides = text3d::BevelSides::Front;
    const text3d::TextMesh front = build_extrude_mesh(make_extrude_shape_request(o, ShapeQuality::Final));
    REQUIRE(front.borders.size() == 1);
    CHECK(count_back_bevel(front) == 0);
    o.bevel.sides = text3d::BevelSides::Both;
    const text3d::TextMesh both = build_extrude_mesh(make_extrude_shape_request(o, ShapeQuality::Final));
    REQUIRE(both.borders.size() == 1);
    CHECK(count_back_bevel(both) > 0);
    CHECK(text3d::test::is_closed_manifold(text3d::concat_triangles(both)) ==
          text3d::test::is_closed_manifold(text3d::concat_triangles(front)));
    // 形の鍵が変わる (作り直す)
    CHECK(make_extrude_shape_request(o, ShapeQuality::Final).key != [&] {
        Object f = o;
        f.bevel.sides = text3d::BevelSides::Front;
        return make_extrude_shape_request(f, ShapeQuality::Final).key;
    }());
}

TEST_CASE("押し出し: 形の鍵と作り置き (奥行きだけ変えたら 2D は作り直さない、粗い形は別の鍵)") {
    Object o = extrude_object(ProfileKind::Star, {240.0f, 240.0f, 40.0f});
    const std::string f = make_extrude_shape_request(o, ShapeQuality::Final).key;
    CHECK(f != make_extrude_shape_request(o, ShapeQuality::Draft).key);
    CHECK(final_shape_key(o) == f);
    Object changed = o;
    changed.extrude.inner = 50.0f;
    CHECK(make_extrude_shape_request(changed, ShapeQuality::Final).key != f);
    // 使わない値 (長方形の頂点の数) は鍵に入らない
    Object r1 = extrude_object(ProfileKind::Rectangle, {200.0f, 100.0f, 40.0f});
    Object r2 = r1;
    r2.extrude.sides = 9;
    CHECK(make_extrude_shape_request(r1, ShapeQuality::Final).key == make_extrude_shape_request(r2, ShapeQuality::Final).key);

    text3d::TextMeshCache cache;
    (void)build_extrude_mesh(make_extrude_shape_request(o, ShapeQuality::Final), &cache);
    CHECK(cache.rebuilt_shapes == 1);
    o.extrude.size.z = 80.0f;
    const text3d::TextMesh deeper = build_extrude_mesh(make_extrude_shape_request(o, ShapeQuality::Final), &cache);
    CHECK(cache.rebuilt_shapes == 0);
    CHECK(deeper.bounds.max.z == doctest::Approx(40.0f).epsilon(1e-4));

    // ShapeBuilder: 押し出しは文字と同じく作り置き・共有・粗い形
    struct NoFont : GlyphSourceFactory {
        std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
    } nofont;
    SharedShapeCache shared;
    ShapeBuilder a(&shared), b(&shared);
    const auto s1 = a.get(o, ShapeQuality::Final, nofont);
    REQUIRE(s1);
    CHECK(s1->ok);
    CHECK(a.get(o, ShapeQuality::Final, nofont) == s1);
    CHECK(b.get(o, ShapeQuality::Final, nofont) == s1);
    CHECK(b.shared_hits == 1);
    CHECK(has_draft_shape(o));
    CHECK(a.get(o, ShapeQuality::Draft, nofont)->quality == ShapeQuality::Draft);
}

TEST_CASE("押し出し: シーンデータに書いて読み戻せる・キーを打てる") {
    Scene scene;
    const std::string id = test::golden(scene, add_extrude(scene, ProfileKind::Polygon));
    Object* o = nullptr;
    for (Object& x : scene.objects) {
        if (x.id == id) o = &x;
    }
    REQUIRE(o);
    CHECK(o->name == "多角形");
    CHECK(o->extrude.sides == 6);
    CHECK_FALSE(o->materials.front.empty());
    o->extrude.corner = 7.0f;
    o->extrude.frame = 3.0f;
    o->extrude.size = {111.0f, 222.0f, 33.0f};
    Border b;
    b.width = 8.0f;
    o->borders.push_back(b);
    set_slot_material(scene, *o, kSlotBevel, text3d::MaterialPreset::Silver, {1.0f, 1.0f, 1.0f});
    set_slot_material(scene, *o, kSlotBorder, text3d::MaterialPreset::Chrome, {1.0f, 1.0f, 1.0f});
    CHECK(scene.materials.size() == 3);
    scene.animation.push_back({id + ".extrude.size", {Key(0.0, {100.0f, 100.0f, 10.0f}), Key(1.0, {200.0f, 100.0f, 30.0f})}});

    Scene back;
    REQUIRE(parse_scene(write_scene(scene), back).ok);
    REQUIRE(back.objects.size() == 1);
    const Object& r = back.objects[0];
    CHECK(r.type == ObjectType::Extrude);
    CHECK(r.extrude.kind == ProfileKind::Polygon);
    CHECK(r.extrude.size.y == doctest::Approx(222.0f));
    CHECK(r.extrude.corner == doctest::Approx(7.0f));
    CHECK(r.extrude.frame == doctest::Approx(3.0f));
    CHECK(r.borders.size() == 1);
    CHECK(r.materials.bevel == o->materials.bevel);
    CHECK(r.borders[0].material == o->borders[0].material);
    CHECK(validate(back).empty());

    const PropertyInfo info = property_info(back, id + ".extrude.size");
    CHECK(info.dims == 3);
    CHECK(info.affects_shape);
    CHECK(property_info(back, id + ".extrude.corner").affects_shape);
    CHECK(property_info(back, id + ".borders.0.width").affects_shape);
    CHECK(property_info(back, id + ".text.size").dims == 0);
    const std::vector<std::string> props = list_properties(back);
    CHECK(std::find(props.begin(), props.end(), id + ".extrude.frame") != props.end());
    CHECK(std::find(props.begin(), props.end(), id + ".borders.0.width") != props.end());
}

TEST_CASE("押し出し: 面ごとの質感は「前面と同じ」に戻すと枠が空になる (質感は未使用に残る。M1-1)") {
    Scene scene;
    const std::string id = test::golden(scene, add_extrude(scene, ProfileKind::Star));
    Object& o = scene.objects.back();
    set_slot_material(scene, o, kSlotSide, text3d::MaterialPreset::Chrome, {1.0f, 1.0f, 1.0f});
    const std::string side = o.materials.side;
    REQUIRE_FALSE(side.empty());
    CHECK(find_material(scene, side)->name == "星 側面");
    // 同じ枠の種類を変えても質感は同じ id のまま
    set_slot_material(scene, o, kSlotSide, text3d::MaterialPreset::Silver, {1.0f, 1.0f, 1.0f});
    CHECK(o.materials.side == side);
    CHECK(find_material(scene, side)->preset == text3d::MaterialPreset::Silver);
    scene.animation.push_back({side + ".roughness", {Key(0.0, {0.1f}), Key(1.0, {0.9f})}});
    set_slot_material(scene, o, kSlotSide, std::nullopt, {});
    CHECK(o.materials.side.empty());
    CHECK(find_material(scene, side));
    CHECK(scene.animation.size() == 1);
    CHECK(unused_materials(scene) == std::vector<std::string>{side});
    // 前面は「前面と同じ」にできない
    set_slot_material(scene, o, kSlotFront, std::nullopt, {});
    CHECK_FALSE(o.materials.front.empty());
    // 複製すると質感は共有する (M1-1)
    const std::string front = o.materials.front;
    const std::string copy = duplicate_object(scene, id);
    REQUIRE_FALSE(copy.empty());
    CHECK(find_object(scene, copy)->materials.front == front);
}
