#pragma once
// 3Dシーン core: 色を選ぶ窓の計算 (M2-72。docs/m3-ui.md の「PR 11」)
//
// 色はどれも sRGB の 0〜1。16 進の書き方と、色相・彩度・明度への換算
#include <optional>
#include <string>
#include <string_view>

#include "text3d/math.hpp"

namespace scene3d {

// どれも 0〜1 (色相は 0 と 1 が同じ赤)
struct Hsv {
    float h = 0.0f, s = 0.0f, v = 0.0f;
};
// 灰色では色相が、黒では彩度も決まらない。そのときは keep の値を残す (四角の中の印が、端に着いたときに飛ばないように)
Hsv rgb_to_hsv(text3d::Vec3 rgb, const Hsv& keep = {});
text3d::Vec3 hsv_to_rgb(const Hsv& c);

// 1 成分 256 段に丸めた差しか無いか。色を 256 段で持つ項目に渡して戻ってきた値を、変えられたと見なさないため
bool same_color(text3d::Vec3 a, text3d::Vec3 b);

// 「#RRGGBB」
std::string color_code(text3d::Vec3 rgb);
// 「#RRGGBB」「RRGGBB」。前後の空白は飛ばす。short_ok なら 3 桁 (「#F80」) も。読めなければ空
std::optional<text3d::Vec3> parse_color_code(std::string_view text, bool short_ok);

}  // namespace scene3d
