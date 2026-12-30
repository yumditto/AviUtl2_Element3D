// 「エディタの設定」の「ショートカットキー」のページ: 命令の一覧・探す・割り当てる・ファイルの書き出しと読み込み (M2-70。docs/code-map.md)
//
// 命令の表とキーの受け取りは editor_keymap.cpp、重なりの判定と変え方は core (key_bindings.hpp)、行の部品は ui_keys.cpp。
// 値は g.settings.keys (初めから変えた命令だけ)。変えるのは、画面を描き終わってから (later)
#include "editor_internal.hpp"

#include <algorithm>

#include "common.hpp"
#include "key_input.hpp"
#include "scene3d/text_search.hpp"

namespace scene3d::plugin::editor {

namespace {

const wchar_t* const kKeyFileFilter = L"ショートカットキー (*.json)\0*.json\0すべてのファイル (*.*)\0*.*\0";

// 一覧のまとまり。first から、次のまとまりの first の手前まで (並びは Command と同じ)
struct Group {
    const char* name;
    Command first;
    unsigned places;  // 題の右に出す効く場所。違う行だけ、行に出す
};
constexpr Group kGroups[] = {
    {"全体", Command::Play, place::kAnywhere},
    {"道具", Command::ToolSelect, place::kObjects},
    {"視点", Command::Grid, place::kAnywhere},
    {"オブジェクト", Command::Add, place::kObjects},
    {"タイムライン", Command::SlideStart, place::kObjects | place::kBottom},
    {"質感・モデルの一覧", Command::ItemRename, place::kLibrary},
    {"右の設定のカード", Command::CardDelete, place::kCards},
};

const char* place_name(unsigned places) {
    switch (places) {
        case place::kAnywhere: return "どこでも";
        case place::kObjects: return "一覧・視点";
        case place::kObjects | place::kBottom: return "一覧・視点・下の区画";
        case place::kKeys: return "タイムラインのキー";
        case place::kLibrary: return "選んだマス";
        case place::kCards: return "選んだカード";
        default: return "";
    }
}

struct KeysPage {
    std::string query;
    bool changed_only = false;
    std::optional<KeyChord> find;  // 「キーで探す」で押したキー
    // キーを待っている間
    enum class Wait { None, Find, Assign } wait = Wait::None;
    KeyRequest request;                // Assign: 変える命令と、付けたいキー
    std::size_t slot = 0;              // 変える欄
    std::vector<std::size_t> others;   // 重なった命令 (空でなければ、答えを待っている)
    const char* refused = nullptr;     // 登録できないキーの理由
    ImVec2 wait_min{}, wait_max{};     // 待っている所 (この外を押したらやめる)
    bool reveal = false;               // 答えのボタンが見える所まで流す
    // 右クリックのメニュー
    std::size_t menu = 0;
    // 下に出す知らせと、その前のキー (「取り消し」)
    std::string message;
    bool failed = false;
    bool undoable = false;
    KeyChanges before;
};
KeysPage p;

// よく見る命令だけ、画面のボタンと同じアイコンを付ける
const ui::Icon* icon_of(Command c) {
    using ui::Icon;
    static const std::pair<Command, Icon> kIcons[] = {
        {Command::Play, Icon::Play},           {Command::Undo, Icon::Undo},           {Command::Redo, Icon::Redo},
        {Command::WideView, Icon::Expand},     {Command::EditorSettings, Icon::Sliders}, {Command::ToolSelect, Icon::Select},
        {Command::ToolMove, Icon::Move},       {Command::ToolRotate, Icon::Rotate},   {Command::ToolScale, Icon::Scale},
        {Command::Snap, Icon::Snap},           {Command::Magnet, Icon::Magnet},       {Command::Grid, Icon::FloorGrid},
        {Command::OutputFrame, Icon::ViewFrame}, {Command::CameraSwitch, Icon::Camera}, {Command::BackdropSwitch, Icon::Picture},
        {Command::Solo, Icon::Solo},
        {Command::Add, Icon::Plus},            {Command::Group, Icon::Folder},        {Command::Delete, Icon::Trash},
        {Command::DeleteKey, Icon::Trash},     {Command::PreviousKey, Icon::PreviousKey}, {Command::NextKey, Icon::NextKey},
        {Command::ItemDelete, Icon::Trash},    {Command::CardDelete, Icon::Trash},
    };
    const auto it = std::find_if(std::begin(kIcons), std::end(kIcons), [c](const auto& i) { return i.first == c; });
    return it != std::end(kIcons) ? &it->second : nullptr;
}

Command command_at(std::size_t index) { return static_cast<Command>(index); }

const Group& group_of(std::size_t index) {
    const Group* found = std::begin(kGroups);
    for (const Group& g_ : kGroups) {
        if (static_cast<std::size_t>(g_.first) <= index) found = &g_;
    }
    return *found;
}

// 一覧に出す名前。作業は、名前だけだと何のことか分からない
std::string row_name(std::size_t index) {
    const Command c = command_at(index);
    const bool work = c == Command::WorkLayout || c == Command::WorkMaterial || c == Command::WorkAnime;
    return (work ? "作業の切り替え: " : "") + std::string(command_name(c));
}
// 文の中の名前。同じ名前の命令があれば、まとまりの名前を添える
std::string quoted_name(std::size_t index) {
    const std::string name = row_name(index);
    for (std::size_t i = 0; i < key_table().size(); ++i) {
        if (i != index && row_name(i) == name) return "「" + name + "」(" + group_of(index).name + ")";
    }
    return "「" + name + "」";
}

std::string pair_text(const ChordPair& keys) {
    std::string s;
    for (const KeyChord& c : keys) {
        if (c) s += (s.empty() ? "" : " / ") + chord_text(c);
    }
    return s.empty() ? "なし" : s;
}

const ChordPair& initial_of(std::size_t index) { return key_table()[index].initial; }
bool is_changed(std::size_t index) { return keys_now()[index] != initial_of(index); }

//---------------------------------------------------------------------
//	変える
//---------------------------------------------------------------------
void stop_waiting() {
    if (p.wait == KeysPage::Wait::None) return;
    p.wait = KeysPage::Wait::None;
    p.others.clear();
    p.refused = nullptr;
    stop_waiting_key();
}

void start_waiting(KeysPage::Wait what) {
    stop_waiting();
    p.wait = what;
    p.wait_min = p.wait_max = ImVec2();
    wait_for_key();
}

void start_assign(std::size_t index, std::size_t slot) {
    start_waiting(KeysPage::Wait::Assign);
    p.request = {index, keys_now()[index]};
    p.slot = slot;
}

// changes に替える。message があれば、「取り消し」と一緒に下へ出す
void set_changes(KeyChanges changes, std::string message = {}) {
    later([changes = std::move(changes), message = std::move(message)]() mutable {
        p.undoable = !message.empty();
        p.before = g.settings.keys;
        p.message = std::move(message);
        p.failed = false;
        set_key_changes(std::move(changes));
    });
}

void apply_request(KeyConflictFix fix) {
    std::string message;
    for (const std::size_t i : p.others) message += (message.empty() ? "" : "・") + quoted_name(i);
    if (!message.empty()) message += fix == KeyConflictFix::Swap ? "とキーを入れ替えました" : "からキーを外しました";
    set_changes(apply_key_request(key_table(), g.settings.keys, p.request, fix), std::move(message));
    stop_waiting();
}

// 変えてみる。重なる命令があれば、答えを待つ
void ask(const KeyRequest& request) {
    p.refused = nullptr;
    p.request = request;
    p.request.wanted = tidy_chords(request.wanted);
    p.others = key_conflicts(key_table(), keys_now(), p.request);
    if (!p.others.empty()) {
        p.reveal = true;
    } else if (p.request.wanted == keys_now()[request.index]) {
        stop_waiting();
    } else {
        apply_request(KeyConflictFix::Take);
    }
}

void take_key() {
    if (p.wait == KeysPage::Wait::None) return;
    const CaughtKey key = take_caught_key();
    if (key.cancelled) return stop_waiting();
    if (key.refused) {
        p.refused = key.refused;
        p.others.clear();
        p.reveal = true;
    }
    if (!key.chord) return;
    if (p.wait == KeysPage::Wait::Find) {
        p.find = key.chord;
        stop_waiting();
    } else {
        ChordPair wanted = keys_now()[p.request.index];
        wanted[p.slot] = *key.chord;
        ask({p.request.index, wanted});
    }
}

//---------------------------------------------------------------------
//	ファイル
//---------------------------------------------------------------------
void say(std::string message, bool failed) {
    p.message = std::move(message);
    p.failed = failed;
    p.undoable = false;
    request_frame();
}

void export_later() {
    later([] {
        std::wstring path;
        if (!choose_save_path(g.hwnd, L"ショートカットキーの書き出し", kKeyFileFilter, L"json", L"scene3d_keys.json", path)) return;
        const bool ok = write_file_atomic(path, write_key_file(g.settings.keys));
        say((ok ? "書き出しました: " : "書き出せません: ") + to_utf8(file_name_of(path)), !ok);
    });
}

void import_later() {
    later([] {
        std::wstring path;
        if (!choose_open_path(g.hwnd, L"ショートカットキーの読み込み", kKeyFileFilter, path)) return;
        std::string text;
        const std::string name = to_utf8(file_name_of(path));
        if (!read_file_bytes(path, text)) return say("ファイルを読めません: " + name, true);
        std::optional<KeyChanges> keys = read_key_file(text);
        if (!keys) return say("ショートカットキーのファイルではありません: " + name, true);
        set_changes(std::move(*keys), "読み込みました: " + name);
    });
}

//---------------------------------------------------------------------
//	画面
//---------------------------------------------------------------------
// 押しているキー (「Ctrl+」)。何も押していなければ空
std::string held_text() {
    const KeyChord held = key_input::held_modifiers();
    std::string s;
    for (const std::string& cap : chord_caps(held)) s += cap + "+";
    return s;
}

void draw_find_row() {
    static constexpr const char* kFind = "キーで探す";
    static constexpr const char* kChanged = "変えたものだけ";
    const bool waiting = p.wait == KeysPage::Wait::Find;
    const std::string held = waiting ? held_text() : std::string(), found = p.find ? chord_text(*p.find) : std::string();
    const float gap = ui::px(ui::space::s), switch_w = ui::check_width(kChanged);
    const float find_w = waiting ? ui::key_field_width(held.c_str()) : ui::menu_chip_width(p.find ? found.c_str() : kFind);
    const float room = ImGui::GetContentRegionAvail().x - find_w - switch_w - gap * 2.0f;
    ui::search_input("##query", &p.query, "命令の名前で探す", std::max(room, ui::px(ui::kMinArea) * 2.0f));
    ui::same_line_or_wrap(find_w, gap);
    if (waiting) {
        ui::key_field("##find", held.c_str());
        p.wait_min = ImGui::GetItemRectMin();
        p.wait_max = ImGui::GetItemRectMax();
        ui::help("探したいキーを押します。Esc でやめます");
    } else if (p.find) {
        const ui::MenuCell chip{ui::Icon::Close, ui::color::text, found.c_str(), "このキーの絞り込みをやめます", true};
        if (ui::menu_chip("##found", chip, find_w)) p.find.reset();
    } else {
        const ui::MenuCell chip{ui::Icon::Keyboard, ui::color::text_weak, kFind, "押してからキーを押すと、そのキーの付いた命令だけを出します"};
        if (ui::menu_chip("##start", chip, find_w)) {
            start_waiting(KeysPage::Wait::Find);
        }
    }
    ui::same_line_or_wrap(switch_w, gap);
    ui::check_inline(kChanged, &p.changed_only, "初めのキーから変えた命令だけを出します (左に青い点の付いた行)");
    if (waiting && p.refused) ui::warn(p.refused);
}

// 重なりの答え・登録できない理由
void draw_answers() {
    if (p.refused) {
        ui::key_answers(p.refused, nullptr, 0);
        return;
    }
    const std::size_t other = p.others.front();
    std::string keys;
    for (const KeyChord& c : p.request.wanted) {
        if (c && std::any_of(p.others.begin(), p.others.end(), [&](std::size_t i) { return has_chord(keys_now()[i], c); })) {
            keys += (keys.empty() ? "" : "・") + chord_text(c);
        }
    }
    const std::string more = p.others.size() > 1 ? "と、ほか " + std::to_string(p.others.size() - 1) + " つ" : "";
    const std::string text = keys + " は" + quoted_name(other) + more + "に付いています";
    const std::optional<std::size_t> blocker = key_swap_blocker(key_table(), keys_now(), p.request);
    const ChordPair& now = keys_now()[p.request.index];
    KeyChord given;  // 相手に渡すキー
    for (const KeyChord& c : now) {
        if (c && !has_chord(p.request.wanted, c)) given = c;
    }
    const std::string swap = !blocker                          ? "相手には、代わりに " + chord_text(given) + " を付けます"
                             : *blocker == p.request.index ? "この命令から相手に渡すキーが 1 つに決まらないので、入れ替えられません"
                                                               : "相手に渡す " + chord_text(given) + " が" + quoted_name(*blocker) + "と重なるので、入れ替えられません";
    const std::string take = "相手から " + keys + " を外して、この命令に付けます";
    const ui::KeyAnswer answers[] = {
        {"入れ替える", swap.c_str(), !blocker},
        {"相手から外す", take.c_str()},
        {"やめる", "何も変えません (Esc でも同じ)"},
    };
    switch (ui::key_answers(text.c_str(), answers, static_cast<int>(std::size(answers)))) {
        case 0: apply_request(KeyConflictFix::Swap); break;
        case 1: apply_request(KeyConflictFix::Take); break;
        case 2: stop_waiting(); break;
        default: break;
    }
}

void draw_row(std::size_t index) {
    const Command c = command_at(index);
    const bool waiting = p.wait == KeysPage::Wait::Assign && p.request.index == index;
    const std::string name = row_name(index);
    ui::KeyRow row;
    row.name = name.c_str();
    row.icon = icon_of(c);
    row.changed = is_changed(index);
    const std::string initial = "初めは " + pair_text(initial_of(index));
    if (row.changed) row.note = initial.c_str();
    else if (command_places(c) != group_of(index).places) row.note = place_name(command_places(c));
    for (std::size_t k = 0; k < kChordsPerCommand; ++k) row.keys[k] = &key_caps(c, k);
    std::string caught;
    if (waiting) {
        const bool answer = !p.others.empty() || p.refused != nullptr;
        row.waiting = static_cast<int>(p.slot);
        row.note = "Esc でやめる";
        row.joined = answer;
        caught = held_text();
        if (caught.empty() && !p.others.empty()) caught = chord_text(p.request.wanted[p.slot]);
        row.caught = caught.c_str();
    }
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const ui::KeyRowResult got = ui::key_row(name.c_str(), row);
    if (got.pressed >= 0) start_assign(index, static_cast<std::size_t>(got.pressed));
    if (got.menu) {
        stop_waiting();
        p.menu = index;
        ui::open_menu("##key_menu");
    }
    // 上で待つのをやめた・別の行に移ったなら、答えは出さない
    if (!waiting || p.wait != KeysPage::Wait::Assign || p.request.index != index) return;
    if (row.joined) draw_answers();
    if (std::exchange(p.reveal, false)) ui::keep_item_visible();
    p.wait_min = from;
    p.wait_max = ImVec2(from.x + width, ImGui::GetCursorScreenPos().y);
}

void draw_key_menu() {
    if (!ui::begin_menu("##key_menu")) return;
    const ChordPair now = keys_now()[p.menu];
    if (!now[1] && ui::command(now[0] ? "キーを追加" : "キーを付ける", nullptr, "1 つの命令に 2 つまで付けられます")) start_assign(p.menu, now[0] ? 1 : 0);
    for (std::size_t k = 0; k < kChordsPerCommand; ++k) {
        if (!now[k]) continue;
        const std::string label = chord_text(now[k]) + " を外す";
        if (!ui::command(label.c_str())) continue;
        KeyRequest request{p.menu, now};
        request.wanted[k] = {};
        ask(request);
    }
    ui::menu_separator();
    const std::string initial = pair_text(initial_of(p.menu));
    if (ui::command("初めに戻す", initial.c_str(), is_changed(p.menu) ? "この命令のキーだけを、初めに戻します" : "初めのキーのままです", is_changed(p.menu))) {
        // 初めのキーをほかの命令が使っていれば、そのキーの欄を出して、行の下で答えを待つ
        const ChordPair wanted = initial_of(p.menu);
        const bool first_free = key_conflicts(key_table(), keys_now(), {p.menu, {wanted[0]}}).empty();
        start_assign(p.menu, first_free && wanted[1] ? 1 : 0);
        ask({p.menu, wanted});
    }
    ui::end_menu();
}

void draw_rows() {
    const SearchQuery query(p.query);
    bool any = false;
    for (std::size_t n = 0; n < std::size(kGroups); ++n) {
        const std::size_t first = static_cast<std::size_t>(kGroups[n].first);
        const std::size_t last = n + 1 < std::size(kGroups) ? static_cast<std::size_t>(kGroups[n + 1].first) : key_table().size();
        const SearchText group = query.empty() ? SearchText() : SearchText(kGroups[n].name);
        bool headed = false;
        for (std::size_t i = first; i < last; ++i) {
            // 割り当てている途中の行は、絞り込みに合わなくなっても出しておく
            if (p.wait != KeysPage::Wait::Assign || p.request.index != i) {
                if (p.changed_only && !is_changed(i)) continue;
                if (p.find && !has_chord(keys_now()[i], *p.find)) continue;
                if (!query.empty()) {
                    const SearchText name(row_name(i));
                    if (!query.match({&name, &group})) continue;
                }
            }
            if (!headed) ui::list_heading(kGroups[n].name, place_name(kGroups[n].places), any);
            headed = any = true;
            draw_row(i);
        }
    }
    if (any) return;
    ImGui::Dummy(ImVec2(0.0f, ui::px(ui::space::xs)));
    if (p.find) ui::note((chord_text(*p.find) + " の付いた命令はありません" + (p.changed_only || !query.empty() ? " (ほかの絞り込みに合うものの中では)" : "")).c_str());
    else if (!query.empty()) ui::note(("「" + p.query + "」に合う命令はありません").c_str());
    else ui::note("変えた命令はありません");
}

void draw_footer() {
    if (!p.message.empty()) {
        if (p.failed) ui::warn_inline(p.message.c_str());
        else ui::note_inline("%s", p.message.c_str());
        if (p.undoable) {
            ui::same_line_button("取り消し");
            if (ui::small_button("取り消し", "変える前のキーに戻します")) set_changes(p.before);
        }
    }
    if (ui::button("書き出し", "変えたキーをファイルに保存します (別の PC へ持って行くとき)")) export_later();
    ImGui::SameLine();
    if (ui::button("読み込み", "書き出したファイルのキーに替えます。今のキーは残りません (直後なら取り消せます)")) import_later();
    static constexpr const char* kReset = "全部を初めに戻す";
    const bool changed = std::any_of(key_table().begin(), key_table().end(), [](const KeyCommand& c) { return g.settings.keys.contains(c.id); });
    ui::same_line_button(kReset);
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ui::button_width(kReset), ImGui::GetCursorPosX()));
    ui::begin_disabled(!changed);
    if (ui::button(kReset, changed ? "全部の命令を、初めのキーに戻します (直後なら取り消せます)" : "どれも初めのキーです")) {
        stop_waiting();
        set_changes(reset_key_changes(key_table(), g.settings.keys), "全部を初めのキーに戻しました");
    }
    ui::end_disabled();
}

// 待っている所の外を押したら、やめる (一覧を流す棒は別)
void cancel_by_click(float scrollbar_x) {
    if (p.wait == KeysPage::Wait::None || p.wait_max.x <= p.wait_min.x) return;
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsMouseClicked(ImGuiMouseButton_Right)) return;
    if (ImGui::IsMouseHoveringRect(p.wait_min, p.wait_max, false)) return;
    const float x = ImGui::GetIO().MousePos.x;
    if (x >= scrollbar_x && x < scrollbar_x + ImGui::GetStyle().ScrollbarSize) return;
    stop_waiting();
}

}  // namespace

void draw_keys_page() {
    take_key();
    const ImGuiStyle& style = ImGui::GetStyle();
    cancel_by_click(ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x - style.ScrollbarSize);
    draw_find_row();
    const float footer = (p.message.empty() ? 0.0f : ImGui::GetFrameHeightWithSpacing()) + ImGui::GetFrameHeight() + style.ItemSpacing.y;
    ImGui::BeginChild("##keys", ImVec2(0.0f, std::max(ImGui::GetContentRegionAvail().y - footer, ui::px(ui::kMinArea))));
    draw_rows();
    draw_key_menu();
    ImGui::EndChild();
    draw_footer();
}

void leave_keys_page() {
    stop_waiting();
    p.message.clear();
    p.undoable = false;
}

}  // namespace scene3d::plugin::editor
