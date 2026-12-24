#pragma once
// 3Dシーン core: ユーザーの質感のプリセット、1 つ 1 ファイルの形 (M1-8。docs/m1-material-design.md 4.13)
//
// M2-31 からは画像ごと 1 つのフォルダに保存する (preset_library.hpp)。ここは前に保存したものを使い続けるための読み書きと、
// 名前の決まり。
// 1 つのプリセット = 1 つのファイル (質感を 1 つだけ持つシーンデータの JSON。コピー＆ペーストと同じ形)。
// 画像は、どのプロジェクトからも見つかるよう絶対パスで持ち、シーンに入れるときにプロジェクトからの相対に直す
// (内蔵の画像 "builtin:..." はそのまま)。値だけを持ち、キーは持たない。
// 置き場所 (%APPDATA%\scene3d\material_presets) とファイルの読み書きはプラグイン側。
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "scene3d/scene.hpp"

namespace scene3d {

struct UserPreset {
    std::string file;   // ファイルの絶対パス。プリセットを見分ける鍵
    Material material;  // 名前 = プリセットの名前。id は空、画像は絶対パス
};

// 質感をプリセットのファイルの中身にする。画像は探す順 (asset_candidates) で最初に見つかった絶対パス
// (どれも無ければ最初の絶対パス。exists: その絶対パスのファイルがあるか)
std::string write_user_preset(Material material, std::string_view project_file,
                              const std::function<bool(const std::string&)>& exists);
// ファイルの中身を読む。質感が無い・読めなければ空。名前が無ければ fallback_name
std::optional<Material> read_user_preset(std::string_view text, std::string_view fallback_name);
// シーンに入れる質感にする (画像のパスをプロジェクトからの相対に。project_file が空なら絶対のまま)
Material place_user_preset(Material material, std::string_view project_file);

// 名前からファイルの名前を作る ("金/赤" → "金_赤.json")。Windows で使えない文字・名前 (CON など) を避ける
std::string preset_file_name(std::string_view name);
// ほかのプリセットと重ならない名前 (重なれば「名前 2」「名前 3」…)。taken: 今ある名前、file_exists: そのファイルの名前が使われているか。
// 長すぎる名前は切る。空なら「質感」
std::string unique_preset_name(std::string_view wanted, std::span<const std::string> taken,
                               const std::function<bool(const std::string&)>& file_exists);

}  // namespace scene3d
