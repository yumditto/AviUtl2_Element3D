// 命令の表: キーで動く操作の名前・効く場所・初めのキー・実行する関数を、ここの 1 つの表にまとめる (M2-64。docs/code-map.md)
//
// キーの判定・メニューの右のキー・ボタンの説明は、どれも「今のキー」(初めのキー + エディタの設定で変えたもの) から読む。
// ほかのファイルにキーの名前を書かない (文の中に出すときは with_keys の {id})。変える画面は editor_preferences_keys.cpp。
// 命令を足すとき: editor_internal.hpp の Command と、下の kCommands に同じ並びで足す。
// 表に入れないもの: Esc・Enter、入力欄とメニューの中の操作、ドラッグ中の Shift・Ctrl・Alt、別の窓 (曲線・パス) の中だけのキー
#include "editor_internal.hpp"

#include <algorithm>

#include "key_input.hpp"

namespace scene3d::plugin::editor {

namespace {

struct CommandRow {
    Command command;
    const char* id;    // 設定のファイルと with_keys で使う名前。変えない
    const char* name;  // 画面に出す名前
    unsigned places;   // 効く場所 (place::)
    ChordPair keys;    // 初めのキー
    void (*run)();
    // 本体が再生・出力中でも行う (表示だけの命令)
    bool while_locked = false;
};

template <Workspace W>
void go_to_workspace() { set_workspace(W); }
template <GizmoMode M>
void pick_tool() { set_gizmo_tool(M); }

constexpr KeyChord key(KeyCode k) { return {k}; }
constexpr KeyChord ctrl(KeyCode k) { return {k, true}; }
constexpr KeyChord shift(KeyCode k) { return {k, false, true}; }
constexpr KeyChord ctrl_shift(KeyCode k) { return {k, true, true}; }
constexpr KeyChord alt(KeyCode k) { return {k, false, false, true}; }
constexpr unsigned kRanges = place::kObjects | place::kBottom;  // 出す範囲の操作は、タイムラインからも

constexpr CommandRow kCommands[] = {
    // 全体
    {Command::Play, "play", "再生と停止", place::kAnywhere, {key(KeyCode::Space)}, [] { g.playing ? stop_playback() : start_playback(); }},
    {Command::PlayAhead, "play_ahead", "範囲を先読みして再生", place::kAnywhere, {shift(KeyCode::Space)}, toggle_play_ahead},
    {Command::RangeStart, "range_start", "再生範囲の始めを今の時間に", place::kAnywhere, {key(KeyCode::B)}, [] { set_range_edge(true); }},
    {Command::RangeEnd, "range_end", "再生範囲の終わりを今の時間に", place::kAnywhere, {key(KeyCode::N)}, [] { set_range_edge(false); }},
    {Command::Undo, "undo", "元に戻す", place::kAnywhere, {ctrl(KeyCode::Z)}, [] { later(undo); }},
    {Command::Redo, "redo", "やり直す", place::kAnywhere, {ctrl(KeyCode::Y), ctrl_shift(KeyCode::Z)}, [] { later(redo); }},
    {Command::WideView, "wide_view", "視点を広げる", place::kAnywhere, {key(KeyCode::Tab)}, toggle_wide_view, true},
    {Command::LiveUpdate, "live_update", "本体に反映", place::kAnywhere, {}, [] { g.settings.live_update = !g.settings.live_update; }},
    {Command::WorkLayout, "work_layout", "レイアウト", place::kAnywhere, {}, go_to_workspace<Workspace::Layout>, true},
    {Command::WorkMaterial, "work_material", "質感", place::kAnywhere, {}, go_to_workspace<Workspace::Material>, true},
    {Command::WorkAnime, "work_anime", "アニメ", place::kAnywhere, {}, go_to_workspace<Workspace::Anime>, true},
    {Command::EditorSettings, "editor_settings", "エディタの設定", place::kAnywhere, {}, [] { g.settings_open = !g.settings_open; }, true},
    // 道具
    {Command::ToolSelect, "tool_select", "選択", place::kObjects, {key(KeyCode::Q)}, [] { set_gizmo_tool(std::nullopt); }},
    {Command::ToolMove, "tool_move", "移動", place::kObjects, {key(KeyCode::W)}, pick_tool<GizmoMode::Move>},
    {Command::ToolRotate, "tool_rotate", "回転", place::kObjects, {key(KeyCode::E)}, pick_tool<GizmoMode::Rotate>},
    {Command::ToolScale, "tool_scale", "拡大縮小", place::kObjects, {key(KeyCode::R)}, pick_tool<GizmoMode::Scale>},
    {Command::Snap, "snap", "スナップ", place::kAnywhere, {}, [] { g.snap_grid = !g.snap_grid; }},
    {Command::Magnet, "magnet", "吸着", place::kAnywhere, {}, [] { g.snap_objects = !g.snap_objects; }},
    {Command::Grid, "grid", "グリッド", place::kAnywhere, {}, [] { g.settings.view.grid = !g.settings.view.grid; }, true},
    {Command::OutputFrame, "output_frame", "出力の枠", place::kAnywhere, {}, [] {
         g.settings.view.frame = !g.settings.view.frame;
         g.view_dirty = true;
     }, true},
    {Command::CameraSwitch, "camera_switch", "カメラの切り替え", place::kAnywhere, {}, switch_camera},
    {Command::BackdropSwitch, "backdrop_switch", "プレビューの背景の切り替え", place::kAnywhere, {}, switch_backdrop, true},
    {Command::Solo, "solo", "ソロ表示", place::kAnywhere, {key(KeyCode::Slash)}, toggle_solo, true},
    // オブジェクト
    {Command::Add, "add", "追加", place::kObjects, {shift(KeyCode::A)}, [] { open_add_menu(); }},
    {Command::Duplicate, "duplicate", "複製", place::kObjects, {ctrl(KeyCode::D)}, duplicate_later},
    {Command::Split, "split", "分割", place::kObjects, {ctrl_shift(KeyCode::D)}, split_later},
    {Command::Copy, "copy", "コピー", place::kObjects, {ctrl(KeyCode::C)}, copy_selection},
    {Command::Paste, "paste", "貼り付け", place::kObjects, {ctrl(KeyCode::V)}, paste_later},
    {Command::Rename, "rename", "名前を変更", place::kObjects, {key(KeyCode::F2)}, rename_picked},
    {Command::SelectAll, "select_all", "全部を選ぶ", place::kObjects, {ctrl(KeyCode::A)}, select_all},
    {Command::Group, "group", "グループ化", place::kObjects, {ctrl(KeyCode::G)}, [] { group_later(); }},
    {Command::Ungroup, "ungroup", "グループ解除", place::kObjects, {ctrl_shift(KeyCode::G)}, ungroup_later},
    {Command::Delete, "delete", "削除", place::kObjects, {key(KeyCode::Delete)}, delete_later},
    // タイムライン ([ ] と Alt+[ ] は AE と同じ)
    {Command::SlideStart, "slide_start", "始めを今の時間へ", kRanges, {key(KeyCode::LeftBracket)}, [] { slide_picked_to_now(true); }},
    {Command::SlideEnd, "slide_end", "終わりを今の時間へ", kRanges, {key(KeyCode::RightBracket)}, [] { slide_picked_to_now(false); }},
    {Command::TrimStart, "trim_start", "始めを切る", kRanges, {alt(KeyCode::LeftBracket)}, [] { trim_picked(true); }},
    {Command::TrimEnd, "trim_end", "終わりを切る", kRanges, {alt(KeyCode::RightBracket)}, [] { trim_picked(false); }},
    {Command::DeleteKey, "delete_key", "キーを削除", place::kKeys, {key(KeyCode::Delete)}, delete_selected_key},
    {Command::PreviousKey, "previous_key", "前のキー", place::kAnywhere, {}, [] { go_to_key(false); }},
    {Command::NextKey, "next_key", "次のキー", place::kAnywhere, {}, [] { go_to_key(true); }},
    // 一覧 (質感・モデル)
    {Command::ItemRename, "item_rename", "名前を変更", place::kLibrary, {key(KeyCode::F2)}, rename_library_item},
    {Command::ItemDuplicate, "item_duplicate", "複製", place::kLibrary, {ctrl(KeyCode::D)}, duplicate_library_item},
    {Command::ItemCopy, "item_copy", "コピー", place::kLibrary, {ctrl(KeyCode::C)}, copy_library_item},
    {Command::ItemPaste, "item_paste", "貼り付け", place::kLibrary, {ctrl(KeyCode::V)}, paste_library_item},
    {Command::ItemDelete, "item_delete", "削除", place::kLibrary, {key(KeyCode::Delete)}, delete_library_item},
    // 右の設定のカード (モディファイア・文字アニメ)
    {Command::CardDelete, "card_delete", "削除", place::kCards, {key(KeyCode::Delete)}, [] {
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
            for (const KeyChord& c : kCommands[i].keys) {
                if (has_chord(kCommands[j].keys, c)) return false;
            }
        }
    }
    return true;
}
static_assert(table_ok(), "命令の表の並びか、キーの重なりを直す");
static_assert(std::size(kCommands) == static_cast<std::size_t>(kCommandCount));

const CommandRow& row_of(Command c) { return kCommands[static_cast<std::size_t>(c)]; }

// 今のキー。設定で変えたとき・キーボードの配列が変わったときに作り直す (build_keymap)
struct Shown {
    std::array<ImGuiKeyChord, kChordsPerCommand> chords{};  // 判定に使う形
    std::array<std::vector<std::string>, kChordsPerCommand> caps;  // キーの札 (「Ctrl」「D」)
    std::string first, all;  // key_text・keys_text
};
struct Keymap {
    std::vector<KeyCommand> table;  // 初めのキーは、今のキーボードの刻印に合わせてある
    std::vector<ChordPair> now;
    std::vector<Shown> shown;
    std::unordered_map<const char*, std::string> texts;  // with_keys で作った文
};
Keymap g_keys;

void build_keymap() {
    key_input::refresh_layout();
    g_keys.table.clear();
    for (const CommandRow& r : kCommands) {
        ChordPair initial = r.keys;
        for (KeyChord& c : initial) c.key = key_input::engraved_key(c.key);
        g_keys.table.push_back({r.id, r.places, initial});
    }
    g_keys.now = effective_keys(g_keys.table, g.settings.keys);
    g_keys.shown.assign(g_keys.table.size(), {});
    for (std::size_t i = 0; i < g_keys.table.size(); ++i) {
        Shown& s = g_keys.shown[i];
        for (std::size_t k = 0; k < kChordsPerCommand; ++k) {
            const KeyChord& c = g_keys.now[i][k];
            if (!c) break;
            s.chords[k] = key_input::imgui_chord(c);
            s.caps[k] = chord_caps(c);
            s.all += (k > 0 ? " / " : "") + chord_text(c);
        }
        s.first = chord_text(g_keys.now[i][0]);
    }
    g_keys.texts.clear();
}

const Keymap& keymap() {
    if (g_keys.table.empty()) build_keymap();
    return g_keys;
}
const Shown& shown_of(Command c) { return keymap().shown[static_cast<std::size_t>(c)]; }

// ギズモのドラッグ中に、量を打つのに使うキー (editor_gizmo.cpp の read_typed_number)
bool types_amount(const KeyChord& c) {
    if (c.ctrl || c.alt) return false;
    if ((c.key >= KeyCode::D0 && c.key <= KeyCode::D9) || (c.key >= KeyCode::Num0 && c.key <= KeyCode::NumAdd)) return true;
    static constexpr KeyCode kSigns[] = {KeyCode::Minus,  KeyCode::Equal, KeyCode::Semicolon, KeyCode::Quote,
                                         KeyCode::Period, KeyCode::Slash, KeyCode::Backspace};
    return std::find(std::begin(kSigns), std::end(kSigns), c.key) != std::end(kSigns);
}

//---------------------------------------------------------------------
//	割り当てるキーを待つ (エディタの設定)
//---------------------------------------------------------------------
struct Waiting {
    bool on = false;
    CaughtKey caught;
};
Waiting g_wait;
WPARAM g_eaten = 0;      // 受け取ったキー。離すまでの繰り返しを、画面にも本体にも渡さない (Esc で窓が閉じる・Space で再生が始まる、を防ぐ)
bool g_alt_ours = false;  // 最後に押した Alt の組み合わせに、命令がある

const char* refusal(WPARAM vk, const KeyChord& chord, bool windows_key) {
    if (windows_key) return "Windows キーは Windows が使うので、登録できません";
    if (chord.alt && vk == VK_F4) return "Alt+F4 は窓を閉じるキーなので、登録できません";
    if (chord.alt && vk == VK_TAB) return "Alt+Tab は窓の切り替えなので、登録できません";
    if (vk == VK_RETURN) return "Enter は決定のキーなので、登録できません";
    if (key_input::is_ime_key(vk)) return "日本語入力のキーは、登録できません";
    return chord ? nullptr : "このキーは登録できません";
}

void catch_key(WPARAM vk, LPARAM lparam) {
    CaughtKey& c = g_wait.caught;
    if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU) return;  // 押している間、画面に出す (held_modifiers)
    c = {};
    g_eaten = vk;
    if (vk == VK_ESCAPE) {
        c.cancelled = true;
        return;
    }
    KeyChord chord = key_input::held_modifiers();
    chord.key = key_input::key_of_message(vk, lparam);
    const bool windows_key = vk == VK_LWIN || vk == VK_RWIN || ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) != 0;
    c.refused = refusal(vk, chord, windows_key);
    if (!c.refused) c.chord = chord;
}

bool has_command(const KeyChord& chord) {
    return chord && std::any_of(keymap().now.begin(), keymap().now.end(), [&](const ChordPair& p) { return has_chord(p, chord); });
}

}  // namespace

std::vector<std::string> chord_caps(const KeyChord& chord) {
    std::vector<std::string> caps;
    if (chord.ctrl) caps.push_back("Ctrl");
    if (chord.shift) caps.push_back("Shift");
    if (chord.alt) caps.push_back("Alt");
    if (chord) caps.push_back(key_input::key_label(chord.key));
    return caps;
}

std::string chord_text(const KeyChord& chord) {
    std::string s;
    for (const std::string& cap : chord_caps(chord)) s += (s.empty() ? "" : "+") + cap;
    return s;
}

const char* command_name(Command c) { return row_of(c).name; }
unsigned command_places(Command c) { return row_of(c).places; }
const char* key_text(Command c) { return shown_of(c).first.c_str(); }
const char* keys_text(Command c) { return shown_of(c).all.c_str(); }
const std::vector<std::string>& key_caps(Command c, std::size_t slot) { return shown_of(c).caps[slot]; }

const char* with_keys(const char* pattern) {
    keymap();
    const auto [it, fresh] = g_keys.texts.try_emplace(pattern);
    if (fresh) {
        it->second = expand_key_text(pattern, [](std::string_view id) -> CommandText {
            const auto row = std::find_if(std::begin(kCommands), std::end(kCommands), [&](const CommandRow& r) { return id == r.id; });
            IM_ASSERT(row != std::end(kCommands));
            if (row == std::end(kCommands)) return {};
            return {row->name, key_text(row->command)};
        });
    }
    return it->second.c_str();
}

bool menu_command(Command c, const char* help, bool enabled, const char* label) {
    const char* text = key_text(c);
    return ui::command(label ? label : command_name(c), *text ? text : nullptr, help, enabled);
}

void run_command(Command c) { row_of(c).run(); }

std::span<const KeyCommand> key_table() { return keymap().table; }
std::span<const ChordPair> keys_now() { return keymap().now; }

void rebuild_keymap() {
    build_keymap();
    request_frame();
}
void set_key_changes(KeyChanges changes) {
    g.settings.keys = std::move(changes);
    rebuild_keymap();
}

void run_shortcuts(bool locked) {
    // 入力欄で文字を打っているときは、入力欄の方が優先
    if (g.typing || g_wait.on || ImGui::GetIO().WantTextInput) return;
    const bool amount = g.gizmo_dragging || g.letter_dragging;
    for (const CommandRow& r : kCommands) {
        if ((r.places != place::kAnywhere && (r.places & g.place) == 0) || (locked && !r.while_locked)) continue;
        const Shown& s = shown_of(r.command);
        for (std::size_t k = 0; k < kChordsPerCommand; ++k) {
            const ImGuiKeyChord chord = s.chords[k];
            if (chord == 0 || !ImGui::IsKeyChordPressed(chord)) continue;
            if (amount && types_amount(keymap().now[static_cast<std::size_t>(r.command)][k])) continue;
            // メニューが開いている間、Ctrl・Alt の付かないキー (Space・Tab・文字) はメニューの操作に使う
            if (g.popup_open && !(chord & (ImGuiMod_Ctrl | ImGuiMod_Alt))) continue;
            if (!g.has_doc && !r.while_locked) continue;
            r.run();
            return;
        }
    }
}

void wait_for_key() { g_wait = {true, {}}; }
void stop_waiting_key() { g_wait = {}; }
CaughtKey take_caught_key() { return std::exchange(g_wait.caught, {}); }

KeyRoute route_key_message(UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            const bool repeated = (lparam & (1 << 30)) != 0;
            if (g_eaten != 0 && wparam == g_eaten && repeated) return KeyRoute::Nobody;
            g_eaten = 0;
            if (g_wait.on) {
                if (!repeated) catch_key(wparam, lparam);
                request_frame();
                return KeyRoute::Nobody;
            }
            KeyChord chord = key_input::held_modifiers();
            chord.key = key_input::key_of_message(wparam, lparam);
            g_alt_ours = chord.alt && has_command(chord);
            // F10 は、本体のメニューを開くキーでもある
            return wparam == VK_F10 && !chord.alt && has_command(chord) ? KeyRoute::ImGuiOnly : KeyRoute::Everyone;
        }
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            const bool eaten = g_eaten != 0 && wparam == g_eaten;
            if (eaten) g_eaten = 0;
            if (g_wait.on) request_frame();  // 押している Ctrl などの表示
            return eaten || g_wait.on ? KeyRoute::ImGuiOnly : KeyRoute::Everyone;
        }
        case WM_CHAR:
        case WM_DEADCHAR:
            return g_wait.on || g_eaten != 0 ? KeyRoute::Nobody : KeyRoute::Everyone;
        case WM_SYSCHAR:
        case WM_SYSDEADCHAR:
            // 命令のある Alt の組み合わせで、本体のメニューを開かない・音を鳴らさない
            return g_wait.on || g_eaten != 0 || g_alt_ours ? KeyRoute::Nobody : KeyRoute::Everyone;
        case WM_SYSCOMMAND:
            return (wparam & 0xFFF0) == SC_KEYMENU && (g_wait.on || (lparam != 0 && g_alt_ours)) ? KeyRoute::Nobody : KeyRoute::Everyone;
        case WM_KILLFOCUS:
            g_eaten = 0;
            // Alt+Tab は Windows が先に受け取るので、窓を離れたことで知る
            if (g_wait.on && (GetKeyState(VK_MENU) & 0x8000) != 0) g_wait.caught = {std::nullopt, false, refusal(VK_TAB, {KeyCode::Tab, false, false, true}, false)};
            return KeyRoute::Everyone;
        case WM_SETFOCUS:
        case WM_INPUTLANGCHANGE:
            if (key_input::refresh_layout()) rebuild_keymap();
            return KeyRoute::Everyone;
        default:
            return KeyRoute::Everyone;
    }
}

}  // namespace scene3d::plugin::editor
