// 共通の部品のうち、色を選ぶもの: 設定の行の色 (color_edit)・色見本 (color_swatches)・2 つが開く、色を選ぶ窓 (M2-72)
// 宣言は ui_widgets.hpp。色の計算は core の color_pick
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "scene3d/color_pick.hpp"
#include "ui_widgets.hpp"

namespace scene3d::plugin::ui {

namespace {

using text3d::Vec3;

constexpr const char* kPickerId = "##picker";

ImU32 packed(Vec3 c) { return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, 1.0f)); }

Edit joined(Edit a, Edit b) { return {a.changed || b.changed, a.finished || b.finished}; }

// 直前の部品 (印を動かす四角) の結果
Edit dragged(bool changed) {
    if (changed) ImGui::MarkItemEdited(ImGui::GetItemID());
    return {changed, ImGui::IsItemDeactivatedAfterEdit()};
}

// 16 進の欄。6 桁そろったときに変える (打っている途中の色を出さない)。3 桁は、打ち終わったときに
// mix: 「複数の値」と出す (空の欄から打つ。今の色と同じ色を打っても、変えたことにする)
Edit code_input(const char* id, Vec3* rgb, float width, bool mix = false) {
    std::string text = mix ? std::string() : color_code(*rgb);
    ImGui::SetNextItemWidth(width);
    const bool typed = ImGui::InputTextWithHint(id, mix ? kMixedText : "", &text, ImGuiInputTextFlags_AutoSelectAll);
    Edit e;
    e.finished = ImGui::IsItemDeactivatedAfterEdit();
    if (!typed && !e.finished) return e;
    if (const auto c = parse_color_code(text, e.finished); c && (mix || color_code(*c) != color_code(*rgb))) {
        *rgb = *c;
        e.changed = true;
    }
    return e;
}

// 開いている、色を選ぶ窓 (1 つだけ)
struct Picker {
    ImGuiID id = 0;
    Hsv hsv;      // 灰色や黒の間も、色相と彩度を覚えておく
    Vec3 sent;    // 最後に渡した色。戻ってきた色がこれと違えば、外から変えられた (元に戻す・キー)
    Vec3 before;  // 窓を開いたときの色
    ImVec2 pos;
};
Picker g_picker;
void open_picker() {
    ImGui::OpenPopup(kPickerId);
    g_picker.id = 0;
}

// 彩度 (横) と明度 (縦) の四角
Edit square(Hsv* c, ImVec2 size) {
    ImGui::InvisibleButton("##square", size);
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    bool changed = false;
    if (ImGui::IsItemActive()) {
        const ImVec2 m = ImGui::GetIO().MousePos;
        const float s = std::clamp((m.x - mn.x) / size.x, 0.0f, 1.0f), v = 1.0f - std::clamp((m.y - mn.y) / size.y, 0.0f, 1.0f);
        changed = s != c->s || v != c->v;
        c->s = s;
        c->v = v;
    }
    const Edit e = dragged(changed);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 pure = packed(hsv_to_rgb({c->h, 1.0f, 1.0f}));
    dl->AddRectFilledMultiColor(mn, mx, color::pick_white, pure, pure, color::pick_white);
    dl->AddRectFilledMultiColor(mn, mx, color::pick_clear, color::pick_clear, color::pick_black, color::pick_black);
    // 印: 中は選んだ色。明るい所でも暗い所でも見えるように、白の外に黒の線
    const float r = px(kPickerKnob), line = px(kLine);
    const ImVec2 at(std::clamp(mn.x + size.x * c->s, mn.x + line, mx.x - line), std::clamp(mn.y + size.y * (1.0f - c->v), mn.y + line, mx.y - line));
    dl->AddCircleFilled(at, r, packed(hsv_to_rgb(*c)));
    dl->AddCircle(at, r + line, color::pick_black, 0, line);
    dl->AddCircle(at, r, color::pick_white, 0, px(kLineBold));
    return e;
}

// 色相の帯
Edit hue_bar(Hsv* c, ImVec2 size) {
    ImGui::InvisibleButton("##hue", size);
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    bool changed = false;
    if (ImGui::IsItemActive()) {
        const float h = std::clamp((ImGui::GetIO().MousePos.x - mn.x) / size.x, 0.0f, 1.0f);
        changed = h != c->h;
        c->h = h;
    }
    const Edit e = dragged(changed);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    constexpr int kParts = 6;
    for (int i = 0; i < kParts; ++i) {
        const auto x = [&](int n) { return std::floor(mn.x + size.x * static_cast<float>(n) / static_cast<float>(kParts)); };
        const auto col = [](int n) { return packed(hsv_to_rgb({static_cast<float>(n) / static_cast<float>(kParts), 1.0f, 1.0f})); };
        dl->AddRectFilledMultiColor(ImVec2(x(i), mn.y), ImVec2(x(i + 1), mx.y), col(i), col(i + 1), col(i + 1), col(i));
    }
    const float r = px(kPickerKnob), line = px(kLine);
    const ImVec2 at(std::clamp(mn.x + size.x * c->h, mn.x + r, mx.x - r), (mn.y + mx.y) * 0.5f);
    dl->AddCircleFilled(at, r, packed(hsv_to_rgb({c->h, 1.0f, 1.0f})));
    dl->AddCircle(at, r + line, color::pick_black, 0, line);
    dl->AddCircle(at, r, color::pick_white, 0, px(kLineBold));
    return e;
}

// 名前と 3 つの数値の行。v は 0〜1、見せる値は × ratio。変わった番号を changed に (無ければ -1)
Edit triple(const char* name, const char* const (&help_text)[3], float (&v)[3], const float (&reset)[3], const Num (&n)[3], int* changed) {
    Edit e;
    ImGui::PushID(name);
    ImGui::AlignTextToFramePadding();
    const float x0 = ImGui::GetCursorPosX(), gap = px(space::xs), from = px(kPickerLabel);
    push_note_font();
    ImGui::PushStyleColor(ImGuiCol_Text, color::text_weak);
    ImGui::TextUnformatted(name);
    ImGui::PopStyleColor();
    pop_font();
    const float w = std::floor((px(kPickerWidth) - from - gap * 2.0f) / 3.0f);
    for (int i = 0; i < 3; ++i) {
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorPosX(x0 + from + (w + gap) * static_cast<float>(i));
        ImGui::PushID(i);
        const Edit one = drag_number_width("##v", &v[i], n[i], reset[i], w);
        ImGui::PopID();
        help(help_text[i]);
        if (one.changed) *changed = i;
        e = joined(e, one);
    }
    ImGui::PopID();
    return e;
}

// 色を選ぶ窓。anchor: 押した所の四角 (その下に開く。入らなければ上)。rgb を変える。開いていなければ何もしない
Edit picker_window(ImVec2 anchor_mn, ImVec2 anchor_mx, Vec3* rgb, Vec3 reset) {
    if (!ImGui::IsPopupOpen(kPickerId)) return {};
    const float pad = px(space::m), gap = px(space::s), row = ImGui::GetFrameHeight(), line = ImGui::GetStyle().ItemSpacing.y;
    const float below = px(kPickerHue) + gap * 2.0f + row * 3.0f + line * 2.0f;  // 四角の下に置く物
    const ImVec2 size(px(kPickerWidth) + pad * 2.0f, px(kPickerSquare) + below + pad * 2.0f);
    const ImGuiID id = ImGui::GetID(kPickerId);
    Picker& p = g_picker;
    if (p.id != id) {
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImVec2 pos(anchor_mx.x - size.x, anchor_mx.y + px(space::xs));
        const float over = anchor_mn.y - px(space::xs) - size.y;
        if (pos.y + size.y > vp->WorkPos.y + vp->WorkSize.y - gap && over >= vp->WorkPos.y + gap) pos.y = over;
        p = {id, rgb_to_hsv(*rgb), *rgb, *rgb, pos};  // 開いている間は、押した所が動いても窓は動かさない
    } else if (!same_color(*rgb, p.sent)) {
        p.hsv = rgb_to_hsv(*rgb, p.hsv);
    }
    if (!begin_sized_menu(kPickerId, p.pos, size)) return {};
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::IsAnyItemActive()) close_menu();

    Edit e;
    const float w = px(kPickerWidth), high = std::max(ImGui::GetContentRegionAvail().y - below, px(kPickerSquareMin));
    ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, gap);
    e = joined(e, square(&p.hsv, ImVec2(w, std::floor(high))));
    e = joined(e, hue_bar(&p.hsv, ImVec2(w, std::floor(px(kPickerHue)))));
    ImGui::PopStyleVar();
    if (e.changed) *rgb = hsv_to_rgb(p.hsv);

    // 前の色 › 今の色 (前の色を押すと戻る)・16 進
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float chevron = px(kChevronSize);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const auto swatch = [&](float x, Vec3 c, bool hot) {
        const ImVec2 mn(x, at.y), mx(x + row, at.y + row);
        dl->AddRectFilled(mn, mx, packed(c), px(kRadiusFrame));
        dl->AddRect(mn, mx, hot ? color::text : color::mark_line, px(kRadiusFrame), ImDrawFlags_None, px(kLine));
    };
    if (ImGui::InvisibleButton("##before", ImVec2(row, row)) && !same_color(p.before, *rgb)) {
        *rgb = p.before;
        p.hsv = rgb_to_hsv(*rgb, p.hsv);
        e.changed = e.finished = true;
    }
    help("前の色 (窓を開いたときの色)。押すと戻します");
    swatch(at.x, p.before, ImGui::IsItemHovered());
    draw_icon(dl, Icon::Right, ImVec2(at.x + row + chevron * 0.5f, at.y + row * 0.5f), chevron, color::text_weak);
    ImGui::SameLine(0.0f, chevron);
    ImGui::Dummy(ImVec2(row, row));
    help("今の色");
    ImGui::SameLine(0.0f, gap);
    const Edit code = code_input("##code", rgb, w - row * 2.0f - chevron - gap);
    help("16 進の色 (#RRGGBB)");
    if (code.changed) p.hsv = rgb_to_hsv(*rgb, p.hsv);
    e = joined(e, code);
    swatch(at.x + row + chevron, *rgb, false);

    int part = -1;
    float v[3] = {rgb->x, rgb->y, rgb->z};
    const float first[3] = {reset.x, reset.y, reset.z};
    const Num level = Num{1.0f, 0.0f, 255.0f, "%.0f", nullptr, 255.0f}.use(0.0f, 255.0f);
    e = joined(e, triple("RGB", {"赤 (0〜255)", "緑 (0〜255)", "青 (0〜255)"}, v, first, {level, level, level}, &part));
    if (part >= 0) {
        *rgb = {v[0], v[1], v[2]};
        p.hsv = rgb_to_hsv(*rgb, p.hsv);
        part = -1;
    }
    const Hsv initial = rgb_to_hsv(reset);
    float hsv[3] = {p.hsv.h, p.hsv.s, p.hsv.v};
    const float first_hsv[3] = {initial.h, initial.s, initial.v};
    const Num percent{0.5f, 0.0f, 100.0f, "%.0f", "%", 100.0f};
    e = joined(e, triple("HSV", {"色相 (0〜360°)", "彩度 (0〜100%)", "明度 (0〜100%)"}, hsv, first_hsv, {{1.0f, 0.0f, 360.0f, "%.0f", "°", 360.0f}, percent, percent}, &part));
    if (part >= 0) {
        p.hsv = {hsv[0], hsv[1], hsv[2]};
        *rgb = hsv_to_rgb(p.hsv);
    }
    p.sent = *rgb;
    end_menu();
    return e;
}

}  // namespace

Edit color_edit(const char* id, float rgb[3], const float reset[3]) {
    const bool mix = take_mixed();
    Vec3 c{rgb[0], rgb[1], rgb[2]};
    const Vec3 first{reset[0], reset[1], reset[2]};
    const float h = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const float width = std::max(ImGui::GetContentRegionAvail().x - take_reserve(), px(kMinArea));
    ImGui::PushID(id);
    ImGui::BeginGroup();
    Edit e = code_input("##code", &c, std::max(width - h - gap, 1.0f), mix);
    ImGui::SameLine(0.0f, gap);
    if (ImGui::InvisibleButton("##swatch", ImVec2(h, h))) open_picker();
    help("色を選ぶ窓を開きます (右クリックで初めの値に戻します)");
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    const bool hovered = ImGui::IsItemHovered();
    ImGui::EndGroup();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseClicked(ImGuiMouseButton_Right) &&
        (mix || c.x != first.x || c.y != first.y || c.z != first.z)) {
        c = first;
        e.changed = e.finished = true;
    }
    e = joined(e, picker_window(mn, mx, &c, first));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(mn, mx, ImGui::GetColorU32(packed(c)), px(kRadiusFrame));
    dl->AddRect(mn, mx, ImGui::GetColorU32(hovered ? color::text_weak : color::mark_line), px(kRadiusFrame), ImDrawFlags_None, px(kLine));
    ImGui::PopID();
    if (e.changed) {
        rgb[0] = c.x;
        rgb[1] = c.y;
        rgb[2] = c.z;
    }
    return e;
}

void gradient_bar(const char* id, const std::vector<ImVec4>& colors) {
    const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x - take_reserve(), px(kMinArea)), ImGui::GetFrameHeight());
    ImGui::InvisibleButton(id, size);
    if (colors.empty() || !ImGui::IsItemVisible()) return;
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const auto col = [&](std::size_t i) { return ImGui::GetColorU32(colors[std::min(i, colors.size() - 1)]); };
    const std::size_t parts = std::max<std::size_t>(colors.size() - 1, 1);
    for (std::size_t i = 0; i < parts; ++i) {
        const auto x = [&](std::size_t n) { return std::floor(mn.x + size.x * static_cast<float>(n) / static_cast<float>(parts)); };
        dl->AddRectFilledMultiColor(ImVec2(x(i), mn.y), ImVec2(x(i + 1), mx.y), col(i), col(i + 1), col(i + 1), col(i));
    }
    dl->AddRect(mn, mx, ImGui::GetColorU32(color::mark_line), 0.0f, ImDrawFlags_None, px(kLine));
}

Swatches color_swatches(const char* id, const std::uint32_t* colors, int count, int selected, std::uint32_t* made) {
    Swatches out;
    const float s = std::floor(px(kSwatchSize)), gap = px(space::xs), h = ImGui::GetFrameHeight();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushID(id);
    for (int i = 0; i <= count; ++i) {
        if (i > 0) same_line_or_wrap(s, gap);
        const bool add = i == count;
        ImGui::PushID(add ? -1 : i);  // 「+」の窓は、色見本が増えても開いたまま
        const bool pressed = ImGui::InvisibleButton(add ? "##add" : "##swatch", ImVec2(s, h));
        const bool hovered = ImGui::IsItemHovered();
        const ImVec2 mn(ImGui::GetItemRectMin().x, std::floor(ImGui::GetItemRectMin().y + (h - s) * 0.5f)), mx(mn.x + s, mn.y + s);
        if (add) {
            help("好きな色を選びます (使った色は、新しい順に 8 つ残ります)");
            dl->AddRectFilled(mn, mx, ImGui::GetColorU32(hovered ? color::raised_hover : color::raised), px(kRadiusFrame));
            draw_icon(dl, Icon::Plus, ImVec2((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f), px(kChevronSize), ImGui::GetColorU32(hovered ? color::text : color::text_weak));
            if (pressed) {
                open_picker();
                out.opened = true;
            }
            const auto part = [&](int shift) { return static_cast<float>((*made >> shift) & 0xFFu) / 255.0f; };
            const Vec3 now{part(16), part(8), part(0)};
            Vec3 c = now;
            out.edit = picker_window(mn, mx, &c, now);
            if (out.edit.changed) {
                const auto byte = [](float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
                const std::uint32_t next = byte(c.x) << 16 | byte(c.y) << 8 | byte(c.z);
                out.edit.changed = next != *made;
                *made = next;
            }
        } else {
            char name[16];
            std::snprintf(name, sizeof(name), "#%06X", static_cast<unsigned>(colors[i] & 0xFFFFFFu));
            help(name);
            if (pressed) out.pressed = i;
            dl->AddRectFilled(mn, mx, ImGui::GetColorU32(hex(colors[i])), px(kRadiusFrame));
            const bool on = i == selected;
            const ImU32 line = ImGui::GetColorU32(on ? color::accent : hovered ? color::text_weak : color::mark_line);
            dl->AddRect(mn, mx, line, px(kRadiusFrame), ImDrawFlags_None, on ? px(kLineBold) : px(kLine));
        }
        ImGui::PopID();
    }
    ImGui::PopID();
    return out;
}

}  // namespace scene3d::plugin::ui
