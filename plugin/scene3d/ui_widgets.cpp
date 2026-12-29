#include "ui_widgets.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <utility>

#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "scene3d/number_input.hpp"

namespace scene3d::plugin::ui {

namespace {

// 直前の部品の結果
// 数値の欄で打った値を、この部品で確定した。Tab で同じ部品の次の欄を打ち始めていても、ここで確定にする
bool g_typed = false;

Edit result(bool changed) {
    Edit e;
    e.changed = changed;
    // ドラッグ・入力欄は離したとき、選択・スイッチ・右クリックで戻したときはすぐ
    e.finished = ImGui::IsItemDeactivatedAfterEdit() || (changed && !ImGui::IsItemActive()) || std::exchange(g_typed, false);
    return e;
}

// 直前の部品の上で右クリックされた
bool right_clicked() {
    return ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
           ImGui::IsMouseClicked(ImGuiMouseButton_Right);
}

// 次の値の部品の右に空ける幅 (reserve_right)
float g_reserve = 0.0f;

// 値の部品の幅 (行の残り。reserve_right の分を除く)
void value_width() {
    ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - g_reserve, px(kMinArea)));
    g_reserve = 0.0f;
}

// 名前の見える部分 ("##" より前)
const char* label_end(const char* label) {
    const char* p = std::strstr(label, "##");
    return p ? p : label + std::strlen(label);
}

// 行・一覧の項目。選んだ行にマウスが乗ったときは、選んだ色のまま少し明るくする (選んでいない行は灰色。色は ui_theme の表)
bool selectable(const char* label, bool selected, ImGuiSelectableFlags flags = ImGuiSelectableFlags_None, ImVec2 size = ImVec2(0.0f, 0.0f)) {
    if (selected) {
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, color::accent_bg_hover);
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, color::accent_bg_active);
    }
    const bool pressed = ImGui::Selectable(label, selected, flags, size);
    if (selected) ImGui::PopStyleColor(2);
    return pressed;
}

// 開いた一覧・メニューの項目の間 (文字だけの行が詰まりすぎないように、設定の行の間より広くする)。end_combo・end_menu で戻す
bool list_spacing(bool open) {
    if (open) ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, px(space::s));
    return open;
}

// 選ぶ一覧の欄 (入力欄と同じ色)。items: 巻かずに見せる項目の数
bool combo_frame(const char* id, const char* preview, int items) {
    const float line = ImGui::GetTextLineHeight() + px(space::s);
    ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, line * static_cast<float>(items) - px(space::s) +
                                                                                 ImGui::GetStyle().WindowPadding.y * 2.0f));
    // 今の値と右の ⌄ は自分で描く (ImGui の矢印は塗った三角)。一覧が開いている間も、描く先は元の窓
    const ImVec2 mn = ImGui::GetCursorScreenPos(), mx(mn.x + ImGui::CalcItemWidth(), mn.y + ImGui::GetFrameHeight());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool visible = ImGui::IsRectVisible(mn, mx);
    ImGui::PushStyleColor(ImGuiCol_Button, color::frame);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, color::frame_hover);
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_BLACK_TRANS);
    const bool open = ImGui::BeginCombo(id, preview);
    ImGui::PopStyleColor(3);
    if (visible) {
        const float pad = px(space::s), chevron = px(kChevronSize), text_end = mx.x - pad - chevron - px(space::xs);
        clipped_text(dl, mn, ImVec2(std::max(text_end, mn.x), mx.y), ImVec2(mn.x + pad, mn.y + (mx.y - mn.y - ImGui::GetTextLineHeight()) * 0.5f),
                     ImGui::GetColorU32(ImGuiCol_Text), preview);
        draw_icon(dl, Icon::Down, ImVec2(mx.x - pad - chevron * 0.5f, (mn.y + mx.y) * 0.5f), chevron, ImGui::GetColorU32(color::text_weak));
    }
    return list_spacing(open);
}

// 最後に、動いている途中の部品があったフレーム (animating)
int g_moving_frame = -1;

// 2 つの色の間 (t = 0〜1)
ImU32 mix(ImU32 a, ImU32 b, float t) {
    const ImVec4 x = vec4(a), y = vec4(b);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t, x.w + (y.w - x.w) * t));
}

// オン・オフのスイッチ (名前があれば左に)。押せる高さは入力欄と同じ。押されたら true
bool switch_button(const char* label, bool on) {
    const float h = ImGui::GetFrameHeight();
    ImGui::AlignTextToFramePadding();  // 右に続く文字・小さなボタンの高さをそろえる
    const bool pressed = ImGui::InvisibleButton(label, ImVec2(check_width(label), h));
    if (pressed) {
        ImGui::MarkItemEdited(ImGui::GetItemID());
        on = !on;
    }
    // 丸の場所 (0 = オフ〜1 = オン)。押したら kMotionSeconds で動かす。初めて出したときは動かさない
    float* t = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetItemID(), on ? 1.0f : 0.0f);
    const float step = ImGui::GetIO().DeltaTime / kMotionSeconds;
    *t = on ? std::min(*t + step, 1.0f) : std::max(*t - step, 0.0f);
    if (*t != (on ? 1.0f : 0.0f)) g_moving_frame = ImGui::GetFrameCount();  // 途中なら、次も描いてもらう
    if (!ImGui::IsItemVisible()) return pressed;
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    const float w = std::floor(px(kSwitchWidth)), sh = std::floor(px(kSwitchHeight));
    const float x = mx.x - w, y = std::floor(mn.y + (h - sh) * 0.5f), r = sh * 0.5f - px(kSwitchPad);
    const bool hot = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + sh), ImGui::GetColorU32(mix(hot ? color::switch_off_hover : color::switch_off, color::accent, *t)), sh * 0.5f);
    dl->AddCircleFilled(ImVec2(x + sh * 0.5f + (w - sh) * *t, y + sh * 0.5f), r, ImGui::GetColorU32(mix(hot ? color::text : color::text_weak, color::text, *t)));
    const char* end = label_end(label);
    if (end != label) dl->AddText(ImVec2(mn.x, mn.y + (h - ImGui::GetTextLineHeight()) * 0.5f), ImGui::GetColorU32(ImGuiCol_Text), label, end);
    return pressed;
}

// 選ぶ丸と、右の名前。押せる高さは入力欄と同じ (丸だけを小さく描く)
bool radio_button(const char* label, bool on) {
    const float h = ImGui::GetFrameHeight(), s = std::floor(px(kRadioSize));
    ImGui::AlignTextToFramePadding();
    const bool pressed = ImGui::InvisibleButton(label, ImVec2(radio_width(label), h));
    if (pressed) ImGui::MarkItemEdited(ImGui::GetItemID());
    if (!ImGui::IsItemVisible()) return pressed;
    const ImVec2 mn = ImGui::GetItemRectMin();
    const float y = std::floor(mn.y + (h - s) * 0.5f);
    const ImU32 back = ImGui::GetColorU32(ImGui::IsItemActive() ? color::raised_active : ImGui::IsItemHovered() ? color::raised_hover : color::frame);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 c(mn.x + s * 0.5f, y + s * 0.5f);
    dl->AddCircleFilled(c, s * 0.5f, back);
    dl->AddCircle(c, (s - px(kLine)) * 0.5f, ImGui::GetColorU32(color::mark_line), 0, px(kLine));
    if (on) dl->AddCircleFilled(c, s * 0.25f, ImGui::GetColorU32(color::accent));
    const char* end = label_end(label);
    if (end != label) {
        dl->AddText(ImVec2(mn.x + s + ImGui::GetStyle().ItemInnerSpacing.x, mn.y + (h - ImGui::GetTextLineHeight()) * 0.5f),
                    ImGui::GetColorU32(ImGuiCol_Text), label, end);
    }
    return pressed;
}

// キーの印の説明
const char* mark_help(KeyMark mark) {
    switch (mark) {
        case KeyMark::Off: return "今の時間にキーを打ってアニメさせる";
        case KeyMark::Animated: return "今の時間にキーを打つ";
        case KeyMark::OnKey: return "今の時間のキーを消す";
        default: return nullptr;
    }
}

// 名前の左のキーの印。押されたら true
bool key_mark(KeyMark mark, int control) {
    const float w = px(kKeyMarkWidth), h = ImGui::GetFrameHeight();
    if (mark == KeyMark::None) {
        ImGui::Dummy(ImVec2(w, h));
        return false;
    }
    ImGui::InvisibleButton("##key", ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered();
    const bool clicked = mark != KeyMark::Control && ImGui::IsItemClicked(ImGuiMouseButton_Left);
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    const ImVec2 c((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (mark == KeyMark::Control) {
        char buf[8];
        std::snprintf(buf, sizeof(buf), "C%d", control);
        const ImVec2 ts = ImGui::CalcTextSize(buf);
        dl->AddText(ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), color::accent, buf);
        ImGui::SetItemTooltip("コントロール%d で動かしています (「コントロール」で外せます)", control);
        return false;
    }
    // キーがある値はアクセント色、ない値は薄い灰色 (マウスが乗ると明るく)
    ImU32 col = mark == KeyMark::Off ? (hovered ? color::text : color::text_weak) : color::accent;
    draw_diamond(dl, c, px(kKeyMarkRadius), col, mark == KeyMark::OnKey);
    ImGui::SetItemTooltip("%s", mark_help(mark));
    return clicked;
}


//---------------------------------------------------------------------
//	数値: ドラッグ・ダブルクリック (か Ctrl+クリック) で式を打つ
//---------------------------------------------------------------------
// 打っている欄 (1 つだけ)。ImGui の数値の直接入力は数しか読まないので、入力欄は自分で出して (DragFloat と同じ
// TempInputText)、離したときに式を読む
struct Typing {
    ImGuiID id = 0;
    char buf[128] = {};
    std::string original;  // 打ち始めの文字 (Esc で戻ったら値を変えない)
    bool started = false;  // 入力欄を出した
    int frame = 0;         // 最後に入力欄を出したフレーム
};
Typing g_typing;
// Tab で次の欄へ移ったときの、離れた欄。次にその欄を出すときに読む
Typing g_left;

// 値を打ち始める (文字を全部選んだ入力欄を出す)
void start_typing(ImGuiID id, float shown, const char* fmt) {
    if (g_typing.started) g_left = g_typing;
    g_typing = Typing{};
    g_typing.id = id;
    char tmp[64];
    std::snprintf(tmp, sizeof(tmp), fmt, static_cast<double>(shown));
    const char* b = tmp;
    while (*b == ' ') ++b;  // 先頭の空白を除く
    g_typing.original = b;
    std::snprintf(g_typing.buf, sizeof(g_typing.buf), "%s", b);
}

// 打った文字を値にする。変わったら true (Esc なら打ち始めの文字に戻っている)
bool take_typed(const Typing& t, float* shown, float lo, float hi) {
    if (t.buf == t.original) return false;
    const std::optional<double> v = eval_number(t.buf, static_cast<double>(*shown));
    if (!v) return false;
    float x = static_cast<float>(*v);
    if (lo < hi) x = std::clamp(x, lo, hi);
    if (x == *shown) return false;
    *shown = x;
    g_typed = true;
    return true;
}

// 欄 1 つの見せ方
struct FieldLook {
    float pad = 0.0f;      // 文字の左右の余白
    bool unit = true;      // 単位を出すか
    ImU32 axis = 0;        // 左端の線の色 (X・Y・Z の欄。0 = 線なし)
};

// 見せる値の文字 (欄の中)
struct NumberText {
    char buf[64] = {};
    NumberText(const Num& n, float shown) { std::snprintf(buf, sizeof(buf), n.fmt, static_cast<double>(shown)); }
    float width() const { return ImGui::CalcTextSize(buf).x; }
};
// 幅 w の欄に、値と単位が並んで入るか
bool unit_fits(const Num& n, float shown, float w, float pad) {
    if (!n.unit || !*n.unit) return false;
    return NumberText(n, shown).width() + px(space::xs) + ImGui::CalcTextSize(n.unit).x <= w - pad * 2.0f;
}

// 塗る範囲: よく使う範囲を決めていればその範囲。決めていない % の値は、打てる範囲が 0〜100 の中のときだけ、その範囲
Range fill_range(const Num& n) {
    if (n.usual.lo < n.usual.hi) return n.usual;
    if (n.unit && std::strcmp(n.unit, "%") == 0 && n.lo < n.hi && n.lo >= 0.0f && n.hi <= 100.0f) return {0.0f, n.hi};
    return {};
}

// 直前の部品 (透明で置いた DragFloat) の場所に、欄を描く: 下地・塗り・軸の線・値 (左)・単位 (右に薄く)
void draw_number(const Num& n, float shown, const FieldLook& look) {
    if (!ImGui::IsItemVisible()) return;
    const ImRect bb(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    const bool active = ImGui::IsItemActive(), hovered = ImGui::IsItemHovered();
    const float round = px(kRadiusFrame);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(bb.Min, bb.Max, ImGui::GetColorU32(active ? color::frame_active : hovered ? color::frame_hover : color::frame), round);
    const Range range = fill_range(n);
    if (const float t = fill_ratio(shown, range.lo, range.hi); t > 0.0f) {
        const ImU32 fill = active ? color::accent_bg_active : hovered ? color::accent_bg_hover : color::accent_bg;
        ImGui::RenderRectFilledInRangeH(dl, bb, ImGui::GetColorU32(fill), bb.Min.x, bb.Min.x + bb.GetWidth() * t, round);
    }
    if (look.axis) ImGui::RenderRectFilledInRangeH(dl, bb, ImGui::GetColorU32(look.axis), bb.Min.x, bb.Min.x + px(kAxisLine), round);
    const float y = bb.Min.y + (bb.GetHeight() - ImGui::GetTextLineHeight()) * 0.5f;
    const NumberText text(n, shown);
    clipped_text(dl, bb.Min, ImVec2(bb.Max.x - px(kLineBold), bb.Max.y), ImVec2(bb.Min.x + look.pad, y), ImGui::GetColorU32(ImGuiCol_Text), text.buf);
    if (look.unit) dl->AddText(ImVec2(bb.Max.x - look.pad - ImGui::CalcTextSize(n.unit).x, y), ImGui::GetColorU32(color::text_weak), n.unit);
}

// 見せる値の 1 つの欄。shown を変えたら true (ドラッグ中は毎回、打ったときは確定したときだけ)
bool number_field(const char* label, float* shown, const Num& n, FieldLook look) {
    ImGuiContext& gc = *ImGui::GetCurrentContext();
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    const ImGuiID id = window->GetID(label);
    const bool clamp = n.lo < n.hi;
    // 打ち始めたのに入力欄を出さなかった (区画を閉じた など): やめる
    if (g_typing.id == id && g_typing.started && ImGui::GetFrameCount() - g_typing.frame > 2) g_typing = Typing{};
    // ほかの欄から Tab で来た (メニューの中では Enter でも): 打ち始める
    if (gc.NavActivateId == id && (gc.NavActivateFlags & ImGuiActivateFlags_PreferInput) && g_typing.id != id) start_typing(id, *shown, n.fmt);
    bool typed = false;
    if (g_left.id == id) {
        const Typing left = std::exchange(g_left, Typing{});
        typed = ImGui::GetFrameCount() - left.frame <= 2 && take_typed(left, shown, n.lo, n.hi);
    }
    if (g_typing.id == id && (!g_typing.started || ImGui::TempInputIsActive(id))) {
        const ImVec2 pos = window->DC.CursorPos;
        const ImRect bb(pos, ImVec2(pos.x + ImGui::CalcItemWidth(), pos.y + ImGui::GetFrameHeight()));
        ImGui::ItemSize(bb, gc.Style.FramePadding.y);
        if (!ImGui::ItemAdd(bb, id, &bb, ImGuiItemFlags_Inputable)) {
            g_typing = Typing{};
            return false;
        }
        const bool first = !g_typing.started;
        ImGui::TempInputText(bb, id, label, g_typing.buf, sizeof(g_typing.buf), ImGuiInputTextFlags_None);
        g_typing.started = true;
        g_typing.frame = ImGui::GetFrameCount();
        if (first || ImGui::TempInputIsActive(id)) return false;
        // 入力欄から出た (Enter・ほかをクリック・次に打てる欄が無い Tab)
        return take_typed(std::exchange(g_typing, Typing{}), shown, n.lo, n.hi);
    }
    if (g_typing.id == id) g_typing = Typing{};
    // 動きは DragFloat のまま、見た目だけを自分で描く (DragFloat の下地と文字は透明にする)
    const float width = ImGui::CalcItemWidth();
    for (const ImGuiCol c : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_Text}) {
        ImGui::PushStyleColor(c, IM_COL32_BLACK_TRANS);
    }
    ImGui::PushItemFlag(ImGuiItemFlags_Inputable, true);  // 打っている欄から Tab で来られるようにする
    const bool dragged = ImGui::DragFloat(label, shown, n.speed, n.lo, n.hi, n.fmt,
                                          ImGuiSliderFlags_NoInput | (clamp ? ImGuiSliderFlags_AlwaysClamp : 0));
    ImGui::PopItemFlag();
    ImGui::PopStyleColor(4);
    look.unit = look.unit && unit_fits(n, *shown, width, look.pad);
    draw_number(n, *shown, look);
    if (ImGui::IsItemHovered() &&
        (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || (ImGui::IsItemActivated() && ImGui::GetIO().KeyCtrl))) {
        start_typing(id, *shown, n.fmt);
    }
    return dragged || typed;
}

// 数値の欄 1 つ (行の中)
bool number_field(const char* label, float* shown, const Num& n) { return number_field(label, shown, n, {px(space::s)}); }

// 数値の欄を count 個並べる (DragFloat2・3 と同じ並び)。axes: 左端に X・Y・Z の軸の色の線
bool number_fields(const char* label, float* shown, int count, const Num& n, bool axes) {
    constexpr ImU32 kAxis[3] = {color::axis_x, color::axis_y, color::axis_z};
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x, full = ImGui::CalcItemWidth();
    const float w = (full - gap * static_cast<float>(count - 1)) / static_cast<float>(count);
    FieldLook look{axes ? px(kAxisLine + space::xs) : px(space::s)};
    // 単位は、全部の欄に入るときだけ出す (欄ごとに出たり消えたりしないように)
    for (int i = 0; i < count; ++i) look.unit = look.unit && unit_fits(n, shown[i], w, look.pad);
    bool changed = false;
    ImGui::BeginGroup();
    ImGui::PushID(label);
    ImGui::PushMultiItemsWidths(count, full);
    for (int i = 0; i < count; ++i) {
        ImGui::PushID(i);
        if (i > 0) ImGui::SameLine(0.0f, gap);
        look.axis = axes && i < 3 ? kAxis[i] : 0;
        changed |= number_field("", &shown[i], n, look);
        ImGui::PopID();
        ImGui::PopItemWidth();
    }
    ImGui::PopID();
    ImGui::EndGroup();
    return changed;
}

// 整数の見せ方 (動き・計算式の入力は小数の欄と同じ)
Num int_look(float speed, int lo, int hi, const char* unit, Range usual) {
    Num n{speed, static_cast<float>(lo), static_cast<float>(hi), "%.0f", unit};
    n.usual = usual;
    return n;
}
int to_int(float v) { return static_cast<int>(std::lround(v)); }

// ヘルプマーク (?) の幅 (行の高さより少し狭い)
float help_mark_width() { return ImGui::GetTextLineHeight() + px(space::xs); }

// ヘルプマーク: 薄い丸の枠と「?」。マウスを乗せると明るくして説明を出す
void help_mark_button(const char* text, float w, float h) {
    ImGui::InvisibleButton("##help", ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    const ImVec2 c((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f);
    const float r = std::min(px(kIconSize), ImGui::GetTextLineHeight()) * 0.5f;
    const ImU32 col = hovered ? color::text : color::text_weak;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddCircle(c, r, col, 0, px(kLine));
    const ImVec2 ts = ImGui::CalcTextSize("?");
    dl->AddText(ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), col, "?");
    if (hovered && ImGui::BeginTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * kTooltipEm);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

// 値の左のリンクのアイコン (鎖の輪 2 つ。オンはつながってアクセント色、オフは離して薄く)。押されたら *link を変えて true
bool link_icon(const char* id, bool* link) {
    ImGui::PushID(id);
    const float s = ImGui::GetFrameHeight();
    const bool pressed = ImGui::InvisibleButton("##link", ImVec2(s, s));
    ImGui::PopID();
    if (pressed) *link = !*link;
    const bool hovered = ImGui::IsItemHovered();
    ImGui::SetItemTooltip("%s", *link ? "リンクを外す (3 つを別々に変える)" : "リンク (1 つを変えると、ほかも同じ比率で動く)");
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    const ImVec2 c((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f);
    const float r = std::min(px(kIconSize), s) * 0.5f;
    const ImU32 col = *link ? color::accent : hovered ? color::text : color::text_weak;
    const float line = px(kLine) * 1.5f;
    // 縦に並んだ 2 つの輪 (角の丸い四角)。オンは重ねてつなぎ、オフは間を空ける
    const float w = r * 0.45f, h = r * 0.55f, gap = *link ? -r * 0.15f : r * 0.2f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRect(ImVec2(c.x - w, c.y - gap * 0.5f - h * 2.0f), ImVec2(c.x + w, c.y - gap * 0.5f), col, w, ImDrawFlags_None, line);
    dl->AddRect(ImVec2(c.x - w, c.y + gap * 0.5f), ImVec2(c.x + w, c.y + gap * 0.5f + h * 2.0f), col, w, ImDrawFlags_None, line);
    if (*link) dl->AddLine(ImVec2(c.x, c.y - h * 0.6f), ImVec2(c.x, c.y + h * 0.6f), col, line);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    return pressed;
}

}  // namespace

bool prop_row(const char* label, const char* help_text, KeyMark mark, int control) {
    ImGui::PushID(label);
    ImGui::AlignTextToFramePadding();  // 値の側に文字だけ・小さなボタンだけを置いても、名前と高さがそろう
    const bool clicked = key_mark(mark, control);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    // 名前の列 (幅は全画面で同じ。はみ出す分は切り、マウスを乗せると全部出す)。
    // 長い説明はヘルプマーク (?) を列の右端に置き、その分だけ名前を狭くする
    const float w = px(kLabelWidth), h = ImGui::GetFrameHeight();
    const bool mark_help_text = is_long_help(help_text);
    const float mark_w = mark_help_text ? help_mark_width() : 0.0f;
    const float name_w = w - mark_w;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(name_w, h));
    const char* end = label_end(label);
    const ImVec2 ts = ImGui::CalcTextSize(label, end);
    const bool cut = ts.x > name_w - px(space::xs);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    clipped_text(dl, pos, ImVec2(pos.x + name_w - px(space::xs), pos.y + h), ImVec2(pos.x, pos.y + (h - ts.y) * 0.5f),
                 ImGui::GetColorU32(ImGuiCol_Text), label, end);
    if (cut || help_text) {
        if (ImGui::BeginItemTooltip()) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * kTooltipEm);
            if (cut) ImGui::TextUnformatted(label, end);
            if (help_text) ImGui::TextUnformatted(help_text);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
    if (mark_help_text) {
        ImGui::SameLine(0.0f, 0.0f);
        help_mark_button(help_text, mark_w, h);
    }
    ImGui::PopID();
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    return clicked;
}

bool is_long_help(const char* text) {
    if (!text || !*text) return false;
    return ImGui::CalcTextSize(text).x > ImGui::GetFontSize() * kHelpMarkEm;
}

void help_mark(const char* text) {
    if (!text) return;
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    help_mark_button(text, help_mark_width(), ImGui::GetFrameHeight());
}

void help(const char* text) {
    if (!text) return;
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * kTooltipEm);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

Edit drag_number(const char* id, float* v, const Num& n, float reset) {
    float shown = *v * n.ratio;
    value_width();
    bool changed = number_field(id, &shown, n);
    if (right_clicked() && *v != reset) {
        shown = reset * n.ratio;
        changed = true;
    }
    if (changed) *v = shown / n.ratio;
    return result(changed);
}

Edit drag_int(const char* id, int* v, float speed, int lo, int hi, const char* unit, int reset, Range usual) {
    value_width();
    float shown = static_cast<float>(*v);
    bool changed = number_field(id, &shown, int_look(speed, lo, hi, unit, usual));
    if (changed) *v = to_int(shown);
    if (right_clicked() && *v != reset) {
        *v = reset;
        changed = true;
    }
    return result(changed);
}

Edit drag_vec3(const char* id, float v[3], const Num& n, const float reset[3], bool* link) {
    const bool link_pressed = link && link_icon(id, link);
    float shown[3] = {v[0] * n.ratio, v[1] * n.ratio, v[2] * n.ratio};
    const float before[3] = {shown[0], shown[1], shown[2]};
    value_width();
    bool changed = number_fields(id, shown, 3, n, true);
    if (changed && link && *link) {
        // 変わった 1 つに合わせて、ほかの 2 つを同じ比率で
        for (int i = 0; i < 3; ++i) {
            if (shown[i] == before[i]) continue;
            const float value = shown[i];
            for (int k = 0; k < 3; ++k) shown[k] = before[k];
            scene3d::scale_linked(shown, i, value, n.lo, n.hi);
            break;
        }
    }
    if (right_clicked() && (v[0] != reset[0] || v[1] != reset[1] || v[2] != reset[2])) {
        for (int i = 0; i < 3; ++i) shown[i] = reset[i] * n.ratio;
        changed = true;
    }
    if (changed) {
        for (int i = 0; i < 3; ++i) v[i] = shown[i] / n.ratio;
    }
    Edit e = result(changed);
    if (link_pressed) e.changed = e.finished = true;
    return e;
}

Edit drag_int2(const char* id, int v[2], float speed, int lo, int hi, const char* unit, const int reset[2]) {
    value_width();
    float shown[2] = {static_cast<float>(v[0]), static_cast<float>(v[1])};
    bool changed = number_fields(id, shown, 2, int_look(speed, lo, hi, unit, {}), false);
    if (changed) {
        v[0] = to_int(shown[0]);
        v[1] = to_int(shown[1]);
    }
    if (right_clicked() && (v[0] != reset[0] || v[1] != reset[1])) {
        v[0] = reset[0];
        v[1] = reset[1];
        changed = true;
    }
    return result(changed);
}

Edit drag_float2(const char* id, float v[2], const Num& n, const float reset[2]) {
    float shown[2] = {v[0] * n.ratio, v[1] * n.ratio};
    value_width();
    bool changed = number_fields(id, shown, 2, n, false);
    if (right_clicked() && (v[0] != reset[0] || v[1] != reset[1])) {
        shown[0] = reset[0] * n.ratio;
        shown[1] = reset[1] * n.ratio;
        changed = true;
    }
    if (changed) {
        v[0] = shown[0] / n.ratio;
        v[1] = shown[1] / n.ratio;
    }
    return result(changed);
}

Edit combo(const char* id, int* cur, const char* const* names, int count) {
    const int before = std::clamp(*cur, 0, count - 1);
    int idx = before;
    bool changed = false;
    if (begin_combo(id, names[before])) {
        for (int i = 0; i < count; ++i) {
            if (selectable(names[i], i == before) && i != before) {
                idx = i;
                changed = true;
            }
        }
        end_combo();
    }
    if (changed) *cur = idx;
    Edit e;
    e.changed = e.finished = changed;  // 選んだらすぐ確定
    return e;
}

bool begin_combo(const char* id, const char* preview) {
    value_width();
    return combo_frame(id, preview, 20);
}

bool begin_combo_width(const char* id, const char* preview, float width) {
    ImGui::SetNextItemWidth(width);
    return combo_frame(id, preview, 8);
}

void end_combo() {
    ImGui::PopStyleVar();
    ImGui::EndCombo();
}

namespace {
// 英字は大文字・小文字を区別せずに含むか
bool contains_text(const std::string& text, const std::string& part) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return std::search(text.begin(), text.end(), part.begin(), part.end(),
                       [&](char a, char b) { return lower(a) == lower(b); }) != text.end();
}
}  // namespace

Edit search_combo(const char* id, std::string* value, const std::vector<std::string>& list) {
    Edit e;
    value_width();
    if (!combo_frame(id, value->c_str(), 20)) return e;
    static std::string filter;  // 開いている一覧は 1 つだけなので共有する
    const bool appearing = ImGui::IsWindowAppearing();
    if (appearing) {
        filter.clear();
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##filter", "検索", &filter);
    std::vector<int> shown;
    shown.reserve(list.size());
    int selected_row = -1;
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (!filter.empty() && !contains_text(list[i], filter)) continue;
        if (list[i] == *value) selected_row = static_cast<int>(shown.size());
        shown.push_back(static_cast<int>(i));
    }
    ImGui::BeginChild("##list", ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 14.0f));
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(shown.size()));
    if (appearing && selected_row >= 0) clipper.IncludeItemByIndex(selected_row);
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const std::string& name = list[static_cast<std::size_t>(shown[static_cast<std::size_t>(row)])];
            const bool selected = row == selected_row;
            if (selectable(name.c_str(), selected)) {
                if (name != *value) {
                    *value = name;
                    e.changed = e.finished = true;
                }
                ImGui::CloseCurrentPopup();
            }
            if (selected && appearing) ImGui::SetScrollHereY();
        }
    }
    if (shown.empty()) note_inline("見つかりません");
    ImGui::EndChild();
    end_combo();
    return e;
}

bool menu_item(const char* label, const char* help_text, bool selected) {
    const bool pressed = selectable(label, selected);
    help(help_text);
    return pressed;
}

void open_menu(const char* id) { ImGui::OpenPopup(id); }
bool begin_menu(const char* id) { return list_spacing(ImGui::BeginPopup(id)); }
bool begin_panel_menu(const char* id) {
    ImGui::SetNextWindowSize(ImVec2(px(kPopupWidth), 0.0f));
    const bool open = ImGui::BeginPopup(id);
    if (open) ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, ImGui::GetStyle().ItemSpacing.y);  // 設定の行の間のまま (end_menu で戻す)
    return open;
}
void end_menu() {
    ImGui::PopStyleVar();
    ImGui::EndPopup();
}

void reserve_right(float width) { g_reserve = width + px(space::s); }

Edit check(const char* id, bool* v) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(ImGui::GetContentRegionAvail().x - check_width(id), 0.0f));
    const bool pressed = switch_button(id, *v);
    if (pressed) *v = !*v;
    return result(pressed);
}

Edit color_edit(const char* id, float rgb[3], const float reset[3]) {
    value_width();
    bool changed = ImGui::ColorEdit3(id, rgb,
                                     ImGuiColorEditFlags_DisplayHex | ImGuiColorEditFlags_NoOptions |
                                         ImGuiColorEditFlags_NoLabel | ImGuiColorEditFlags_NoDragDrop);
    if (right_clicked() && (rgb[0] != reset[0] || rgb[1] != reset[1] || rgb[2] != reset[2])) {
        for (int i = 0; i < 3; ++i) rgb[i] = reset[i];
        changed = true;
    }
    return result(changed);
}

Edit text_input(const char* id, std::string* s) {
    value_width();
    return result(ImGui::InputText(id, s));
}

void value_text(const char* text) {
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, color::text_weak);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

void value_table(const char* id, const std::vector<std::string>& headers, const std::vector<std::vector<std::string>>& rows,
                 const std::vector<std::string>& details) {
    const auto cell = [](const std::string& s, bool right) {
        if (right) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(s.c_str()).x, 0.0f));
        ImGui::TextUnformatted(s.c_str());
    };
    if (!ImGui::BeginTable(id, static_cast<int>(headers.size()), ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_NoSavedSettings)) return;
    for (std::size_t i = 0; i < headers.size(); ++i) {
        // 数値の列は中身の幅に合わせる (ImGui に任せると、出した初めのフレームで狭くなる)
        float w = ImGui::CalcTextSize(headers[i].c_str()).x;
        for (const auto& row : rows) {
            if (i < row.size()) w = std::max(w, ImGui::CalcTextSize(row[i].c_str()).x);
        }
        ImGui::TableSetupColumn(headers[i].c_str(), i == 0 ? ImGuiTableColumnFlags_WidthStretch : ImGuiTableColumnFlags_WidthFixed, i == 0 ? 0.0f : w);
    }
    ImGui::TableNextRow();
    push_note_font();
    ImGui::PushStyleColor(ImGuiCol_Text, color::text_weak);
    for (std::size_t i = 0; i < headers.size(); ++i) {
        ImGui::TableNextColumn();
        cell(headers[i], i > 0);
    }
    ImGui::PopStyleColor();
    pop_font();
    for (std::size_t r = 0; r < rows.size(); ++r) {
        ImGui::TableNextRow();
        for (std::size_t i = 0; i < rows[r].size() && i < headers.size(); ++i) {
            ImGui::TableNextColumn();
            if (i == 0) {
                // 行全体で説明を出す (押しても何も起きない)
                ImGui::PushID(static_cast<int>(r));
                ImGui::PushStyleColor(ImGuiCol_HeaderActive, color::raised_hover);
                ImGui::PushStyleColor(ImGuiCol_HeaderHovered, color::raised_hover);
                ImGui::Selectable(rows[r][i].c_str(), false, ImGuiSelectableFlags_SpanAllColumns);
                ImGui::PopStyleColor(2);
                ImGui::PopID();
                if (r < details.size()) help(details[r].c_str());
            } else {
                cell(rows[r][i], true);
            }
        }
    }
    ImGui::EndTable();
}

bool check_inline(const char* label, bool* v, const char* help_text) {
    const bool pressed = switch_button(label, *v);
    if (pressed) *v = !*v;
    help(help_text);
    return pressed;
}

bool arrow_button(const char* id, ImGuiDir dir) {
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, px(kRadiusButton));
    const bool pressed = ImGui::ArrowButton(id, dir);
    ImGui::PopStyleVar();
    return pressed;
}

bool radio(const char* label, bool active) { return radio_button(label, active); }

void note_inline(const char* fmt, ...) {
    push_note_font();
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, color::text_weak);
    va_list args;
    va_start(args, fmt);
    ImGui::TextV(fmt, args);
    va_end(args);
    ImGui::PopStyleColor();
    pop_font();
}

float row_height() { return std::floor(px(kRowHeight)) - ImGui::GetStyle().ItemSpacing.y; }

bool list_item(const char* label, bool selected, float right_space, const char* badge, ImU32 badge_color) {
    const float w = std::max(ImGui::GetContentRegionAvail().x - right_space, px(kMinArea));
    if (!badge) return selectable(label, selected, ImGuiSelectableFlags_AllowOverlap, ImVec2(w, row_height()));
    const bool pressed = selectable("##row", selected, ImGuiSelectableFlags_AllowOverlap, ImVec2(w, row_height()));
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    const float y = mn.y + (mx.y - mn.y - ImGui::GetTextLineHeight()) * 0.5f, x = ImGui::GetStyle().ItemSpacing.x * 0.5f;
    const float badge_x = mx.x - x - ImGui::CalcTextSize(badge).x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(mn, ImVec2(std::max(badge_x - px(space::s), mn.x), mx.y), true);
    dl->AddText(ImVec2(mn.x + x, y), color::text, label);
    dl->PopClipRect();
    dl->AddText(ImVec2(badge_x, y), selected ? color::text : badge_color, badge);
    return pressed;
}

bool list_item_sub(const char* label, const char* sub, bool selected) {
    const float w = std::max(ImGui::GetContentRegionAvail().x, px(kMinArea));
    const bool pressed = selectable("##row", selected, ImGuiSelectableFlags_None, ImVec2(w, row_height()));
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    const float y = mn.y + (mx.y - mn.y - ImGui::GetTextLineHeight()) * 0.5f;
    const float gap = px(space::s);
    // 右の文は行の半分まで
    const float sub_w = sub && sub[0] ? std::min(ImGui::CalcTextSize(sub).x, (mx.x - mn.x) * 0.5f) : 0.0f;
    const float name_end = mx.x - (sub_w > 0.0f ? sub_w + gap : 0.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(mn, ImVec2(name_end, mx.y), true);
    dl->AddText(ImVec2(mn.x, y), color::text, label);
    dl->PopClipRect();
    if (sub_w > 0.0f) {
        dl->PushClipRect(ImVec2(mx.x - sub_w, mn.y), mx, true);
        dl->AddText(ImVec2(mx.x - sub_w, y), selected ? color::text : color::text_weak, sub);
        dl->PopClipRect();
    }
    if (mn.x + ImGui::CalcTextSize(label).x > name_end) help(label);
    return pressed;
}

void row_list(const char* id, int count, int max_rows, const std::function<void(int)>& row) {
    const float h = std::floor(px(kRowHeight)) * static_cast<float>(std::clamp(count, 1, std::max(max_rows, 1))) +
                    ImGui::GetStyle().WindowPadding.y * 2.0f;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::frame);  // 入力欄と同じく、周りより沈める
    const bool visible = ImGui::BeginChild(id, ImVec2(0.0f, h), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor();
    if (visible) {
        ImGuiListClipper clipper;
        clipper.Begin(count);
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                ImGui::PushID(i);
                row(i);
                ImGui::PopID();
            }
        }
    }
    ImGui::EndChild();
}

void begin_indent() { ImGui::Indent(); }
void end_indent() { ImGui::Unindent(); }

bool tree_toggle(const char* id, bool open, bool has_children) {
    const float w = icon_width();
    bool pressed = false;
    if (has_children) {
        pressed = ImGui::InvisibleButton(id, ImVec2(w, row_height()));
        help(open ? "閉じる" : "開く");
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        const ImVec2 c((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f);
        const float r = std::min(px(kIconSize), w) * 0.25f;
        const ImU32 col = ImGui::IsItemHovered() ? color::text : color::text_weak;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (open) {
            dl->AddTriangleFilled(ImVec2(c.x - r, c.y - r * 0.5f), ImVec2(c.x + r, c.y - r * 0.5f), ImVec2(c.x, c.y + r * 0.7f), col);
        } else {
            dl->AddTriangleFilled(ImVec2(c.x - r * 0.5f, c.y - r), ImVec2(c.x - r * 0.5f, c.y + r), ImVec2(c.x + r * 0.7f, c.y), col);
        }
    } else {
        ImGui::Dummy(ImVec2(w, row_height()));
    }
    ImGui::SameLine(0.0f, px(space::xs));
    return pressed;
}

void drag_source(const char* type, const std::string& payload, const char* label) {
    if (!ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) return;
    ImGui::SetDragDropPayload(type, payload.data(), payload.size());
    // マウスの横に運んでいる物の名前
    ImGui::SetTooltip("%s", label);
    ImGui::EndDragDropSource();
}

namespace {
bool accept(const char* type, std::string* payload) {
    const ImGuiPayload* p = ImGui::AcceptDragDropPayload(type);
    if (!p) return false;
    if (payload) payload->assign(static_cast<const char*>(p->Data), static_cast<std::size_t>(p->DataSize));
    return true;
}
}  // namespace

bool drop_target(const char* type, std::string* payload) {
    if (!ImGui::BeginDragDropTarget()) return false;
    const bool dropped = accept(type, payload);
    ImGui::EndDragDropTarget();
    return dropped;
}

DropSpot drop_spot(const char* id, const char* type, ImVec2 mn, ImVec2 mx, float head_h, bool into, std::string* payload,
                   bool* dropped) {
    *dropped = false;
    if (!ImGui::BeginDragDropTargetCustom(ImRect(mn, mx), ImGui::GetID(id))) return DropSpot::None;
    DropSpot spot = DropSpot::None;
    const ImGuiPayload* p =
        ImGui::AcceptDragDropPayload(type, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
    if (p) {
        const float t = (ImGui::GetIO().MousePos.y - mn.y) / std::max(head_h, 1.0f);
        const float edge = into ? 0.25f : 0.5f;
        spot = t < edge ? DropSpot::Before : t >= 1.0f - edge ? DropSpot::After : DropSpot::Into;
        if (p->IsDelivery()) {
            *dropped = true;
            if (payload) payload->assign(static_cast<const char*>(p->Data), static_cast<std::size_t>(p->DataSize));
        }
    }
    ImGui::EndDragDropTarget();
    return spot;
}

void drop_line(float x0, float x1, float y) {
    ImGui::GetWindowDrawList()->AddLine(ImVec2(x0, y), ImVec2(x1, y), color::accent, px(kLineBold));
}
void drop_frame(ImVec2 mn, ImVec2 mx) {
    ImGui::GetWindowDrawList()->AddRect(mn, mx, color::accent, px(kRadiusButton), 0, px(kLineBold));
}

void drag_scroll(const char* type) {
    const ImGuiPayload* active = ImGui::GetDragDropPayload();
    if (!active || !active->IsDataType(type)) return;
    const ImVec2 mn = ImGui::GetWindowPos(), size = ImGui::GetWindowSize(), mouse = ImGui::GetIO().MousePos;
    if (mouse.x < mn.x || mouse.x > mn.x + size.x) return;
    const float edge = ImGui::GetFrameHeight();
    const float step = edge * 12.0f * ImGui::GetIO().DeltaTime;  // 1 秒に 12 行
    if (mouse.y < mn.y + edge) ImGui::SetScrollY(ImGui::GetScrollY() - step);
    if (mouse.y > mn.y + size.y - edge) ImGui::SetScrollY(ImGui::GetScrollY() + step);
}

bool drop_space(const char* id, const char* type, const char* hint, std::string* payload) {
    const ImGuiPayload* active = ImGui::GetDragDropPayload();
    if (!active || !active->IsDataType(type)) return false;
    const float w = std::max(ImGui::GetContentRegionAvail().x, px(kMinArea));
    const float h = ImGui::GetTextLineHeight() + ImGui::GetStyle().FramePadding.y * 2.0f;
    ImGui::InvisibleButton(id, ImVec2(w, h));
    const ImVec2 mn = ImGui::GetItemRectMin();
    push_note_font();
    ImGui::GetWindowDrawList()->AddText(ImVec2(mn.x + px(space::s), mn.y + ImGui::GetStyle().FramePadding.y),
                                        color::text_weak, hint);
    pop_font();
    return drop_target(type, payload);
}

float icon_width() { return ImGui::GetTextLineHeight(); }

bool icon_toggle(const char* id, Icon icon, bool on, const char* help_text) {
    ImGui::SameLine(0.0f, px(space::xs));
    const float w = icon_width();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(w, row_height()));
    help(help_text);
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    // 「普通の状態」(表示している・ロックしていない) は薄く、変えた状態ははっきり出す
    const bool eye = icon == Icon::Visible, strong = eye ? !on : on;
    const Icon shown = eye ? (on ? Icon::Visible : Icon::Hidden) : (on ? Icon::Lock : Icon::Unlock);
    draw_icon(ImGui::GetWindowDrawList(), shown, ImVec2((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f), px(kIconSize),
              hovered || strong ? color::text : color::text_weak);
    return pressed;
}

int tool_icon(const char* id, ToolIcon icon, const char* help_text, bool enabled, bool same_line) {
    const float s = px(kToolIconSize), gap = px(space::xs);
    if (same_line) {
        const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        if (ImGui::GetItemRectMax().x + gap + s <= right) ImGui::SameLine(0.0f, gap);
    }
    ImGui::BeginDisabled(!enabled);
    ImGui::InvisibleButton(id, ImVec2(s, s), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    int clicked = 0;
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) clicked = 1;
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) clicked = 2;
    ImGui::EndDisabled();
    help(help_text);
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(mn, mx, held ? color::raised_active : hovered ? color::raised_hover : color::raised, px(kRadiusButton));
    const ImU32 col = !enabled ? color::text_weak : hovered ? color::text : color::text_weak;
    const float line = px(kLine) * 1.5f;
    const ImVec2 c((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f);
    const float r = s * 0.3f;  // 絵の半分の大きさ
    constexpr float kPi = 3.14159265f;
    switch (icon) {
        case ToolIcon::Box: {
            // 正面の四角と、右上へずらした奥の辺
            const float d = r * 0.45f, h = r - d * 0.5f;
            const ImVec2 a(c.x - h - d * 0.5f, c.y - h + d * 0.5f), b(c.x + h - d * 0.5f, c.y + h + d * 0.5f);
            dl->AddRect(a, b, col, 0.0f, 0, line);
            dl->AddLine(a, ImVec2(a.x + d, a.y - d), col, line);
            dl->AddLine(ImVec2(b.x, a.y), ImVec2(b.x + d, a.y - d), col, line);
            dl->AddLine(ImVec2(b.x, b.y), ImVec2(b.x + d, b.y - d), col, line);
            dl->AddLine(ImVec2(a.x + d, a.y - d), ImVec2(b.x + d, a.y - d), col, line);
            dl->AddLine(ImVec2(b.x + d, a.y - d), ImVec2(b.x + d, b.y - d), col, line);
            break;
        }
        case ToolIcon::Sphere:
            dl->AddCircle(c, r, col, 0, line);
            dl->AddEllipse(c, ImVec2(r, r * 0.35f), col, 0.0f, 0, line);
            break;
        case ToolIcon::Cylinder: {
            const ImVec2 e(r * 0.75f, r * 0.28f);
            const float top = c.y - r + e.y, bottom = c.y + r - e.y;
            dl->AddEllipse(ImVec2(c.x, top), e, col, 0.0f, 0, line);
            dl->AddLine(ImVec2(c.x - e.x, top), ImVec2(c.x - e.x, bottom), col, line);
            dl->AddLine(ImVec2(c.x + e.x, top), ImVec2(c.x + e.x, bottom), col, line);
            dl->PathEllipticalArcTo(ImVec2(c.x, bottom), e, 0.0f, 0.0f, kPi);
            dl->PathStroke(col, ImDrawFlags_None, line);
            break;
        }
        case ToolIcon::Cone: {
            const ImVec2 e(r * 0.8f, r * 0.28f);
            const float bottom = c.y + r - e.y;
            dl->AddLine(ImVec2(c.x, c.y - r), ImVec2(c.x - e.x, bottom), col, line);
            dl->AddLine(ImVec2(c.x, c.y - r), ImVec2(c.x + e.x, bottom), col, line);
            dl->AddEllipse(ImVec2(c.x, bottom), e, col, 0.0f, 0, line);
            break;
        }
        case ToolIcon::Plane: {
            const float w = r, h = r * 0.55f, k = r * 0.4f;
            dl->AddQuad(ImVec2(c.x - w + k, c.y - h), ImVec2(c.x + w, c.y - h), ImVec2(c.x + w - k, c.y + h),
                        ImVec2(c.x - w, c.y + h), col, line);
            break;
        }
        case ToolIcon::Torus:
            dl->AddEllipse(c, ImVec2(r, r * 0.6f), col, 0.0f, 0, line);
            dl->AddEllipse(c, ImVec2(r * 0.4f, r * 0.2f), col, 0.0f, 0, line);
            break;
        case ToolIcon::Gem: {
            // 横から見たブリリアントカット: 上の台形と、下の先へ集まる線
            const float girdle = c.y - r * 0.3f, top = c.y - r * 0.8f, w = r * 0.55f;
            const ImVec2 tip(c.x, c.y + r * 0.9f), left(c.x - r, girdle), right(c.x + r, girdle);
            const ImVec2 outline[5] = {ImVec2(c.x - w, top), ImVec2(c.x + w, top), right, tip, left};
            dl->AddPolyline(outline, 5, col, ImDrawFlags_Closed, line);
            dl->AddLine(left, right, col, line);
            dl->AddLine(ImVec2(c.x - r * 0.35f, girdle), tip, col, line);
            dl->AddLine(ImVec2(c.x + r * 0.35f, girdle), tip, col, line);
            break;
        }
        case ToolIcon::Quartz: {
            // 先のとがった六角柱 (手前の 1 面と左右の面)
            const float w = r * 0.6f, in = r * 0.25f, shoulder = c.y - r * 0.35f, bottom = c.y + r;
            const ImVec2 tip(c.x, c.y - r);
            const ImVec2 outline[5] = {tip, ImVec2(c.x + w, shoulder), ImVec2(c.x + w, bottom), ImVec2(c.x - w, bottom),
                                       ImVec2(c.x - w, shoulder)};
            dl->AddPolyline(outline, 5, col, ImDrawFlags_Closed, line);
            for (const float side : {-in, in}) {
                dl->AddLine(tip, ImVec2(c.x + side, shoulder), col, line);
                dl->AddLine(ImVec2(c.x + side, shoulder), ImVec2(c.x + side, bottom), col, line);
            }
            break;
        }
        case ToolIcon::Light:
            light_glyph(dl, c, r, col, line, false);
            break;
        case ToolIcon::Model: {
            // 斜めから見た立方体 (六角形と、中心から 3 本の辺)。読み込んだモデル
            ImVec2 p[6];
            for (int i = 0; i < 6; ++i) {
                const float a = (static_cast<float>(i) * 60.0f - 90.0f) * kPi / 180.0f;
                p[i] = ImVec2(c.x + std::cos(a) * r, c.y + std::sin(a) * r);
            }
            dl->AddPolyline(p, 6, col, ImDrawFlags_Closed, line);
            for (const int i : {1, 3, 5}) dl->AddLine(c, p[i], col, line);
            break;
        }
        case ToolIcon::ExtrudeRectangle:
            dl->AddRect(ImVec2(c.x - r, c.y - r * 0.65f), ImVec2(c.x + r, c.y + r * 0.65f), col, 0.0f, 0, line);
            break;
        case ToolIcon::ExtrudeEllipse:
            dl->AddEllipse(c, ImVec2(r, r * 0.75f), col, 0.0f, 0, line);
            break;
        case ToolIcon::ExtrudePolygon:
        case ToolIcon::ExtrudeStar: {
            // 外接円に頂点 (最初が真上)。星は内側の頂点を挟む
            const bool star = icon == ToolIcon::ExtrudeStar;
            const int n = star ? 10 : 6;
            ImVec2 p[10];
            for (int i = 0; i < n; ++i) {
                const float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(n);
                const float k = star && (i % 2) ? 0.45f : 1.0f;
                p[i] = ImVec2(c.x + std::sin(a) * r * k, c.y - std::cos(a) * r * k);
            }
            dl->AddPolyline(p, n, col, ImDrawFlags_Closed, line);
            break;
        }
        case ToolIcon::ExtrudeHeart: {
            // 2 つの山 (ベジェ) と下の先
            const ImVec2 top(c.x, c.y - r * 0.45f), tip(c.x, c.y + r);
            dl->PathLineTo(top);
            dl->PathBezierCubicCurveTo(ImVec2(c.x + r * 0.3f, c.y - r * 1.1f), ImVec2(c.x + r * 1.25f, c.y - r * 0.8f), tip);
            dl->PathBezierCubicCurveTo(ImVec2(c.x - r * 1.25f, c.y - r * 0.8f), ImVec2(c.x - r * 0.3f, c.y - r * 1.1f), top);
            dl->PathStroke(col, ImDrawFlags_Closed, line);
            break;
        }
        case ToolIcon::ExtrudePath: {
            // ベジェの線と、両端の点・片方のハンドル (パスを描く)
            const ImVec2 a(c.x - r, c.y + r * 0.6f), b(c.x + r, c.y - r * 0.6f);
            const ImVec2 h(c.x - r * 0.1f, c.y - r * 0.9f);
            dl->AddBezierCubic(a, h, ImVec2(c.x + r * 0.1f, c.y + r * 0.9f), b, col, line);
            dl->AddLine(a, h, col, line * 0.5f);
            const float k = r * 0.22f;
            dl->AddRectFilled(ImVec2(a.x - k, a.y - k), ImVec2(a.x + k, a.y + k), col);
            dl->AddRectFilled(ImVec2(b.x - k, b.y - k), ImVec2(b.x + k, b.y + k), col);
            dl->AddCircleFilled(h, k, col);
            break;
        }
        case ToolIcon::Revolve: {
            // つぼの形 (左右対称の線) と、真ん中の軸 (点線)
            const float top = c.y - r, bottom = c.y + r;
            for (const float side : {-1.0f, 1.0f}) {
                const ImVec2 lip(c.x + side * r * 0.45f, top);
                const ImVec2 foot(c.x + side * r * 0.5f, bottom);
                dl->AddBezierCubic(lip, ImVec2(c.x + side * r * 0.2f, c.y - r * 0.3f), ImVec2(c.x + side * r * 1.25f, c.y + r * 0.1f),
                                   foot, col, line);
            }
            dl->AddLine(ImVec2(c.x - r * 0.5f, bottom), ImVec2(c.x + r * 0.5f, bottom), col, line);
            for (int i = 0; i < 4; ++i) {
                const float y0 = top + r * 0.5f * static_cast<float>(i);
                dl->AddLine(ImVec2(c.x, y0), ImVec2(c.x, y0 + r * 0.25f), col, line * 0.5f);
            }
            break;
        }
        case ToolIcon::Sweep: {
            // 曲がった管: 並んだ 2 本の S 字の線と、手前の端の断面 (楕円)
            const float w = r * 0.32f;
            for (const float side : {-1.0f, 1.0f}) {
                const float d = side * w;
                dl->AddBezierCubic(ImVec2(c.x - r, c.y + r * 0.5f + d), ImVec2(c.x - r * 0.1f, c.y + r * 0.5f + d),
                                   ImVec2(c.x + r * 0.1f, c.y - r * 0.5f + d), ImVec2(c.x + r * 0.75f, c.y - r * 0.5f + d), col, line);
            }
            dl->AddEllipse(ImVec2(c.x + r * 0.75f, c.y - r * 0.5f), ImVec2(w * 0.55f, w), col, 0.0f, 0, line);
            break;
        }
        case ToolIcon::Cloud: {
            // 下が平らで、上に丸い 3 つの山 (左から右へ弧をつなぐ)
            const float base = c.y + r * 0.6f, side = r * 0.42f, top = r * 0.55f;
            dl->PathArcTo(ImVec2(c.x - r + side, base - side), side, kPi * 0.5f, kPi * 1.45f);
            dl->PathArcTo(ImVec2(c.x - r * 0.08f, base - r * 0.75f), top, kPi * 1.1f, kPi * 1.85f);
            dl->PathArcTo(ImVec2(c.x + r - side, base - side), side, kPi * 1.55f, kPi * 2.5f);
            dl->PathStroke(col, ImDrawFlags_Closed, line);
            break;
        }
        case ToolIcon::Motes: {
            // 大きさの違う、ばらばらに漂う粒
            constexpr float kDots[][3] = {{-0.6f, -0.45f, 0.2f}, {0.2f, -0.75f, 0.12f}, {0.65f, -0.15f, 0.26f}, {-0.1f, 0.05f, 0.14f}, {-0.7f, 0.5f, 0.13f}, {0.15f, 0.7f, 0.22f}};
            for (const auto& d : kDots) dl->AddCircleFilled(ImVec2(c.x + r * d[0], c.y + r * d[1]), std::max(r * d[2], 1.0f), col);
            break;
        }
        case ToolIcon::Camera:
            camera_glyph(dl, c, r, col, line, false);
            break;
        case ToolIcon::Text: {
            const char* t = "T";
            push_heading_font();
            const ImVec2 ts = ImGui::CalcTextSize(t);
            dl->AddText(ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), col, t);
            pop_font();
            break;
        }
    }
    return clicked;
}

void light_glyph(ImDrawList* dl, ImVec2 c, float r, ImU32 col, float line, bool filled) {
    const float core = r * 0.45f;
    if (filled) {
        dl->AddCircleFilled(c, core, col);
    } else {
        dl->AddCircle(c, core, col, 0, line);
    }
    for (int i = 0; i < 8; ++i) {
        const float a = static_cast<float>(i) * 0.7853982f;
        const float x = std::cos(a), y = std::sin(a);
        dl->AddLine(ImVec2(c.x + x * r * 0.65f, c.y + y * r * 0.65f), ImVec2(c.x + x * r, c.y + y * r), col, line);
    }
}

void camera_glyph(ImDrawList* dl, ImVec2 c, float r, ImU32 col, float line, bool filled) {
    // 箱 (左 3/4) と、右へ開くレンズ (台形)
    const float h = r * 0.55f;
    const ImVec2 a(c.x - r, c.y - h), b(c.x + r * 0.3f, c.y + h);
    const ImVec2 lens[4] = {ImVec2(b.x, c.y - h * 0.35f), ImVec2(c.x + r, c.y - h * 0.8f), ImVec2(c.x + r, c.y + h * 0.8f),
                            ImVec2(b.x, c.y + h * 0.35f)};
    if (filled) {
        dl->AddRectFilled(a, b, col, r * 0.12f);
        dl->AddConvexPolyFilled(lens, 4, col);
    } else {
        dl->AddRect(a, b, col, r * 0.12f, 0, line);
        dl->AddPolyline(lens, 4, col, ImDrawFlags_Closed, line);
    }
}

bool begin_area_menu(const char* id) {
    return list_spacing(ImGui::BeginPopupContextWindow(id, ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems));
}

bool begin_submenu(const char* label, bool enabled) { return ImGui::BeginMenu(label, enabled); }
void end_submenu() { ImGui::EndMenu(); }

bool begin_item_menu(const char* id) { return list_spacing(ImGui::BeginPopupContextItem(id)); }

bool command(const char* label, const char* shortcut, const char* help_text, bool enabled) {
    const bool pressed = ImGui::MenuItem(label, shortcut, false, enabled);
    help(help_text);
    return pressed;
}

bool tab(const char* label, bool active, const char* help_text) {
    const ImVec2 ts = ImGui::CalcTextSize(label, label_end(label));
    const ImGuiStyle& st = ImGui::GetStyle();
    const ImVec2 size(ts.x + st.FramePadding.x * 2.0f, ImGui::GetFrameHeight());
    const bool pressed = ImGui::InvisibleButton(label, size);
    help(help_text);
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (hovered && !active) dl->AddRectFilled(mn, mx, color::raised_hover, px(kRadiusButton));
    dl->AddText(ImVec2(mn.x + st.FramePadding.x, mn.y + st.FramePadding.y), active || hovered ? color::text : color::text_weak,
                label, label_end(label));
    if (active) dl->AddLine(ImVec2(mn.x, mx.y - px(kLine)), ImVec2(mx.x, mx.y - px(kLine)), color::accent, px(kLineBold));
    return pressed;
}

namespace {
// 画像か、描いている途中の灰色の丸
void draw_image(ImDrawList* dl, ImTextureID tex, ImVec2 mn, ImVec2 size) {
    if (tex) {
        dl->AddImage(ImTextureRef(tex), mn, ImVec2(mn.x + size.x, mn.y + size.y));
    } else {
        dl->AddCircleFilled(ImVec2(mn.x + size.x * 0.5f, mn.y + size.y * 0.5f), std::min(size.x, size.y) * kThumbPlaceholder,
                            color::raised_active);
    }
}
void draw_image(ImDrawList* dl, ImTextureID tex, ImVec2 mn, float size) { draw_image(dl, tex, mn, ImVec2(size, size)); }
}  // namespace

void image(ImTextureID tex, float size) {
    const ImVec2 mn = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(size, size));
    draw_image(ImGui::GetWindowDrawList(), tex, mn, size);
}

ImVec2 thumbnail_cell_size(ImVec2 size) { return ImVec2(size.x, size.y + px(space::xs) * 2.0f + ImGui::GetTextLineHeight()); }
ImVec2 thumbnail_cell_size(float size) { return thumbnail_cell_size(ImVec2(size, size)); }

void begin_thumbnail_grid(const char* id, float height) { ImGui::BeginChild(id, ImVec2(0.0f, height), ImGuiChildFlags_None); }
void end_thumbnail_grid() { ImGui::EndChild(); }

bool thumbnail_cell(const char* id, ImTextureID tex, float size, const char* name, const char* sub, bool selected) {
    return thumbnail_cell(id, tex, ImVec2(size, size), name, sub, selected);
}

bool thumbnail_cell(const char* id, ImTextureID tex, ImVec2 size, const char* name, const char* sub, bool selected,
                    const char* help_text) {
    const ImVec2 cell = thumbnail_cell_size(size);
    const bool pressed = ImGui::InvisibleButton(id, cell, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (selected || hovered) {
        dl->AddRectFilled(mn, mx, selected ? color::accent_bg : color::raised_hover, px(kRadiusButton));
    }
    const float pad = px(space::xs);
    draw_image(dl, tex, ImVec2(mn.x + pad, mn.y + pad), ImVec2(size.x - pad * 2.0f, size.y - pad * 2.0f));
    // 名前 (はみ出す所は切る) と、その右に薄く sub
    const float text_y = mn.y + size.y + px(space::xs) * 0.5f;
    const ImVec2 sub_size = sub && *sub ? ImGui::CalcTextSize(sub) : ImVec2(0.0f, 0.0f);
    const float gap = sub_size.x > 0.0f ? px(space::xs) : 0.0f;
    const float name_w = std::min(ImGui::CalcTextSize(name).x, std::max(cell.x - sub_size.x - gap - pad * 2.0f, 0.0f));
    const float x0 = mn.x + std::max((cell.x - name_w - gap - sub_size.x) * 0.5f, pad);
    dl->PushClipRect(ImVec2(x0, text_y), ImVec2(x0 + name_w, text_y + ImGui::GetTextLineHeight()), true);
    dl->AddText(ImVec2(x0, text_y), color::text, name);
    dl->PopClipRect();
    if (sub_size.x > 0.0f) dl->AddText(ImVec2(x0 + name_w + gap, text_y), color::text_weak, sub);
    if (selected) dl->AddRect(mn, mx, color::accent, px(kRadiusButton), 0, px(kLineBold));
    // 名前が切れているときは全部を吹き出しに
    if (help_text) {
        help(help_text);
    } else if (hovered && name_w < ImGui::CalcTextSize(name).x) {
        ImGui::SetItemTooltip("%s", name);
    }
    return pressed;
}

bool image_button(const char* id, ImTextureID tex, const char* help_text) {
    const float h = ImGui::GetFrameHeight();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(h, h));
    help(help_text);
    const ImVec2 mn = ImGui::GetItemRectMin();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(mn, ImVec2(mn.x + h, mn.y + h), ImGui::IsItemHovered() ? color::raised_hover : color::raised,
                      px(kRadiusButton));
    draw_image(dl, tex, mn, h);
    return pressed;
}

bool add_image_button(const char* id, const char* help_text) {
    const float h = ImGui::GetFrameHeight();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(h, h));
    help(help_text);
    const ImVec2 mn = ImGui::GetItemRectMin();
    const bool hot = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(mn, ImVec2(mn.x + h, mn.y + h), hot ? color::raised_hover : color::raised, px(kRadiusButton));
    draw_icon(dl, Icon::Plus, ImVec2(mn.x + h * 0.5f, mn.y + h * 0.5f), px(kIconSize), hot ? color::text : color::text_weak);
    return pressed;
}

Edit rename_input(const char* id, std::string* s, float width) {
    const ImGuiID iid = ImGui::GetID(id);
    static ImGuiID focused = 0;  // 入力を始めた欄
    static std::string original;
    if (focused != iid) {
        focused = iid;
        original = *s;
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(width);
    Edit e;
    e.changed = ImGui::InputText(id, s, ImGuiInputTextFlags_AutoSelectAll);
    if (ImGui::IsItemDeactivated()) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            *s = original;
            e.changed = false;
        }
        e.finished = true;
        focused = 0;
    }
    return e;
}

DropPeek drop_peek(const char* type, std::string* payload) {
    DropPeek r;
    if (!ImGui::BeginDragDropTarget()) return r;
    const ImGuiPayload* p =
        ImGui::AcceptDragDropPayload(type, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
    if (p) {
        r.hovering = true;
        r.dropped = p->IsDelivery();
        if (payload) payload->assign(static_cast<const char*>(p->Data), static_cast<std::size_t>(p->DataSize));
    }
    ImGui::EndDragDropTarget();
    return r;
}

void title(const char* kind, const char* name, const char* sub) {
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, color::text_weak);
    ImGui::TextUnformatted(kind);
    ImGui::PopStyleColor();
    ImGui::SameLine(0.0f, px(space::s));
    push_heading_font();
    ImGui::TextUnformatted(name && *name ? name : "(名前なし)");
    pop_font();
    if (sub && *sub) {
        ImGui::SameLine(0.0f, px(space::s));
        note_inline("%s", sub);
    }
}

Edit drag_number_width(const char* id, float* v, const Num& n, float reset, float width) {
    float shown = *v * n.ratio;
    ImGui::SetNextItemWidth(width);
    bool changed = number_field(id, &shown, n);
    if (right_clicked() && *v != reset) {
        shown = reset * n.ratio;
        changed = true;
    }
    if (changed) *v = shown / n.ratio;
    return result(changed);
}

bool command_check(const char* label, bool checked, const char* help_text, bool enabled) {
    const bool pressed = ImGui::MenuItem(label, nullptr, checked, enabled);
    help(help_text);
    return pressed;
}

void menu_separator() { ImGui::Separator(); }

bool button(const char* label, const char* help_text) {
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, px(kRadiusButton));
    const bool pressed = ImGui::Button(label);
    ImGui::PopStyleVar();
    help(help_text);
    return pressed;
}

void same_line_or_wrap(float next_width, float spacing) {
    ImGui::SameLine(0.0f, spacing);
    if (ImGui::GetContentRegionAvail().x < next_width) ImGui::NewLine();
}

float button_width(const char* label) { return ImGui::CalcTextSize(label, label_end(label)).x + ImGui::GetStyle().FramePadding.x * 2.0f; }
float radio_width(const char* label) {
    const char* end = label_end(label);
    return px(kRadioSize) + (end != label ? ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label, end).x : 0.0f);
}
float check_width(const char* label) {
    const char* end = label_end(label);
    return px(kSwitchWidth) + (end != label ? ImGui::CalcTextSize(label, end).x + px(space::s) : 0.0f);
}

void same_line_button(const char* next_label) { same_line_or_wrap(button_width(next_label)); }

bool small_button(const char* label, const char* help_text) {
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, px(kRadiusButton));
    ImGui::PushStyleVarY(ImGuiStyleVar_FramePadding, std::max(px(kSmallButtonHeight) - ImGui::GetTextLineHeight(), 0.0f) * 0.5f);
    const bool pressed = ImGui::ButtonEx(label, ImVec2(0.0f, 0.0f), ImGuiButtonFlags_AlignTextBaseLine);
    ImGui::PopStyleVar(2);
    help(help_text);
    return pressed;
}

void note(const char* text) {
    push_note_font();
    ImGui::PushStyleColor(ImGuiCol_Text, color::text_weak);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
    pop_font();
}

void warn(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, color::warn);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

void error(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, color::error);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

void begin_disabled(bool disabled) { ImGui::BeginDisabled(disabled); }
void end_disabled() { ImGui::EndDisabled(); }

void polar_plot(const char* id, const std::function<float(float)>& main, const std::function<float(float)>& sub) {
    constexpr float kPi = 3.14159265f;
    const float r = px(kPolarPlot), pad = px(space::xs);
    const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x, px(kMinArea)), 2.0f * (r + pad));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, size);
    if (!ImGui::IsItemVisible()) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y), color::bg, px(kRadiusFrame));
    const ImVec2 c(at.x + size.x * 0.5f, at.y + size.y * 0.5f);
    for (int i = 1; i <= 4; ++i) dl->AddCircle(c, r * static_cast<float>(i) * 0.25f, color::graph_line, 0, px(kLine));
    for (int i = 0; i < 6; ++i) {
        const float a = static_cast<float>(i) * kPi / 6.0f;
        const ImVec2 d(std::sin(a) * r, std::cos(a) * r);
        dl->AddLine(ImVec2(c.x - d.x, c.y - d.y), ImVec2(c.x + d.x, c.y + d.y), color::graph_line, px(kLine));
    }
    const auto curve = [&](const std::function<float(float)>& f, ImU32 col, float width) {
        for (int i = 0; i <= 360; ++i) {
            const float a = (static_cast<float>(i) - 180.0f) * kPi / 180.0f, v = std::clamp(f(a), 0.0f, 1.0f) * r;
            dl->PathLineTo(ImVec2(c.x + std::sin(a) * v, c.y + std::cos(a) * v));
        }
        dl->PathStroke(col, 0, width);
    };
    curve(sub, color::text_weak, px(kLine));
    curve(main, color::accent, px(kLineBold));
}

bool animating() { return g_moving_frame == ImGui::GetFrameCount(); }

void clipped_text(ImDrawList* dl, ImVec2 mn, ImVec2 mx, ImVec2 pos, ImU32 col, const char* text, const char* end) {
    const ImVec4 clip(mn.x, mn.y, mx.x, mx.y);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), pos, col, text, end, 0.0f, &clip);
}

void draw_diamond(ImDrawList* dl, ImVec2 c, float r, ImU32 col, bool filled) {
    const ImVec2 p[4] = {ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y)};
    if (filled) {
        dl->AddQuadFilled(p[0], p[1], p[2], p[3], col);
    } else {
        dl->AddQuad(p[0], p[1], p[2], p[3], col, px(kLineBold));
    }
}

void draw_dashed_hline(ImDrawList* dl, float x0, float x1, float y, float dash, float gap, ImU32 col, float thickness) {
    const float step = dash + gap;
    if (!(step > 0.0f)) return;
    // 見えている範囲だけ (x0 からの並びは変えない)
    const float left = std::max(x0, dl->GetClipRectMin().x), right = std::min(x1, dl->GetClipRectMax().x);
    for (float x = x0 + std::floor(std::max(left - x0, 0.0f) / step) * step; x < right; x += step) {
        dl->AddLine(ImVec2(x, y), ImVec2(std::min(x + dash, x1), y), col, thickness);
    }
}

bool splitter(const char* id, bool vertical, ImVec2 pos, ImVec2 size, float* edge) {
    // 重ねた区画より上でマウスを受けるように、つかめる帯だけの子の窓にする
    ImGui::SetCursorScreenPos(pos);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    const bool open = ImGui::BeginChild(id, size, ImGuiChildFlags_None,
                                        ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    bool dragging = false;
    if (open && size.x >= 1.0f && size.y >= 1.0f) {
        ImGui::InvisibleButton("##grab", size);
        const float mouse = vertical ? ImGui::GetIO().MousePos.x : ImGui::GetIO().MousePos.y;
        static float grab = 0.0f;  // つかんだ所と境目のずれ
        if (ImGui::IsItemActivated()) grab = mouse - *edge;
        const bool active = ImGui::IsItemActive();
        if (active || ImGui::IsItemHovered()) {
            ImGui::SetMouseCursor(vertical ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
            const ImU32 col = ImGui::GetColorU32(active ? ImGuiCol_SeparatorActive : ImGuiCol_SeparatorHovered);
            const ImVec2 a(vertical ? std::floor(*edge) : pos.x, vertical ? pos.y : std::floor(*edge));
            const ImVec2 b(vertical ? a.x : pos.x + size.x, vertical ? pos.y + size.y : a.y);
            ImGui::GetWindowDrawList()->AddLine(a, b, col, px(kLineBold));
        }
        if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
            *edge = mouse - grab;
            dragging = true;
        }
    }
    ImGui::EndChild();
    return dragging;
}

}  // namespace scene3d::plugin::ui
