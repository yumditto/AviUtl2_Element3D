// 共通の部品のうち、まとまりを作るもの: 見出し・形を選ぶ格子・アイコンのボタン・縦のタブ・カード (M2-63)
// 宣言は ui_widgets.hpp。値を変える部品 (数値・スイッチ・一覧など) は ui_widgets.cpp
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "imgui_internal.h"
#include "ui_widgets.hpp"

namespace scene3d::plugin::ui {

namespace {

ImVec2 middle(ImVec2 a, ImVec2 b) { return ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f); }

// 直前の部品の説明: 1 行目に名前とショートカットキー (薄く)、その下に説明
void name_tooltip(const char* name, const char* shortcut, const char* help_text) {
    if (!ImGui::BeginItemTooltip()) return;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * kTooltipEm);
    ImGui::TextUnformatted(name);
    if (shortcut && *shortcut) {
        ImGui::SameLine(0.0f, px(space::s));
        ImGui::PushStyleColor(ImGuiCol_Text, color::text_weak);
        ImGui::TextUnformatted(shortcut);
        ImGui::PopStyleColor();
    }
    if (help_text && *help_text) note(help_text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

}  // namespace

bool section(const char* title, bool default_open, const std::string& summary) {
    // 前の見出しが閉じていて、間に何も無いか (閉じた見出しは詰めて並べる)
    static ImGuiID last_window = 0;
    static float last_end = 0.0f;
    static int last_frame = -1;
    const ImGuiID window = ImGui::GetCurrentWindow()->ID;
    const float top = ImGui::GetCursorPosY();
    const bool follows = last_window == window && last_frame == ImGui::GetFrameCount() && std::fabs(last_end - top) < 0.5f;
    // 上の線。中身との間は 8 (窓の一番上には引かない)
    if (top > ImGui::GetStyle().WindowPadding.y + 1.0f) {
        const float half = ImGui::GetStyle().ItemSpacing.y * 0.5f;  // 線は、行と行の間の真ん中
        if (!follows) ImGui::SetCursorPosY(top + px(space::s) - half);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float y = std::floor(at.y - half);
        ImGui::GetWindowDrawList()->AddLine(ImVec2(at.x, y), ImVec2(at.x + ImGui::GetContentRegionAvail().x, y), color::border, px(kLine));
    }
    // 見出しの行。開閉は、名前ごとに窓が覚える
    const ImGuiID id = ImGui::GetID(title);
    ImGuiStorage* store = ImGui::GetStateStorage();
    bool open = store->GetBool(id, default_open);
    const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x, px(kMinArea)), ImGui::GetFrameHeight());
    // 物をドラッグしたまま乗せておくと開く (開いている見出しは閉じない)
    const bool pressed = ImGui::InvisibleButton(title, size, open ? ImGuiButtonFlags_None : static_cast<ImGuiButtonFlags>(ImGuiButtonFlags_PressedOnDragDropHold));
    if (pressed) {
        open = !open;
        store->SetBool(id, open);
    }
    if (!open) {
        last_window = window;
        last_end = ImGui::GetCursorPosY();
        last_frame = ImGui::GetFrameCount();
    }
    if (!ImGui::IsItemVisible()) return open;
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // 右端の印: 閉じているときは ›、開いているときはマウスが乗ったときだけ ⌄
    const float chevron = px(kChevronSize), cy = (mn.y + mx.y) * 0.5f;
    float right = mx.x - chevron;
    const ImU32 weak = ImGui::GetColorU32(hovered ? color::text : color::text_weak);
    if (!open || hovered) draw_icon(dl, open ? Icon::Down : Icon::Right, ImVec2(right + chevron * 0.5f, cy), chevron, weak);
    // 名前。右の要点より優先する (長い名前なら要点を切る)
    push_heading_font();
    const char* end = ImGui::FindRenderedTextEnd(title);
    const float name_w = ImGui::CalcTextSize(title, end).x;
    const float ty = cy - ImGui::GetTextLineHeight() * 0.5f;
    clipped_text(dl, mn, ImVec2(right - px(space::xs), mx.y), ImVec2(mn.x, ty), ImGui::GetColorU32(ImGuiCol_Text), title, end);
    pop_font();
    if (!open && !summary.empty()) {
        push_note_font();
        right -= px(space::xs);
        const float w = ImGui::CalcTextSize(summary.c_str()).x, left = mn.x + name_w + px(space::m);
        const float x = std::max(right - w, left);
        clipped_text(dl, ImVec2(left, mn.y), ImVec2(std::max(right, left), mx.y), ImVec2(x, cy - ImGui::GetTextLineHeight() * 0.5f),
                     ImGui::GetColorU32(color::text_weak), summary.c_str());
        pop_font();
    }
    return open;
}

Edit choice_grid(const char* id, int* value, const Choice* items, int count, int columns, const ChoiceDraw& draw, const char* help_text) {
    Edit e;
    const float gap = px(space::xs), icon = px(kChoiceIcon), h = std::floor(px(kChoiceHeight));
    const float full = std::max(ImGui::GetContentRegionAvail().x, px(kMinArea));
    ImGui::PushID(id);
    push_note_font();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float x0 = ImGui::GetCursorPosX();
    for (int i = 0; i < count; ++i) {
        const int col = i % columns;
        // 端数が 1 か所に集まらないように、端の場所から幅を決める
        const float a = std::floor((full + gap) * static_cast<float>(col) / static_cast<float>(columns));
        const float b = std::floor((full + gap) * static_cast<float>(col + 1) / static_cast<float>(columns)) - gap;
        if (col > 0) ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorPosX(x0 + a);
        ImGui::PushID(i);
        const bool selected = items[i].value == *value;
        if (ImGui::InvisibleButton("##cell", ImVec2(b - a, h)) && !selected) {
            *value = items[i].value;
            e.changed = e.finished = true;
        }
        name_tooltip(items[i].name, nullptr, help_text);
        const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        const ImU32 back = selected ? (hovered ? color::accent_bg_hover : color::accent_bg)
                           : held   ? color::raised_active
                           : hovered ? color::raised_hover
                                     : color::raised;
        const ImU32 ink = ImGui::GetColorU32(selected || hovered ? color::text : color::text_weak);
        dl->AddRectFilled(mn, mx, ImGui::GetColorU32(back), px(kRadiusButton));
        // 絵と名前を、上下の真ん中にまとめて置く
        const float line = ImGui::GetTextLineHeight(), top = std::floor((mn.y + mx.y - icon - line) * 0.5f);
        draw(dl, i, ImVec2((mn.x + mx.x) * 0.5f, top + icon * 0.5f), icon, ink);
        const float w = ImGui::CalcTextSize(items[i].name).x;
        clipped_text(dl, mn, mx, ImVec2(std::floor(std::max((mn.x + mx.x - w) * 0.5f, mn.x + px(kLineBold))), top + icon), ink, items[i].name);
        ImGui::PopID();
    }
    pop_font();
    ImGui::PopID();
    return e;
}

bool icon_button(const char* id, Icon icon, const char* name, const char* shortcut, bool on, const char* help_text) {
    const float s = std::floor(px(kIconButton));
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(s, s));
    name_tooltip(name, shortcut, help_text);
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (on) {
        dl->AddRectFilled(mn, mx, ImGui::GetColorU32(color::accent), px(kRadiusButton));
    } else if (hovered || held) {
        dl->AddRectFilled(mn, mx, ImGui::GetColorU32(held ? color::raised_active : color::raised_hover), px(kRadiusButton));
    }
    draw_icon(dl, icon, middle(mn, mx), px(kToolGlyph), ImGui::GetColorU32(on ? color::on_accent : hovered ? color::text : color::text_weak));
    return pressed;
}

bool vertical_tabs(const char* id, int* cur, const TabItem* items, int count) {
    const float s = std::floor(px(kIconButton));
    bool changed = false;
    ImGui::PushID(id);
    ImGui::BeginGroup();
    for (int i = 0; i < count; ++i) {
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##tab", ImVec2(s, s)) && *cur != i) {
            *cur = i;
            changed = true;
        }
        name_tooltip(items[i].name, items[i].shortcut, nullptr);
        const bool on = *cur == i, hovered = ImGui::IsItemHovered();
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (on || hovered) dl->AddRectFilled(mn, mx, ImGui::GetColorU32(on ? color::accent_bg : color::raised_hover), px(kRadiusButton));
        draw_icon(dl, items[i].icon, middle(mn, mx), px(kToolGlyph), ImGui::GetColorU32(on ? color::accent : hovered ? color::text : color::text_weak));
        ImGui::PopID();
    }
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}

namespace {

// 並べている途中のカード。中身の高さが決まってから下地を描くので、描く順を 2 層に分ける (子の窓にしないのは、
// 大きさが次の描画まで決まらず、出した直後に中が切れて見えるため)
struct OpenCard {
    ImDrawListSplitter layers;  // 0 = 下地、1 = 中身
    ImVec2 min;
    float content_max = 0.0f, work_max = 0.0f;  // 窓の右端 (end_card で戻す)
    float width = 0.0f;
    bool selected = false;
};
OpenCard g_card;  // カードの中にカードは置かない

}  // namespace

CardHead begin_card(const char* id, const Card& card) {
    CardHead out;
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    ImDrawList* dl = window->DrawList;
    const float pad_x = px(space::s), pad_y = px(space::xs);
    ImGui::PushID(id);
    g_card.min = ImGui::GetCursorScreenPos();
    g_card.width = std::max(ImGui::GetContentRegionAvail().x, px(kMinArea));
    g_card.selected = card.selected;
    g_card.content_max = window->ContentRegionRect.Max.x;
    g_card.work_max = window->WorkRect.Max.x;
    g_card.layers.Split(dl, 2);
    g_card.layers.SetCurrentChannel(dl, 1);
    // 中身は、左右と上下に余白を空けた幅に置く
    ImGui::BeginGroup();
    ImGui::SetCursorScreenPos(ImVec2(g_card.min.x + pad_x, g_card.min.y + pad_y));
    ImGui::BeginGroup();
    window->ContentRegionRect.Max.x = window->WorkRect.Max.x = g_card.min.x + g_card.width - pad_x;
    // 頭の行: 押すと開閉。右の目・つまみは、その上に重ねて置く
    ImGuiStorage* store = ImGui::GetStateStorage();
    const ImGuiID open_id = ImGui::GetID("##open");
    out.open = store->GetBool(open_id, card.default_open);
    const float h = ImGui::GetFrameHeight(), cell = px(kIconSize) + px(space::s);
    const float width = std::max(ImGui::GetContentRegionAvail().x, px(kMinArea));
    ImGui::SetNextItemAllowOverlap();
    out.pressed = ImGui::InvisibleButton("##head", ImVec2(width, h));
    if (out.pressed) {
        out.open = !out.open;
        store->SetBool(open_id, out.open);
    }
    const bool hovered = ImGui::IsItemHovered();
    out.mn = ImGui::GetItemRectMin();
    out.mx = ImGui::GetItemRectMax();
    const ImGuiLastItemData head = ImGui::GetCurrentContext()->LastItemData;
    const float cy = (out.mn.y + out.mx.y) * 0.5f;
    float right = out.mx.x;
    // 右端から つまみ・目 (押せる幅はどちらも cell)
    const auto mark = [&](const char* mark_id, Icon icon, const char* help_text) {
        right -= cell;
        ImGui::SetCursorScreenPos(ImVec2(right, out.mn.y));
        const bool hit = ImGui::InvisibleButton(mark_id, ImVec2(cell, h));
        const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
        help(help_text);
        draw_icon(dl, icon, ImVec2(right + cell * 0.5f, cy), px(kIconSize), ImGui::GetColorU32(hot ? color::text : color::text_weak));
        return hit;
    };
    if (card.drag_type) {
        mark("##grip", Icon::Grip, "ドラッグで順番を変える");
        drag_source(card.drag_type, card.drag_payload, card.name);
    }
    const bool enabled = !card.enabled || *card.enabled;
    if (card.enabled) out.toggled = mark("##eye", enabled ? Icon::Visible : Icon::Hidden, enabled ? "オフ" : "オン");
    // アイコンと名前 (オフなら薄く)
    const float glyph = px(kToolGlyph);
    draw_icon(dl, card.icon, ImVec2(out.mn.x + glyph * 0.5f, cy), glyph, ImGui::GetColorU32(enabled ? card.icon_color : color::text_weak));
    push_heading_font();
    clipped_text(dl, out.mn, ImVec2(right - px(space::xs), out.mx.y),
                 ImVec2(out.mn.x + glyph + px(space::s), cy - ImGui::GetTextLineHeight() * 0.5f),
                 ImGui::GetColorU32(enabled || hovered ? color::text : color::text_weak), card.name);
    pop_font();
    // 直前の部品は頭の行に戻す (呼ぶ側が右クリックのメニュー・落とす先を付けられるように)
    ImGui::GetCurrentContext()->LastItemData = head;
    return out;
}

void end_card() {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    ImDrawList* dl = window->DrawList;
    ImGui::EndGroup();
    const ImVec2 max(g_card.min.x + g_card.width, ImGui::GetItemRectMax().y + px(space::xs));
    window->ContentRegionRect.Max.x = g_card.content_max;
    window->WorkRect.Max.x = g_card.work_max;
    g_card.layers.SetCurrentChannel(dl, 0);
    dl->AddRectFilled(g_card.min, max, ImGui::GetColorU32(color::raised), px(kRadiusCard));
    if (g_card.selected) dl->AddRect(g_card.min, max, ImGui::GetColorU32(color::accent), px(kRadiusCard), ImDrawFlags_None, px(kLine));
    g_card.layers.Merge(dl);
    // カード全体を 1 つの部品として置く。次のカードとの間は 8 (部品の間の 4 + 4)
    ImGui::SetCursorScreenPos(g_card.min);
    ImGui::Dummy(ImVec2(g_card.width, max.y - g_card.min.y + px(space::xs)));
    ImGui::EndGroup();
    ImGui::PopID();
}

}  // namespace scene3d::plugin::ui
