#include "media_object.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "common.hpp"
#include "glyph_factory.hpp"
#include "plugin_state.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/camera_object.hpp"
#include "scene3d/host_camera.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/text_look.hpp"
#include "scene_renderer.hpp"
#include "scene_store.hpp"
#include "text_items.hpp"

namespace scene3d::plugin {

namespace {

constexpr wchar_t kItemTimeMode[] = L"時間の指定";
constexpr wchar_t kItemSceneTime[] = L"シーン時間(秒)";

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
                               &link_camera_item,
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
    std::wstring last_log;
    // 「シーンデータ」を読んだ結果 (中身が変わったときだけ読み直す)
    std::string data;
    std::shared_ptr<const Scene> parsed;
    bool parsed_once = false;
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

bool use_final_quality() {
    const auto mode = static_cast<QualityMode>(std::clamp(quality_item.value, 0, 2));
    if (mode != QualityMode::Auto) return mode == QualityMode::Final;
    EDIT_HANDLE* edit = state().edit;
    return edit && edit->get_edit_state && edit->get_edit_state() == EDIT_HANDLE::EDIT_STATE_SAVE;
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
        apply_text_animators(*base, t, scene);  // エディタの文字アニメ (シーン時間で。ディレイはキーを遅れた時刻で読む)
        const double eval_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_eval).count();
        publish_text_look(video->object->handle, look, snapshot_text_items());
        // エディタが本体のカーソルの時間を出せるように (前後のフレームを参照する描画・出力中は知らせない)
        ObjectTime pending_ot;
        bool publish_ot = false;
        if (!video->scene->is_reference_frame() && !(state().edit && state().edit->get_edit_state &&
                                                     state().edit->get_edit_state() == EDIT_HANDLE::EDIT_STATE_SAVE)) {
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
        // 本体のカメラ制御と連携: スクリプトが同じ描画の中で知らせたカメラがあれば、使うカメラをそれに置き換える
        const int camera_mode = video->get_camera_mode ? static_cast<int>(video->get_camera_mode()) : 0;
        HostCamera host_cam;
        const bool use_host_camera =
            link_camera_item.value && find_host_camera(video->scene->id, video->scene->rendering_id, host_cam);
        LinkedCamera linked;
        if (use_host_camera) {
            // 描画カメラ (無ければ既定のカメラ) のピントなどを残し、場所・向き・画角を本体の値にする
            const Camera before = active_camera(scene).value_or(Camera{});
            const Camera host = camera_from_host(host_cam, static_cast<float>(std::max(video->scene->height, 1)), before);
            override_active_camera(scene, host);
            linked = linked_camera_from(host);
            if (camera_mode == static_cast<int>(CAMERA_MODE::ON)) {
                log_once(inst,
                         L"[scene3d] このオブジェクトがカメラ制御の対象になっているので、本体のカメラで 2 回写されます。"
                         L"オブジェクトの「カメラ制御の対象」を外してください",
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
            pending_ot.camera_mode = camera_mode;
            pending_ot.host_camera = linked;
            publish_object_time(video->object->handle, pending_ot);
        }

        const int width = std::clamp(scene.settings.width, 1, text3d::win::kMaxTextureSize);
        const int height = std::clamp(scene.settings.height, 1, text3d::win::kMaxTextureSize);
        video->set_image_data(nullptr, width, height);
        ID3D11Texture2D* target = video->get_image_texture2d ? video->get_image_texture2d() : nullptr;

        // 形 (本番の形だけ。エディタが作った形が共有の作り置きにあればそれを使う)
        inst->glyphs.set_edit_section(video->edit);
        const int built_before = inst->shapes.built;
        double build_ms = 0.0;
        SceneRenderInput in;
        in.scene = &scene;
        in.owner = inst;
        in.quality = use_final_quality() ? scene.render.final : scene.render.preview;
        // くり抜き・合体 (S6-6) の中の形は、組み合わせた後の残った面
        const SceneIds scene_ids(scene);
        in.shape_of = [&](const Object& o) {
            return inst->shapes.get_in_scene(scene, o, ShapeQuality::Final, inst->glyphs, &scene_ids);
        };
        in.measure_gpu = log_item.value;  // ログ出力のときだけ GPU の完了を待って時間を測る (重さの比較用)
        const auto t_shapes = std::chrono::steady_clock::now();
        // 先に形を揃える (描画のロックの中で形を作らないように)
        inst->shapes.project_file = project_file();  // モデルのファイルはプロジェクトからの相対で探す (S4-7)
        std::wstring model_error;
        for (const Object& o : scene.objects) {
            if (!has_shape(o)) continue;
            const auto shape = inst->shapes.get_in_scene(scene, o, ShapeQuality::Final, inst->glyphs, &scene_ids);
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
            if (inst == &local) g_renderer.forget(inst);
        }
        editor_notify_rendered(video->object->handle);

        if (!model_error.empty()) log_once(inst, L"[scene3d] モデルを読めません (代わりの箱で描きます): " + model_error, true);
        if (!report.env_error.empty()) log_once(inst, L"[scene3d] 環境の画像を読めません (スタジオで描きます): " + report.env_error, true);
        if (!report.texture_errors.empty()) {
            log_once(inst, L"[scene3d] 質感の画像を読めません (その画像なしで描きます): " + report.texture_error_text(scene), true);
        }
        if (!ok) {
            log_once(inst, L"[scene3d] 描画に失敗: " + report.render.error, true);
        } else if (log_item.value) {
            const double total_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            const int built = inst->shapes.built - built_before;
            std::wstring line = format(L"[scene3d] 描画 %dx%d t=%.3f objects=%d triangles=%zu msaa=%d", width, height, t,
                                       report.objects, report.render.triangles, report.render.msaa_used);
            if (report.render.ssaa_used > 1) line += format(L" ssaa=%dx%d", report.render.ssaa_used, report.render.ssaa_used);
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
                line += format(L" 影=ライト%d (%d枚 %zu三角形)", report.shadow_lights, report.render.shadow_slices,
                               report.render.shadow_triangles);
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
            } else if (link_camera_item.value) {
                line += format(L" 本体カメラ=なし mode=%d", camera_mode);
            }
            if (report.render.shader_compile_ms >= 0.0) {
                line += format(L" シェーダ待ち=%.1fms (コンパイル %.1fms)", report.render.shader_compile_ms,
                               report.render.shader_build_ms);
            }
            if (report.render.env_upload_ms >= 0.0) line += format(L" env=%.1fms", report.render.env_upload_ms);
            log_once(inst, line, false);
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
}

}  // namespace scene3d::plugin
