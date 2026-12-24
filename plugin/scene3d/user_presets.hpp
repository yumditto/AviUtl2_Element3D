#pragma once
// 3Dシーン エディタ: ユーザーの質感のプリセット (M1-8・M2-31。docs/m2-presets.md)
//
// 新しく保存したものは、本体の Plugin\scene3d\Material に 1 プリセット 1 フォルダ (画像ごと。core の preset_library.hpp)。
// 前の版で保存したもの (%APPDATA%\scene3d\material_presets の 1 つ 1 ファイル。core の user_preset.hpp) も同じ一覧に並べる。
// 一覧は初めて使うときに 1 回だけ読み、あとは reload() (「プリセット」の列を押したとき) で読み直す。
#include <string>
#include <vector>

#include "scene3d/preset_library.hpp"
#include "scene3d/user_preset.hpp"

namespace scene3d::plugin {

// プリセットの保存先 (Plugin\scene3d) を決める。app_data: 本体のアプリケーションデータのフォルダ (分からなければ空)
void init_preset_root(const std::wstring& app_data);
// 種類のフォルダ (無ければ作る。分からなければ空)
std::wstring preset_folder(PresetKind kind);

class UserPresets {
public:
    // 名前の順
    const std::vector<UserPreset>& list();
    void reload();
    // 鍵 (UserPreset::file) で探す。無ければ null (次に list・reload・書き込みを呼ぶまで有効)
    const UserPreset* find(const std::string& file);
    // 質感を画像ごと新しいプリセットとして保存する (同じ名前があれば番号を付ける。上書きはしない)
    PresetSaveResult save(Material material, const std::string& project_file);
    // 名前を変える。新しい鍵 (できなければ空)
    std::string rename(const std::string& file, const std::string& name);
    // ごみ箱へ移す (画像ごと)
    bool remove(const std::string& file);

private:
    std::string unique_name(const std::string& wanted, const std::string& skip) const;
    void read_single_files(const std::wstring& folder);

    std::vector<UserPreset> presets_;
    bool loaded_ = false;
};

// プリセットだけのフォルダ (画像ごと保存したもの)。1 つ 1 ファイルのものなら空
std::string preset_directory(const UserPreset& preset);

}  // namespace scene3d::plugin
