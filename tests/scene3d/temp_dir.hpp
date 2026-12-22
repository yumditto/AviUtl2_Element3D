#pragma once
// テスト用の一時フォルダ (終わったら消す)
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <string_view>

namespace scene3d::test {

struct TempDir {
    std::filesystem::path dir;
    TempDir() {
        std::random_device rd;
        dir = std::filesystem::temp_directory_path() / ("scene3d_test_" + std::to_string(rd()) + std::to_string(rd()));
        std::filesystem::create_directories(dir);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    // ファイルを書き (フォルダも作る)、場所を返す。名前も場所も UTF-8 (Windows の std::string のパスは ANSI になるので u8string を通す)
    std::string write(const std::string& name, std::string_view data) const {
        const std::filesystem::path p = dir / std::filesystem::path(std::u8string(name.begin(), name.end()));
        std::filesystem::create_directories(p.parent_path());
        std::ofstream out(p, std::ios::binary);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        const std::u8string s = p.u8string();
        return {s.begin(), s.end()};
    }
};

}  // namespace scene3d::test
