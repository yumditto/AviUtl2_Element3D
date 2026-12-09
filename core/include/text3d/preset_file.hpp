#pragma once
// 3Dテキスト コア: 質感プリセットのファイル (設定項目の名前と値の組) の書き出しと読み込み
//
// 形式は UTF-8 のテキスト。1 行目が見出し、2 行目以降が「名前=値」。
//   # text3d preset 1
//   kind=material
//   前面・ベベルの質感=1
//   縁取り1::色=ff00ff
// 値は AviUtl2 のエイリアスと同じ書式の文字列をそのまま入れる (本体の get/set_object_item_value でやり取りする)。
// 値の中の \ と改行は \\ \n \r にする。名前に = と改行は使えない。空行と # で始まる行は読み飛ばす。
#include <string>
#include <string_view>
#include <vector>

namespace text3d {

struct PresetEntry {
    std::string key;    // 設定項目の名前 (UTF-8)
    std::string value;  // 値 (UTF-8)
};

struct PresetFile {
    std::string kind;  // 何のプリセットか (例 "material")。空なら書かない
    std::vector<PresetEntry> entries;
};

inline constexpr std::string_view kPresetHeader = "# text3d preset 1";

// 書き出す。名前に = や改行があるもの、空の名前は飛ばす
std::string write_preset_file(const PresetFile& preset);

// 読む。見出しがなければ false と error。同じ名前が何度もあれば後のものを使う。
// 先頭の UTF-8 の BOM と、行末の \r (Windows の改行) は無視する
bool parse_preset_file(std::string_view text, PresetFile& out, std::string* error = nullptr);

}  // namespace text3d
