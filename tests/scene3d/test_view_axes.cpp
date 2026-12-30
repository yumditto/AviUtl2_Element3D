// 視点の右上の「向きの印」と、向きを変える動き (M2-66)
#include <doctest.h>

#include <cmath>

#include "scene3d/frame.hpp"
#include "scene3d/view_axes.hpp"

using namespace scene3d;
using doctest::Approx;

namespace {

const AxisBall& ball(const std::array<AxisBall, 6>& balls, int axis, bool negative) {
    for (const AxisBall& b : balls) {
        if (b.axis == axis && b.negative == negative) return b;
    }
    FAIL("無い");
    return balls[0];
}

Camera turned(Camera c, int axis, bool negative) {
    const std::optional<ViewTurn> t = turn_to_axis(c, axis, negative);
    REQUIRE(t.has_value());
    apply_turn(c, *t, 1.0f);
    return c;
}

}  // namespace

TEST_CASE("向きの印: 正面からは X が右・Y が下・Z が奥") {
    const auto balls = axis_balls(Camera{});
    CHECK(ball(balls, 0, false).at.x == Approx(1.0f));
    CHECK(ball(balls, 1, false).at.y == Approx(1.0f));  // Y は下が＋
    CHECK(ball(balls, 2, false).depth == Approx(1.0f));
    CHECK(ball(balls, 0, true).at.x == Approx(-1.0f));
    // 奥のものから並ぶ (手前の −Z が最後)
    CHECK(balls.back().axis == 2);
    CHECK(balls.back().negative);
    CHECK(balls.front().axis == 2);
    // 真ん中は手前の丸が取る
    const std::optional<AxisBall> hit = hit_axis_ball(balls, {0.05f, 0.0f}, 0.2f);
    REQUIRE(hit.has_value());
    CHECK(hit->axis == 2);
    CHECK(hit->negative);
    CHECK_FALSE(hit_axis_ball(balls, {0.5f, 0.5f}, 0.2f).has_value());
}

TEST_CASE("向きの印: 傾きも含む (絵が時計回りに回る)") {
    Camera c;
    c.roll = 90.0f;
    const AxisBall x = ball(axis_balls(c), 0, false);
    CHECK(x.at.x == Approx(0.0f).epsilon(1e-4));
    CHECK(x.at.y == Approx(1.0f));
}

TEST_CASE("向きの印: 丸を押すと、その軸の側から見る") {
    Camera c;
    c.position = {300.0f, -400.0f, -800.0f};
    c.target = {50.0f, 20.0f, 10.0f};
    c.roll = 20.0f;
    const float dist = text3d::length(c.position - c.target);
    for (int axis = 0; axis < 3; ++axis) {
        for (const bool negative : {false, true}) {
            CAPTURE(axis);
            CAPTURE(negative);
            const Camera to = turned(c, axis, negative);
            CHECK(text3d::length(to.position - to.target) == Approx(dist).epsilon(1e-4));
            CHECK(to.target.x == c.target.x);
            CHECK(to.roll == 0.0f);
            // 押した丸が、手前の真ん中に来る
            const AxisBall b = ball(axis_balls(to), axis, negative);
            CHECK(b.depth == Approx(-1.0f).epsilon(1e-3));
            // もう一度押すと、反対側
            const AxisBall back = ball(axis_balls(turned(to, axis, negative)), axis, !negative);
            CHECK(back.depth == Approx(-1.0f).epsilon(1e-3));
        }
    }
}

TEST_CASE("向きの印: 途中も注視点と距離を保ち、近い方から回る") {
    Camera c;
    c.position = {-10.0f, 0.0f, 1000.0f};  // ほぼ真後ろ
    const std::optional<ViewTurn> t = turn_to_axis(c, 0, false);
    REQUIRE(t.has_value());
    CHECK(std::fabs(t->yaw_to - t->yaw_from) < 100.0f);
    const float dist = text3d::length(c.position - c.target);
    for (const float k : {0.0f, 0.25f, 0.5f, 0.9f}) {
        Camera m = c;
        apply_turn(m, *t, k);
        CHECK(text3d::length(m.position - m.target) == Approx(dist).epsilon(1e-4));
    }
    Camera start = c;
    apply_turn(start, *t, 0.0f);
    CHECK(start.position.z == Approx(c.position.z).epsilon(1e-4));
}

TEST_CASE("向きの印: 視点と注視点が同じなら何もしない") {
    Camera c;
    c.position = c.target;
    CHECK_FALSE(turn_to_axis(c, 0, false).has_value());
    CHECK_FALSE(orbit_camera(c, 10.0f, 0.0f));
    for (const AxisBall& b : axis_balls(c)) CHECK(std::isfinite(b.at.x + b.at.y + b.depth));
}

TEST_CASE("回り込み: 距離を保ち、真上・真下を越えない") {
    Camera c;
    REQUIRE(orbit_camera(c, 30.0f, 500.0f));
    CHECK(orbit_angles(c.target, c.position).pitch_deg == Approx(kOrbitPitchMax).epsilon(1e-3));
    CHECK(text3d::length(c.position - c.target) == Approx(1000.0f).epsilon(1e-4));
}
