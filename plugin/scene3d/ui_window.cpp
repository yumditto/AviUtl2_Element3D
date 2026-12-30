// 共通の部品のうち、浮かべる窓 (イージングの曲線・パス・エディタの設定) の枠と、何も無い画面の案内 (M2-72)
// 宣言は ui_widgets.hpp
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <string>

#include "imgui_internal.h"
#include "ui_widgets.hpp"

namespace scene3d::plugin::ui {

namespace {

ImVec2 smaller(ImVec2 a, ImVec2 b) { return ImVec2(std::min(a.x, b.x), std::min(a.y, b.y)); }

// 窓ごとの、最後に置いたときのエディタの大きさと拡大率。変わったら置き直す
struct Placed {
    ImVec2 area;
    float scale = 0.0f;
};

// 大きさと場所を決める。いつもエディタの中に収める。使う人が動かした・大きさを変えた後は、エディタの大きさが変わるまで触らない
void place_window(const WindowFrame& f) {
    static std::map<std::string, Placed> windows;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float edge = px(space::s);
    const ImVec2 from(vp->WorkPos.x + edge, vp->WorkPos.y + edge);
    const ImVec2 most(std::max(vp->WorkSize.x - edge * 2.0f, 1.0f), std::max(vp->WorkSize.y - edge * 2.0f, 1.0f));
    Placed& last = windows[f.title];
    const bool first = last.scale <= 0.0f;
    const float grown = first ? 1.0f : scale() / last.scale;
    const bool again = first || grown != 1.0f || last.area.x != vp->WorkSize.x || last.area.y != vp->WorkSize.y;
    last = {vp->WorkSize, scale()};

    const bool fixed = f.min_width <= 0.0f;
    ImVec2 size(px(f.width), px(f.height)), pos(vp->WorkPos.x + px(kWindowAt), vp->WorkPos.y + px(kWindowAt));
    if (const ImGuiWindow* window = ImGui::FindWindowByName(f.title); window && !first) {
        if (!fixed) size = ImVec2(window->SizeFull.x * grown, window->SizeFull.y * grown);
        pos = window->Pos;
    }
    size = smaller(size, most);
    size = ImVec2(std::floor(size.x), std::floor(size.y));
    if (fixed) {
        pos = ImVec2(vp->WorkPos.x + (vp->WorkSize.x - size.x) * 0.5f, vp->WorkPos.y + (vp->WorkSize.y - size.y) * 0.5f);
    } else {
        ImGui::SetNextWindowSizeConstraints(smaller(ImVec2(px(f.min_width), px(f.min_height)), most), most);
    }
    pos = ImVec2(std::floor(std::clamp(pos.x, from.x, from.x + most.x - size.x)), std::floor(std::clamp(pos.y, from.y, from.y + most.y - size.y)));
    ImGui::SetNextWindowSize(size, again || fixed ? ImGuiCond_Always : ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(pos, again ? ImGuiCond_Always : fixed ? ImGuiCond_Appearing : ImGuiCond_FirstUseEver);
}

}  // namespace

bool begin_window(const WindowFrame& f, bool* open) {
    place_window(f);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (f.min_width <= 0.0f) flags |= ImGuiWindowFlags_NoResize;
    const float pad = f.list > 0.0f ? 0.0f : px(space::s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, color::panel);
    const bool shown = ImGui::Begin(f.title, open, flags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (!shown) return false;

    // 題の行と、左の列の下地 (角は窓に合わせて丸く)
    const ImVec2 at = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    const float line = px(kLine), bar = std::floor(px(kWindowBar)), round = px(kRadiusCard);
    const float x0 = at.x + line, x1 = at.x + size.x - line, y0 = at.y + line;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, at.y + bar), color::panel_dark, round, ImDrawFlags_RoundCornersTop);
    if (f.list > 0.0f) {
        dl->AddRectFilled(ImVec2(x0, at.y + bar), ImVec2(at.x + px(f.list), at.y + size.y - line), color::panel_dark, round, ImDrawFlags_RoundCornersBottomLeft);
    }

    // 閉じるボタン (右端)
    const float h = ImGui::GetFrameHeight(), y = std::floor(at.y + (bar - h) * 0.5f), cy = y + h * 0.5f, close = x1 - px(space::s) - h;
    ImGui::SetCursorScreenPos(ImVec2(close, y));
    if (icon_button("##close", Icon::Close, "閉じる", nullptr, ButtonLook::Plain, nullptr, kFrameHeight)) *open = false;
    // アイコン・名前・何を編集しているか・(?)
    const float glyph = px(kToolGlyph), gap = px(space::s);
    float x = at.x + px(space::m);
    draw_icon(dl, f.icon, ImVec2(x + glyph * 0.5f, cy), glyph, color::text_weak);
    x += glyph + gap;
    const float right = close - gap - (f.help ? help_mark_width() + ImGui::GetStyle().ItemInnerSpacing.x : 0.0f);
    const auto text = [&](const char* s, ImU32 col) {
        const float w = std::min(ImGui::CalcTextSize(s).x, std::max(right - x, 0.0f));
        clipped_text(dl, ImVec2(x, y), ImVec2(x + w, y + h), ImVec2(std::floor(x), std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)), col, s);
        x += w;
    };
    push_heading_font();
    text(f.title, color::text);
    pop_font();
    if (f.sub && *f.sub) {
        x += px(space::m);
        push_note_font();
        text(f.sub, color::text_weak);
        pop_font();
    }
    if (f.help) {
        ImGui::SetCursorScreenPos(ImVec2(std::floor(x), y));
        ImGui::Dummy(ImVec2(0.0f, h));
        help_mark(f.help);
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x + pad, at.y + bar + pad));
    return true;
}

void end_window() { ImGui::End(); }

void empty_state(Icon icon, const char* title, const char* text) {
    const ImVec2 at = ImGui::GetCursorScreenPos(), area = ImGui::GetContentRegionAvail();
    const float glyph = px(kEmptyIcon), gap = px(space::m), wrap = std::max(std::min(area.x, px(kEmptyWidth)), px(kMinArea));
    push_heading_font();
    const ImVec2 title_size = ImGui::CalcTextSize(title);
    pop_font();
    push_note_font();
    const ImVec2 text_size = ImGui::CalcTextSize(text, nullptr, false, wrap);
    pop_font();
    const float full = glyph + gap + title_size.y + px(space::xs) + text_size.y, cx = at.x + area.x * 0.5f;
    float y = std::floor(at.y + std::max((area.y - full) * 0.5f, 0.0f));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    draw_icon(dl, icon, ImVec2(cx, y + glyph * 0.5f), glyph, ImGui::GetColorU32(color::text_weak));
    y += glyph + gap;
    push_heading_font();
    dl->AddText(ImVec2(std::floor(cx - title_size.x * 0.5f), y), ImGui::GetColorU32(color::text), title);
    pop_font();
    y += title_size.y + px(space::xs);
    push_note_font();
    dl->AddText(nullptr, 0.0f, ImVec2(std::floor(cx - text_size.x * 0.5f), std::floor(y)), ImGui::GetColorU32(color::text_weak), text, nullptr, wrap);
    pop_font();
}

}  // namespace scene3d::plugin::ui
