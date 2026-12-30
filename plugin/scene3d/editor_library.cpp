// 下の区画の「質感」「モデル」の一覧 (サムネイルの格子) (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>

#include "common.hpp"
#include "scene3d/material_edit.hpp"

namespace scene3d::plugin::editor {

namespace {

//---------------------------------------------------------------------
//	質感の窓 (M1-3): 下の区画の「質感」タブ (サムネイルの格子)
//---------------------------------------------------------------------
constexpr const char* kMaterialPanelHelp =
    "クリック: 選ぶ (右の設定に項目が出ます)\n"
    "ダブルクリック<・{item_rename}>: 名前を変更\n"
    "視点の立体へドラッグ: 離した所の面 (前面・ベベル・側面・縁取りなど) に割り当て\n"
    "Shift を押しながら離す: そのオブジェクトの全部の面に割り当て (選択中の物の上なら、選択中の全部)\n"
    "Ctrl を押しながら離す: モデルのそのメッシュだけに割り当て\n"
    "右クリック: 選択中のオブジェクトにまとめて割り当て\n"
    "右の設定の質感の行へドラッグ: その枠に割り当て\n"
    "プリセットを落とす: そのプリセットの新しい質感を作って割り当て\n"
    "プリセットとして保存: 画像ごと、プリセットの列に自作のプリセットとして足す (名前を変更< {item_rename}>・削除< {item_delete}>)\n"
    "シーンの列でドラッグ: 並び替え\n"
    "削除< ({item_delete})>・複製< ({item_duplicate})>・コピー< ({item_copy})>・貼り付け< ({item_paste})> はボタンで";

void new_material_later() {
    later([] {
        const std::string id = add_material(g.scene, "質感");
        g.material_list = MaterialList::Scene;
        select_material(id);
        structure_changed();
    });
}
// PBR セットの読み込み (M1-5b): フォルダか画像を選ぶ → ファイルの名前でスロットに振り分けて、セットごとに質感を作る
constexpr int kPbrFolderDepth = 2;               // 選んだフォルダの中のフォルダを見る段 (名前/textures/ など)
constexpr std::size_t kPbrFolderFiles = 4000;    // 見るファイルの数の上限 (間違えて大きなフォルダを選んだとき用)

void load_pbr_sets(const std::vector<PbrSet>& sets) {
    if (sets.empty()) {
        notify(L"PBR セットが見つかりません (ファイル名の color・normal・roughness などで見分けます)");
        return;
    }
    std::string last;
    for (const PbrSet& set : sets) last = add_pbr_set(g.scene, set, project_file());
    notify_done(format(L"PBR セットから質感を %d 個作りました", static_cast<int>(sets.size())));
    g.material_list = MaterialList::Scene;
    select_material(last);
    structure_changed();
}
void load_pbr_folder_later() {
    later([] {
        std::wstring folder;
        if (!choose_folder(g.hwnd, L"PBR セットのフォルダ", folder)) return;
        std::vector<std::string> files;
        for (const std::wstring& f : list_files(folder, kPbrFolderDepth, kPbrFolderFiles)) files.push_back(u8(f));
        load_pbr_sets(find_pbr_sets(files));
    });
}
void load_pbr_images_later() {
    later([] {
        std::vector<std::wstring> chosen;
        if (!choose_open_paths(g.hwnd, L"PBR セットの画像", text3d::win::kImageFileFilter, chosen)) return;
        std::vector<std::string> files;
        if (chosen.size() == 1) {
            // 1 枚だけなら、同じフォルダの同じセットの画像も集める
            for (const std::wstring& f : list_files(directory_of(chosen.front()), 0, kPbrFolderFiles)) files.push_back(u8(f));
            load_pbr_sets(find_pbr_set_of(u8(chosen.front()), files));
            return;
        }
        for (const std::wstring& f : chosen) files.push_back(u8(f));
        load_pbr_sets(find_pbr_sets(files));
    });
}
const char* const kPbrFolderHelp = "フォルダの中の画像を、ファイル名でスロットに振り分けます。セットが何組もあれば、それぞれ質感を作ります";
const char* const kPbrImagesHelp = "1 枚だけ選ぶと、同じフォルダの同じセットの画像も集めます";
void duplicate_material_later(const std::string& id) {
    later([id] {
        const std::string copy = duplicate_material(g.scene, id);
        if (copy.empty()) return;
        if (g.material_list == MaterialList::Unused) g.material_list = MaterialList::Scene;  // 複製は未使用でも見える列へ
        select_material(copy);
        structure_changed();
    });
}
void delete_material_later(const std::string& id) {
    later([id] {
        if (!delete_material(g.scene, id)) return;
        if (g.sel == Selection::Material && g.sel_material == id) g.sel_material.clear();
        invalidate_labels();
        structure_changed();
    });
}
void copy_material(const std::string& id) {
    const std::string ids[] = {id};
    ImGui::SetClipboardText(copy_materials(g.scene, ids).c_str());
}
void paste_material_later() {
    const char* clip = ImGui::GetClipboardText();
    std::string text = clip ? clip : "";
    later([text = std::move(text)] {
        const std::vector<std::string> added = paste_materials(g.scene, text);
        if (added.empty()) {
            notify(L"貼り付けられる質感がありません");
            return;
        }
        g.material_list = MaterialList::Scene;
        select_material(added.back());
        structure_changed();
    });
}
void remove_unused_later() {
    later([] {
        if (remove_unused_materials(g.scene) == 0) return;
        if (g.sel == Selection::Material && !find_material(g.scene, g.sel_material)) g.sel_material.clear();
        invalidate_labels();
        structure_changed();
    });
}
void rename_material_later(const std::string& id, std::string name) {
    later([id, name = std::move(name)] {
        const Material* m = find_material(g.scene, id);
        if (!m || m->name == name) return;
        rename_material(g.scene, id, name);
        invalidate_labels();
        structure_changed();
    });
}
void move_material_later(const std::string& id, const std::string& before) {
    later([id, before] {
        int to = -1;
        for (std::size_t i = 0; i < g.scene.materials.size(); ++i) {
            if (g.scene.materials[i].id == before) to = static_cast<int>(i);
        }
        if (to < 0 || id == before) return;
        move_material(g.scene, id, to);
        structure_changed();
    });
}
void start_rename(const Material& m) {
    g.renaming_material = m.id;
    g.rename_text = m.name;
}
void start_rename_preset(const UserPreset& p) {
    g.renaming_material = user_preset_key(p);
    g.rename_text = p.material.name;
}
// 格子の 1 マス (シーンの質感)。index: 並び替えの先 (シーンの列だけ)
void material_cell(const Material& m, float size, bool reorder) {
    ImGui::PushID(m.id.c_str());
    const bool selected = g.sel == Selection::Material && g.sel_material == m.id;
    const int users = material_users(m.id);
    char sub[16] = "";
    if (users > 0) std::snprintf(sub, sizeof(sub), "%d", users);
    const float pad = ui::px(ui::space::xs);
    const ImTextureID tex = material_thumb(m, size - pad * 2.0f);
    const bool renaming = g.renaming_material == m.id;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (ui::thumbnail_cell("##cell", tex, size, renaming ? "" : (m.name.empty() ? "(名前なし)" : m.name.c_str()), sub, selected)) {
        select_material(m.id);
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) start_rename(m);
    ui::drag_source(kMaterialPayload, "m:" + m.id, drag_label(m.name).c_str());
    if (reorder) {
        std::string payload;
        if (ui::drop_target(kMaterialPayload, &payload) && payload.rfind("m:", 0) == 0) move_material_later(payload.substr(2), m.id);
    }
    if (ui::begin_item_menu("##menu")) {
        select_material(m.id);
        assign_picked_command({m.id, std::nullopt, m.name});
        ui::menu_separator();
        if (menu_command(Command::ItemRename)) start_rename(m);
        if (menu_command(Command::ItemDuplicate)) duplicate_material_later(m.id);
        if (ui::command("プリセットとして保存", nullptr, kSavePresetHelp)) save_user_preset_later(m.id);
        if (menu_command(Command::ItemCopy)) copy_material(m.id);
        if (menu_command(Command::ItemPaste)) paste_material_later();
        ImGui::Separator();
        if (menu_command(Command::ItemDelete, users > 0 ? "使っている枠は割り当てなし (なし・前面と同じ など) に戻ります" : nullptr)) {
            delete_material_later(m.id);
        }
        ui::end_menu();
    }
    if (renaming && cell_rename_input(at, ImVec2(size, size))) rename_material_later(m.id, g.rename_text);
    ImGui::PopID();
}

// プリセットの 1 マス。user: 自作のプリセット (名前の変更と削除ができる)。内蔵なら null
void preset_cell(const std::string& key, const std::string& name, float size, const UserPreset* user) {
    ImGui::PushID(key.c_str());
    const bool selected = g.sel == Selection::Preset && g.sel_preset == key;
    const bool renaming = user && g.renaming_material == key;
    const float pad = ui::px(ui::space::xs);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const auto select = [&] {
        g.sel = Selection::Preset;
        g.sel_preset = key;
    };
    if (ui::thumbnail_cell("##cell", preset_thumb(key, size - pad * 2.0f), size, renaming ? "" : name.c_str(),
                           user && !renaming ? kUserPresetMark : nullptr, selected)) {
        select();
    }
    if (user && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) start_rename_preset(*user);
    ui::drag_source(kMaterialPayload, key, drag_label(name).c_str());
    if (ui::begin_item_menu("##menu")) {
        select();
        if (ui::command("シーンに追加", nullptr, "このプリセットの質感をシーンの質感の一覧に足します")) add_preset_material_later(key);
        assign_picked_command(preset_drag(key));
        if (user) {
            ui::menu_separator();
            if (menu_command(Command::ItemRename)) start_rename_preset(*user);
            if (ui::command("プリセットのフォルダを開く", nullptr, kPresetFolderHelp)) open_preset_folder_later(key);
            ui::menu_separator();
            const bool deletable = preset_deletable(preset_directory(*user));
            if (menu_command(Command::ItemDelete, preset_delete_help(deletable), deletable)) delete_user_preset_later(key);
        }
        ui::end_menu();
    }
    if (renaming && cell_rename_input(at, ImVec2(size, size))) rename_user_preset_later(key, g.rename_text);
    ImGui::PopID();
}

// 下の区画の一覧の共通の部品 (質感・モデル)
// サムネイルの大きさの欄 (名前・値・単位・(?) をまとめて折り返す)
void thumb_size_field() {
    const float field_w = ImGui::GetFontSize() * ui::kThumbSizeFieldEm;
    ui::same_line_or_wrap(ImGui::CalcTextSize("大きさpx").x + field_w + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x * 3.0f,
                          ui::px(ui::space::l));
    ui::note_inline("大きさ");
    ui::help("サムネイルの大きさ (エディタの表示だけ)");
    ImGui::SameLine();
    if (g.thumb_size <= 0.0f) g.thumb_size = ui::kThumbSize;
    ui::drag_number_width("##thumb_size", &g.thumb_size, {0.5f, ui::kThumbMin, ui::kThumbMax, "%.0f", "px"}, ui::kThumbSize, field_w);
}
// 残りの場所いっぱいの格子 (低くて 1 行しか入らないときは横に流す)
class ThumbnailGrid {
public:
    ThumbnailGrid(const char* id, float size) {
        const ImVec2 cell = ui::thumbnail_cell_size(size);
        const bool flow_x = ImGui::GetContentRegionAvail().y < cell.y * 2.0f + gap_ * 3.0f;
        ImGui::BeginChild(id, ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding,
                          flow_x ? ImGuiWindowFlags_HorizontalScrollbar : ImGuiWindowFlags_None);
        if (!flow_x) columns_ = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + gap_) / (cell.x + gap_)));
    }
    ~ThumbnailGrid() { ImGui::EndChild(); }
    ThumbnailGrid(const ThumbnailGrid&) = delete;
    ThumbnailGrid& operator=(const ThumbnailGrid&) = delete;
    // 次のマスを置く場所へ
    void next() {
        if (count_ % columns_ != 0) ImGui::SameLine(0.0f, gap_);
        ++count_;
    }
    bool empty() const { return count_ == 0; }

private:
    float gap_ = ui::px(ui::space::s);
    int columns_ = std::numeric_limits<int>::max();
    int count_ = 0;
};

// 一覧のマスにキーボードが向いていて、名前を打っていなければ、一覧の命令 (名前を変更・削除 など) のキーを効かせる
void claim_library_keys() {
    if (ImGui::IsWindowFocused() && g.renaming_material.empty()) g.place_now = g.place_now.value_or(place::kNone) | place::kLibrary;
}

}  // namespace

void draw_material_panel() {
    const Material* selm = g.sel == Selection::Material ? find_material(g.eval, g.sel_material) : nullptr;
    const std::vector<std::string> unused = unused_materials(g.eval);
    // 上の列: 操作 (窓が狭ければ折り返す)
    if (ui::button("新規", "新しい質感 (白い金属) を一覧に足します")) new_material_later();
    ui::same_line_button("PBR セット");
    if (ui::button("PBR セット", "ネットで配布されている PBR テクスチャのセット (1 つの質感 = 数枚の画像) から質感を作ります")) {
        ui::open_menu("##pbr_set");
    }
    if (ui::begin_menu("##pbr_set")) {
        if (ui::menu_item("フォルダを読み込み...", kPbrFolderHelp)) load_pbr_folder_later();
        if (ui::menu_item("画像を読み込み...", kPbrImagesHelp)) load_pbr_images_later();
        ui::end_menu();
    }
    ui::same_line_button("複製");
    ui::begin_disabled(!selm);
    if (ui::button("複製", with_keys("選んだ質感を値とキーごと複製します< ({item_duplicate})>")) && selm) duplicate_material_later(selm->id);
    ui::same_line_button("削除");
    if (ui::button("削除", with_keys("選んだ質感を削除します。使っている枠は割り当てなし (なし・前面と同じ など) に戻ります< ({item_delete})>")) && selm) {
        delete_material_later(selm->id);
    }
    ui::same_line_button("プリセットとして保存");
    if (ui::button("プリセットとして保存", kSavePresetHelp) && selm) save_user_preset_later(selm->id);
    ui::same_line_button("コピー");
    if (ui::button("コピー", with_keys("選んだ質感をクリップボードへ (別の 3Dシーンにも貼れます<。{item_copy}>)")) && selm) copy_material(selm->id);
    ui::end_disabled();
    ui::same_line_button("貼り付け");
    if (ui::button("貼り付け", with_keys("クリップボードの質感を新しい質感として足します< ({item_paste})>"))) paste_material_later();
    ui::same_line_button("未使用を削除");
    {
        char help[128];
        std::snprintf(help, sizeof(help), "どこからも使われていない質感をすべて削除します (%zu 個)", unused.size());
        ui::begin_disabled(unused.empty());
        if (ui::button("未使用を削除", help)) remove_unused_later();
        ui::end_disabled();
    }
    thumb_size_field();
    ui::help_mark(with_keys(kMaterialPanelHelp));

    // 左の細い列: シーン / プリセット / 未使用
    std::size_t scene_count = 0;
    for (const Material& m : g.eval.materials) scene_count += is_reserved_material(m.id) ? 0 : 1;
    ImGui::BeginChild("##material_lists", ImVec2(ui::px(ui::kMaterialListWidth), 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding);
    const auto list_row = [](const char* label, std::size_t n, MaterialList which, const char* help) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%s  %zu###%s", label, n, label);
        const bool pressed = ui::list_item(buf, g.material_list == which);
        if (pressed) g.material_list = which;
        ui::help(help);
        return pressed;
    };
    list_row("シーン", scene_count, MaterialList::Scene, "このシーンの質感");
    if (list_row("プリセット", preset_choices().size() + g.user_presets.list().size(), MaterialList::Presets,
                 "用意してある質感と自作のプリセット (落とすと新しい質感を作って割り当て)")) {
        later([] { g.user_presets.reload(); });  // フォルダに足したファイルも出す
    }
    list_row("未使用", unused.size(), MaterialList::Unused, "シーンの質感のうち、どこからも使われていないもの");
    ImGui::EndChild();
    ImGui::SameLine();

    const float size = std::floor(ui::px(std::clamp(g.thumb_size, ui::kThumbMin, ui::kThumbMax)));
    ThumbnailGrid grid("##material_grid", size);
    claim_library_keys();
    switch (g.material_list) {
        case MaterialList::Scene:
            for (const Material& m : g.eval.materials) {
                if (is_reserved_material(m.id)) continue;
                grid.next();
                material_cell(m, size, true);
            }
            if (grid.empty()) ui::note("質感はまだありません。「新規」か、プリセットを視点の立体へドラッグすると作れます");
            break;
        case MaterialList::Presets:
            for (const UserPreset& p : g.user_presets.list()) {
                grid.next();
                preset_cell(user_preset_key(p), p.material.name, size, &p);
            }
            for (const SelectChoice& c : preset_choices()) {
                grid.next();
                preset_cell(preset_key(c.value), c.label, size, nullptr);
            }
            break;
        case MaterialList::Unused:
            for (const std::string& id : unused) {
                if (const Material* m = find_material(g.eval, id)) {
                    grid.next();
                    material_cell(*m, size, false);
                }
            }
            if (grid.empty()) ui::note("未使用の質感はありません");
            break;
    }
    // 何も無い所の右クリック
    if (ui::begin_area_menu("##material_area")) {
        if (ui::command("新規")) new_material_later();
        if (ui::begin_submenu("PBR セット")) {
            if (ui::command("フォルダを読み込み...", nullptr, kPbrFolderHelp)) load_pbr_folder_later();
            if (ui::command("画像を読み込み...", nullptr, kPbrImagesHelp)) load_pbr_images_later();
            ui::end_submenu();
        }
        if (menu_command(Command::ItemPaste)) paste_material_later();
        if (ui::command("未使用を削除", nullptr, nullptr, !unused.empty())) remove_unused_later();
        if (ui::command("プリセットのフォルダを開く", nullptr, kPresetFolderHelp)) open_preset_folder_later();
        ui::end_menu();
    }
}

namespace {

//---------------------------------------------------------------------
//	モデルの一覧 (M2-33): 下の区画の「モデル」タブ
//---------------------------------------------------------------------
constexpr const char* kModelPanelHelp =
    "クリック: 選ぶ\n"
    "ダブルクリック: シーンに追加\n"
    "視点へドラッグ: 離した所に追加\n"
    "名前を変更< ({item_rename})>・削除< ({item_delete})>: 自作のプリセットだけ\n"
    "Plugin\\scene3d\\Model に置いた glTF・OBJ・SVG のファイルも並びます";

}  // namespace

// ---- モデルのプリセット (M2-33) ----
void save_model_preset_later(const std::string& id) {
    later([id] {
        const Object* o = find_object(g.eval, id);  // 今の時間の値 (見えているとおり)
        if (!o || o->type != ObjectType::Model) return;
        const std::string name = o->name.empty() ? std::string("モデル") : o->name;
        const PresetSaveResult r = g.model_presets.save(name, model_preset_scene(g.eval, id), project_file());
        const StoredPreset* saved = r.ok() ? g.model_presets.find(r.path) : nullptr;
        show_preset_saved(r, saved ? saved->name : name);
        if (saved) g.sel_model = saved->path;
    });
}
// 一覧のマス (key: preset.json かモデルのファイルの絶対パス) をシーンの at に足して選ぶ
void add_model_item_later(const std::string& key, Vec3 at) {
    g.outliner_query.clear();  // 足した物が、一覧の絞り込みで隠れないように
    later([key, at] {
        if (const StoredPreset* p = g.model_presets.find(key)) {
            const std::vector<std::string> added = add_preset_objects(g.scene, *p, project_file(), at);
            if (added.empty()) {
                notify(L"プリセットをシーンに追加できません");
                return;
            }
            select_added(added);
        } else {
            const std::string id = add_model(g.scene, make_asset_path(key, project_file()), *load_model(key));
            g.scene.objects.back().transform.position = at;
            select_object(id);
        }
        structure_changed();
    });
}

namespace {

void start_rename_model(const StoredPreset& p) {
    g.renaming_material = p.path;
    g.rename_text = p.name;
}
void rename_model_preset_later(const std::string& path, std::string name) {
    later([path, name = std::move(name)] {
        const StoredPreset* p = g.model_presets.find(path);
        if (!p || name.empty() || p->name == name) return;
        if (!g.model_presets.rename(path, name)) notify(L"プリセットの名前を変えられません");
    });
}
void delete_model_preset_later(const std::string& path) {
    later([path] {
        const StoredPreset* p = g.model_presets.find(path);
        if (!p) return;
        if (!preset_deletable(parent_directory(path))) {  // Delete キー
            notify(from_utf8(preset_delete_help(false)));
            return;
        }
        const std::string name = p->name;
        const bool ok = g.model_presets.remove(path);
        if (ok && g.sel_model == path) g.sel_model.clear();
        show_preset_deleted(ok, name);
        g.model_thumbs.refresh();
    });
}

// マスの 1 辺 (今の画面の px)
float model_cell_size() { return std::floor(ui::px(std::clamp(g.thumb_size > 0.0f ? g.thumb_size : ui::kThumbSize, ui::kThumbMin, ui::kThumbMax))); }

}  // namespace

// 追加メニューの小さな絵も、一覧と同じ大きさで頼む (大きさを変えると描き直しになる)
ModelThumbnails::Thumb model_thumb(const std::string& key, const StoredPreset* preset) {
    const int px = static_cast<int>(model_cell_size() - ui::px(ui::space::xs) * 2.0f);
    return preset ? g.model_thumbs.get(*preset, px) : g.model_thumbs.get(key, px);
}

void reload_models_later() {
    later([] {  // フォルダに足したファイルも出す
        g.model_presets.reload();
        g.model_thumbs.refresh();
    });
}

namespace {

// 一覧の 1 マス。preset: 自作のプリセット (フォルダに置いたファイルなら null)
void model_cell(const std::string& key, const std::string& name, float size, const StoredPreset* preset) {
    ImGui::PushID(key.c_str());
    const bool renaming = preset && g.renaming_material == key;
    const ImVec2 image(size, size);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    // 見えているマスだけ読む (大きなモデルもあるため)
    ModelThumbnails::Thumb thumb;
    if (ImGui::IsRectVisible(ui::thumbnail_cell_size(size))) thumb = model_thumb(key, preset);
    const char* mark = renaming ? nullptr : !thumb.error.empty() ? "(読めません)" : preset ? kUserPresetMark : nullptr;
    const std::string help = thumb.error.empty() ? name : name + "\n" + thumb.error;
    if (ui::thumbnail_cell("##cell", thumb.tex, image, renaming ? "" : name.c_str(), mark, g.sel_model == key, help.c_str())) g.sel_model = key;
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) add_model_item_later(key);
    ui::drag_source(kModelPayload, key, drag_label(name).c_str());
    if (ui::begin_item_menu("##menu")) {
        g.sel_model = key;
        if (ui::command("シーンに追加", nullptr, "選んでいるモデルを原点に足します")) add_model_item_later(key);
        ui::menu_separator();
        if (preset && menu_command(Command::ItemRename)) start_rename_model(*preset);
        if (ui::command(preset ? "プリセットのフォルダを開く" : "ファイルのフォルダを開く", nullptr, preset ? kPresetFolderHelp : nullptr)) {
            later([key] { open_preset_folder(directory_of(from_utf8(key))); });
        }
        if (preset) {
            ui::menu_separator();
            const bool deletable = preset_deletable(parent_directory(key));
            if (menu_command(Command::ItemDelete, preset_delete_help(deletable), deletable)) delete_model_preset_later(key);
        }
        ui::end_menu();
    }
    if (renaming && cell_rename_input(at, image)) rename_model_preset_later(key, g.rename_text);
    ImGui::PopID();
}

}  // namespace

void draw_model_panel() {
    const std::vector<StoredPreset>& presets = g.model_presets.list();
    const std::vector<std::string>& files = g.model_presets.files();
    const StoredPreset* picked = g.model_presets.find(g.sel_model);
    const bool any_picked = picked || std::find(files.begin(), files.end(), g.sel_model) != files.end();
    // 上の列: 操作 (窓が狭ければ折り返す)
    ui::begin_disabled(!any_picked);
    if (ui::button("シーンに追加", "選んだモデルを原点に足します (視点へドラッグすると、離した所に足します)")) add_model_item_later(g.sel_model);
    ui::end_disabled();
    const Object* model = picked_model();
    ui::same_line_button("プリセットとして保存");
    ui::begin_disabled(!model);
    if (ui::button("プリセットとして保存", model ? kSaveModelHelp : "モデルのオブジェクトを選ぶと保存できます") && model) save_model_preset_later(model->id);
    ui::end_disabled();
    ui::same_line_button("フォルダを開く");
    if (ui::button("フォルダを開く", kPresetFolderHelp)) later([] { open_preset_folder(preset_folder(PresetKind::Model)); });
    thumb_size_field();
    ui::help_mark(with_keys(kModelPanelHelp));

    const float size = model_cell_size();
    ThumbnailGrid grid("##model_grid", size);
    claim_library_keys();
    for (const StoredPreset& p : presets) {
        grid.next();
        model_cell(p.path, p.name, size, &p);
    }
    for (const std::string& f : files) {
        grid.next();
        model_cell(f, asset_file_name({f, {}}), size, nullptr);
    }
    if (presets.empty() && files.empty()) {
        ui::note("モデルを選んで「プリセットとして保存」を押すと並びます。「フォルダを開く」で開いた所に glTF・OBJ・SVG を置いても並びます");
    }
}

//---------------------------------------------------------------------
//	選んでいるものへの操作 (命令の表の「一覧」から。効くのは、質感・モデルの一覧にキーボードが向いているとき)
//---------------------------------------------------------------------
namespace {

// 一覧で選んでいるもの。どれか 1 つだけ
struct LibraryPick {
    const Material* material = nullptr;    // シーンの質感
    const UserPreset* preset = nullptr;    // 質感の自作のプリセット
    const StoredPreset* model = nullptr;   // モデルの自作のプリセット
};
LibraryPick library_pick() {
    LibraryPick p;
    switch (g.arrange.now().tab) {
        case BottomTab::Timeline: break;
        case BottomTab::Materials:
            if (g.sel == Selection::Material) {
                p.material = find_material(g.eval, g.sel_material);
            } else if (g.sel == Selection::Preset && g.material_list == MaterialList::Presets) {
                p.preset = find_user_preset(g.sel_preset);
            }
            break;
        case BottomTab::Models: p.model = g.model_presets.find(g.sel_model); break;
    }
    return p;
}

}  // namespace

void rename_library_item() {
    const LibraryPick p = library_pick();
    if (p.material) start_rename(*p.material);
    if (p.preset) start_rename_preset(*p.preset);
    if (p.model) start_rename_model(*p.model);
}

void duplicate_library_item() {
    if (const Material* m = library_pick().material) duplicate_material_later(m->id);
}

void copy_library_item() {
    if (const Material* m = library_pick().material) copy_material(m->id);
}

void paste_library_item() {
    if (g.arrange.now().tab == BottomTab::Materials) paste_material_later();
}

void delete_library_item() {
    const LibraryPick p = library_pick();
    if (p.material) delete_material_later(p.material->id);
    if (p.preset) delete_user_preset_later(g.sel_preset);
    if (p.model) delete_model_preset_later(p.model->path);
}

}  // namespace scene3d::plugin::editor
