#include <doctest.h>

#include <limits>

#include "scene3d/number_input.hpp"

using namespace scene3d;

TEST_CASE("数値の入力: 数と四則演算・かっこ") {
    CHECK(*eval_number("120", 0.0) == doctest::Approx(120.0));
    CHECK(*eval_number("-45.5", 0.0) == doctest::Approx(-45.5));
    CHECK(*eval_number(".5", 0.0) == doctest::Approx(0.5));
    CHECK(*eval_number("100+20", 0.0) == doctest::Approx(120.0));
    CHECK(*eval_number("1920/2-100", 0.0) == doctest::Approx(860.0));
    CHECK(*eval_number("(1920-200)/2", 0.0) == doctest::Approx(860.0));
    CHECK(*eval_number("2*-3", 0.0) == doctest::Approx(-6.0));
    CHECK(*eval_number(" 10 + 5 ", 0.0) == doctest::Approx(15.0));
}

TEST_CASE("数値の入力: 今の値から") {
    CHECK(*eval_number("*2", 30.0) == doctest::Approx(60.0));
    CHECK(*eval_number("/4", 30.0) == doctest::Approx(7.5));
    CHECK(*eval_number("+=10", 30.0) == doctest::Approx(40.0));
    CHECK(*eval_number("-=10", 30.0) == doctest::Approx(20.0));
    CHECK(*eval_number("*=1+1", 30.0) == doctest::Approx(60.0));
    // 先頭の + - は符号 (今の値は使わない)
    CHECK(*eval_number("+10", 30.0) == doctest::Approx(10.0));
    CHECK(*eval_number("-10", 30.0) == doctest::Approx(-10.0));
}

TEST_CASE("数値の入力: 全角・単位") {
    CHECK(*eval_number("\xEF\xBC\x91\xEF\xBC\x92\xEF\xBC\x90", 0.0) == doctest::Approx(120.0));  // １２０
    CHECK(*eval_number("\xEF\xBC\x91\xEF\xBC\x90\xEF\xBC\x8B\xEF\xBC\x95", 0.0) == doctest::Approx(15.0));  // １０＋５
    CHECK(*eval_number("3\xC3\x97" "4", 0.0) == doctest::Approx(12.0));                       // 3×4
    CHECK(*eval_number("\xE2\x88\x92" "5", 0.0) == doctest::Approx(-5.0));                    // −5
    CHECK(*eval_number("90\xC2\xB0", 0.0) == doctest::Approx(90.0));                          // 90°
    CHECK(*eval_number("150%", 0.0) == doctest::Approx(150.0));
    CHECK(*eval_number("200px", 0.0) == doctest::Approx(200.0));
    CHECK(*eval_number("1,000", 0.0) == doctest::Approx(1000.0));
}

TEST_CASE("数値の入力: 読めないときは値を変えない") {
    CHECK_FALSE(eval_number("", 1.0));
    CHECK_FALSE(eval_number("abc", 1.0));
    CHECK_FALSE(eval_number("1/0", 1.0));
    CHECK_FALSE(eval_number("/0", 1.0));
    CHECK_FALSE(eval_number("(1+2", 1.0));
    CHECK_FALSE(eval_number("1.2.3", 1.0));
    CHECK_FALSE(eval_number("1e999", 1.0));
    CHECK_FALSE(eval_number("*", 1.0));
}

TEST_CASE("大きさのリンク: 比率を保って 3 つを動かす") {
    float v[3] = {160.0f, 240.0f, 160.0f};
    scale_linked(v, 1, 480.0f);  // 高さを 2 倍
    CHECK(v[0] == doctest::Approx(320.0f));
    CHECK(v[1] == doctest::Approx(480.0f));
    CHECK(v[2] == doctest::Approx(320.0f));
    // 同じ値なら同じ値で動く
    float same[3] = {200.0f, 200.0f, 200.0f};
    scale_linked(same, 0, 250.0f);
    CHECK(same[0] == doctest::Approx(250.0f));
    CHECK(same[1] == doctest::Approx(250.0f));
    CHECK(same[2] == doctest::Approx(250.0f));
    // 0 の値は比率では 0 のまま (平面の奥行き)
    float plane[3] = {300.0f, 300.0f, 0.0f};
    scale_linked(plane, 0, 150.0f);
    CHECK(plane[0] == doctest::Approx(150.0f));
    CHECK(plane[1] == doctest::Approx(150.0f));
    CHECK(plane[2] == doctest::Approx(0.0f));
}

TEST_CASE("大きさのリンク: 元が 0 なら同じ差を足す・範囲に収める・軸が違えば何もしない") {
    float v[3] = {300.0f, 300.0f, 0.0f};
    scale_linked(v, 2, 20.0f);
    CHECK(v[0] == doctest::Approx(320.0f));
    CHECK(v[1] == doctest::Approx(320.0f));
    CHECK(v[2] == doctest::Approx(20.0f));
    float c[3] = {100.0f, 50.0f, 10.0f};
    scale_linked(c, 0, -100.0f, 0.0f, 100000.0f);  // 負は 0 に
    CHECK(c[0] == doctest::Approx(0.0f));
    CHECK(c[1] == doctest::Approx(0.0f));
    CHECK(c[2] == doctest::Approx(0.0f));
    float d[3] = {1.0f, 2.0f, 3.0f};
    scale_linked(d, 3, 10.0f);
    CHECK(d[0] == 1.0f);
    CHECK(d[1] == 2.0f);
    CHECK(d[2] == 3.0f);
}

TEST_CASE("入力欄の塗り: よく使う範囲の中の割合") {
    CHECK(fill_ratio(0.0f, 0.0f, 100.0f) == 0.0f);
    CHECK(fill_ratio(50.0f, 0.0f, 200.0f) == doctest::Approx(0.25f));
    CHECK(fill_ratio(60.0f, 20.0f, 100.0f) == doctest::Approx(0.5f));  // 0 から始まらない範囲
    // 打てる範囲はもっと広いので、外の値は端に止める
    CHECK(fill_ratio(5000.0f, 0.0f, 200.0f) == 1.0f);
    CHECK(fill_ratio(-10.0f, 0.0f, 200.0f) == 0.0f);
    // 範囲が無い (位置など)・数でない値は塗らない
    CHECK(fill_ratio(50.0f, 0.0f, 0.0f) == 0.0f);
    CHECK(fill_ratio(50.0f, 100.0f, 0.0f) == 0.0f);
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    CHECK(fill_ratio(nan, 0.0f, 100.0f) == 0.0f);
    CHECK(fill_ratio(50.0f, nan, 100.0f) == 0.0f);
    CHECK(fill_ratio(inf, 0.0f, 100.0f) == 1.0f);
}
