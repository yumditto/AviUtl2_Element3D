#pragma once
// 3Dテキスト コア: 16 ビット浮動小数点 (IEEE 754 binary16) との変換と、3 色を 32 ビットに詰める形式 (RGB9E5)
//
// 環境マップを GPU の R16G16B16A16_FLOAT テクスチャへ渡すために使う。
// どの機能レベルでも線形補間で読める形式なので、32 ビット浮動小数点ではなくこちらを使う。
#include <cstdint>

#include "text3d/math.hpp"

namespace text3d {

inline constexpr float kHalfMax = 65504.0f;  // 半精度の一番大きな値

// 最近接偶数への丸め。範囲外は無限大、NaN は NaN のまま、小さすぎる値は非正規化数か 0 になる
std::uint16_t float_to_half(float value);
float half_to_float(std::uint16_t bits);

// 明るさを半精度に入る値にする: 数でない値と負の値は 0、一番明るい成分が kHalfMax を超える色は 3 色を同じ割合で下げる
// (成分ごとに無限大になると、HDRI の太陽が真っ青になったり、ブルームで画面全体に広がったりする)
Vec3 fit_half_range(Vec3 c);

// 3 色を 1 つの指数で 32 ビットに詰める (DXGI_FORMAT_R9G9B9E5_SHAREDEXP。.hdr の RGBE とほぼ同じ細かさで、半精度の半分のメモリ)。
// 範囲を超える明るさは色合いを保って収める (上限 65408)
std::uint32_t pack_rgb9e5(Vec3 c);
Vec3 unpack_rgb9e5(std::uint32_t bits);

}  // namespace text3d
