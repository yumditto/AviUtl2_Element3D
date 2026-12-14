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

}  // namespace scene3d
