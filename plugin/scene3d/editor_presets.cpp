// プリセット: 質感のプリセットの鍵と操作・自作のプリセットの共通の部品 (docs/code-map.md)
#include "editor_internal.hpp"

#include <cstdlib>
#include <cstring>

#include "common.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/material_preset.hpp"

namespace scene3d::plugin::editor {

// 自作のプリセットを消せるか (directory: プリセットのフォルダ。空ならファイルを持たない)。ファイルごと消えるので、このシーンが使っている間は消せない
bool preset_deletable(const std::string& directory) {
    return directory.empty() || !scene_uses_directory(g.scene, directory, project_file());
}
const char* preset_delete_help(bool deletable) {
    return deletable ? "プリセットをファイル (画像・モデル) ごとごみ箱へ移します。ほかのプロジェクトで使っていると、見つからなくなります"
                     : "このシーンがプリセットのファイルを使っているため、削除できません";
}
// 保存の結果を知らせる (一緒に写した・見つからなかったファイルの数も)
void show_preset_saved(const PresetSaveResult& r, const std::string& name) {
    if (!r.ok()) {
        const std::wstring why = L"プリセットを保存できません: " + from_utf8(r.error);
        notify(why);
        log_warn(L"[scene3d] " + why);
        return;
    }
    std::wstring text = L"プリセット「" + from_utf8(name) + L"」を保存しました";
    if (r.files > 0) text += format(L" (ファイル %d 個)", r.files);
    if (r.missing.empty()) {
        notify_done(text);
    } else {
        notify(text + format(L"。見つからないファイル %d 個は含まれていません: ", static_cast<int>(r.missing.size())) + from_utf8(r.missing.front()));
    }
}
void show_preset_deleted(bool ok, const std::string& name) {
    if (ok) {
        notify_done(L"プリセット「" + from_utf8(name) + L"」をごみ箱へ移しました");
    } else {
        notify(L"プリセット「" + from_utf8(name) + L"」を削除できません");
    }
}
void open_preset_folder(const std::wstring& folder) {
    if (folder.empty() || !open_folder(folder)) notify(L"プリセットのフォルダを開けません");
}
// 格子のマス (左上 at、画像の大きさ image) の名前の所に入力欄を重ねる。名前が決まったら true (g.rename_text)
bool cell_rename_input(ImVec2 at, ImVec2 image) {
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + image.y));
    const ui::Edit e = ui::rename_input("##rename", &g.rename_text, image.x);
    if (e.finished) g.renaming_material.clear();
    ImGui::SetCursorScreenPos(cursor);
    return e.finished;
}

// 一覧に出す内蔵のプリセット (M1-8。ダイアログの文字の質感より多い)
const std::vector<SelectChoice>& preset_choices() {
    static const std::vector<SelectChoice> presets = [] {
        std::vector<SelectChoice> c;
        for (const text3d::MaterialPreset p : listed_presets()) c.push_back({std::string(preset_label(p)), static_cast<int>(p)});
        return c;
    }();
    return presets;
}
// 名前 (今は一覧に出さない昔のプリセットも)
const char* preset_name(int value) { return preset_label(static_cast<text3d::MaterialPreset>(value)).data(); }

namespace {

// プリセットの鍵 (選択・ドラッグの中身・サムネイル): 内蔵 = 「p:<番号>」、自作 = 「u:<ファイルの絶対パス>」 (M1-8)
const std::string kBuiltinPresetKey = "p:";
const std::string kUserPresetKey = "u:";

}  // namespace

std::string preset_key(int value) { return kBuiltinPresetKey + std::to_string(value); }
std::string user_preset_key(const UserPreset& p) { return kUserPresetKey + p.file; }
bool is_user_preset_key(const std::string& key) { return key.starts_with(kUserPresetKey); }
const UserPreset* find_user_preset(const std::string& key) {
    return is_user_preset_key(key) ? g.user_presets.find(key.substr(kUserPresetKey.size())) : nullptr;
}
// プリセットの値の質感 (id は空。画像は今のプロジェクトからの相対)。無い鍵なら空
std::optional<Material> preset_material_of(const std::string& key) {
    if (const UserPreset* p = find_user_preset(key)) return place_user_preset(p->material, project_file());
    if (!key.starts_with(kBuiltinPresetKey)) return std::nullopt;
    const int v = std::atoi(key.c_str() + kBuiltinPresetKey.size());
    if (v < 0 || v >= text3d::kMaterialPresetCount) return std::nullopt;
    return make_named_preset(static_cast<text3d::MaterialPreset>(v));
}
// メニューに自作のプリセットを並べる (下に区切り線)。押されたもの (無ければ null)
const UserPreset* user_preset_commands(const char* help) {
    const UserPreset* picked = nullptr;
    for (const UserPreset& p : g.user_presets.list()) {
        ImGui::PushID(p.file.c_str());
        if (ui::command(p.material.name.c_str(), kUserPresetMark, help)) picked = &p;
        ImGui::PopID();
    }
    if (!g.user_presets.list().empty()) ui::menu_separator();
    return picked;
}

// メニューに内蔵のプリセットを並べる (宝石は数が多いので「宝石」の中に)。current: チェックを付けるもの。押されたもの (無ければ null)
const SelectChoice* builtin_preset_commands(const char* help, int current) {
    const SelectChoice* picked = nullptr;
    const auto item = [&](const SelectChoice& c) {
        if (ui::command_check(c.label.c_str(), c.value == current, help)) picked = &c;
    };
    const auto gem = [](const SelectChoice& c) { return is_gem_preset(static_cast<text3d::MaterialPreset>(c.value)); };
    const std::vector<SelectChoice>& all = preset_choices();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (!gem(all[i])) {
            item(all[i]);
        } else if ((i == 0 || !gem(all[i - 1])) && ui::begin_submenu("宝石")) {
            for (std::size_t k = i; k < all.size() && gem(all[k]); ++k) item(all[k]);
            ui::end_submenu();
        }
    }
    return picked;
}

void save_user_preset_later(const std::string& material) {
    later([material] {
        const Material* m = find_material(g.eval, material);  // 今の時間の値 (見えているとおり)
        if (!m) return;
        const PresetSaveResult r = g.user_presets.save(*m, project_file());
        const UserPreset* saved = r.ok() ? g.user_presets.find(r.path) : nullptr;
        show_preset_saved(r, saved ? saved->material.name : m->name);
    });
}
void rename_user_preset_later(const std::string& key, std::string name) {
    later([key, name = std::move(name)] {
        const UserPreset* p = find_user_preset(key);
        if (!p || name.empty() || p->material.name == name) return;
        const std::string file = g.user_presets.rename(p->file, name);
        if (file.empty()) {
            notify(L"プリセットの名前を変えられません");
            return;
        }
        if (g.sel_preset == key) g.sel_preset = kUserPresetKey + file;
    });
}
void delete_user_preset_later(const std::string& key) {
    later([key] {
        const UserPreset* p = find_user_preset(key);
        if (!p) return;
        if (!preset_deletable(preset_directory(*p))) {  // Delete キー
            notify(from_utf8(preset_delete_help(false)));
            return;
        }
        const std::string name = p->material.name;
        const bool ok = g.user_presets.remove(p->file);
        if (ok && g.sel_preset == key) g.sel_preset.clear();
        show_preset_deleted(ok, name);
    });
}
// key のプリセットのフォルダ (空なら質感のプリセットを保存するフォルダ)
void open_preset_folder_later(const std::string& key) {
    later([key] {
        const UserPreset* p = find_user_preset(key);
        open_preset_folder(p ? directory_of(from_utf8(p->file)) : preset_folder(PresetKind::Material));
    });
}

// プリセットを選んだときの右の設定 (値は変えられない。シーンに足すと変えられる)
void add_preset_material_later(const std::string& key) {
    later([key] {
        const std::optional<Material> values = preset_material_of(key);
        if (!values) return;
        const std::string id = add_material(g.scene, *values);
        g.material_list = MaterialList::Scene;
        select_material(id);
        structure_changed();
    });
}

}  // namespace scene3d::plugin::editor
