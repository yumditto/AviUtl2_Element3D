#pragma once
// 3Dシーン core: 数値の入力欄に打った式を計算する (S4-3)
//
// - 四則演算とかっこ:          "100+20"  "(1920-200)/2"  "-45"
// - 今の値から:                "*2" "/2" (今の値に掛ける・割る)、"+=10" "-=10" "*=2" "/=2"
// - 全角の数字・記号 (IME のまま打ったもの)、× ÷ − も読む
// - 単位 (px ° 度 % 秒 fps) は無視する ("90°" = 90)
// 読めない・0 で割った・大きすぎるときは nullopt (値は変えない)
#include <optional>
#include <string_view>

namespace scene3d {

std::optional<double> eval_number(std::string_view text, double current);

// リンクした 3 つの値 (図形の大きさ。M2-11): v[axis] を value にしたとき、ほかの 2 つも同じ比率で変える
// (After Effects の「縦横比を固定」と同じ)。元の v[axis] が 0 のときは比率が無いので、同じ差だけ足す。
// 0 の値は比率では 0 のまま (平面の奥行きなど)。lo < hi なら結果を範囲に収める
void scale_linked(float v[3], int axis, float value, float lo = 0.0f, float hi = 0.0f);

// 入力欄の塗り (M2-63): 「よく使う範囲」lo〜hi の中で value がどこまで来ているか (0〜1)。範囲の外は端に止める。
// 範囲が無い (lo >= hi)・数でない値は 0 (塗らない)
float fill_ratio(float value, float lo, float hi);

}  // namespace scene3d
