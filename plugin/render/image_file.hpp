#pragma once
// 画像ファイルを読む共通部品 (環境マップ env_loader と、質感のテクスチャ texture_cache が使う)
//
// .hdr・.exr・.tga は core (parse_radiance_hdr・parse_exr・parse_tga)、ほか (PNG・JPG・BMP・TIFF・GIF) は WIC で読む。
// "builtin:..." は内蔵の画像 (text3d/builtin_image.hpp。ファイルを読まずに計算で作る)
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "text3d/image_mips.hpp"

namespace text3d::win {

inline constexpr std::uint32_t kMaxImageSize = 16384;  // 縦横 (D3D11 のテクスチャの上限)

// ファイルの版 (パス・更新日時・大きさ)。同じなら読み直さない
struct FileStamp {
    std::wstring path;
    std::uint64_t write_time = 0;
    std::uint64_t size = 0;
    int image = -1;  // 0 以上なら、モデル (glTF・GLB) に埋め込まれた画像の番号 (M1-9)
    bool operator==(const FileStamp&) const = default;
};
// 無い・フォルダなら false
bool stamp_of(const std::wstring& path, FileStamp& out);

// 読んだ画像 (αは乗算していない)
//   Rgba8Image  … 8 ビット (色は sRGB、データはそのまま)
//   Rgba16Image … 16 ビットの PNG・TIFF (データとして読むときだけ)
//   EnvImage    … リニアの HDR (.hdr・.exr・浮動小数の TIFF)
using ImageData = std::variant<Rgba8Image, Rgba16Image, EnvImage>;
struct ImageReadOptions {
    // 16 ビットの画像を 16 ビットのまま読む (法線などのデータ。色は 8 ビットに丸めても見た目が変わらないので 8 ビットにする)
    bool keep_16bit = false;
    int image = -1;  // 0 以上なら、path はモデル (glTF・GLB) で、その中のこの番号の画像を読む (M1-9)
    int shrink_width = 0;  // .hdr・.exr を、横がこの値を下回らない範囲で縮めながら読む (0 = 縮めない)
    int max_side = 0;      // PNG・JPG など (WIC で読むもの) を、長い辺がこの値になるまで縮めながら読む (0 = 縮めない。M2-71)
};
// 拡張子で形式を決めて読む。失敗したら false と理由。COM はこの中で使えるようにする
bool read_image_file(const std::wstring& path, const ImageReadOptions& options, ImageData& out, std::wstring& error);

// ファイルを選ぶ窓の一覧 (GetOpenFileName の形。最後に「すべてのファイル」)。読める形式を足したらここを直す
inline constexpr wchar_t kImageFileFilter[] =
    L"画像 (*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.gif;*.tga;*.hdr;*.exr)\0"
    L"*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.gif;*.tga;*.hdr;*.exr\0すべてのファイル (*.*)\0*.*\0";

}  // namespace text3d::win
