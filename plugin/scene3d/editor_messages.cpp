// 視点の下に重ねる知らせ: 注意 (6 秒で消える)・エラー (直るまで残す)・途中の表示・処理時間 (M2-64。docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>

#include "common.hpp"

namespace scene3d::plugin::editor {

namespace {

void show_notice(std::wstring_view text, Notice kind, bool done) {
    g.notice = to_utf8(text);
    g.notice_kind = kind;
    g.notice_done = done;
    // エディタは入力が来るまで描かないので、消す時刻はタイマーで知る (WM_TIMER)
    if (g.hwnd) SetTimer(g.hwnd, kNoticeTimer, static_cast<UINT>(ui::kMessageSeconds * 1000.0f), nullptr);
    request_frame();
}

struct Line {
    const char* text;
    ImU32 color;
};

}  // namespace

void notify(std::wstring_view text, Notice kind) { show_notice(text, kind, false); }
void notify_done(std::wstring_view text) { show_notice(text, Notice::Other, true); }

void expire_notice() {
    if (g.hwnd) KillTimer(g.hwnd, kNoticeTimer);
    if (g.notice.empty()) return;
    g.notice.clear();
    request_frame();
}

void clear_notice(Notice kind) {
    if (!g.notice.empty() && g.notice_kind == kind) expire_notice();
}

void set_trouble(Trouble kind, std::wstring_view text) {
    std::string& now = g.trouble[static_cast<std::size_t>(kind)];
    if (now.empty() && text.empty()) return;
    std::string next = to_utf8(text);
    if (now == next) return;
    now = std::move(next);
    request_frame();
}

bool has_trouble(Trouble kind) { return !g.trouble[static_cast<std::size_t>(kind)].empty(); }

void draw_messages(ImVec2 mn, ImVec2 mx, bool locked) {
    const float gap = ui::px(ui::space::s);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(mn, mx, true);
    float bottom = mx.y - gap;
    // 処理時間は視点の左下。知らせはその上に積む
    if (g.settings.show_timing && g.has_doc) {
        char buf[80];
        std::snprintf(buf, sizeof(buf), "視点 %.1f ms  形 %.1f ms", g.view_ms, g.worker ? g.worker->last_build_ms() : 0.0);
        ui::push_note_font();
        const ImVec2 ts = ImGui::CalcTextSize(buf);
        const ImVec2 at(mn.x + gap, bottom - ts.y);
        const float pad = ui::px(ui::space::xs);
        dl->AddRectFilled(ImVec2(at.x - pad, at.y - pad), ImVec2(at.x + ts.x + pad, at.y + ts.y + pad), ui::color::panel, ui::px(ui::kRadiusFrame));
        dl->AddText(at, ui::color::text_weak, buf);
        ui::pop_font();
        bottom = at.y - pad - gap;
    }
    // 下から: 途中の表示・注意・エラー・編集できない理由
    std::vector<Line> lines;
    const auto now = std::chrono::steady_clock::now();
    const bool busy = g.has_doc && g.worker && !g.worker->idle();
    if (busy && !g.shapes_busy) g.shapes_since = now;
    g.shapes_busy = busy;
    if (busy && std::chrono::duration<float>(now - g.shapes_since).count() >= ui::kBusySeconds) {
        lines.push_back({"形を作っています...", ui::color::text_weak});
    }
    if (!g.notice.empty()) lines.push_back({g.notice.c_str(), g.notice_done ? ui::color::text : ui::color::warn});
    for (const std::string& t : g.trouble) {
        if (!t.empty()) lines.push_back({t.c_str(), ui::color::error});
    }
    if (locked) lines.push_back({"再生・出力中は編集できません", ui::color::warn});
    const float pad_x = ui::px(ui::space::m), pad_y = ui::px(ui::space::s);
    const float width = std::min(ui::px(ui::kMessageWidth), mx.x - mn.x - gap * 2.0f), wrap = std::max(width - pad_x * 2.0f, 1.0f);
    for (const Line& line : lines) {
        const ImVec2 ts = ImGui::CalcTextSize(line.text, nullptr, false, wrap);
        const ImVec2 size(ts.x + pad_x * 2.0f, ts.y + pad_y * 2.0f);
        const ImVec2 at(std::floor((mn.x + mx.x - size.x) * 0.5f), std::floor(bottom - size.y));
        dl->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y), ui::color::raised, ui::px(ui::kRadiusCard));
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(at.x + pad_x, at.y + pad_y), line.color, line.text, nullptr, wrap);
        bottom = at.y - ui::px(ui::space::xs);
    }
    dl->PopClipRect();
}

}  // namespace scene3d::plugin::editor
