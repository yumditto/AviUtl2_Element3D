#pragma once
// 3Dシーン core: 最近使ったファイルの一覧 (M1-5b。環境の HDRI の格子)
//
// 絶対パス (UTF-8) を新しい順に持つ。1 行に 1 つのテキストで保存する (置き場所とファイルの読み書きはプラグイン側)
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace scene3d {

// 同じファイルを指すパスか (区切り・"."・".." と、ASCII の大文字小文字の違いは無視する。Windows と同じ)
bool same_file_path(std::string_view a, std::string_view b);
// 先頭に足す (もうあれば先頭へ移す)。limit を超えた古いものは捨てる
void add_recent_file(std::vector<std::string>& list, std::string_view path, std::size_t limit);
// 外す。あれば true
bool remove_recent_file(std::vector<std::string>& list, std::string_view path);

std::string write_recent_files(const std::vector<std::string>& list);
// 空の行・同じファイルは除く。limit 個まで
std::vector<std::string> read_recent_files(std::string_view text, std::size_t limit);

}  // namespace scene3d
