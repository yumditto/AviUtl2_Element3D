#pragma once
// 3Dシーン core: プリセットの保存先と、画像などのファイルごと保存する形 (M2-31。docs/m2-presets.md)
//
// 保存先 (preset_root) は本体の Plugin\scene3d。種類ごとのフォルダの中に、1 つのプリセット = 1 つのフォルダで置く:
//   Plugin\scene3d\Material\<名前>\preset.json   値 (シーンデータと同じ形) と名前
//   Plugin\scene3d\Material\<名前>\files\...     使う画像など (preset.json からは相対の場所で指す)
// フォルダごと渡せば、ほかの人・ほかの PC でもそのまま使える。
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/scene.hpp"

namespace scene3d {

enum class PresetKind { Environment, Model, Material };
inline constexpr std::size_t kPresetKinds = 3;
// 種類のフォルダの名前 ("Environment"・"Model"・"Material")
std::string_view preset_kind_folder(PresetKind kind);

// 保存先を決める: 本体のアプリケーションデータのフォルダ (分かれば) の Plugin\scene3d。分からなければプラグインのファイル
// (scene3d.aux2) の隣の scene3d (もう scene3d というフォルダの中なら、そのフォルダ)。どちらも空なら空
std::string preset_root_from(std::string_view app_data, std::string_view plugin_file);

inline constexpr std::string_view kPresetFileName = "preset.json";
inline constexpr std::string_view kPresetFilesFolder = "files";

struct StoredPreset {
    std::string path;  // preset.json の絶対パス (プリセットを見分ける鍵)
    std::string name;
    Scene scene;       // 中身。外部ファイルは絶対パス
};

// preset.json の中身。scene の外部ファイルは、プリセットのフォルダの中なら相対の場所で持つ
std::string write_preset_text(PresetKind kind, std::string_view name, const Scene& scene);
// 読む (外部ファイルの相対の場所は directory からの絶対パスに直す)。種類が違う・読めなければ false と理由
bool read_preset_text(std::string_view text, PresetKind kind, const std::string& directory, StoredPreset& out, std::string& error);

// 種類のフォルダ folder の中のプリセット (名前の順)。読めなかったものは unreadable に「場所: 理由」を足す
std::vector<StoredPreset> list_stored_presets(const std::string& folder, PresetKind kind, std::vector<std::string>& unreadable);

// folder にそのまま置いたファイル (絶対パス。名前の順) のうち wanted が true のもの。depth 段下のフォルダの中まで見る
// (プリセットのフォルダの中は除く)。wanted にはファイルの名前だけを渡す
std::vector<std::string> list_plain_files(const std::string& folder, bool (*wanted)(std::string_view name), int depth = 1);

struct PresetSaveResult {
    std::string path;                  // できた preset.json (失敗なら空)
    int files = 0;                     // 一緒に写したファイルの数
    std::vector<std::string> missing;  // 見つからず写せなかったファイルの名前 (前の場所を指したままにする)
    std::string error;
    bool ok() const { return !path.empty(); }
};
// scene の外部ファイルを写し、folder の中に新しいプリセットを作る (今あるフォルダは上書きしない)。
// モデルは、使う別のファイル (.bin・.mtl・画像) も、モデルから見た場所の関係のまま写す (M2-33)。
// 質感だけのプリセットなら、モデルに埋め込まれた画像は取り出して画像のファイルにする。途中で失敗したら、作りかけのフォルダは消す
PresetSaveResult save_stored_preset(const std::string& folder, PresetKind kind, std::string_view name, Scene scene,
                                    std::string_view project_file);

// シーンのモデル 1 つだけのシーン (モデルのプリセットの中身。M2-33): 値・質感・メッシュの割り当て・変形・回転・拡大率は残し、
// 位置は原点、親・出す範囲・キーは持たない。モデルでなければ空のシーン
Scene model_preset_scene(const Scene& scene, std::string_view id);
// プリセットのオブジェクトを、質感ごと新しい id でシーンの position に足す。足した id (無ければ空)
std::vector<std::string> add_preset_objects(Scene& scene, const StoredPreset& preset, std::string_view project_file,
                                            Vec3 position = {});

// 名前だけを変える。フォルダの名前は変えない (中の画像を使っているシーンから見つからなくならないように)
bool rename_stored_preset(const std::string& path, PresetKind kind, std::string_view name);

// scene が使う外部ファイル (重なりなし。内蔵の画像は除く)
std::vector<AssetPath> scene_assets(const Scene& scene);
// scene の外部ファイル (絶対パス) を、プロジェクトからの相対に直す (project_file が空なら絶対のまま)
void place_preset_assets(Scene& scene, std::string_view project_file);
// scene が directory (絶対パス) の中のファイルを使っているか (プリセットを消す前の確認)
bool scene_uses_directory(const Scene& scene, std::string_view directory, std::string_view project_file);

}  // namespace scene3d
