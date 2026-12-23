// S6-3 回転体 (パスを断面にして Y 軸のまわりに回す) のテスト
#include <doctest.h>

#include <algorithm>
#include <cmath>

#include "../test_helpers.hpp"
#include "shape_string_maker.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/revolve.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"

using namespace scene3d;
using text3d::MeshVertex;
using text3d::TriangleList;
using text3d::Vec2;
using text3d::Vec3;

namespace {

constexpr double kPi = 3.14159265358979;

PathContour rect(float x0, float y0, float x1, float y1) {
    PathContour c;
    c.points = {{{x0, y0}, {}, {}, false}, {{x1, y0}, {}, {}, false}, {{x1, y1}, {}, {}, false}, {{x0, y1}, {}, {}, false}};
    return c;
}

PathContour line(std::initializer_list<Vec2> pts) {
    PathContour c;
    c.closed = false;
    for (const Vec2 p : pts) c.points.push_back({p, {}, {}, false});
    return c;
}

RevolveParams params(ProfilePath path, float angle = 360.0f, int segments = 64) {
    RevolveParams p;
    p.path = std::move(path);
    p.angle = angle;
    p.segments = segments;
    return p;
}

TriangleList tris(const text3d::TextMesh& m) { return text3d::concat_triangles(m); }

// 多角形で近似した回転体の体積の割合 (n 分割の一周 = sin(2π/n)·n / 2π)
double polygon_factor(int n) { return std::sin(2.0 * kPi / n) * n / (2.0 * kPi); }

std::size_t count_group(const TriangleList& t, text3d::FaceGroup g) {
    return static_cast<std::size_t>(std::count_if(t.begin(), t.end(), [g](const MeshVertex& v) { return v.face.group == g; })) / 3;
}

}  // namespace

TEST_CASE("回転体: 軸から離れた長方形は輪 (閉じた立体・体積・外接直方体)") {
    const text3d::TextMesh m = build_revolve_mesh(params({rect(50.0f, 0.0f, 100.0f, 100.0f)}), 0.1f);
    REQUIRE_FALSE(m.empty());
    CHECK_FALSE(m.glyphs[0].indices.empty());  // 頂点を共有する形
    const TriangleList t = tris(m);
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    CHECK(-text3d::test::signed_volume(t) == doctest::Approx(kPi * (100.0 * 100.0 - 50.0 * 50.0) * 100.0 * polygon_factor(64)).epsilon(1e-3));
    CHECK(m.bounds.min.x == doctest::Approx(-100.0f).epsilon(1e-4));
    CHECK(m.bounds.max.x == doctest::Approx(100.0f).epsilon(1e-4));
    CHECK(m.bounds.min.y == doctest::Approx(0.0f));
    CHECK(m.bounds.max.y == doctest::Approx(100.0f).epsilon(1e-4));
    CHECK(m.bounds.min.z == doctest::Approx(-100.0f).epsilon(1e-3));
    CHECK(m.bounds.max.z == doctest::Approx(100.0f).epsilon(1e-3));
    CHECK(m.triangle_count == t.size() / 3);
    // 外の面の法線は軸から外、内の面は軸へ
    for (const MeshVertex& v : t) {
        const float r = std::hypot(v.pos.x, v.pos.z);
        const float radial = (v.pos.x * v.normal.x + v.pos.z * v.normal.z) / std::max(r, 1e-3f);
        if (std::abs(r - 100.0f) < 0.5f && v.pos.y > 1.0f && v.pos.y < 99.0f) CHECK(radial > 0.99f);
        if (std::abs(r - 50.0f) < 0.5f && v.pos.y > 1.0f && v.pos.y < 99.0f) CHECK(radial < -0.99f);
        CHECK(v.letter == text3d::kNoLetter);
        CHECK(v.face.group == text3d::FaceGroup::Front);
    }
}

TEST_CASE("回転体: 軸の左は切り落とす (軸をまたぐ長方形は円柱)・向きも穴も") {
    const text3d::TextMesh m = build_revolve_mesh(params({rect(-50.0f, 0.0f, 100.0f, 100.0f)}), 0.1f);
    const TriangleList t = tris(m);
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    CHECK(-text3d::test::signed_volume(t) == doctest::Approx(kPi * 100.0 * 100.0 * 100.0 * polygon_factor(64)).epsilon(1e-3));
    // 逆向きに描いても同じ。中の輪郭は穴 (偶奇)
    PathContour rev = rect(-50.0f, 0.0f, 100.0f, 100.0f);
    std::reverse(rev.points.begin(), rev.points.end());
    const TriangleList t2 = tris(build_revolve_mesh(params({rev, rect(20.0f, 20.0f, 60.0f, 80.0f)}), 0.1f));
    text3d::test::check_triangle_winding(t2);
    CHECK(text3d::test::is_closed_manifold(t2));
    const double hole = kPi * (60.0 * 60.0 - 20.0 * 20.0) * 60.0;
    CHECK(-text3d::test::signed_volume(t2) ==
          doctest::Approx((kPi * 100.0 * 100.0 * 100.0 - hole) * polygon_factor(64)).epsilon(1e-3));
    // 全部が軸の左なら空
    CHECK(build_revolve_mesh(params({rect(-100.0f, 0.0f, -10.0f, 50.0f)}), 0.1f).empty());
}

TEST_CASE("回転体: 角度が 360 より小さいと切り口にふた (閉じた立体のまま)") {
    const text3d::TextMesh m = build_revolve_mesh(params({rect(50.0f, 0.0f, 100.0f, 100.0f)}, 90.0f, 64), 0.1f);
    REQUIRE(m.glyphs.size() == 2);  // まわりの面 + 切り口
    const TriangleList t = tris(m);
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    CHECK(-text3d::test::signed_volume(t) ==
          doctest::Approx(kPi * (100.0 * 100.0 - 50.0 * 50.0) * 100.0 * 0.25 * polygon_factor(64)).epsilon(1e-3));
    CHECK(count_group(t, text3d::FaceGroup::Side) > 0);
    // 0 度は +X、手前 (-Z) へ回る: 90 度の終わりは -Z。始まりのふたは +Z、終わりのふたは -X を向く (外向き)
    for (const MeshVertex& v : t) {
        if (v.face.group != text3d::FaceGroup::Side) continue;
        if (std::abs(v.pos.z) < 1e-3f) CHECK(v.normal.z == doctest::Approx(1.0f));
        if (std::abs(v.pos.x) < 1e-3f) {
            CHECK(v.pos.z < 0.0f);
            CHECK(v.normal.x == doctest::Approx(-1.0f).epsilon(1e-4));
        }
    }
    CHECK(m.bounds.max.z == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(m.bounds.min.z == doctest::Approx(-100.0f).epsilon(1e-3));
    CHECK(revolve_cells(params({}, 90.0f, 64)) == 16);
    CHECK(revolve_cells(params({}, 100.0f, 64)) == 18);
    CHECK(revolve_cells(params({}, 0.5f, 64)) == 1);
    CHECK(revolve_cells(params({}, 360.0f, 2)) == kMinRevolveSegments);
    // 0 度は空
    CHECK(build_revolve_mesh(params({rect(50.0f, 0.0f, 100.0f, 100.0f)}, 0.0f), 0.1f).empty());
}

TEST_CASE("回転体: 開いた線は表と裏の 2 枚 (表は軸から外・水平なら上)") {
    const int seg = 32;
    // 下から上へ描いても上から下へ描いても、表は外を向く
    for (const bool down : {true, false}) {
        const PathContour c = down ? line({{100.0f, 0.0f}, {100.0f, 100.0f}}) : line({{100.0f, 100.0f}, {100.0f, 0.0f}});
        const text3d::TextMesh m = build_revolve_mesh(params({c}, 360.0f, seg), 0.1f);
        const TriangleList t = tris(m);
        text3d::test::check_triangle_winding(t);
        CHECK(count_group(t, text3d::FaceGroup::Front) == static_cast<std::size_t>(seg * 2));
        CHECK(count_group(t, text3d::FaceGroup::Back) == static_cast<std::size_t>(seg * 2));
        for (const MeshVertex& v : t) {
            const float radial = (v.pos.x * v.normal.x + v.pos.z * v.normal.z) / 100.0f;
            CHECK(radial == doctest::Approx(v.face.group == text3d::FaceGroup::Front ? 1.0f : -1.0f).epsilon(1e-4));
        }
    }
    // 水平な線 (円板): 表は上 (-Y)。軸の左へはみ出た分は切る
    const TriangleList disc = tris(build_revolve_mesh(params({line({{-40.0f, 0.0f}, {100.0f, 0.0f}})}, 360.0f, seg), 0.1f));
    text3d::test::check_triangle_winding(disc);
    CHECK(count_group(disc, text3d::FaceGroup::Front) == static_cast<std::size_t>(seg));  // 中心の三角形は 1 枚ずつ
    for (const MeshVertex& v : disc) {
        CHECK(v.normal.y == doctest::Approx(v.face.group == text3d::FaceGroup::Front ? -1.0f : 1.0f));
        CHECK(std::hypot(v.pos.x, v.pos.z) <= 100.001f);
    }
    // 開いた線は一周しなくてもふたを作らない
    const text3d::TextMesh half = build_revolve_mesh(params({line({{100.0f, 0.0f}, {100.0f, 100.0f}})}, 180.0f, seg), 0.1f);
    CHECK(half.glyphs.size() == 1);
    CHECK(half.triangle_count == static_cast<std::size_t>(seg / 2 * 4));
}

TEST_CASE("回転体: 折れる所は角 (法線を分ける)・分割が少なければ平らな面") {
    // 長方形の角では法線を分ける: 上の面の頂点は真上、外の面の頂点は真横
    const TriangleList t = tris(build_revolve_mesh(params({rect(50.0f, 0.0f, 100.0f, 100.0f)}), 0.1f));
    for (const MeshVertex& v : t) {
        const float ny = std::abs(v.normal.y);
        CHECK((ny == doctest::Approx(1.0f) || ny == doctest::Approx(0.0f).epsilon(1e-4)));
    }
    // 6 分割: 1 区間 60 度 > 30 度なので平らな面。同じ三角形の 3 頂点の法線は同じ (六角柱)
    const TriangleList hex = tris(build_revolve_mesh(params({line({{100.0f, 0.0f}, {100.0f, 100.0f}})}, 360.0f, 6), 0.1f));
    REQUIRE(hex.size() == 6u * 2u * 3u * 2u);
    for (std::size_t i = 0; i < hex.size(); i += 3) {
        CHECK(text3d::dot(hex[i].normal, hex[i + 1].normal) == doctest::Approx(1.0f));
        CHECK(text3d::dot(hex[i].normal, hex[i + 2].normal) == doctest::Approx(1.0f));
        // 面の法線は面に垂直
        const Vec3 w = text3d::normalize(text3d::cross(hex[i + 1].pos - hex[i].pos, hex[i + 2].pos - hex[i].pos));
        CHECK(std::abs(text3d::dot(w, hex[i].normal)) == doctest::Approx(1.0f).epsilon(1e-4));
    }
    // 64 分割はなめらか (同じ三角形でも頂点ごとに法線が違う)
    const TriangleList smooth = tris(build_revolve_mesh(params({line({{100.0f, 0.0f}, {100.0f, 100.0f}})}, 360.0f, 64), 0.1f));
    CHECK(text3d::dot(smooth[0].normal, smooth[1].normal) < 0.9999f);
}

TEST_CASE("回転体: 曲線の断面 (円) はなめらかなトーラス") {
    // 中心 (100, 0)・半径 30 の円
    const float h = 30.0f * 0.5522847f;
    PathContour c;
    c.points = {{{100.0f, -30.0f}, {-h, 0.0f}, {h, 0.0f}, true},
                {{130.0f, 0.0f}, {0.0f, -h}, {0.0f, h}, true},
                {{100.0f, 30.0f}, {h, 0.0f}, {-h, 0.0f}, true},
                {{70.0f, 0.0f}, {0.0f, h}, {0.0f, -h}, true}};
    const TriangleList t = tris(build_revolve_mesh(params({c}, 360.0f, 96), 0.05f));
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    // パップスの定理: 2π × 100 × π × 30²
    CHECK(-text3d::test::signed_volume(t) == doctest::Approx(2.0 * kPi * 100.0 * kPi * 900.0).epsilon(5e-3));
    // 法線は断面の円の中心から外
    for (const MeshVertex& v : t) {
        const float r = std::hypot(v.pos.x, v.pos.z);
        const Vec3 center{v.pos.x * 100.0f / r, 0.0f, v.pos.z * 100.0f / r};
        CHECK(text3d::dot(text3d::normalize(v.pos - center), v.normal) > 0.99f);
    }
}

TEST_CASE("回転体: 初めの断面 (つぼ) から形が作れる") {
    const ProfilePath path = default_revolve_path();
    REQUIRE(path.size() == 1);
    CHECK_FALSE(path[0].closed);
    const text3d::TextMesh m = build_revolve_mesh(params(path), 0.1f);
    REQUIRE_FALSE(m.empty());
    text3d::test::check_triangle_winding(tris(m));
    CHECK(m.bounds.max.x == doctest::Approx(125.0f).epsilon(2e-2));
    CHECK(m.bounds.min.y == doctest::Approx(-160.0f).epsilon(1e-3));
    CHECK(m.bounds.max.y == doctest::Approx(150.0f).epsilon(1e-3));
}

TEST_CASE("回転体: 形の鍵・作り置き・粗い形") {
    Scene scene;
    const std::string id = add_revolve(scene);
    Object& o = scene.objects.back();
    CHECK(o.type == ObjectType::Revolve);
    CHECK(o.name == "回転体");
    CHECK(o.materials.front.empty());  // 質感は割り当てなしで足す (M2-12)
    CHECK(has_shape(o));
    CHECK(has_draft_shape(o));
    const std::string k0 = final_shape_key(o);
    CHECK_FALSE(k0.empty());
    o.revolve.path[0].points[1].smooth = !o.revolve.path[0].points[1].smooth;  // なめらかの印は形に関係ない
    CHECK(final_shape_key(o) == k0);
    o.revolve.path[0].closed = true;
    CHECK(final_shape_key(o) != k0);
    o.revolve.path[0].closed = false;
    o.revolve.angle = 180.0f;
    CHECK(final_shape_key(o) != k0);
    o.revolve.angle = 360.0f;
    o.revolve.segments = 65;
    CHECK(final_shape_key(o) != k0);
    o.revolve.segments = 64;
    CHECK(final_shape_key(o) == k0);

    SharedShapeCache shared;
    ShapeBuilder b(&shared);
    struct NoFonts final : GlyphSourceFactory {
        std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
    } fonts;
    const auto s1 = b.get(o, ShapeQuality::Final, fonts);
    REQUIRE(s1);
    CHECK(s1->ok);
    CHECK(s1->error.empty());
    CHECK(b.get(o, ShapeQuality::Final, fonts) == s1);
    CHECK(shared.find(s1->key) == s1);
    const auto d = b.get(o, ShapeQuality::Draft, fonts);
    REQUIRE(d);
    CHECK(d->mesh->triangle_count < s1->mesh->triangle_count);  // 粗い形は分割 32 まで・曲線 1px
    CHECK(make_revolve_shape_request(o, ShapeQuality::Draft).params.segments == kDraftRevolveSegments);

    // 角度 0 は空でも正しい形 (知らせない)。断面が無いときは知らせる
    o.revolve.angle = 0.0f;
    const auto z = b.get(o, ShapeQuality::Final, fonts);
    CHECK(z->ok);
    CHECK(z->mesh->empty());
    o.revolve.angle = 360.0f;
    o.revolve.path.clear();
    const auto e = b.get(o, ShapeQuality::Final, fonts);
    CHECK_FALSE(e->ok);
    CHECK_FALSE(e->error.empty());
    (void)id;
}

TEST_CASE("回転体: シーンデータに書いて読み戻せる・角度にキー・質感の枠") {
    Scene scene;
    const std::string id = add_revolve(scene);
    Object& o = scene.objects.back();
    o.revolve.angle = 270.0f;
    o.revolve.segments = 12;
    o.revolve.path.push_back(rect(150.0f, 0.0f, 200.0f, 40.0f));
    set_slot_material(scene, o, kSlotBack, text3d::MaterialPreset::Silver, {1.0f, 1.0f, 1.0f});
    CHECK(material_slot_label(o, kSlotBack) == std::string("裏"));
    REQUIRE(find_material(scene, o.materials.back));
    CHECK(find_material(scene, o.materials.back)->name == "回転体 裏");
    const std::string text = write_scene(scene);
    CHECK(text.find("\"revolve\"") != std::string::npos);
    CHECK(text.find("\"closed\"") != std::string::npos);  // 開いた輪郭だけ書く
    Scene back;
    REQUIRE(parse_scene(text, back).ok);
    const Object& r = back.objects.at(0);
    CHECK(r.type == ObjectType::Revolve);
    CHECK(r.revolve.angle == 270.0f);
    CHECK(r.revolve.segments == 12);
    REQUIRE(r.revolve.path.size() == 2);
    CHECK_FALSE(r.revolve.path[0].closed);
    CHECK(r.revolve.path[1].closed);
    CHECK(r.materials.back == o.materials.back);
    CHECK(final_shape_key(r) == final_shape_key(o));

    // 角度にキーを打てる (形を作り直す)
    const PropertyInfo info = property_info(back, id + ".revolve.angle");
    CHECK(info.dims == 1);
    CHECK(info.affects_shape);
    const std::vector<std::string> props = list_properties(back);
    CHECK(std::find(props.begin(), props.end(), id + ".revolve.angle") != props.end());

    // 裏は空なら表と同じ (背面のように側面へは落ちない)
    Object& x = back.objects.at(0);
    set_slot_material(back, x, kSlotBack, std::nullopt, {});
    set_slot_material(back, x, kSlotSide, text3d::MaterialPreset::Chrome, {1.0f, 1.0f, 1.0f});
    const text3d::MeshMaterials mm = object_materials(back, x, nullptr);
    CHECK(mm.text.back.roughness == mm.text.front.roughness);
    CHECK(mm.text.back.base_color.x == mm.text.front.base_color.x);
    CHECK(mm.text.side.base_color.y != doctest::Approx(mm.text.front.base_color.y));

    // 複製・コピー・貼り付けで断面も写る
    const std::string dup = duplicate_object(back, id);
    REQUIRE_FALSE(dup.empty());
    const Object* d = find_object(back, dup);
    REQUIRE(d);
    CHECK(d->revolve.path.size() == 2);
    CHECK_FALSE(d->revolve.path[0].closed);
}

TEST_CASE("パス: 開いた輪郭の区間・近い区間・端の点のなめらか") {
    PathContour c = line({{0.0f, 0.0f}, {100.0f, 0.0f}, {100.0f, 100.0f}});
    CHECK(path_segment_count(c) == 2);
    c.closed = true;
    CHECK(path_segment_count(c) == 3);
    c.closed = false;
    // 閉じる区間 (最後 → 最初) の上の点は、開いた輪郭では一番近い区間にならない
    const PathHit h = nearest_path_segment({c}, {50.0f, 50.0f});
    CHECK(h.segment != 2);
    CHECK(h.distance == doctest::Approx(50.0f).epsilon(1e-3));
    // 折れ線: 開いた輪郭は最初から最後まで、閉じた輪郭は最初の点を繰り返さない
    const text3d::Contour open = flatten_path_contour(c, 0.1f);
    REQUIRE(open.size() == 3);
    CHECK(open.back().y == 100.0f);
    c.closed = true;
    CHECK(flatten_path_contour(c, 0.1f).size() == 3);
    c.closed = false;
    // 端の点をなめらかにすると、無い側のハンドルは 0
    set_path_point_smooth(c, 0, true);
    CHECK(c.points[0].in.x == 0.0f);
    CHECK(c.points[0].in.y == 0.0f);
    CHECK(text3d::length(c.points[0].out) > 1.0f);
    set_path_point_smooth(c, 2, true);
    CHECK(text3d::length(c.points[2].out) == 0.0f);
    CHECK(text3d::length(c.points[2].in) > 1.0f);
}
