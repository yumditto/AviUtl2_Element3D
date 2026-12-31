// エディタの再生の先読み: 再生で描いたコマをメモリに残し、次の周は描かずに出す (M2-76。docs/m3-operation.md の「PR 4」)
//
// どの絵を残すか・捨てるかは core の PlayCache、同じ絵かどうかの鍵は picture_key、GPU との間は PictureKeeper。ここは、
// エディタの値から鍵を作る・残してよい絵かを決める・メモリの上限を見る、をつなぐ。
// 残すのは視点の絵 (view_tex) だけ。プレビューの背景・グリッド・枠・ギズモは、残した絵の上下にも毎回描く
#include "editor_internal.hpp"

#include <algorithm>
#include <mutex>

#include "common.hpp"
#include "editor.hpp"
#include "picture_keeper.hpp"
#include "scene3d/picture_key.hpp"

namespace scene3d::plugin::editor {

namespace {

using Clock = std::chrono::steady_clock;

// 外のファイルを見直す間隔。変わったと分かってから kSettled の間は残さない: 質感の画像の作り置き (texture_cache.cpp) も 1 秒ごとに
// 見直すので、こちらが先に気付くと、新しい鍵で前の画像の絵を残してしまう
constexpr auto kOutsideInterval = std::chrono::seconds(1);
constexpr auto kSettled = std::chrono::milliseconds(1500);
// 形のキーで変わった形を、描く前に待つ長さ。越えたら前の形で描き、そのコマは残さない。
// 続けて間に合わないとき (とても重い形) は短く待つ。いつも長く待つと、正しい形も出ないまま遅くなる
constexpr std::chrono::milliseconds kShapeWait{200}, kShapeWaitLate{40};
constexpr auto kLimitInterval = std::chrono::seconds(1);

struct Current {
    long long frame = 0;
    PictureKey key;
    bool usable = false;  // 鍵を作れた (再生中で、先読みを使う)
};

PlayCache g_cache;
PictureKeeper g_keeper;
Current g_current;
bool g_active = false;  // 何か残している・途中の物がある
Clock::time_point g_limit_at{};

// シーンの外の物 (画像・モデルのファイル、フォント)
struct Outside {
    std::vector<AssetPath> assets;
    std::string project;
    std::size_t fonts = 0;
    bool any_file = false;
    PictureKey key;
    Clock::time_point checked{}, since{};
    bool settled(Clock::time_point now) const { return !any_file || now - since >= kSettled; }
} g_outside;
bool g_outside_settled = false;

bool g_shapes_late = false;          // 前に待ったとき、間に合わなかった
std::optional<PictureKey> g_shapes;  // 最後に頼んだ形の鍵。空なら、ほかの所が頼んだ (何を頼んだか分からない)

// 本体の「ログ出力」に出す数 (メディアオブジェクトのスレッドが読む)
std::mutex g_note_mutex;
PlayCacheStats g_note;

void publish() {
    const std::lock_guard lock(g_note_mutex);
    g_note = g_cache.stats();
}

void refresh_outside(Clock::time_point now) {
    Outside& o = g_outside;
    std::vector<AssetPath> assets = scene_assets(g.shown);
    const std::string project = project_file();
    const std::size_t fonts = g.glyphs ? g.glyphs->font_count() : 0;
    if (assets != o.assets || project != o.project || fonts != o.fonts || o.checked == Clock::time_point{} || now - o.checked >= kOutsideInterval) {
        std::vector<OutsideFile> files;
        for (const AssetPath& a : assets) {
            OutsideFile f;
            for (const std::string& path : asset_candidates(a, project)) {
                unsigned long long time = 0, size = 0;
                if (!file_stamp(from_utf8(path), time, size)) continue;
                f = {path, true, time, size};
                break;
            }
            files.push_back(std::move(f));
        }
        const PictureKey key = outside_key(files, project, fonts);
        if (o.checked == Clock::time_point{} || !(key == o.key)) o.since = now;
        o.any_file = !files.empty();
        o.assets = std::move(assets);
        o.project = project;
        o.fonts = fonts;
        o.key = key;
        o.checked = now;
    }
    // 落ち着いたら、形をもう一度頼む (高さの画像で彫る形も、1 秒ごとにしかファイルを見直さない)
    const bool settled = o.settled(now);
    if (settled && !g_outside_settled) g_shapes.reset();
    g_outside_settled = settled;
}

void refresh_limit(Clock::time_point now) {
    if (g_limit_at != Clock::time_point{} && now - g_limit_at < kLimitInterval) return;
    g_limit_at = now;
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    if (!GlobalMemoryStatusEx(&m)) m.ullAvailPhys = m.ullTotalPhys = 0;
    g_cache.set_limit(play_cache_limit(static_cast<std::size_t>(g.settings.play.cache_mb) << 20, g_cache.stats().bytes, m.ullAvailPhys, m.ullTotalPhys));
}

}  // namespace

bool begin_play_picture(const SceneRenderInput& in, bool play_only) {
    g_current.usable = false;
    if (!g.settings.play.cache) return false;
    const auto now = Clock::now();
    refresh_outside(now);
    if (!play_only) return false;
    PictureInput p;
    p.scene = in.scene;
    p.camera = in.camera;
    p.width = g.view_w;
    p.height = g.view_h;
    p.frame = {in.frame.x, in.frame.y, in.frame.width, in.frame.height};
    p.framed = in.frame.own_glow;
    p.uv_checker = in.uv_checker;
    p.moving = in.moving;
    p.with_depth = g.settings.view.grid && view_grid_gpu::ready();
    p.quality = in.quality;
    p.outside = g_outside.key;
    g_current = {std::llround(g.time * edit_fps()), picture_key(p), true};
    g_active = true;
    refresh_limit(now);
    g_cache.set_position(g.playback.span, g_current.frame);
    const std::shared_ptr<const KeptPicture> kept = g_cache.find(g_current.frame, g_current.key);
    if (!kept || !g_keeper.show(g.context.Get(), *kept, g.view_tex.Get())) return false;
    publish();
    return true;
}

void follow_play_shapes(bool wait) {
    if (!g.worker) return;
    const PictureKey key = shape_key(g.shown, g.settings.play.cache ? g_outside.key : PictureKey{});
    if (g_shapes != key) {
        g.worker->request(g.shown, g.interacting, project_file());
        g_shapes = key;
    }
    // 先読みを使わないときは、待たない (画面を描く重さは前と同じ。形は出来たときに変わる)
    if (wait && g.settings.play.cache) g_shapes_late = !g.worker->wait_idle(g_shapes_late ? kShapeWaitLate : kShapeWait);
}

void forget_play_shapes() { g_shapes.reset(); }

void keep_play_picture(const SceneRenderReport& report, bool drawn, bool shapes_ready) {
    g_keeper.drawn();
    if (!g_current.usable || !drawn || !shapes_ready || !g_outside.settled(Clock::now())) return;
    // 用意の途中・読めない物がある絵は残さない (鍵が同じでも、次に描くと変わる)
    const text3d::win::RenderReport& r = report.render;
    if (r.crystal_pending || r.reflection_pending || r.fog_pending || r.volume_pending || r.motes_pending) return;
    if (!report.env_error.empty() || !report.light_error.empty() || !report.texture_errors.empty() || !r.crystal_error.empty() ||
        !r.reflection_error.empty() || !r.caustic_error.empty() || !r.fog_error.empty() || !r.volume_error.empty() || !r.motes_error.empty()) {
        return;
    }
    if (!g_cache.wants(g_current.frame)) return;
    std::optional<PictureKeeper::Depth> depth;
    if (g.settings.view.grid && view_grid_gpu::ready()) {
        const FrameCamera camera = view_camera(ImVec2(static_cast<float>(g.view_frame.canvas.width), static_cast<float>(g.view_frame.canvas.height)));
        depth = {g.renderer.depth_view(), camera.near_z, camera.far_z};
    }
    g_keeper.capture(g.context.Get(), g.view_tex.Get(), depth, g_current.frame, g_current.key);
}

bool play_shapes_ready() { return g.worker && g.worker->idle() && g_shapes.has_value() && *g_shapes == shape_key(g.shown, g_outside.key); }

void update_play_cache() {
    if (!g_active) return;
    if (!g.settings.play.cache) {
        clear_play_cache();
        return;
    }
    bool changed = false;
    while (std::optional<PictureKeeper::Kept> k = g_keeper.take(g.context.Get())) {
        g_cache.keep(k->frame, k->key, std::move(k->picture));
        changed = true;
    }
    if (g_cache.stats().bytes > 0) refresh_limit(Clock::now());
    if (changed) publish();
}

void clear_play_cache() {
    if (!g_active) return;
    g_keeper.release();
    g_cache.clear();
    g_current = {};
    g_active = false;
    g.view_dirty = true;
    publish();
}

view_grid_gpu::GridDepth shown_depth() {
    if (g_keeper.showing()) return g_keeper.grid_depth();
    return {g.renderer.depth_view(), false};
}

PlayCacheStats play_cache_stats() { return g_cache.stats(); }

}  // namespace scene3d::plugin::editor

namespace scene3d::plugin {

std::wstring play_cache_note() {
    PlayCacheStats s;
    {
        const std::lock_guard lock(editor::g_note_mutex);
        s = editor::g_note;
    }
    if (s.kept == 0) return {};
    return format(L" 先読み=残した %lld・使った %lld・捨てた %lld (今 %zu 枚 %.0f MB)", s.kept, s.used, s.dropped, s.pictures,
                  static_cast<double>(s.bytes) / (1024.0 * 1024.0));
}

}  // namespace scene3d::plugin
