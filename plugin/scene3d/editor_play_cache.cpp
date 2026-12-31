// エディタの再生の先読み: 再生で描いたコマをメモリに残し、次の周は描かずに出す (M2-76。docs/m3-operation.md の「PR 4」)
//
// どの絵を残すか・捨てるかは core の PlayCache、同じ絵かどうかの鍵は picture_key、GPU との間は PictureKeeper。ここは、
// エディタの値から鍵を作る・残してよい絵かを決める・メモリの上限を見る、をつなぐ。再生の前に描いておくのは editor_play_ahead.cpp (M2-78)。
// 残すのは視点の絵 (view_tex) だけ。プレビューの背景・グリッド・枠・ギズモは、残した絵の上下にも毎回描く
#include "editor_internal.hpp"

#include <algorithm>
#include <mutex>

#include "common.hpp"
#include "editor.hpp"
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
constexpr double kRecheckMs = 2.0;  // 値が変わった後、コマの鍵を作り直すのに 1 フレームで使う時間

struct Current {
    long long frame = 0;
    PictureKey key;
    bool usable = false;  // 鍵を作れた (再生中で、先読みを使う)
};

PlayCache g_cache;
PictureKeeper g_keeper;
FrameKeys g_keys;                           // 見たことのあるコマの、今の値での鍵 (青い線になる)
PictureKey g_source;                        // その値の元 (source_key)
PictureSize g_size = PictureSize::Full;     // 先に描いた大きさ。半分なら、再生でも半分の絵から探す
Current g_current;
bool g_active = false;  // 何か残している・途中の物がある
Clock::time_point g_limit_at{};
int g_limit_mb = 0;  // そのときの設定の値 (変えたら、すぐに決め直す)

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

// 視点の絵の深度の写し: 先に描くと、同じ深度に描いて消してしまうので、その前に写しておく (グリッドを物で隠すため)
struct {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> srv;
    text3d::win::DepthView view;
    bool lost = false;  // 写さずに消した (グリッドを出していなかった)
} g_view_depth;

// 本体の「ログ出力」に出す数 (メディアオブジェクトのスレッドが読む)
std::mutex g_note_mutex;
PlayCacheStats g_note;
long long g_ahead = 0, g_note_ahead = 0;  // 残したうち、再生の前に描いた数

void publish() {
    const std::lock_guard lock(g_note_mutex);
    g_note = g_cache.stats();
    g_note_ahead = g_ahead;
}

bool with_depth() { return g.settings.view.grid && view_grid_gpu::ready(); }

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
    if (g_limit_at != Clock::time_point{} && now - g_limit_at < kLimitInterval && g_limit_mb == g.settings.play.cache_mb) return;
    g_limit_at = now;
    g_limit_mb = g.settings.play.cache_mb;
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    if (!GlobalMemoryStatusEx(&m)) m.ullAvailPhys = m.ullTotalPhys = 0;
    g_cache.set_limit(play_cache_limit(static_cast<std::size_t>(g.settings.play.cache_mb) << 20, g_cache.stats().bytes, m.ullAvailPhys, m.ullTotalPhys));
}

}  // namespace

void refresh_play_source() {
    g_active = true;
    const auto now = Clock::now();
    refresh_outside(now);
    refresh_limit(now);
    PictureSource s;
    s.scene = &g.scene;
    if (g.has_look) {
        s.look = &g.look;
        s.text_pivot = g.text_pivot_host;
        // look_at_editor_time が決め直す条件と同じ
        if (const ObjectTime& h = g.host_time; g.has_host_time && h.object_total > 0.0 && h.mode != TimeMode::Direct) {
            s.text_time = PictureSource::TextTime{h.mode, h.offset, h.speed, h.object_total, h.object_time};
        }
    }
    s.controls = host_controls();
    Camera camera;
    if (showing_host_camera()) {
        apply_linked_camera(g.host_time.host_camera, camera);
        s.camera = &camera;
        s.host_camera = true;
    } else if (!viewing_render_camera()) {
        s.camera = &g.edit_cam;
    }
    if (g.solo) s.solo = &*g.solo;
    s.fps = edit_fps();
    // 絵の大きさと枠は、描くときと同じ所で決める
    const ViewRender r = view_render(g.shown, camera, true);
    s.width = r.width;
    s.height = r.height;
    s.frame = {r.in.frame.x, r.in.frame.y, r.in.frame.width, r.in.frame.height};
    s.framed = r.in.frame.own_glow;
    s.uv_checker = r.in.uv_checker;
    s.with_depth = with_depth();
    s.outside = g_outside.key;
    g_source = source_key(s);
    g_keys.set_source(g_source);
}

std::size_t play_raw_bytes() {
    const Camera camera;
    const ViewRender r = view_render(g.shown, camera, true);
    return static_cast<std::size_t>(r.width) * static_cast<std::size_t>(r.height) * (with_depth() ? 6 : 4);
}

PictureKey play_source() { return g_source; }
bool play_files_settled() { return g_outside.settled(Clock::now()); }
PictureKey play_outside() { return g_outside.key; }
PlayCache& play_cache() { return g_cache; }
FrameKeys& play_keys() { return g_keys; }
PictureKeeper& play_keeper() { return g_keeper; }
void set_play_size(PictureSize size) { g_size = size; }
PictureSize play_size() { return g_size; }

PictureKey play_picture_key(const ViewRender& r) {
    PictureInput p;
    p.scene = r.in.scene;
    p.camera = r.in.camera;
    p.width = r.width;
    p.height = r.height;
    p.frame = {r.in.frame.x, r.in.frame.y, r.in.frame.width, r.in.frame.height};
    p.framed = r.in.frame.own_glow;
    p.uv_checker = r.in.uv_checker;
    p.moving = r.in.moving;
    p.with_depth = with_depth();
    p.quality = r.in.quality;
    p.outside = g_outside.key;
    return picture_key(p);
}

PictureKey play_frame_key(long long frame) {
    const Scene shown = shown_at(static_cast<double>(frame) / edit_fps());
    const Camera camera = view_cam_in(shown);
    return play_picture_key(view_render(shown, camera, true));
}

bool begin_play_picture(const ViewRender& r, bool play_only) {
    g_current.usable = false;
    if (!g.settings.play.cache) return false;
    const auto now = Clock::now();
    refresh_outside(now);
    if (!play_only) return false;
    const long long frame = std::llround(g.time * edit_fps());
    const PictureKey full = play_picture_key(r), half = sized_key(full, PictureSize::Half);
    g_current = {frame, full, true};
    g_keys.set(frame, full);
    g_active = true;
    refresh_limit(now);
    g_cache.set_position(g.playback.span, frame);
    // 半分の大きさで先に描いた後は、半分を先に探す (測るために描いた今の大きさのコマが混ざると、そこだけ急にはっきりして見える。
    // 青い線の濃さも、同じ順で決める)
    const bool use_half = g_cache.has(half) && (g_size == PictureSize::Half || !g_cache.has(full));
    const std::shared_ptr<const KeptPicture> kept = g_cache.find(frame, use_half ? half : full);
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

PictureState picture_state(const SceneRenderReport& report) {
    const text3d::win::RenderReport& r = report.render;
    if (!report.env_error.empty() || !report.light_error.empty() || !report.texture_errors.empty() || !r.crystal_error.empty() ||
        !r.reflection_error.empty() || !r.caustic_error.empty() || !r.fog_error.empty() || !r.volume_error.empty() || !r.motes_error.empty()) {
        return PictureState::Broken;
    }
    if (r.crystal_pending || r.reflection_pending || r.fog_pending || r.volume_pending || r.motes_pending) return PictureState::Making;
    return PictureState::Whole;
}

bool capture_play_picture(ID3D11Texture2D* picture, const Camera& camera, long long frame, const PictureKey& key) {
    std::optional<PictureKeeper::Depth> depth;
    if (with_depth()) {
        const FrameCamera c = view_camera(camera, ImVec2(static_cast<float>(g.view_frame.canvas.width), static_cast<float>(g.view_frame.canvas.height)));
        depth = {g.renderer.depth_view(), c.near_z, c.far_z};
    }
    return g_keeper.capture(g.context.Get(), picture, depth, frame, key);
}

void keep_play_picture(const SceneRenderReport& report, bool drawn, bool shapes_ready) {
    g_keeper.drawn();
    g_view_depth = {};
    if (!g_current.usable || !drawn || !shapes_ready || !g_outside.settled(Clock::now())) return;
    // 用意の途中・読めない物がある絵は残さない (鍵が同じでも、次に描くと変わる)
    if (picture_state(report) != PictureState::Whole || !g_cache.wants(g_current.frame)) return;
    capture_play_picture(g.view_tex.Get(), view_cam_in(g.shown), g_current.frame, g_current.key);
}

void save_view_depth() {
    if (g_keeper.showing() || g_view_depth.srv || g_view_depth.lost) return;
    g_view_depth.lost = true;
    const text3d::win::DepthView now = g.renderer.depth_view();
    if (!with_depth() || !now.srv) return;
    ComPtr<ID3D11Resource> from;
    ComPtr<ID3D11Texture2D> texture;
    now.srv->GetResource(&from);
    if (FAILED(from.As(&texture))) return;
    D3D11_TEXTURE2D_DESC td{};
    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
    texture->GetDesc(&td);
    now.srv->GetDesc(&vd);
    if (FAILED(g.device->CreateTexture2D(&td, nullptr, &g_view_depth.texture)) ||
        FAILED(g.device->CreateShaderResourceView(g_view_depth.texture.Get(), &vd, &g_view_depth.srv))) {
        return;
    }
    g.context->CopyResource(g_view_depth.texture.Get(), texture.Get());
    g_view_depth.view = now;
    g_view_depth.view.srv = g_view_depth.srv.Get();
    g_view_depth.lost = false;
}

bool play_shapes_ready() { return g.worker && g.worker->idle() && g_shapes.has_value() && *g_shapes == shape_key(g.shown, g_outside.key); }

void take_play_pictures() {
    bool changed = false;
    while (std::optional<PictureKeeper::Kept> k = g_keeper.take(g.context.Get())) {
        g_cache.keep(k->frame, k->key, std::move(k->picture));
        changed = true;
    }
    if (changed) publish();
}

void count_ahead_picture() { ++g_ahead; }

void update_play_cache() {
    if (!g_active) return;
    if (!g.settings.play.cache) {
        clear_play_cache();
        return;
    }
    take_play_pictures();
    refresh_play_source();
    if (g_view_depth.lost && with_depth()) g.view_dirty = true;  // グリッドを出したので、隠すための深度が要る
    // 値が変わった後: 見たことのあるコマの鍵を、少しずつ作り直す。変わっていないコマは、青い線が戻る
    if (g.playing || ImGui::IsAnyItemActive() || !g_keys.unknown()) return;
    const auto start = Clock::now();
    while (const std::optional<long long> frame = g_keys.unknown()) {
        g_keys.set(*frame, play_frame_key(*frame));
        if (std::chrono::duration<double, std::milli>(Clock::now() - start).count() >= kRecheckMs) break;
    }
    g.extra_frames = std::max(g.extra_frames, 2);  // 線を描き直す・残りを続ける
}

void clear_play_cache() {
    leave_play_ahead();
    if (!g_active) return;
    g_keeper.release();
    g_cache.clear();
    g_keys.clear();
    g_source = {};
    g_size = PictureSize::Full;
    g_view_depth = {};
    g_current = {};
    g_active = false;
    g.view_dirty = true;
    publish();
}

view_grid_gpu::GridDepth shown_depth() {
    if (g_keeper.showing()) return g_keeper.grid_depth();
    if (g_view_depth.srv) return {g_view_depth.view, false};
    if (g_view_depth.lost) return {};
    return {g.renderer.depth_view(), false};
}

PlayCacheStats play_cache_stats() { return g_cache.stats(); }

}  // namespace scene3d::plugin::editor

namespace scene3d::plugin {

std::wstring play_cache_note() {
    PlayCacheStats s;
    long long ahead = 0;
    {
        const std::lock_guard lock(editor::g_note_mutex);
        s = editor::g_note;
        ahead = editor::g_note_ahead;
    }
    if (s.kept == 0) return {};
    return format(L" 先読み=残した %lld (先に描いた %lld)・使った %lld・捨てた %lld (今 %zu 枚 %.0f MB)", s.kept, ahead, s.used, s.dropped, s.pictures,
                  static_cast<double>(s.bytes) / (1024.0 * 1024.0));
}

}  // namespace scene3d::plugin
