#pragma once
// 3Dシーン M1-5: 質感の画像と、その縮小版 (ミップ)
//
// 小さく写った画像がちらつかないように、縦横を半分ずつにした画像を 1×1 まで作っておく (GPU へは全部まとめて送る)。
// GPU に作らせず (GenerateMips) core で作るのは、色の画像 (sRGB) をリニアで平均し、透明な画素の色が縁ににじまないようにし、
// テストできるようにするため。
#include <array>
#include <cstdint>
#include <vector>

#include "text3d/environment.hpp"

namespace text3d {

// 8 ビットの RGBA (乗算していないα、行優先、詰めて並べる)
struct Rgba8Image {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels;

    bool empty() const { return pixels.empty(); }
};

// 16 ビットの RGBA (法線・高さなどのデータの画像。0〜65535 = 0〜1)
struct Rgba16Image {
    int width = 0;
    int height = 0;
    std::vector<std::uint16_t> pixels;

    bool empty() const { return pixels.empty(); }
};

// base を先頭に、1×1 までの縮小版 (大きさは D3D11 と同じ max(1, 前の大きさ / 2))。奇数の大きさは面積の重みで平均する。
// color: 色の画像。RGB は sRGB からリニアに直し、αの重みを付けて平均する。false ならそのままの値の平均 (データ)
std::vector<Rgba8Image> build_mips(Rgba8Image base, bool color);
// 16 ビットの画像 (データ。そのままの値の平均) の縮小版
std::vector<Rgba16Image> build_mips(Rgba16Image base);
// HDR の画像 (リニア) の縮小版
std::vector<EnvImage> build_mips(EnvImage base);

// チャンネル (R・G・B・A) ごとの、画像の中の一番小さい値と一番大きい値 (0〜1 に収める)。高さの画像の面の高さを決める (M1-11)
struct ValueRange {
    float lo = 0.0f;
    float hi = 1.0f;
};
using ChannelRanges = std::array<ValueRange, 4>;
ChannelRanges channel_ranges(const Rgba8Image& image);
ChannelRanges channel_ranges(const Rgba16Image& image);
ChannelRanges channel_ranges(const EnvImage& image);  // αは無いので 1

}  // namespace text3d
