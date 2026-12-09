#include "media_object.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>

#include "common.hpp"
#include "glyph_factory.hpp"
#include "plugin_state.hpp"
#include "scene3d/animation.hpp"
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
constexpr std::size_t kControlCount = 4;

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

auto scene_file_item = FILTER_ITEM_FILE(kItemSceneFile, L"", kSceneFileFilter);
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

// 並び: シーンファイル → 文字 (テキスト・形・質感・縁取り・配置) → シーンの時間など。
// 非表示の条件は最後に置く (SDK の CHANGELOG: 以前は HIDE_RULE より後の項目の値が反映されない不具合があった)
std::vector<void*> build_items() {
    std::vector<void*> items = {&scene_file_item, &open_editor_item};
    std::vector<void*> hides = {&scene_time_hide, &offset_hide, &speed_hide};
    append_text_items(items, hides);
    items.insert(items.end(), {&group_scene, &time_mode_item, &offset_item, &speed_item, &scene_time_item,
                               &control1_item, &control2_item, &control3_item, &control4_item, &camera_item,
                               &quality_item, &log_item, &group_scene_end, &internal_item});
    items.insert(items.end(), hides.begin(), hides.end());
    items.push_back(nullptr);
    return items;
}
std::vector<void*> items = build_items();

struct Instance {
    std::mutex mutex;
    DWriteGlyphFactory glyphs{state().dwrite.Get()};
    ShapeBuilder shapes{&state().shapes};
    std::wstring last_log;
    std::uint64_t logged_revision = 0;
};

std::mutex g_render_mutex;
SceneRenderer g_renderer;  // 本体のデバイスで描く (オブジェクトの画像)

void* func_create(int64_t) {
    try {
        return new Instance();
    } catch (...) {
        return nullptr;
    }
}

void func_destroy(int64_t, void* userdata) {
    auto* inst = static_cast<Instance*>(userdata);
    if (!inst) return;
    {
        const std::lock_guard lock(g_render_mutex);
        g_renderer.forget(inst);
    }
    delete inst;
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

        // シーン: ファイルが未指定なら既定のシーン (追加してすぐ「3D」の文字が見えるように)
        const std::wstring path = scene_file_item.value ? scene_file_item.value : L"";
        std::shared_ptr<const Scene> base;
        std::uint64_t revision = 0;
        if (path.empty()) {
            static const std::shared_ptr<const Scene> fallback = [&] {
                Settings s;
                s.width = video->scene->width;
                s.height = video->scene->height;
                return std::make_shared<const Scene>(make_default_stage(s));
            }();
            base = fallback;
        } else {
            const SceneDocument doc = SceneStore::instance().get(path);
            if (!doc.scene) {
                log_once(inst, L"[scene3d] " + doc.error + L": " + path, true);
                video->set_image_data(nullptr, 0, 0);
                return true;
            }
            base = doc.scene;
            revision = doc.revision;
            if (!doc.warnings.empty() && inst->logged_revision != doc.revision) {
                inst->logged_revision = doc.revision;
                for (const std::string& w : doc.warnings) log_warn(L"[scene3d] " + from_utf8(w) + L": " + path);
            }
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
        const TextLook look = text_look_from_items();
        Scene scene = compose_text_scene(evaluate(*base, t, std::span<const float>(controls.data(), control_count)), look);
        publish_text_look(video->object->handle, look);
        // 「カメラ」項目: id か名前で選ぶ (空ならシーンの既定)
        const std::string camera_name = to_utf8(camera_item.value ? camera_item.value : L"");
        if (!camera_name.empty()) {
            for (const Camera& c : scene.cameras) {
                if (c.id == camera_name || c.name == camera_name) {
                    scene.active_camera = c.id;
                    break;
                }
            }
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
        in.scene_dir = directory_of(path);
        in.quality = use_final_quality() ? scene.render.final : scene.render.preview;
        in.shape_of = [&](const Object& o) { return inst->shapes.get(o, ShapeQuality::Final, inst->glyphs); };
        const auto t_shapes = std::chrono::steady_clock::now();
        // 先に形を揃える (描画のロックの中で形を作らないように)
        for (const Object& o : scene.objects) {
            if (o.type == ObjectType::Text) inst->shapes.get(o, ShapeQuality::Final, inst->glyphs);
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

        if (!report.env_error.empty()) log_once(inst, L"[scene3d] 環境の画像を読めません (スタジオで描きます): " + report.env_error, true);
        if (!ok) {
            log_once(inst, L"[scene3d] 描画に失敗: " + report.render.error, true);
        } else if (log_item.value) {
            const double total_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            const int built = inst->shapes.built - built_before;
            std::wstring line = format(L"[scene3d] 描画 %dx%d t=%.3f objects=%d triangles=%zu msaa=%d", width, height, t,
                                       report.objects, report.render.triangles, report.render.msaa_used);
            if (report.render.ssaa_used > 1) line += format(L" ssaa=%dx%d", report.render.ssaa_used, report.render.ssaa_used);
            if (built > 0) line += format(L" 形の作り直し=%d (%.1fms)", built, build_ms);
            line += format(L" 合計=%.1fms rev=%llu", total_ms, static_cast<unsigned long long>(revision));
            if (report.render.shader_compile_ms >= 0.0) line += format(L" shader=%.1fms", report.render.shader_compile_ms);
            if (report.render.env_upload_ms >= 0.0) line += format(L" env=%.1fms", report.render.env_upload_ms);
            log_once(inst, line, false);
        }
        return ok;
    } catch (...) {
        log_warn(L"[scene3d] func_proc_video で例外が発生しました");
        return false;
    }
}

// 「エディタで開く」: シーンファイルが無ければ作ってから、エディタにこのオブジェクトを開かせる
void open_in_editor_clicked(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect_name, LPCWSTR) {
    try {
        if (!edit || !object || !edit->find_effect) return;
        EFFECT_HANDLE effect = edit->find_effect(object, effect_name);
        if (!effect) return;
        std::wstring path;
        if (edit->get_effect_item_value) {
            if (const char* v = edit->get_effect_item_value(effect, kItemSceneFile)) path = from_utf8(v);
        }
        unsigned long long wt = 0, sz = 0;
        if (path.empty() || !file_stamp(path, wt, sz)) {
            std::wstring dir;
            if (edit->get_project_file && state().edit) {
                if (PROJECT_FILE* pf = edit->get_project_file(state().edit)) {
                    if (pf->get_project_file_path) {
                        if (LPCWSTR p = pf->get_project_file_path()) dir = directory_of(p);
                    }
                }
            }
            std::wstring chosen;
            if (!choose_save_path(GetActiveWindow(), L"新しい3Dシーンの保存先", dir, L"scene.t3dscene", chosen)) return;
            const Settings settings = edit->info ? settings_from_edit_info(*edit->info) : Settings{};
            if (!create_scene_file(chosen, settings)) {
                log_warn(L"[scene3d] シーンファイルを作れません: " + chosen);
                return;
            }
            if (!edit->set_effect_item_value || !edit->set_effect_item_value(effect, kItemSceneFile, to_utf8(chosen).c_str())) {
                log_warn(L"[scene3d] シーンファイルの項目を書き換えられません: " + chosen);
                return;
            }
            log_info(L"[scene3d] 新しいシーンを作りました: " + chosen);
        }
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
    items.data(),
    func_proc_video,
    nullptr,
    func_create,
    func_destroy,
};

}  // namespace

FILTER_PLUGIN_TABLE* media_object_table() { return &filter_plugin_table; }

void media_object_shutdown() {
    const std::lock_guard lock(g_render_mutex);
    g_renderer.reset();
}

}  // namespace scene3d::plugin
