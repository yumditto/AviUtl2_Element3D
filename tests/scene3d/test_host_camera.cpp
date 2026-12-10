#include <doctest.h>

#include <cmath>

#include "scene3d/frame.hpp"
#include "scene3d/host_camera.hpp"
#include "text3d/camera.hpp"

using namespace scene3d;
using text3d::Vec3;

namespace {

text3d::ScreenPoint project(const Camera& c, Vec3 p) {
    const FrameCamera fc = make_frame_camera(&c, 1920.0f, 1080.0f, 1080.0f);
    return text3d::project_to_screen(fc.view_proj, p, 1920.0f, 1080.0f);
}

}  // namespace

TEST_CASE("本体のカメラ: 既定のカメラは z=0 の面を 1:1 で写す") {
    HostCamera h;  // (0,0,-1024) から原点、上 = (0,-1,0)、d = 1024
    Camera base;
    base.id = "c1";
    base.focus = 777.0f;
    const Camera c = camera_from_host(h, 1080.0f, base);
    CHECK(c.id == "c1");
    CHECK(c.focus == doctest::Approx(777.0f));
    CHECK(c.position.z == doctest::Approx(-1024.0f));
    CHECK(c.fov == doctest::Approx(2.0 * std::atan(540.0 / 1024.0) * 180.0 / 3.14159265358979).epsilon(1e-4));
    CHECK(c.roll == doctest::Approx(0.0f).epsilon(1e-4));

    const auto right = project(c, {100.0f, 0.0f, 0.0f});
    CHECK(right.visible);
    CHECK(right.x == doctest::Approx(1060.0f).epsilon(1e-3));
    CHECK(right.y == doctest::Approx(540.0f).epsilon(1e-3));
    const auto below = project(c, {0.0f, 100.0f, 0.0f});
    CHECK(below.x == doctest::Approx(960.0f).epsilon(1e-3));
    CHECK(below.y == doctest::Approx(640.0f).epsilon(1e-3));
}

TEST_CASE("本体のカメラ: 上方向を回すと、その逆向きが画面の真下に写る") {
    HostCamera h;
    h.up = {1.0f, 0.0f, 0.0f};  // 画面の上 = 世界の +x
    const Camera c = camera_from_host(h, 1080.0f, Camera{});
    const auto down = project(c, {-100.0f, 0.0f, 0.0f});
    CHECK(down.x == doctest::Approx(960.0f).epsilon(1e-3));
    CHECK(down.y == doctest::Approx(640.0f).epsilon(1e-3));
    const auto up = project(c, {100.0f, 0.0f, 0.0f});
    CHECK(up.y == doctest::Approx(440.0f).epsilon(1e-3));
}

TEST_CASE("本体のカメラ: 斜めから見ても上方向が画面の上になる") {
    HostCamera h;
    h.eye = {600.0f, -300.0f, -800.0f};
    h.target = {50.0f, 20.0f, 0.0f};
    // 視線に直交する「上」(世界の -y に近い向き)
    const Vec3 f = text3d::normalize(h.target - h.eye);
    const Vec3 world_up{0.0f, -1.0f, 0.0f};
    h.up = text3d::normalize(world_up - f * text3d::dot(world_up, f));
    const Camera c = camera_from_host(h, 1080.0f, Camera{});
    CHECK(c.roll == doctest::Approx(0.0f).epsilon(1e-3));
    const auto above = project(c, h.target + h.up * 50.0f);
    CHECK(above.x == doctest::Approx(960.0f).epsilon(1e-3));
    CHECK(above.y < 540.0f);
}

TEST_CASE("本体のカメラ: 傾き rz は時計回りに足す") {
    HostCamera h;
    h.tilt = 90.0f;
    const Camera c = camera_from_host(h, 1080.0f, Camera{});
    CHECK(c.roll == doctest::Approx(90.0f));
    // 世界の右 (+x) にある点は、時計回りに 90 度回って画面の下へ
    const auto p = project(c, {100.0f, 0.0f, 0.0f});
    CHECK(p.x == doctest::Approx(960.0f).epsilon(1e-3));
    CHECK(p.y == doctest::Approx(640.0f).epsilon(1e-3));
}

TEST_CASE("本体のカメラ: 壊れた値は元のカメラの値を使う") {
    Camera base;
    base.position = {1.0f, 2.0f, -500.0f};
    base.fov = 33.0f;
    HostCamera h;
    h.eye = h.target;  // 向きが決まらない
    h.screen_distance = 0.0f;
    h.up = {NAN, 0.0f, 0.0f};
    const Camera c = camera_from_host(h, 1080.0f, base);
    CHECK(c.position.z == doctest::Approx(-500.0f));
    CHECK(c.fov == doctest::Approx(33.0f));
    CHECK(std::isfinite(c.roll));
}
