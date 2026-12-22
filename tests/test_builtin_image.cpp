#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>
#include <string>

#include "text3d/builtin_image.hpp"

using namespace text3d;

namespace {

int at(const Rgba8Image& m, int x, int y, int c) {
    return m.pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(m.width) + static_cast<std::size_t>(x)) * 4 +
                    static_cast<std::size_t>(c)];
}

// 列 x と x + 1 (右端なら左端) の差の平均
double column_step(const Rgba8Image& m, int x) {
    double sum = 0.0;
    for (int y = 0; y < m.height; ++y) {
        for (int c = 0; c < 3; ++c) sum += std::abs(at(m, x, y, c) - at(m, (x + 1) % m.width, y, c));
    }
    return sum / (m.height * 3.0);
}
double row_step(const Rgba8Image& m, int y) {
    double sum = 0.0;
    for (int x = 0; x < m.width; ++x) {
        for (int c = 0; c < 3; ++c) sum += std::abs(at(m, x, y, c) - at(m, x, (y + 1) % m.height, c));
    }
    return sum / (m.width * 3.0);
}

}  // namespace

TEST_CASE("内蔵の画像: パスと名前") {
    std::set<std::string> paths;
    for (int i = 0; i < kBuiltinImageCount; ++i) {
        const auto image = static_cast<BuiltinImage>(i);
        const std::string path = builtin_image_path(image);
        CHECK(is_builtin_image_path(path));
        CHECK(find_builtin_image(path).has_value());
        CHECK((find_builtin_image(path) == image));
        CHECK_FALSE(builtin_image_label(image).empty());
        paths.insert(path);
    }
    CHECK(paths.size() == static_cast<std::size_t>(kBuiltinImageCount));
    CHECK(builtin_image_path(BuiltinImage::WoodColor) == "builtin:wood_color");  // シーンデータに書く名前なので変えない
    CHECK_FALSE(find_builtin_image("builtin:marble_color").has_value());  // 新しい版で足した画像
    CHECK(is_builtin_image_path("builtin:marble_color"));
    CHECK_FALSE(find_builtin_image("wood_color").has_value());
    CHECK_FALSE(find_builtin_image("C:\\builtin\\wood_color").has_value());
}

TEST_CASE("内蔵の画像: 端が継ぎ目なくつながり、不透明で、模様がある") {
    constexpr int kSize = 256;
    for (int i = 0; i < kBuiltinImageCount; ++i) {
        const auto image = static_cast<BuiltinImage>(i);
        CAPTURE(builtin_image_path(image));
        const Rgba8Image m = make_builtin_image(image, kSize);
        REQUIRE(m.width == kSize);
        REQUIRE(m.height == kSize);
        REQUIRE(m.pixels.size() == static_cast<std::size_t>(kSize) * kSize * 4);
        double inside_x = 0.0, inside_y = 0.0;
        for (int k = 0; k < kSize - 1; ++k) {
            inside_x = std::max(inside_x, column_step(m, k));
            inside_y = std::max(inside_y, row_step(m, k));
        }
        CHECK(column_step(m, kSize - 1) <= inside_x);  // 端の段差が中の段差より目立たない
        CHECK(row_step(m, kSize - 1) <= inside_y + 0.01);
        CHECK(inside_y > 0.5);
        bool opaque = true;
        for (std::size_t k = 3; k < m.pixels.size(); k += 4) opaque = opaque && m.pixels[k] == 255;
        CHECK(opaque);
        CHECK((make_builtin_image(image, kSize).pixels == m.pixels));  // いつ作っても同じ
    }
}

TEST_CASE("内蔵の画像: 法線は長さが 1 で、外を向き、平均すると傾かない") {
    for (const BuiltinImage image : {BuiltinImage::WoodNormal, BuiltinImage::ConcreteNormal}) {
        const Rgba8Image m = make_builtin_image(image, 256);
        double sum[3] = {};
        float worst = 0.0f;
        for (std::size_t k = 0; k < m.pixels.size(); k += 4) {
            float n[3];
            for (std::size_t c = 0; c < 3; ++c) {
                n[c] = static_cast<float>(m.pixels[k + c]) / 127.5f - 1.0f;
                sum[c] += static_cast<double>(n[c]);
            }
            worst = std::max(worst, std::fabs(std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) - 1.0f));
        }
        CHECK(worst < 0.02f);
        const double count = static_cast<double>(m.pixels.size() / 4);
        CHECK(std::fabs(sum[0] / count) < 0.01);
        CHECK(std::fabs(sum[1] / count) < 0.01);
        CHECK(sum[2] / count > 0.9);
    }
}
