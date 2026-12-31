// 視点の下に重ねる知らせ: 注意 (6 秒で消える)・エラー (直るまで残す)・途中の表示・処理時間 (M2-64。docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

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

// 視点の下にある物 (「出力 1920 × 1080」・右下のボタン・処理時間)。知らせは、これに重ならない所まで上げる
struct Placed {
    ImVec2 min, max;
};
// 高さ size.y の箱 (左の端 x) を、bottom から上へ、placed に重ならない所に置いたときの下の端
float free_bottom(const std::vector<Placed>& placed, float x, ImVec2 size, float bottom, float gap) {
    for (std::size_t pass = 0; pass < placed.size(); ++pass) {
        for (const Placed& p : placed) {
            const bool over = x < p.max.x + gap && x + size.x > p.min.x - gap && bottom - size.y < p.max.y + gap && bottom > p.min.y - gap;
            if (over) bottom = p.min.y - gap;
        }
    }
    return bottom;
}

}  // namespace

void notify(std::wstring_view text, Notice kind) { show_notice(text, kind, false); }
void notify_done(std::wstring_view text, Notice kind) { show_notice(text, kind, true); }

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
    std::vector<Placed> placed;
    if (g.has_doc) {
        if (g.view_label_max.x > g.view_label_min.x) placed.push_back({g.view_label_min, g.view_label_max});
        placed.push_back({g.view_tools_min, mx});
    }
    // 処理時間は視点の左下。知らせはその上に積む
    if (g.settings.show_timing && g.has_doc) {
        char buf[256];
        const int used = std::snprintf(buf, sizeof(buf), "視点 %.1f ms  形 %.1f ms", g.view_ms, g.worker ? g.worker->last_build_ms() : 0.0);
        if (g.play_shown > 0) std::snprintf(buf + used, sizeof(buf) - static_cast<std::size_t>(used), "\n再生 %lld コマ (飛ばした %lld)", g.play_shown, g.play_skipped);
        if (const PlayCacheStats c = play_cache_stats(); c.kept > 0) {
            const std::size_t end = std::strlen(buf);
            std::snprintf(buf + end, sizeof(buf) - end, "\n先読み %zu 枚 %.0f MB (使った %lld)", c.pictures, static_cast<double>(c.bytes) / 1048576.0, c.used);
        }
        ui::push_note_font();
        const ImVec2 ts = ImGui::CalcTextSize(buf);
        const float pad = ui::px(ui::space::xs);
        const ImVec2 at(mn.x + gap, free_bottom(placed, mn.x + gap, ts, bottom, pad) - ts.y);
        dl->AddRectFilled(ImVec2(at.x - pad, at.y - pad), ImVec2(at.x + ts.x + pad, at.y + ts.y + pad), ui::color::panel, ui::px(ui::kRadiusFrame));
        dl->AddText(at, ui::color::text_weak, buf);
        ui::pop_font();
        placed.push_back({ImVec2(at.x - pad, at.y - pad), ImVec2(at.x + ts.x + pad, at.y + ts.y + pad)});
    }
    // 下から: 先読みの箱・途中の表示・注意・エラー・編集できない理由
    if (const auto top = draw_play_ahead_box(mn, mx, [&](float x, ImVec2 size) { return std::floor(free_bottom(placed, x, size, bottom, ui::px(ui::space::xs))); })) {
        bottom = *top - ui::px(ui::space::xs);
        ImGui::SetCursorScreenPos(mn);
    }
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
        const float x = std::floor((mn.x + mx.x - size.x) * 0.5f);
        const ImVec2 at(x, std::floor(free_bottom(placed, x, size, bottom, ui::px(ui::space::xs)) - size.y));
        dl->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y), ui::color::raised, ui::px(ui::kRadiusCard));
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(at.x + pad_x, at.y + pad_y), line.color, line.text, nullptr, wrap);
        bottom = at.y - ui::px(ui::space::xs);
    }
    dl->PopClipRect();
}

}  // namespace scene3d::plugin::editor
