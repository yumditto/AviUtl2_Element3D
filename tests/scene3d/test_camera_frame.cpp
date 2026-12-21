// カメラの枠 (エディタの視点に出す四角すい。12/22)
#include <doctest.h>

#include <cmath>
#include <cstddef>

#include "scene3d/camera_object.hpp"
#include "scene3d/frame.hpp"

using namespace scene3d;

namespace {

// 枠の 4 隅を、そのカメラ自身で写すと画面の 4 隅に来る (幅 w・高さ h)
void check_corners_fill_screen(const Camera& c, float w, float h) {
    const auto corners = camera_frame_corners(c, w / h);
    const FrameCamera fc = make_frame_camera(&c, w, h, h);
    const float expect[4][2] = {{0.0f, 0.0f}, {w, 0.0f}, {w, h}, {0.0f, h}};
    for (std::size_t i = 0; i < 4; ++i) {
        const text3d::ScreenPoint sp = text3d::project_to_screen(fc.view_proj, corners[i], w, h);
        REQUIRE(sp.visible);
        CHECK(sp.x == doctest::Approx(expect[i][0]).epsilon(1e-3).scale(w));
        CHECK(sp.y == doctest::Approx(expect[i][1]).epsilon(1e-3).scale(h));
    }
}

}  // namespace

TEST_CASE("カメラの枠: 4 隅はそのカメラの画面の 左上・右上・右下・左下 (注視点の面)") {
    Camera c;
    c.position = {0.0f, 0.0f, -1000.0f};
    c.target = {0.0f, 0.0f, 0.0f};
    c.fov = 40.0f;
    check_corners_fill_screen(c, 1920.0f, 1080.0f);
    // 注視点の面にある
    for (const text3d::Vec3& p : camera_frame_corners(c, 16.0f / 9.0f)) CHECK(p.z == doctest::Approx(0.0f).epsilon(1e-4).scale(1000.0));
}

TEST_CASE("カメラの枠: 斜めのカメラ・傾き・縦長でも画面の 4 隅に合う") {
    Camera c;
    c.position = {500.0f, -700.0f, -900.0f};
    c.target = {30.0f, 40.0f, 50.0f};
    c.fov = 65.0f;
    c.roll = 25.0f;
    check_corners_fill_screen(c, 1080.0f, 1920.0f);
    check_corners_fill_screen(c, 640.0f, 480.0f);
}

TEST_CASE("カメラの枠: 視点と注視点が同じでも値が壊れない") {
    Camera c;
    c.position = {10.0f, 20.0f, 30.0f};
    c.target = c.position;
    for (const text3d::Vec3& p : camera_frame_corners(c, 1.5f)) {
        CHECK(std::isfinite(p.x));
        CHECK(std::isfinite(p.y));
        CHECK(std::isfinite(p.z));
    }
}
