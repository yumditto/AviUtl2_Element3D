#pragma once
// 3Dシーン エディタ: ユーザーのプリセットの置き場所 (M1-8。docs/m1-material-design.md 4.13)
//
// %APPDATA%\scene3d\material_presets に 1 プリセット 1 ファイルで置く。中身・名前の決まりは core の user_preset.hpp。
// 一覧は初めて使うときに 1 回だけ読み、あとは reload() (「プリセット」の列を押したとき) で読み直す。
#include <string>
#include <vector>

#include "scene3d/user_preset.hpp"

namespace scene3d::plugin {

class UserPresets {
public:
    // 名前の順
    const std::vector<UserPreset>& list();
    void reload();
    // ファイルの名前で探す。無ければ null (次に list・reload・書き込みを呼ぶまで有効)
    const UserPreset* find(const std::string& file);
    // 質感を新しいプリセットとして保存する (同じ名前があれば番号を付ける。上書きはしない)。
    // できたプリセットのファイルの名前 (書けなければ空)
    std::string save(Material material, const std::string& project_file);
    // 名前を変える (ファイルの名前も合わせる)。新しいファイルの名前 (できなければ空)
    std::string rename(const std::string& file, const std::string& name);
    // ごみ箱へ移す
    bool remove(const std::string& file);
    // 置き場所 (無ければ作る。分からなければ空)
    static std::wstring folder();

private:
    std::string write(Material material, const std::string& project_file, const std::string& skip);

    std::vector<UserPreset> presets_;
    bool loaded_ = false;
};

}  // namespace scene3d::plugin
