#include <doctest.h>

#include "text3d/supersample.hpp"

using namespace text3d;

TEST_CASE("高品質の縮小: 倍率は内部の大きさの上限まで下げる") {
    CHECK(supersample_scale(1, 1920, 1080, 16384) == 1);
    CHECK(supersample_scale(2, 1920, 1080, 16384) == 2);
    CHECK(supersample_scale(3, 1920, 1080, 16384) == 3);
    CHECK(supersample_scale(9, 1920, 1080, 16384) == kMaxSupersample);
    CHECK(supersample_scale(0, 1920, 1080, 16384) == 1);
    CHECK(supersample_scale(-3, 1920, 1080, 16384) == 1);
    CHECK(supersample_scale(3, 3840, 2160, 16384) == 3);  // 11520
    CHECK(supersample_scale(4, 3840, 2160, 16384) == 4);  // 15360
    CHECK(supersample_scale(4, 7680, 4320, 16384) == 2);  // 15360
    CHECK(supersample_scale(2, 10000, 100, 16384) == 1);
    CHECK(supersample_scale(2, 0, 0, 16384) == 1);
}

TEST_CASE("高品質の縮小: 重ねる MSAA はサンプル数の上限まで下げる") {
    CHECK(supersample_msaa(8, 1, 3840, 2160) == 8);   // 縮小なしならそのまま
    CHECK(supersample_msaa(4, 2, 1920, 1080) == 4);   // 3840×2160×4 = 上限ちょうど
    CHECK(supersample_msaa(8, 2, 1920, 1080) == 4);
    CHECK(supersample_msaa(4, 3, 1920, 1080) == 1);   // 5760×3240×2 > 上限
    CHECK(supersample_msaa(8, 3, 1280, 720) == 4);    // 3840×2160×4 = 上限ちょうど
    CHECK(supersample_msaa(4, 2, 640, 360) == 4);
    CHECK(supersample_msaa(0, 2, 640, 360) == 1);
}
