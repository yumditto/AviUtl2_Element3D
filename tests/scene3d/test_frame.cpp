#include <doctest.h>

#include <cmath>

#include "material_helpers.hpp"
#include "scene3d/frame.hpp"

using namespace scene3d;
using text3d::Vec3;

namespace {

Vec3 apply(const text3d::Mat4& m, Vec3 p) {
    const text3d::Vec4 v = m * text3d::Vec4{p.x, p.y, p.z, 1.0f};
    return {v.x, v.y, v.z};
}

Object text(std::string id, std::string parent = {}) {
    Object o;
    o.id = std::move(id);
    o.type = ObjectType::Text;
    o.parent = std::move(parent);
    return o;
}

}  // namespace

TEST_CASE("描く値: 位置・回転・拡大の行列") {
    Transform t;
    t.position = {10.0f, 20.0f, 30.0f};
    t.scale = {2.0f, 3.0f, 4.0f};
    const Vec3 p = apply(transform_matrix(t), {1.0f, 1.0f, 1.0f});
    CHECK(p.x == doctest::Approx(12.0f));
    CHECK(p.y == doctest::Approx(23.0f));
    CHECK(p.z == doctest::Approx(34.0f));
    // Z 軸 90 度: x → y (x右・y下の座標で、拡大の後に回す)
    Transform r;
    r.rotation = {0.0f, 0.0f, 90.0f};
    r.scale = {2.0f, 1.0f, 1.0f};
    const Vec3 q = apply(transform_matrix(r), {1.0f, 0.0f, 0.0f});
    CHECK(q.x == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(std::abs(q.y) == doctest::Approx(2.0f));
}

TEST_CASE("描く値: 親をたどる") {
    Scene s;
    Object root;
    root.id = "e1";
    root.transform.position = {100.0f, 0.0f, 0.0f};
    root.transform.scale = {2.0f, 2.0f, 2.0f};
    s.objects = {root, text("o1", "e1")};
    s.objects[1].transform.position = {10.0f, 0.0f, 0.0f};
    const Vec3 p = apply(world_matrix(s, s.objects[1]), {0.0f, 0.0f, 0.0f});
    CHECK(p.x == doctest::Approx(120.0f));
    // 親子の輪でも止まる
    s.objects[0].parent = "o1";
    (void)world_matrix(s, s.objects[1]);
    CHECK(is_visible(s, s.objects[1]));
}

TEST_CASE("描く値: 見えるかは親も見る") {
    Scene s;
    Object root;
    root.id = "e1";
    s.objects = {root, text("o1", "e1"), text("o2")};
    CHECK(frame_objects(s).size() == 2);
    s.objects[0].visible = false;
    const auto objs = frame_objects(s);
    REQUIRE(objs.size() == 1);
    CHECK(objs[0].object->id == "o2");
}

TEST_CASE("描く値: 面ごとの質感 (空は前面と同じ、無い id は既定)") {
    Scene s;
    Material red;
    red.id = "red";
    red.base_color = {1.0f, 0.0f, 0.0f};
    Material blue;
    blue.id = "blue";
    blue.base_color = {0.0f, 0.0f, 1.0f};
    s.materials = {red, blue};
    Object o = text("o1");
    o.materials.front = "red";
    o.materials.side = "blue";
    o.borders.resize(2);
    o.borders[0].width = 8.0f;
    o.borders[0].material = "blue";
    o.borders[1].width = 4.0f;
    const text3d::MeshMaterials m = object_materials(s, o);
    CHECK(m.text.front.base_color.x == doctest::Approx(1.0f));
    CHECK(m.text.bevel.base_color.x == doctest::Approx(1.0f));  // 空 → 前面
    CHECK(m.text.side.base_color.z == doctest::Approx(1.0f));
    CHECK(m.text.back.base_color.z == doctest::Approx(1.0f));   // 空 → 側面
    CHECK(m.borders[0].front.base_color.z == doctest::Approx(1.0f));
    CHECK(m.borders[1].front.base_color.x == doctest::Approx(1.0f));  // 空 → 文字の前面
    o.materials.front = "none";
    // 無い質感・割り当てなし (なし): 白 (非金属) (M2-12)
    const text3d::PbrMaterial white = text3d::preset_material(text3d::MaterialPreset::WhitePlastic);
    CHECK(test::same_look(object_materials(s, o).text.front, white));
    o.materials.front.clear();
    CHECK(test::same_look(object_materials(s, o).text.front, white));
}

TEST_CASE("描く値: カメラ (画角は出力の高さで決まり、描く大きさを変えても写り方は同じ)") {
    Camera c;
    c.position = {0.0f, 0.0f, -1000.0f};
    c.fov = 40.0f;
    const FrameCamera full = make_frame_camera(&c, 1920.0f, 1080.0f, 1080.0f);
    CHECK(full.focal_px == doctest::Approx(text3d::focal_px_from_fov_y(1080.0f, 40.0f)));
    // ピントの距離が 0 (既定) なら注視点までの距離
    CHECK(full.focus_distance == doctest::Approx(1000.0f));
    c.focus = 640.0f;
    CHECK(make_frame_camera(&c, 1920.0f, 1080.0f, 1080.0f).focus_distance == doctest::Approx(640.0f));
    // 半分の大きさで描く (エディタ): 焦点距離も半分
    const FrameCamera half = make_frame_camera(&c, 960.0f, 540.0f, 1080.0f, 0.5f);
    CHECK(half.focal_px == doctest::Approx(full.focal_px * 0.5f));
    // 点 (100, 50, 0) は画面の同じ割合の位置に写る
    const auto a = text3d::project_to_screen(full.view_proj, {100.0f, 50.0f, 0.0f}, 1920.0f, 1080.0f);
    const auto b = text3d::project_to_screen(half.view_proj, {100.0f, 50.0f, 0.0f}, 960.0f, 540.0f);
    CHECK(a.x / 1920.0f == doctest::Approx(b.x / 960.0f));
    CHECK(a.y / 1080.0f == doctest::Approx(b.y / 540.0f));
    // カメラなし・視点と注視点が同じでも行列が作れる
    Camera same;
    same.position = same.target;
    const FrameCamera d = make_frame_camera(&same, 100.0f, 100.0f, 100.0f);
    CHECK(std::isfinite(d.view_proj.m[0][0]));
    CHECK(std::isfinite(make_frame_camera(nullptr, 100.0f, 100.0f, 0.0f).view_proj.m[0][0]));
}

TEST_CASE("描く値: 注視点のまわりの角度は orbit_eye の逆") {
    const Vec3 target{10.0f, -20.0f, 30.0f};
    for (float yaw : {0.0f, 30.0f, -120.0f, 170.0f}) {
        for (float pitch : {0.0f, 25.0f, -60.0f}) {
            const Vec3 eye = text3d::orbit_eye(target, yaw, pitch, 800.0f);
            const OrbitAngles a = orbit_angles(target, eye);
            CHECK(a.distance == doctest::Approx(800.0f));
            CHECK(a.yaw_deg == doctest::Approx(yaw).epsilon(1e-3));
            CHECK(a.pitch_deg == doctest::Approx(pitch).epsilon(1e-3));
        }
    }
    CHECK(orbit_angles(target, target).distance == 0.0f);
}

TEST_CASE("描く値: 視点の向き (正面から見ると right = +x, down = +y)") {
    const CameraBasis b = camera_basis({0.0f, 0.0f, -1000.0f}, {0.0f, 0.0f, 0.0f});
    CHECK(b.right.x == doctest::Approx(1.0f));
    CHECK(b.down.y == doctest::Approx(1.0f));
    CHECK(b.forward.z == doctest::Approx(1.0f));
}

TEST_CASE("フレーム: レンズ (ドリーズーム) は注視点の面の大きさを保つ") {
    const text3d::Vec3 target{10.0f, -20.0f, 0.0f};
    const text3d::Vec3 eye{10.0f, -20.0f, -1000.0f};
    for (const float to : {10.0f, 40.0f, 90.0f, 140.0f}) {
        const text3d::Vec3 e2 = dolly_zoom_eye(eye, target, 40.0f, to);
        const float before = text3d::focal_px_from_fov_y(1080.0f, 40.0f) / text3d::length(eye - target);
        const float after = text3d::focal_px_from_fov_y(1080.0f, to) / text3d::length(e2 - target);
        CHECK(after == doctest::Approx(before).epsilon(1e-4));
        // 向きは変わらない
        CHECK(e2.x == doctest::Approx(10.0f));
        CHECK(e2.y == doctest::Approx(-20.0f));
    }
    // 広げると近づく
    CHECK(text3d::length(dolly_zoom_eye(eye, target, 40.0f, 90.0f) - target) < 1000.0f);
}
