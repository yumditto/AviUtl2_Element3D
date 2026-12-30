// 色を選ぶ窓の計算: 色相・彩度・明度への換算と、16 進の書き方 (M2-72)
#include <doctest.h>

#include "scene3d/color_pick.hpp"

using namespace scene3d;
using text3d::Vec3;

namespace {
void check_near(Vec3 a, Vec3 b) {
    CHECK(a.x == doctest::Approx(b.x).epsilon(1e-4));
    CHECK(a.y == doctest::Approx(b.y).epsilon(1e-4));
    CHECK(a.z == doctest::Approx(b.z).epsilon(1e-4));
}
}  // namespace

TEST_CASE("色を選ぶ窓: 256 段の色を換算して戻すと、同じ色になる") {
    for (int r = 0; r <= 255; r += 15) {
        for (int g = 0; g <= 255; g += 15) {
            for (int b = 0; b <= 255; b += 15) {
                const Vec3 rgb{static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f, static_cast<float>(b) / 255.0f};
                const Hsv c = rgb_to_hsv(rgb);
                CAPTURE(r);
                CAPTURE(g);
                CAPTURE(b);
                REQUIRE(c.h >= 0.0f);
                REQUIRE(c.h < 1.0f);
                REQUIRE(color_code(hsv_to_rgb(c)) == color_code(rgb));
            }
        }
    }
}

TEST_CASE("色を選ぶ窓: 色相の 6 つの色と、両端の赤") {
    check_near(hsv_to_rgb({0.0f, 1.0f, 1.0f}), {1.0f, 0.0f, 0.0f});
    check_near(hsv_to_rgb({1.0f / 6.0f, 1.0f, 1.0f}), {1.0f, 1.0f, 0.0f});
    check_near(hsv_to_rgb({2.0f / 6.0f, 1.0f, 1.0f}), {0.0f, 1.0f, 0.0f});
    check_near(hsv_to_rgb({3.0f / 6.0f, 1.0f, 1.0f}), {0.0f, 1.0f, 1.0f});
    check_near(hsv_to_rgb({4.0f / 6.0f, 1.0f, 1.0f}), {0.0f, 0.0f, 1.0f});
    check_near(hsv_to_rgb({5.0f / 6.0f, 1.0f, 1.0f}), {1.0f, 0.0f, 1.0f});
    check_near(hsv_to_rgb({1.0f, 1.0f, 1.0f}), {1.0f, 0.0f, 0.0f});
}

TEST_CASE("色を選ぶ窓: 灰色では色相を、黒では彩度も残す") {
    const Hsv keep{0.6f, 0.8f, 0.5f};
    const Hsv gray = rgb_to_hsv({0.4f, 0.4f, 0.4f}, keep);
    CHECK(gray.h == 0.6f);
    CHECK(gray.s == 0.0f);
    CHECK(gray.v == 0.4f);
    const Hsv black = rgb_to_hsv({0.0f, 0.0f, 0.0f}, keep);
    CHECK(black.h == 0.6f);
    CHECK(black.s == 0.8f);
    CHECK(black.v == 0.0f);
}

TEST_CASE("色を選ぶ窓: 256 段に丸めただけの差は、同じ色とみなす") {
    const Vec3 a{0.5f, 0.25f, 0.75f};
    CHECK(same_color(a, *parse_color_code(color_code(a), false)));
    CHECK_FALSE(same_color(a, {a.x + 1.0f / 255.0f, a.y, a.z}));
}

TEST_CASE("色の 16 進: 書いた物を読み、読めない物は断る") {
    CHECK(color_code({1.0f, 0.5f, 0.0f}) == "#FF8000");
    CHECK(color_code({2.0f, -1.0f, 0.0f}) == "#FF0000");
    CHECK(color_code(*parse_color_code(" 12abEF ", false)) == "#12ABEF");
    CHECK(color_code(*parse_color_code("#F80", true)) == "#FF8800");
    CHECK_FALSE(parse_color_code("#F80", false).has_value());
    CHECK_FALSE(parse_color_code("#FF80", true).has_value());
    CHECK_FALSE(parse_color_code("#GG0000", true).has_value());
    CHECK_FALSE(parse_color_code("#FF00001", true).has_value());
    CHECK_FALSE(parse_color_code("", true).has_value());
}
