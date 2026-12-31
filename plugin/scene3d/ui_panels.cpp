// 共通の部品のうち、まとまりを作るもの: 見出し・形を選ぶ格子・アイコンのボタン・縦のタブ・カード (M2-63)
// 宣言は ui_widgets.hpp。値を変える部品 (数値・スイッチ・一覧など) は ui_widgets.cpp
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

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

namespace {

// 見出しの開閉を覚える所 (remember_sections)
struct SectionMemory {
    std::map<std::string, bool>* open = nullptr;
    const char* place = "";
    std::string key;  // 使い回す (見出しごとに作り直さない)
    bool open_next = false;
};
SectionMemory g_sections;

}  // namespace

void remember_sections(std::map<std::string, bool>* memory, const char* place) {
    g_sections.open = memory;
    g_sections.place = place;
}

void open_next_section() { g_sections.open_next = true; }
void scroll_here() { ImGui::SetScrollHereY(0.0f); }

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
    // 見出しの行。開閉は名前ごとに覚える (g_sections。物ごとの見出しは、窓が開いている間だけ窓が覚える)
    const ImGuiID id = ImGui::GetID(title);
    ImGuiStorage* store = ImGui::GetStateStorage();
    const bool keep = g_sections.open && ImGui::GetCurrentWindow()->IDStack.Size == 1 && !std::strstr(title, "###");
    bool open = default_open;
    if (keep) {
        g_sections.key.assign(g_sections.place).append("/").append(title);
        if (const auto it = g_sections.open->find(g_sections.key); it != g_sections.open->end()) open = it->second;
    } else {
        open = store->GetBool(id, default_open);
    }
    const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x, px(kMinArea)), ImGui::GetFrameHeight());
    // 物をドラッグしたまま乗せておくと開く (開いている見出しは閉じない)
    // DragDropHold だけを渡すと、ふつうのクリックが効かなくなる (ImGui は押し方の指定が 1 つも無いときだけ、クリックを足す)
    const int press = open ? ImGuiButtonFlags_PressedOnDefault_ : ImGuiButtonFlags_PressedOnDefault_ | ImGuiButtonFlags_PressedOnDragDropHold;
    const bool pressed = ImGui::InvisibleButton(title, size, static_cast<ImGuiButtonFlags>(press));
    if (pressed || (std::exchange(g_sections.open_next, false) && !open)) {
        open = !open;
        if (!keep) {
            store->SetBool(id, open);
        } else if (open == default_open) {
            g_sections.open->erase(g_sections.key);
        } else {
            (*g_sections.open)[g_sections.key] = open;
        }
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
    const bool mix = take_mixed();  // どれも選んでいない形で出す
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
        const bool selected = !mix && items[i].value == *value;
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

Edit picture_grid(const char* id, int* value, const Choice* items, int count, int columns, bool names, const PictureDraw& draw) {
    Edit e;
    const float gap = px(names ? space::s : space::xs), inset = px(kLineBold);
    const float full = std::max(ImGui::GetContentRegionAvail().x, px(kMinArea));
    const float w = std::floor((full - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns));
    const float picture = std::floor((w - inset * 2.0f) * kPictureRatio) + inset * 2.0f;
    ImGui::PushID(id);
    push_note_font();
    const float h = picture + (names ? std::floor(ImGui::GetTextLineHeight() + px(space::xs)) : 0.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int i = 0; i < count; ++i) {
        if (i % columns > 0) ImGui::SameLine(0.0f, gap);
        ImGui::PushID(i);
        const bool selected = items[i].value == *value;
        if (ImGui::InvisibleButton("##picture", ImVec2(w, h))) {  // 選んでいる物を押したときも知らせる (画像を選び直すなど)
            *value = items[i].value;
            e.changed = e.finished = true;
        }
        if (!names) name_tooltip(items[i].name, nullptr, nullptr);
        const bool hovered = ImGui::IsItemHovered();
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax(), low(mx.x, mn.y + picture);
        if (ImGui::IsItemVisible()) {
            draw(dl, i, ImVec2(mn.x + inset, mn.y + inset), ImVec2(low.x - inset, low.y - inset));
            const float dim = ImGui::GetStyle().Alpha;  // 使えない間は、絵も薄く
            if (dim < 1.0f) dl->AddRectFilled(mn, low, color::with_alpha(color::panel, static_cast<std::uint32_t>((1.0f - dim) * 255.0f)));
            const ImU32 line = ImGui::GetColorU32(selected ? color::accent : hovered ? color::text_weak : color::mark_line);  // 地と近い色の絵 (灰色) も見えるように
            dl->AddRect(mn, low, line, px(kLineBold), ImDrawFlags_None, selected ? px(kLineBold) : px(kLine));
            if (names) {
                const float text_w = ImGui::CalcTextSize(items[i].name).x;
                clipped_text(dl, mn, mx, ImVec2(std::floor(std::max((mn.x + mx.x - text_w) * 0.5f, mn.x)), std::floor(low.y + px(space::xs) * 0.5f)),
                             ImGui::GetColorU32(selected ? color::accent : hovered ? color::text : color::text_weak), items[i].name);
            }
        }
        ImGui::PopID();
    }
    pop_font();
    ImGui::PopID();
    return e;
}

void caption(const char* name, const char* sub, const char* help_text) {
    ImGui::AlignTextToFramePadding();
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    ImGui::TextUnformatted(name);
    help(help_text);
    if (!sub) return;
    push_note_font();
    const float w = ImGui::CalcTextSize(sub).x;
    ImGui::SameLine(0.0f, px(space::s));
    ImGui::SetCursorPosX(std::max(right - w, ImGui::GetCursorPosX()));
    ImGui::PushStyleColor(ImGuiCol_Text, color::text_weak);
    ImGui::TextUnformatted(sub);
    ImGui::PopStyleColor();
    pop_font();
}

void begin_overlay(const char* id, ImVec2 pos, ImVec2 size, ImU32 back) {
    ImGui::SetCursorScreenPos(pos);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, px(kRadiusCard));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, back);
    ImGui::BeginChild(id, size, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}
void end_overlay() { ImGui::EndChild(); }

namespace {

// 途中の作業の箱の中の割り付け (箱の左上から)
struct TaskLayout {
    float pad = px(space::m), gap = px(space::s), frame = ImGui::GetFrameHeight();
    float inner = 0.0f;     // 中身の幅
    float buttons = 0.0f;   // ボタンを横に並べた幅
    bool beside = false;    // 説明の右にボタンを置く
    bool stacked = false;   // ボタンを縦に積む
    float bar_y = 0.0f, text_y = 0.0f, text_h = 0.0f, buttons_y = 0.0f, height = 0.0f;

    TaskLayout(const TaskBox& box, float width) : inner(std::max(width - pad * 2.0f, px(kMinArea))) {
        for (int i = 0; i < box.button_count; ++i) buttons += button_width(box.buttons[i].name) + (i > 0 ? gap : 0.0f);
        bar_y = pad + ImGui::GetTextLineHeight() + gap;
        text_y = box.progress >= 0.0f ? bar_y + px(kProgressHeight) + gap : bar_y;
        push_note_font();
        const float line = ImGui::CalcTextSize(box.text).x;
        beside = !box.ask && line + gap + buttons <= inner;
        text_h = beside ? frame : ImGui::CalcTextSize(box.text, nullptr, false, inner).y;
        pop_font();
        stacked = !beside && buttons > inner;
        buttons_y = beside ? text_y : text_y + text_h + gap;
        const float rows = stacked ? static_cast<float>(box.button_count) : 1.0f;
        height = std::ceil(buttons_y + frame * rows + px(space::xs) * (rows - 1.0f) + pad);
    }
};

}  // namespace

ImVec2 task_box_size(const TaskBox& box, float width) { return ImVec2(width, TaskLayout(box, width).height); }

int task_box(const char* id, const TaskBox& box, ImVec2 pos, ImVec2 size) {
    const TaskLayout l(box, size.x);
    begin_overlay(id, pos, size, color::raised);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float x0 = pos.x + l.pad, x1 = x0 + l.inner, line = ImGui::GetTextLineHeight();
    // 題と、右の残り時間
    push_note_font();
    const float right_w = ImGui::CalcTextSize(box.right).x;
    dl->AddText(ImVec2(std::floor(x1 - right_w), std::floor(pos.y + l.pad + (line - ImGui::GetTextLineHeight()) * 0.5f)), color::text_weak, box.right);
    pop_font();
    const ImVec2 title(x0, pos.y + l.pad);
    clipped_text(dl, title, ImVec2(x1 - (right_w > 0.0f ? right_w + l.gap : 0.0f), title.y + line), title, color::text, box.title);
    if (box.progress >= 0.0f) {
        const float y0 = std::floor(pos.y + l.bar_y), y1 = y0 + std::floor(px(kProgressHeight)), radius = (y1 - y0) * 0.5f;
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), color::frame, radius);
        const float w = l.inner * std::clamp(box.progress, 0.0f, 1.0f);
        if (w >= 1.0f) dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + std::max(w, y1 - y0), y1), color::accent, radius);
    }
    push_note_font();
    const float text_y = pos.y + l.text_y + (l.beside ? (l.text_h - ImGui::GetTextLineHeight()) * 0.5f : 0.0f);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(x0, std::floor(text_y)), color::text_weak, box.text, nullptr, l.beside ? 0.0f : l.inner);
    pop_font();
    // ボタンは右にそろえる (縦に積むときは左)
    int pressed = -1;
    bool accent = box.ask;
    ImGui::PushStyleColor(ImGuiCol_Button, color::card_button);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, color::card_button_hover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, color::card_button_active);
    ImVec2 at(l.stacked ? x0 : std::floor(x1 - l.buttons), pos.y + l.buttons_y);
    for (int i = 0; i < box.button_count; ++i) {
        const TaskButton& b = box.buttons[i];
        ImGui::SetCursorScreenPos(at);
        begin_disabled(!b.enabled);
        if (accent && b.enabled ? accent_button(b.name, b.help) : button(b.name, b.help)) pressed = i;
        end_disabled();
        if (b.enabled) accent = false;
        if (l.stacked) at.y += l.frame + px(space::xs);
        else at.x += button_width(b.name) + l.gap;
    }
    ImGui::PopStyleColor(3);
    end_overlay();
    return pressed;
}

bool icon_button(const char* id, Icon icon, const char* name, const char* shortcut, ButtonLook look, const char* help_text, float size) {
    const float s = std::floor(px(size > 0.0f ? size : kIconButton));
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(s, s));
    name_tooltip(name, shortcut, help_text);
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 back = 0, ink = hovered ? color::text : color::text_weak;
    if (look == ButtonLook::Tool) {
        back = color::accent;
        ink = color::on_accent;
    } else if (look == ButtonLook::Primary) {
        back = held ? color::accent_active : hovered ? color::accent_hover : color::accent;
        ink = color::on_accent;
    } else if (look == ButtonLook::On) {
        back = held ? color::accent_bg_active : hovered ? color::accent_bg_hover : color::accent_bg;
        ink = hovered ? color::text : color::accent;
    } else if (hovered || held) {
        back = held ? color::raised_active : color::raised_hover;
    }
    if (back != 0) dl->AddRectFilled(mn, mx, ImGui::GetColorU32(back), px(kRadiusButton));
    draw_icon(dl, icon, middle(mn, mx), std::min(px(kToolGlyph), s), ImGui::GetColorU32(ink));
    return pressed;
}

bool segmented(const char* id, int* cur, const SegmentItem* items, int count, float width, bool grooved) {
    const float h = ImGui::GetFrameHeight(), x0 = ImGui::GetCursorPosX();
    bool pressed = false;
    if (grooved) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + std::floor(width), at.y + h), ImGui::GetColorU32(color::frame), px(kRadiusButton));
    }
    ImGui::PushID(id);
    for (int i = 0; i < count; ++i) {
        const float a = std::floor(width * static_cast<float>(i) / static_cast<float>(count));
        const float b = std::floor(width * static_cast<float>(i + 1) / static_cast<float>(count));
        if (i > 0) ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorPosX(x0 + a);
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##item", ImVec2(b - a, h))) {
            *cur = i;
            pressed = true;
        }
        name_tooltip(items[i].name, items[i].shortcut, items[i].help);
        const bool on = *cur == i, hovered = ImGui::IsItemHovered();
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (on || hovered) dl->AddRectFilled(mn, mx, ImGui::GetColorU32(on ? color::raised_active : color::raised_hover), px(kRadiusButton));
        if (on) push_heading_font();
        const ImVec2 ts = ImGui::CalcTextSize(items[i].name);
        const ImVec2 at(std::floor(std::max((mn.x + mx.x - ts.x) * 0.5f, mn.x + px(space::xs))), std::floor((mn.y + mx.y - ts.y) * 0.5f));
        clipped_text(dl, mn, mx, at, ImGui::GetColorU32(on || hovered ? color::text : color::text_weak), items[i].name);
        if (on) pop_font();
        ImGui::PopID();
    }
    ImGui::PopID();
    return pressed;
}

float menu_button_width(const char* text) {
    return ImGui::CalcTextSize(text).x + px(space::m) * 2.0f + px(space::xs) + px(kChevronSize);
}

bool menu_button(const char* id, const char* text, float width, const char* name, const char* shortcut, const char* help_text) {
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(width, ImGui::GetFrameHeight()));
    name_tooltip(name, shortcut, help_text);
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(mn, mx, ImGui::GetColorU32(held ? color::raised_active : hovered ? color::raised_hover : color::raised), px(kRadiusButton));
    const float pad = px(space::m), chevron = px(kChevronSize), cy = (mn.y + mx.y) * 0.5f, end = mx.x - pad - chevron;
    clipped_text(dl, mn, ImVec2(end - px(space::xs), mx.y), ImVec2(mn.x + pad, std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)),
                 ImGui::GetColorU32(color::text), text);
    draw_icon(dl, Icon::Down, ImVec2(end + chevron * 0.5f, cy), chevron, ImGui::GetColorU32(hovered ? color::text : color::text_weak));
    return pressed;
}

namespace {

// icon が null なら名前だけ
bool nav_row(const Icon* icon, const char* label, bool selected) {
    const float h = ImGui::GetFrameHeight();
    const bool pressed = ImGui::InvisibleButton(label, ImVec2(std::max(ImGui::GetContentRegionAvail().x, px(kMinArea)), h));
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (selected || hovered) {
        const ImU32 back = !selected ? color::raised_hover : hovered ? color::accent_bg_hover : color::accent_bg;
        dl->AddRectFilled(mn, mx, ImGui::GetColorU32(back), px(kRadiusButton));
    }
    const ImU32 ink = ImGui::GetColorU32(selected || hovered ? color::text : color::text_weak);
    const float glyph = px(kIconSize), cy = (mn.y + mx.y) * 0.5f;
    float x = mn.x + px(space::s);
    if (icon) {
        draw_icon(dl, *icon, ImVec2(x + glyph * 0.5f, cy), glyph, selected ? ImGui::GetColorU32(color::accent) : ink);
        x += glyph + px(space::s);
    }
    clipped_text(dl, mn, mx, ImVec2(x, std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)), ink, label);
    return pressed;
}

}  // namespace

bool nav_item(Icon icon, const char* label, bool selected) { return nav_row(&icon, label, selected); }
bool nav_item(const char* label, bool selected) { return nav_row(nullptr, label, selected); }

bool vertical_tabs(const char* id, int* cur, const TabItem* items, int count, float size) {
    const float s = std::floor(size > 0.0f ? size : px(kIconButton));
    // DragDropHold だけを渡すと、ふつうのクリックが効かなくなる (section と同じ)
    constexpr ImGuiButtonFlags kPress = static_cast<ImGuiButtonFlags>(ImGuiButtonFlags_PressedOnDefault_ | ImGuiButtonFlags_PressedOnDragDropHold);
    bool changed = false;
    ImGui::PushID(id);
    ImGui::BeginGroup();
    for (int i = 0; i < count; ++i) {
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##tab", ImVec2(s, s), kPress) && *cur != i) {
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

void begin_strip(const char* id, ImVec2 size, ImU32 back, bool padded) {
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, back);
    ImGui::BeginChild(id, size, padded ? ImGuiChildFlags_AlwaysUseWindowPadding : ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}
void end_strip() { ImGui::EndChild(); }

void begin_title_area() {
    // 左右の余白は中身とそろえ、上だけ空ける (下は、中身の窓の余白)
    ImGui::SetCursorPosY(px(space::s));
    ImGui::PushStyleVarY(ImGuiStyleVar_WindowPadding, 0.0f);
    ImGui::BeginChild("##title_area", ImVec2(0.0f, ImGui::GetFrameHeight()), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
}
void end_title_area() { ImGui::EndChild(); }
void begin_scroll_body(const char* id) { ImGui::BeginChild(id, ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding); }
void end_scroll_body() { ImGui::EndChild(); }

TitleResult title_row(const char* id, const TitleRow& row) {
    TitleResult out;
    ImGui::PushID(id);
    const float mark = row.mark_help ? help_mark_width() + ImGui::GetStyle().ItemInnerSpacing.x : 0.0f;
    const float reserve = row.reserve > 0.0f ? row.reserve + px(space::s) : 0.0f;
    const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x - mark - reserve, px(kMinArea)), ImGui::GetFrameHeight());
    const ImVec2 mn = ImGui::GetCursorScreenPos(), mx(mn.x + size.x, mn.y + size.y);
    const float cy = (mn.y + mx.y) * 0.5f, glyph = px(kToolGlyph), from = mn.x + glyph + px(space::s);
    push_note_font();
    const float kind_w = ImGui::CalcTextSize(row.kind).x, kind_y = std::floor(cy - ImGui::GetTextLineHeight() * 0.5f);
    pop_font();
    const float to = std::max(mx.x - kind_w - (kind_w > 0.0f ? px(space::s) : 0.0f), from);
    if (row.rename) {
        const float pad = ImGui::GetStyle().FramePadding.x;  // 打つ文字が、名前と同じ所に来るように
        ImGui::SetCursorScreenPos(ImVec2(from - pad, mn.y));
        out.rename = rename_input("##rename", row.rename, std::max(to - from + pad, px(kMinArea)));
        ImGui::SetCursorScreenPos(mn);
        ImGui::Dummy(size);
    } else {
        ImGui::InvisibleButton("##title", size);
        out.double_clicked = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
        help(row.name_help);
    }
    help_mark(row.mark_help);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    draw_icon(dl, row.icon, ImVec2(mn.x + glyph * 0.5f, cy), glyph, ImGui::GetColorU32(row.icon_color));
    push_note_font();
    dl->AddText(ImVec2(std::floor(mx.x - kind_w), kind_y), ImGui::GetColorU32(color::text_weak), row.kind);
    pop_font();
    if (!row.rename) {
        push_heading_font();
        clipped_text(dl, mn, ImVec2(to, mx.y), ImVec2(from, std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)), ImGui::GetColorU32(ImGuiCol_Text),
                     row.name && *row.name ? row.name : "(名前なし)");
        pop_font();
    }
    ImGui::PopID();
    return out;
}

SwitchRow switch_row(const char* name, const char* value, bool* on, const char* help_text) {
    SwitchRow out;
    ImGui::PushID(name);
    const float gap = px(space::s), h = ImGui::GetFrameHeight();
    const float w = std::max(ImGui::GetContentRegionAvail().x - check_width() - gap, px(kMinArea));
    out.opened = ImGui::InvisibleButton("##open", ImVec2(w, h));
    help(help_text);
    if (ImGui::IsItemVisible()) {
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float x = std::floor(px(space::xs)), y = std::floor((mn.y + mx.y - ImGui::GetTextLineHeight()) * 0.5f);
        // 押せることが分かるように、乗せたら下地を出す (左右へ少し広げて、名前の頭は見出しとそろえる)
        if (hovered) dl->AddRectFilled(ImVec2(mn.x - x, mn.y), ImVec2(mx.x + x, mx.y), ImGui::GetColorU32(color::raised_hover), px(kRadiusButton));
        const float value_w = value && *value ? ImGui::CalcTextSize(value).x : 0.0f;
        if (value_w > 0.0f) dl->AddText(ImVec2(std::floor(mx.x - value_w), y), ImGui::GetColorU32(color::text_weak), value);
        clipped_text(dl, mn, ImVec2(std::max(mx.x - value_w - gap, mn.x), mx.y), ImVec2(mn.x, y), ImGui::GetColorU32(ImGuiCol_Text), name);
    }
    ImGui::SameLine(0.0f, gap);
    out.toggled = check("##on", on);
    ImGui::PopID();
    return out;
}

namespace {

// 並べている途中のカード。中身の高さが決まってから下地を描くので、描く順を 2 層に分ける (子の窓にしないのは、
// 大きさが次の描画まで決まらず、出した直後に中が切れて見えるため)
struct OpenCard {
    ImDrawListSplitter layers;  // 0 = 下地、1 = 中身
    ImVec2 at, min;                             // 置き始めた所と、枠の左上
    float content_max = 0.0f, work_max = 0.0f;  // 窓の右端 (end_card で戻す)
    float width = 0.0f;
    bool selected = false, reveal = false;
};
OpenCard g_card;  // カードの中にカードは置かない

}  // namespace

CardHead begin_card(const char* id, const Card& card) {
    CardHead out;
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    ImDrawList* dl = window->DrawList;
    const float pad_x = px(space::s), pad_y = px(space::xs);
    ImGui::PushID(id);
    // 枠は、中身の左右の端より少し外まで広げる (窓の余白の中)。中の項目の幅を、カードの無いタブに近づけるため
    const float outer = px(space::xs);
    g_card.at = ImGui::GetCursorScreenPos();
    g_card.min = ImVec2(g_card.at.x - outer, g_card.at.y);
    g_card.width = std::max(ImGui::GetContentRegionAvail().x, px(kMinArea)) + outer * 2.0f;
    g_card.selected = card.selected;
    g_card.reveal = card.reveal;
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
    if (ImGui::InvisibleButton("##head", ImVec2(width, h)) || (card.reveal && !out.open)) {
        out.open = !out.open;
        store->SetBool(open_id, out.open);
    }
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    // 右クリックは、上に重ねた目・つまみの上でも (使えない間は出さない)
    out.menu = (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) == 0 && ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
               ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ImVec2(g_card.min.x, mn.y), ImVec2(g_card.min.x + g_card.width, mx.y));
    const float cy = (mn.y + mx.y) * 0.5f, glyph = px(kToolGlyph), from = mn.x + glyph + px(space::s);
    // 名前と、その右の薄い文字。右端は、この後に重ねる目とつまみの分を空ける
    const bool enabled = !card.enabled || *card.enabled;
    const float to = mx.x - cell * static_cast<float>((card.drag_type ? 1 : 0) + (card.enabled ? 1 : 0)) - px(space::xs);
    push_heading_font();
    const float name_w = ImGui::CalcTextSize(card.name).x, sub_x = std::floor(from + name_w + px(space::s));
    clipped_text(dl, mn, ImVec2(to, mx.y), ImVec2(from, cy - ImGui::GetTextLineHeight() * 0.5f),
                 ImGui::GetColorU32(enabled || hovered ? color::text : color::text_weak), card.name);
    pop_font();
    if (card.sub && *card.sub) {
        push_note_font();
        const bool cut = sub_x + ImGui::CalcTextSize(card.sub).x > to;
        clipped_text(dl, mn, ImVec2(std::max(to, sub_x), mx.y), ImVec2(sub_x, std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)),
                     ImGui::GetColorU32(color::text_weak), card.sub);
        pop_font();
        if (cut) help(card.sub);
    }
    draw_icon(dl, card.icon, ImVec2(mn.x + glyph * 0.5f, cy), glyph, ImGui::GetColorU32(enabled ? card.icon_color : color::text_weak));
    float right = mx.x;
    // 右端から つまみ・目 (押せる幅はどちらも cell)
    const auto mark = [&](const char* mark_id, Icon icon, const char* help_text) {
        right -= cell;
        ImGui::SetCursorScreenPos(ImVec2(right, mn.y));
        const bool hit = ImGui::InvisibleButton(mark_id, ImVec2(cell, h));
        const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
        help(help_text);
        draw_icon(dl, icon, ImVec2(right + cell * 0.5f, cy), px(kIconSize), ImGui::GetColorU32(hot ? color::text : color::text_weak));
        return hit;
    };
    if (card.drag_type) {
        mark("##grip", Icon::Grip, "ドラッグで順番を変える");
        drag_source(card.drag_type, card.drag_payload, card.drag_label.empty() ? card.name : card.drag_label.c_str());
    }
    if (card.enabled) out.toggled = mark("##eye", enabled ? Icon::Visible : Icon::Hidden, card.eye_help ? card.eye_help : enabled ? "オフ" : "オン");
    ImGui::PushStyleColor(ImGuiCol_Button, color::card_button);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, color::card_button_hover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, color::card_button_active);
    return out;
}

CardBox end_card() {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    ImDrawList* dl = window->DrawList;
    ImGui::PopStyleColor(3);
    ImGui::EndGroup();
    const ImVec2 max(g_card.min.x + g_card.width, ImGui::GetItemRectMax().y + px(space::xs));
    window->ContentRegionRect.Max.x = g_card.content_max;
    window->WorkRect.Max.x = g_card.work_max;
    g_card.layers.SetCurrentChannel(dl, 0);
    dl->AddRectFilled(g_card.min, max, ImGui::GetColorU32(color::raised), px(kRadiusCard));
    if (g_card.selected) dl->AddRect(g_card.min, max, ImGui::GetColorU32(color::accent), px(kRadiusCard), ImDrawFlags_None, px(kLine));
    g_card.layers.Merge(dl);
    // カード全体を 1 つの部品として置く。次のカードとの間は kCardGap (部品の間を含む)
    const float gap = std::max(px(kCardGap) - ImGui::GetStyle().ItemSpacing.y, 0.0f);
    ImGui::SetCursorScreenPos(g_card.at);
    ImGui::Dummy(ImVec2(g_card.width - (g_card.at.x - g_card.min.x) * 2.0f, max.y - g_card.min.y + gap));
    ImGui::EndGroup();
    ImGui::PopID();
    if (g_card.reveal) ImGui::ScrollToRect(window, ImRect(g_card.min, max), ImGuiScrollFlags_KeepVisibleEdgeY);
    return {g_card.min, max};
}

}  // namespace scene3d::plugin::ui
