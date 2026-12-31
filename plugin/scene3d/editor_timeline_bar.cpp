// タイムラインの上の行: 左 = 下の区画のタブ、中央 = 前のキー・再生・次のキー・時間、右 = 選んだキーの設定 (M2-69。docs/code-map.md)
//
// 置き場所は core の layout_timeline_bar が決める。右に並べきれないときは、キーの設定を 1 つのボタンにまとめる
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>

#include "scene3d/keyframe_edit.hpp"
#include "scene3d/timeline_layout.hpp"

namespace scene3d::plugin::editor {

namespace {

//---------------------------------------------------------------------
//	中央: 再生と時間
//---------------------------------------------------------------------
// 時間を本体のカーソルに合わせられないときの知らせ
struct HostNote {
    const char* text = nullptr;
    const char* help = nullptr;
};
HostNote host_note() {
    if (!g.has_host_time) return {"本体と未連動", "本体のプレビューにこのオブジェクトが出ると、本体のカーソルに合わせます"};
    if (g.host_time.mode == TimeMode::Direct) {
        return {"直接指定", "本体の「時間の指定」が直接指定なので、ここで時間を動かしても、本体のカーソルは動きません"};
    }
    return {};
}

// 中央の部品の大きさ。時間の幅は、桁が変わっても隣が動かないように広めに取る
struct Transport {
    float button = ui::px(ui::kFrameHeight), gap = ui::px(ui::space::xs), wide = ui::px(ui::space::m);
    float seconds_w = 0.0f, frames_w = 0.0f;
    char seconds[32], frames[48];

    Transport() {
        std::snprintf(seconds, sizeof(seconds), "%.2f 秒", g.time);
        std::snprintf(frames, sizeof(frames), "%lld フレーム", static_cast<long long>(std::llround(g.time * edit_fps())));
        ui::push_heading_font();
        seconds_w = std::max(ImGui::CalcTextSize(seconds).x, ImGui::CalcTextSize("00.00 秒").x);
        ui::pop_font();
        ui::push_note_font();
        frames_w = std::max(ImGui::CalcTextSize(frames).x, ImGui::CalcTextSize("0000 フレーム").x);
        ui::pop_font();
    }
    float width() const { return button * 3.0f + gap * 2.0f + wide + seconds_w + ui::px(ui::space::s) + frames_w; }
};

void draw_transport(const Transport& t, float x, float y) {
    const auto put = [&](int i) { ImGui::SetCursorScreenPos(ImVec2(std::floor(x + (t.button + t.gap) * static_cast<float>(i)), y)); };
    const bool before = previous_key_time(g.scene, g.time, key_tolerance()).has_value();
    const bool after = next_key_time(g.scene, g.time, key_tolerance()).has_value();
    put(0);
    ui::begin_disabled(!before);
    if (ui::icon_button("##prev", ui::Icon::PreviousKey, command_name(Command::PreviousKey), keys_text(Command::PreviousKey), ui::ButtonLook::Plain,
                        before ? "前のキーの時間へ動きます" : "今の時間より前に、キーはありません", ui::kFrameHeight)) {
        run_command(Command::PreviousKey);
    }
    ui::end_disabled();
    put(1);
    const bool playable = g.playing || can_play();
    ui::begin_disabled(!playable);
    if (ui::icon_button("##play", g.playing ? ui::Icon::Stop : ui::Icon::Play, g.playing ? "停止" : "再生", keys_text(Command::Play),
                        ui::ButtonLook::Primary,
                        playable ? "エディタの中だけで再生します。止めた所へ本体のカーソルを合わせます。右クリックで先読み・繰り返し方・止め方" : "「設定」の「長さ」が 0 秒で、キーも無いので再生できません",
                        ui::kFrameHeight)) {
        run_command(Command::Play);
    }
    draw_play_menu();
    ui::end_disabled();
    put(2);
    ui::begin_disabled(!after);
    if (ui::icon_button("##next", ui::Icon::NextKey, command_name(Command::NextKey), keys_text(Command::NextKey), ui::ButtonLook::Plain,
                        after ? "次のキーの時間へ動きます" : "今の時間より後に、キーはありません", ui::kFrameHeight)) {
        run_command(Command::NextKey);
    }
    ui::end_disabled();
    // 今の時間 (秒は見出しの書体、フレームは薄く)
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cy = y + ImGui::GetFrameHeight() * 0.5f;
    x += t.button * 3.0f + t.gap * 2.0f + t.wide;
    const auto text = [&](const char* s, ImU32 col) {
        dl->AddText(ImVec2(std::floor(x), std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)), ImGui::GetColorU32(col), s);
        return ImGui::CalcTextSize(s).x;
    };
    ui::push_heading_font();
    x += text(t.seconds, ui::color::text) + ui::px(ui::space::s);
    ui::pop_font();
    ui::push_note_font();
    text(t.frames, ui::color::text_weak);
    ui::pop_font();
}

// 時間の右の、本体と合わせられない知らせ。文が入らなければ、印 (?) だけ
void draw_host_note(const HostNote& note, float x, float right, float y) {
    ui::push_note_font();
    const float text_w = ImGui::CalcTextSize(note.text).x;
    ui::pop_font();
    ImGui::SetCursorScreenPos(ImVec2(std::floor(x), y));
    ImGui::Dummy(ImVec2(0.0f, ImGui::GetFrameHeight()));
    if (x + text_w + ui::help_mark_width() + ui::px(ui::space::s) <= right) {
        ImGui::SameLine(0.0f, 0.0f);
        ui::note_inline("%s", note.text);
        ui::help(note.help);
    }
    ui::help_mark(note.help);
}

//---------------------------------------------------------------------
//	右: 選んだキーの設定
//---------------------------------------------------------------------
const char* const kLastKeyHelp = "最後のキーです (イージングは、次のキーまでの値の変わり方)";

struct SelectedKey {
    Track* track = nullptr;
    Key* key = nullptr;
    bool last = false;  // 最後のキー (次のキーが無いので、イージングは使わない)
};
SelectedKey selected_key() {
    Track* track = find_track(g.scene, g.key_target);
    if (!track || g.key_index < 0 || g.key_index >= static_cast<int>(track->keys.size())) {
        g.key_index = -1;
        return {};
    }
    return {track, &track->keys[static_cast<std::size_t>(g.key_index)], g.key_index + 1 >= static_cast<int>(track->keys.size())};
}

const char* reverse_help(const SelectedKey& sel) {
    return sel.last ? kLastKeyHelp : has_curve_shape(sel.key->ease) ? "イージングを前後に裏返す" : "ベジェ曲線・Elastic・Bounce で使えます";
}

void key_changed() {
    g.view_dirty = true;
    g.pending_commit = true;
}
// イージングを選んだ後: 形を変えられるものは、曲線の窓も開く
void ease_chosen(const Key& k) {
    if (has_curve_shape(k.ease)) open_curve_for_key();
    key_changed();
}

// 動き方の形を、四角 mn〜mx の中に描く (上下に行き過ぎる分も入るように、0〜1 を真ん中の 8 割に)
void draw_ease_shape(ImDrawList* dl, const EaseCurve& curve, ImVec2 mn, ImVec2 mx, ImU32 col, float line) {
    const float w = mx.x - mn.x, h = mx.y - mn.y;
    for (const ImVec2& p : ease_graph(curve, 32)) {
        dl->PathLineTo(ImVec2(mn.x + p.x * w, mx.y - (std::clamp(p.y, -0.1f, 1.1f) * 0.8f + 0.1f) * h));
    }
    dl->PathStroke(col, ImDrawFlags_None, line);
}

// 右に並べたとき: キーの時間・イージング・形の絵 (押すと曲線の窓)・反転・削除。イージングを替えても、並びは動かない
struct KeyRowSizes {
    float gap = ui::px(ui::space::s), combo = ImGui::GetFontSize() * ui::kEaseComboEm;
    float graph = ImGui::GetFrameHeight() * ui::kEaseGraphRatio, button = ui::px(ui::kFrameHeight);
    float time = 0.0f;
    char label[32] = "";

    explicit KeyRowSizes(const Key* k) {
        if (k) std::snprintf(label, sizeof(label), "キー %.2f 秒", k->t);
        ui::push_note_font();
        time = std::max(ImGui::CalcTextSize(label).x, ImGui::CalcTextSize("キー 00.00 秒").x);
        ui::pop_font();
    }
    float width() const { return time + combo + graph + ui::check_width("反転") + button + gap * 4.0f; }
};

// 形の絵。曲線の窓に出せるものは押せる
void ease_graph_button(const EaseCurve& curve, float width) {
    const float h = ImGui::GetFrameHeight();
    const bool usable = has_curve_window(curve.ease);
    const bool pressed = ImGui::InvisibleButton("##graph", ImVec2(width, h)) && usable;
    ui::help(usable ? (std::string(curve_window_name(curve.ease)) + "\n" + curve_window_help(curve.ease)).c_str() : curve_window_help(curve.ease));
    const bool hovered = usable && ImGui::IsItemHovered(), held = hovered && ImGui::IsItemActive();
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 back = !usable ? ui::color::frame : held ? ui::color::raised_active : hovered ? ui::color::raised_hover : ui::color::raised;
    dl->AddRectFilled(mn, mx, ImGui::GetColorU32(back), ui::px(ui::kRadiusFrame));
    const float pad = ui::px(ui::space::xs);
    draw_ease_shape(dl, curve, ImVec2(mn.x + pad * 1.5f, mn.y + pad), ImVec2(mx.x - pad * 1.5f, mx.y - pad), ImGui::GetColorU32(ui::color::accent),
                    ui::px(ui::kLineBold) * 0.75f);
    if (pressed) open_curve_for_key();
}

void draw_key_row(const SelectedKey& sel, const KeyRowSizes& size, float x, float y) {
    Key& k = *sel.key;
    ImGui::SetCursorScreenPos(ImVec2(std::floor(x), y));
    ui::note_inline("%s", size.label);
    x = std::floor(x + size.time + size.gap);
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ui::begin_disabled(sel.last);
    if (ui::begin_combo_width("##ease", ease_label(k.ease), size.combo)) {
        if (ease_menu_items(k.ease, kHoldKeyHelp)) ease_chosen(k);
        ui::end_combo();
    }
    ui::help(sel.last ? kLastKeyHelp : "このキーから次のキーまでのイージング");
    ImGui::SetCursorScreenPos(ImVec2(std::floor(x + size.combo + size.gap), y));
    ease_graph_button(sel.last ? EaseCurve{} : k, size.graph);
    ImGui::SameLine(0.0f, size.gap);
    ui::begin_disabled(!has_curve_shape(k.ease));
    if (ui::check_inline("反転", &k.reverse, reverse_help(sel))) key_changed();
    ui::end_disabled();
    ImGui::SameLine(0.0f, size.gap);
    ui::end_disabled();
    if (ui::icon_button("##delete_key", ui::Icon::Trash, command_name(Command::DeleteKey), keys_text(Command::DeleteKey), ui::ButtonLook::Plain,
                        "選んだキーを消します", ui::kFrameHeight)) {
        run_command(Command::DeleteKey);
    }
}

// 1 つのボタンにまとめたとき: 押すと、上に設定を開く。イージングは形の絵の格子から選ぶ
void draw_key_menu(const SelectedKey& sel, ImVec2 button_right_top) {
    ImGui::SetNextWindowPos(ImVec2(button_right_top.x, button_right_top.y - ui::px(ui::space::xs)), ImGuiCond_Always, ImVec2(1.0f, 1.0f));
    if (!ui::begin_panel_menu("##key_menu", ui::kKeyPopupWidth)) return;
    Key& k = *sel.key;
    char title[32];
    std::snprintf(title, sizeof(title), "キー %.2f 秒", k.t);
    ui::caption(title, cached_value_label(sel.track->target).c_str());
    const std::span<const Ease> eases = ease_menu();
    std::vector<ui::Choice> choices;
    for (const Ease e : eases) choices.push_back({ease_label(e), static_cast<int>(e)});
    ui::begin_disabled(sel.last);
    int value = static_cast<int>(k.ease);
    const auto draw = [&](ImDrawList* dl, int i, ImVec2 c, float size, ImU32 col) {
        EaseCurve shape = k;  // 選んでいるものは、編集した形のまま
        if (const Ease e = eases[static_cast<std::size_t>(i)]; e != k.ease) {
            shape = EaseCurve{};
            shape.ease = e;
        }
        const float w = size * 0.62f, h = size * 0.5f;
        draw_ease_shape(dl, shape, ImVec2(c.x - w, c.y - h), ImVec2(c.x + w, c.y + h), col, ui::icon_line(size));
    };
    if (ui::choice_grid("##ease", &value, choices.data(), static_cast<int>(choices.size()), 4, draw,
                        sel.last ? kLastKeyHelp : "このキーから次のキーまでのイージング")
            .changed) {
        k.ease = static_cast<Ease>(value);
        ease_chosen(k);
        if (has_curve_shape(k.ease)) ui::close_menu();  // 曲線の窓に重ならないように
    }
    ui::begin_disabled(!has_curve_shape(k.ease));
    ui::prop_row("反転", reverse_help(sel));
    if (ui::check("##reverse", &k.reverse).changed) key_changed();
    ui::end_disabled();
    ui::begin_disabled(!has_curve_window(k.ease));
    if (ui::button(curve_window_name(k.ease), curve_window_help(k.ease))) {
        open_curve_for_key();
        ui::close_menu();
    }
    ui::end_disabled();
    ui::end_disabled();
    ui::same_line_button("キーを削除");
    if (ui::button("キーを削除", with_keys("選んだキーを消します< ({delete_key})>"))) {
        ui::close_menu();
        run_command(Command::DeleteKey);
    }
    ui::end_panel_menu();
}

}  // namespace

void draw_timeline_bar(float tabs_right) {
    const ImVec2 pad = ImGui::GetStyle().WindowPadding, win = ImGui::GetWindowPos();
    const float x0 = win.x + pad.x, y = ImGui::GetItemRectMin().y, width = ImGui::GetWindowWidth() - pad.x * 2.0f;
    const float gap = ui::px(ui::space::l);
    const SelectedKey sel = selected_key();
    const Transport transport;
    const HostNote note = host_note();
    const KeyRowSizes keys(sel.key);
    const float mark = note.text ? ImGui::GetStyle().ItemInnerSpacing.x + ui::help_mark_width() : 0.0f;
    const TimelineBar at = layout_timeline_bar(width, tabs_right - x0, transport.width() + mark, keys.width(), ui::menu_button_width("キー ベジェ曲線"), gap);

    draw_transport(transport, x0 + at.center, y);
    if (note.text) draw_host_note(note, x0 + at.center + transport.width(), x0 + (sel.key ? at.keys - gap : width), y);
    if (sel.key && !at.keys_as_button) {
        draw_key_row(sel, keys, x0 + at.keys, y);
    } else if (sel.key && at.keys_width > ui::px(ui::kFrameHeight)) {
        const std::string button_text = std::string("キー ") + ease_label(sel.key->ease);
        ImGui::SetCursorScreenPos(ImVec2(std::floor(x0 + at.keys), y));
        if (ui::menu_button("##key", button_text.c_str(), at.keys_width, "選んだキーの設定", nullptr, "イージング・反転・曲線・削除")) ui::open_menu_below("##key_menu");
        draw_key_menu(sel, ImVec2(x0 + at.keys + at.keys_width, y));
    }
    ImGui::SetCursorScreenPos(ImVec2(x0, y + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y));
}

}  // namespace scene3d::plugin::editor
