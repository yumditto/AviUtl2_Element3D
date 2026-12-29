// 画面の枠: 上の帯・左の道具・区画の割り付けと境目・作業の切り替え・視点を広げる (M2-64。docs/code-map.md)
//
// 区画の四角は core の layout_editor (ImGui に頼らない) が決め、ここはその場所に並べるだけ。
// 並べ終わってから、キーの命令 (editor_keymap.cpp) を 1 回だけ行う
#include "editor_internal.hpp"

#include <algorithm>

#include "scene3d/preview_quality.hpp"

namespace scene3d::plugin::editor {

namespace {

constexpr ImGuiWindowFlags kFixed = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

// 区画の四角 (画面の座標、今の画面の px)
struct Area {
    ImVec2 min, max;
    ImVec2 size() const { return ImVec2(max.x - min.x, max.y - min.y); }
    bool empty() const { return max.x - min.x < 1.0f || max.y - min.y < 1.0f; }
};
// 端を 1 px 単位にそろえる (隣の区画との間に、すき間も重なりもできない)
Area to_area(const PanelRect& r) {
    const ImVec2 origin = ImGui::GetMainViewport()->WorkPos;
    const auto at = [](float v) { return std::round(ui::px(v)); };
    return {ImVec2(origin.x + at(r.x), origin.y + at(r.y)), ImVec2(origin.x + at(r.right()), origin.y + at(r.bottom()))};
}

// 区画は角を丸めず、すき間なく並べる。中に置く子の窓の見た目は変えない
void begin_panel(const char* id, const Area& area, ImU32 back, bool padded, ImGuiWindowFlags flags = ImGuiWindowFlags_None) {
    ImGui::SetCursorScreenPos(area.min);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, back);
    ImGui::BeginChild(id, area.size(), padded ? ImGuiChildFlags_AlwaysUseWindowPadding : ImGuiChildFlags_None, flags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

// この区画 (中の子の窓・開いたメニューも) にキーボードが向いていれば、キーの効く場所を where にする
void claim_place(unsigned where) {
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) g.place_now = where;
}

//---------------------------------------------------------------------
//	上の帯
//---------------------------------------------------------------------
constexpr const char* kPresetNames[kPreviewPresetCount] = {"軽い", "標準", "高品質"};
const char* const kPresetTexts[kPreviewPresetCount + 1] = {"プレビュー 軽い", "プレビュー 標準", "プレビュー 高品質", "プレビュー カスタム"};
const char* const kPreviewHelp = "エディタの視点と、本体のプレビューの描き方。軽くするほど速く動きます (出力は、一覧の「設定」の「出力の品質」)";

// プレビューのメニュー: 上に 3 つのまとめ、下に項目
void preview_menu(ImVec2 right_bottom) {
    ImGui::SetNextWindowPos(ImVec2(right_bottom.x - ui::px(ui::kPopupWidth), right_bottom.y + ui::px(ui::space::xs)));
    if (!ui::begin_panel_menu("##preview_menu")) return;
    RenderQuality& q = g.eval.render.preview;
    static constexpr ui::SegmentItem kItems[kPreviewPresetCount] = {
        {kPresetNames[0], nullptr, "細かい調整を軽く動かしたいとき"},
        {kPresetNames[1], nullptr, "新しいシーンの初めの値"},
        {kPresetNames[2], nullptr, "出力に近い見た目で確かめたいとき。重くなります"},
    };
    const std::optional<PreviewPreset> now = preview_preset_of(q);
    int cur = now ? static_cast<int>(*now) : -1;
    if (ui::segmented("##preset", &cur, kItems, kPreviewPresetCount, ImGui::GetContentRegionAvail().x)) {
        const RenderQuality before = q;
        apply_preview_preset(q, static_cast<PreviewPreset>(cur));
        if (!(before == q)) track(true);
    }
    if (!now) ui::note("カスタム (3 つのまとめのどれとも違う値です)");
    draw_quality_rows(q, false);
    ui::end_menu();
}

const char* const kWorkHelp[kWorkspaceCount] = {
    "物を置いて、形と見た目を決める。区画の大きさと下のタブは、作業ごとに覚えます",
    "下に質感の一覧を出す。区画の大きさと下のタブは、作業ごとに覚えます",
    "タイムラインを広く出す。区画の大きさと下のタブは、作業ごとに覚えます",
};
constexpr Command kWorkCommands[kWorkspaceCount] = {Command::WorkLayout, Command::WorkMaterial, Command::WorkAnime};

void workspace_switch(const TopBarLayout& at, float h, float tabs, float menu) {
    ImGui::SetCursorPos(ImVec2(std::floor(at.x), std::floor((h - ImGui::GetFrameHeight()) * 0.5f)));
    int cur = static_cast<int>(g.arrange.workspace);
    if (!at.as_menu) {
        ui::SegmentItem items[kWorkspaceCount];
        for (int i = 0; i < kWorkspaceCount; ++i) items[i] = {command_name(kWorkCommands[i]), keys_text(kWorkCommands[i]), kWorkHelp[i]};
        if (ui::segmented("##workspace", &cur, items, kWorkspaceCount, tabs)) set_workspace(static_cast<Workspace>(cur));
        return;
    }
    if (ui::menu_button("##workspace", command_name(kWorkCommands[cur]), menu, "作業の切り替え")) ui::open_menu("##workspace_menu");
    if (ui::begin_menu("##workspace_menu")) {
        for (int i = 0; i < kWorkspaceCount; ++i) {
            if (ui::command_check(command_name(kWorkCommands[i]), i == cur, kWorkHelp[i])) set_workspace(static_cast<Workspace>(i));
        }
        ui::end_menu();
    }
}

void draw_top_bar(const Area& area, bool locked) {
    begin_panel("##top_bar", area, ui::color::panel, false, kFixed);
    const float w = area.size().x, h = area.size().y, icon = std::floor(ui::px(ui::kIconButton));
    const float pad = ui::px(ui::space::s), near_gap = ui::px(ui::space::xs), wide_gap = ui::px(ui::space::l);
    const auto put = [&](float x, float item_h) { ImGui::SetCursorPos(ImVec2(std::floor(x), std::floor((h - item_h) * 0.5f))); };
    const bool editable = g.has_doc && !locked;

    // 左: 元に戻す・やり直す
    put(pad, icon);
    ui::begin_disabled(!editable || !g.history.can_undo());
    if (ui::icon_button("##undo", ui::Icon::Undo, command_name(Command::Undo), keys_text(Command::Undo))) run_command(Command::Undo);
    ui::end_disabled();
    put(pad + icon + near_gap, icon);
    ui::begin_disabled(!editable || !g.history.can_redo());
    if (ui::icon_button("##redo", ui::Icon::Redo, command_name(Command::Redo), keys_text(Command::Redo))) run_command(Command::Redo);
    ui::end_disabled();
    const float left = pad + icon * 2.0f + near_gap;

    // 右のまとまりの幅。とても狭い窓では「本体に反映」(エディタの設定にもある)、「プレビュー」の文字の順に省く
    const float frame_h = ImGui::GetFrameHeight();
    const float live_w = ui::check_width(command_name(Command::LiveUpdate)) + wide_gap;
    const float long_w = ui::menu_button_width(kPresetTexts[kPreviewPresetCount]), short_w = ui::menu_button_width("カスタム");
    const float icons_w = icon * 2.0f + near_gap + pad * 2.0f;
    const float tabs = std::floor(ui::px(ui::kTopSwitchWidth) * static_cast<float>(kWorkspaceCount));
    const float menu = ui::menu_button_width(command_name(Command::WorkLayout));
    const float room = w - left - menu - wide_gap * 2.0f;
    const bool show_live = live_w + long_w + icons_w <= room;
    const float preview_w = long_w + icons_w <= room ? long_w : short_w;
    const float right = (show_live ? live_w : 0.0f) + preview_w + icons_w;
    workspace_switch(layout_top_bar(w, left, right, tabs, menu, wide_gap), h, tabs, menu);

    // 右: 本体に反映・プレビュー・視点を広げる・エディタの設定
    float x = std::max(w - right, left);
    ui::begin_disabled(!editable);
    if (show_live) {
        put(x, frame_h);
        ui::check_inline(command_name(Command::LiveUpdate), &g.settings.live_update,
                         "オフ: 離したときに本体へ反映 (軽い)。オン: ドラッグ中も 0.15 秒ごとに反映");
        x += live_w;
    }
    const std::optional<PreviewPreset> preset = g.has_doc ? preview_preset_of(g.eval.render.preview) : std::nullopt;
    const int at = preset ? static_cast<int>(*preset) : kPreviewPresetCount;
    const char* const text = preview_w == long_w ? (g.has_doc ? kPresetTexts[at] : "プレビュー") : preset ? kPresetNames[at] : "カスタム";
    put(x, frame_h);
    if (ui::menu_button("##preview", text, preview_w, "プレビューの品質", nullptr, kPreviewHelp)) ui::open_menu("##preview_menu");
    if (editable) preview_menu(ImGui::GetItemRectMax());
    ui::end_disabled();
    x += preview_w + pad;
    const bool wide = g.arrange.view_wide;
    put(x, icon);
    ui::begin_disabled(!g.has_doc);
    if (ui::icon_button("##wide", wide ? ui::Icon::Shrink : ui::Icon::Expand, wide ? "元の広さに戻す" : command_name(Command::WideView),
                        keys_text(Command::WideView), wide ? ui::ButtonLook::On : ui::ButtonLook::Plain,
                        wide ? "一覧・右の設定・下の区画を出します (Esc でも戻ります)" : "一覧・右の設定・下の区画を隠します")) {
        toggle_wide_view();
    }
    ui::end_disabled();
    put(x + icon + near_gap, icon);
    if (ui::icon_button("##settings", ui::Icon::Sliders, command_name(Command::EditorSettings), keys_text(Command::EditorSettings),
                        g.settings_open ? ui::ButtonLook::On : ui::ButtonLook::Plain, "このエディタの見え方と使い方 (シーンには入りません)")) {
        run_command(Command::EditorSettings);
    }
    ImGui::EndChild();
}

//---------------------------------------------------------------------
//	左の道具
//---------------------------------------------------------------------
// スナップの刻み (スナップの右クリック)。ボタンの右に出す
void snap_steps_menu(ImVec2 button_min) {
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowWidth();
    ImGui::SetNextWindowPos(ImVec2(right + ui::px(ui::space::xs), button_min.y), ImGuiCond_Appearing);
    if (!ui::begin_panel_menu("##snap_steps")) return;
    static const GizmoSnap kDef;
    ui::note("スナップの刻み");
    ui::prop_row("位置", "移動のグリッドの間隔");
    ui::drag_number("##move", &g.snap_steps.move, {0.5f, 0.1f, 10000.0f, "%.1f", "px"}, kDef.move);
    ui::prop_row("角度", "回転の刻み");
    ui::drag_number("##angle", &g.snap_steps.angle, {0.5f, 0.1f, 360.0f, "%.1f", "°"}, kDef.angle);
    ui::prop_row("拡大率", "拡大縮小の刻み");
    ui::drag_number("##scale", &g.snap_steps.scale, {0.5f, 0.1f, 10000.0f, "%.1f", "%", 100.0f}, kDef.scale);
    ui::end_menu();
}

// list_button: 一覧を隠しているので、開くボタンを一番上に出す
void draw_tools(const Area& area, bool list_button) {
    begin_panel("##tools", area, ui::color::panel, false, kFixed);
    // 高さに入りきらなければ、ボタンを小さくする
    constexpr float kGap = ui::space::xs, kGroup = ui::space::s, kPad = ui::space::s;
    const float size = tool_button_size(area.size().y / ui::scale(), list_button ? 7 : 6, kGap, kPad * 2.0f + kGroup * 2.0f, ui::kIconButton,
                                        ui::kToolButtonMin);
    float y = kPad;
    const auto button = [&](const char* id, ui::Icon icon, Command c, ui::ButtonLook look, const char* help) {
        ImGui::SetCursorPos(ImVec2(std::floor(ui::px((ui::kToolsWidth - size) * 0.5f)), std::floor(ui::px(y))));
        y += size + kGap;
        return ui::icon_button(id, icon, command_name(c), keys_text(c), look, help, size);
    };
    if (list_button) {
        ImGui::SetCursorPos(ImVec2(std::floor(ui::px((ui::kToolsWidth - size) * 0.5f)), std::floor(ui::px(y))));
        if (ui::icon_button("##outliner", ui::Icon::List, "一覧", nullptr, g.outliner_open ? ui::ButtonLook::On : ui::ButtonLook::Plain,
                            "窓が狭いので隠しています。押すと視点の上に重ねて出し、もう一度押すと隠します", size)) {
            g.outliner_open = !g.outliner_open;
        }
        y += size + kGap + kGroup;
    }
    struct Tool {
        const char* id;
        ui::Icon icon;
        Command command;
        std::optional<GizmoMode> mode;
        const char* help;
    };
    static const Tool kTools[] = {
        {"##select", ui::Icon::Select, Command::ToolSelect, std::nullopt, "ギズモを出さず、クリックで選ぶだけ"},
        {"##move", ui::Icon::Move, Command::ToolMove, GizmoMode::Move, "矢印で X・Y・Z へ、真ん中の四角で画面に平行に動かす"},
        {"##rotate", ui::Icon::Rotate, Command::ToolRotate, GizmoMode::Rotate, "リングで X・Y・Z の角度を回す"},
        {"##scale", ui::Icon::Scale, Command::ToolScale, GizmoMode::Scale, "四角で軸ごとに、真ん中の四角で 3 つとも拡大縮小"},
    };
    for (const Tool& t : kTools) {
        const bool on = t.mode ? !g.select_only && g.gizmo_mode == *t.mode : g.select_only;
        if (button(t.id, t.icon, t.command, on ? ui::ButtonLook::Tool : ui::ButtonLook::Plain, t.help)) run_command(t.command);
    }
    y += kGroup;
    const auto look = [](bool on) { return on ? ui::ButtonLook::On : ui::ButtonLook::Plain; };
    if (button("##snap", ui::Icon::Snap, Command::Snap, look(g.snap_grid),
               "移動はワールドのグリッド、回転・拡大縮小は刻みで止めます。Ctrl を押している間は逆になります。右クリックで刻みを決めます")) {
        run_command(Command::Snap);
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ui::open_menu("##snap_steps");
    snap_steps_menu(ImGui::GetItemRectMin());
    if (button("##magnet", ui::Icon::Magnet, Command::Magnet, look(g.snap_objects),
               "移動のとき、ほかのオブジェクトの角・面の中心に吸い付き、面の上では面に接するように置きます")) {
        run_command(Command::Magnet);
    }
    ImGui::EndChild();
}

//---------------------------------------------------------------------
//	区画
//---------------------------------------------------------------------
void draw_outliner_panel(const Area& area) {
    begin_panel("outliner", area, ui::color::panel, true);
    claim_place(place::kObjects);
    ui::remember_sections(&g.arrange.sections, "一覧");
    draw_outliner();
    ImGui::EndChild();
}

void draw_view_panel(const Area& area, bool locked) {
    // 視点はパネルにしない (一番奥の背景のまま)
    begin_panel("view", area, ui::color::bg, false, kFixed);
    claim_place(place::kObjects);
    ui::begin_disabled(locked);
    draw_view();
    ui::end_disabled();
    draw_messages(area.min, area.max, locked);
    ImGui::EndChild();
}

void draw_inspector_panel(const Area& area) {
    begin_panel("inspector", area, ui::color::panel, true);
    claim_place(place::kNone);
    ui::remember_sections(&g.arrange.sections, "設定");
    draw_inspector();
    ImGui::EndChild();
}

void reload_models_later() {
    later([] {  // フォルダに足したファイルも出す
        g.model_presets.reload();
        g.model_thumbs.refresh();
    });
}

// 下の区画: タイムラインと質感・モデルの一覧をタブで切り替える (M1-3・M2-33)。
// タブと同じ行に続けて、区画の中身の 1 行目を置く
void draw_bottom_panel(const Area& area) {
    begin_panel("timeline", area, ui::color::panel_dark, true, kFixed);
    claim_place(place::kBottom);
    ui::remember_sections(nullptr);
    BottomTab& now = g.arrange.now().tab;
    const auto tab = [&now](const char* label, BottomTab which, const char* help) {
        const bool pressed = ui::tab(label, now == which, help);
        if (pressed) now = which;
        return pressed;
    };
    tab("タイムライン", BottomTab::Timeline, "キーとイージング");
    ImGui::SameLine(0.0f, 0.0f);
    tab("質感", BottomTab::Materials, "質感の一覧 (サムネイルを視点の立体へドラッグで割り当て)");
    ImGui::SameLine(0.0f, 0.0f);
    if (tab("モデル", BottomTab::Models, "モデルのプリセットの一覧 (サムネイルを視点へドラッグでシーンに追加)")) reload_models_later();
    ImGui::SameLine(0.0f, ui::px(ui::space::l));
    switch (now) {
        case BottomTab::Timeline: draw_timeline(); break;
        case BottomTab::Materials: draw_material_panel(); break;
        case BottomTab::Models: draw_model_panel(); break;
    }
    ImGui::EndChild();
}

// 区画の境目: ドラッグで大きさを変える (ほかの区画を縮めない範囲)
void draw_splitters(const EditorLayout& l) {
    PanelSizes& sizes = g.arrange.now().sizes;
    const LayoutRules rules = layout_rules();
    const float in = ui::px(ui::kSplitterInside), out = ui::px(ui::kSplitterGrab) - in, scale = ui::scale();
    const Area outliner = to_area(l.outliner), inspector = to_area(l.inspector), bottom = to_area(l.bottom);
    if (!outliner.empty()) {
        float edge = outliner.max.x;
        if (ui::splitter("##split_outliner", true, ImVec2(edge - in, outliner.min.y), ImVec2(in + out, outliner.size().y), &edge)) {
            sizes.outliner = std::clamp((edge - outliner.min.x) / scale, rules.min.outliner, l.limit.outliner);
        }
    }
    if (!inspector.empty()) {
        float edge = inspector.min.x;
        if (ui::splitter("##split_inspector", true, ImVec2(edge - out, inspector.min.y), ImVec2(in + out, inspector.size().y), &edge)) {
            sizes.inspector = std::clamp((inspector.max.x - edge) / scale, rules.min.inspector, l.limit.inspector);
        }
    }
    if (!bottom.empty()) {
        float edge = bottom.min.y;
        if (ui::splitter("##split_bottom", false, ImVec2(bottom.min.x, edge - out), ImVec2(bottom.size().x, in + out), &edge)) {
            sizes.bottom = std::clamp((bottom.max.y - edge) / scale, std::min(rules.min.bottom, l.limit.bottom), l.limit.bottom);
        }
    }
}

void draw_no_document(const Area& area) {
    begin_panel("##no_document", area, ui::color::bg, true, kFixed);
    ImGui::TextWrapped("「3Dシーン」オブジェクトを選ぶと、そのシーンを編集できます。");
    ui::note("本体でメディアオブジェクト「3Dシーン」を追加して選ぶか、「エディタで開く」を押してください。");
    draw_messages(area.min, area.max, false);
    ImGui::EndChild();
}

void draw_panels(const EditorLayout& l, bool locked) {
    // 再生・出力中は編集を受け付けない (本体へ書き戻せないため)。視点は、知らせを薄くしないために中で分ける
    if (!l.outliner_hidden) g.outliner_open = false;
    ui::begin_disabled(locked);
    draw_tools(to_area(l.tools), l.outliner_hidden);
    if (const Area a = to_area(l.outliner); !a.empty()) draw_outliner_panel(a);
    ui::end_disabled();
    if (const Area a = to_area(l.view); !a.empty()) draw_view_panel(a, locked);
    ui::begin_disabled(locked);
    if (const Area a = to_area(l.inspector); !a.empty()) draw_inspector_panel(a);
    if (const Area a = to_area(l.bottom); !a.empty()) draw_bottom_panel(a);
    ui::end_disabled();
    draw_splitters(l);
    ui::begin_disabled(locked);
    if (g.outliner_open) draw_outliner_panel(to_area(l.outliner_over));
    // Shift+A: 追加するものの並びを、マウスの所に出す
    if (g.add_menu) {
        g.add_menu = false;
        ui::open_menu("##add_menu");
    }
    if (ui::begin_menu("##add_menu")) {
        add_object_items();
        ui::end_menu();
    }
    ui::end_disabled();
}

}  // namespace

void set_workspace(Workspace w) {
    g.arrange.workspace = w;
    g.arrange.view_wide = false;  // 広げたままだと、切り替えても何も変わって見えない
    if (g.arrange.now().tab == BottomTab::Models) reload_models_later();
    request_frame();
}

void toggle_wide_view() {
    if (!g.has_doc) return;
    g.arrange.view_wide = !g.arrange.view_wide;
    if (g.arrange.view_wide) g.place = place::kObjects;  // 隠した区画の選んだキー・質感に、キーを効かせない
    request_frame();
}

void reset_arrangement() {
    const Workspace w = g.arrange.workspace;
    g.arrange = initial_arrangement(layout_rules());
    g.arrange.workspace = w;
    g.outliner_open = false;
    request_frame();
}

void draw_ui() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##editor", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | kFixed);
    ImGui::PopStyleVar(3);
    const bool locked = g.edit_state != EDIT_HANDLE::EDIT_STATE_EDIT;
    const EditorLayout l = layout_editor(vp->WorkSize.x / ui::scale(), vp->WorkSize.y / ui::scale(), g.arrange.now().sizes,
                                         g.arrange.view_wide, layout_rules());
    g.place_now.reset();
    draw_top_bar(to_area(l.top_bar), locked);
    if (g.has_doc) {
        draw_panels(l, locked);
    } else {
        draw_no_document({to_area(l.tools).min, ImVec2(vp->WorkPos.x + vp->WorkSize.x, vp->WorkPos.y + vp->WorkSize.y)});
    }
    ImGui::End();
    if (g.has_doc && !locked) {
        draw_curve_editor();
        draw_path_editor();
    }
    draw_settings_window(locked);

    // キーの効く場所: 上の帯・左の道具・境目を押しただけなら、前の区画のまま
    if (g.place_now) g.place = *g.place_now;
    const bool in_window = g.place_now && *g.place_now == place::kNone;
    if (g.has_doc && g.arrange.view_wide && !in_window && !g.popup_open && !g.typing && !g.dragging &&
        ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        toggle_wide_view();
    }
    run_shortcuts(locked);
}

}  // namespace scene3d::plugin::editor
