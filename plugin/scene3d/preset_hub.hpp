#pragma once
// 3Dシーン プラグイン: プリセットの参照先 (M2-71。docs/m2-presets.md)。プロセスに 1 つ
//
// 起動のとき、エディタの設定のファイルから参照先の一覧だけを読む。中身を裏で読むのは、一覧を出したときと、シーンの画像などが
// 元の場所に見つからないとき (エディタを開かずに出力しても、同じファイルが見つかるように)。
#include <array>
#include <chrono>
#include <string>

#include "scene3d/preset_groups.hpp"
#include "scene3d/preset_places.hpp"
#include "scene3d/preset_reader.hpp"
#include "scene3d/scene.hpp"
#include "scene3d/thumb_cache.hpp"

namespace scene3d::plugin {

using PresetPlacesByKind = std::array<PresetPlaces, kPresetKinds>;  // 順は PresetKind

// app_data: 本体のアプリケーションデータのフォルダ (分からなければ空)。いつもの場所 = その下の Plugin\scene3d
void init_presets(const std::wstring& app_data);
bool presets_initialized();
void shutdown_presets();

UsualPlace usual_place(PresetKind kind);
// いつもの場所のフォルダ (無ければ作る。分からなければ空)
std::wstring usual_preset_folder(PresetKind kind);

// 参照先を変えた (エディタの設定)。変わった場所だけが「まだ読んでいない」に戻る
void set_preset_places(const PresetPlacesByKind& places);
PresetReader& preset_reader();
// 読んだ結果が変わるたびに呼ぶ物 (読んだスレッドから)。null で外す
void on_presets_changed(void (*notify)());

// 足した参照先があり、シーンのファイルのどれかが見つからない (参照先の中にも)
bool missing_assets(const Scene& scene, const std::string& project_file);
// missing_assets で、まだ読んでいない参照先があれば、読み始めて wait まで待つ
void find_missing_assets(const Scene& scene, const std::string& project_file, std::chrono::milliseconds wait);
// 参照先に同じ名前のファイルが 2 つ以上あって、選べなかったファイルの説明 (無ければ空)
std::wstring undecided_assets(const Scene& scene, const std::string& project_file);

// 一覧の小さな絵を残すファイル (%APPDATA%\scene3d\thumbnails)
ThumbCache& thumb_cache();

}  // namespace scene3d::plugin
