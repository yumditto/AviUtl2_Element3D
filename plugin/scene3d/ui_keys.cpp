// 共通の部品のうち、ショートカットキーの割り当ての行 (エディタの設定の「ショートカットキー」。M2-70)
// 宣言は ui_widgets.hpp。キーの受け取りと、割り当ての計算はここではしない (editor_keymap.cpp・core の key_bindings)
#include <algorithm>
#include <cmath>

#include "ui_widgets.hpp"

namespace scene3d::plugin::ui {

namespace {

constexpr const char* kPressKey = "キーを押してください";
constexpr const char* kNoKey = "なし";
constexpr const char* kOr = "/";  // 2 つのキーの間

bool has_caps(const KeyCaps* caps) { return caps && !caps->empty(); }

float cap_width(const std::string& s) { return std::max(ImGui::CalcTextSize(s.c_str()).x + px(kKeyCapPad) * 2.0f, px(kKeyCap)); }
float caps_width(const KeyCaps& caps) {
    float w = px(space::xs) * static_cast<float>(caps.size() - 1);
    for (const std::string& s : caps) w += cap_width(s);
    return std::ceil(w);
}
void draw_caps(ImDrawList* dl, float x, float cy, const KeyCaps& caps, ImU32 back) {
    const float h = px(kKeyCap), y = std::floor(cy - h * 0.5f), text_y = std::floor(cy - ImGui::GetTextLineHeight() * 0.5f);
    for (const std::string& s : caps) {
        const float w = cap_width(s);
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), ImGui::GetColorU32(back), px(kRadiusFrame));
        dl->AddText(ImVec2(std::floor(x + (w - ImGui::CalcTextSize(s.c_str()).x) * 0.5f), text_y), ImGui::GetColorU32(color::text), s.c_str());
        x += w + px(space::xs);
    }
}

void draw_field(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const char* text) {
    const bool empty = !*text;
    if (empty) text = kPressKey;
    const ImVec2 size = ImGui::CalcTextSize(text);
    dl->AddRectFilled(mn, mx, ImGui::GetColorU32(color::frame), px(kRadiusFrame));
    dl->AddRect(mn, mx, ImGui::GetColorU32(color::accent), px(kRadiusFrame), ImDrawFlags_None, px(kLine));
    dl->AddText(ImVec2(std::floor((mn.x + mx.x - size.x) * 0.5f), std::floor((mn.y + mx.y - size.y) * 0.5f)),
                ImGui::GetColorU32(empty ? color::text_weak : color::text), text);
}

// 行の下地は、行の間のすき間の半分ずつまで広げる (ほかの一覧の行と同じ)
float half_gap() { return std::floor(ImGui::GetStyle().ItemSpacing.y * 0.5f); }
// 名前の左 (変えた印とアイコンの分)
float name_offset() { return px(space::m) + px(kIconSize) + px(space::s); }

}  // namespace

float key_field_width(const char* text) {
    return std::max(ImGui::CalcTextSize(kPressKey).x, ImGui::CalcTextSize(text).x) + px(space::s) * 2.0f;
}

void key_field(const char* id, const char* text) {
    ImGui::InvisibleButton(id, ImVec2(key_field_width(text), ImGui::GetFrameHeight()));
    draw_field(ImGui::GetWindowDrawList(), ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), text);
}

void list_heading(const char* name, const char* sub, bool line, bool weak) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 mn = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, top = line ? px(space::s) : 0.0f, h = ImGui::GetFrameHeight();
    if (line) dl->AddLine(ImVec2(mn.x, mn.y + px(space::xs)), ImVec2(mn.x + width, mn.y + px(space::xs)), ImGui::GetColorU32(color::border), px(kLine));
    ImGui::Dummy(ImVec2(width, top + h));
    const float cy = mn.y + top + h * 0.5f;
    push_heading_font();
    dl->AddText(ImVec2(mn.x, std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)), ImGui::GetColorU32(weak ? color::text_weak : color::text), name);
    pop_font();
    if (!sub) return;
    push_note_font();
    const ImVec2 size = ImGui::CalcTextSize(sub);
    dl->AddText(ImVec2(std::floor(mn.x + width - px(space::s) - size.x), std::floor(cy - size.y * 0.5f)), ImGui::GetColorU32(color::text_weak), sub);
    pop_font();
}

KeyRowResult key_row(const char* id, const KeyRow& row) {
    KeyRowResult out;
    const bool waiting = row.waiting >= 0;
    const float gap = px(space::s), glyph = px(kIconSize);
    const ImVec2 mn = ImGui::GetCursorScreenPos(), size(std::max(ImGui::GetContentRegionAvail().x, px(kMinArea)), row_height());
    const ImVec2 mx(mn.x + size.x, mn.y + size.y);
    const float cy = (mn.y + mx.y) * 0.5f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushID(id);
    ImGui::SetNextItemAllowOverlap();
    if (ImGui::InvisibleButton("##row", size) && !waiting) out.pressed = 0;
    const bool visible = ImGui::IsItemVisible(), hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem);
    out.menu = hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    if (!visible) {
        ImGui::PopID();
        return out;
    }
    const float half = half_gap();
    if (waiting) {
        dl->AddRectFilled(ImVec2(mn.x, mn.y - half), ImVec2(mx.x, mx.y + half), ImGui::GetColorU32(color::raised), px(kRadiusButton),
                          row.joined ? ImDrawFlags_RoundCornersTop : ImDrawFlags_RoundCornersAll);
    } else if (hovered) {
        dl->AddRectFilled(ImVec2(mn.x, mn.y - half), ImVec2(mx.x, mx.y + half), ImGui::GetColorU32(color::raised_hover), px(kRadiusButton));
    }

    // 右から: 2 つ目のキー、1 つ目のキー、「＋」
    push_note_font();
    float x = mx.x - gap;
    bool any = false;
    for (int i = 1; i >= 0; --i) {
        const bool field = row.waiting == i;
        if (!field && !has_caps(row.keys[i])) continue;
        if (any) {
            const float w = ImGui::CalcTextSize(kOr).x;
            dl->AddText(ImVec2(x - gap - w, std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)), ImGui::GetColorU32(color::text_weak), kOr);
            x -= w + gap * 2.0f;
        }
        any = true;
        const float w = field ? key_field_width(row.caught) : caps_width(*row.keys[i]);
        x -= w;
        if (field) {
            draw_field(dl, ImVec2(x, mn.y), ImVec2(x + w, mx.y), row.caught);
            continue;
        }
        ImGui::SetCursorScreenPos(ImVec2(x, mn.y));
        ImGui::PushID(i);
        const bool pressed = ImGui::InvisibleButton("##key", ImVec2(w, size.y));
        const bool over = ImGui::IsItemHovered() && !waiting;
        ImGui::PopID();
        pop_font();
        if (!waiting) help("押してから、付けたいキーを押します。外す・初めに戻すは右クリック");
        push_note_font();
        if (pressed && !waiting) out.pressed = i;
        draw_caps(dl, x, cy, *row.keys[i], over ? color::card_button_active : hovered || waiting ? color::raised_active : color::raised);
    }
    if (!any) {
        const float w = ImGui::CalcTextSize(kNoKey).x;
        x -= w;
        dl->AddText(ImVec2(x, std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)), ImGui::GetColorU32(color::text_weak), kNoKey);
    }
    pop_font();
    if (!waiting && has_caps(row.keys[0]) && !has_caps(row.keys[1])) {
        const float w = glyph + px(space::xs) * 2.0f;
        ImGui::SetCursorScreenPos(ImVec2(x - w, mn.y));
        if (ImGui::InvisibleButton("##add", ImVec2(w, size.y))) out.pressed = 1;
        help("キーをもう 1 つ付けます (2 つまで)");
        if (hovered || ImGui::IsItemActive()) {
            draw_icon(dl, Icon::Plus, ImVec2(x - w * 0.5f, cy), glyph, ImGui::GetColorU32(ImGui::IsItemHovered() ? color::text : color::text_weak));
        }
        x -= w;
    }

    if (row.changed) dl->AddCircleFilled(ImVec2(mn.x + px(space::xs), cy), px(kChangedDot), ImGui::GetColorU32(color::accent));
    if (row.icon) draw_icon(dl, *row.icon, ImVec2(mn.x + px(space::m) + glyph * 0.5f, cy), glyph, ImGui::GetColorU32(waiting ? color::accent : color::text_weak));
    const float note_x = std::floor(mn.x + size.x * kKeyNoteRatio), end = x - gap;
    push_note_font();
    const bool noted = *row.note && note_x + ImGui::CalcTextSize(row.note).x <= end;  // 途中で切れるなら出さない
    pop_font();
    clipped_text(dl, mn, ImVec2(std::max(noted ? note_x - gap : end, mn.x), mx.y), ImVec2(mn.x + name_offset(), std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)),
                 ImGui::GetColorU32(color::text), row.name);
    if (noted) {
        push_note_font();
        dl->AddText(ImVec2(note_x, std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)), ImGui::GetColorU32(color::text_weak), row.note);
        pop_font();
    }
    ImGui::SetCursorScreenPos(mn);  // 直前の部品を、行の全体にする
    ImGui::Dummy(size);
    ImGui::PopID();
    return out;
}

int key_answers(const char* text, const KeyAnswer* answers, int count) {
    const ImVec2 mn = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, gap = px(space::s), h = ImGui::GetFrameHeight(), half = half_gap(), left = name_offset();
    float buttons = 0.0f;
    for (int i = 0; i < count; ++i) buttons += button_width(answers[i].name) + gap;
    // 文とボタンが 1 行に入らなければ、ボタンを下の行へ
    const float room = std::max(width - left - gap, px(kMinArea));
    const bool one_line = ImGui::CalcTextSize(text).x + buttons <= room;
    const float text_h = one_line ? h : std::max(ImGui::CalcTextSize(text, nullptr, false, room).y, h);
    const float height = text_h + (one_line || count == 0 ? 0.0f : px(space::xs) + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(mn.x, mn.y - half), ImVec2(mn.x + width, mn.y + height + gap - half), ImGui::GetColorU32(color::raised), px(kRadiusButton), ImDrawFlags_RoundCornersBottom);
    const ImU32 ink = ImGui::GetColorU32(color::warn);
    const float line = ImGui::GetTextLineHeight();
    const float text_y = std::floor(mn.y + (text_h - ImGui::CalcTextSize(text, nullptr, false, one_line ? 0.0f : room).y) * 0.5f);
    draw_icon(dl, Icon::Warn, ImVec2(mn.x + px(space::m) + px(kIconSize) * 0.5f, text_y + line * 0.5f), px(kIconSize), ink);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(mn.x + left, text_y), ink, text, nullptr, one_line ? 0.0f : room);

    int pressed = -1;
    bool accent = true;  // 使える初めの 1 つを、アクセント色で塗る
    ImGui::PushStyleColor(ImGuiCol_Button, color::card_button);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, color::card_button_hover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, color::card_button_active);
    ImGui::SetCursorScreenPos(ImVec2(mn.x + width - buttons, one_line ? mn.y : mn.y + text_h + px(space::xs)));
    for (int i = 0; i < count; ++i) {
        if (i > 0) ImGui::SameLine(0.0f, gap);
        begin_disabled(!answers[i].enabled);
        if (accent && answers[i].enabled ? accent_button(answers[i].name, answers[i].help) : button(answers[i].name, answers[i].help)) pressed = i;
        if (answers[i].enabled) accent = false;
        end_disabled();
    }
    ImGui::PopStyleColor(3);
    ImGui::SetCursorScreenPos(mn);
    ImGui::Dummy(ImVec2(width, height + gap - half * 2.0f));
    return pressed;
}

}  // namespace scene3d::plugin::ui
