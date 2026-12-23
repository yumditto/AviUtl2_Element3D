#pragma once
// 環境マップを画像ファイルから読む (B方式の共通部品)
//
// 読める形式は image_file (.hdr・.exr は HDR、.png・.jpg・.tga などは 8 ビット)。
// 大きな HDRI (8K・16K) は、メモリと時間を減らすために縮めながら読む。
// 8 ビットの画像は expand_ldr_highlights で白に近い所を持ち上げる (光源らしく映るように)。
// 読んだ画像は指定の横 (kEnvWidth = 1024 か 2048・4096) に作り直してプリフィルタする (environment_from_image)。
// 同じファイル (パス・更新日時・大きさが同じ) は作り置きを返す。最近使った kEnvFileCacheSize 個まで持つ。
#include <memory>
#include <string>

#include "text3d/environment.hpp"

namespace text3d::win {

inline constexpr int kEnvFileCacheSize = 3;
// 8 ビット画像の白を何倍まで持ち上げるか (1 + この値)
inline constexpr float kLdrHighlightGain = 3.0f;

struct EnvFileResult {
    std::shared_ptr<const EnvMips> env;  // 失敗なら null
    std::wstring error;                  // 失敗の理由
    double load_ms = -1.0;               // 今回読んだときだけ (作り置きなら -1)
    bool high_dynamic_range = false;     // HDR (.hdr・.exr など) なら true
};

// 環境の画像を読む (プリフィルタの前。8 ビットの画像は白に近い所を持ち上げる)。shrink_width: 横がこの値を下回らない範囲で縮める
bool read_environment_image(const std::wstring& path, int shrink_width, EnvImage& out, bool& high_dynamic_range, std::wstring& error);

// path を横 width の環境として読む (スレッド安全)。失敗も覚えておき、ファイルが変わるまで読み直さない
EnvFileResult load_environment_file(const std::wstring& path, int width);

}  // namespace text3d::win
