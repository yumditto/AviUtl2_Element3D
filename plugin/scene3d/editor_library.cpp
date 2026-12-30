// 下の区画の「質感」「モデル」の一覧 (サムネイルの格子) (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>

#include "common.hpp"
#include "scene3d/library_layout.hpp"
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
    "PBR セット: 参照先のフォルダにある画像も「プリセット」に並びます (ダブルクリックか、視点へドラッグで質感を作る)\n"
    "シーンの列でドラッグ: 並び替え\n"
    "複製< ({item_duplicate})>・コピー< ({item_copy})>・貼り付け< ({item_paste})>・削除< ({item_delete})> は、上の行のボタンか右クリックで";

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
// 格子の 1 マス (シーンの質感)。index: 並び替えの先 (シーンの列だけ)
void material_cell(const Material& m, float size, bool reorder) {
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
        ui::menu_separator();
        if (menu_command(Command::ItemDelete, users > 0 ? "使っている枠は割り当てなし (なし・前面と同じ など) に戻ります" : nullptr)) {
            delete_material_later(m.id);
        }
        ui::end_menu();
    }
    if (renaming && cell_rename_input(at, ImVec2(size, size))) rename_material_later(m.id, g.rename_text);
}

// プリセットの 1 マス。item: 参照先の物 (自作のプリセット・PBR セット)。内蔵なら null
void preset_cell(const std::string& key, const std::string& name, float size, const PresetItem* item) {
    const bool selected = g.sel == Selection::Preset && g.sel_preset == key;
    const bool renaming = item && g.renaming_material == key;
    const float image = size - ui::px(ui::space::xs) * 2.0f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const auto select = [&] {
        g.sel = Selection::Preset;
        g.sel_preset = key;
    };
    PresetThumbnails::Thumb thumb;
    if (item) {
        thumb = item_thumb(PresetKind::Material, *item, image);
    } else {
        thumb.tex = preset_thumb(key, image);
    }
    const std::string help = !item ? name : name + "\n" + (thumb.error.empty() ? item->file : thumb.error);
    if (ui::thumbnail_cell("##cell", thumb.tex, ImVec2(size, size), renaming ? "" : name.c_str(), item && !renaming ? item_mark(*item) : nullptr, selected,
                           help.c_str())) {
        select();
    }
    if (item && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        is_preset_file(*item) ? start_rename_preset(PresetKind::Material, *item) : add_preset_material_later(key);
    }
    ui::drag_source(kMaterialPayload, key, drag_label(name).c_str());
    if (ui::begin_item_menu("##menu")) {
        select();
        if (ui::command("シーンに追加", nullptr, "このプリセットの質感をシーンの質感の一覧に足します")) add_preset_material_later(key);
        assign_picked_command(preset_drag(key));
        if (item) {
            ui::menu_separator();
            preset_item_commands(PresetKind::Material, *item, true);
        }
        ui::end_menu();
    }
    if (renaming && cell_rename_input(at, ImVec2(size, size))) rename_preset_later(PresetKind::Material, item->key(), g.rename_text);
}

// 下の区画の一覧の共通の部品 (質感・モデル)
// 上の行の操作 1 つ。狭いときは「編集」のメニューに、同じ順で入る
struct BarAction {
    std::optional<ui::Icon> icon;  // 無ければ名前のボタン
    std::optional<Command> command;  // 命令の表にある操作 (名前とキーをそこから出す)
    const char* name;
    const char* help;
    bool enabled;
    std::function<void()> run;
};
float action_width(const BarAction& a) { return a.icon ? std::floor(ui::px(ui::kFrameHeight)) : ui::button_width(a.name); }

void action_button(const BarAction& a) {
    ImGui::PushID(a.name);
    ui::begin_disabled(!a.enabled);
    const bool pressed = a.icon ? ui::icon_button("##action", *a.icon, a.name, a.command ? keys_text(*a.command) : nullptr, ui::ButtonLook::Plain, a.help, ui::kFrameHeight)
                                : ui::button(a.name, a.help);
    ui::end_disabled();
    ImGui::PopID();
    if (pressed && a.enabled) a.run();
}
void action_item(const BarAction& a) {
    if (a.command ? menu_command(*a.command, a.help, a.enabled) : ui::command(a.name, nullptr, a.help, a.enabled)) a.run();
}

// サムネイルの大きさの欄と、右端の (?)
struct SizeField {
    float name = ui::note_width("大きさ") + ui::px(ui::space::s), field = std::floor(ImGui::GetFontSize() * ui::kThumbSizeFieldEm);
    float mark = ImGui::GetStyle().ItemInnerSpacing.x + ui::help_mark_width();

    void draw(bool named, const char* help) const {
        if (named) {
            ui::note_inline("大きさ");
            ImGui::SameLine(0.0f, ui::px(ui::space::s));
        }
        if (g.thumb_size <= 0.0f) g.thumb_size = ui::kThumbSize;
        ui::drag_number_width("##thumb_size", &g.thumb_size, {0.5f, ui::kThumbMin, ui::kThumbMax, "%.0f", "px"}, ui::kThumbSize, field);
        ui::help("サムネイルの大きさ (エディタの表示だけ)");
        ui::help_mark(help);
    }
};

// 「名前で探す」に合う物が無いとき
void nothing_found(const PresetShelf& shelf) {
    ui::empty_state(ui::Icon::Search, "見つかりません", ("「" + shelf.query + "」に合う名前の物はありません").c_str());
}

// 上の行: 左 = 下の区画のタブ・作るボタン (幅 make_w)・選んだ物の操作、右端 = 探す欄 (finds のとき)・大きさ・(?)。置き場所は core の
// layout_library_bar が決める (窓の幅だけで決まり、選ぶ物や開いている一覧では変わらない)
void library_bar(float tabs_right, float make_w, const std::function<void()>& make, std::span<const BarAction> actions, PresetShelf& shelf, bool finds, const char* help) {
    const ImVec2 pad = ImGui::GetStyle().WindowPadding, win = ImGui::GetWindowPos();
    const float x0 = win.x + pad.x, y = ImGui::GetItemRectMin().y, width = ImGui::GetWindowWidth() - pad.x * 2.0f;
    const float between = ui::px(ui::space::xs), line = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;
    const SizeField size;
    const ShelfToolsWidth find = shelf_tools_width(shelf);
    LibraryBarSizes sizes;
    sizes.make = make_w;
    sizes.edit = between * static_cast<float>(actions.size() - 1);
    for (const BarAction& a : actions) sizes.edit += action_width(a);
    sizes.edit_button = ui::menu_button_width("編集");
    sizes.find = find.usual;
    sizes.find_min = find.least;
    sizes.size = size.name + size.field + size.mark;
    sizes.size_min = size.field + size.mark;
    const LibraryBar at = layout_library_bar(width, tabs_right - x0, ui::px(ui::space::l), sizes);
    const auto put = [&](float x, float row = 0.0f) { ImGui::SetCursorScreenPos(ImVec2(std::floor(x0 + x), y + line * row)); };

    put(at.make);
    make();
    put(at.edit);
    if (at.edit_as_button) {
        if (ui::menu_button("##edit", "編集", sizes.edit_button, "編集", nullptr, "選んだ物への操作")) ui::open_menu_below("##edit_menu");
        if (ui::begin_menu("##edit_menu")) {
            for (const BarAction& a : actions) action_item(a);
            ui::end_menu();
        }
    } else {
        for (const BarAction& a : actions) {
            if (&a != &actions.front()) ImGui::SameLine(0.0f, between);
            action_button(a);
        }
    }
    if (finds) {
        put(at.find, at.find_below ? 1.0f : 0.0f);
        shelf_tools(shelf, at.find_width);
    }
    put(at.size);
    size.draw(!at.size_short, help);
    put(0.0f, finds && at.find_below ? 2.0f : 1.0f);
}

// 残りの場所いっぱいの格子 (低くて 1 行しか入らないときは横に流す)
class ThumbnailGrid {
public:
    ThumbnailGrid(const char* id, float size) {
        const ImVec2 cell = ui::thumbnail_cell_size(size);
        const float gap = ui::px(ui::space::s);
        const bool flow_x = ImGui::GetContentRegionAvail().y < cell.y * 2.0f + gap * 3.0f;
        ImGui::BeginChild(id, ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding,
                          flow_x ? ImGuiWindowFlags_HorizontalScrollbar : ImGuiWindowFlags_None);
        if (flow_x && ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel != 0.0f && ImGui::GetScrollMaxY() <= 0.0f && !ImGui::GetIO().KeyShift) {
            // 縦には流れないので、ふつうのホイールで横に流す
            ImGui::SetScrollX(ImGui::GetScrollX() - ImGui::GetIO().MouseWheel * (cell.x + gap));
        }
        grid_.emplace(cell, gap, flow_x ? 0 : std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + gap) / (cell.x + gap))));
    }
    ~ThumbnailGrid() {
        grid_.reset();
        ImGui::EndChild();
    }
    ThumbnailGrid(const ThumbnailGrid&) = delete;
    ThumbnailGrid& operator=(const ThumbnailGrid&) = delete;
    ui::CellGrid& operator*() { return *grid_; }
    ui::CellGrid* operator->() { return &*grid_; }
    // 格子の終わり (下に文などを続けるとき)
    void finish() { grid_.reset(); }

private:
    std::optional<ui::CellGrid> grid_;
};

// 参照先ごとに並べる
// 何か出したら true
bool shelf_sections(ThumbnailGrid& grid, PresetShelf& shelf, const std::function<void(const PresetItemPtr&)>& cell) {
    bool shown = false;
    for (const PresetGroup& group : shelf.filtered().list) {
        ImGui::PushID(group.source.path.c_str());
        const bool titled = place_titled(shelf, group);
        if (titled) grid->heading(group.name.c_str(), place_state(group, group.items.size()), place_lost(group));
        shelf_cells(*grid, shelf.kind(), group, cell);
        shown = shown || titled || !group.items.empty();
        ImGui::PopID();
    }
    return shown;
}

// 名前で絞った、内蔵のプリセット
std::vector<const SelectChoice*> filtered_choices(const PresetShelf& shelf) {
    static const std::vector<SearchText> names = [] {
        std::vector<SearchText> out;
        for (const SelectChoice& c : preset_choices()) out.emplace_back(c.label);
        return out;
    }();
    std::vector<const SelectChoice*> out;
    if (!shelf.only.empty()) return out;
    const SearchQuery query(shelf.query);
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (query.empty() || query.match({&names[i]})) out.push_back(&preset_choices()[i]);
    }
    return out;
}

// 一覧のマスにキーボードが向いていて、名前を打っていなければ、一覧の命令 (名前を変更・削除 など) のキーを効かせる
void claim_library_keys() {
    if (ImGui::IsWindowFocused() && g.renaming_material.empty()) g.place_now = g.place_now.value_or(place::kNone) | place::kLibrary;
}

}  // namespace

void draw_material_panel(float tabs_right) {
    const Material* selm = g.sel == Selection::Material ? find_material(g.eval, g.sel_material) : nullptr;
    const std::string sel_id = selm ? selm->id : std::string();
    const std::vector<std::string> unused = unused_materials(g.eval);
    PresetShelf& shelf = g.material_list == MaterialList::Presets ? show_shelf(PresetKind::Material) : g.shelf(PresetKind::Material);
    shelf.open();  // 数を出すため
    const char* none = selm ? nullptr : "質感を選ぶと使えます";
    char unused_help[128];
    std::snprintf(unused_help, sizeof(unused_help), "どこからも使われていない質感をすべて削除します (%zu 個)", unused.size());
    const BarAction actions[] = {
        {ui::Icon::Duplicate, Command::ItemDuplicate, "複製", none ? none : "選んだ質感を値とキーごと複製します", !none, [&] { duplicate_material_later(sel_id); }},
        {ui::Icon::Copy, Command::ItemCopy, "コピー", none ? none : "選んだ質感をクリップボードへ (別の 3Dシーンにも貼れます)", !none, [&] { copy_material(sel_id); }},
        {ui::Icon::Paste, Command::ItemPaste, "貼り付け", "クリップボードの質感を新しい質感として足します", true, [] { paste_material_later(); }},
        {ui::Icon::Save, std::nullopt, "プリセットとして保存", none ? none : kSavePresetHelp, !none, [&] { save_user_preset_later(sel_id); }},
        {ui::Icon::Trash, Command::ItemDelete, "削除", none ? none : "選んだ質感を削除します。使っている枠は割り当てなし (なし・前面と同じ など) に戻ります", !none, [&] { delete_material_later(sel_id); }},
        {std::nullopt, std::nullopt, "未使用を削除", unused.empty() ? "未使用の質感はありません" : unused_help, !unused.empty(), [] { remove_unused_later(); }},
    };
    const float gap = ui::px(ui::space::s), pbr_w = ui::menu_button_width("PBR セット");
    const auto make = [&] {
        if (ui::primary_button("##new", ui::Icon::Plus, "新規", "新しい質感 (白い金属) を一覧に足します")) new_material_later();
        ImGui::SameLine(0.0f, gap);
        if (ui::menu_button("##pbr", "PBR セット", pbr_w, "PBR セット", nullptr, "ネットで配布されている PBR テクスチャのセット (1 つの質感 = 数枚の画像) から質感を作ります")) {
            ui::open_menu_below("##pbr_set");
        }
        if (ui::begin_menu("##pbr_set")) {
            if (ui::menu_item("フォルダを読み込み...", kPbrFolderHelp)) load_pbr_folder_later();
            if (ui::menu_item("画像を読み込み...", kPbrImagesHelp)) load_pbr_images_later();
            ui::end_menu();
        }
    };
    library_bar(tabs_right, ui::primary_button_width("新規") + gap + pbr_w, make, actions, shelf, g.material_list == MaterialList::Presets, with_keys(kMaterialPanelHelp));

    // 左の細い列: シーン / プリセット / 未使用
    std::size_t scene_count = 0;
    for (const Material& m : g.eval.materials) scene_count += is_reserved_material(m.id) ? 0 : 1;
    ImGui::BeginChild("##material_lists", ImVec2(ui::px(ui::kMaterialListWidth), 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding);
    const auto list_row = [](const char* label, std::size_t n, MaterialList which, const char* help) {
        if (ui::list_item_sub(label, count_text(n).c_str(), g.material_list == which)) g.material_list = which;
        ui::help(help);
    };
    list_row("シーン", scene_count, MaterialList::Scene, "このシーンの質感");
    list_row("プリセット", preset_choices().size() + shelf.groups().shown, MaterialList::Presets,
             "用意してある質感と、参照先にある自作のプリセット・PBR セット (落とすと新しい質感を作って割り当て)");
    list_row("未使用", unused.size(), MaterialList::Unused, "シーンの質感のうち、どこからも使われていないもの");
    ImGui::EndChild();
    ImGui::SameLine();

    const float size = library_cell_size();
    ThumbnailGrid grid("##material_grid", size);
    claim_library_keys();
    // 名前を打っているマスは、見えていなくても作る (打っている途中で欄が消えないように)
    const auto renaming_index = [](const std::vector<const Material*>& list) {
        const auto it = std::find_if(list.begin(), list.end(), [](const Material* m) { return m->id == g.renaming_material; });
        return it == list.end() ? -1 : static_cast<int>(it - list.begin());
    };
    switch (g.material_list) {
        case MaterialList::Scene: {
            std::vector<const Material*> list;
            for (const Material& m : g.eval.materials) {
                if (!is_reserved_material(m.id)) list.push_back(&m);
            }
            grid->cells(static_cast<int>(list.size()), [&](int i) { material_cell(*list[static_cast<std::size_t>(i)], size, true); }, renaming_index(list));
            if (list.empty()) ui::empty_state(ui::Icon::Material, "質感はまだありません", "「新規」を押すか、プリセットを視点の立体へドラッグすると作れます");
            break;
        }
        case MaterialList::Presets: {
            shelf_sections(grid, shelf, [&](const PresetItemPtr& p) { preset_cell(preset_mark(PresetKind::Material, p->key()), p->name(), size, p.get()); });
            const std::vector<const SelectChoice*> choices = filtered_choices(shelf);
            if (shelf.groups().list.size() > 1 && !choices.empty()) grid->heading("用意してある質感", count_text(choices.size()) + " 件");
            ImGui::PushID("builtin");
            grid->cells(static_cast<int>(choices.size()), [&](int i) {
                const SelectChoice& c = *choices[static_cast<std::size_t>(i)];
                preset_cell(preset_key(c.value), c.label, size, nullptr);
            });
            ImGui::PopID();
            if (grid->empty() && !shelf.query.empty()) nothing_found(shelf);
            break;
        }
        case MaterialList::Unused: {
            std::vector<const Material*> list;
            for (const std::string& id : unused) {
                if (const Material* m = find_material(g.eval, id)) list.push_back(m);
            }
            grid->cells(static_cast<int>(list.size()), [&](int i) { material_cell(*list[static_cast<std::size_t>(i)], size, false); }, renaming_index(list));
            if (list.empty()) ui::empty_state(ui::Icon::Material, "未使用の質感はありません", "どこにも割り当てていない質感が、ここに並びます");
            break;
        }
    }
    grid.finish();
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
        if (ui::command("プリセットのフォルダを開く", nullptr, kPresetFolderHelp)) open_save_place_later(PresetKind::Material);
        if (ui::command("参照先を設定...", nullptr, "プリセットを探すフォルダとファイルを足します (エディタの設定の「プリセット」)")) open_places_later(PresetKind::Material);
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
    "参照先 (初めは Plugin\\scene3d\\Model) に置いた glTF・OBJ・SVG のファイルも並びます";

}  // namespace

// ---- モデルのプリセット (M2-33) ----
void save_model_preset_later(const std::string& id) {
    const Object* o = find_object(g.eval, id);  // 今の時間の値 (見えているとおり)
    if (!o || o->type != ObjectType::Model) return;
    save_preset_later(PresetKind::Model, o->name.empty() ? std::string("モデル") : o->name, model_preset_scene(g.eval, id), false);
}
// 一覧のマス (key: preset.json かモデルのファイルの絶対パス) をシーンの at に足して選ぶ
void add_model_item_later(const std::string& key, Vec3 at) {
    g.outliner_query.clear();  // 足した物が、一覧の絞り込みで隠れないように
    later([key, at] {
        if (const PresetItemPtr p = g.shelf(PresetKind::Model).find(key); p && is_preset_file(*p)) {
            const std::vector<std::string> added = add_preset_objects(g.scene, p->preset, project_file(), at);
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

// マスの 1 辺 (今の画面の px)
float library_cell_size() { return std::floor(ui::px(std::clamp(g.thumb_size > 0.0f ? g.thumb_size : ui::kThumbSize, ui::kThumbMin, ui::kThumbMax))); }

namespace {

// モデルの一覧の 1 マス
void model_cell(const PresetItem& item, float size) {
    const std::string& key = item.key();
    const bool renaming = g.renaming_material == preset_mark(PresetKind::Model, key);
    const ImVec2 image(size, size);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const PresetThumbnails::Thumb thumb = item_thumb(PresetKind::Model, item, size - ui::px(ui::space::xs) * 2.0f);
    const char* mark = renaming ? nullptr : !thumb.error.empty() ? "(読めません)" : item_mark(item);
    const std::string help = item.name() + "\n" + (thumb.error.empty() ? item.file : thumb.error);
    if (ui::thumbnail_cell("##cell", thumb.tex, image, renaming ? "" : item.name().c_str(), mark, g.sel_model == key, help.c_str())) g.sel_model = key;
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) add_model_item_later(key);
    ui::drag_source(kModelPayload, key, drag_label(item.name()).c_str());
    if (ui::begin_item_menu("##menu")) {
        g.sel_model = key;
        if (ui::command("シーンに追加", nullptr, "選んでいるモデルを原点に足します")) add_model_item_later(key);
        ui::menu_separator();
        preset_item_commands(PresetKind::Model, item, true);
        ui::end_menu();
    }
    if (renaming && cell_rename_input(at, image)) rename_preset_later(PresetKind::Model, key, g.rename_text);
}

}  // namespace

void draw_model_panel(float tabs_right) {
    PresetShelf& shelf = show_shelf(PresetKind::Model);
    const PresetItemPtr picked = shelf.find(g.sel_model);
    const Object* model = picked_model();
    const std::string id = model ? model->id : std::string();
    const BarAction actions[] = {
        {std::nullopt, std::nullopt, "プリセットとして保存", model ? kSaveModelHelp : "モデルのオブジェクトを選ぶと保存できます", model != nullptr, [&] { save_model_preset_later(id); }},
        {std::nullopt, std::nullopt, "フォルダを開く", "新しいプリセットの保存先を開きます。ここに glTF・OBJ・SVG を置いても並びます", true, [] { open_save_place_later(PresetKind::Model); }},
    };
    const auto make = [&] {
        ui::begin_disabled(!picked);
        if (ui::primary_button("##add", ui::Icon::Plus, "シーンに追加", picked ? "選んだモデルを原点に足します (視点へドラッグすると、離した所に足します)" : "下の一覧でモデルを選ぶと使えます")) {
            add_model_item_later(g.sel_model);
        }
        ui::end_disabled();
    };
    library_bar(tabs_right, ui::primary_button_width("シーンに追加"), make, actions, shelf, true, with_keys(kModelPanelHelp));

    const float size = library_cell_size();
    ThumbnailGrid grid("##model_grid", size);
    claim_library_keys();
    if (!shelf_sections(grid, shelf, [&](const PresetItemPtr& p) { model_cell(*p, size); })) {
        if (!shelf.query.empty()) {
            nothing_found(shelf);
        } else if (shelf.groups().list.size() <= 1) {
            ui::empty_state(ui::Icon::Model, "モデルのプリセットはまだありません",
                            "モデルを選んで「プリセットとして保存」を押すと並びます。「フォルダを開く」で開いた所に glTF・OBJ・SVG を置いても、「参照先」でフォルダを足しても並びます");
        } else {
            ui::empty_state(ui::Icon::Folder, "参照先に、読める物がありません", "「参照先」のメニューから、探すフォルダとファイルを足せます");
        }
    }
}

//---------------------------------------------------------------------
//	選んでいるものへの操作 (命令の表の「一覧」から。効くのは、質感・モデルの一覧にキーボードが向いているとき)
//---------------------------------------------------------------------
namespace {

// 一覧で選んでいるもの。どれか 1 つだけ
struct LibraryPick {
    const Material* material = nullptr;  // シーンの質感
    PresetItemPtr preset;                // 質感のプリセットの列の、参照先の物
    PresetItemPtr model;                 // モデルの一覧の物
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
        case BottomTab::Models: p.model = g.shelf(PresetKind::Model).find(g.sel_model); break;
    }
    return p;
}

}  // namespace

void rename_library_item() {
    const LibraryPick p = library_pick();
    if (p.material) start_rename(*p.material);
    if (p.preset) start_rename_preset(PresetKind::Material, *p.preset);
    if (p.model) start_rename_preset(PresetKind::Model, *p.model);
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
    if (p.preset) delete_preset_later(PresetKind::Material, p.preset->key());
    if (p.model) delete_preset_later(PresetKind::Model, p.model->key());
}

}  // namespace scene3d::plugin::editor
