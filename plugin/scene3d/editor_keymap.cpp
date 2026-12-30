// 命令の表: キーで動く操作の名前・効く場所・キー・実行する関数を、ここの 1 つの表にまとめる (M2-64。docs/code-map.md)
//
// キーの判定・メニューの右のキー・ボタンの説明は、どれもこの表から読む。ほかのファイルにキーの名前を書かない
// (文の中に出すときは with_keys の {id})。命令を足すとき: editor_internal.hpp の Command と、下の kCommands に同じ並びで足す。
// 表に入れないもの: Esc・Enter・矢印、入力欄の中の編集、ドラッグ中の Shift・Ctrl・Alt、別の窓 (曲線・パス) の中だけのキー
#include "editor_internal.hpp"

#include <algorithm>

namespace scene3d::plugin::editor {

namespace {

struct CommandRow {
    Command command;
    const char* id;    // 設定のファイル (PR 9) と with_keys で使う名前。変えない
    const char* name;  // 画面に出す名前
    unsigned places;   // 効く場所 (place::)
    ImGuiKeyChord keys[2];
    void (*run)();
    // 本体が再生・出力中でも行う (表示だけの命令)
    bool while_locked = false;
};

template <Workspace W>
void go_to_workspace() { set_workspace(W); }
template <GizmoMode M>
void pick_tool() { set_gizmo_tool(M); }

constexpr ImGuiKeyChord kCtrl = ImGuiMod_Ctrl, kShift = ImGuiMod_Shift, kAlt = ImGuiMod_Alt;
constexpr unsigned kRanges = place::kObjects | place::kBottom;  // 出す範囲の操作は、タイムラインからも

constexpr CommandRow kCommands[] = {
    // 全体
    {Command::Play, "play", "再生と停止", place::kAnywhere, {ImGuiKey_Space}, [] { g.playing ? stop_playback() : start_playback(); }},
    {Command::Undo, "undo", "元に戻す", place::kAnywhere, {kCtrl | ImGuiKey_Z}, [] { later(undo); }},
    {Command::Redo, "redo", "やり直す", place::kAnywhere, {kCtrl | ImGuiKey_Y, kCtrl | kShift | ImGuiKey_Z}, [] { later(redo); }},
    {Command::WideView, "wide_view", "視点を広げる", place::kAnywhere, {ImGuiKey_Tab}, toggle_wide_view, true},
    {Command::LiveUpdate, "live_update", "本体に反映", place::kAnywhere, {}, [] { g.settings.live_update = !g.settings.live_update; }},
    {Command::WorkLayout, "work_layout", "レイアウト", place::kAnywhere, {}, go_to_workspace<Workspace::Layout>, true},
    {Command::WorkMaterial, "work_material", "質感", place::kAnywhere, {}, go_to_workspace<Workspace::Material>, true},
    {Command::WorkAnime, "work_anime", "アニメ", place::kAnywhere, {}, go_to_workspace<Workspace::Anime>, true},
    {Command::EditorSettings, "editor_settings", "エディタの設定", place::kAnywhere, {}, [] { g.settings_open = !g.settings_open; }, true},
    // 道具
    {Command::ToolSelect, "tool_select", "選択", place::kObjects, {ImGuiKey_Q}, [] { set_gizmo_tool(std::nullopt); }},
    {Command::ToolMove, "tool_move", "移動", place::kObjects, {ImGuiKey_W}, pick_tool<GizmoMode::Move>},
    {Command::ToolRotate, "tool_rotate", "回転", place::kObjects, {ImGuiKey_E}, pick_tool<GizmoMode::Rotate>},
    {Command::ToolScale, "tool_scale", "拡大縮小", place::kObjects, {ImGuiKey_R}, pick_tool<GizmoMode::Scale>},
    {Command::Snap, "snap", "スナップ", place::kAnywhere, {}, [] { g.snap_grid = !g.snap_grid; }},
    {Command::Magnet, "magnet", "吸着", place::kAnywhere, {}, [] { g.snap_objects = !g.snap_objects; }},
    {Command::Grid, "grid", "グリッド", place::kAnywhere, {}, [] { g.settings.view.grid = !g.settings.view.grid; }, true},
    {Command::OutputFrame, "output_frame", "出力の枠", place::kAnywhere, {}, [] {
         g.settings.view.frame = !g.settings.view.frame;
         g.view_dirty = true;
     }, true},
    // オブジェクト
    {Command::Add, "add", "追加", place::kObjects, {kShift | ImGuiKey_A}, [] { open_add_menu(); }},
    {Command::Duplicate, "duplicate", "複製", place::kObjects, {kCtrl | ImGuiKey_D}, duplicate_later},
    {Command::Split, "split", "分割", place::kObjects, {kCtrl | kShift | ImGuiKey_D}, split_later},
    {Command::Copy, "copy", "コピー", place::kObjects, {kCtrl | ImGuiKey_C}, copy_selection},
    {Command::Paste, "paste", "貼り付け", place::kObjects, {kCtrl | ImGuiKey_V}, paste_later},
    {Command::Rename, "rename", "名前を変更", place::kObjects, {ImGuiKey_F2}, rename_picked},
    {Command::SelectAll, "select_all", "全部を選ぶ", place::kObjects, {kCtrl | ImGuiKey_A}, select_all},
    {Command::Group, "group", "グループ化", place::kObjects, {kCtrl | ImGuiKey_G}, [] { group_later(); }},
    {Command::Ungroup, "ungroup", "グループ解除", place::kObjects, {kCtrl | kShift | ImGuiKey_G}, ungroup_later},
    {Command::Delete, "delete", "削除", place::kObjects, {ImGuiKey_Delete}, delete_later},
    // タイムライン ([ ] と Alt+[ ] は AE と同じ)
    {Command::SlideStart, "slide_start", "始めを今の時間へ", kRanges, {ImGuiKey_LeftBracket}, [] { slide_picked_to_now(true); }},
    {Command::SlideEnd, "slide_end", "終わりを今の時間へ", kRanges, {ImGuiKey_RightBracket}, [] { slide_picked_to_now(false); }},
    {Command::TrimStart, "trim_start", "始めを切る", kRanges, {kAlt | ImGuiKey_LeftBracket}, [] { trim_picked(true); }},
    {Command::TrimEnd, "trim_end", "終わりを切る", kRanges, {kAlt | ImGuiKey_RightBracket}, [] { trim_picked(false); }},
    {Command::DeleteKey, "delete_key", "キーを削除", place::kKeys, {ImGuiKey_Delete}, delete_selected_key},
    {Command::PreviousKey, "previous_key", "前のキー", place::kAnywhere, {}, [] { go_to_key(false); }},
    {Command::NextKey, "next_key", "次のキー", place::kAnywhere, {}, [] { go_to_key(true); }},
    // 一覧 (質感・モデル)
    {Command::ItemRename, "item_rename", "名前を変更", place::kLibrary, {ImGuiKey_F2}, rename_library_item},
    {Command::ItemDuplicate, "item_duplicate", "複製", place::kLibrary, {kCtrl | ImGuiKey_D}, duplicate_library_item},
    {Command::ItemCopy, "item_copy", "コピー", place::kLibrary, {kCtrl | ImGuiKey_C}, copy_library_item},
    {Command::ItemPaste, "item_paste", "貼り付け", place::kLibrary, {kCtrl | ImGuiKey_V}, paste_library_item},
    {Command::ItemDelete, "item_delete", "削除", place::kLibrary, {ImGuiKey_Delete}, delete_library_item},
    // 右の設定のカード (モディファイア・文字アニメ)
    {Command::CardDelete, "card_delete", "削除", place::kCards, {ImGuiKey_Delete}, [] {
         g.card_delete = true;
         request_frame();
     }},
};

// 表の並びが Command と同じで、同じ場所で同じキーを使う命令が無い
constexpr bool table_ok() {
    constexpr std::size_t n = std::size(kCommands);
    for (std::size_t i = 0; i < n; ++i) {
        if (static_cast<std::size_t>(kCommands[i].command) != i) return false;
        for (std::size_t j = i + 1; j < n; ++j) {
            if ((kCommands[i].places & kCommands[j].places) == 0) continue;
            for (const ImGuiKeyChord a : kCommands[i].keys) {
                for (const ImGuiKeyChord b : kCommands[j].keys) {
                    if (a != 0 && a == b) return false;
                }
            }
        }
    }
    return true;
}
static_assert(table_ok(), "命令の表の並びか、キーの重なりを直す");
static_assert(std::size(kCommands) == static_cast<std::size_t>(Command::CardDelete) + 1);

const CommandRow& row_of(Command c) { return kCommands[static_cast<std::size_t>(c)]; }

const char* key_name(ImGuiKey key) {
    switch (key) {
        case ImGuiKey_LeftBracket: return "[";
        case ImGuiKey_RightBracket: return "]";
        default: return ImGui::GetKeyName(key);
    }
}

std::string chord_text(ImGuiKeyChord chord) {
    if (chord == 0) return {};
    std::string s;
    if (chord & ImGuiMod_Ctrl) s += "Ctrl+";
    if (chord & ImGuiMod_Shift) s += "Shift+";
    if (chord & ImGuiMod_Alt) s += "Alt+";
    return s + key_name(static_cast<ImGuiKey>(chord & ~ImGuiMod_Mask_));
}

}  // namespace

const char* command_name(Command c) { return row_of(c).name; }

const char* key_text(Command c) {
    static const auto texts = [] {
        std::array<std::string, std::size(kCommands)> a;
        for (std::size_t i = 0; i < a.size(); ++i) a[i] = chord_text(kCommands[i].keys[0]);
        return a;
    }();
    return texts[static_cast<std::size_t>(c)].c_str();
}

const char* keys_text(Command c) {
    static const auto texts = [] {
        std::array<std::string, std::size(kCommands)> a;
        for (std::size_t i = 0; i < a.size(); ++i) {
            a[i] = chord_text(kCommands[i].keys[0]);
            if (kCommands[i].keys[1] != 0) a[i] += " / " + chord_text(kCommands[i].keys[1]);
        }
        return a;
    }();
    return texts[static_cast<std::size_t>(c)].c_str();
}

const char* with_keys(const char* pattern) {
    static std::unordered_map<const char*, std::string> made;
    const auto [it, fresh] = made.try_emplace(pattern);
    if (fresh) {
        const std::string_view text(pattern);
        std::string& out = it->second;
        for (std::size_t i = 0; i < text.size();) {
            const std::size_t end = text[i] == '{' ? text.find('}', i) : std::string_view::npos;
            if (end == std::string_view::npos) {
                out += text[i++];
                continue;
            }
            const std::string_view id = text.substr(i + 1, end - i - 1);
            const auto row = std::find_if(std::begin(kCommands), std::end(kCommands), [&](const CommandRow& r) { return id == r.id; });
            IM_ASSERT(row != std::end(kCommands));
            if (row != std::end(kCommands)) out += key_text(row->command);
            i = end + 1;
        }
    }
    return it->second.c_str();
}

bool menu_command(Command c, const char* help, bool enabled, const char* label) {
    const char* key = key_text(c);
    return ui::command(label ? label : command_name(c), *key ? key : nullptr, help, enabled);
}

void run_command(Command c) { row_of(c).run(); }

void run_shortcuts(bool locked) {
    // 入力欄で文字を打っているときは、入力欄の方が優先
    if (g.typing || ImGui::GetIO().WantTextInput) return;
    for (const CommandRow& r : kCommands) {
        if ((r.places != place::kAnywhere && (r.places & g.place) == 0) || (locked && !r.while_locked)) continue;
        for (const ImGuiKeyChord chord : r.keys) {
            if (chord == 0 || !ImGui::IsKeyChordPressed(chord)) continue;
            // メニューが開いている間、Ctrl・Alt の付かないキー (Space・Tab・文字) はメニューの操作に使う
            if (g.popup_open && !(chord & (ImGuiMod_Ctrl | ImGuiMod_Alt))) continue;
            if (!g.has_doc && !r.while_locked) continue;
            r.run();
            return;
        }
    }
}

bool is_alt_shortcut(wchar_t ch) {
    if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    ImGuiKey key = ImGuiKey_None;
    if (ch == L'[') key = ImGuiKey_LeftBracket;
    if (ch == L']') key = ImGuiKey_RightBracket;
    if (ch >= L'a' && ch <= L'z') key = static_cast<ImGuiKey>(ImGuiKey_A + (ch - L'a'));
    if (ch >= L'0' && ch <= L'9') key = static_cast<ImGuiKey>(ImGuiKey_0 + (ch - L'0'));
    if (key == ImGuiKey_None) return false;
    return std::any_of(std::begin(kCommands), std::end(kCommands), [&](const CommandRow& r) {
        return std::any_of(std::begin(r.keys), std::end(r.keys), [&](ImGuiKeyChord c) {
            return (c & ImGuiMod_Alt) && static_cast<ImGuiKey>(c & ~ImGuiMod_Mask_) == key;
        });
    });
}

}  // namespace scene3d::plugin::editor
