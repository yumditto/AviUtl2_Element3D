// S6-6 くり抜き・合体 (立体どうしの引く・足す・重なり) のテスト
#include <doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <map>
#include <stdexcept>
#include <utility>

#include "../test_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/basic_shape.hpp"
#include "scene3d/boolean.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_copies.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/shape_worker.hpp"

using namespace scene3d;
using text3d::Mat4;
using text3d::MeshVertex;
using text3d::TextMesh;
using text3d::TriangleList;
using text3d::Vec3;

namespace {

constexpr double kPi = 3.14159265358979;

TextMesh box(Vec3 size) {
    BasicShape s;
    s.kind = BasicShapeKind::Box;
    s.size = size;
    return build_basic_shape_mesh(s);
}

TextMesh cylinder(float diameter, float height, int segments = 48) {
    BasicShape s;
    s.kind = BasicShapeKind::Cylinder;
    s.size = {diameter, height, diameter};
    s.segments = segments;
    return build_basic_shape_mesh(s);
}

Mat4 translate(Vec3 t) {
    Mat4 m;
    m.m[0][3] = t.x;
    m.m[1][3] = t.y;
    m.m[2][3] = t.z;
    return m;
}

Vec3 apply(const Mat4& m, Vec3 p) {
    return {m.m[0][0] * p.x + m.m[0][1] * p.y + m.m[0][2] * p.z + m.m[0][3],
            m.m[1][0] * p.x + m.m[1][1] * p.y + m.m[1][2] * p.z + m.m[1][3],
            m.m[2][0] * p.x + m.m[2][1] * p.y + m.m[2][2] * p.z + m.m[2][3]};
}

float det3(const Mat4& m) {
    return m.m[0][0] * (m.m[1][1] * m.m[2][2] - m.m[1][2] * m.m[2][1]) -
           m.m[0][1] * (m.m[1][0] * m.m[2][2] - m.m[1][2] * m.m[2][0]) +
           m.m[0][2] * (m.m[1][0] * m.m[2][1] - m.m[1][1] * m.m[2][0]);
}

// 体積 (この形の頂点順は表を見て時計回りなので、ふつうの式の符号を逆にする)。m で組み合わせる座標に直して測る
// (裏返す行列なら頂点順も裏返るので符号を戻す)
double volume(const TextMesh& mesh, const Mat4& m = {}) {
    const TriangleList t = text3d::concat_triangles(mesh);
    double v = 0.0;
    for (std::size_t i = 0; i < t.size(); i += 3) {
        const Vec3 a = apply(m, t[i].pos), b = apply(m, t[i + 1].pos), c = apply(m, t[i + 2].pos);
        v -= static_cast<double>(text3d::dot(a, text3d::cross(b, c))) / 6.0;
    }
    return det3(m) < 0.0f ? -v : v;
}

double total_volume(const BooleanResult& r, std::initializer_list<Mat4> mats) {
    double v = 0.0;
    std::size_t i = 0;
    for (const Mat4& m : mats) v += volume(r.parts[i++].mesh, m);
    return v;
}

// 多角形の柱の断面積 (n 角形、外接円の半径 r)
double polygon_area(double r, int n) { return 0.5 * n * r * r * std::sin(2.0 * kPi / n); }

}  // namespace

TEST_CASE("くり抜き: 箱から円柱を引くと、残った面は箱と円柱の壁に分かれ、体積は差になる") {
    const TextMesh b = box({300.0f, 300.0f, 300.0f});
    const TextMesh c = cylinder(150.0f, 500.0f);
    BooleanInput in[2];
    in[0].mesh = &b;
    in[1].mesh = &c;
    in[1].op = BooleanOp::Subtract;
    const BooleanResult r = boolean_meshes(in);
    REQUIRE(r.ok);
    REQUIRE(r.parts.size() == 2);
    CHECK(r.parts[0].used);
    CHECK(r.parts[1].used);
    CHECK(r.parts[0].mesh.triangle_count > 0);
    CHECK(r.parts[1].mesh.triangle_count > 0);  // 穴の壁 (円柱の面) は円柱の質感で出る
    CHECK(r.triangles == r.parts[0].mesh.triangle_count + r.parts[1].mesh.triangle_count);
    const double expect = 300.0 * 300.0 * 300.0 - polygon_area(75.0, 48) * 300.0;
    CHECK(total_volume(r, {Mat4{}, Mat4{}}) == doctest::Approx(expect).epsilon(0.001));
    // 結果は閉じた形 (2 つを合わせて)
    TriangleList all = text3d::concat_triangles(r.parts[0].mesh);
    const TriangleList wall = text3d::concat_triangles(r.parts[1].mesh);
    all.insert(all.end(), wall.begin(), wall.end());
    CHECK(text3d::test::is_closed_manifold(all));
    text3d::test::check_triangle_winding(all);
    // 穴の壁の法線は穴の中 (円柱の軸) を向く。y の向きの面 (箱の上下の切り口) は無い
    for (const MeshVertex& v : wall) {
        CHECK(std::abs(v.pos.y) <= 150.01f);
        const Vec3 out{v.pos.x, 0.0f, v.pos.z};
        CHECK(text3d::dot(v.normal, out) < 0.0f);
    }
}

TEST_CASE("合体・重なり: 2 つの箱の体積") {
    const TextMesh a = box({200.0f, 200.0f, 200.0f});
    const TextMesh b = box({200.0f, 200.0f, 200.0f});
    const Mat4 mb = translate({100.0f, 0.0f, 0.0f});
    BooleanInput in[2];
    in[0].mesh = &a;
    in[1].mesh = &b;
    in[1].matrix = mb;
    SUBCASE("足す") {
        in[1].op = BooleanOp::Union;
        const BooleanResult r = boolean_meshes(in);
        REQUIRE(r.ok);
        CHECK(total_volume(r, {Mat4{}, mb}) == doctest::Approx(300.0 * 200.0 * 200.0).epsilon(0.001));
    }
    SUBCASE("重なり") {
        in[1].op = BooleanOp::Intersect;
        const BooleanResult r = boolean_meshes(in);
        REQUIRE(r.ok);
        CHECK(total_volume(r, {Mat4{}, mb}) == doctest::Approx(100.0 * 200.0 * 200.0).epsilon(0.001));
    }
    SUBCASE("引く: 残った面は元の形の座標のまま") {
        in[1].op = BooleanOp::Subtract;
        const BooleanResult r = boolean_meshes(in);
        REQUIRE(r.ok);
        CHECK(total_volume(r, {Mat4{}, mb}) == doctest::Approx(100.0 * 200.0 * 200.0).epsilon(0.001));
        // 引いた箱の面 (切り口) は、その箱の座標で x = -100 (左の面)
        for (const MeshVertex& v : text3d::concat_triangles(r.parts[1].mesh)) {
            CHECK(v.pos.x == doctest::Approx(-100.0f).epsilon(0.0001));
            CHECK(v.normal.x == doctest::Approx(1.0f));  // 残った左の箱の右の面 = 外向き +x
        }
    }
}

TEST_CASE("くり抜き: 面の種類と法線は元の三角形のもの") {
    const TextMesh b = box({300.0f, 300.0f, 300.0f});
    const TextMesh c = cylinder(100.0f, 400.0f, 16);
    BooleanInput in[2];
    in[0].mesh = &b;
    in[1].mesh = &c;
    in[1].matrix = translate({0.0f, 0.0f, 0.0f});
    const BooleanResult r = boolean_meshes(in);
    REQUIRE(r.ok);
    const TriangleList base = text3d::concat_triangles(b);
    for (const MeshVertex& v : text3d::concat_triangles(r.parts[0].mesh)) {
        // 箱の面の上の点: 法線は軸の向きのどれか (平らな面のまま)
        const float ax = std::abs(v.normal.x), ay = std::abs(v.normal.y), az = std::abs(v.normal.z);
        CHECK(std::max({ax, ay, az}) == doctest::Approx(1.0f));
        CHECK(v.face.group == base.front().face.group);
    }
}

TEST_CASE("くり抜き: 閉じていない形は使わない") {
    SUBCASE("元が板 (厚みの無い面) なら組み合わせない") {
        BasicShape plane;
        plane.kind = BasicShapeKind::Plane;
        const TextMesh p = build_basic_shape_mesh(plane);
        const TextMesh c = cylinder(100.0f, 400.0f);
        CHECK_FALSE(is_closed_solid(p));
        BooleanInput in[2];
        in[0].mesh = &p;
        in[1].mesh = &c;
        const BooleanResult r = boolean_meshes(in);
        CHECK_FALSE(r.ok);
        CHECK_FALSE(r.parts[0].closed);
        CHECK(r.parts[0].mesh.triangle_count == p.triangle_count);  // 元の形のまま
        CHECK(r.parts[1].mesh.triangle_count == c.triangle_count);
    }
    SUBCASE("引く形が閉じていなければ、その形だけ使わない") {
        const TextMesh b = box({300.0f, 300.0f, 300.0f});
        BasicShape plane;
        plane.kind = BasicShapeKind::Plane;
        const TextMesh p = build_basic_shape_mesh(plane);
        BooleanInput in[2];
        in[0].mesh = &b;
        in[1].mesh = &p;
        const BooleanResult r = boolean_meshes(in);
        REQUIRE(r.ok);
        CHECK(r.parts[0].used);
        CHECK_FALSE(r.parts[1].used);
        CHECK_FALSE(r.parts[1].closed);
        CHECK(volume(r.parts[0].mesh) == doctest::Approx(27e6).epsilon(0.0001));
        CHECK(r.parts[1].mesh.triangle_count == p.triangle_count);
    }
}

TEST_CASE("くり抜き: 図形・押し出し (ベベル・縁取り付き) は閉じた立体になる") {
    for (int k = 0; k < kBasicShapeKindCount; ++k) {
        const auto kind = static_cast<BasicShapeKind>(k);
        if (kind == BasicShapeKind::Plane) continue;
        BasicShape s;
        s.kind = kind;
        s.size = {200.0f, 200.0f, 60.0f};
        CAPTURE(k);
        CHECK(is_closed_solid(build_basic_shape_mesh(s)));
        s.roundness = 20.0f;
        CHECK(is_closed_solid(build_basic_shape_mesh(s)));
    }
    for (int k = 0; k <= static_cast<int>(ProfileKind::Heart); ++k) {
        Scene scene;
        Object o = *find_object(scene, add_extrude(scene, static_cast<ProfileKind>(k)));
        o.bevel.width = 6.0f;
        o.bevel.depth = 6.0f;
        o.bevel.sides = text3d::BevelSides::Both;
        o.bevel.notch = text3d::BevelNotch::Sharp;
        o.borders.resize(2);
        o.borders[0].width = 8.0f;
        o.borders[1].width = 6.0f;
        o.borders[1].bevel = 3.0f;
        CAPTURE(k);
        // 縁取りは文字に隠れる内側の壁が無い (内側の輪郭が開いている) が、平らな穴としてふさぐ
        CHECK(is_closed_solid(build_extrude_mesh(make_extrude_shape_request(o, ShapeQuality::Final))));
    }
}

TEST_CASE("くり抜き: 同じ立体を 2 か所で引いても、両方の穴の壁が出る") {
    const TextMesh b = box({400.0f, 200.0f, 200.0f});
    const TextMesh c = cylinder(60.0f, 400.0f, 16);
    const auto solid = make_boolean_solid(c);
    REQUIRE(is_closed(*solid));
    BooleanInput in[3];
    in[0].mesh = &b;
    in[1].mesh = &c;
    in[1].solid = solid;
    in[1].matrix = translate({-100.0f, 0.0f, 0.0f});
    in[2].mesh = &c;
    in[2].solid = solid;
    in[2].matrix = translate({100.0f, 0.0f, 0.0f});
    const BooleanResult r = boolean_meshes(in);
    REQUIRE(r.ok);
    CHECK(r.parts[1].mesh.triangle_count > 0);
    CHECK(r.parts[2].mesh.triangle_count > 0);
    const double expect = 400.0 * 200.0 * 200.0 - 2.0 * polygon_area(30.0, 16) * 200.0;
    CHECK(total_volume(r, {Mat4{}, in[1].matrix, in[2].matrix}) == doctest::Approx(expect).epsilon(0.001));
}

TEST_CASE("くり抜き: 裏返した (拡大率が負の) 形で引いても向きは正しい") {
    const TextMesh b = box({300.0f, 300.0f, 300.0f});
    const TextMesh c = box({100.0f, 100.0f, 400.0f});
    Mat4 mirror;
    mirror.m[0][0] = -1.0f;
    BooleanInput in[2];
    in[0].mesh = &b;
    in[1].mesh = &c;
    in[1].matrix = mirror;
    const BooleanResult r = boolean_meshes(in);
    REQUIRE(r.ok);
    CHECK(total_volume(r, {Mat4{}, mirror}) == doctest::Approx(300.0 * 300.0 * 300.0 - 100.0 * 100.0 * 300.0).epsilon(0.001));
    // 穴の壁の法線は穴の中を向く (形の座標で)
    for (const MeshVertex& v : text3d::concat_triangles(r.parts[1].mesh)) {
        CHECK(text3d::dot(v.normal, Vec3{v.pos.x, v.pos.y, 0.0f}) < 0.0f);
    }
}

TEST_CASE("くり抜き: 全部引くと何も残らない") {
    const TextMesh a = box({100.0f, 100.0f, 100.0f});
    const TextMesh b = box({300.0f, 300.0f, 300.0f});
    BooleanInput in[2];
    in[0].mesh = &a;
    in[1].mesh = &b;
    const BooleanResult r = boolean_meshes(in);
    REQUIRE(r.ok);
    CHECK(r.triangles == 0);
    CHECK(r.parts[0].mesh.empty());
    CHECK(r.parts[1].mesh.empty());
}

TEST_CASE("組み合わせ方の名前") {
    for (int i = 0; i < kBooleanOpCount; ++i) {
        const auto op = static_cast<BooleanOp>(i);
        BooleanOp back = BooleanOp::Union;
        CHECK(boolean_op_from_name(boolean_op_name(op), back));
        CHECK(back == op);
    }
    BooleanOp x = BooleanOp::Union;
    CHECK_FALSE(boolean_op_from_name("xor", x));
    CHECK(std::string(boolean_op_label(BooleanOp::Subtract)) == "引く");
}

// ---- シーンの中のくり抜き・合体 (グループ) ----

namespace {

class NoGlyphs : public GlyphSourceFactory {
public:
    std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
};

// 箱 (元) と円柱 (引く) をくり抜き・合体のグループにまとめたシーン
struct BoxMinusCylinder {
    Scene scene;
    std::string group, box, cyl;
    BoxMinusCylinder() {
        box = add_shape(scene, BasicShapeKind::Box);
        find_object_mut(box).shape.size = {300.0f, 300.0f, 300.0f};
        cyl = add_shape(scene, BasicShapeKind::Cylinder);
        find_object_mut(cyl).shape.size = {150.0f, 500.0f, 150.0f};
        const std::string ids[2] = {box, cyl};
        group = make_boolean_group(scene, ids, BooleanOp::Subtract, {0.0f, 0.0f, 0.0f}, 0.0);
    }
    Object& find_object_mut(const std::string& id) {
        for (Object& o : scene.objects) {
            if (o.id == id) return o;
        }
        throw std::runtime_error("no object");
    }
};

}  // namespace

TEST_CASE("くり抜き・合体のグループ: まとめると 1 つめが元、ほかは選んだ組み合わせ方") {
    BoxMinusCylinder t;
    REQUIRE_FALSE(t.group.empty());
    const Object* g = find_object(t.scene, t.group);
    REQUIRE(g);
    CHECK(is_boolean_group(*g));
    CHECK(is_group(*g));  // ふつうのグループと同じく動かす・解除できる
    const auto ops = boolean_operands(t.scene.objects, *g);
    REQUIRE(ops.size() == 2);
    CHECK(ops[0]->id == t.box);
    CHECK(ops[1]->id == t.cyl);
    CHECK(ops[1]->boolean_op == BooleanOp::Subtract);
    CHECK(is_boolean_operand(t.scene, *ops[0]));
    CHECK(validate(t.scene).empty());
    // 隠した形は使わない (前と後を比べられる)
    t.find_object_mut(t.cyl).visible = false;
    CHECK(boolean_operands(t.scene.objects, *find_object(t.scene, t.group)).size() == 1);
    CHECK_FALSE(is_boolean_operand(t.scene, *find_object(t.scene, t.cyl)));
    // 空のグループ
    Scene s;
    const std::string e = add_boolean_group(s);
    CHECK(is_boolean_group(*find_object(s, e)));
}

TEST_CASE("くり抜き・合体のグループ: 出す範囲の外の形は組み合わせない (表示オフと同じ)") {
    BoxMinusCylinder t;
    t.find_object_mut(t.cyl).time_in = 1.0f;
    t.find_object_mut(t.cyl).time_out = 2.0f;
    NoGlyphs f;
    ShapeBuilder b;
    const auto triangles = [&](double time) {
        const Scene now = evaluate(t.scene, time);
        CHECK(boolean_operands(now.objects, *find_object(now, t.group)).size() == (time >= 1.0 && time < 2.0 ? 2u : 1u));
        return b.get_in_scene(now, *find_object(now, t.box), ShapeQuality::Final, f)->mesh->triangle_count;
    };
    const std::size_t holed = triangles(1.5);
    CHECK(triangles(0.5) < holed);  // 穴の無い箱
    CHECK(triangles(2.0) == triangles(0.5));
    CHECK(triangles(1.0) == holed);
    // 元が範囲の外: 次の形が元になる
    t.find_object_mut(t.box).time_in = 5.0f;
    const Scene now = evaluate(t.scene, 1.5);
    const auto ops = boolean_operands(now.objects, *find_object(now, t.group));
    REQUIRE(ops.size() == 1);
    CHECK(ops[0]->id == t.cyl);
}

TEST_CASE("くり抜き・合体のグループ: 描く形は残った面。値が同じなら作り直さない") {
    BoxMinusCylinder t;
    NoGlyphs f;
    ShapeBuilder b;
    const Object& box = *find_object(t.scene, t.box);
    const Object& cyl = *find_object(t.scene, t.cyl);
    const auto whole = b.get(box, ShapeQuality::Final, f);
    const auto part = b.get_in_scene(t.scene, box, ShapeQuality::Final, f);
    const auto wall = b.get_in_scene(t.scene, cyl, ShapeQuality::Final, f);
    REQUIRE(part.get() != nullptr);
    REQUIRE(wall.get() != nullptr);
    CHECK(part.get() != whole.get());
    CHECK(part->mesh->triangle_count > whole->mesh->triangle_count);  // 穴の周りで分かれる
    CHECK(wall->mesh->triangle_count > 0);
    CHECK(wall->error.empty());
    CHECK(part->base_key() == whole->key);  // 粗い形を作るかは元の形の鍵で決める
    const int built = b.built;
    CHECK(b.get_in_scene(t.scene, box, ShapeQuality::Final, f).get() == part.get());
    CHECK(b.built == built);
    // 引く形を動かすと組み合わせ直す (元の形は作り直さない)
    t.find_object_mut(t.cyl).transform.position.x = 100.0f;
    const auto moved = b.get_in_scene(t.scene, *find_object(t.scene, t.box), ShapeQuality::Final, f);
    CHECK(moved.get() != part.get());
    CHECK(b.get(*find_object(t.scene, t.box), ShapeQuality::Final, f).get() == whole.get());
    // グループの外の形はそのまま
    Scene other;
    const std::string lone = add_shape(other, BasicShapeKind::Box);
    CHECK(b.get_in_scene(other, *find_object(other, lone), ShapeQuality::Final, f)->mesh->triangle_count == 12);
}

TEST_CASE("くり抜き・合体のグループ: エディタで作った結果をメディアオブジェクトが共有の作り置きから使う") {
    BoxMinusCylinder t;
    NoGlyphs f;
    SharedShapeCache shared;
    ShapeBuilder editor(&shared), media(&shared);
    const auto a = editor.get_in_scene(t.scene, *find_object(t.scene, t.box), ShapeQuality::Final, f);
    const auto b = media.get_in_scene(t.scene, *find_object(t.scene, t.box), ShapeQuality::Final, f);
    CHECK(a.get() == b.get());
    CHECK(media.shared_hits > 0);
}

TEST_CASE("くり抜き・合体のグループ: 中の形の変形は形に焼き込み、描くときは掛けない") {
    BoxMinusCylinder t;
    Deformer d = make_deformer(DeformType::Bend);
    d.id = "d1";
    d.axis = DeformAxis::Y;
    d.amount = 60.0f;
    t.find_object_mut(t.cyl).deforms.push_back(d);
    const Object& cyl = *find_object(t.scene, t.cyl);
    NoGlyphs f;
    ShapeBuilder b;
    CHECK(draw_deform(t.scene, cyl, *b.get_in_scene(t.scene, cyl, ShapeQuality::Final, f)->mesh).empty());
    Scene alone;
    Object free_cyl = cyl;
    free_cyl.parent.clear();
    alone.objects.push_back(free_cyl);
    CHECK(draw_deform(alone, alone.objects[0], *ShapeBuilder().get(alone.objects[0], ShapeQuality::Final, f)->mesh).ops.size() == 1);
    const auto straight = BoxMinusCylinder();
    ShapeBuilder b2;
    const auto bent_wall = b.get_in_scene(t.scene, cyl, ShapeQuality::Final, f);
    const auto straight_wall = b2.get_in_scene(straight.scene, *find_object(straight.scene, straight.cyl), ShapeQuality::Final, f);
    REQUIRE(bent_wall.get() != nullptr);
    REQUIRE(straight_wall.get() != nullptr);
    // 曲げた円柱の壁は、まっすぐな円柱の壁より横に広がる
    const auto width = [](const BuiltShape& s) { return s.mesh->bounds.max.x - s.mesh->bounds.min.x; };
    CHECK(width(*bent_wall) > width(*straight_wall) + 1.0f);
}

namespace {

// 縦に長い箱から、回した円柱を引いたグループに、縦の軸の曲げを掛けたシーン (M2-17)
struct BentGroup : BoxMinusCylinder {
    BentGroup() {
        find_object_mut(box).shape.size = {120.0f, 600.0f, 120.0f};
        find_object_mut(cyl).shape.size = {60.0f, 300.0f, 60.0f};
        find_object_mut(cyl).transform.rotation = {90.0f, 0.0f, 20.0f};
        find_object_mut(cyl).transform.position = {0.0f, 40.0f, 10.0f};
        find_object_mut(cyl).transform.scale = {1.0f, 1.0f, 1.5f};
        Deformer d = make_deformer(DeformType::Bend);
        d.id = "d1";
        d.axis = DeformAxis::Y;
        d.amount = 120.0f;
        find_object_mut(group).deforms.push_back(d);
    }
};

}  // namespace

TEST_CASE("くり抜き・合体のグループの変形: 残った面をまとめてグループの座標で曲げる (すき間なし)") {
    BentGroup t;
    NoGlyphs f;
    ShapeBuilder b;
    const Object& group = *find_object(t.scene, t.group);
    std::map<std::pair<std::array<int, 3>, std::array<int, 3>>, int> edges;
    text3d::Bounds bent{{1e9f, 1e9f, 1e9f}, {-1e9f, -1e9f, -1e9f}};
    float longest = 0.0f;
    for (const std::string& id : {t.box, t.cyl}) {
        const Object& o = *find_object(t.scene, id);
        const auto shape = b.get_in_scene(t.scene, o, ShapeQuality::Final, f);
        REQUIRE(shape.get() != nullptr);
        REQUIRE(shape->mesh->group_bounds);
        // 範囲は組み合わせた形全体 (子ごとの範囲でない)
        CHECK(shape->mesh->group_bounds->min.y == doctest::Approx(-300.0f));
        CHECK(shape->mesh->group_bounds->max.y == doctest::Approx(300.0f));
        const DrawDeform d = draw_deform(t.scene, o, *shape->mesh);
        REQUIRE(d.ops.size() == 1);
        CHECK(d.in_group);
        const text3d::Mat4 to_group = transform_matrix(o.transform);
        const auto ops = resolve_deforms(group.deforms, *shape->mesh->group_bounds);
        const text3d::TriangleList tris = text3d::concat_triangles(*shape->mesh);
        REQUIRE_FALSE(tris.empty());
        for (std::size_t i = 0; i < tris.size(); i += 3) {
            std::array<int, 3> k[3];
            for (std::size_t j = 0; j < 3; ++j) {
                const text3d::Vec3 flat = apply(to_group, tris[i + j].pos);
                const text3d::Vec3 p = apply(to_group, d.point(tris[i + j].pos));
                CHECK(text3d::length(p - deform_point(ops, flat)) < 0.01f);
                const text3d::Vec3 next = apply(to_group, tris[i + (j + 1) % 3].pos);
                longest = std::max(longest, std::abs(next.y - flat.y));
                bent.min = {std::min(bent.min.x, p.x), std::min(bent.min.y, p.y), std::min(bent.min.z, p.z)};
                bent.max = {std::max(bent.max.x, p.x), std::max(bent.max.y, p.y), std::max(bent.max.z, p.z)};
                k[j] = {static_cast<int>(std::lround(p.x * 20.0f)), static_cast<int>(std::lround(p.y * 20.0f)),
                        static_cast<int>(std::lround(p.z * 20.0f))};
            }
            for (std::size_t j = 0; j < 3; ++j) ++edges[{k[j], k[(j + 1) % 3]}];
        }
    }
    // 曲げの軸 (グループの縦) に垂直な面で切ってある: 600 の 64 等分より長い辺は無い
    CHECK(longest <= 600.0f / 64.0f + 0.01f);
    // 端の丸めで 1 目盛りずれる点があるので、対にならない辺はごく少しだけ許す
    std::size_t open = 0;
    for (const auto& [e, n] : edges) {
        if (e.first == e.second) continue;
        const auto it = edges.find({e.second, e.first});
        if (it == edges.end() || it->second != n) ++open;
    }
    CHECK(open * 100 < edges.size());
    // 外接直方体 (選んだものの枠・影の範囲) は曲げた形を囲む
    const auto base_of = [&](const Object& o) { return b.get(o, ShapeQuality::Final, f, &t.scene); };
    SceneCopies copies(t.scene, {});
    const auto box = deformed_stack_bounds(group, b.combine(t.scene, group, base_of).get(), copies);
    REQUIRE(box);
    CHECK(box->min.x <= bent.min.x);
    CHECK(box->max.x >= bent.max.x);
    CHECK(box->min.y <= bent.min.y);
    CHECK(box->max.y >= bent.max.y);
    CHECK(box->max.y - box->min.y < (bent.max.y - bent.min.y) * 1.25f);  // 囲む範囲は広すぎない
}

TEST_CASE("くり抜き・合体のグループの変形: 値を動かしても組み合わせ直さない・切り直さない。共有の作り置き・消したとき") {
    BentGroup t;
    NoGlyphs f;
    SharedShapeCache shared;
    ShapeBuilder b(&shared);
    const auto get = [&](ShapeBuilder& sb) { return sb.get_in_scene(t.scene, *find_object(t.scene, t.box), ShapeQuality::Final, f); };
    const auto first = get(b);
    const int built = b.built;
    t.find_object_mut(t.group).deforms[0].amount = 30.0f;
    CHECK(get(b).get() == first.get());
    CHECK(b.built == built);
    // メディアオブジェクトは、切った形も共有の作り置きから使う
    ShapeBuilder media(&shared);
    CHECK(get(media).get() == first.get());
    // 軸を変えると切り直すが、組み合わせ直さない
    t.find_object_mut(t.group).deforms[0].axis = DeformAxis::X;
    const auto other = get(b);
    CHECK(other.get() != first.get());
    CHECK(b.built == built);
    // 変形を消す・使わないと、切らない形に戻る
    t.find_object_mut(t.group).deforms[0].enabled = false;
    const auto plain = get(b);
    CHECK(plain->mesh->triangle_count < first->mesh->triangle_count);
    CHECK(draw_deform(t.scene, *find_object(t.scene, t.box), *plain->mesh).empty());
    // ふつうのグループでは使わない
    t.find_object_mut(t.group).deforms[0].enabled = true;
    t.find_object_mut(t.group).boolean = false;
    CHECK(draw_deform(t.scene, *find_object(t.scene, t.box), *get(b)->mesh).empty());
}

TEST_CASE("くり抜き・合体のグループの変形: 曲げた所でクリックが当たる・拡大率 0 の子・シーンファイル・キー") {
    BentGroup t;
    NoGlyphs f;
    ShapeBuilder b;
    const auto mesh_of = [&](const Object& o) -> const text3d::TextMesh* {
        const auto s = b.get_in_scene(t.scene, o, ShapeQuality::Final, f);
        return s ? s->mesh.get() : nullptr;
    };
    // 縦 600 の箱を 120 度曲げると、両端は横 (右) へ動く。元の上の端 (0, -280) には何も無い
    const Object& box = *find_object(t.scene, t.box);
    const DrawDeform d = draw_deform(t.scene, box, *mesh_of(box));
    const text3d::Vec3 top = apply(world_matrix(t.scene, box), d.point({0.0f, -280.0f, 0.0f}));
    CHECK(top.x > 60.0f);
    FrameCamera camera;
    camera.view_proj = text3d::perspective_px(1920.0f, 1080.0f, 1000.0f, 10.0f, 10000.0f) *
                       text3d::look_at({0.0f, 0.0f, -1000.0f}, {0.0f, 0.0f, 0.0f});
    const auto at = [&](text3d::Vec3 p) {
        const text3d::ScreenPoint s = text3d::project_to_screen(camera.view_proj, p, 1920.0f, 1080.0f);
        return pick_object(t.scene, camera, 1920.0f, 1080.0f, s.x, s.y, mesh_of);
    };
    CHECK(at(top) == t.box);
    CHECK(at({-40.0f, -280.0f, 0.0f}).empty());

    Scene back;
    REQUIRE(parse_scene(write_scene(t.scene), back).ok);
    REQUIRE(find_object(back, t.group)->deforms.size() == 1);
    CHECK(find_object(back, t.group)->deforms[0].amount == 120.0f);
    const std::vector<std::string> props = list_properties(back);
    CHECK(std::find(props.begin(), props.end(), t.group + ".deform.d1.amount") != props.end());
    CHECK_FALSE(property_info(back, t.group + ".deform.d1.amount").affects_shape);

    t.find_object_mut(t.cyl).transform.scale = {0.0f, 1.0f, 1.0f};
    const Object& cyl = *find_object(t.scene, t.cyl);
    if (const text3d::TextMesh* m = mesh_of(cyl)) CHECK(draw_deform(t.scene, cyl, *m).empty());
}

TEST_CASE("くり抜き・合体のグループ: 裏で形を作るときも残った面を出す") {
    BoxMinusCylinder t;
    NoGlyphs f;
    ShapeWorker w(f, nullptr, {});
    w.request(t.scene, false);
    w.wait_idle();
    const auto part = w.shape(t.box);
    REQUIRE(part.get() != nullptr);
    CHECK(part->mesh->triangle_count > 12);
    const auto res = w.boolean(t.group);
    REQUIRE(res.get() != nullptr);
    CHECK(res->ok);
    CHECK(res->closed.size() == 2);
    CHECK(w.shape(t.cyl).get() == res->parts[1].get());
}

TEST_CASE("くり抜き・合体のグループ: シーンファイルに書いて読める") {
    BoxMinusCylinder t;
    t.find_object_mut(t.cyl).boolean_op = BooleanOp::Intersect;
    Scene back;
    REQUIRE(parse_scene(write_scene(t.scene), back).ok);
    CHECK(find_object(back, t.group)->boolean);
    CHECK(find_object(back, t.cyl)->boolean_op == BooleanOp::Intersect);
    CHECK(find_object(back, t.box)->boolean_op == BooleanOp::Subtract);
    CHECK_FALSE(find_object(back, t.box)->boolean);
}

TEST_CASE("兄弟の中で並びを入れ替える (くり抜き・合体の元を選ぶ)") {
    BoxMinusCylinder t;
    const std::string third = add_shape(t.scene, BasicShapeKind::Sphere);  // グループの外 (一番後ろ)
    CHECK_FALSE(move_among_siblings(t.scene, t.box, -1));  // もう 1 つめ
    CHECK(move_among_siblings(t.scene, t.cyl, -1));
    auto ops = boolean_operands(t.scene.objects, *find_object(t.scene, t.group));
    REQUIRE(ops.size() == 2);
    CHECK(ops[0]->id == t.cyl);
    CHECK(ops[1]->id == t.box);
    CHECK(move_among_siblings(t.scene, t.cyl, 1));
    ops = boolean_operands(t.scene.objects, *find_object(t.scene, t.group));
    CHECK(ops[0]->id == t.box);
    CHECK_FALSE(move_among_siblings(t.scene, t.cyl, 1));  // 兄弟の最後
    CHECK(t.scene.objects.back().id == third);
}

TEST_CASE("くり抜き: 少しだけずれた継ぎ目はつなぎ、つなげない継ぎ目はふさがない") {
    TextMesh b = box({200.0f, 200.0f, 200.0f});
    // 1 つの面 (2 つの三角形) の頂点を少しずらす (Clipper の整数の座標に丸めた縁取りの継ぎ目と同じくらい)
    TextMesh slightly = b;
    for (int i = 0; i < 6; ++i) slightly.glyphs[0].walls[static_cast<std::size_t>(i)].pos.x += 0.001f;
    CHECK(is_closed_solid(slightly));
    // 面の中で大きくずれた継ぎ目 (同じ形の輪が 2 つ): ふさぐと面が重なるので閉じていない形にする
    TextMesh apart = b;
    const Vec3 n = apart.glyphs[0].walls[0].normal;
    const Vec3 side = std::abs(n.x) > 0.5f ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    for (int i = 0; i < 6; ++i) apart.glyphs[0].walls[static_cast<std::size_t>(i)].pos = apart.glyphs[0].walls[static_cast<std::size_t>(i)].pos + side * 0.02f;
    CHECK_FALSE(is_closed_solid(apart));
}
