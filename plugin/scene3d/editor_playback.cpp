// エディタの再生と、タイムラインの再生範囲: 進め方・目盛りの上の帯・命令・右クリックのメニュー (M2-75。docs/code-map.md)
//
// 出すコマの計算は core (play_range.hpp)。範囲はシーンデータにも元に戻すの履歴にも入れず、本体のオブジェクトごとに
// AviUtl2 を閉じるまで覚える。繰り返すか・止めたときにどこへ戻るかは、使う人の好みなのでエディタの設定 (PlaySettings)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>

#include "common.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/timeline_layout.hpp"

namespace scene3d::plugin::editor {

namespace {

const char* const kNoLengthHelp = "「設定」の「長さ」が 0 秒で、キーも無いので再生できません";

long long frame_now() { return std::llround(g.time * edit_fps()); }
double seconds_of(long long frame) { return static_cast<double>(frame) / edit_fps(); }

FrameSpan play_whole() { return whole_frames(play_length(g.scene), edit_fps()); }
// 今の再生範囲。決めていなければ whole と同じ
FrameSpan play_span(const FrameSpan& whole) {
    const auto it = g.play_ranges.find(g.play_object);
    return play_frames(it != g.play_ranges.end() ? std::optional(it->second) : std::nullopt, whole, edit_fps());
}
void set_play_span(const FrameSpan& span, const FrameSpan& whole) {
    if (const std::optional<PlayRange> range = play_range_of(span, whole, edit_fps())) {
        g.play_ranges[g.play_object] = *range;
    } else {
        g.play_ranges.erase(g.play_object);
    }
    request_frame();
}

std::string seconds_text(long long frame) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f 秒", seconds_of(frame));
    return buf;
}
// 「0.50〜1.50 秒 (60 フレーム)」
std::string span_text(const FrameSpan& span) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%.2f〜%.2f 秒 (%lld フレーム)", seconds_of(span.start), seconds_of(span.end), span.count());
    return buf;
}

// 先に描いた所だけの再生 (メモリに全部は入らなかったとき。M2-78)。使う人が決めた範囲は変えない
struct Prepared {
    bool on = false;               // 「範囲を先読みして再生」で始めた再生
    std::optional<FrameSpan> part;  // of のうち、描いてある所
    FrameSpan of;
} g_prepared;

// 今のコマ now から、今の範囲と設定で再生するもの
Playback playback_from(long long now) {
    const FrameSpan whole = play_whole(), span = play_span(whole);
    if (g_prepared.part && g_prepared.of == span) return start_play(*g_prepared.part, now, edit_fps(), g.settings.play.once, false);
    return start_play(span, now, edit_fps(), g.settings.play.once, span == whole && g.scene.settings.duration <= 0.0);
}

void begin_playback(const Playback& playback) {
    g.playback = playback;
    g.play_wall = std::chrono::steady_clock::now();
    g.play_passed = 0;
}

void begin_playing() {
    leave_play_ahead();
    if (!can_play()) return;
    g.playing = true;
    g.play_return = g.time;
    g.play_shown = g.play_skipped = 0;
    begin_playback(playback_from(frame_now()));
    request_frame();
}

// 次のコマの時刻に画面を描かせるタイマー
struct PlayClock {
    HANDLE timer = nullptr;
    PTP_WAIT wait = nullptr;
} g_play_clock;
constexpr double kPlayGap = 0.004;  // 描くのが間に合わないときも、次を描くまでに空ける時間 (秒)。同じスレッドで動く本体の画面のため

// マウスの動きなどで先に描き始めたら、待っていた分は取り消す。描いている間に鳴ると、描き終わってすぐまた描くのが続き、
// 本体の画面に時間が回らなくなる
void cancel_play_clock() {
    if (!g_play_clock.wait) return;
    SetThreadpoolWait(g_play_clock.wait, nullptr, nullptr);
    CancelWaitableTimer(g_play_clock.timer);
    WaitForSingleObject(g_play_clock.timer, 0);  // もう鳴っていたら、その印を消す (次に待つとき、すぐに鳴らないように)
}

void CALLBACK on_play_clock(PTP_CALLBACK_INSTANCE, void* hwnd, PTP_WAIT, TP_WAIT_RESULT) {
    InvalidateRect(static_cast<HWND>(hwnd), nullptr, FALSE);
}

}  // namespace

//---------------------------------------------------------------------
//	再生
//---------------------------------------------------------------------
bool can_play() { return play_length(g.scene) > 0.0; }

Playback whole_playback() {
    const FrameSpan whole = play_whole(), span = play_span(whole);
    return start_play(span, span.start, edit_fps(), g.settings.play.once, span == whole && g.scene.settings.duration <= 0.0);
}

void start_playback() {
    g_prepared = {};
    begin_playing();
}

void start_prepared_playback(const std::optional<FrameSpan>& part) {
    g_prepared = {true, part, play_span(play_whole())};
    begin_playing();
}

bool playing_prepared() { return g.playing && g_prepared.on; }

void stop_playback(bool stay) {
    if (!g.playing) return;
    g.playing = false;
    const bool back = g.settings.play.return_to_start && !stay;
    g.time = back ? g.play_return : snap_time(g.time);
    g.request_shapes = true;  // 残したコマを出している間は、形を頼んでいない
    g.seek_pending = true;  // 止めた所へ本体のカーソルを合わせる
    g.view_dirty = true;
    request_frame();
}

void advance_playback() {
    cancel_play_clock();
    if (!g.playing) return;
    // 途中で範囲・長さ・止め方が変わったら、今のコマから続ける (範囲の外になったら、範囲の始めから)
    if (const Playback next = playback_from(frame_now());
        next.span != g.playback.span || next.fps != g.playback.fps || next.last != g.playback.last) {
        if (next.span.empty()) {
            stop_playback();
            return;
        }
        begin_playback(next);
    }
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - g.play_wall).count();
    const PlayPosition at = play_position(g.playback, elapsed);
    if (at.passed > g.play_passed) {
        ++g.play_shown;
        g.play_skipped += at.passed - g.play_passed - 1;
        g.play_passed = at.passed;
    }
    if (const double t = seconds_of(at.frame); t != g.time) {
        g.time = t;
        g.view_dirty = true;
    }
    if (at.ended) stop_playback();
}

// SetTimer は約 16 ms 刻みで、フレームを描くたびに数え直すので、60 fps のコマに間に合わない。次のコマの時刻は、細かく測れるタイマーで待つ
// (先読みで描いている間は、間を空けてすぐに次を描かせる)
void schedule_play_frame() {
    if ((!g.playing && !play_ahead_busy()) || !g.hwnd) return;
    if (!g_play_clock.wait) {
        g_play_clock.timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!g_play_clock.timer) g_play_clock.timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);  // Windows 10 の古い版
        if (g_play_clock.timer) g_play_clock.wait = CreateThreadpoolWait(on_play_clock, g.hwnd, nullptr);
        if (!g_play_clock.wait) return;  // kFrameTimer だけで進む
    }
    double left = 0.0;
    if (g.playing) {
        const double next = static_cast<double>(g.play_passed + 1) / g.playback.fps;
        left = next - std::chrono::duration<double>(std::chrono::steady_clock::now() - g.play_wall).count();
    }
    LARGE_INTEGER due;
    due.QuadPart = -std::llround(std::max(left, kPlayGap) * 1e7);  // 負 = 今から。100 ns 単位
    if (SetWaitableTimer(g_play_clock.timer, &due, 0, nullptr, nullptr, FALSE)) SetThreadpoolWait(g_play_clock.wait, g_play_clock.timer, nullptr);
}

void release_play_clock() {
    if (g_play_clock.wait) {
        SetThreadpoolWait(g_play_clock.wait, nullptr, nullptr);
        WaitForThreadpoolWaitCallbacks(g_play_clock.wait, TRUE);
        CloseThreadpoolWait(g_play_clock.wait);
    }
    if (g_play_clock.timer) CloseHandle(g_play_clock.timer);
    g_play_clock = {};
}

void draw_play_menu() {
    if (!ui::begin_item_menu("##play_menu")) return;
    PlaySettings& play = g.settings.play;
    if (menu_command(Command::PlayAhead, play.cache ? "範囲のコマを全部描いてから、実時間で再生します。重い場面を、なめらかに見たいときに" : "「先読み」がオフです (「エディタの設定」の「全般」)", play.cache)) {
        run_command(Command::PlayAhead);
    }
    ui::menu_separator();
    if (ui::command_check("繰り返す", !play.once, "終わりまで行くと、始めに戻って続けます")) play.once = false;
    if (ui::command_check("1回で止まる", play.once, "終わりまで行くと止まります。止まった所からもう一度再生すると、始めから")) play.once = true;
    ui::menu_separator();
    if (ui::command_check("止めたら始めた時間に戻る", play.return_to_start, "再生を始める前の時間に戻します。値を変えて止まったときは、その時間のまま")) {
        play.return_to_start = !play.return_to_start;
    }
    ui::end_menu();
}

//---------------------------------------------------------------------
//	再生範囲
//---------------------------------------------------------------------
void identify_play_object() {
    // ハンドルは、消したオブジェクトの物が使い回されることがあるので、起動ごとに固有の ID で覚える (SDK plugin2.h の get_object_id)
    struct Param {
        OBJECT_HANDLE object;
        std::int64_t id = 0;
    } p{g.object};
    if (EDIT_HANDLE* edit = state().edit; edit && edit->call_read_section_param) {
        edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
            auto& q = *static_cast<Param*>(param);
            if (es->get_object_id) q.id = es->get_object_id(q.object);
        });
    }
    g.play_object = p.id != 0 ? p.id : reinterpret_cast<std::int64_t>(g.object);
}

void set_range_edge(bool start) {
    const FrameSpan whole = play_whole();
    if (whole.empty()) {
        notify(L"「設定」の「長さ」が 0 秒で、キーも無いので、再生範囲を決められません");
        return;
    }
    const FrameSpan span = play_span(whole);
    const std::optional<FrameSpan> next = start ? start_at(span, whole, frame_now()) : end_at(span, whole, frame_now());
    if (!next) {
        notify(start ? L"今の時間は再生の長さの外なので、範囲の始めにできません" : L"範囲の終わりは、0 秒より後にしてください");
        return;
    }
    set_play_span(*next, whole);
    // 帯が見えない画面では、変わったことを文で出す
    if (g.arrange.view_wide || g.arrange.now().tab != BottomTab::Timeline) {
        notify_done(from_utf8(*next == whole ? "再生範囲: 全体" : "再生範囲: " + span_text(*next)));
    }
}

namespace {

// 選んだキーに合わせる範囲。合わせられなければ why に理由
std::optional<FrameSpan> selected_key_span(const FrameSpan& whole, const char*& why) {
    const Track* track = find_track(std::as_const(g.scene), g.key_target);
    if (!track || g.key_index < 0 || g.key_index >= static_cast<int>(track->keys.size())) {
        why = "タイムラインのキーを選んでください";
        return std::nullopt;
    }
    if (track->keys.size() < 2) {
        why = "キーが 1 つだけなので、範囲を決められません";
        return std::nullopt;
    }
    const std::optional<FrameSpan> span = frames_of_key(*track, g.key_index, whole, edit_fps());
    if (!span) why = "選んだキーは、再生の長さの外です";
    return span;
}

void draw_range_menu(const FrameSpan& span, const FrameSpan& whole) {
    if (!ui::begin_item_menu("##range_menu")) return;
    const std::vector<std::string> ids = picked_ids();
    const std::optional<FrameSpan> objects = frames_of_objects(g.eval, ids, whole, edit_fps());
    const char* objects_help = objects       ? "選んだ物の始めから終わりまでを再生します (2 つ以上なら、全部が入る範囲)"
                               : ids.empty() ? "オブジェクトを選んでください"
                                             : "選んだ物は、再生の長さの中では出ません";
    if (ui::command("選んだ物の出す範囲に合わせる", nullptr, objects_help, objects.has_value())) set_play_span(*objects, whole);
    const char* key_help = "選んだキーから次のキーまでを再生します (最後のキーなら、前のキーから)";
    const std::optional<FrameSpan> key = selected_key_span(whole, key_help);
    if (ui::command("選んだキーに合わせる", nullptr, key_help, key.has_value())) set_play_span(*key, whole);
    ui::menu_separator();
    const bool set = span != whole;
    if (ui::command("全体に戻す", nullptr, set ? "帯のダブルクリックと同じ" : "今、全体です", set)) set_play_span(whole, whole);
    ui::end_menu();
}

}  // namespace

void draw_play_range(const TimeArea& area, float top, float h) {
    enum class Part { None, Start, Body, End };
    static Part held = Part::None;
    static long long grab = 0;  // つかんだ所と、動かす端 (帯なら始め) の差 (フレーム)
    const FrameSpan whole = play_whole(), span = play_span(whole);
    const bool set = span != whole;
    ImGui::SetCursorScreenPos(ImVec2(area.left, top));
    ImGui::InvisibleButton("##play_range", ImVec2(std::max(area.right - area.left, 1.0f), h));
    const float inset = ui::px(ui::kPlayRangeInset), y0 = top + inset, y1 = top + h - inset, radius = ui::px(ui::kRadiusFrame);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (whole.empty()) {
        held = Part::None;
        dl->AddRectFilled(ImVec2(area.x0, y0), ImVec2(area.x0 + area.w, y1), ui::color::panel_dark, radius);
        ui::help(kNoLengthHelp);
        return;
    }
    const auto band_of = [&](const FrameSpan& s) { return range_band(area.x_of(seconds_of(s.start)), area.x_of(seconds_of(s.end)), ui::px(ui::kTimelineRangeHandle)); };
    const float mouse = ImGui::GetIO().MousePos.x;
    const long long mouse_frame = std::llround(area.t_of(mouse) * edit_fps());
    const RangeBand at = band_of(span);
    const float slack = ui::px(ui::space::xs);  // つまみの外側も、少しつかめる
    Part over = Part::None;
    if (ImGui::IsItemHovered()) {
        over = mouse < at.start0 - slack || mouse >= at.end1 + slack ? Part::None : mouse < at.start1 ? Part::Start : mouse < at.end0 ? Part::Body : Part::End;
    }
    if (ImGui::IsItemActivated()) {
        held = over;
        grab = mouse_frame - (over == Part::End ? span.end : span.start);
    }
    if (ImGui::IsItemHovered() && over != Part::None && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        held = Part::None;  // ボタンを離すまでに動いても、範囲を作り直さない
        set_play_span(whole, whole);
    }
    if (!ImGui::IsItemActive()) held = Part::None;
    FrameSpan now = span;
    if (held != Part::None && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
        const long long frame = mouse_frame - grab;
        now = held == Part::Start ? drag_start(span, whole, frame) : held == Part::End ? drag_end(span, whole, frame) : slide_span(span, whole, frame);
        if (now != span) set_play_span(now, whole);
    }
    const Part lit = held != Part::None ? held : over;
    if (lit == Part::Start || lit == Part::End || (held == Part::Body && set)) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);

    // 帯: 範囲を決めていればアクセント色、全体なら灰色
    const RangeBand b = band_of(now);
    const bool body = lit == Part::Body && set;
    dl->AddRectFilled(ImVec2(b.start0, y0), ImVec2(b.end1, y1),
                      ImGui::GetColorU32(!set ? ui::color::raised : !body ? ui::color::accent_bg : held == Part::Body ? ui::color::accent_bg_active : ui::color::accent_bg_hover), radius);
    const auto handle = [&](Part part, float x0, float x1, ImDrawFlags corners) {
        const bool hot = lit == part;
        const ImU32 col = set || held == part ? (held == part ? ui::color::accent_active : hot ? ui::color::accent_hover : ui::color::accent)
                                              : (hot ? ui::color::text_weak : ui::color::mark_line);
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), ImGui::GetColorU32(col), radius, corners);
    };
    handle(Part::Start, b.start0, b.start1, ImDrawFlags_RoundCornersLeft);
    handle(Part::End, b.end0, b.end1, ImDrawFlags_RoundCornersRight);

    if (held != Part::None && (set || held != Part::Body)) {
        ImGui::SetTooltip("%s", span_text(now).c_str());
    } else {
        std::string text;
        if (over == Part::Start) {
            text = "再生範囲の始め " + seconds_text(span.start) + with_keys(" (ドラッグで変える<・{range_start} で今の時間に>)");
        } else if (over == Part::End) {
            text = "再生範囲の終わり " + seconds_text(span.end) + "。この手前のコマまで" + with_keys(" (ドラッグで変える<・{range_end} で今の時間に>)");
        } else if (set) {
            text = "再生範囲 " + span_text(span) + "\nドラッグで動かす・ダブルクリックで全体に戻す・右クリックで選んだ物やキーに合わせる";
        } else {
            text = "再生範囲 全体\n端をドラッグすると、その間だけを再生します。右クリックで選んだ物やキーに合わせる";
        }
        ui::help(text.c_str());
    }
    draw_range_menu(span, whole);
}

void shade_outside_range(ImDrawList* dl, const TimeArea& area, float y0, float y1) {
    const FrameSpan whole = play_whole(), span = play_span(whole);
    if (span == whole) return;
    dl->AddRectFilled(ImVec2(area.left, y0), ImVec2(area.x_of(seconds_of(span.start)), y1), ui::color::timeline_outside);
    dl->AddRectFilled(ImVec2(area.x_of(seconds_of(span.end)), y0), ImVec2(area.right, y1), ui::color::timeline_outside);
}

}  // namespace scene3d::plugin::editor
