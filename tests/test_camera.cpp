#include <doctest.h>

#include <cmath>

#include "text3d/camera.hpp"
#include "text3d/mesh.hpp"

using namespace text3d;

namespace {

constexpr float kW = 1920.0f;
constexpr float kH = 1080.0f;

Mat4 default_view_proj(const Camera& cam = {}) {
    return perspective_px(kW, kH, cam.focal_px, cam.near_z, cam.far_z) * view_matrix(cam);
}

// 画面 (x右/y下) での符号付き面積。正なら見た目で時計回り
float screen_signed_area(const ScreenPoint* p, int n) {
    float a = 0.0f;
    for (int i = 0; i < n; ++i) {
        const ScreenPoint& u = p[i];
        const ScreenPoint& v = p[(i + 1) % n];
        a += u.x * v.y - v.x * u.y;
    }
    return 0.5f * a;
}

}  // namespace

TEST_CASE("既定のカメラ: z=0 の面は 1 単位 = 1 画素で、原点が画面中央に写る") {
    const Mat4 vp = default_view_proj();
    const ScreenPoint o = project_to_screen(vp, {0, 0, 0}, kW, kH);
    REQUIRE(o.visible);
    CHECK(o.x == doctest::Approx(kW / 2));
    CHECK(o.y == doctest::Approx(kH / 2));

    const ScreenPoint p = project_to_screen(vp, {100, 50, 0}, kW, kH);
    CHECK(p.x == doctest::Approx(kW / 2 + 100).epsilon(1e-4));
    CHECK(p.y == doctest::Approx(kH / 2 + 50).epsilon(1e-4));  // y下 のまま画面の下へ
}

TEST_CASE("透視: 奥の物ほど小さく、深度は near→0 far→1 で単調に増える") {
    Camera cam;
    const Mat4 vp = default_view_proj(cam);
    const ScreenPoint near_pt = project_to_screen(vp, {100, 0, 0}, kW, kH);
    const ScreenPoint far_pt = project_to_screen(vp, {100, 0, 1024}, kW, kH);
    CHECK(far_pt.x - kW / 2 == doctest::Approx(50.0f).epsilon(1e-4));  // 距離 2 倍で半分
    CHECK(near_pt.depth < far_pt.depth);

    const ScreenPoint at_near = project_to_screen(vp, {0, 0, cam.eye.z + cam.near_z}, kW, kH);
    const ScreenPoint at_far = project_to_screen(vp, {0, 0, cam.eye.z + cam.far_z}, kW, kH);
    CHECK(at_near.depth == doctest::Approx(0.0f));
    CHECK(at_far.depth == doctest::Approx(1.0f));

    const ScreenPoint behind = project_to_screen(vp, {0, 0, cam.eye.z - 10}, kW, kH);
    CHECK_FALSE(behind.visible);
}

TEST_CASE("look_at: 正規直交で、視点を回り込ませても注視点は画面中央") {
    Camera cam;
    cam.eye = {1024, -300, 0};  // 右上から見る
    cam.target = {0, 0, 0};
    const Mat4 v = view_matrix(cam);
    for (int i = 0; i < 3; ++i) {
        const Vec3 row{v.m[i][0], v.m[i][1], v.m[i][2]};
        CHECK(length(row) == doctest::Approx(1.0f));
        for (int j = i + 1; j < 3; ++j) {
            CHECK(dot(row, Vec3{v.m[j][0], v.m[j][1], v.m[j][2]}) == doctest::Approx(0.0f).epsilon(1e-6));
        }
    }
    const ScreenPoint c = project_to_screen(default_view_proj(cam), cam.target, kW, kH);
    CHECK(c.x == doctest::Approx(kW / 2));
    CHECK(c.y == doctest::Approx(kH / 2));

    // 真上から見ても壊れない
    cam.eye = {0, -1000, 0};
    const ScreenPoint top = project_to_screen(default_view_proj(cam), cam.target, kW, kH);
    CHECK(top.x == doctest::Approx(kW / 2));
    CHECK(top.y == doctest::Approx(kH / 2));
}

TEST_CASE("傾き: 正の角度で像が時計回りに回る") {
    Camera cam;
    cam.roll_deg = 90.0f;
    // 右にある点は (時計回りに 90 度で) 下に写る
    const ScreenPoint p = project_to_screen(default_view_proj(cam), {100, 0, 0}, kW, kH);
    CHECK(p.x == doctest::Approx(kW / 2).epsilon(1e-4));
    CHECK(p.y == doctest::Approx(kH / 2 + 100).epsilon(1e-4));
}

TEST_CASE("視野角と焦点距離の換算は往復で一致する") {
    const float f = focal_px_from_fov_y(kH, 60.0f);
    CHECK(fov_y_from_focal_px(kH, f) == doctest::Approx(60.0f));
    CHECK(focal_px_from_fov_y(kH, 90.0f) == doctest::Approx(kH / 2));
}

TEST_CASE("頂点順の規約: 視点を向いた面は画面で時計回りに写る (D3D の既定の表面と同じ)") {
    // D3D11 は FrontCounterClockwise=FALSE のとき、レンダーターゲット上 (y下) で時計回りの面を表とする。
    // core の「表面を見て時計回り」の規約がそのまま当てはまることを、回転させた面でも確かめる
    for (float ry : {0.0f, 30.0f, -60.0f}) {
        const QuadList q = make_quad({0, 0, 0}, 200, 100, rotation_y(ry), {});
        Camera cam;
        const Mat4 vp = default_view_proj(cam);
        ScreenPoint s[4];
        for (int i = 0; i < 4; ++i) s[i] = project_to_screen(vp, q[static_cast<size_t>(i)].pos, kW, kH);
        CHECK(screen_signed_area(s, 4) > 0.0f);

        // 裏側から見ると反時計回り
        cam.eye = {0, 0, 1024};
        const Mat4 back = default_view_proj(cam);
        for (int i = 0; i < 4; ++i) s[i] = project_to_screen(back, q[static_cast<size_t>(i)].pos, kW, kH);
        CHECK(screen_signed_area(s, 4) < 0.0f);
    }
}

TEST_CASE("make_transform: 回転してから平行移動する") {
    const Mat4 m = make_transform(rotation_z(90), {10, 20, 30});
    const Vec4 p = m * Vec4{1, 0, 0, 1};
    CHECK(p.x == doctest::Approx(10.0f));
    CHECK(p.y == doctest::Approx(21.0f));
    CHECK(p.z == doctest::Approx(30.0f));
    CHECK(p.w == doctest::Approx(1.0f));
}

TEST_CASE("orbit_eye: 既定は正面、pitch 正で上から、yaw で横へ回り込む") {
    const Vec3 t{10, 20, 30};
    const Vec3 front = orbit_eye(t, 0, 0, 500);
    CHECK(front.x == doctest::Approx(10.0f));
    CHECK(front.y == doctest::Approx(20.0f));
    CHECK(front.z == doctest::Approx(-470.0f));

    const Vec3 above = orbit_eye(t, 0, 90, 500);
    CHECK(above.y == doctest::Approx(20.0f - 500.0f));  // y下 なので上は負
    CHECK(above.z == doctest::Approx(30.0f).epsilon(1e-4));

    const Vec3 side = orbit_eye(t, 90, 0, 500);
    CHECK(length(side - t) == doctest::Approx(500.0f));
    CHECK(std::abs(side.x - t.x) == doctest::Approx(500.0f));
    CHECK(side.z == doctest::Approx(30.0f).epsilon(1e-4));

    // 回り込んでも注視点は画面中央に写る
    Camera cam;
    cam.eye = orbit_eye({}, 35, 20, 800);
    const ScreenPoint c = project_to_screen(default_view_proj(cam), {}, kW, kH);
    CHECK(c.x == doctest::Approx(kW / 2));
    CHECK(c.y == doctest::Approx(kH / 2));
}
