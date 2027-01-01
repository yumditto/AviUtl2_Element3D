#include "media_object.hpp"

#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "common.hpp"
#include "editor.hpp"
#include "glyph_factory.hpp"
#include "height_images.hpp"
#include "host_space_gpu.hpp"
#include "plugin_state.hpp"
#include "preset_hub.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/camera_object.hpp"
#include "scene3d/effect_switch.hpp"
#include "scene3d/host_camera.hpp"
#include "scene3d/host_space.hpp"
#include "scene3d/scene_copies.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/scene_text.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/text_look.hpp"
#include "scene_renderer.hpp"
#include "scene_store.hpp"
#include "shader_code.hpp"
#include "text3d/parallel.hpp"
#include "text_items.hpp"

namespace scene3d::plugin {

namespace {

constexpr wchar_t kItemTimeMode[] = L"時間の指定";
constexpr wchar_t kItemSceneTime[] = L"シーン時間(秒)";

// シーンのファイルをプリセットの参照先から探すときに、読み終わるのを待つ時間 (preset_hub.hpp)
constexpr std::chrono::milliseconds kFindForPreview{1000};
constexpr std::chrono::milliseconds kFindForExport{120000};

FILTER_ITEM_SELECT::ITEM time_mode_list[] = {
    {L"経過時間", static_cast<int>(TimeMode::Elapsed)},
    {L"直接指定", static_cast<int>(TimeMode::Direct)},
    {L"繰り返し", static_cast<int>(TimeMode::Loop)},
    {nullptr, 0},
};
enum class QualityMode { Auto = 0, Preview = 1, Final = 2 };
FILTER_ITEM_SELECT::ITEM quality_list[] = {
    {L"自動 (出力中だけ本番)", static_cast<int>(QualityMode::Auto)},
    {L"常にプレビュー", static_cast<int>(QualityMode::Preview)},
    {L"常に本番", static_cast<int>(QualityMode::Final)},
    {nullptr, 0},
};

FILTER_ITEM_SELECT::ITEM placement_list[] = {
    {L"自動 (カメラ制御のとき)", static_cast<int>(HostPlacement::Auto)},
    {L"オン", static_cast<int>(HostPlacement::On)},
    {L"オフ", static_cast<int>(HostPlacement::Off)},
    {nullptr, 0},
};

void open_in_editor_clicked(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item);

// シーン (カメラ・環境・効果など) を入れる見えない項目。エディタが書き換える
auto scene_data_item = FILTER_ITEM_STRING(kItemSceneData, L"");
auto scene_data_hide = FILTER_ITEM_HIDE_RULE(kItemSceneData, nullptr);  // 条件なし = いつも隠す
auto open_editor_item = FILTER_ITEM_BUTTON(L"エディタで開く", open_in_editor_clicked);
auto time_mode_item = FILTER_ITEM_SELECT(kItemTimeMode, static_cast<int>(TimeMode::Elapsed), time_mode_list);
auto offset_item = FILTER_ITEM_TRACK(L"開始のずらし(秒)", 0.0, -3600.0, 3600.0, 0.01);
auto speed_item = FILTER_ITEM_TRACK(L"速さ(%)", 100.0, -1000.0, 1000.0, 0.1);
auto scene_time_item = FILTER_ITEM_TRACK(kItemSceneTime, 0.0, 0.0, 3600.0, 0.01);
auto control1_item = FILTER_ITEM_TRACK(L"コントロール1", 0.0, -10000.0, 10000.0, 0.01);
auto control2_item = FILTER_ITEM_TRACK(L"コントロール2", 0.0, -10000.0, 10000.0, 0.01);
auto control3_item = FILTER_ITEM_TRACK(L"コントロール3", 0.0, -10000.0, 10000.0, 0.01);
auto control4_item = FILTER_ITEM_TRACK(L"コントロール4", 0.0, -10000.0, 10000.0, 0.01);
auto camera_item = FILTER_ITEM_STRING(L"カメラ", L"");
// 本体のカメラ制御に「3Dシーンのカメラ」スクリプトを付けていれば、そのカメラで描く
auto link_camera_item = FILTER_ITEM_CHECK(L"本体のカメラに合わせる", true);
// 本体の 3D 空間に置く (M2-18): 本体のカメラで描き、本体のオブジェクトと正しく重なり、交わる。スクリプトは要らない。
// 「自動」は、カメラ制御が効いているときだけ置く (効いていなければ、シーンのカメラで描いた画像を出す)
auto host_space_item = FILTER_ITEM_SELECT(L"3D配置", static_cast<int>(HostPlacement::Auto), placement_list);
auto quality_item = FILTER_ITEM_SELECT(L"品質", static_cast<int>(QualityMode::Auto), quality_list);
auto log_item = FILTER_ITEM_CHECK(L"ログ出力", false);
FILTER_ITEM_DATA<InternalData> internal_item = {kItemInternal};
// 「直接指定」のときだけ「シーン時間」を出し、「経過時間・繰り返し」のときだけ「開始のずらし・速さ」を出す
auto scene_time_hide =
    FILTER_ITEM_HIDE_RULE(kItemSceneTime, kItemTimeMode, FILTER_ITEM_HIDE_RULE::OPERATOR::NOT_EQUAL,
                          static_cast<int>(TimeMode::Direct));
auto offset_hide = FILTER_ITEM_HIDE_RULE(L"開始のずらし(秒)", kItemTimeMode, FILTER_ITEM_HIDE_RULE::OPERATOR::EQUAL,
                                         static_cast<int>(TimeMode::Direct));
auto speed_hide = FILTER_ITEM_HIDE_RULE(L"速さ(%)", kItemTimeMode, FILTER_ITEM_HIDE_RULE::OPERATOR::EQUAL,
                                        static_cast<int>(TimeMode::Direct));

auto group_scene = FILTER_ITEM_GROUP(L"シーンの時間・コントロール", false);
auto group_scene_end = FILTER_ITEM_GROUP(L"");

// 並び: エディタで開く → 文字 (テキスト・形・質感・縁取り・配置) → シーンの時間など。
// 非表示の条件は最後に置く (SDK の CHANGELOG: 以前は HIDE_RULE より後の項目の値が反映されない不具合があった)
std::vector<void*> build_items() {
    std::vector<void*> items = {&open_editor_item};
    std::vector<void*> hides = {&scene_time_hide, &offset_hide, &speed_hide, &scene_data_hide};
    append_text_items(items, hides);
    items.insert(items.end(), {&group_scene, &time_mode_item, &offset_item, &speed_item, &scene_time_item,
                               &control1_item, &control2_item, &control3_item, &control4_item, &camera_item,
                               &link_camera_item, &host_space_item,
                               &quality_item, &log_item, &group_scene_end, &scene_data_item, &internal_item});
    items.insert(items.end(), hides.begin(), hides.end());
    items.push_back(nullptr);
    return items;
}
// 項目の名前などを読んで表を作るので、ほかのファイルの項目が出来てから (登録のとき) 作る
std::vector<void*>& items() {
    static std::vector<void*> v = build_items();
    return v;
}

struct Instance {
    std::mutex mutex;
    DWriteGlyphFactory glyphs{state().dwrite.Get()};
    ShapeBuilder shapes{&state().shapes};
    PieceCache pieces;  // 文字分解 (M2-84) の分け方
    std::wstring last_log;
    // 「シーンデータ」を読んだ結果 (中身が変わったときだけ読み直す)
    std::string data;
    std::shared_ptr<const Scene> parsed;
    bool parsed_once = false;
    std::string fonts_warned;  // 前にログに出した、無いフォント (M2-80)
};

std::mutex g_render_mutex;
SceneRenderer g_renderer;  // 本体のデバイスで描く (オブジェクトの画像)

void* func_create(int64_t) {
    try {
        // 本体がいつインスタンスを作り直すか (レイヤーを隠して出し直したときなど) を確かめるため
        if (log_item.value) log_info(L"[scene3d] インスタンスを作りました");
        return new Instance();
    } catch (...) {
        return nullptr;
    }
}

void func_destroy(int64_t, void* userdata) {
    auto* inst = static_cast<Instance*>(userdata);
    if (!inst) return;
    if (log_item.value) log_info(L"[scene3d] インスタンスを捨てました");
    {
        const std::lock_guard lock(g_render_mutex);
        g_renderer.forget(inst);
    }
    delete inst;
}

// 本体の object 画像の形式 (検証 #12)。SDK の HF64 = R16G16B16A16_FLOAT (乗算済みα) を想定している
std::wstring image_format_name(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_R16G16B16A16_FLOAT: return L"HF64";
        case DXGI_FORMAT_R16G16B16A16_UNORM: return L"PA64";
        case DXGI_FORMAT_R8G8B8A8_UNORM: return L"RGBA";
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return L"RGBA_SRGB";
        case DXGI_FORMAT_B8G8R8A8_UNORM: return L"BGRA";
        default: return format(L"DXGI%d", static_cast<int>(f));
    }
}

void log_once(Instance* inst, const std::wstring& line, bool warn) {
    if (line.empty() || line == inst->last_log) return;
    inst->last_log = line;
    if (warn) {
        log_warn(line);
    } else {
        log_info(line);
    }
}

// シーンの文字のフォントが無ければ、名前をログに出す (M2-80)。同じ組は 1 回だけ (ほかの知らせと入れ替わっても繰り返さない)
void warn_missing_fonts(Instance* inst, const Scene& scene) {
    std::string fonts = missing_fonts(scene_text_fonts(scene));
    if (fonts == inst->fonts_warned) return;
    inst->fonts_warned = std::move(fonts);
    if (!inst->fonts_warned.empty()) log_warn(L"[scene3d] フォントがありません (代わりのフォントで描きます): " + from_utf8(inst->fonts_warned));
}

// プロセスで最初の絵を描き終えたときに 1 回だけ、かかった時間をログに出す (シェーダの用意の重さを比べるため。M2-58)
void log_first_picture(const text3d::win::RenderReport& report, std::chrono::steady_clock::time_point draw_start) {
    static std::atomic<bool> done{false};
    if (done.exchange(true)) return;
    const auto now = std::chrono::steady_clock::now();
    const text3d::win::ShaderCodeStatus shaders = text3d::win::shader_code_status();
    log_info(format(L"[scene3d] 最初の絵: プラグインの読み込みから %.2f 秒 (この描画 %.0fms、シェーダ待ち %.0fms、シェーダの用意 %.0fms、ビルド時%d個 実行時%d個)",
                    std::chrono::duration<double>(now - state().started).count(),
                    std::chrono::duration<double, std::milli>(now - draw_start).count(), std::max(report.shader_compile_ms, 0.0),
                    std::max(report.shader_build_ms, 0.0), shaders.loaded, shaders.compiled));
}

// 文字アニメの「時間制御」: トラックバーに付けた移動の形を、オブジェクトの長さで 65 点読んでカーブにする (3Dtext と同じ)。
// get_effect_track_value の frame がオブジェクト基準かシーン基準かはヘッダから分からないので、
// 今のフレームで読んだ値が今の値と合う方を使う (最初に 1 回決める)
std::atomic<int> g_track_frame_base{0};  // 0 未確定, 1 オブジェクト基準, 2 シーン基準
std::atomic<bool> g_curve_warned{false};

std::vector<float> sample_anim_curve(FILTER_PROC_VIDEO* video) {
    constexpr int kSamples = 65;
    EDIT_SECTION* edit = video->edit;
    if (!edit || !edit->get_effect_track_value) return {};
    EFFECT_HANDLE effect = video->object->effect_handle;
    if (!effect && edit->find_effect) effect = edit->find_effect(video->object->handle, kFilterName);
    if (!effect) return {};
    const double current = anim_curve_value();
    const double rel_now = video->object->frame;
    const double scene_offset = video->object->frame_s;
    int base = g_track_frame_base.load();
    if (base == 0) {
        double v_rel = 0.0, v_abs = 0.0;
        const bool ok_rel = edit->get_effect_track_value(effect, kItemAnimCurve, rel_now, &v_rel);
        const bool ok_abs = edit->get_effect_track_value(effect, kItemAnimCurve, rel_now + scene_offset, &v_abs);
        const bool match_rel = ok_rel && std::abs(v_rel - current) < 1e-6;
        const bool match_abs = ok_abs && std::abs(v_abs - current) < 1e-6;
        if (match_rel != match_abs) {
            base = match_rel ? 1 : 2;
            g_track_frame_base.store(base);
            log_info(format(L"[scene3d] 時間制御: get_effect_track_value のフレームは%ls基準", base == 1 ? L"オブジェクト" : L"シーン"));
        } else if (!ok_rel && !ok_abs) {
            if (!g_curve_warned.exchange(true)) log_warn(L"[scene3d] 時間制御のトラックバーを読めません (直線で動かします)");
            return {};
        }
        // どちらとも合う (移動なし・先頭のフレームなど) ならまだ決めない。読むのはオブジェクト基準で
    }
    const double start = base == 2 ? scene_offset : 0.0;
    const double last = std::max(video->object->frame_total - 1, 1);
    std::vector<float> samples;
    samples.reserve(kSamples);
    for (int i = 0; i < kSamples; ++i) {
        double v = 0.0;
        if (!edit->get_effect_track_value(effect, kItemAnimCurve, start + last * i / (kSamples - 1), &v)) return {};
        samples.push_back(static_cast<float>(v));
    }
    return text3d::normalize_custom_curve(samples);
}

// 本体が動画などへ出力している
bool exporting() {
    EDIT_HANDLE* edit = state().edit;
    return edit && edit->get_edit_state && edit->get_edit_state() == EDIT_HANDLE::EDIT_STATE_SAVE;
}

bool use_final_quality() {
    const auto mode = static_cast<QualityMode>(std::clamp(quality_item.value, 0, 2));
    return mode == QualityMode::Auto ? exporting() : mode == QualityMode::Final;
}

//---------------------------------------------------------------------
//	本体の 3D 空間へ置く (M2-18)
//---------------------------------------------------------------------
constexpr wchar_t kHostImage[] = L"resource:scene3d_image";
constexpr wchar_t kHostHalo[] = L"resource:scene3d_halo";
struct HostSpace {
    HostView view;
    int width = 0, height = 0;  // 本体の描画先の大きさ
    std::wstring note;  // できなかった理由
    std::wstring log;
};

bool draw_poly(FILTER_PROC_VIDEO* video, const std::vector<HostVertex>& v, const wchar_t* image) {
    static_assert(sizeof(HostVertex) == sizeof(VERTEX_TEXTURE) && offsetof(HostVertex, u) == offsetof(VERTEX_TEXTURE, u) &&
                  offsetof(HostVertex, a) == offsetof(VERTEX_TEXTURE, a));
    constexpr std::size_t kBatch = 3 * 100000;  // 1 回で渡す頂点の数 (上限は SDK に書かれていないので分ける)
    for (std::size_t i = 0; i < v.size(); i += kBatch) {
        const std::size_t n = std::min(kBatch, v.size() - i);
        if (!video->draw_poly(VERTEX_TYPE::TRIANGLE_TEXTURE, v.data() + i, static_cast<int>(n), image)) return false;
    }
    return true;
}

// 本体のカメラ制御が、今このオブジェクトに効いているか (対象でも、カメラ制御のオブジェクトが無ければ効いていない)
bool camera_controlled(FILTER_PROC_VIDEO* video, int camera_mode) {
    if (camera_mode == static_cast<int>(CAMERA_MODE::EDIT_VIEW)) return true;
    if (camera_mode != static_cast<int>(CAMERA_MODE::ON)) return false;
    return !video->get_camera_control_object || video->get_camera_control_object() != nullptr;
}

// 本体の行列を読み、シーンのカメラを同じ写り方に置き換える
bool begin_host_space(FILTER_PROC_VIDEO* video, Scene& scene, HostSpace& hs) {
    if (!video->draw_poly || !video->get_framebuffer_texture2d || !video->create_image_resource ||
        !video->get_image_resource_texture2d || !video->set_default_anchor || !video->set_sampler_mode) {
        hs.note = L"本体の版が古く、必要な関数がありません";
        return false;
    }
    ID3D11Texture2D* fb = video->get_framebuffer_texture2d();
    if (!fb) {
        hs.note = L"本体の描画先がありません";
        return false;
    }
    D3D11_TEXTURE2D_DESC desc{};
    fb->GetDesc(&desc);
    hs.width = static_cast<int>(desc.Width);
    hs.height = static_cast<int>(desc.Height);
    // 見えない三角形を 1 度描かせて、このオブジェクトの行列を頂点シェーダの定数に入れさせる
    const std::vector<HostVertex> probe = host_space_gpu::probe_vertices();
    std::vector<VERTEX_COLOR> dots;
    for (const HostVertex& p : probe) dots.push_back({p.x, p.y, p.z, 0.0f, 0.0f, 0.0f, 0.0f});
    if (!video->draw_poly(VERTEX_TYPE::TRIANGLE_COLOR, dots.data(), static_cast<int>(dots.size()), nullptr)) {
        hs.note = L"draw_poly が失敗しました";
        return false;
    }
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    fb->GetDevice(&device);
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
    device->GetImmediateContext(&ctx);
    const host_space_gpu::HostMatrix m = [&] {
        const std::lock_guard lock(g_render_mutex);
        return host_space_gpu::read_matrix(ctx.Get());
    }();
    const auto& r = m.matrix.m;
    hs.log = format(L" 3D配置: 描画先=%dx%d 行列=%d 待ち%.2fms [%.6g %.6g %.6g %.6g][%.6g %.6g %.6g %.6g][%.6g %.6g %.6g %.6g][%.6g %.6g "
                    L"%.6g %.6g]",
                    hs.width, hs.height, m.ok, m.ms, r[0][0], r[0][1], r[0][2], r[0][3], r[1][0], r[1][1], r[1][2], r[1][3], r[2][0],
                    r[2][1], r[2][2], r[2][3], r[3][0], r[3][1], r[3][2], r[3][3]) +
             m.note;
    if (video->param) {
        const OBJECT_IMAGE_PARAM& p = *video->param;
        hs.log += format(L" 相対=(%.2f,%.2f,%.2f)(%.2f,%.2f,%.2f)(%.3f,%.3f,%.3f)", p.x, p.y, p.z, p.rx, p.ry, p.rz, p.sx, p.sy, p.sz);
    }
    OBJECT_IMAGE_PARAM out{};
    if (video->get_output_image_param && video->get_output_image_param(nullptr, 0.0, &out, static_cast<int>(sizeof(out)))) {
        hs.log += format(L" 出力=(%.2f,%.2f,%.2f)(%.2f,%.2f,%.2f)(%.3f,%.3f,%.3f)中心(%.2f,%.2f,%.2f)a%.2f", out.x, out.y, out.z, out.rx,
                         out.ry, out.rz, out.sx, out.sy, out.sz, out.cx, out.cy, out.cz, out.alpha);
    }
    if (!m.ok) {
        hs.note = L"本体の行列を読めません:" + m.note;
        return false;
    }
    const std::optional<HostView> view = host_view(m.matrix, static_cast<float>(hs.width), static_cast<float>(hs.height));
    if (!view) {
        hs.note = L"本体の行列がカメラのものではありません:" + hs.log;
        return false;
    }
    hs.view = *view;
    override_active_camera(scene, camera_from_host_view(*view, static_cast<float>(hs.height), active_camera(scene).value_or(Camera{})));
    scene.settings.width = std::max(video->scene->width, 1);
    scene.settings.height = std::max(video->scene->height, 1);
    scene.environment.background.show = false;  // 本体のほかの物を隠さないように、背景は出さない (M2-20)
    return true;
}

// 描いた絵を、同じ形に貼って本体に描かせる。形の外に出る絵 (縁・発光) は近くの形の奥行きの板で
bool draw_host_space(FILTER_PROC_VIDEO* video, const Scene& scene, const std::vector<SceneGeometryItem>& items, HostSpace& hs) {
    using Clock = std::chrono::steady_clock;
    const auto ms = [](Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    const auto t0 = Clock::now();
    // 頂点を本体の画面へ写し、三角形を決まった数の組に分けて集める (組は並べて行う。分け方は形だけで決まるので結果は毎回同じ)。
    // スレッドを作る回数を減らすため、物ごとではなく全部の物をまとめて分ける。メモリは次のフレームでも使う (描画のロックの中)
    static std::vector<HostGeometry::Point> points;
    static HostGeometry g(hs.view, 1.0f, 1.0f);
    static std::vector<HostGeometry> parts(8, g);
    static std::vector<HostVertex> tris, halo;
    const auto width = static_cast<float>(hs.width), height = static_cast<float>(hs.height);
    g.reset(hs.view, width, height);
    for (HostGeometry& part : parts) part.reset(hs.view, width, height);
    // 散布 (M2-49) の写しは、1 つずつ別の物として渡す (変形は写しで同じなので 1 回だけ)
    struct Place {
        const SceneGeometryItem* item;
        text3d::Mat4 world;
        const std::vector<text3d::Vec3>* moved;  // 変形した頂点 (null ならここで変形する)
    };
    std::vector<Place> places;
    std::vector<std::unique_ptr<std::vector<text3d::Vec3>>> moved;
    for (const SceneGeometryItem& it : items) {
        if (!it.copies) {
            places.push_back({&it, it.world, nullptr});
            continue;
        }
        const std::vector<text3d::Vec3>* bent = nullptr;
        if (!it.deform.empty()) {
            auto& list = *moved.emplace_back(std::make_unique<std::vector<text3d::Vec3>>(it.vertices->size()));
            constexpr std::size_t kPart = 1024;
            text3d::parallel_for((list.size() + kPart - 1) / kPart, [&](std::size_t part) {
                for (std::size_t i = part * kPart; i < std::min(list.size(), (part + 1) * kPart); ++i) {
                    const auto& v = (*it.vertices)[i];
                    list[i] = it.deform.point({v.px, v.py, v.pz});
                }
            });
            bent = &list;
        }
        for (const CopyMatrix& c : it.copies->items) places.push_back({&it, it.world * text3d::to_mat4(c), bent});
    }
    std::vector<std::size_t> first_vertex{0}, first{0};  // 物ごとの、最初の頂点・三角形の通し番号
    for (const Place& place : places) {
        const SceneGeometryItem& it = *place.item;
        first_vertex.push_back(first_vertex.back() + it.vertices->size());
        first.push_back(first.back() + (it.indices && !it.indices->empty() ? it.indices->size() : it.vertices->size()) / 3);
    }
    points.resize(first_vertex.back());
    const std::size_t kParts = parts.size();
    text3d::parallel_for(kParts, [&](std::size_t part) {
        const std::size_t begin = points.size() * part / kParts, end = points.size() * (part + 1) / kParts;
        for (std::size_t n = 0; n < places.size(); ++n) {
            const SceneGeometryItem& it = *places[n].item;
            const text3d::Mat4& world = places[n].world;
            for (std::size_t at = std::max(begin, first_vertex[n]); at < std::min(end, first_vertex[n + 1]); ++at) {
                const auto& v = (*it.vertices)[at - first_vertex[n]];
                text3d::Vec3 p{v.px, v.py, v.pz};
                if (places[n].moved) p = (*places[n].moved)[at - first_vertex[n]];
                else if (!it.deform.empty()) p = it.deform.point(p);
                const text3d::Vec4 w = world * text3d::Vec4{p.x, p.y, p.z, 1.0f};
                points[at] = g.point({w.x, w.y, w.z});
            }
        }
    });
    text3d::parallel_for(kParts, [&](std::size_t part) {
        const std::size_t begin = first.back() * part / kParts, end = first.back() * (part + 1) / kParts;
        for (std::size_t n = 0; n < places.size(); ++n) {
            const SceneGeometryItem& it = *places[n].item;
            const HostGeometry::Point* p = points.data() + first_vertex[n];
            const std::uint32_t* idx = it.indices && !it.indices->empty() ? it.indices->data() : nullptr;
            const std::size_t from = std::max(begin, first[n]), to = std::min(end, first[n + 1]);
            for (std::size_t t = from; t < to; ++t) {
                const std::size_t i = (t - first[n]) * 3;
                if (idx) {
                    parts[part].add(p[idx[i]], p[idx[i + 1]], p[idx[i + 2]], it.two_sided);
                } else {
                    parts[part].add(p[i], p[i + 1], p[i + 2], it.two_sided);
                }
            }
        }
    });
    for (const HostGeometry& part : parts) g.append(part);
    const auto t_collect = Clock::now();
    g.triangles(tris);
    // 発光・グリントは絵の全体へ広がる。無ければ、ぼけの半径と縁の画素の分だけ
    const Effects fx = active_effects(scene.effects);
    const bool glow = fx.bloom.intensity > 0.0f || fx.glint.intensity > 0.0f;
    const std::optional<Camera> camera = active_camera(scene);
    const float dof = camera ? text3d::dof_max_radius(camera_dof_params(*camera, static_cast<float>(hs.width), static_cast<float>(hs.height), 1.0f)) : 0.0f;
    const float reach = glow ? static_cast<float>(std::max(hs.width, hs.height)) * 2.0f : dof + 2.0f;
    g.halo(reach, halo);
    const auto t1 = Clock::now();
    ID3D11Texture2D* image = video->get_image_resource_texture2d(kHostImage);
    if (!host_space_gpu::make_halo(image, video->get_image_resource_texture2d(kHostHalo), tris, hs.view.matrix, hs.note)) return false;
    const auto t2 = Clock::now();
    video->set_sampler_mode(SAMPLER_MODE::DOT);  // 絵の画素と画面の画素が 1 対 1 なので、補間しない
    if (video->set_culling_state) video->set_culling_state(false);
    const bool ok = draw_poly(video, tris, kHostImage) && draw_poly(video, halo, kHostHalo);
    if (!ok) hs.note = L"draw_poly が失敗しました";
    const auto t3 = Clock::now();
    hs.log += format(L" 三角形=%zu→%zu 板=%zu 形%.2f+%.2f 板の絵%.2f 本体へ%.2fms", g.input_count(), g.triangle_count(), halo.size() / 3,
                     ms(t0, t_collect), ms(t_collect, t1), ms(t1, t2), ms(t2, t3));
    return ok;
}

bool func_proc_video(FILTER_PROC_VIDEO* video) {
    try {
        Instance local;
        Instance* inst = video->userdata ? static_cast<Instance*>(video->userdata) : &local;
        const std::lock_guard lock(inst->mutex);
        const auto t0 = std::chrono::steady_clock::now();

        // シーン: エディタがドラッグ中に送った途中のシーンがあればそれ、無ければ「シーンデータ」の中身
        const LiveScene live = SceneStore::instance().get(video->object->handle);
        std::shared_ptr<const Scene> base = live.scene;
        double parse_ms = -1.0;
        const std::uint64_t revision = live.revision;
        if (!base) {
            const std::string data = to_utf8(scene_data_item.value ? scene_data_item.value : L"");
            if (!inst->parsed_once || data != inst->data) {
                Settings host;
                host.width = video->scene->width;
                host.height = video->scene->height;
                std::string error;
                const auto t_parse = std::chrono::steady_clock::now();
                inst->parsed = std::make_shared<const Scene>(scene_from_item_data(data.c_str(), host, error));
                parse_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_parse).count();
                inst->data = data;
                inst->parsed_once = true;
                if (!error.empty()) log_warn(L"[scene3d] シーンデータを読めません (既定のシーンで描きます): " + from_utf8(error));
            }
            base = inst->parsed;
        }

        // 本体の時間 → シーン時間 → その瞬間のシーン
        const auto mode = static_cast<TimeMode>(std::clamp(time_mode_item.value, 0, 2));
        const double t = scene_time(mode, video->object->time, offset_item.value, speed_item.value,
                                    scene_time_item.value, base->settings.duration);
        const std::array<float, kControlCount> controls = {
            static_cast<float>(control1_item.value), static_cast<float>(control2_item.value),
            static_cast<float>(control3_item.value), static_cast<float>(control4_item.value)};
        const std::size_t control_count = std::min(base->controls.size(), kControlCount);
        // シーン (カメラ・環境・効果など) にダイアログの文字を入れる
        TextLook look = text_look_from_items();
        resolve_shine_time(look, video->object->time);  // 自動で流すシャインはオブジェクトの時間で位置を決める
        // 文字アニメはオブジェクトの時間・長さで進み具合を決める。時間制御ならトラックバーの移動の形を読む
        resolve_text_anim(look, video->object->time, video->object->time_total);
        // 止まっている間も読む: エディタは知らせた形を使って、自分の時間 (エディタ内の再生) で動かすため
        if (look.anim.enabled && look.anim.easing == text3d::Easing::Custom) look.anim.custom_curve = sample_anim_curve(video);
        // 描くだけなのでキー (animation) は写さない (evaluate_frame。キーの多いシーンで軽い。S4-8)
        const auto t_eval = std::chrono::steady_clock::now();
        Scene scene =
            compose_text_scene(evaluate_frame(*base, t, std::span<const float>(controls.data(), control_count)), look);
        const auto t_texts = std::chrono::steady_clock::now();
        const auto scene_texts = std::count_if(scene.objects.begin(), scene.objects.end(), is_scene_text);
        compose_scene_texts(scene, t);  // シーンの文字 (M2-80)
        const double texts_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_texts).count();
        const auto t_anims = std::chrono::steady_clock::now();
        // エディタの文字アニメ (シーン時間で。ディレイはキーを遅れた時刻で読む)。文字分解 (M2-84) は、字形を読んでパーツの数と順番を決める
        inst->glyphs.set_edit_section(video->edit);
        int pieces = 0;
        double pieces_ms = 0.0;
        apply_text_animators(*base, t, scene, [&](const Object& o) {
            const auto t_pieces = std::chrono::steady_clock::now();
            std::shared_ptr<const text3d::PieceTable> table = inst->pieces.get(o, inst->glyphs);
            if (table) pieces += table->total;
            pieces_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_pieces).count();
            return table;
        });
        const double anims_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_anims).count();
        const double eval_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_eval).count();
        // 画像・モデルが元の場所に無ければ、プリセットの参照先から探す (M2-71)。読み終わっていないときだけ待つ (出力は、違う絵にしないよう長めに)
        find_missing_assets(scene, project_file(), exporting() ? kFindForExport : kFindForPreview);
        if (const std::wstring undecided = undecided_assets(scene, project_file()); !undecided.empty()) log_once(inst, L"[scene3d] " + undecided, true);
        publish_text_look(video->object->handle, look, snapshot_text_items());
        // エディタが本体のカーソルの時間を出せるように (前後のフレームを参照する描画・出力中は知らせない)
        ObjectTime pending_ot;
        bool publish_ot = false;
        if (!video->scene->is_reference_frame() && !exporting()) {
            ObjectTime ot;
            ot.scene_time = t;
            ot.object_time = video->object->time;
            ot.object_total = video->object->time_total;
            ot.controls = controls;
            ot.mode = mode;
            ot.offset = offset_item.value;
            ot.speed = speed_item.value;
            if (video->scene->rate > 0 && video->scene->scale > 0) {
                ot.fps = static_cast<double>(video->scene->rate) / static_cast<double>(video->scene->scale);
            }
            ot.frame_start = video->object->frame_s;
            ot.frame_end = video->object->frame_e;
            ot.layer = video->object->layer;
            publish_ot = true;
            pending_ot = ot;
        }
        // 「カメラ」項目: id か名前で選ぶ (空ならシーンの既定)
        const std::string camera_name = to_utf8(camera_item.value ? camera_item.value : L"");
        if (!camera_name.empty()) {
            for (const Object& c : scene.objects) {
                if (c.type == ObjectType::Camera && (c.id == camera_name || c.name == camera_name)) {
                    scene.active_camera = c.id;
                    break;
                }
            }
        }
        // 3D配置 (M2-18): 本体の行列で描くカメラを決める
        const int camera_mode = video->get_camera_mode ? static_cast<int>(video->get_camera_mode()) : 0;
        const auto placement = static_cast<HostPlacement>(std::clamp(host_space_item.value, 0, 2));
        const bool controlled = camera_controlled(video, camera_mode);
        const bool want_host_space = placement == HostPlacement::On || (placement == HostPlacement::Auto && controlled);
        HostSpace host_space;
        const bool in_host_space = want_host_space && begin_host_space(video, scene, host_space);
        if (want_host_space && !in_host_space) log_once(inst, L"[scene3d] 3D配置で描けません: " + host_space.note, true);
        // 本体のカメラ制御と連携: スクリプトが同じ描画の中で知らせたカメラがあれば、使うカメラをそれに置き換える
        HostCamera host_cam;
        const bool use_host_camera = !in_host_space && link_camera_item.value &&
                                     find_host_camera(video->scene->id, video->scene->rendering_id, host_cam);
        LinkedCamera linked;
        if (in_host_space) {
            linked = linked_camera_from(active_camera(scene).value_or(Camera{}));
        } else if (use_host_camera) {
            // 描画カメラ (無ければ既定のカメラ) のピントなどを残し、場所・向き・画角を本体の値にする
            const Camera before = active_camera(scene).value_or(Camera{});
            const Camera host = camera_from_host(host_cam, static_cast<float>(std::max(video->scene->height, 1)), before);
            override_active_camera(scene, host);
            linked = linked_camera_from(host);
            if (camera_mode == static_cast<int>(CAMERA_MODE::ON)) {
                log_once(inst,
                         L"[scene3d] このオブジェクトがカメラ制御の対象になっているので、本体のカメラで 2 回写されます。"
                         L"「3D配置」を自動にするか、オブジェクトの「カメラ制御の対象」を外してください",
                         true);
            }
        } else if (link_camera_item.value && camera_mode != static_cast<int>(CAMERA_MODE::OFF) &&
                   !host_camera_script_seen()) {
            log_once(inst,
                     L"[scene3d] 本体のカメラに合わせるには、カメラ制御に「3Dシーンのカメラ」(カメラ効果) を付けてください",
                     false);
        }

        if (publish_ot) {
            pending_ot.link_camera = link_camera_item.value;
            pending_ot.placement = placement;
            pending_ot.host_space = in_host_space;
            pending_ot.controlled = controlled;
            pending_ot.camera_mode = camera_mode;
            pending_ot.host_camera = linked;
            publish_object_time(video->object->handle, pending_ot);
        }

        int width = std::clamp(scene.settings.width, 1, text3d::win::kMaxTextureSize);
        int height = std::clamp(scene.settings.height, 1, text3d::win::kMaxTextureSize);
        // 3D配置: 絵は本体の描画先と同じ大きさで別の画像に描く
        ID3D11Texture2D* target = nullptr;
        if (in_host_space) {
            width = host_space.width;
            height = host_space.height;
            video->create_image_resource(kHostImage, nullptr, width, height);
            video->create_image_resource(kHostHalo, nullptr, width, height);
            target = video->get_image_resource_texture2d(kHostImage);
        } else {
            video->set_image_data(nullptr, width, height);
            target = video->get_image_texture2d ? video->get_image_texture2d() : nullptr;
        }

        // 形 (本番の形だけ。エディタが作った形が共有の作り置きにあればそれを使う)
        const int built_before = inst->shapes.built;
        double build_ms = 0.0;
        SceneRenderInput in;
        in.scene = &scene;
        in.owner = inst;
        const bool final_quality = use_final_quality();
        in.quality = final_quality ? scene.render.final : scene.render.preview;
        if (final_quality) draw_all_copies(scene);  // 「プレビューの数」(M2-53) は出力に効かせない
        if (scene.render.final.ray_passes > 0) text3d::win::warm_up_ray_shaders();  // 出力の初めで待たないように (M2-34)
        if ((scene.render.preview.crystal != CrystalQuality::Light || scene.render.final.crystal != CrystalQuality::Light) &&
            std::any_of(scene.materials.begin(), scene.materials.end(), [](const Material& m) { return m.transmission > 0.0f; })) {
            text3d::win::warm_up_crystal_shaders();  // まだ出ていない時間のクリスタルで待たないように (M2-35)
        }
        if (scene.render.preview.reflection != ReflectionQuality::Off || scene.render.final.reflection != ReflectionQuality::Off) {
            text3d::win::warm_up_reflection_shaders();  // (M2-39)
        }
        if (scene.fog.enabled) text3d::win::warm_up_fog_shaders();  // (M2-54)
        if (std::any_of(scene.objects.begin(), scene.objects.end(), [](const Object& o) { return o.type == ObjectType::Volume; })) {
            text3d::win::warm_up_volume_shaders();  // (M2-55)
        }
        if (std::any_of(scene.objects.begin(), scene.objects.end(), [](const Object& o) { return o.type == ObjectType::Motes; })) {
            text3d::win::warm_up_motes_shaders();  // (M2-56)
        }
        // くり抜き・合体 (S6-6) の中の形は、組み合わせた後の残った面
        const SceneIds scene_ids(scene);
        SceneShapes scene_shapes(inst->shapes, scene, ShapeQuality::Final, inst->glyphs, &scene_ids);
        in.shape_of = [&](const Object& o) { return scene_shapes.get(o); };
        std::vector<SceneGeometryItem> geometry;
        if (in_host_space) in.geometry = &geometry;
        in.measure_gpu = log_item.value;  // ログ出力のときだけ GPU の完了を待って時間を測る (重さの比較用)
        const auto t_shapes = std::chrono::steady_clock::now();
        // 先に形を揃える (描画のロックの中で形を作らないように)
        inst->shapes.heights = &height_images();  // 高さの画像で彫る形 (M2-29)
        inst->shapes.project_file = project_file();  // モデルのファイルはプロジェクトからの相対で探す (S4-7)
        std::wstring model_error;
        for (const Object& o : scene.objects) {
            if (!has_shape(o)) continue;
            const auto shape = scene_shapes.get(o);
            if (o.type == ObjectType::Model && shape && !shape->error.empty() && model_error.empty()) {
                model_error = from_utf8(o.name + ": " + shape->error + " (" + o.model.file.path + ")");
            }
        }
        build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_shapes).count();
        inst->glyphs.set_edit_section(nullptr);
        inst->shapes.prune(scene);

        SceneRenderReport report;
        bool ok = false;
        {
            const std::lock_guard render_lock(g_render_mutex);
            ok = g_renderer.render(target, in, report);
            if (ok && in_host_space) ok = draw_host_space(video, scene, geometry, host_space);
            if (inst == &local) g_renderer.forget(inst);
        }
        editor_notify_rendered(video->object->handle);

        if (scene_texts > 0) warn_missing_fonts(inst, *base);
        if (!model_error.empty()) log_once(inst, L"[scene3d] モデルを読めません (代わりの箱で描きます): " + model_error, true);
        if (!report.light_error.empty()) log_once(inst, L"[scene3d] 配光を読めません (配光なしで照らします): " + report.light_error, true);
        if (!report.env_error.empty()) log_once(inst, L"[scene3d] 環境の画像を読めません (スタジオで描きます): " + report.env_error, true);
        if (!report.texture_errors.empty()) {
            log_once(inst, L"[scene3d] 質感の画像を読めません (その画像なしで描きます): " + report.texture_error_text(scene), true);
        }
        if (!report.render.ray_error.empty()) {
            log_once(inst, L"[scene3d] レイトレースで描けません (今までの描き方で描きます): " + report.render.ray_error, true);
        }
        if (!report.render.crystal_error.empty()) {
            log_once(inst, L"[scene3d] クリスタルの中の光を描けません (表面だけの描き方で描きます): " + report.render.crystal_error, true);
        }
        if (!report.render.reflection_error.empty()) {
            log_once(inst, L"[scene3d] ほかの物の映り込みを描けません (環境だけを映します): " + report.render.reflection_error, true);
        }
        if (!report.render.fog_error.empty()) {
            log_once(inst, L"[scene3d] 霧を描けません (霧なしで描きます): " + report.render.fog_error, true);
        }
        if (!report.render.volume_error.empty()) {
            log_once(inst, L"[scene3d] 煙・雲を描けません (煙・雲なしで描きます): " + report.render.volume_error, true);
        }
        if (!report.render.motes_error.empty()) {
            log_once(inst, L"[scene3d] 浮遊物を描けません (浮遊物なしで描きます): " + report.render.motes_error, true);
        }
        if (!report.render.caustic_error.empty()) {
            log_once(inst, L"[scene3d] クリスタルの集光模様を描けません (ふつうの影で描きます): " + report.render.caustic_error, true);
        }
        if (report.copies_left_out > 0) {
            log_once(inst, format(L"[scene3d] 3D配置では散布の写しを減らして描きます (三角形の合計 %zu まで。%zu 個のうち %zu 個を描きました)", kHostCopyTriangles,
                                  report.copies + report.copies_left_out, report.copies), true);
        }
        if (ok) log_first_picture(report.render, t0);
        if (!ok) {
            log_once(inst, L"[scene3d] 描画に失敗: " + report.render.error, true);
        } else if (log_item.value) {
            const double total_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            const int built = inst->shapes.built - built_before;
            std::wstring line = format(L"[scene3d] 描画 %dx%d t=%.3f objects=%d triangles=%zu msaa=%d", width, height, t,
                                       report.objects, report.render.triangles, report.render.msaa_used);
            if (report.copies > 0) line += format(L" 写し=%zu (画面内 %zu)", report.copies, report.render.copies_in_view);
            if (report.render.ssaa_used > 1) line += format(L" ssaa=%dx%d", report.render.ssaa_used, report.render.ssaa_used);
            if (report.render.dof_views > 0) line += format(L" 被写界深度=%d回", report.render.dof_views);
            if (report.render.ray_passes > 0) {
                const auto& rays = report.render.ray_scene;
                line += format(L" レイトレース=%d回 (最初の1回 %.1fms、%d枚に分割、%zu三角形 %.1fMB", report.render.ray_passes,
                               report.render.ray_pass_ms, report.render.ray_tiles, rays.triangles, static_cast<double>(rays.bytes) / 1048576.0);
                if (rays.built > 0) line += format(L"、木%d個 %.1fms", rays.built, rays.build_ms);
                // 粒が消えた画素は途中で終えるので、回数の平均は選んだ回数より少なくなる (M2-36)
                if (report.render.ray_mean_passes >= 0.0) line += format(L"、平均%.1f回", report.render.ray_mean_passes);
                if (report.render.ray_trace_ms >= 0.0) line += format(L"、1回の面%.2f 光線%.2fms", report.render.ray_surface_ms, report.render.ray_trace_ms);
                line += L")";
            }
            if (report.render.crystals > 0 || report.render.reflections > 0) {
                const auto& rays = report.render.ray_scene;
                if (report.render.crystals > 0) line += format(L" クリスタル=%d個", report.render.crystals);
                if (report.render.reflections > 0) line += format(L" 映り込み=%d回", report.render.reflections);
                line += format(L" (%zu三角形 %.1fMB", rays.triangles, static_cast<double>(rays.bytes) / 1048576.0);
                if (rays.built > 0) line += format(L"、木%d個 %.1fms", rays.built, rays.build_ms);
                line += L")";
            }
            if (report.render.text_effects > 0) {
                line += format(L" 文字の効果=%d組 (送り直し %d)", report.render.text_effects, report.render.text_effect_uploads);
            }
            if (scene_texts > 0) line += format(L" シーンの文字=%d個 (%.2fms)", static_cast<int>(scene_texts), texts_ms);
            if (!base->text_animators.empty()) line += format(L" エディタの文字アニメ=%zu個 (%.2fms)", base->text_animators.size(), anims_ms);
            if (pieces > 0) line += format(L" 文字分解=%dパーツ (%.2fms)", pieces, pieces_ms);
            if (report.render.fog_cells > 0) line += format(L" 霧=%d万升", (report.render.fog_cells + 5000) / 10000);
            if (report.render.volumes > 0) {
                line += format(L" 煙・雲=%d個", report.render.volumes);
                if (report.render.volumes_built > 0) line += format(L" (作り直し %d)", report.render.volumes_built);
            }
            if (report.render.motes > 0) line += format(L" 浮遊物=%d粒 (%.1fms)", report.render.motes, report.motes_ms);
            if (report.render.caustics > 0) {
                line += format(L" 集光模様=ライト%d%ls", report.render.caustics, report.render.caustics_drawn > 0 ? L"" : L" (使い回し)");
            }
            if (built > 0) line += format(L" 形の作り直し=%d (%.1fms)", built, build_ms);
            if (report.meshes_converted > 0) line += format(L" 頂点=%d (%.1fms)", report.meshes_converted, report.convert_ms);
            if (report.anims_built > 0) line += format(L" 文字アニメ=%.1fms", report.anim_ms);
            if (parse_ms >= 0.0) line += format(L" シーンデータ=%.1fms", parse_ms);
            if (report.render.gpu_ms >= 0.0) line += format(L" GPU=%.2fms", report.render.gpu_ms);
            if (report.render.textures > 0) line += format(L" 画像=%d", report.render.textures);
            if (report.render.texture_stats.load_ms > 0.0) {
                line += format(L" (読み込み%d %.1fms)", report.render.texture_stats.decoded, report.render.texture_stats.load_ms);
            }
            if (report.render.scene_copies > 0) line += format(L" 屈折の写し=%d", report.render.scene_copies);
            if (report.shadow_lights > 0) {
                line += format(L" 影=ライト%d (%d枚 %zu三角形 使い回し%d枚)", report.shadow_lights, report.render.shadow_slices,
                               report.render.shadow_triangles, report.render.shadow_reused);
            }
            // CPU の内訳 (S4-8): シーンの値・形を揃える・描く前の準備・描く命令を出す・GPU を待つ
            line += format(L" 内訳=値%.2f 形%.2f 準備%.2f 命令%.2f 待ち%.2fms", eval_ms, build_ms, report.prepare_ms,
                           report.render.submit_ms, report.render.wait_ms);
            line += format(L" 合計=%.1fms rev=%llu 画像=%ls", total_ms, static_cast<unsigned long long>(revision),
                           image_format_name(report.render.target_desc.Format).c_str());
            if (use_host_camera) {
                // 本体のカメラの値 (上方向・傾き・d の意味を実機で確かめるため、そのまま出す)
                line += format(L" 本体カメラ=視点(%.1f,%.1f,%.1f) 注視点(%.1f,%.1f,%.1f) 上(%.3f,%.3f,%.3f) rz=%.1f d=%.1f"
                               L" → 画角%.1f 傾き%.1f mode=%d",
                               host_cam.eye.x, host_cam.eye.y, host_cam.eye.z, host_cam.target.x, host_cam.target.y,
                               host_cam.target.z, host_cam.up.x, host_cam.up.y, host_cam.up.z, host_cam.tilt,
                               host_cam.screen_distance, linked.fov, linked.roll, camera_mode);
            } else if (link_camera_item.value && !in_host_space) {
                line += format(L" 本体カメラ=なし mode=%d", camera_mode);
            }
            if (want_host_space) line += host_space.log + format(L" カメラ制御=%d", camera_mode);
            if (report.render.shader_compile_ms >= 0.0) {
                const text3d::win::ShaderCodeStatus shaders = text3d::win::shader_code_status();
                line += format(L" シェーダ待ち=%.1fms (用意 %.1fms、ビルド時%d個 実行時%d個)", report.render.shader_compile_ms,
                               report.render.shader_build_ms, shaders.loaded, shaders.compiled);
            }
            if (report.render.env_upload_ms >= 0.0) line += format(L" env=%.1fms", report.render.env_upload_ms);
            line += play_cache_note();  // エディタの再生の先読み (M2-76)
            log_once(inst, line, false);
        }
        if (in_host_space) {
            if (!host_space.note.empty()) log_once(inst, L"[scene3d] 3D配置の描画に失敗: " + host_space.note, true);
            video->set_default_anchor(0, 0);
            return false;  // 本体の 3D 空間へ自分で描いたので、オブジェクトの画像は出さない
        }
        return ok;
    } catch (...) {
        log_warn(L"[scene3d] func_proc_video で例外が発生しました");
        return false;
    }
}

// 「エディタで開く」: このオブジェクトを選び、エディタに開かせる
void open_in_editor_clicked(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR, LPCWSTR) {
    try {
        if (!edit || !object) return;
        if (edit->set_focus_object) edit->set_focus_object(object);
        editor_open_object(object);
    } catch (...) {
        log_warn(L"[scene3d] 「エディタで開く」で例外が発生しました");
    }
}

FILTER_PLUGIN_TABLE filter_plugin_table = {
    FILTER_PLUGIN_TABLE::FLAG_VIDEO | FILTER_PLUGIN_TABLE::FLAG_INPUT | FILTER_PLUGIN_TABLE::FLAG_USERDATA,
    kFilterName,
    L"3Dシーン",
    kVersionText,
    nullptr,  // 項目 (media_object_table で入れる)
    func_proc_video,
    nullptr,
    func_create,
    func_destroy,
};

}  // namespace

FILTER_PLUGIN_TABLE* media_object_table() {
    filter_plugin_table.items = items().data();
    return &filter_plugin_table;
}

void media_object_shutdown() {
    const std::lock_guard lock(g_render_mutex);
    g_renderer.reset();
    host_space_gpu::reset();
}

}  // namespace scene3d::plugin
