// 最近使ったファイルの一覧と、環境の画像の小さな絵 (M1-5b)
#include <doctest.h>

#include <string>
#include <vector>

#include "scene3d/recent_files.hpp"
#include "text3d/environment_thumbnail.hpp"

using namespace scene3d;

TEST_CASE("最近使ったファイル: 先頭に足す・同じファイルは 1 つ・上限") {
    std::vector<std::string> list;
    add_recent_file(list, "C:\\hdri\\a.exr", 3);
    add_recent_file(list, "C:\\hdri\\b.hdr", 3);
    add_recent_file(list, "c:/HDRI/x/../A.exr", 3);  // 書き方が違うだけの同じファイル
    REQUIRE(list.size() == 2);
    CHECK(list[0] == "c:/HDRI/x/../A.exr");
    add_recent_file(list, list[1], 3);  // 一覧の中の文字列を渡してもよい
    CHECK(list[0] == "C:\\hdri\\b.hdr");
    add_recent_file(list, "D:\\c.png", 3);
    add_recent_file(list, "D:\\d.png", 3);
    CHECK(list == std::vector<std::string>{"D:\\d.png", "D:\\c.png", "C:\\hdri\\b.hdr"});
    add_recent_file(list, "", 3);
    CHECK(list.size() == 3);
    CHECK(remove_recent_file(list, "d:\\C.PNG"));
    CHECK_FALSE(remove_recent_file(list, "d:\\C.PNG"));
}

TEST_CASE("最近使ったファイル: 保存と読み込み") {
    const std::vector<std::string> list = {"C:\\画像\\空 1.exr", "D:\\b.hdr"};
    CHECK(read_recent_files(write_recent_files(list), 10) == list);
    CHECK(read_recent_files("a.exr\r\n\r\nA.EXR\nb.exr", 10) == std::vector<std::string>{"a.exr", "b.exr"});
    CHECK(read_recent_files("a\nb\nc", 2).size() == 2);
    CHECK(read_recent_files("", 2).empty());
}

TEST_CASE("環境の小さな絵: 明るさの違う画像でも見分けられる明るさにする") {
    using namespace text3d;
    for (const float k : {0.7f, 1.0f, 400.0f}) {
        CAPTURE(k);
        EnvImage img{64, 32, std::vector<Vec3>(64 * 32, Vec3{0.2f * k, 0.2f * k, 0.2f * k})};
        for (int x = 0; x < 16; ++x) img.texels[static_cast<std::size_t>(x)] = {50.0f * k, 50.0f * k, 50.0f * k};
        const Rgba8Image t = environment_thumbnail(img, 32);
        REQUIRE(t.width == 32);
        REQUIRE(t.height == 16);
        const std::uint8_t mid = t.pixels[(8 * 32 + 16) * 4], sun = t.pixels[4 * 2];
        CHECK(mid > 100);
        CHECK(mid < 160);
        CHECK(sun > 230);
        CHECK(t.pixels[3] == 255);
    }
    CHECK(environment_thumbnail(EnvImage{}, 32).empty());
    // 暗い景色は暗いまま、強い色のライトは白くならない
    EnvImage dark;
    dark.width = 32;
    dark.height = 16;
    dark.texels.assign(32 * 16, Vec3{0.003f, 0.003f, 0.003f});
    dark.texels[0] = {20.0f, 1.0f, 1.0f};
    const Rgba8Image d = environment_thumbnail(dark, 32);
    CHECK(d.pixels[(8 * 32 + 16) * 4] < 40);
    CHECK(d.pixels[0] > 230);
    CHECK(d.pixels[1] < 100);
    // 色の調節 (保存したプリセットの絵。M2-32): 彩度 0 なら灰色、色は掛かる
    EnvAdjust adjust;
    adjust.saturation = 0.0f;
    const Rgba8Image gray = environment_thumbnail(dark, 32, adjust);
    CHECK(gray.pixels[0] == gray.pixels[1]);
    adjust.tint = {0.0f, 1.0f, 0.0f};
    const Rgba8Image green = environment_thumbnail(dark, 32, adjust);
    CHECK(green.pixels[0] == 0);
    CHECK(green.pixels[1] > 230);
    // 用意してある環境はどれも真っ黒・真っ白にならない
    for (int p = 0; p < kEnvPresetCount; ++p) {
        const Rgba8Image t = environment_thumbnail(make_preset_environment(static_cast<EnvPreset>(p), 64), 64);
        double sum = 0.0;
        for (std::size_t i = 0; i < t.pixels.size(); i += 4) sum += t.pixels[i + 1];
        sum /= static_cast<double>(t.pixels.size() / 4);
        CAPTURE(p);
        CHECK(sum > 30.0);
        CHECK(sum < 200.0);
    }
}
