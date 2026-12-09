#include <doctest.h>

#include <cmath>

#include "text3d/drop_shadow.hpp"

using namespace text3d;

namespace {

// 真ん中に不透明な四角 (x0..x1, y0..y1) がある画像
HdrImage box(int w, int h, int x0, int y0, int x1, int y1) {
    HdrImage img(w, h);
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) img.at(x, y) = {1.0f, 1.0f, 1.0f, 1.0f};
    }
    return img;
}

}  // namespace

TEST_CASE("影: ずらす量と σ") {
    DropShadowParams p;
    p.distance = 10.0f;
    p.angle_deg = 0.0f;
    CHECK(drop_shadow_offset(p).x == doctest::Approx(10.0f));
    CHECK(drop_shadow_offset(p).y == doctest::Approx(0.0f).epsilon(1e-5));
    p.angle_deg = 90.0f;  // 下
    CHECK(drop_shadow_offset(p).x == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(drop_shadow_offset(p).y == doctest::Approx(10.0f));
    p.blur = 0.5f;
    CHECK(drop_shadow_sigma(p) == 0.0f);
    p.blur = 8.0f;
    CHECK(drop_shadow_sigma(p) == doctest::Approx(2.0f));
    CHECK(drop_shadow_taps(2.0f) == 6);
    CHECK(drop_shadow_taps(1000.0f) == kMaxShadowTaps);
    CHECK(drop_shadow_taps(0.0f) == 0);
}

TEST_CASE("影: くっきりした影は α をそのままずらす") {
    const HdrImage img = box(40, 40, 10, 10, 20, 20);
    DropShadowParams p;
    p.opacity = 0.5f;
    p.blur = 0.0f;
    p.distance = 8.0f;
    p.angle_deg = 0.0f;
    const HdrImage mask = compute_drop_shadow_mask(img, p);
    CHECK(mask.pixels.empty());
    CHECK(drop_shadow_alpha(img, mask, p, 24, 15) == doctest::Approx(0.5f));  // 四角の右 8px
    CHECK(drop_shadow_alpha(img, mask, p, 30, 15) == doctest::Approx(0.0f));
    CHECK(drop_shadow_alpha(img, mask, p, 15, 25) == doctest::Approx(0.0f));
    // 画像の外から読むと 0
    p.distance = 100.0f;
    CHECK(drop_shadow_alpha(img, mask, p, 5, 15) == doctest::Approx(0.0f));
    // 試し描きの縮小: hdr が 2 倍の大きさなら、ずらす量も 2 倍
    const HdrImage big = box(80, 80, 20, 20, 40, 40);
    p.distance = 8.0f;
    CHECK(drop_shadow_alpha(big, mask, p, 48, 30, 2.0f) == doctest::Approx(0.5f));
    CHECK(drop_shadow_alpha(big, mask, p, 58, 30, 2.0f) == doctest::Approx(0.0f));
}

TEST_CASE("影: ぼかしは量を保ち、外へ広がる") {
    const HdrImage img = box(64, 64, 24, 24, 40, 40);
    DropShadowParams p;
    p.opacity = 1.0f;
    p.blur = 12.0f;
    p.distance = 0.0f;
    const HdrImage mask = compute_drop_shadow_mask(img, p);
    REQUIRE(mask.width == 32);
    REQUIRE(mask.height == 32);
    float sum = 0.0f;
    for (const Vec4& m : mask.pixels) sum += m.x;
    CHECK(sum == doctest::Approx(8.0f * 8.0f).epsilon(0.02));  // 1/2 の大きさで 8×8 の量
    const float center = drop_shadow_alpha(img, mask, p, 32, 32);
    const float edge = drop_shadow_alpha(img, mask, p, 40, 32);
    const float outside = drop_shadow_alpha(img, mask, p, 46, 32);
    CHECK(center == doctest::Approx(0.67f).epsilon(0.05));  // σ 3 (1/2 の画素) で幅 8 の四角の中心: erf(4/(3√2))^2
    CHECK(edge == doctest::Approx(0.5f).epsilon(0.15));
    CHECK(outside > 0.0f);
    CHECK(outside < edge);
}

TEST_CASE("影: 文字の後ろに重ねる") {
    // 不透明な所は変わらない
    const Vec4 opaque = drop_shadow_composite({0.5f, 0.4f, 0.3f, 1.0f}, {1.0f, 0.0f, 0.0f}, 0.8f);
    CHECK(opaque.x == doctest::Approx(0.5f));
    CHECK(opaque.w == doctest::Approx(1.0f));
    // 何もない所は影の色 × 濃さ
    const Vec4 empty = drop_shadow_composite({0, 0, 0, 0}, {1.0f, 0.5f, 0.0f}, 0.6f);
    CHECK(empty.x == doctest::Approx(0.6f));
    CHECK(empty.y == doctest::Approx(0.3f));
    CHECK(empty.w == doctest::Approx(0.6f));
    // 半透明の上: 後ろに置く
    const Vec4 half = drop_shadow_composite({0.25f, 0.25f, 0.25f, 0.5f}, {0, 0, 0}, 1.0f);
    CHECK(half.x == doctest::Approx(0.25f));
    CHECK(half.w == doctest::Approx(1.0f));
}
