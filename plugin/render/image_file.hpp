#pragma once
// 画像ファイルを読む共通部品 (環境マップ env_loader と、質感のテクスチャ texture_cache が使う)
//
// .hdr は core の parse_radiance_hdr、ほか (PNG・JPG・BMP・TIFF・GIF) は WIC で 8 ビットの RGBA にする
#include <cstdint>
#include <string>
#include <vector>

#include "text3d/image_mips.hpp"

namespace text3d::win {

inline constexpr std::uint32_t kMaxImageSize = 16384;  // 縦横 (D3D11 のテクスチャの上限)

// ファイルの版 (パス・更新日時・大きさ)。同じなら読み直さない
struct FileStamp {
    std::wstring path;
    std::uint64_t write_time = 0;
    std::uint64_t size = 0;
    bool operator==(const FileStamp&) const = default;
};
// 無い・フォルダなら false
bool stamp_of(const std::wstring& path, FileStamp& out);

bool is_hdr_file(const std::wstring& path);  // 拡張子が .hdr
// .hdr を読む。失敗したら false と理由
bool read_hdr_image(const std::wstring& path, EnvImage& out, std::wstring& error);
// WIC で読む (乗算していないα)。COM はこの中で使えるようにする。失敗したら false と理由
bool read_wic_image(const std::wstring& path, Rgba8Image& out, std::wstring& error);

}  // namespace text3d::win
