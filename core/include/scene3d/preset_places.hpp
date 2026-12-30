#pragma once
// 3Dシーン core: プリセットの参照先 = 一覧に出すプリセットや素材を探す場所の設定 (M2-71。docs/m2-presets.md)
//
// 種類 (質感・モデル・環境マップ) ごとに、いつもの場所 (本体の Plugin\scene3d の下) と、使う人が足したフォルダ・ファイルを持つ。
// 読むのは preset_reader.hpp。ここは並びの計算と、エディタの設定のファイルに書く形だけ。
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/json.hpp"
#include "scene3d/preset_library.hpp"

namespace scene3d {

inline constexpr int kMaxPlaceDepth = 5;
inline constexpr int kPlaceDepth = 2;  // 足したときの見る深さ

// 足した場所
struct PresetPlace {
    std::string path;     // 絶対パス
    bool folder = true;   // false なら、ファイル 1 つ
    bool on = true;
    int depth = kPlaceDepth;  // 何段下のフォルダまで見るか (0 = その中だけ)
    bool operator==(const PresetPlace&) const = default;
};

struct PresetPlaces {
    bool usual_on = true;            // いつもの場所。いつも一番上で、外せない
    std::vector<PresetPlace> added;  // 並べる順
    std::string save_to;             // 新しいプリセットの保存先 (added のフォルダの path)。空ならいつもの場所
    bool operator==(const PresetPlaces&) const = default;

    const PresetPlace* find(std::string_view path) const;
    PresetPlace* find(std::string_view path);
    // 保存先の足した場所。いつもの場所なら null
    const PresetPlace* save_place() const { return save_to.empty() ? nullptr : find(save_to); }
};

// 一番下に足す。もうあれば (usual = いつもの場所と同じときも) 足さずに false
bool add_preset_place(PresetPlaces& places, PresetPlace place, std::string_view usual);
// 一覧から外す。保存先だったら、いつもの場所へ戻す
void remove_preset_place(PresetPlaces& places, std::string_view path);
// from 番目を to 番目へ動かす
void move_preset_place(PresetPlaces& places, std::size_t from, std::size_t to);

// 設定のファイルの形。初めの値と同じ項目は書かない
json::Value write_preset_places(const PresetPlaces& places);
// 形の違う項目は飛ばす
PresetPlaces read_preset_places(const json::Value& value);

}  // namespace scene3d
