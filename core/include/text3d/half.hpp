#pragma once
// 3Dテキスト コア: 16 ビット浮動小数点 (IEEE 754 binary16) との変換
//
// 環境マップを GPU の R16G16B16A16_FLOAT テクスチャへ渡すために使う。
// どの機能レベルでも線形補間で読める形式なので、32 ビット浮動小数点ではなくこちらを使う。
#include <cstdint>

namespace text3d {

// 最近接偶数への丸め。範囲外は無限大、NaN は NaN のまま、小さすぎる値は非正規化数か 0 になる
std::uint16_t float_to_half(float value);
float half_to_float(std::uint16_t bits);

}  // namespace text3d
