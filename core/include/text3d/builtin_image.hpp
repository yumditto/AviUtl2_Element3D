#pragma once
// 3Dシーン M1-8: 内蔵の画像 (木目・コンクリート・走査線)。プリセットの質感が使う
//
// ファイルを同梱せず、使うときに計算で作る (ライセンスの心配が無く、配布物も大きくならない)。
// シーンデータでは画像のパスの代わりに "builtin:wood_color" のように書く (プロジェクトの場所に関係なく見つかる)。
// どの画像も上下左右が継ぎ目なくつながる。いつ作っても同じ絵になる
// (使った式を変えると保存済みのシーンの見た目が変わるので、直すときは新しい名前で足す)。
#include <optional>
#include <string>
#include <string_view>

#include "text3d/image_mips.hpp"

namespace text3d {

enum class BuiltinImage {
    WoodColor,          // 木目 (横に流れる年輪と繊維)。基本色 (sRGB)
    WoodRoughness,      // 同じ木目の粗さ (データ)
    WoodNormal,         // 同じ木目の法線 (OpenGL 式)
    ConcreteColor,      // コンクリート (むらと気泡の穴)
    ConcreteRoughness,
    ConcreteNormal,
    Scanlines,          // ホログラムの走査線 (横の線 40 本。データ。不透明度に使う)
    Count,
};
inline constexpr int kBuiltinImageCount = static_cast<int>(BuiltinImage::Count);
// 縦横の画素 (走査線は細かい模様が無いので小さい)
constexpr int builtin_image_size(BuiltinImage image) { return image == BuiltinImage::Scanlines ? 512 : 1024; }

inline constexpr std::string_view kBuiltinImagePrefix = "builtin:";
// 内蔵の画像のパスか (知らない名前でも、builtin: で始まれば true)
inline bool is_builtin_image_path(std::string_view path) { return path.starts_with(kBuiltinImagePrefix); }
// "builtin:wood_color" など
std::string builtin_image_path(BuiltinImage image);
// パスの内蔵の画像。builtin: で始まらない・知らない名前 (新しい版で足したもの) なら空
std::optional<BuiltinImage> find_builtin_image(std::string_view path);
// 画面に出す名前 (「木目 (内蔵)」など)
std::string_view builtin_image_label(BuiltinImage image);

// 作る。size は縦横の画素 (0 なら builtin_image_size)
Rgba8Image make_builtin_image(BuiltinImage image, int size = 0);

}  // namespace text3d
