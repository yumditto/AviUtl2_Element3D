#pragma once
// 3Dシーン core: プリセットの参照先ごとの読んだ結果を、1 つの一覧にまとめる (M2-71)
//
// 参照先の並びの順に見出し (PresetGroup) を作る。同じファイルが 2 つの参照先から見つかったら、先の参照先だけに出す
// (保存先の中の物は保存先に。そこでだけ名前の変更と削除ができるため)。
#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/preset_places.hpp"
#include "scene3d/preset_reader.hpp"
#include "scene3d/text_search.hpp"

namespace scene3d {

// いつもの場所 (本体の Plugin\scene3d の下)
struct UsualPlace {
    std::string path;
    std::vector<std::string> single_folders;  // 前の版のプリセットのフォルダ
};
// 種類の参照先のうち、オンの場所 (並びの順。いつもの場所が一番上)
std::vector<PresetSource> preset_sources(PresetKind kind, const PresetPlaces& places, const UsualPlace& usual);

struct PresetGroup {
    PresetSource source;
    std::string name;   // 見出し (いつもの場所・フォルダの名前)
    bool save = false;  // 保存先
    std::shared_ptr<const PlaceContents> contents;  // null なら、まだ読むように頼んでいない
    std::vector<PresetItemPtr> items;               // 重なりを除いたもの
};
struct PresetGroups {
    std::vector<PresetGroup> list;
    std::size_t shown = 0;  // items の合計
    std::size_t found = 0;  // 見つけた数 (上限を超えて出していない分も)

    // key の物と、その見出し。無ければ null
    const PresetItem* find(std::string_view key) const;
    PresetItemPtr find_item(std::string_view key) const;
    const PresetGroup* group_of(std::string_view key) const;
};
PresetGroups group_presets(PresetKind kind, const PresetPlaces& places, const UsualPlace& usual, const PresetReader& reader);
// 検索に合うものだけ、place (空なら全部) の参照先だけ
PresetGroups filter_presets(const PresetGroups& groups, const SearchQuery& query, std::string_view place);

// 見出しの名前。ドライブそのものなら「D:\」
std::string place_name(std::string_view path);
inline constexpr const char* kUsualPlaceName = "いつもの場所";

}  // namespace scene3d
