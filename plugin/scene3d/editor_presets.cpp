// プリセット: 参照先ごとの一覧と操作 (質感・モデル・環境マップの共通の部品)・質感のプリセットの鍵 (docs/code-map.md)
//
// 参照先を読むのは preset_hub、今の一覧は preset_shelf。ここは、画面とそれを結ぶ
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "common.hpp"
#include "preset_hub.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/material_preset.hpp"

namespace scene3d::plugin::editor {

namespace {

constexpr double kThumbBudgetMs = 6.0;  // 小さな絵を 1 フレームに描く時間 (種類ごと。1 つは必ず描く)
constexpr UINT kPlacesTimerMs = 5000;
constexpr std::size_t kMenuItems = 100;  // メニューに並べる、1 つの参照先のプリセットの数

PresetPlacesByKind g_places;  // 読む係に渡した参照先
bool g_places_given = false;
bool g_places_timer = false;
bool g_missing = false;  // シーンのファイルのどれかが、参照先の中にも見つからない

// 選んでいる・名前を変えている印の頭。順は PresetKind
constexpr std::string_view kMarks[kPresetKinds] = {"e:", "v:", "u:"};
std::string_view mark_head(PresetKind kind) { return kMarks[static_cast<std::size_t>(kind)]; }
const std::string kBuiltinPresetKey = "p:";  // 内蔵の質感 = 「p:<番号>」

// mark の物の、group の中の番号 (無ければ -1)
int index_in(const PresetGroup& group, PresetKind kind, const std::string& mark) {
    if (!mark.starts_with(mark_head(kind))) return -1;
    const std::string id = path_key(std::string_view(mark).substr(mark_head(kind).size()));
    const auto it = std::find_if(group.items.begin(), group.items.end(), [&](const PresetItemPtr& p) { return p->id == id; });
    return it == group.items.end() ? -1 : static_cast<int>(it - group.items.begin());
}

}  // namespace

//---------------------------------------------------------------------
//	参照先と一覧
//---------------------------------------------------------------------
void start_presets() {
    on_presets_changed([] {
        if (g.hwnd) PostMessageW(g.hwnd, WM_APP_PRESETS, 0, 0);
    });
    g.file_tasks.on_done([hwnd = g.hwnd] { PostMessageW(hwnd, WM_APP_PRESETS, 0, 0); });
}

void stop_presets() {
    on_presets_changed(nullptr);
    g.file_tasks.stop();
    for (PresetThumbnails& t : g.preset_thumbs) t.reset();
}

void update_presets() {
    if (!g_places_given || g_places != g.settings.presets) {
        g_places_given = true;
        g_places = g.settings.presets;
        set_preset_places(g_places);
        for (PresetShelf& s : g.shelves) s.set_places(g.settings.places(s.kind()));
        g.view_dirty = g.request_shapes = true;  // シーンのファイルの見つかる場所が変わったかもしれない
    }
    for (PresetShelf& s : g.shelves) s.sync();
    if (g.has_doc && g.request_shapes && !g.interacting) {
        const std::string project = project_file();
        g_missing = missing_assets(g.scene, project);
        if (g_missing) find_missing_assets(g.scene, project, std::chrono::milliseconds(0));
        set_trouble(Trouble::Undecided, undecided_assets(g.scene, project));
    }
    for (PresetThumbnails& t : g.preset_thumbs) {
        t.hold(g.interacting);
        if (t.update(g.device.Get(), kThumbBudgetMs)) g.extra_frames = std::max(g.extra_frames, 1);
    }
}

void presets_changed() {
    g.file_tasks.finish();
    if (g_missing && preset_reader().finished()) {
        g_missing = false;  // 次のフレームで、もう一度探す
        g.view_dirty = g.request_shapes = true;
        g.thumbs.refresh();
    }
    request_frame();
}

bool presets_pending() {
    return std::any_of(g.preset_thumbs.begin(), g.preset_thumbs.end(), [](const PresetThumbnails& t) { return t.pending(); });
}

void check_places() {
    bool shown = false;
    for (PresetShelf& s : g.shelves) {
        if (!s.shown_in(ImGui::GetFrameCount())) continue;
        shown = true;
        preset_reader().check(s.kind());
    }
    if (shown) return;
    KillTimer(g.hwnd, kPlacesTimer);
    g_places_timer = false;
}

PresetShelf& show_shelf(PresetKind kind) {
    PresetShelf& s = g.shelf(kind);
    if (s.show(ImGui::GetFrameCount())) g.thumbs_of(kind).recheck();
    if (!g_places_timer && !g.settings.places(kind).added.empty()) g_places_timer = SetTimer(g.hwnd, kPlacesTimer, kPlacesTimerMs, nullptr) != 0;
    return s;
}

std::string count_text(std::size_t n) {
    std::string s = std::to_string(n);
    for (std::size_t i = s.size(); i > 3; i -= 3) s.insert(i - 3, ",");
    return s;
}

bool place_lost(const PresetGroup& group) { return group.contents && group.contents->state == PlaceContents::State::Missing; }

std::string place_state(const PresetGroup& group, std::size_t shown) {
    if (place_lost(group)) return "見つかりません";
    if (group.contents && group.contents->state == PlaceContents::State::Ready) return count_text(shown) + " 件";
    return "読んでいます… " + count_text(group.contents ? group.contents->found : 0) + " 件";
}

bool place_titled(const PresetShelf& shelf, const PresetGroup& group) {
    if (shelf.groups().list.size() <= 1) return false;
    return !group.items.empty() || !shelf.only.empty() || !group.contents || group.contents->state != PlaceContents::State::Ready;
}

std::string cut_note(const PresetGroups& groups) {
    if (groups.found <= groups.shown) return {};
    return count_text(groups.found) + " 件のうち " + count_text(groups.shown) + " 件を出しています (多すぎるため)。参照先の見る深さを浅くするか、参照先を分けてオフにしてください";
}

bool is_preset_file(const PresetItem& item) { return item.type == PresetItem::Type::Stored || item.type == PresetItem::Type::Single; }

const char* item_mark(const PresetItem& item) {
    return is_preset_file(item) ? kUserPresetMark : item.type == PresetItem::Type::PbrSet ? kPbrMark : nullptr;
}

PresetThumbnails::Thumb item_thumb(PresetKind kind, const PresetItem& item, float size) {
    PresetThumbnails& thumbs = g.thumbs_of(kind);
    const int px = std::max(static_cast<int>(std::lround(size)), 1);
    switch (kind) {
        case PresetKind::Environment:
            if (!is_preset_file(item)) return thumbs.environment(item.file);
            return thumbs.environment(item.preset.scene.environment, item.preset.scene.environment.file.path);
        case PresetKind::Model: return is_preset_file(item) ? thumbs.model(item.preset, px) : thumbs.model(item.file, px);
        case PresetKind::Material: break;
    }
    Material m = item.material();
    m.id = "_preset";
    PresetThumbnails::MaterialLook look;
    look.size = px;
    return thumbs.material(item.id, make_material_preview_scene(g.eval, m, PreviewShape::Auto), look);
}

void open_places_later(PresetKind kind) {
    later([kind] {
        g.places_kind = kind;
        open_places_page();
    });
}

namespace {

// 参照先のボタンの文字: 1 つに絞っていれば、その名前
const PresetGroup* only_group(const PresetShelf& shelf) {
    for (const PresetGroup& group : shelf.groups().list) {
        if (group.source.path == shelf.only) return &group;
    }
    return nullptr;
}
std::string place_text(const PresetShelf& shelf) {
    const PresetGroup* only = only_group(shelf);
    return only ? only->name : "参照先";
}
// 上限を超えて出していないときの、出している数
std::string cut_text(const PresetGroups& groups) { return count_text(groups.shown) + " / " + count_text(groups.found) + " 件"; }

}  // namespace

ShelfToolsWidth shelf_tools_width(const PresetShelf& shelf) {
    const PresetGroups& groups = shelf.groups();
    const float gap = ui::px(ui::space::s);
    float rest = gap + std::min(ui::menu_button_width(place_text(shelf).c_str()), ui::px(ui::kShelfSearch));
    if (!cut_note(groups).empty()) rest += gap + ui::note_width(cut_text(groups).c_str());
    return {ui::px(ui::kShelfSearch) + rest, ui::px(ui::kShelfSearchMin) + rest};
}

void shelf_tools(PresetShelf& shelf, float width) {
    ImGui::PushID(static_cast<int>(shelf.kind()));
    const PresetGroups& groups = shelf.groups();
    const float gap = ui::px(ui::space::s);
    const PresetGroup* only = only_group(shelf);
    const std::string name = place_text(shelf), cut = cut_note(groups), count = cut_text(groups);
    const float button = std::min(ui::menu_button_width(name.c_str()), ui::px(ui::kShelfSearch));
    const bool below = !cut.empty() && width < shelf_tools_width(shelf).least;  // 狭い右の設定では、数だけ次の行へ
    const float rest = gap + button + (cut.empty() || below ? 0.0f : gap + ui::note_width(count.c_str()));
    ui::search_input("##search", &shelf.query, "名前で探す", std::max(std::floor(width - rest), ui::px(ui::kMinArea)));
    ImGui::SameLine(0.0f, gap);
    const std::string help = (only ? only->source.path : std::string("プリセットを探す場所。1 つに絞ることと、足すことができます")) + (cut.empty() ? "" : "\n" + cut);
    if (ui::menu_button("##place", name.c_str(), button, "参照先", nullptr, help.c_str())) ui::open_menu_below("##places");
    if (ui::begin_menu("##places")) {
        if (ui::command_check("すべての参照先", shelf.only.empty())) shelf.only.clear();
        for (const PresetGroup& group : groups.list) {
            ImGui::PushID(group.source.path.c_str());
            const std::string label = group.name + "  (" + place_state(group, group.items.size()) + ")";
            if (ui::command_check(label.c_str(), &group == only, group.source.path.c_str())) shelf.only = group.source.path;
            ImGui::PopID();
        }
        ui::menu_separator();
        if (ui::command("参照先を設定...", nullptr, "エディタの設定の「プリセット」を開きます (フォルダとファイルを足す・保存先を選ぶ)")) open_places_later(shelf.kind());
        ui::end_menu();
    }
    if (!cut.empty()) {
        if (!below) ImGui::SameLine(0.0f, gap);
        ui::warn_inline(count.c_str());
        ui::help(cut.c_str());
    }
    ImGui::PopID();
}

void shelf_cells(ui::CellGrid& grid, PresetKind kind, const PresetGroup& group, const std::function<void(const PresetItemPtr&)>& cell) {
    int keep = index_in(group, kind, g.reveal_preset);
    const bool reveal = keep >= 0;
    if (reveal) {
        g.reveal_preset.clear();
        request_frame();  // 流した後の絵は、次のフレームで出る
    } else {
        keep = index_in(group, kind, g.renaming_material);
    }
    grid.cells(static_cast<int>(group.items.size()), [&](int i) { cell(group.items[static_cast<std::size_t>(i)]); }, keep, reveal);
}

//---------------------------------------------------------------------
//	保存・名前の変更・削除 (裏で行い、終わったら知らせる)
//---------------------------------------------------------------------
const char* const kPresetDeleteHelp = "プリセットをファイル (画像・モデル) ごとごみ箱へ移します。ほかのプロジェクトで使っていると、見つからなくなります";

namespace {

// 保存の結果を知らせる (一緒に写した・見つからなかったファイルの数も)
void show_preset_saved(const PresetShelf& shelf, const PresetSaveResult& r, const std::string& name) {
    if (!r.ok()) {
        const std::wstring why = L"プリセットを保存できません: " + from_utf8(r.error);
        notify(why);
        log_warn(L"[scene3d] " + why);
        return;
    }
    std::wstring text = L"プリセット「" + from_utf8(name) + L"」を保存しました";
    if (!g.settings.places(shelf.kind()).save_to.empty()) text = L"「" + from_utf8(shelf.save_place_name()) + L"」に、" + text;
    if (r.files > 0) text += format(L" (ファイル %d 個)", r.files);
    bool plain = true;
    if (!shelf.save_place_on()) {
        text += L"。保存先がオフなので、一覧には出ません";
        plain = false;
    }
    if (!r.missing.empty()) {
        text += format(L"。見つからないファイル %d 個は含まれていません: ", static_cast<int>(r.missing.size())) + from_utf8(r.missing.front());
        plain = false;
    }
    plain ? notify_done(text) : notify(text);
}

}  // namespace

std::string preset_mark(PresetKind kind, std::string_view key) { return std::string(mark_head(kind)) + std::string(key); }

void save_preset_later(PresetKind kind, std::string name, Scene scene, bool rename_after) {
    later([kind, name = std::move(name), scene = std::move(scene), rename_after] {
        g.shelf(kind).open();
        g.shelf(kind).save(g.file_tasks, name, scene, project_file(), [kind, name, rename_after](const PresetSaveResult& r, const PresetItemPtr& item) {
            PresetShelf& shelf = g.shelf(kind);
            show_preset_saved(shelf, r, item ? item->name() : name);
            if (!item || !shelf.find(item->key())) return;
            shelf.query.clear();  // 絞り込みで隠れないように
            shelf.only.clear();
            g.reveal_preset = preset_mark(kind, item->key());
            if (kind == PresetKind::Model) g.sel_model = item->key();
            if (rename_after) start_rename_preset(kind, *item);
        });
    });
}

void start_rename_preset(PresetKind kind, const PresetItem& item) {
    if (!is_preset_file(item)) return;
    if (const std::string why = g.shelf(kind).locked(item); !why.empty()) return notify(from_utf8(why));
    g.renaming_material = preset_mark(kind, item.key());
    g.rename_text = item.name();
}

void rename_preset_later(PresetKind kind, const std::string& key, std::string name) {
    later([kind, key, name = std::move(name)] {
        PresetShelf& shelf = g.shelf(kind);
        const PresetItemPtr p = shelf.find(key);
        if (!p || name.empty() || p->name() == name) return;
        if (const std::string why = shelf.locked(*p); !why.empty()) return notify(from_utf8(why));
        shelf.rename(g.file_tasks, p, name, [kind, key](const std::string& renamed) {
            if (renamed.empty()) return notify(L"プリセットの名前を変えられません");
            if (g.sel_preset == preset_mark(kind, key)) g.sel_preset = preset_mark(kind, renamed);
            g.reveal_preset = preset_mark(kind, renamed);  // 名前の順に並ぶので、場所が変わる
        });
    });
}

std::string preset_delete_block(PresetKind kind, const PresetItem& item) {
    if (std::string why = g.shelf(kind).locked(item); !why.empty()) return why;
    // ファイルごと消えるので、このシーンが使っている間は消せない
    const std::string directory = preset_directory(item);
    if (!directory.empty() && scene_uses_directory(g.scene, directory, project_file())) return "このシーンがプリセットのファイルを使っているため、削除できません";
    return {};
}

void delete_preset_later(PresetKind kind, const std::string& key) {
    later([kind, key] {
        PresetShelf& shelf = g.shelf(kind);
        const PresetItemPtr p = shelf.find(key);
        if (!p || !is_preset_file(*p)) return;
        if (const std::string why = preset_delete_block(kind, *p); !why.empty()) return notify(from_utf8(why));  // Delete キー
        shelf.remove(g.file_tasks, p, [kind, key, name = p->name()](bool ok) {
            if (!ok) return notify(L"プリセット「" + from_utf8(name) + L"」を削除できません");
            if (g.sel_preset == preset_mark(kind, key)) g.sel_preset.clear();
            if (kind == PresetKind::Model && g.sel_model == key) g.sel_model.clear();
            notify_done(L"プリセット「" + from_utf8(name) + L"」をごみ箱へ移しました");
        });
    });
}

void open_place_later(const std::string& path, bool folder) {
    later([path = folder ? path : parent_directory(path)] {
        // つながらない場所では時間が掛かるので、裏で開く
        g.file_tasks.run([path]() -> BackgroundTasks::After {
            if (!path.empty() && open_folder(from_utf8(path))) return {};
            return [path] { notify(L"フォルダを開けません: " + from_utf8(path)); };
        });
    });
}

void open_save_place_later(PresetKind kind) {
    const PresetPlace* place = g.settings.places(kind).save_place();
    open_place_later(place ? place->path : to_utf8(usual_preset_folder(kind)), true);
}

void preset_item_commands(PresetKind kind, const PresetItem& item, bool keys) {
    const bool preset = is_preset_file(item);
    if (preset) {
        const std::string why = g.shelf(kind).locked(item);
        const char* help = why.empty() ? nullptr : why.c_str();
        if (keys ? menu_command(Command::ItemRename, help, why.empty()) : ui::command("名前を変更", nullptr, help, why.empty())) {
            start_rename_preset(kind, item);
        }
    }
    if (ui::command(preset ? "プリセットのフォルダを開く" : "ファイルのフォルダを開く", nullptr, preset ? kPresetFolderHelp : item.file.c_str())) {
        open_place_later(item.file, false);
    }
    if (!preset) return;
    ui::menu_separator();
    const std::string why = preset_delete_block(kind, item);
    const char* help = why.empty() ? kPresetDeleteHelp : why.c_str();
    if (keys ? menu_command(Command::ItemDelete, help, why.empty()) : ui::command("削除", nullptr, help, why.empty())) delete_preset_later(kind, item.key());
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

//---------------------------------------------------------------------
//	質感のプリセットの鍵 (選択・ドラッグの中身・サムネイル): 内蔵 = 「p:<番号>」、参照先の物 = 「u:<鍵のパス>」 (M1-8)
//---------------------------------------------------------------------
std::string preset_key(int value) { return kBuiltinPresetKey + std::to_string(value); }
bool is_user_preset_key(const std::string& key) { return key.starts_with(mark_head(PresetKind::Material)); }
PresetItemPtr find_user_preset(const std::string& key) {
    return is_user_preset_key(key) ? g.shelf(PresetKind::Material).find(std::string_view(key).substr(mark_head(PresetKind::Material).size())) : nullptr;
}
// プリセットの値の質感 (id は空。画像は今のプロジェクトからの相対)。無い鍵なら空
std::optional<Material> preset_material_of(const std::string& key) {
    if (const PresetItemPtr p = find_user_preset(key)) return place_user_preset(p->material(), project_file());
    if (!key.starts_with(kBuiltinPresetKey)) return std::nullopt;
    const int v = std::atoi(key.c_str() + kBuiltinPresetKey.size());
    if (v < 0 || v >= text3d::kMaterialPresetCount) return std::nullopt;
    return make_named_preset(static_cast<text3d::MaterialPreset>(v));
}
// メニューに自作のプリセットと PBR セットを並べる (下に区切り線)。足した参照先の物は、場所ごとの入れ子のメニューに。
// 押されたもの (無ければ null)
PresetItemPtr user_preset_commands(const char* help) {
    PresetShelf& shelf = g.shelf(PresetKind::Material);
    shelf.open();
    PresetItemPtr picked;
    const auto items = [&](const PresetGroup& group) {
        for (std::size_t i = 0; i < std::min(group.items.size(), kMenuItems); ++i) {
            const PresetItemPtr& p = group.items[i];
            ImGui::PushID(p->id.c_str());
            if (ui::command(p->name().c_str(), item_mark(*p), help)) picked = p;
            ImGui::PopID();
        }
        if (group.items.size() > kMenuItems) {
            ui::command(("ほか " + count_text(group.items.size() - kMenuItems) + " 件は、下の「質感」の一覧の「プリセット」に").c_str(), nullptr, nullptr, false);
        }
    };
    bool any = false;
    for (const PresetGroup& group : shelf.groups().list) {
        if (group.items.empty()) continue;
        any = true;
        ImGui::PushID(group.source.path.c_str());
        if (group.source.usual) {
            items(group);
        } else if (ui::begin_submenu(group.name.c_str())) {
            items(group);
            ui::end_submenu();
        }
        ImGui::PopID();
    }
    if (any) ui::menu_separator();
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
    const Material* m = find_material(g.eval, material);  // 今の時間の値 (見えているとおり)
    if (!m) return;
    Scene s;
    s.materials.push_back(*m);
    s.materials.front().id = "m1";
    save_preset_later(PresetKind::Material, m->name, std::move(s), false);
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
