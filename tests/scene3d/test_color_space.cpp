#include "scene3d/color_space.hpp"

#include <doctest.h>

#include "text3d/pbr.hpp"

using namespace scene3d;

TEST_CASE("色の扱い: 色のテクスチャは sRGB、値のテクスチャはリニア") {
    CHECK(texture_is_srgb(TextureUsage::BaseColor));
    CHECK(texture_is_srgb(TextureUsage::Emission));
    CHECK_FALSE(texture_is_srgb(TextureUsage::Normal));
    CHECK_FALSE(texture_is_srgb(TextureUsage::Roughness));
    CHECK_FALSE(texture_is_srgb(TextureUsage::Metallic));
    CHECK_FALSE(texture_is_srgb(TextureUsage::Occlusion));
}

TEST_CASE("色の扱い: sRGB とリニアの行き来で 8 ビットの値が変わらない") {
    // 出力 (post.hlsl の linear_to_srgb) は入力 (ダイアログの色の srgb_to_linear) の逆。
    // ダイアログで選んだ色を光の影響なしに出すと、同じ 0〜255 の値に戻る
    for (int v = 0; v <= 255; ++v) {
        const float c = static_cast<float>(v) / 255.0f;
        const float back = text3d::linear_to_srgb(text3d::srgb_to_linear(c));
        CHECK(static_cast<int>(back * 255.0f + 0.5f) == v);
    }
    // 2.2 乗の近似 (S4-1 より前の出力) では暗い所が明るくずれていた
    CHECK(text3d::linear_to_srgb(0.01f) == doctest::Approx(0.0998f).epsilon(0.01));
}
