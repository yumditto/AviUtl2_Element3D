// エディタの再生の前に、範囲のコマを描いておく: 「範囲を先読みして再生」と、手を止めている間の先読み (M2-78。docs/m3-operation.md の「PR 5」)
//
// 何を・どの順に描くか、メモリに入るかは core の AheadPlan (play_ahead.hpp)。残す所と鍵は editor_play_cache.cpp。ここは、
// 画面を 1 回出すたびに数枚だけ描く (advance_play_ahead) ので、描いている間も操作できる。
// 視点とは別のテクスチャに描き、形も別の ShapeWorker に頼む。今の時間・視点に出ている絵は変わらない。
// タイムラインの青い線 (描かずに出せるコマ) と、視点の下の箱 (進み具合・大きさの選択) もここ
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <tuple>

#include "common.hpp"
#include "height_images.hpp"
#include "perf_panel.hpp"

namespace scene3d::plugin::editor {

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kBudgetMs = 12.0;  // 画面を 1 回出すたびに、描くのに使う時間 (1 枚は必ず描く)
// 続けて GPU に頼む枚数: 画面を出す間隔が延びたら減らし、余裕があれば増やす (1 枚が重い場面で、画面が固まらないように)
constexpr int kMostAtOnce = 4;
constexpr double kSlowMs = 40.0, kQuickMs = 25.0;
constexpr auto kRetry = std::chrono::milliseconds(100);  // シェーダの用意を待って、描き直すまで
constexpr double kIdleSeconds = 3.0;   // 手を止めたとみなすまで
constexpr UINT kIdleCheckMs = 500;

struct Run {
    bool quiet = false;  // 手を止めている間の先読み (聞かない・何も出さない・終わっても再生しない)
    Playback playback;   // この再生で出すコマを描く
    long long total = 0;
    AheadPlan plan{AheadPlan::Setup{}};
    AheadPace pace;
    PictureKey source;
    std::uint64_t host_version = 0, look_version = 0;
    int cache_mb = 0;  // メモリの上限の設定 (変えたら、入るかを調べ直す)
    bool asking = false;
    int at_once = 1;
    Clock::time_point last{}, retry_at{};
    const char* resting = nullptr;  // 描けずに待っている理由
    Clock::time_point drew{};       // 最後に進んだ時刻
};
std::optional<Run> g_run;

struct {
    ComPtr<ID3D11Texture2D> picture;  // 描く先
    int width = 0, height = 0;
    std::unique_ptr<ShapeWorker> worker;  // 視点の形 (g.worker) を、別の時間の形に替えないため
    std::optional<PictureKey> shapes;     // それに最後に頼んだ形の鍵
} g_draw;

// 手を止めている間の先読みが、終わりまで済んだもの (同じ物を繰り返さない)
struct Finished {
    PictureKey source;
    FrameSpan span;
    int cache_mb = 0;
    bool operator==(const Finished&) const = default;
};
std::optional<Finished> g_finished;
bool g_idle_timer = false;

bool locked() { return g.edit_state != EDIT_HANDLE::EDIT_STATE_EDIT; }
double seconds(Clock::time_point t) { return std::chrono::duration<double>(t.time_since_epoch()).count(); }

// 最後のコマも入れた範囲 (「最後のキーまで」を 1 回だけ再生するときは、終わりのコマも出す)
FrameSpan covered(const Playback& p) { return {p.span.start, std::max(p.span.end, p.last.value_or(p.span.end - 1) + 1)}; }

void plan_run(Run& run) {
    run.playback = whole_playback();
    const FrameSpan span = covered(run.playback);
    const long long now = std::llround(g.time * edit_fps());
    AheadPlan::Setup s;
    const long long from = run.quiet && span.contains(now) ? now : span.start;
    for (long long f = from; f < span.end; ++f) s.frames.push_back(f);
    for (long long f = span.start; f < from; ++f) s.frames.push_back(f);
    s.raw_bytes = play_raw_bytes();
    s.quiet = run.quiet;
    s.size = play_size();
    run.total = span.count();
    run.plan = AheadPlan(std::move(s));
    run.pace.reset();
    run.asking = false;
    run.source = play_source();
    run.host_version = g.host_time_version;
    run.look_version = g.look_version;
    run.cache_mb = g.settings.play.cache_mb;
    // いっぱいになったら、範囲の終わりの方から捨てる
    play_cache().set_position(span, run.quiet ? from : span.start - 1);
}

void start_run(bool quiet) {
    refresh_play_source();
    if (!quiet) clear_notice(Notice::PlayAhead);
    g_run.emplace();
    g_run->quiet = quiet;
    g_run->drew = Clock::now();
    plan_run(*g_run);
    request_frame();
}

ShapeWorker& ahead_worker() {
    if (!g_draw.worker) g_draw.worker = std::make_unique<ShapeWorker>(*g.glyphs, &state().shapes, nullptr, &height_images());
    return *g_draw.worker;
}

bool ensure_picture(int width, int height) {
    if (g_draw.picture && g_draw.width == width && g_draw.height == height) return true;
    g_draw.picture = make_view_texture(width, height);
    g_draw.width = width;
    g_draw.height = height;
    return g_draw.picture != nullptr;
}

enum class Drawn { Kept, Later, Failed };
Drawn give_up(const Run& run, const std::wstring& reason) {
    if (!run.quiet) notify(reason, Notice::PlayAhead);
    return Drawn::Failed;
}

// frame を描いて、残し始める。left_ms: 形が出来るのを待ってよい時間
Drawn draw_frame(Run& run, long long frame, PictureSize size, double left_ms) {
    const PictureKey* key = play_keys().find(frame);
    if (!key) return Drawn::Later;
    const Scene shown = shown_at(static_cast<double>(frame) / edit_fps());
    ShapeWorker& worker = ahead_worker();
    if (const PictureKey shapes = shape_key(shown, play_outside()); g_draw.shapes != shapes) {
        worker.request(shown, false, project_file());
        g_draw.shapes = shapes;
    }
    if (!worker.wait_idle(std::chrono::milliseconds(std::max(static_cast<int>(left_ms), 1)))) {
        run.resting = "形を作っています";
        return Drawn::Later;
    }
    const Camera camera = view_cam_in(shown);
    ViewRender r = view_render(shown, camera, true, size);
    r.in.shape_of = [&worker](const Object& o) { return worker.shape(o.id); };
    if (!ensure_picture(r.width, r.height)) return give_up(run, L"描く先を作れないので、先読みをやめました (GPU のメモリ不足など)");
    save_view_depth();
    SceneRenderReport report;
    if (!g.renderer.render(g_draw.picture.Get(), r.in, report)) return give_up(run, L"描画に失敗したので、先読みをやめました: " + report.render.error);
    switch (picture_state(report)) {
        case PictureState::Whole: break;
        case PictureState::Making:
            run.resting = "シェーダを用意しています";
            run.retry_at = Clock::now() + kRetry;
            return Drawn::Later;
        case PictureState::Broken: return give_up(run, L"読めない画像などがあるので、先読みできません");
    }
    if (!capture_play_picture(g_draw.picture.Get(), camera, frame, sized_key(*key, size))) {
        run.retry_at = Clock::now() + kRetry;
        return Drawn::Later;
    }
    count_ahead_picture();
    return Drawn::Kept;
}

std::string seconds_text(long long frames) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f 秒", std::floor(static_cast<double>(frames) / edit_fps() * 10.0 + 1e-6) / 10.0);
    return buf;
}

std::string size_text(std::size_t bytes) {
    const double mb = static_cast<double>(bytes) / 1048576.0;
    char buf[32];
    if (mb < 1000.0) std::snprintf(buf, sizeof(buf), "%.0f MB", mb);
    else std::snprintf(buf, sizeof(buf), "%.3g GB", mb / 1024.0);
    return buf;
}

// 描き終わった
void finish_run() {
    const Run run = std::move(*g_run);
    const AheadPlan::Result r = run.plan.result(play_keys(), play_cache());
    leave_play_ahead();
    if (run.quiet) {
        g_finished = Finished{run.source, covered(run.playback), g.settings.play.cache_mb};
        return;
    }
    if (r.frames == 0) {
        notify(L"メモリが足りないので、先読みできませんでした", Notice::PlayAhead);
        return;
    }
    set_play_size(r.size);
    const bool all = r.frames >= run.total;
    start_prepared_playback(all ? std::nullopt : std::optional(FrameSpan{run.playback.span.start, std::min(run.playback.span.start + r.frames, run.playback.span.end)}));
    if (!all) notify_done(from_utf8("メモリに入った、始めの " + seconds_text(r.frames) + "だけを再生します"), Notice::PlayAhead);
}

// 続けられるか。続けられなければ、理由を知らせてやめる。休むだけでも false
bool may_draw(Run& run) {
    if (!g.has_doc || !g.settings.play.cache || !can_play()) {
        leave_play_ahead();
        return false;
    }
    if (locked()) {
        if (run.quiet) leave_play_ahead();
        return false;
    }
    if (perf_busy()) {
        if (run.quiet) leave_play_ahead();
        return false;
    }
    if (ImGui::IsAnyItemActive() || g.wheel_pending || g.view_turn) return false;  // 操作の途中 (離すまで待つ)
    if (play_source() != run.source) {
        // 本体が描き直した値 (コントロール・ダイアログの文字) が届いただけなら、その値で続ける
        const bool host = g.host_time_version != run.host_version || g.look_version != run.look_version;
        if (run.quiet || !host) {
            const bool quiet = run.quiet;
            leave_play_ahead();
            if (!quiet) notify(L"値か視点が変わったので、先読みをやめました (描いたコマは、そのまま使います)", Notice::PlayAhead);
            return false;
        }
        plan_run(run);
    }
    const bool resized = g.settings.play.cache_mb != run.cache_mb;
    if (resized) refresh_play_source();  // 新しい上限にする
    if (const Playback now = whole_playback(); resized || now.span != run.playback.span || now.fps != run.playback.fps || now.last != run.playback.last) plan_run(run);
    return true;
}

double idle_seconds() {
    LASTINPUTINFO last{};
    last.cbSize = sizeof(last);
    if (!GetLastInputInfo(&last)) return 0.0;
    return static_cast<double>(GetTickCount() - last.dwTime) / 1000.0;
}

bool our_window_in_front() {
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process == GetCurrentProcessId();
}

}  // namespace

//---------------------------------------------------------------------
//	始める・やめる
//---------------------------------------------------------------------
void toggle_play_ahead() {
    if (g_run && !g_run->quiet) {
        escape_play_ahead();
        return;
    }
    if (playing_prepared()) {
        stop_playback();
        return;
    }
    if (!g.settings.play.cache) {
        notify(L"「先読み」がオフです (「エディタの設定」の「全般」でオンにできます)", Notice::PlayAhead);
        return;
    }
    if (!can_play()) {
        notify(L"「設定」の「長さ」が 0 秒で、キーも無いので再生できません", Notice::PlayAhead);
        return;
    }
    stop_playback(true);
    start_run(false);
}

bool escape_play_ahead() {
    if (!g_run || g_run->quiet) return false;
    leave_play_ahead();
    notify_done(L"先読みをやめました (描いたコマは残っています)", Notice::PlayAhead);
    return true;
}

void leave_play_ahead() {
    if (!g_run) return;
    g_run.reset();
    g_draw.picture.Reset();
    if (g_draw.worker && g_draw.shapes) g_draw.worker->request(Scene{}, false);  // 形を放す
    g_draw.shapes.reset();
    request_frame();
}

void throw_play_pictures() {
    const PictureKey source = play_source();
    clear_play_cache();
    // 捨てたすぐ後に、手を止めている間の先読みでまた埋めない (値か範囲が変わったら始める)
    if (can_play()) g_finished = Finished{source, covered(whole_playback()), g.settings.play.cache_mb};
}

void release_play_ahead() {
    g_run.reset();
    g_draw.worker.reset();
    g_draw.picture.Reset();
    g_draw.shapes.reset();
}

//---------------------------------------------------------------------
//	画面を出すたびに
//---------------------------------------------------------------------
// 答え・本体・計測を待つ間は、画面を描き続けない (待ちが終わったときは、それぞれが描かせる)
bool play_ahead_busy() { return g_run && !g_run->asking && !locked() && !perf_busy(); }

void advance_play_ahead() {
    if (!g_run) return;
    Run& run = *g_run;
    run.resting = nullptr;
    if (run.quiet && idle_seconds() < kIdleSeconds) {
        leave_play_ahead();
        return;
    }
    if (!may_draw(run)) {
        if (g_run) {
            g_run->pace.reset();
            g_run->last = {};
        }
        return;
    }
    const Clock::time_point start = Clock::now();
    const auto spent = [&] { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); };
    if (run.last != Clock::time_point{}) {
        const double ms = std::chrono::duration<double, std::milli>(start - run.last).count();
        if (ms > kSlowMs) run.at_once = 1;
        else if (ms < kQuickMs) run.at_once = std::min(run.at_once + 1, kMostAtOnce);
    }
    run.last = start;
    if (start < run.retry_at) return;
    take_play_pictures();
    bool drew = false;
    do {
        const AheadPlan::Next next = run.plan.next(play_keys(), play_cache(), play_keeper().pending());
        // 箱を選択に替える (ここは画面を出した後なので、もう 1 回描かないと、触るまで替わらない)
        if (next.step == AheadPlan::Step::Ask && !run.asking) request_frame();
        run.asking = next.step == AheadPlan::Step::Ask;
        if (next.step == AheadPlan::Step::Done) {
            finish_run();
            return;
        }
        if (next.step == AheadPlan::Step::Key) {
            play_keys().set(next.frame, play_frame_key(next.frame));
            continue;
        }
        if (next.step != AheadPlan::Step::Draw) break;
        if (!play_files_settled()) {
            run.resting = "画像などのファイルを確かめています";
            break;
        }
        if (play_keeper().reading() >= run.at_once || play_keeper().room() == 0) break;
        const Drawn drawn = draw_frame(run, next.frame, next.size, kBudgetMs - spent());
        if (drawn == Drawn::Failed) {
            if (run.quiet) g_finished = Finished{run.source, covered(run.playback), g.settings.play.cache_mb};
            leave_play_ahead();
            return;
        }
        if (drawn == Drawn::Later) break;
        run.plan.drawn(play_keys());
        run.drew = Clock::now();
        run.pace.add(seconds(run.drew), run.plan.progress(0).pictures);
        drew = true;
    } while (spent() < kBudgetMs);
    if (drew) g.context->Flush();  // すぐに GPU に描かせる
}

//---------------------------------------------------------------------
//	手を止めている間の先読み
//---------------------------------------------------------------------
void update_idle_timer() {
    const bool want = g.has_doc && g.settings.play.cache && g.settings.play.cache_idle;
    if (want == g_idle_timer) return;
    g_idle_timer = want;
    if (want) SetTimer(g.hwnd, kAheadTimer, kIdleCheckMs, nullptr);
    else KillTimer(g.hwnd, kAheadTimer);
}

void check_idle_ahead() {
    if (g_run || !g.has_doc || !g.imgui_ready || !g.settings.play.cache || !g.settings.play.cache_idle || g.playing || locked() || !can_play()) return;
    if (idle_seconds() < kIdleSeconds || !IsWindowVisible(g.hwnd) || !our_window_in_front() || perf_busy()) return;
    // 用意の途中は、終わってから
    if (g.view_dirty || g.interacting || g.wheel_pending || g.view_turn || g.scrubbing || g.seek_pending || g.request_shapes || !g.deferred.empty() ||
        g.pending_commit || !g.worker || !g.worker->idle() || g.crystal_pending || g.reflection_pending || g.fog_pending || g.volume_pending || g.motes_pending) {
        return;
    }
    refresh_play_source();
    if (g_finished == Finished{play_source(), covered(whole_playback()), g.settings.play.cache_mb}) return;
    start_run(true);
}

//---------------------------------------------------------------------
//	画面
//---------------------------------------------------------------------
namespace {

const std::vector<KeptRun>& runs_now() {
    static std::vector<KeptRun> runs;
    static std::optional<std::tuple<unsigned, unsigned, PictureSize>> made;
    if (const std::tuple now{play_keys().version(), play_cache().version(), play_size()}; made != now) {
        runs = kept_runs(play_keys(), play_cache(), play_size());
        made = now;
    }
    return runs;
}

struct Box {
    std::string right, text;
    ui::TaskBox look;
};

Box progress_box(const Run& run) {
    Box b;
    const AheadPlan::Progress p = run.plan.progress(play_keeper().pending());
    b.look.title = "範囲を先読みしています";
    b.look.progress = p.total > 0 ? static_cast<float>(p.done) / static_cast<float>(p.total) : 0.0f;
    // 1 コマごとに少し待つだけなら、文を出したり消したりしない
    if (locked()) {
        b.text = "本体が再生・出力中なので、休んでいます";
    } else if (perf_busy()) {
        b.text = "計測が終わるのを待っています";
    } else if (run.resting && std::chrono::duration<float>(Clock::now() - run.drew).count() >= ui::kBusySeconds) {
        b.text = run.resting;
    } else if (!p.drawing) {
        b.text = "メモリに入るかを調べています";
    } else {
        b.text = std::to_string(p.done) + " / " + std::to_string(p.total) + " フレーム・" + size_text(play_cache().stats().bytes);
        if (const std::optional<double> left = run.pace.seconds_left(p.left)) b.right = "残り " + about_time(*left);
    }
    static const ui::TaskButton kStop[] = {{"中止", "先読みをやめます (Esc でも)。描いたコマは残ります"}};
    b.look.buttons = kStop;
    b.look.button_count = 1;
    return b;
}

Box question_box(const Run& run) {
    Box b;
    const AheadPlan::Question& q = run.plan.question();
    b.look.title = "範囲の全部は、メモリに入りません";
    const std::size_t limit = play_cache().limit();
    const bool short_of = limit < (static_cast<std::size_t>(g.settings.play.cache_mb) << 20);
    b.text = "今の大きさで入るのは、約 " + seconds_text(q.full) + "分です (範囲は " + seconds_text(q.all) + ")。縦横を半分にすると、" +
             (q.half >= q.all ? std::string("全部入ります。") : "約 " + seconds_text(q.half) + "分入ります。") + "\n" +
             (short_of ? "パソコンのメモリの空きが少ないので、使えるのは " + size_text(limit) + " です。"
                       : "メモリの上限は " + size_text(limit) + " です (「エディタの設定」の「全般」で変えられます)。");
    static ui::TaskButton buttons[3];
    buttons[0] = {"縦横を半分にする", "先読みの再生だけ、絵が少しぼやけます (止めると、元の大きさで描き直します)", q.half > q.full};
    buttons[1] = {"入る所まで", "今の大きさのまま、範囲の始めから入る所までを先に描いて、そこだけを再生します", q.full > 0};
    buttons[2] = {"やめる", "先読みをやめます (Esc でも)"};
    b.look.buttons = buttons;
    b.look.button_count = 3;
    b.look.ask = true;
    return b;
}

}  // namespace

std::optional<float> draw_play_ahead_box(ImVec2 mn, ImVec2 mx, const std::function<float(float x, ImVec2 size)>& bottom_of) {
    if (!g_run || g_run->quiet) return std::nullopt;
    Box b = g_run->asking ? question_box(*g_run) : progress_box(*g_run);
    b.look.right = b.right.c_str();
    b.look.text = b.text.c_str();
    const float width = std::floor(std::min(ui::px(ui::kTaskBoxWidth), mx.x - mn.x - ui::px(ui::space::s) * 2.0f));
    const ImVec2 size = ui::task_box_size(b.look, width);
    const float x = std::floor((mn.x + mx.x - width) * 0.5f), y = std::floor(std::max(bottom_of(x, size) - size.y, mn.y));
    const int pressed = ui::task_box("##play_ahead", b.look, ImVec2(x, y), size);
    if (g_run->asking && (pressed == 0 || pressed == 1)) {
        if (pressed == 0) g_run->plan.choose_half();
        else g_run->plan.choose_part();
        g_run->asking = false;
        request_frame();
    } else if (pressed >= 0) {
        escape_play_ahead();
    }
    return y;
}

void draw_kept_frames(const TimeArea& area, float top, float h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const double fps = edit_fps();
    const float line = std::max(std::floor(ui::px(ui::kKeptLine)), 1.0f), y = std::floor(top + (h - line) * 0.5f);
    const FrameSpan span = can_play() ? covered(whole_playback()) : FrameSpan{};
    long long in_range = 0;
    for (const KeptRun& run : runs_now()) {
        in_range += std::max(std::min(run.frames.end, span.end) - std::max(run.frames.start, span.start), 0LL);
        const float x0 = std::max(area.x_of(static_cast<double>(run.frames.start) / fps), area.left);
        const float x1 = std::min(area.x_of(static_cast<double>(run.frames.end) / fps), area.x0 + area.w);
        if (x1 <= x0) continue;
        dl->AddRectFilled(ImVec2(x0, y), ImVec2(std::max(x1, x0 + 1.0f), y + line), run.size == PictureSize::Half ? ui::color::kept_half : ui::color::accent);
    }
    ImGui::SetCursorScreenPos(ImVec2(area.left, top));
    ImGui::Dummy(ImVec2(std::max(area.right - area.left, 1.0f), h));
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) return;
    std::string text;
    if (!g.settings.play.cache) {
        text = "「先読み」がオフなので、描いたコマは残していません (「エディタの設定」の「全般」)";
    } else {
        text = "青い線: 描いてあるコマ。描かずに出せるので、実時間で再生できます (薄い青は、縦横半分の大きさ)\n再生範囲の " + std::to_string(span.count()) + " フレームのうち " +
               std::to_string(in_range) + " フレーム・" + size_text(play_cache().stats().bytes) + with_keys("<\n{play_ahead} で、残りを先に描いてから再生します>");
    }
    ui::help(text.c_str());
}

}  // namespace scene3d::plugin::editor
