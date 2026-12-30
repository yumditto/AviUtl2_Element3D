#pragma once
// 3Dシーン core: 参照先のフォルダの中のファイルの索引 (M2-71)
//
// シーンの画像・モデルが元の場所に無いとき、ドライブの名前などが違う別の場所から同じファイルを探す。
// 「同じ」= ファイル名と、その上の 2 段のフォルダの名前が合う (大文字と小文字は区別しない)。どちらかの場所に
// フォルダが 1 段しか無ければ、1 段で比べる。
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace scene3d {

class AssetIndex {
public:
    // path: 絶対パス
    void add(std::string path);
    std::size_t size() const { return paths_.size(); }
    // wanted と同じと見なせるファイルを out に足す (out にもうあるものは除く)
    void find(std::string_view wanted, std::vector<std::string>& out) const;

private:
    std::vector<std::string> paths_;
    std::unordered_multimap<std::string, std::uint32_t> by_name_;  // 小文字にしたファイル名 → paths_
};

// 索引に入れるファイルか (シーンが使う画像・モデル・配光)
bool is_asset_file_name(std::string_view name);

}  // namespace scene3d
