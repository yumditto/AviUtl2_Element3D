// 共通の部品のうち、探す・並べるもの: 探す欄・種類のアイコンの付いた一覧の行・絵の並ぶメニュー (M2-65)
// 宣言は ui_widgets.hpp
#include <algorithm>
#include <cmath>
#include <cstring>

#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "ui_widgets.hpp"

namespace scene3d::plugin::ui {

//---------------------------------------------------------------------
//	探す欄・押してほしいボタン
//---------------------------------------------------------------------
bool search_input(const char* id, std::string* text, const char* hint, float width, bool keep) {
    const ImGuiID input = ImGui::GetID(id);
    const std::string before = *text;
    ImGuiInputTextState* state = ImGui::GetInputTextState(input);
    const auto to_end = [&] {
        if (state) state->ReloadUserBufAndMoveToEnd();
    };
    // 打っている途中に外から変えた (物を足したので消した、など) ら、欄の中身も合わせる
    if (ImGui::GetActiveID() == input && state && std::string_view(state->TextA.Data, static_cast<std::size_t>(state->TextLen)) != *text) to_end();
    // いつでも打てるように: ほかの所を押して外れたら戻す (押している間は待つ。頼んでから効くまで 1 フレームかかる)
    static int asked = -1;
    if (keep && ImGui::GetActiveID() == 0 && !ImGui::IsAnyMouseDown() && ImGui::GetFrameCount() > asked + 1) {
        asked = ImGui::GetFrameCount();
        ImGui::SetKeyboardFocusHere();
    }

    const ImVec2 mn = ImGui::GetCursorScreenPos(), mx(mn.x + width, mn.y + ImGui::GetFrameHeight());
    const float h = mx.y - mn.y, glyph = px(kIconSize), text_x = mn.x + px(space::s) + glyph, cy = (mn.y + mx.y) * 0.5f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool clearable = !text->empty();
    ImGui::BeginGroup();
    dl->AddRectFilled(mn, mx, ImGui::GetColorU32(color::frame), px(kRadiusFrame));
    draw_icon(dl, Icon::Search, ImVec2(text_x - glyph * 0.5f, cy), glyph, ImGui::GetColorU32(color::text_weak));
    ImGui::SetCursorScreenPos(ImVec2(text_x, mn.y));
    ImGui::SetNextItemWidth(std::max(mx.x - text_x - (clearable ? h : 0.0f), 1.0f));
    for (const ImGuiCol c : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive}) ImGui::PushStyleColor(c, IM_COL32_BLACK_TRANS);
    ImGui::InputTextWithHint(id, hint, text, ImGuiInputTextFlags_EscapeClearsAll);
    ImGui::PopStyleColor(3);
    const bool active = ImGui::IsItemActive();
    if (keep && ImGui::IsItemActivated() && !text->empty()) {
        state = ImGui::GetInputTextState(input);
        to_end();  // 戻したときに、打った文字が選ばれて次の 1 文字で消えないように
    }
    if (clearable) {
        ImGui::SetCursorScreenPos(ImVec2(mx.x - h, mn.y));
        ImGui::PushID(id);
        if (ImGui::InvisibleButton("##clear", ImVec2(h, h))) text->clear();
        help("消す (Esc)");
        const bool hot = ImGui::IsItemHovered();
        ImGui::PopID();
        draw_icon(dl, Icon::Close, ImVec2(mx.x - h * 0.5f, cy), px(kChevronSize), ImGui::GetColorU32(hot ? color::text : color::text_weak));
    }
    if (active) dl->AddRect(mn, mx, ImGui::GetColorU32(color::accent), px(kRadiusFrame), ImDrawFlags_None, px(kLine));
    ImGui::EndGroup();
    return *text != before;
}

float primary_button_width(const char* label) { return px(kIconSize) + ImGui::CalcTextSize(label).x + px(space::s) * 2.0f + px(space::xs) * 1.5f; }

bool primary_button(const char* id, Icon icon, const char* label, const char* help_text, const char* shortcut) {
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(primary_button_width(label), ImGui::GetFrameHeight()));
    if (help_text && ImGui::BeginItemTooltip()) {
        ImGui::TextUnformatted(help_text);
        if (shortcut && *shortcut) {
            ImGui::SameLine(0.0f, px(space::s));
            ImGui::PushStyleColor(ImGuiCol_Text, color::text_weak);
            ImGui::TextUnformatted(shortcut);
            ImGui::PopStyleColor();
        }
        ImGui::EndTooltip();
    }
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(mn, mx, ImGui::GetColorU32(held ? color::accent_active : hovered ? color::accent_hover : color::accent), px(kRadiusButton));
    const float glyph = px(kIconSize), cy = (mn.y + mx.y) * 0.5f, x = mn.x + px(space::s);
    const ImU32 ink = ImGui::GetColorU32(color::on_accent);
    draw_icon(dl, icon, ImVec2(x + glyph * 0.5f, cy), glyph, ink);
    dl->AddText(ImVec2(x + glyph + px(space::xs), std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)), ink, label);
    return pressed;
}

//---------------------------------------------------------------------
//	種類のアイコンの付いた一覧の行
//---------------------------------------------------------------------
namespace {

// 行の右の小さなボタンの幅 (20 px 以上)
float row_button_width() { return px(kIconSize) + px(space::xs); }

// 直前の icon_row
struct {
    ImVec2 min, max;
    float text_from = 0.0f, text_to = 0.0f;  // 名前の左右
    bool hovered = false;
} g_row;

}  // namespace

bool icon_row(const char* label, const IconRow& row) {
    const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x, px(kMinArea)), row_height());
    if (row.selected) {
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, color::accent_bg_hover);
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, color::accent_bg_active);
    }
    g_row.min = ImGui::GetCursorScreenPos();
    g_row.max = ImVec2(g_row.min.x + size.x, g_row.min.y + size.y);
    // Selectable は、行の間のすき間の半分ずつまで広がる。左右は広げない (右の端が切れる)
    ImGui::PushStyleVarX(ImGuiStyleVar_ItemSpacing, 0.0f);
    const bool pressed = ImGui::Selectable("##row", row.selected, ImGuiSelectableFlags_AllowOverlap, size);
    ImGui::PopStyleVar();
    if (row.selected) ImGui::PopStyleColor(2);
    g_row.hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem);
    const float glyph = px(kIconSize), cy = (g_row.min.y + g_row.max.y) * 0.5f, gap = px(space::xs);
    g_row.text_from = g_row.min.x + gap + glyph + px(space::s);
    g_row.text_to = g_row.max.x - row_button_width() * static_cast<float>(row.buttons) - gap;
    if (!ImGui::IsItemVisible()) return pressed;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float y = std::floor(cy - ImGui::GetTextLineHeight() * 0.5f), x = g_row.min.x + gap;
    const ImU32 icon_color = row.weak ? color::with_alpha(row.icon_color, color::weak_icon_alpha) : row.icon_color;
    draw_icon(dl, row.icon, ImVec2(x + glyph * 0.5f, cy), glyph, ImGui::GetColorU32(icon_color));
    // 右から: ボタンの分を空ける、小さな絵、短い印
    float right = g_row.text_to;
    if (row.mark) {
        const ImVec2 mn(right - glyph, g_row.min.y), mx(right, g_row.max.y);
        draw_icon(dl, *row.mark, ImVec2((mn.x + mx.x) * 0.5f, cy), glyph, ImGui::GetColorU32(row.selected ? color::text : color::text_weak));
        if (row.mark_help && g_row.hovered && ImGui::IsMouseHoveringRect(mn, mx)) help(row.mark_help);
        right = mn.x - gap;
    }
    if (row.badge) {
        const float w = ImGui::CalcTextSize(row.badge).x;
        const ImU32 col = row.weak ? color::with_alpha(row.badge_color, color::weak_icon_alpha) : row.selected ? color::text : row.badge_color;
        dl->AddText(ImVec2(right - w, y), ImGui::GetColorU32(col), row.badge);
        right -= w + gap;
    }
    clipped_text(dl, g_row.min, ImVec2(std::max(right, g_row.min.x), g_row.max.y), ImVec2(g_row.text_from, y),
                 ImGui::GetColorU32(row.weak ? color::text_weak : color::text), label);
    return pressed;
}

bool row_hovered(const char* button) {
    // 押している間は、行は「乗っていない」になる。ここでボタンを消すと、離しても押したことにならない
    return g_row.hovered || ImGui::GetActiveID() == ImGui::GetID(button);
}

bool row_button(const char* id, int place, Icon icon, const char* help_text) {
    const float w = row_button_width(), right = g_row.max.x - w * static_cast<float>(place);
    ImGui::SetCursorScreenPos(ImVec2(right - w, g_row.min.y));
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(w, g_row.max.y - g_row.min.y));
    help(help_text);
    if (ImGui::IsItemVisible()) {
        draw_icon(ImGui::GetWindowDrawList(), icon, ImVec2(right - w * 0.5f, (g_row.min.y + g_row.max.y) * 0.5f), px(kIconSize),
                  ImGui::GetColorU32(ImGui::IsItemHovered() ? color::text : color::text_weak));
    }
    return pressed;
}

Edit row_rename_input(const char* id, std::string* text) {
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    const float pad = ImGui::GetStyle().FramePadding.x;  // 打つ文字が、名前と同じ所に来るように
    ImGui::SetCursorScreenPos(ImVec2(g_row.text_from - pad, std::floor((g_row.min.y + g_row.max.y - ImGui::GetFrameHeight()) * 0.5f)));
    const Edit e = rename_input(id, text, std::max(g_row.text_to - g_row.text_from + pad, px(kMinArea)));
    ImGui::SetCursorScreenPos(cursor);
    return e;
}

//---------------------------------------------------------------------
//	絵の並ぶメニュー
//---------------------------------------------------------------------
bool begin_sized_menu(const char* id, ImVec2 pos, ImVec2 size) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float edge = px(space::s);
    const ImVec2 from(vp->WorkPos.x + edge, vp->WorkPos.y + edge), to(vp->WorkPos.x + vp->WorkSize.x - edge, vp->WorkPos.y + vp->WorkSize.y - edge);
    size = ImVec2(std::floor(std::min(size.x, to.x - from.x)), std::floor(std::min(size.y, to.y - from.y)));
    ImGui::SetNextWindowPos(ImVec2(std::floor(std::max(std::min(pos.x, to.x - size.x), from.x)), std::floor(std::max(std::min(pos.y, to.y - size.y), from.y))));
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, color::panel);  // マス (raised) が浮いて見えるように
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(space::m), px(space::m)));
    const bool open = ImGui::BeginPopup(id, ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (open) ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, ImGui::GetStyle().ItemSpacing.y);  // end_menu で戻す
    return open;
}

void close_menu() { ImGui::CloseCurrentPopup(); }

MenuKeys take_menu_keys() {
    MenuKeys out;
    const ImGuiKeyChord mods = ImGui::GetIO().KeyMods;
    if (mods != ImGuiMod_None && mods != ImGuiMod_Shift) return out;
    // 自分の鍵にして (次のフレームの初めまで効く)、欄・メニューの移動・Esc で閉じる、に渡さない
    const ImGuiID me = ImGui::GetID("##keys");
    const auto pressed = [me](ImGuiKey key, bool repeat) {
        ImGui::SetKeyOwner(key, me, ImGuiInputFlags_LockThisFrame);
        return ImGui::IsKeyPressed(key, repeat ? ImGuiInputFlags_Repeat : ImGuiInputFlags_None, me);
    };
    const bool tab = pressed(ImGuiKey_Tab, true);
    out.tab = tab ? (mods == ImGuiMod_Shift ? -1 : 1) : 0;
    if (mods != ImGuiMod_None) return out;  // Shift+矢印は、欄の文字を選ぶ
    out.dx = static_cast<int>(pressed(ImGuiKey_RightArrow, true)) - static_cast<int>(pressed(ImGuiKey_LeftArrow, true));
    out.dy = static_cast<int>(pressed(ImGuiKey_DownArrow, true)) - static_cast<int>(pressed(ImGuiKey_UpArrow, true));
    const bool enter = pressed(ImGuiKey_Enter, false), keypad = pressed(ImGuiKey_KeypadEnter, false);
    out.enter = enter || keypad;
    out.escape = pressed(ImGuiKey_Escape, false);
    return out;
}

namespace {

// マス・横に並べる 1 つの下地と、文字の色。押されたら pressed
struct CellBox {
    bool pressed = false, visible = false;
    ImVec2 min, max;
    ImU32 ink = 0, icon = 0;
};
CellBox cell_box(const char* id, const MenuCell& cell, ImVec2 size) {
    CellBox box;
    begin_disabled(!cell.enabled);
    box.pressed = ImGui::InvisibleButton(id, size);
    help(cell.help);
    box.visible = ImGui::IsItemVisible();
    const bool held = ImGui::IsItemActive(), hovered = ImGui::IsItemHovered();
    box.min = ImGui::GetItemRectMin();
    box.max = ImGui::GetItemRectMax();
    const ImU32 back = cell.selected ? (held ? color::accent_bg_active : color::accent_bg) : held ? color::raised_active : hovered ? color::raised_hover : color::raised;
    ImGui::GetWindowDrawList()->AddRectFilled(box.min, box.max, ImGui::GetColorU32(back), px(kRadiusButton));
    box.ink = ImGui::GetColorU32(color::text);
    box.icon = ImGui::GetColorU32(cell.icon_color);
    end_disabled();
    return box;
}

}  // namespace

bool menu_cell(const char* id, const MenuCell& cell, ImVec2 size) {
    const CellBox box = cell_box(id, cell, size);
    if (!box.visible) return box.pressed;
    push_note_font();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const char* second = std::strchr(cell.name, '\n');
    const float line = ImGui::GetTextLineHeight(), cx = (box.min.x + box.max.x) * 0.5f, pad = px(space::xs);
    const float image = cell.image ? px(kMenuCellImage) : px(kMenuCellIcon), gap = cell.image ? 0.0f : px(space::xs);
    // 絵と名前を、上下の真ん中にまとめて置く。2 行の名前は絵を上へ詰める
    float y = std::floor((box.min.y + box.max.y - image - gap - line * (second ? 2.0f : 1.0f)) * 0.5f);
    if (cell.image) {
        dl->AddImage(ImTextureRef(cell.image), ImVec2(cx - image * 0.5f, y), ImVec2(cx + image * 0.5f, y + image));
    } else {
        draw_icon(dl, cell.icon, ImVec2(cx, y + image * 0.5f), image, box.icon);
    }
    y += image + gap;
    const auto text = [&](const char* from, const char* to) {
        const float w = ImGui::CalcTextSize(from, to).x;
        clipped_text(dl, ImVec2(box.min.x + pad, box.min.y), ImVec2(box.max.x - pad, box.max.y), ImVec2(std::floor(std::max(cx - w * 0.5f, box.min.x + pad)), y),
                     box.ink, from, to);
        y += line;
    };
    text(cell.name, second ? second : cell.name + std::strlen(cell.name));
    if (second) text(second + 1, second + 1 + std::strlen(second + 1));
    pop_font();
    return box.pressed;
}

float menu_chip_width(const char* name) { return px(kIconSize) + ImGui::CalcTextSize(name).x + px(space::s) * 3.0f; }

bool menu_chip(const char* id, const MenuCell& cell, float width) {
    const CellBox box = cell_box(id, cell, ImVec2(width, ImGui::GetFrameHeight()));
    if (!box.visible) return box.pressed;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float glyph = px(kIconSize), pad = px(space::s), cy = (box.min.y + box.max.y) * 0.5f;
    draw_icon(dl, cell.icon, ImVec2(box.min.x + pad + glyph * 0.5f, cy), glyph, box.icon);
    clipped_text(dl, box.min, ImVec2(box.max.x - pad * 0.5f, box.max.y), ImVec2(box.min.x + pad * 2.0f + glyph, std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)),
                 box.ink, cell.name);
    return box.pressed;
}

//---------------------------------------------------------------------
//	種類を選んで足すメニュー (M2-68)
//---------------------------------------------------------------------
namespace {

constexpr const char* kTwoLines = "\n\n";
float entry_height(const MenuEntry& e) { return e.note ? ImGui::CalcTextSize(kTwoLines).y : ImGui::GetTextLineHeight(); }

// アイコンは縦の真ん中、名前の下に小さい文字の説明。arrow: 入れ子の印を右端に
void draw_entry(ImDrawList* dl, const MenuEntry& e, ImVec2 mn, ImVec2 mx, bool arrow) {
    const float glyph = px(kToolGlyph), cy = (mn.y + mx.y) * 0.5f, x = mn.x + glyph + px(space::s);
    const ImVec2 end(arrow ? mx.x - px(kChevronSize) - px(space::xs) : mx.x, mx.y);
    draw_icon(dl, e.icon, ImVec2(mn.x + glyph * 0.5f, cy), glyph, ImGui::GetColorU32(e.icon_color));
    if (arrow) draw_icon(dl, Icon::Right, ImVec2(mx.x - px(kChevronSize) * 0.5f, cy), px(kChevronSize), ImGui::GetColorU32(color::text_weak));
    clipped_text(dl, mn, end, ImVec2(x, mn.y), ImGui::GetColorU32(ImGuiCol_Text), e.name);
    if (!e.note) return;
    push_note_font();
    clipped_text(dl, mn, end, ImVec2(x, std::floor(mx.y - ImGui::GetTextLineHeight())), ImGui::GetColorU32(color::text_weak), e.note);
    pop_font();
}

}  // namespace

bool begin_entry_menu(const char* id, ImVec2 right_top) {
    ImGui::SetNextWindowPos(right_top, ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(px(kPopupWidth), 0.0f));
    const bool open = ImGui::BeginPopup(id);
    if (open) ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, px(space::m));  // 2 行の項目が、隣とくっついて見えないように (end_menu で戻す)
    return open;
}

bool menu_entry(const char* id, const MenuEntry& entry) {
    begin_disabled(!entry.enabled);
    // 幅は、開いている窓に合わせる。中身から幅が決まる入れ子のメニューでは、名前の入る幅 (長すぎる名前は切る)
    const float need = std::min(px(kToolGlyph) + px(space::s) + ImGui::CalcTextSize(entry.name).x, px(kPopupWidth));
    ImGui::PushID(id);
    const bool pressed = ImGui::Selectable("##entry", false, ImGuiSelectableFlags_None, ImVec2(std::max(ImGui::GetContentRegionAvail().x, need), entry_height(entry)));
    ImGui::PopID();
    help(entry.help);
    if (ImGui::IsItemVisible()) {
        const ImVec2 half(0.0f, ImGui::GetStyle().ItemSpacing.y * 0.5f);  // Selectable は、行の間のすき間の半分ずつまで広がっている
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        draw_entry(ImGui::GetWindowDrawList(), entry, ImVec2(ImGui::GetCursorScreenPos().x, mn.y + std::floor(half.y)), ImVec2(mx.x, mx.y - half.y), false);
    }
    end_disabled();
    return pressed;
}

bool begin_entry_submenu(const char* id, const MenuEntry& entry) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 mn = ImGui::GetCursorScreenPos(), mx(mn.x + ImGui::GetContentRegionAvail().x, mn.y + entry_height(entry));
    // 高さを menu_entry とそろえるために空の行を渡し、文字と印は自分で描く (ImGui の印は塗った三角)
    const std::string label = std::string(entry.note ? kTwoLines : "\n") + "##" + id;
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_BLACK_TRANS);
    const bool open = ImGui::BeginMenu(label.c_str());
    ImGui::PopStyleColor();
    if (!open) help(entry.help);
    draw_entry(dl, entry, mn, mx, true);
    return open;
}

bool item_pointed() {
    const ImVec2 d = ImGui::GetIO().MouseDelta;
    return (d.x != 0.0f || d.y != 0.0f) && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
}

//---------------------------------------------------------------------
//	マスの格子
//---------------------------------------------------------------------
CellGrid::CellGrid(ImVec2 cell, float gap, int columns, float row_gap)
    : cell_(cell), origin_(ImGui::GetCursorPos()), gap_(gap), row_gap_(row_gap >= 0.0f ? row_gap : ImGui::GetStyle().ItemSpacing.y), columns_(columns) {}

ImVec2 CellGrid::at(int index) const {
    if (columns_ <= 0) return ImVec2(origin_.x + x_ + static_cast<float>(index - n_) * (cell_.x + gap_), origin_.y);
    return ImVec2(origin_.x + static_cast<float>(index % columns_) * (cell_.x + gap_), origin_.y + static_cast<float>(index / columns_) * (cell_.y + row_gap_));
}

void CellGrid::cells(int count, const std::function<void(int)>& cell, int keep, bool reveal) {
    if (count <= 0) return;
    // 見えている段 (横 1 列なら、列) の番号
    const ImVec2 scroll(ImGui::GetScrollX(), ImGui::GetScrollY()), size = ImGui::GetWindowSize();
    int from = 0, to = count;
    if (columns_ <= 0) {
        const float pitch = cell_.x + gap_, x = scroll.x - origin_.x - x_;
        from = static_cast<int>(std::floor(x / pitch));
        to = static_cast<int>(std::ceil((x + size.x) / pitch));
    } else {
        const float pitch = cell_.y + row_gap_, y = scroll.y - origin_.y;
        from = static_cast<int>(std::floor(y / pitch)) * columns_ - n_;
        to = static_cast<int>(std::ceil((y + size.y) / pitch)) * columns_ - n_;
    }
    from = std::clamp(from, 0, count);
    to = std::clamp(to, from, count);
    const auto place = [&](int i) {
        ImGui::SetCursorPos(at(n_ + i));
        ImGui::PushID(i);
        cell(i);
        ImGui::PopID();
    };
    for (int i = from; i < to; ++i) place(i);
    if (keep >= 0 && keep < count) {
        if (keep < from || keep >= to) place(keep);
        if (reveal) {
            const ImVec2 mn = at(n_ + keep), pad = ImGui::GetStyle().WindowPadding;
            const ImVec2 room(size.x - pad.x * 2.0f, size.y - pad.y * 2.0f - (columns_ <= 0 ? ImGui::GetStyle().ScrollbarSize : 0.0f));
            if (columns_ <= 0) {
                if (mn.x < scroll.x + pad.x) ImGui::SetScrollX(mn.x - pad.x);
                if (mn.x + cell_.x > scroll.x + pad.x + room.x) ImGui::SetScrollX(mn.x + cell_.x - room.x - pad.x);
            } else {
                if (mn.y < scroll.y + pad.y) ImGui::SetScrollY(mn.y - pad.y);
                if (mn.y + cell_.y > scroll.y + pad.y + room.y) ImGui::SetScrollY(mn.y + cell_.y - room.y - pad.y);
            }
        }
    }
    if (columns_ <= 0) {
        x_ += static_cast<float>(count) * (cell_.x + gap_);
    } else {
        n_ += count;
    }
    count_ += count;
}

void CellGrid::close() {
    const int rows = columns_ > 0 ? (n_ + columns_ - 1) / columns_ : 0;
    const ImVec2 size = columns_ <= 0 ? ImVec2(std::max(x_ - gap_, 0.0f), x_ > 0.0f ? cell_.y : 0.0f)
                                      : ImVec2(rows > 0 ? cell_.x : 0.0f, static_cast<float>(rows) * (cell_.y + row_gap_) - (rows > 0 ? row_gap_ : 0.0f));
    n_ = 0;
    if (size.y <= 0.0f) return;
    ImGui::SetCursorPos(origin_);
    ImGui::Dummy(size);
}

void CellGrid::heading(const char* name, const std::string& sub, bool weak) {
    if (columns_ > 0) {
        close();
        list_heading(name, sub.c_str(), sections_ > 0, weak);
        origin_ = ImGui::GetCursorPos();
        ++sections_;
        return;
    }
    // 横 1 列: 左の線と、折り返した名前
    const float pad = px(space::s), width = std::floor(px(kGridHeading)), wrap = width - pad;
    ImGui::SetCursorPos(ImVec2(origin_.x + x_, origin_.y));
    const ImVec2 mn = ImGui::GetCursorScreenPos();
    ImGui::PushID(sections_);
    ImGui::Dummy(ImVec2(width, cell_.y));
    help(name);
    ImGui::PopID();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (sections_ > 0) dl->AddLine(mn, ImVec2(mn.x, mn.y + cell_.y), ImGui::GetColorU32(color::border), px(kLine));
    const float x = mn.x + pad;
    dl->PushClipRect(mn, ImVec2(mn.x + width, mn.y + cell_.y), true);
    push_heading_font();
    const float line = ImGui::GetTextLineHeight();
    const float name_h = std::min(ImGui::CalcTextSize(name, nullptr, false, wrap).y, line * 3.0f);
    dl->PushClipRect(ImVec2(x, mn.y), ImVec2(x + wrap, mn.y + pad + name_h), true);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(x, mn.y + pad), ImGui::GetColorU32(weak ? color::text_weak : color::text), name, nullptr, wrap);
    dl->PopClipRect();
    pop_font();
    push_note_font();
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(x, mn.y + pad + name_h + px(space::xs)), ImGui::GetColorU32(color::text_weak), sub.c_str(), nullptr, wrap);
    pop_font();
    dl->PopClipRect();
    x_ += width + gap_;
    ++sections_;
}

void keep_item_visible() { ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY); }

}  // namespace scene3d::plugin::ui
