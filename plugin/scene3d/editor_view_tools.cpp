// 視点に重ねる道具: 出力の枠・左上の「カメラ」と「表示」・上の真ん中のソロの印・右上の向きの印・右下のボタン (M2-66・M2-73。docs/code-map.md)
//
// 道具は視点の上に小さな窓として重ねるので、その上ではマウスが視点 (選ぶ・回り込み) に届かない。
// 枠の割り付けは core の layout_view_frame、向きの計算は core の view_axes (どちらも ImGui に頼らない)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>

#include "common.hpp"

namespace scene3d::plugin::editor {

namespace {

struct Box {
    ImVec2 min, max;
};
// 出力の枠 (画面の座標)
Box frame_box(ImVec2 area_min) {
    const PixelRect& f = g.view_frame.frame;
    return {ImVec2(area_min.x + static_cast<float>(f.x), area_min.y + static_cast<float>(f.y)),
            ImVec2(area_min.x + static_cast<float>(f.right()), area_min.y + static_cast<float>(f.bottom()))};
}

// 視点の見え方のまま、エディットカメラに替える (描画カメラを動かさないため)
void take_edit_camera() {
    if (!viewing_render_camera()) return;
    g.edit_cam = view_cam_in(g.eval);
    g.edit_cam.dof = false;
    g.view_render = false;
    g.view_dirty = true;
}

//---------------------------------------------------------------------
//	左上: 「カメラ」と「表示」
//---------------------------------------------------------------------
constexpr const char* kNoCamera = "カメラがありません (追加 → カメラ)";

// 見るカメラを替える。render: 描画カメラ (from_host なら本体のカメラ)、でなければエディットカメラ
void look(bool render, bool from_host) {
    g.view_render = render;
    g.view_host_camera = from_host;
    g.view_turn.reset();
    g.view_dirty = true;
}

void camera_menu() {
    const bool host = showing_host_camera(), linked = host_camera_linked();
    const Object* active = active_camera_object(g.eval);
    if (ui::command_check("エディットカメラ", !viewing_render_camera(),
                          linked ? kEditCameraLinked : "作業用の視点で見ます (マウスで動かしてもシーンは変わりません)", !linked)) {
        look(false, g.view_host_camera);
    }
    if (ui::command_check("描画カメラ", viewing_render_camera() && !host,
                          active ? "本体に出すカメラで見ます (マウスで動かすと描画カメラが動きます)" : kNoCamera, active || linked)) {
        look(true, false);
    }
    if (ui::command_check("本体のカメラ", host,
                          linked ? "視点を本体のカーソルの時間のカメラにします (その間はマウスでカメラを動かせません)"
                                 : "本体のカメラ制御と連携していないため使えません",
                          linked)) {
        look(true, true);
    }
    const std::vector<const Object*> cams = scene_cameras();
    if (cams.size() < 2) return;
    ui::menu_separator();
    ui::note_inline("描画カメラに使うカメラ");  // note は折り返すので、開いてすぐのメニューの幅で高さを決めてしまう
    for (const Object* cam : cams) {
        ImGui::PushID(cam->id.c_str());
        if (ui::command_check(cam->name.empty() ? "カメラ" : cam->name.c_str(), cam == active, "本体に出すカメラを、このカメラにします (元に戻せます)")) {
            set_render_camera(cam->id);
            look(true, g.view_host_camera);
        }
        ImGui::PopID();
    }
}

void show_menu() {
    const auto uv = [](bool on) {
        if (g.uv_checker != on) g.view_dirty = true;
        g.uv_checker = on;
    };
    if (ui::command_check("質感", !g.uv_checker, "本体と同じ質感で描きます")) uv(false);
    if (ui::command_check("UV チェッカー", g.uv_checker,
                          "質感の代わりに、画像の貼られ方 (UV) を市松模様で出します (右ほど赤、下ほど緑。描画には出ません)")) {
        uv(true);
    }
    ui::menu_separator();
    draw_backdrop_settings(BackdropPlace::Compact);
}

// ボタンの下にメニューを出す
void menu_below(ImVec2 button_min, ImVec2 button_max) {
    ImGui::SetNextWindowPos(ImVec2(button_min.x, button_max.y + ui::px(ui::space::xs)), ImGuiCond_Appearing);
}

// 戻り値: 並べた幅
float draw_menus(ImVec2 at, float room, bool locked) {
    const Object* active = active_camera_object(g.eval);
    const char* const camera = showing_host_camera()      ? "本体のカメラ"
                               : !viewing_render_camera() ? "エディットカメラ"
                               : active && !active->name.empty() ? active->name.c_str()
                                                                 : "描画カメラ";
    const char* const shown = g.uv_checker ? "UV チェッカー" : "質感";
    const float gap = ui::px(ui::space::xs), h = ImGui::GetFrameHeight(), shown_w = ui::menu_button_width(shown);
    const float camera_w = std::floor(std::clamp(std::min(ui::menu_button_width(camera), room - gap - shown_w), ui::px(ui::kMinArea), ui::px(ui::kViewMenuMax)));
    const char* const camera_help = *key_text(Command::CameraSwitch) ? "視点で見るカメラを選びます。キーでは、エディットカメラと描画カメラを切り替えます"
                                                                     : "視点で見るカメラを選びます";
    ui::begin_overlay("##view_menus", at, ImVec2(camera_w + gap + shown_w, h));
    ui::begin_disabled(locked);
    if (ui::menu_button("##camera", camera, camera_w, "カメラ", keys_text(Command::CameraSwitch), camera_help)) ui::open_menu_below("##camera_menu");
    menu_below(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    if (ui::begin_menu("##camera_menu")) {
        camera_menu();
        ui::end_menu();
    }
    ImGui::SameLine(0.0f, gap);
    if (ui::menu_button("##show", shown, shown_w, "表示", nullptr, "描き方と、プレビューの背景を選びます")) ui::open_menu_below("##show_menu");
    menu_below(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    if (ui::begin_panel_menu("##show_menu")) {
        show_menu();
        ui::end_panel_menu();
    }
    ui::end_disabled();
    ui::end_overlay();
    return camera_w + gap + shown_w;
}

//---------------------------------------------------------------------
//	上の真ん中: ソロ表示の印 (M2-73)
//---------------------------------------------------------------------
// ソロの間はいつも出す (隠せない)。物が消えたと間違えないように、名前と、戻すボタンを並べる。
// left・right: 左上のボタンと右上の印の間。入らなければ、left_below から始まる 1 段下に置く
void draw_solo_mark(ImVec2 area_min, ImVec2 area_max, float left, float left_below, float right) {
    const std::vector<std::string> tops = solo_tops(*g.solo, g.eval);
    const Object* first = tops.empty() ? nullptr : find_object(g.eval, tops.front());
    std::string text = std::string("ソロ: ") + (first ? object_label(*first) : "");
    if (tops.size() > 1) text += " ほか " + std::to_string(tops.size() - 1);
    constexpr const char* kEnd = "解除";
    const float in = ui::px(ui::space::xs), gap = ui::px(ui::space::s), button = ui::px(ui::kSmallButtonHeight), icon = ui::icon_width();
    const float fixed = gap + icon + in + gap + ui::button_width(kEnd) + in, wanted = std::ceil(std::min(ImGui::CalcTextSize(text.c_str()).x, ui::px(ui::kSoloNameMax)));
    ImVec2 at(0.0f, area_min.y);
    if (right - left < fixed + wanted) {
        left = left_below;
        at.y += ImGui::GetFrameHeight() + in;
    }
    const float name = std::max(std::min(wanted, right - left - fixed), 0.0f);
    const ImVec2 size(std::ceil(fixed + name), std::ceil(button + in * 2.0f));
    at.x = std::floor(std::max(std::min((area_min.x + area_max.x - size.x) * 0.5f, right - size.x), left));
    ui::begin_overlay("##view_solo", at, size, ui::color::accent_bg);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float mid = at.y + size.y * 0.5f, line = ImGui::GetTextLineHeight();
    ui::draw_icon(dl, ui::Icon::Solo, ImVec2(at.x + gap + icon * 0.5f, mid), icon, ui::color::accent);
    const ImVec2 mn(at.x + gap + icon + in, std::floor(mid - line * 0.5f));
    ui::clipped_text(dl, mn, ImVec2(mn.x + name, mn.y + line), mn, ui::color::text, text.c_str());
    ImGui::SetCursorPos(ImVec2(size.x - in - ui::button_width(kEnd), in));
    if (ui::small_button(kEnd, with_keys("ソロ表示をやめて、全部の物を視点に出します< ({solo})>"))) end_solo();
    ui::end_overlay();
}

//---------------------------------------------------------------------
//	右上: 向きの印
//---------------------------------------------------------------------
// 丸を押したときの向き。丸でなければ (axis < 0)、印の使い方
const char* side_text(const AxisBall& b) {
    if (b.axis < 0) return "丸を押すとその向きから見ます。ドラッグで回り込み";
    static constexpr const char* kSides[3][2] = {
        {"右から見る (X の＋の側)", "左から見る (X の－の側)"},
        {"下から見る (Y の＋の側)", "上から見る (Y の－の側)"},
        {"後ろから見る (Z の＋の側)", "正面から見る (Z の－の側)"},
    };
    return kSides[b.axis][b.negative ? 1 : 0];
}

void start_turn(const AxisBall& to) {
    take_edit_camera();
    g.view_turn = turn_to_axis(g.edit_cam, to.axis, to.negative);
    g.view_turn_start = std::chrono::steady_clock::now();
}

void draw_axis_mark(ImVec2 at, bool locked) {
    const float d = std::floor(ui::px(ui::kAxisMark)), reach = ui::px(ui::kAxisReach), r = ui::px(ui::kAxisBall);
    const bool linked = host_camera_linked();
    ui::begin_overlay("##view_axes", at, ImVec2(d, d));
    ui::begin_disabled(locked || linked);
    ImGui::InvisibleButton("##mark", ImVec2(d, d));
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mn = ImGui::GetItemRectMin(), c(mn.x + d * 0.5f, mn.y + d * 0.5f);
    const std::array<AxisBall, 6> balls = axis_balls(view_cam_in(g.eval));
    const text3d::Vec2 mouse{(io.MousePos.x - c.x) / reach, (io.MousePos.y - c.y) / reach};
    const float drag = ui::px(ui::kDragThreshold);
    const bool active = ImGui::IsItemActive(), hovered = ImGui::IsItemHovered();
    const bool dragged = io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] >= drag * drag;
    AxisBall over;  // マウスの下の丸 (axis < 0 なら無い)
    over.axis = -1;
    if (hovered && !(active && dragged)) over = hit_axis_ball(balls, mouse, r / reach).value_or(over);
    if (active && dragged && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
        take_edit_camera();
        g.view_turn.reset();
        if (!g.orbit) begin_orbit();
        if (orbit_view(g.edit_cam, io.MouseDelta)) g.view_dirty = true;
    }
    if (ImGui::IsItemDeactivated()) g.orbit.reset();
    if (ImGui::IsItemDeactivated() && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !dragged) {
        if (const std::optional<AxisBall> hit = hit_axis_ball(balls, mouse, r / reach)) start_turn(*hit);
    }
    const char* const switches = viewing_render_camera() && !linked ? "\n同じ場所のエディットカメラに替えてから回します (描画カメラは動きません)" : "";
    ui::help(linked ? kEditCameraLinked : (std::string(side_text(over)) + switches).c_str());

    ImDrawList* dl = ImGui::GetWindowDrawList();
    static constexpr ImU32 kColors[3] = {ui::color::axis_x, ui::color::axis_y, ui::color::axis_z};
    const auto shade = [](ImU32 col, float depth) {  // 奥のものほど薄く
        const float k = 1.0f - std::clamp(depth, 0.0f, 1.0f) * 0.45f;
        return ImGui::GetColorU32(ui::color::with_alpha(col, static_cast<std::uint32_t>(k * 255.0f)));
    };
    dl->AddCircleFilled(c, d * 0.5f, ImGui::GetColorU32(ui::color::view_tools));
    ImFont* const font = ui::fonts().heading;
    const float text = ui::px(ui::kAxisFont);
    for (const AxisBall& b : balls) {
        const ImVec2 p(c.x + b.at.x * reach, c.y + b.at.y * reach);
        const ImU32 col = shade(kColors[b.axis], b.depth);
        const bool on = over.axis == b.axis && over.negative == b.negative;
        if (b.negative) {
            dl->AddCircleFilled(p, r, shade(ui::color::panel, 0.0f));
            dl->AddCircle(p, r - ui::px(ui::kLine) * 0.5f, on ? ImGui::GetColorU32(ui::color::text) : col, 0, ui::px(ui::kIconStroke));
            continue;
        }
        dl->AddLine(c, p, col, ui::px(ui::kLineBold));
        dl->AddCircleFilled(p, r, col);
        if (on) dl->AddCircle(p, r, ImGui::GetColorU32(ui::color::text), 0, ui::px(ui::kIconStroke));
        const ImVec2 ts = font->CalcTextSizeA(text, FLT_MAX, 0.0f, kAxisNames[b.axis]);
        dl->AddText(font, text, ImVec2(std::round(p.x - ts.x * 0.5f), std::round(p.y - ts.y * 0.5f)), ImGui::GetColorU32(ui::color::on_accent), kAxisNames[b.axis]);
    }
    ui::end_disabled();
    ui::end_overlay();
}

//---------------------------------------------------------------------
//	右下: 出力の枠・グリッド・ソロ表示
//---------------------------------------------------------------------
void draw_toggles(ImVec2 area_max) {
    const float pad = ui::px(ui::space::s), in = ui::px(ui::space::xs), button = std::floor(ui::px(ui::kViewToolButton));
    const ImVec2 size(button * 3.0f + in * 4.0f, button + in * 2.0f);
    g.view_tools_min = ImVec2(std::floor(area_max.x - pad - size.x), std::floor(area_max.y - pad - size.y));
    ui::begin_overlay("##view_toggles", g.view_tools_min, size, ui::color::view_tools);
    const auto toggle = [&](int place, const char* id, ui::Icon icon, Command c, bool on, const char* help) {
        ImGui::SetCursorPos(ImVec2(in + (button + in) * static_cast<float>(place), in));
        if (ui::icon_button(id, icon, command_name(c), keys_text(c), on ? ui::ButtonLook::On : ui::ButtonLook::Plain, help, ui::kViewToolButton)) run_command(c);
    };
    const bool can_frame = viewing_render_camera();
    ui::begin_disabled(!can_frame);
    toggle(0, "##frame", ui::Icon::ViewFrame, Command::OutputFrame, g.settings.view.frame,
           can_frame ? "出力に写る範囲を線で囲み、外側を暗くします" : "描画カメラ・本体のカメラで見ているときに使えます (エディットカメラでは枠を出しません)");
    ui::end_disabled();
    toggle(1, "##grid", ui::Icon::FloorGrid, Command::Grid, g.settings.view.grid,
           "床 (y = 0 の面) のグリッドと X・Z の軸を視点に重ねて出します (描画には出ません)");
    toggle(2, "##solo", ui::Icon::Solo, Command::Solo, g.solo.has_value(),
           "選んだ物だけを視点に出します。ライトだけを選んでいれば、そのライトだけで照らします (本体の絵と出力は変わりません)");
    ui::end_overlay();
}

}  // namespace

// エディットカメラ ↔ 描画カメラ。本体のカメラ制御と連携している間は、エディットカメラが使えないので 描画カメラ ↔ 本体のカメラ
void switch_camera() {
    if (host_camera_linked()) return look(true, !showing_host_camera());
    if (viewing_render_camera()) return look(false, g.view_host_camera);
    if (active_camera_object(g.eval)) return look(true, false);
    notify(from_utf8(kNoCamera));
}

bool advance_view_turn() {
    if (!g.view_turn) return false;
    if (viewing_render_camera()) {  // 途中で描画カメラに切り替えた・本体と連携した
        g.view_turn.reset();
        return false;
    }
    const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - g.view_turn_start).count() / ui::kTurnSeconds;
    apply_turn(g.edit_cam, *g.view_turn, t);
    g.view_dirty = true;
    if (t >= 1.0f) g.view_turn.reset();
    return true;
}

void draw_output_frame(ImDrawList* dl, ImVec2 area_min, ImVec2 area_max, const BackdropTone& tone) {
    const Box f = frame_box(area_min);
    // 枠の外を暗く
    dl->AddRectFilled(area_min, ImVec2(area_max.x, f.min.y), ui::color::view_outside);
    dl->AddRectFilled(ImVec2(area_min.x, f.min.y), ImVec2(f.min.x, f.max.y), ui::color::view_outside);
    dl->AddRectFilled(ImVec2(f.max.x, f.min.y), ImVec2(area_max.x, f.max.y), ui::color::view_outside);
    dl->AddRectFilled(ImVec2(area_min.x, f.max.y), area_max, ui::color::view_outside);
    // 枠の線 (出力に写る範囲のすぐ外側)
    const float line = std::max(std::floor(ui::px(ui::kLine)), 1.0f);
    view_backdrop::by_tone(dl, area_min, area_max, f.min.y, f.max.y, tone, [&](bool dark) {
        const float half = line * 0.5f;
        dl->AddRect(ImVec2(f.min.x - half - 0.5f, f.min.y - half - 0.5f), ImVec2(f.max.x + half + 0.5f, f.max.y + half + 0.5f),
                    dark ? ui::color::view_line_dark : ui::color::view_line, 0.0f, ImDrawFlags_None, line);
    });
    // 「出力 1920 × 1080」。枠の下の余白に入らなければ、枠の中の左下
    char text[48];
    std::snprintf(text, sizeof(text), "出力 %d × %d", g.scene.settings.width, g.scene.settings.height);
    ui::push_note_font();
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const float gap = ui::px(ui::space::xs);
    const bool below = f.max.y + gap + ts.y <= area_max.y;
    const ImVec2 at = below ? ImVec2(f.min.x, std::floor(f.max.y + gap)) : ImVec2(f.min.x + gap, std::floor(f.max.y - gap - ts.y));
    const BackdropTone under = below ? cover_tone(tone, 0.0f, static_cast<float>(ui::color::view_outside_alpha) / 255.0f) : tone;
    dl->AddText(at, dark_line_at(under, 1.0f) ? ui::color::view_label_dark : ui::color::view_label, text);
    ui::pop_font();
    g.view_label_min = at;
    g.view_label_max = ImVec2(at.x + ts.x, at.y + ts.y);
}

void draw_view_tools(ImVec2 area_min, ImVec2 area_max, bool locked) {
    const float pad = ui::px(ui::space::s), mark = std::floor(ui::px(ui::kAxisMark));
    const float left = area_min.x + pad, top = area_min.y + pad, right = area_max.x - pad - mark;
    const float menus = draw_menus(ImVec2(left, top), right - pad - left, locked);
    draw_axis_mark(ImVec2(right, top), locked);
    if (g.solo) draw_solo_mark(ImVec2(area_min.x, top), area_max, left + menus + pad, left, right - pad);
    draw_toggles(area_max);
}

}  // namespace scene3d::plugin::editor
