#include <doctest.h>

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
