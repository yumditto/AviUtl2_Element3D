#pragma once
// 見た目のテスト: PNG の読み書き (WIC)。画素は 8 ビットの RGB (上の行から、1 画素 3 バイト)
#include <cstdint>
#include <string>
#include <vector>

namespace scene3d::render_test {

struct Image {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgb;  // width × height × 3
};

// 失敗したら false と理由
bool read_png(const std::wstring& path, Image& out, std::wstring& error);
bool write_png(const std::wstring& path, const Image& image, std::wstring& error);

}  // namespace scene3d::render_test
