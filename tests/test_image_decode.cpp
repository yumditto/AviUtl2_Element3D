// EXR・TGA・大きな HDR を縮めながら読む (M1-5b)。
// assets/*.exr は公式の OpenEXR 3.5.5 で書いたもの (幅 37・高さ 21。R = x / 8、G = y / 8、B = (x + 2y) / 64 × 20)。
// 別の実装が書いたファイルを読んで、値が合うかを見る
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "text3d/image_decode.hpp"

using namespace text3d;
using doctest::Approx;

namespace {

std::vector<std::uint8_t> asset(const std::string& name) {
    std::ifstream in(std::string(SCENE3D_TEST_ASSETS) + "/" + name, std::ios::binary);
    REQUIRE_MESSAGE(in, name);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

Vec3 expected(int x, int y) {
    const auto fx = static_cast<float>(x), fy = static_cast<float>(y);
    return {fx / 8.0f, fy / 8.0f, (fx + 2.0f * fy) / 64.0f * 20.0f};
}

// 全部の画素の一番大きなずれ
float worst(const EnvImage& img, bool gray = false) {
    float e = 0.0f;
    for (int y = 0; y < img.height; ++y) {
        for (int x = 0; x < img.width; ++x) {
            const Vec3 a = img.at(x, y), b = gray ? Vec3{expected(x, y).x, expected(x, y).x, expected(x, y).x} : expected(x, y);
            e = std::max({e, std::fabs(a.x - b.x), std::fabs(a.y - b.y), std::fabs(a.z - b.z)});
        }
    }
    return e;
}

std::vector<std::uint8_t> tga(int type, int w, int h, int bits, int descriptor, std::vector<std::uint8_t> body,
                              std::vector<std::uint8_t> palette = {}, int map_bits = 24) {
    const int entries = static_cast<int>(palette.size()) / (map_bits / 8);
    std::vector<std::uint8_t> f = {3, static_cast<std::uint8_t>(palette.empty() ? 0 : 1), static_cast<std::uint8_t>(type), 0, 0,
                                   static_cast<std::uint8_t>(entries), 0, static_cast<std::uint8_t>(palette.empty() ? 0 : map_bits),
                                   0, 0, 0, 0, static_cast<std::uint8_t>(w), 0, static_cast<std::uint8_t>(h), 0,
                                   static_cast<std::uint8_t>(bits), static_cast<std::uint8_t>(descriptor), 'i', 'd', '!'};
    f.insert(f.end(), palette.begin(), palette.end());
    f.insert(f.end(), body.begin(), body.end());
    return f;
}

using Px = std::vector<std::uint8_t>;
Px pixel(const Rgba8Image& img, int x, int y) {
    const auto i = static_cast<std::ptrdiff_t>(y * img.width + x) * 4;
    return {img.pixels.begin() + i, img.pixels.begin() + i + 4};
}

}  // namespace

TEST_CASE("EXR: 圧縮ごとに読む") {
    for (const char* name : {"half_none", "half_rle", "half_zips", "half_zip", "half_piz", "half_pxr24", "half_b44",
                             "float_zip_alpha", "layer_zip", "tiled_zip", "decreasing_zip"}) {
        CAPTURE(name);
        EnvImage img;
        std::string err;
        REQUIRE_MESSAGE(parse_exr(asset(std::string(name) + ".exr"), img, &err), err);
        REQUIRE(img.width == 37);
        REQUIRE(img.height == 21);
        // B44 は非可逆 (4×4 の塊ごとに丸める)
        CHECK(worst(img) < (std::string(name) == "half_b44" ? 0.5f : 0.01f));
    }
}

TEST_CASE("EXR: 白黒 (Y) は 3 色とも同じ値") {
    EnvImage img;
    REQUIRE(parse_exr(asset("gray_zip.exr"), img));
    CHECK(worst(img, true) < 0.01f);
}

TEST_CASE("EXR: NaN・負・大きすぎる値を直す") {
    EnvImage img;
    REQUIRE(parse_exr(asset("special_none.exr"), img));
    CHECK(img.at(0, 0).x == 0.0f);      // NaN
    CHECK(img.at(1, 0).x == 0.0f);      // -1
    CHECK(img.at(2, 0).x == 65504.0f);  // 無限大
    CHECK(img.at(3, 0).x == 65504.0f);  // 1e9
}

TEST_CASE("EXR: 縮めながら読むと、全部読んでから downsample したのと同じ") {
    for (const char* name : {"half_zip.exr", "tiled_zip.exr"}) {
        CAPTURE(name);
        EnvImage full, small;
        REQUIRE(parse_exr(asset(name), full));
        REQUIRE(parse_exr(asset(name), small, nullptr, 9));
        const EnvImage want = downsample(downsample(full));  // 37 → 18 → 9
        REQUIRE(small.width == 9);
        REQUIRE(small.height == 5);
        for (std::size_t i = 0; i < want.texels.size(); ++i) CHECK(length(small.texels[i] - want.texels[i]) < 1e-4f);
        REQUIRE(parse_exr(asset(name), small, nullptr, 64));  // 元より大きい指定では縮めない
        CHECK(small.width == 37);
    }
}

TEST_CASE("EXR: 読めないものは理由付きで失敗する") {
    EnvImage img;
    std::string err;
    CHECK_FALSE(parse_exr(asset("half_dwaa.exr"), img, &err));
    CHECK(err.find("DWAA") != std::string::npos);
    err.clear();
    CHECK_FALSE(parse_exr({}, img, &err));
    CHECK_FALSE(err.empty());
    // 途中で切れたファイル (どこで切れても落ちない)
    const std::vector<std::uint8_t> whole = asset("half_piz.exr");
    for (std::size_t n = 0; n < whole.size(); n += 37) {
        err.clear();
        const std::vector<std::uint8_t> cut(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(n));
        if (!parse_exr(cut, img, &err)) CHECK_FALSE(err.empty());
    }
}

TEST_CASE("Radiance HDR: 縮めながら読むと、全部読んでから downsample したのと同じ") {
    const std::string head = "#?RADIANCE\n\n-Y 4 +X 9\n";
    std::vector<std::uint8_t> bytes(head.begin(), head.end());
    for (int i = 0; i < 4 * 9; ++i) {
        const auto v = static_cast<std::uint8_t>(40 + i * 5);
        for (const std::uint8_t b : {v, static_cast<std::uint8_t>(255 - v), std::uint8_t{90}, std::uint8_t{129}}) bytes.push_back(b);
    }
    EnvImage full, small;
    REQUIRE(parse_radiance_hdr(bytes, full));
    REQUIRE(parse_radiance_hdr(bytes, small, nullptr, 2));
    const EnvImage want = downsample(downsample(full));
    REQUIRE(small.width == 2);
    REQUIRE(small.height == 1);
    for (std::size_t i = 0; i < want.texels.size(); ++i) CHECK(length(small.texels[i] - want.texels[i]) < 1e-5f);
}

TEST_CASE("TGA: フルカラーと向き") {
    // 2×2。ファイルの並びは 青・緑・赤
    const std::vector<std::uint8_t> body = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    Rgba8Image img;
    std::string err;
    REQUIRE_MESSAGE(parse_tga(tga(2, 2, 2, 24, 0x20, body), img, &err), err);  // 上から
    CHECK(pixel(img, 0, 0) == Px{3, 2, 1, 255});
    CHECK(pixel(img, 1, 1) == Px{12, 11, 10, 255});
    REQUIRE(parse_tga(tga(2, 2, 2, 24, 0, body), img));  // 下から (TGA の普通の並び)
    CHECK(pixel(img, 0, 1) == Px{3, 2, 1, 255});
    REQUIRE(parse_tga(tga(2, 2, 2, 24, 0x30, body), img));  // 右から
    CHECK(pixel(img, 1, 0) == Px{3, 2, 1, 255});
}

TEST_CASE("TGA: 32 ビットのα・16 ビット・白黒・パレット・RLE") {
    Rgba8Image img;
    REQUIRE(parse_tga(tga(2, 2, 1, 32, 0x28, {1, 2, 3, 0, 4, 5, 6, 128}), img));
    CHECK(pixel(img, 0, 0) == Px{3, 2, 1, 0});
    CHECK(pixel(img, 1, 0) == Px{6, 5, 4, 128});
    REQUIRE(parse_tga(tga(2, 2, 1, 32, 0x20, {1, 2, 3, 0, 4, 5, 6, 0}), img));  // αが全部 0 = 使っていない
    CHECK(pixel(img, 0, 0) == Px{3, 2, 1, 255});
    REQUIRE(parse_tga(tga(2, 2, 1, 16, 0x20, {0x00, 0x7C, 0x1F, 0x00}), img));  // 赤・青
    CHECK(pixel(img, 0, 0) == Px{255, 0, 0, 255});
    CHECK(pixel(img, 1, 0) == Px{0, 0, 255, 255});
    REQUIRE(parse_tga(tga(3, 2, 1, 8, 0x20, {7, 200}), img));
    CHECK(pixel(img, 1, 0) == Px{200, 200, 200, 255});
    REQUIRE(parse_tga(tga(1, 2, 1, 8, 0x20, {1, 0}, {10, 20, 30, 40, 50, 60}), img));
    CHECK(pixel(img, 0, 0) == Px{60, 50, 40, 255});
    CHECK(pixel(img, 1, 0) == Px{30, 20, 10, 255});
    // RLE: 3 個の繰り返し + 2 個そのまま (行をまたぐ)
    REQUIRE(parse_tga(tga(10, 5, 1, 24, 0x20, {0x82, 1, 2, 3, 0x01, 4, 5, 6, 7, 8, 9}), img));
    CHECK(pixel(img, 2, 0) == Px{3, 2, 1, 255});
    CHECK(pixel(img, 3, 0) == Px{6, 5, 4, 255});
    CHECK(pixel(img, 4, 0) == Px{9, 8, 7, 255});
}

TEST_CASE("TGA: 壊れたファイルは理由付きで失敗する") {
    Rgba8Image img;
    const std::vector<std::vector<std::uint8_t>> broken = {
        {1, 2, 3},
        tga(5, 2, 2, 24, 0, {}),                             // 無い種類
        tga(2, 2, 2, 24, 0, {1, 2, 3}),                      // 画素が足りない
        tga(10, 200, 200, 24, 0, {0xFF, 1, 2, 3}),           // RLE の画素が足りない
        tga(1, 2, 1, 8, 0, {0, 9}, {10, 20, 30, 40, 50, 60}),  // パレットに無い番号
        tga(1, 2, 1, 8, 0, {0, 1}),                          // パレットが無い
    };
    for (const auto& bytes : broken) {
        std::string err;
        CHECK_FALSE(parse_tga(bytes, img, &err));
        CHECK_FALSE(err.empty());
        CHECK(img.empty());
    }
}

TEST_CASE("ミップ: 16 ビットの画像はそのままの値の平均") {
    const auto mips = build_mips(Rgba16Image{2, 1, {0, 100, 65535, 65535, 1000, 101, 65535, 65535}});
    REQUIRE(mips.size() == 2);
    CHECK(mips[1].pixels == std::vector<std::uint16_t>{500, 101, 65535, 65535});  // 8 ビットに丸めない
}
