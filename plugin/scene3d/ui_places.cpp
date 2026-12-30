// 共通の部品のうち、プリセットの参照先の行 (エディタの設定の「プリセット」。M2-71)
// 宣言は ui_widgets.hpp。参照先を読むことと、並びの計算はここではしない (core の preset_reader・preset_places)
#include <algorithm>
#include <cmath>

#include "ui_widgets.hpp"

namespace scene3d::plugin::ui {

PlaceRowResult place_row(const char* id, const PlaceRow& row) {
    PlaceRowResult out;
    const float gap = px(space::s), glyph = px(kIconSize), cell = glyph + gap, h = std::floor(px(kPlaceRow));
    const ImVec2 mn = ImGui::GetCursorScreenPos(), size(std::max(ImGui::GetContentRegionAvail().x, px(kMinArea)), h);
    const ImVec2 mx(mn.x + size.x, mn.y + h);
    const float cy = std::floor((mn.y + mx.y) * 0.5f);
    out.mn = mn;
    out.mx = mx;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushID(id);
    ImGui::SetNextItemAllowOverlap();
    out.pressed = ImGui::InvisibleButton("##row", size);
    const bool visible = ImGui::IsItemVisible(), hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem);
    out.menu = hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    if (!visible) {
        ImGui::PopID();
        return out;
    }
    const float radius = px(kRadiusCard);
    dl->AddRectFilled(mn, mx, ImGui::GetColorU32(hovered ? color::raised_hover : color::raised), radius);
    if (row.selected) dl->AddRect(mn, mx, ImGui::GetColorU32(color::accent), radius, ImDrawFlags_None, px(kLine));

    // 左: つまみ・アイコン
    float left = mn.x + gap;
    if (row.drag_type) {
        ImGui::SetCursorScreenPos(ImVec2(left, mn.y));
        ImGui::InvisibleButton("##grip", ImVec2(cell, h));
        const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
        help("ドラッグで順番を変える (一覧の見出しの順番)");
        drag_source(row.drag_type, row.drag_payload, row.path);
        draw_icon(dl, Icon::Grip, ImVec2(left + glyph * 0.5f, cy), glyph, ImGui::GetColorU32(hot ? color::text : color::text_weak));
    }
    left += cell;
    draw_icon(dl, row.folder ? Icon::Folder : Icon::File, ImVec2(left + glyph * 0.5f, cy), glyph, ImGui::GetColorU32(row.weak ? color::with_alpha(color::text_weak, color::weak_icon_alpha) : color::text_weak));
    left += cell;

    // 右から: 場所を開く・スイッチ・保存先か読むだけ
    float right = mx.x - gap * 0.5f - cell;
    ImGui::SetCursorScreenPos(ImVec2(right, mn.y));
    out.opened = ImGui::InvisibleButton("##open", ImVec2(cell, h));
    const bool open_hot = ImGui::IsItemHovered();
    help(row.folder ? "場所を開く" : "ファイルのある場所を開く");
    draw_icon(dl, Icon::OpenOutside, ImVec2(right + cell * 0.5f, cy), glyph, ImGui::GetColorU32(open_hot ? color::text : color::text_weak));
    right -= check_width() + gap * 0.5f;
    ImGui::SetCursorScreenPos(ImVec2(right, std::floor(cy - ImGui::GetFrameHeight() * 0.5f)));
    bool on = row.on;
    out.toggled = check_inline("##on", &on, row.on ? "オフにすると、読まず、一覧にも出しません" : "オンにすると、読んで一覧に出します");
    push_note_font();
    const char* tag = row.save ? "保存先" : "読むだけ";
    const float tag_w = px(kPlaceSaveTag), tag_h = px(kSmallButtonHeight);
    right -= tag_w + gap;
    const ImVec2 ts = ImGui::CalcTextSize(tag), tag_min(right, std::floor(cy - tag_h * 0.5f));
    if (row.save) dl->AddRectFilled(tag_min, ImVec2(tag_min.x + tag_w, tag_min.y + tag_h), ImGui::GetColorU32(color::accent_bg), px(kRadiusFrame));
    dl->AddText(ImVec2(std::floor(tag_min.x + (tag_w - ts.x) * 0.5f), std::floor(cy - ts.y * 0.5f)), ImGui::GetColorU32(row.save ? color::text : color::text_weak), tag);
    pop_font();
    ImGui::SetCursorScreenPos(ImVec2(right, mn.y));
    ImGui::Dummy(ImVec2(tag_w, h));
    help(row.save ? "新しいプリセットを、ここに保存します" : "ここにあるプリセットは、名前の変更と削除ができません");
    right -= gap;

    // 真ん中: 場所と、その下に様子
    push_note_font();
    const float note_h = ImGui::GetTextLineHeight();
    pop_font();
    const float line = ImGui::GetTextLineHeight(), top = std::floor(cy - (line + note_h) * 0.5f);
    clipped_text(dl, mn, ImVec2(right, mx.y), ImVec2(left, top), ImGui::GetColorU32(row.weak ? color::text_weak : color::text), row.path);
    const bool cut = left + ImGui::CalcTextSize(row.path).x > right;
    push_note_font();
    clipped_text(dl, mn, ImVec2(right, mx.y), ImVec2(left, top + line), ImGui::GetColorU32(row.warn ? color::warn : color::text_weak), row.note);
    const bool note_cut = left + ImGui::CalcTextSize(row.note).x > right;
    pop_font();
    if (row.busy) {
        // いくつあるかは読み終わるまで分からないので、割合ではなく動いていることだけを見せる
        const float y = mx.y - px(space::xs), t = static_cast<float>(std::fmod(ImGui::GetTime(), kSweepSeconds)) / kSweepSeconds;
        const float w = right - left, part = w * 0.3f, a = left + (w + part) * t - part;
        dl->AddLine(ImVec2(left, y), ImVec2(right, y), ImGui::GetColorU32(color::switch_off), px(kLineBold));
        dl->AddLine(ImVec2(std::max(a, left), y), ImVec2(std::min(a + part, right), y), ImGui::GetColorU32(color::accent), px(kLineBold));
        keep_animating();
    }
    ImGui::SetCursorScreenPos(mn);  // 直前の部品を、行の全体にする
    ImGui::Dummy(size);
    if (cut || note_cut) {
        const float x = ImGui::GetIO().MousePos.x;
        if (x >= left && x < right) help(note_cut ? (std::string(row.path) + "\n" + row.note).c_str() : row.path);
    }
    ImGui::PopID();
    return out;
}

}  // namespace scene3d::plugin::ui
