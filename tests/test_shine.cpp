#include <doctest.h>

#include "text3d/shine.hpp"

using namespace text3d;

TEST_CASE("シャイン: 帯の中心は文字の外側から外側まで動く") {
    Bounds b{{-100, -50, 0}, {100, 50, 10}};
    ShineParams p;
    p.angle_deg = 0.0f;
    p.width = 40.0f;
    p.position = 0.0f;
    CHECK(shine_center(b, p) == doctest::Approx(-120.0f));
    p.position = 1.0f;
    CHECK(shine_center(b, p) == doctest::Approx(120.0f));
    p.position = 0.5f;
    CHECK(shine_center(b, p) == doctest::Approx(0.0f));
    // 45 度: 角の (100,50) が一番先
    p.angle_deg = 45.0f;
    p.position = 1.0f;
    CHECK(shine_center(b, p) == doctest::Approx(150.0f * 0.70710678f + 20.0f).epsilon(1e-4));
}

TEST_CASE("シャイン: 帯の中は 1、外は 0、ぼかしで滑らかに落ちる") {
    const Vec2 d = shine_direction(0.0f);
    CHECK(shine_profile({0, 0, 0}, d, 0.0f, 40.0f, 0.5f) == doctest::Approx(1.0f));
    CHECK(shine_profile({9, 0, 0}, d, 0.0f, 40.0f, 0.5f) == doctest::Approx(1.0f));   // 内側 (10px まで)
    CHECK(shine_profile({25, 0, 0}, d, 0.0f, 40.0f, 0.5f) == doctest::Approx(0.0f));  // 外 (20px より外)
    const float mid = shine_profile({15, 0, 0}, d, 0.0f, 40.0f, 0.5f);
    CHECK(mid == doctest::Approx(0.5f));
    // 向きに直交する方向には変わらない
    CHECK(shine_profile({0, 300, 0}, d, 0.0f, 40.0f, 0.5f) == doctest::Approx(1.0f));
    // 幅 0 は無し
    CHECK(shine_profile({0, 0, 0}, d, 0.0f, 0.0f, 0.5f) == doctest::Approx(0.0f));
    // 正の角度は「/」の向き: y 下の座標で右下へ進む
    const Vec2 d30 = shine_direction(30.0f);
    CHECK(d30.x > 0.0f);
    CHECK(d30.y > 0.0f);
}

TEST_CASE("シャイン: 自動で流す位置") {
    CHECK(shine_auto_position(0.0, 0.5, 0.0, 1.0) == doctest::Approx(0.0f));
    CHECK(shine_auto_position(1.0, 0.5, 0.0, 1.0) == doctest::Approx(0.5f));
    CHECK(shine_auto_position(5.0, 0.5, 0.0, 1.0) == doctest::Approx(1.0f));  // 1 回だけ
    CHECK(shine_auto_position(3.25, 0.0, 2.0, 0.5) == doctest::Approx(1.0f));  // 2 秒ごと: 1.25 秒目は流れ終わり
    CHECK(shine_auto_position(2.25, 0.0, 2.0, 0.5) == doctest::Approx(0.5f));
    CHECK(shine_auto_position(2.75, 0.0, 2.0, 0.5) == doctest::Approx(1.0f));
}

TEST_CASE("シャイン: 当てる面のビット") {
    CHECK(shine_slot_mask(ShineTarget::TextFrontBevel) == 0x3u);
    CHECK(shine_slot_mask(ShineTarget::AllFrontBevel) == 0x33333u);
    CHECK(shine_slot_mask(ShineTarget::Everything) == 0xfffffu);
}
