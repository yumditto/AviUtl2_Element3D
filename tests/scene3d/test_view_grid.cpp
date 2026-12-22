// 視点のグリッド (12/22): 床の線・セルの幅・視点の後ろを切る写し方
#include <doctest.h>

#include <cmath>

#include "scene3d/frame.hpp"

using namespace scene3d;

TEST_CASE("グリッド: セルの幅は距離に合わせた 10 の累乗") {
    CHECK(grid_spacing(1000.0f) == doctest::Approx(100.0f));
    CHECK(grid_spacing(300.0f) == doctest::Approx(100.0f));
    CHECK(grid_spacing(199.0f) == doctest::Approx(10.0f));
    CHECK(grid_spacing(5000.0f) == doctest::Approx(1000.0f));
    CHECK(grid_spacing(0.0f) == doctest::Approx(0.1f));
    CHECK(std::isfinite(grid_spacing(std::nanf(""))));
}

TEST_CASE("グリッド: 床 (y = 0) の線・原点を通る線が軸・10 本ごとが太い線") {
    const std::vector<GridLine> lines = grid_lines(0.0f, 0.0f, 100.0f, 20);
    CHECK(lines.size() == 82);
    int axis_x = 0, axis_z = 0, majors = 0;
    for (const GridLine& l : lines) {
        CHECK(l.a.y == 0.0f);
        CHECK(l.b.y == 0.0f);
        if (l.axis == 0) {
            ++axis_x;
            CHECK(l.a.z == doctest::Approx(0.0f));
            CHECK(l.a.x == doctest::Approx(-2000.0f));
            CHECK(l.b.x == doctest::Approx(2000.0f));
        }
        if (l.axis == 2) ++axis_z;
        if (l.major) ++majors;
        CHECK(l.fade > 0.0f);
        CHECK(l.fade <= 1.0f);
    }
    CHECK(axis_x == 1);
    CHECK(axis_z == 1);
    CHECK(majors == 10);  // -20・-10・0・10・20 の 5 本 × 2 の向き
}

TEST_CASE("グリッド: 真ん中は 10 セルの倍数に寄せる (原点から離れると軸の線は無い)") {
    const std::vector<GridLine> lines = grid_lines(5320.0f, -480.0f, 100.0f, 20);
    for (const GridLine& l : lines) {
        // x の線は 5000 を真ん中に 3000〜7000、z の線は 0 を真ん中に (z = 0 の X 軸はある)
        if (l.a.x == l.b.x) {
            CHECK(l.a.x >= 2999.0f);
            CHECK(l.a.x <= 7001.0f);
            CHECK(l.axis == -1);
        }
    }
    int axis_x = 0;
    for (const GridLine& l : lines) axis_x += l.axis == 0 ? 1 : 0;
    CHECK(axis_x == 1);
}

TEST_CASE("グリッド: 線分の写し方は点の写し方と同じ・視点の後ろの端は切る") {
    Camera c;
    c.position = {0.0f, -300.0f, -1000.0f};
    c.target = {0.0f, 0.0f, 0.0f};
    const FrameCamera fc = make_frame_camera(&c, 1920.0f, 1080.0f, 1080.0f);
    text3d::ScreenPoint a, b;
    // どちらも前: project_to_screen と同じ
    const text3d::Vec3 p{-200.0f, 0.0f, 100.0f}, q{300.0f, 0.0f, -50.0f};
    REQUIRE(project_segment(fc.view_proj, p, q, 1920.0f, 1080.0f, fc.near_z, a, b));
    const text3d::ScreenPoint pa = text3d::project_to_screen(fc.view_proj, p, 1920.0f, 1080.0f);
    CHECK(a.x == doctest::Approx(pa.x));
    CHECK(a.y == doctest::Approx(pa.y));
    // 片方が視点の後ろ: 前の端はそのまま、後ろの端は有限の値に切る
    const text3d::Vec3 behind{0.0f, 0.0f, -3000.0f};
    REQUIRE(project_segment(fc.view_proj, p, behind, 1920.0f, 1080.0f, fc.near_z, a, b));
    CHECK(a.x == doctest::Approx(pa.x));
    CHECK(std::isfinite(b.x));
    CHECK(std::isfinite(b.y));
    // どちらも後ろ: 描かない
    CHECK_FALSE(project_segment(fc.view_proj, behind, text3d::Vec3{100.0f, 0.0f, -2500.0f}, 1920.0f, 1080.0f, fc.near_z, a, b));
}
