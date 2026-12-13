#include "editor.hpp"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

#include "common.hpp"
#include "glyph_factory.hpp"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "imgui_stdlib.h"
#include "plugin_state.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/history.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape_worker.hpp"
#include "scene3d/text_look.hpp"
#include "scene_renderer.hpp"
#include "scene_store.hpp"
#include "text_items.hpp"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

namespace scene3d::plugin {

namespace {

using Microsoft::WRL::ComPtr;
using text3d::Vec3;

constexpr wchar_t kWindowClass[] = L"Scene3DEditorWindow";
constexpr UINT WM_APP_EVENT = WM_APP + 1;     // wparam = EVENT_TYPE
constexpr UINT WM_APP_OPEN = WM_APP + 2;      // lparam = OBJECT_HANDLE (「エディタで開く」)
constexpr UINT WM_APP_SHAPES = WM_APP + 3;    // 裏のスレッドで形が出来た
// 画面を描き終えてから行う処理 (ファイル選択・本体への書き戻し)。これらは中でメッセージを回すことがあり、
// ImGui のフレームの途中で WM_PAINT が入れ子になると壊れるため、フレームの外で行う
constexpr UINT WM_APP_DEFERRED = WM_APP + 4;
constexpr UINT WM_APP_RENDERED = WM_APP + 5;  // メディアオブジェクトが描いた (ダイアログの文字が変わったかもしれない)
constexpr UINT_PTR kFrameTimer = 1;           // 操作中・入力中に画面を描き続けるタイマー
constexpr UINT kFrameTimerMs = 16;
constexpr auto kWheelCommitDelay = std::chrono::milliseconds(400);  // ホイールが止まってから保存するまで
constexpr auto kLiveCommitInterval = std::chrono::milliseconds(150);  // 「ドラッグ中も本体に反映」の間隔
constexpr auto kSeekInterval = std::chrono::milliseconds(60);         // 時間をドラッグ中に本体のカーソルを動かす間隔
constexpr int kMaxViewportSize = 4096;

const char* const kEnvNames[] = {"スタジオ", "暖色スタジオ", "ネオン", "屋外", "黒バック"};
static_assert(std::size(kEnvNames) == text3d::kEnvPresetCount, "EnvPreset と合わせる");

// 文字はダイアログで編集する (エディタでは見るのと、質感・ベベルの形の切り替えだけ)。
// エディタはシーン全体 (カメラ・ライティング・環境・効果・設定) を受け持つ
enum class Selection { None, Text, TextAnim, Camera, Lighting, Environment, Effects, Controls, Settings };

struct Editor {
    HWND hwnd = nullptr;

    // 自前のデバイス (本体のデバイスを画面のスレッドから同時に使ってよいか分からないため。3Dtext と同じ)
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain1> swap_chain;
    ComPtr<ID3D11RenderTargetView> back_rtv;
    std::wstring device_error;
    bool imgui_ready = false;

    // 視点 (3D の絵)。シーンか形か大きさが変わったときだけ描き直す
    ComPtr<ID3D11Texture2D> view_tex;
    ComPtr<ID3D11ShaderResourceView> view_srv;
    int view_w = 0, view_h = 0;
    bool view_dirty = true;
    double view_ms = 0.0;
    SceneRenderer renderer;

    std::unique_ptr<DWriteGlyphFactory> glyphs;
    std::unique_ptr<ShapeWorker> worker;

    // 開いているシーン (オブジェクトの「シーンデータ」の中身)
    bool has_doc = false;
    std::string loaded_data;  // 最後に読んだ・書いた「シーンデータ」(本体の Undo などで外から変わったら読み直す)
    Scene scene;      // 編集中 (ドラッグ中の値も入る)
    Scene committed;  // 最後に確定した値 (元に戻すの履歴に積む「操作の前」)
    Scene shown;      // 描くシーン = その瞬間のシーン + ダイアログの文字
    // 画面の右 (設定) と視点の操作は「その瞬間のシーン」(eval) を書き換え、フレームの終わりに apply_edit で
    // scene へ戻す (アニメしている値はその時間のキーへ、していない値は元の値へ)
    Scene eval;
    Scene eval_before;
    bool edited = false;

    // 時間 (シーン時間、秒)。本体のカーソルに合わせる (メディアオブジェクトが描いたときに知らせる時間)
    double time = 0.0;
    ObjectTime host_time;
    bool has_host_time = false;
    std::uint64_t host_time_version = 0;
    bool scrubbing = false;    // タイムラインで時間をドラッグ中 (本体からの時間で上書きしない)
    bool seek_pending = false;  // 本体のカーソルを動かす
    // エディタだけの再生 (本体は動かさない。止めたときに本体のカーソルを合わせる)
    bool playing = false;
    std::chrono::steady_clock::time_point play_wall{};
    double play_from = 0.0;
    std::chrono::steady_clock::time_point last_seek{};

    // タイムラインで選んでいるキー
    std::string key_target;
    int key_index = -1;
    bool key_dragging = false;
    bool curve_open = false;  // 「イージングの曲線」の窓
    int curve_drag = -1;      // 曲線の窓でドラッグ中の点 (curve_point_pos の番号)
    std::string curve_anim;   // 曲線の窓で編集している文字アニメの id (空ならタイムラインで選んだキー)
    // 曲線の窓の表示範囲 (Ctrl+ホイールで拡大したとき。拡大していなければ曲線に合わせて自動)
    bool curve_zoomed = false;
    float curve_x0 = 0.0f, curve_x1 = 1.0f, curve_y0 = -0.25f, curve_y1 = 1.25f;
    ImVec2 curve_drag_from{0.0f, 0.0f};  // ドラッグを始めたときの点の位置 (Shift で縦か横に固定するため)
    bool curve_hovered = false;          // 曲線の窓の上 (Alt を本体のメニューに渡さないため)

    // ダイアログの文字 (メディアオブジェクトが最後に描いた値)
    TextLook look;
    bool has_look = false;
    std::uint64_t look_version = 0;
    History history;
    bool request_shapes = true;  // 形を頼み直す
    bool pending_commit = false;
    bool view_drag_changed = false;
    bool wheel_pending = false;
    std::chrono::steady_clock::time_point wheel_deadline{};
    bool live_update = false;  // ドラッグ中も本体に反映
    bool wheel_lens = false;   // ホイール: false = カメラ位置 (近づく・離れる) / true = レンズ (画角)。Ctrl で逆
    bool lens_keep_size = true;  // 画角を変えても注視点の面の大きさを保つ (レンズ。視点を前後に動かす)
    bool view_host_camera = false;  // 視点を本体のカメラにする (本体のカメラ制御と連携しているとき)
    bool block_context_menu = false;  // 右クリックで本体の窓のメニューを出さない (項目・視点・曲線の上)
    ImVec2 view_min{}, view_max{};    // 視点の区画 (窓の中の座標)。ここでの右クリックは本体のメニューに渡さない
    bool right_down_in_view = false;  // 右ボタンを視点の中で押した (外で離しても本体のメニューに渡さない)
    std::chrono::steady_clock::time_point last_live{};
    bool interacting = false;

    // 本体のオブジェクト
    OBJECT_HANDLE object = nullptr;      // 開いているシーンを描いているオブジェクト (内部データを書き換える先)
    OBJECT_HANDLE focus = nullptr;       // 選択中のオブジェクト
    bool focus_is_ours = false;
    std::string focus_data;              // 選択中のオブジェクトの「シーンデータ」
    int edit_state = EDIT_HANDLE::EDIT_STATE_EDIT;
    std::wstring status;

    // 選択
    Selection sel = Selection::None;
    std::string sel_id;

    int extra_frames = 2;  // 入力の後に描く回数 (ImGui はホバーなどの反映に 1〜2 フレーム要る)
    bool in_frame = false;  // ImGui のフレームの途中
    bool live_push = false;
    std::vector<std::function<void()>> deferred;  // フレームの外で行う処理
};
Editor g;

//---------------------------------------------------------------------
//	小物
//---------------------------------------------------------------------
std::string u8(const std::wstring& s) { return to_utf8(s); }

void request_frame() {
    g.extra_frames = std::max(g.extra_frames, 2);
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}


// フレームを描き終えてから行う (WM_APP_DEFERRED)
void later(std::function<void()> fn) { g.deferred.push_back(std::move(fn)); }

// 画面で編集するカメラ (その瞬間のシーンの)
Camera* edit_camera() {
    for (Camera& c : g.eval.cameras) {
        if (c.id == g.eval.active_camera) return &c;
    }
    return g.eval.cameras.empty() ? nullptr : &g.eval.cameras.front();
}

//---------------------------------------------------------------------
//	時間
//---------------------------------------------------------------------
double edit_fps() {
    const double fps = g.has_host_time ? g.host_time.fps : g.scene.settings.fps;
    return fps > 0.0 ? fps : 60.0;
}
// 同じ時間とみなす幅 (半フレーム)
double key_tolerance() { return 0.5 / edit_fps(); }
// フレームの境目に合わせる
double snap_time(double t) { return std::max(std::round(t * edit_fps()) / edit_fps(), 0.0); }

// 本体の「コントロール1〜4」の値 (まだ本体が描いていなければ、シーンの既定値)
std::span<const float> host_controls() {
    if (!g.has_host_time) return {};
    const std::size_t n = std::min(g.scene.controls.size(), kControlCount);
    return std::span<const float>(g.host_time.controls.data(), n);
}

// その瞬間のシーンを作り直す
void refresh_eval() { g.eval = evaluate(g.scene, g.time, host_controls()); }

// メディアオブジェクトが描いた時間を読む (本体のカーソルが動いた・再生中)
void refresh_host_time() {
    ObjectTime t;
    std::uint64_t version = 0;
    if (!g.object || !find_object_time(g.object, t, version)) return;
    if (g.has_host_time && version == g.host_time_version) return;
    g.host_time = t;
    g.host_time_version = version;
    g.has_host_time = true;
    if (!g.scrubbing && !g.seek_pending && !g.playing) g.time = t.scene_time;
    g.view_dirty = true;
}

//---------------------------------------------------------------------
//	本体とのやり取り
//---------------------------------------------------------------------
// 本体の現在のシーンの設定 (新しいシーン用)
Settings host_settings() {
    Settings s;
    if (state().edit && state().edit->get_edit_info) {
        EDIT_INFO info{};
        state().edit->get_edit_info(&info, static_cast<int>(sizeof(info)));
        s = settings_from_edit_info(info);
    }
    return s;
}

// 選択中のオブジェクトを調べ直す
void refresh_focus() {
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_read_section_param) return;
    struct Param {
        OBJECT_HANDLE focus = nullptr;
        bool ours = false;
        std::string data;
    } p;
    edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        q.focus = es->get_focus_object ? es->get_focus_object() : nullptr;
        if (!q.focus || !es->find_effect) return;
        EFFECT_HANDLE effect = es->find_effect(q.focus, kFilterName);
        q.ours = effect != nullptr;
        if (effect && es->get_effect_item_value) {
            if (const char* v = es->get_effect_item_value(effect, kItemSceneData)) q.data = v;
        }
    });
    g.focus = p.focus;
    g.focus_is_ours = p.ours;
    g.focus_data = std::move(p.data);
    if (edit->get_edit_state) g.edit_state = edit->get_edit_state();
}

// このオブジェクトを描き直させる (内部データの版を変える。本体の Undo に 1 つ積まれる)
bool bump_host_revision() {
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_edit_section_param || !g.object) return false;
    struct Param {
        OBJECT_HANDLE object = nullptr;
        bool ok = false;
    } p;
    p.object = g.object;
    const bool called = edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
        if (!effect || !es->set_effect_data_value) return;
        InternalData d;
        if (es->get_effect_data_value) es->get_effect_data_value(effect, kItemInternal, &d, static_cast<int>(sizeof(d)));
        d.version = 1;
        ++d.revision;
        q.ok = es->set_effect_data_value(effect, kItemInternal, &d, static_cast<int>(sizeof(d)));
    });
    return called && p.ok;
}

// 本体が持つフォント (本体のフォントフォルダの分を含む) を、裏のスレッドで使えるように覚える
void remember_scene_fonts() {
    EDIT_HANDLE* edit = state().edit;
    if (!g.glyphs || !edit || !edit->call_read_section_param) return;
    std::vector<std::string> wanted;
    if (g.has_look && !g.look.text.font.empty() && !g.glyphs->knows_font(g.look.text.font)) {
        wanted.push_back(g.look.text.font);
    }
    // 制御文字 <s…,フォント> のフォントも
    if (g.has_look) {
        for (const text3d::RichStyle& st : text3d::parse_control_tags(utf8_to_utf32(g.look.text.string)).styles) {
            if (!st.font.empty() && !g.glyphs->knows_font(st.font) &&
                std::find(wanted.begin(), wanted.end(), st.font) == wanted.end()) {
                wanted.push_back(st.font);
            }
        }
    }
    if (wanted.empty()) return;
    struct Param {
        std::vector<std::string>* names;
        DWriteGlyphFactory* glyphs;
    } p{&wanted, g.glyphs.get()};
    edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        if (!es->get_font) return;
        for (const std::string& n : *q.names) {
            const std::wstring w = from_utf8(n);
            q.glyphs->remember_font(n, es->get_font(w.c_str()));
        }
    });
}

//---------------------------------------------------------------------
//	シーンを開く・保存する・確定する
//---------------------------------------------------------------------
void close_document() {
    if (g.has_doc && g.object) SceneStore::instance().release(g.object);
    g.has_doc = false;
    g.loaded_data.clear();
    g.scene = Scene{};
    g.committed = Scene{};
    g.history.clear();
    g.has_host_time = false;
    g.host_time_version = 0;
    g.time = 0.0;
    g.playing = false;
    g.key_target.clear();
    g.key_index = -1;
    g.view_dirty = true;
}

void select_first() {
    g.sel = Selection::Text;
    g.sel_id.clear();
}

// ダイアログの文字を読み直す。変わっていれば描き直す
void refresh_look() {
    TextLook look;
    std::uint64_t version = 0;
    if (!g.object || !find_text_look(g.object, look, version)) {
        if (g.has_look) {
            g.has_look = false;
            g.request_shapes = true;
            g.view_dirty = true;
        }
        return;
    }
    if (g.has_look && version == g.look_version) return;
    g.look = std::move(look);
    g.look_version = version;
    g.has_look = true;
    remember_scene_fonts();
    g.request_shapes = true;
    g.view_dirty = true;
}

// 描くシーン: シーン (文字以外) + ダイアログの文字。まだ本体が描いていなければ文字なし
bool showing_host_camera() { return g.view_host_camera && g.has_host_time && g.host_time.host_camera.valid; }

// ダイアログの文字アニメ・自動のシャインを、エディタの時間に合わせ直した見た目。
// 本体が知らせた見た目は本体のカーソルの時間で進み具合が決まっているので、エディタ内の再生では
// エディタの時間 → オブジェクトの時間に直して決め直す (時間の指定が直接指定なら直せないのでそのまま)
TextLook look_at_editor_time() {
    TextLook look = g.look;
    if (!g.has_host_time) return look;
    const ObjectTime& h = g.host_time;
    if (!(h.object_total > 0.0)) return look;  // 古い知らせ (長さなし)
    const std::optional<double> ot =
        object_time_for_scene_time(h.mode, g.time, h.offset, h.speed, g.scene.settings.duration, h.object_time);
    if (!ot) return look;
    resolve_text_anim(look, *ot, h.object_total);
    resolve_shine_time(look, *ot);
    return look;
}

void update_shown() {
    const Scene at = evaluate(g.scene, g.time, host_controls());
    if (g.has_look) {
        g.shown = compose_text_scene(at, look_at_editor_time());
        apply_text_animators(g.scene, g.time, g.shown);  // エディタの文字アニメはエディタの時間で動く
    } else {
        g.shown = at;
        // ダイアログの文字がまだ届いていない: その項目 (中身なし) だけ外す。エディタで足した文字は描く
        std::erase_if(g.shown.objects, [](const Object& o) { return o.id == kTextObjectId; });
    }
    if (showing_host_camera()) {
        // 本体が最後に描いたときのカメラで見る (本体のカーソルの時間のカメラ)
        if (g.shown.cameras.empty()) {
            Camera c;
            c.id = "host";
            g.shown.cameras.push_back(c);
            g.shown.active_camera = c.id;
        }
        Camera* active = nullptr;
        for (Camera& c : g.shown.cameras) {
            if (c.id == g.shown.active_camera) active = &c;
        }
        if (!active) active = &g.shown.cameras.front();
        apply_linked_camera(g.host_time.host_camera, *active);
    }
}

// このオブジェクトを本体のカメラ制御の対象から外す (本体のカメラで 2 回写されないように。本体の Undo に積まれる)
void clear_camera_target() {
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_edit_section_param || !g.object) return;
    struct Param {
        OBJECT_HANDLE object;
        bool ok = false;
    } p{g.object};
    const bool called = edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        if (!es->set_object_flag) return;
        es->set_object_flag(q.object, OBJECT_FLAG_TYPE::ENABLE_CAMERA, false);
        q.ok = true;
    });
    if (!called || !p.ok) g.status = L"カメラ制御の対象を外せません (再生・出力中?)";
}

// ダイアログの選択項目を書き換える (本体の Undo に積まれ、オブジェクトが描き直される)
void write_dialog_select(const wchar_t* item, int value) {
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_edit_section_param || !g.object) return;
    struct Param {
        OBJECT_HANDLE object;
        const wchar_t* item;
        int value;
        bool ok = false;
    } p{g.object, item, value};
    const bool called = edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
        if (!effect || !es->set_effect_item_value) return;
        const char* current = es->get_effect_item_value ? es->get_effect_item_value(effect, q.item) : nullptr;
        const std::string v = select_item_value(q.item, q.value, current);
        q.ok = es->set_effect_item_value(effect, q.item, v.c_str());
    });
    if (!called || !p.ok) {
        g.status = std::wstring(L"本体のダイアログを書き換えられません (再生・出力中?): ") + item;
    } else {
        g.status.clear();
    }
}

// 「シーンデータ」の中身 → 編集中のシーン
Scene scene_of_data(const std::string& data) {
    std::string error;
    Scene s = scene_from_item_data(data.c_str(), host_settings(), error);
    if (!error.empty()) {
        g.status = L"シーンデータを読めません (既定のシーンにしました): " + from_utf8(error);
        log_warn(L"[scene3d] " + g.status);
    }
    return s;
}

// オブジェクトのシーンを開く (data = そのオブジェクトの「シーンデータ」)
void open_document(OBJECT_HANDLE object, const std::string& data) {
    if (g.has_doc && g.object == object) {
        if (data == g.loaded_data) return;
        // 本体の Undo などで外から変わった: 読み直す (エディタの履歴は残す)
        g.scene = scene_of_data(data);
        g.committed = g.scene;
        g.loaded_data = data;
        g.request_shapes = true;
        g.view_dirty = true;
        return;
    }
    close_document();
    g.status.clear();
    g.has_doc = true;
    g.object = object;
    g.scene = scene_of_data(data);
    g.committed = g.scene;
    g.loaded_data = data;
    select_first();
    g.has_look = false;
    refresh_look();
    refresh_host_time();
    g.request_shapes = true;
    g.view_dirty = true;
}

// 「シーンデータ」を書き換える (本体の Undo に積まれ、オブジェクトが描き直される)
bool write_scene_data(const std::string& data) {
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_edit_section_param || !g.object) return false;
    struct Param {
        OBJECT_HANDLE object;
        const std::string* data;
        bool ok = false;
        bool same = true;
    } p{g.object, &data};
    const bool called = edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
        if (!effect || !es->set_effect_item_value) return;
        q.ok = es->set_effect_item_value(effect, kItemSceneData, q.data->c_str());
        // 書いた値がそのまま読み戻せるか (文字列の項目の長さや文字の制限が分からないため確かめる)
        if (q.ok && es->get_effect_item_value) {
            const char* back = es->get_effect_item_value(effect, kItemSceneData);
            q.same = back && *q.data == back;
        }
    });
    if (called && p.ok && !p.same) {
        log_warn(L"[scene3d] シーンデータが書いたとおりに保存されていません (長さ " + std::to_wstring(data.size()) +
                 L" バイト)。この表示が出たら教えてください");
    }
    return called && p.ok;
}

// 本体へ今の中身を渡す (live: ドラッグ中の途中経過。「シーンデータ」は書き換えない)
void push_to_host(bool live) {
    if (!g.object) return;
    if (live) {
        SceneStore::instance().publish(g.object, std::make_shared<const Scene>(g.scene));
        bump_host_revision();
        return;
    }
    const std::string data = write_scene_compact(g.scene);
    const bool unchanged = data == g.loaded_data;
    const bool had_live = SceneStore::instance().get(g.object).scene != nullptr;
    const bool written = unchanged || write_scene_data(data);
    if (written) {
        g.loaded_data = data;
        SceneStore::instance().release(g.object);
        // 値は同じだがドラッグ中に途中のシーンを送っていた: 本体を項目の中身に戻して描き直させる
        if (unchanged && had_live) bump_host_revision();
        g.status.clear();
    } else {
        g.status = g.edit_state == EDIT_HANDLE::EDIT_STATE_EDIT
                       ? L"本体へ反映できませんでした (オブジェクトが消えた?)"
                       : L"再生・出力中は本体へ反映できません (止めると反映します)";
    }
}

// 1 つの操作を確定する: 元に戻すの履歴に積み、保存し、本体に描き直させる
void commit() {
    if (!g.has_doc) return;
    g.history.commit(g.committed);
    g.committed = g.scene;
    remember_scene_fonts();
    push_to_host(false);
}

void undo() {
    if (!g.has_doc || !g.history.undo(g.scene)) return;
    g.committed = g.scene;
    g.request_shapes = true;
    g.view_dirty = true;
    push_to_host(false);
}

void redo() {
    if (!g.has_doc || !g.history.redo(g.scene)) return;
    g.committed = g.scene;
    g.request_shapes = true;
    g.view_dirty = true;
    push_to_host(false);
}

// 選択中のオブジェクトが変わった・「エディタで開く」が押された・本体で何か変わった: そのシーンを開く
// 置いたばかりの 3Dシーン を「カメラ制御の対象」から外す (本体のカメラは「3Dシーンのカメラ」効果で受け取るため。
// 対象のままだと二重にかかる)。SDK に登録時の既定を決める項目が無いので、初めて選ばれたときに一度だけ
// set_object_flag で外す。目印は内部データの flags。シーンデータが空で一度も描き直させていない (revision 0) ものだけ
// = 古いプロジェクトの使っているオブジェクトは変えない。本体の Undo で戻されたら、このセッションではもうかけない
void apply_new_object_defaults(OBJECT_HANDLE object, const std::string& data) {
    static std::unordered_set<std::int64_t> applied;  // このセッションでかけたオブジェクト ID
    EDIT_HANDLE* edit = state().edit;
    if (!object || !data.empty() || !edit || !edit->call_read_section_param || !edit->call_edit_section_param) return;
    struct Param {
        OBJECT_HANDLE object;
        std::int64_t id = 0;
        bool fresh = false;
        bool done = false;
    } p{object};
    edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
        if (!effect || !es->get_effect_data_value) return;
        if (es->get_object_id) q.id = es->get_object_id(q.object);
        InternalData d;
        if (!es->get_effect_data_value(effect, kItemInternal, &d, static_cast<int>(sizeof(d)))) d = InternalData{};
        q.fresh = d.revision == 0 && (d.flags & kInternalFlagDefaultsApplied) == 0;
    });
    if (!p.fresh || p.id == 0 || applied.count(p.id)) return;
    applied.insert(p.id);
    edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
        if (!effect || !es->set_effect_data_value || !es->set_object_flag) return;
        InternalData d;
        if (es->get_effect_data_value) es->get_effect_data_value(effect, kItemInternal, &d, static_cast<int>(sizeof(d)));
        d.version = 1;
        d.flags |= kInternalFlagDefaultsApplied;
        es->set_object_flag(q.object, OBJECT_FLAG_TYPE::ENABLE_CAMERA, false);
        q.done = es->set_effect_data_value(effect, kItemInternal, &d, static_cast<int>(sizeof(d)));
    });
    if (p.done) log_info(L"[scene3d] 置いた 3Dシーン をカメラ制御の対象から外しました");
}

void follow_focus(bool forced, OBJECT_HANDLE forced_object) {
    refresh_focus();
    if (forced && forced_object && forced_object != g.focus) {
        // ボタンから: 選択がまだ移っていなくても、押されたオブジェクトを開く
        g.focus = forced_object;
        g.focus_is_ours = true;
        g.focus_data.clear();
        EDIT_HANDLE* edit = state().edit;
        if (edit && edit->call_read_section_param) {
            struct Param {
                OBJECT_HANDLE object;
                std::string data;
            } p{forced_object, {}};
            edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
                auto& q = *static_cast<Param*>(param);
                EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
                if (effect && es->get_effect_item_value) {
                    if (const char* v = es->get_effect_item_value(effect, kItemSceneData)) q.data = v;
                }
            });
            g.focus_data = std::move(p.data);
        }
    }
    if (g.focus && g.focus_is_ours) {
        apply_new_object_defaults(g.focus, g.focus_data);
        open_document(g.focus, g.focus_data);
    }
    request_frame();
}

//---------------------------------------------------------------------
//	D3D11 と ImGui の用意
//---------------------------------------------------------------------
bool ensure_device() {
    if (g.swap_chain) return true;
    if (!g.device_error.empty()) return false;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                   static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &g.device, nullptr,
                                   &g.context);
    if (FAILED(hr)) {
        // GPU が無い PC 向けに WARP (CPU) で作る
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                               static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &g.device, nullptr,
                               &g.context);
    }
    if (FAILED(hr)) {
        g.device_error = format(L"D3D11CreateDevice 失敗 hr=0x%08lX", static_cast<unsigned long>(hr));
        log_warn(L"[scene3d] " + g.device_error);
        return false;
    }
    ComPtr<IDXGIDevice> dxgi_device;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    hr = g.device.As(&dxgi_device);
    if (SUCCEEDED(hr)) hr = dxgi_device->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(IID_PPV_ARGS(&factory));
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    if (SUCCEEDED(hr)) hr = factory->CreateSwapChainForHwnd(g.device.Get(), g.hwnd, &desc, nullptr, nullptr, &g.swap_chain);
    if (FAILED(hr)) {
        g.device_error = format(L"スワップチェーン作成 失敗 hr=0x%08lX", static_cast<unsigned long>(hr));
        log_warn(L"[scene3d] " + g.device_error);
        g.device.Reset();
        g.context.Reset();
        return false;
    }
    return true;
}

void add_japanese_font(ImGuiIO& io) {
    wchar_t windir[MAX_PATH] = {};
    GetWindowsDirectoryW(windir, MAX_PATH);
    const std::wstring fonts = std::wstring(windir) + L"\\Fonts\\";
    for (const wchar_t* name : {L"YuGothM.ttc", L"meiryo.ttc", L"msgothic.ttc"}) {
        const std::wstring path = fonts + name;
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        if (io.Fonts->AddFontFromFileTTF(u8(path).c_str(), 16.0f)) return;
    }
    io.Fonts->AddFontDefault();
    log_warn(L"[scene3d] 日本語のフォントが見つからないため、エディタの日本語が表示できません");
}

bool ensure_imgui() {
    if (g.imgui_ready) return true;
    if (!ensure_device()) return false;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // 画面の配置は保存しない
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();
    const float dpi = ImGui_ImplWin32_GetDpiScaleForHwnd(g.hwnd);
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScaleAllSizes(dpi);
    style.FontScaleDpi = dpi;
    add_japanese_font(io);
    ImGui_ImplWin32_Init(g.hwnd);
    ImGui_ImplDX11_Init(g.device.Get(), g.context.Get());
    g.imgui_ready = true;
    return true;
}

void ensure_back_buffer() {
    RECT rc{};
    GetClientRect(g.hwnd, &rc);
    const UINT w = static_cast<UINT>(std::max<LONG>(rc.right - rc.left, 1));
    const UINT h = static_cast<UINT>(std::max<LONG>(rc.bottom - rc.top, 1));
    DXGI_SWAP_CHAIN_DESC1 desc{};
    g.swap_chain->GetDesc1(&desc);
    if (g.back_rtv && desc.Width == w && desc.Height == h) return;
    g.back_rtv.Reset();
    if (desc.Width != w || desc.Height != h) g.swap_chain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0);
    ComPtr<ID3D11Texture2D> back;
    if (SUCCEEDED(g.swap_chain->GetBuffer(0, IID_PPV_ARGS(&back)))) {
        g.device->CreateRenderTargetView(back.Get(), nullptr, &g.back_rtv);
    }
}

bool ensure_view_texture(int w, int h) {
    w = std::clamp(w, 1, kMaxViewportSize);
    h = std::clamp(h, 1, kMaxViewportSize);
    if (g.view_tex && g.view_w == w && g.view_h == h) return true;
    g.view_tex.Reset();
    g.view_srv.Reset();
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(w);
    td.Height = static_cast<UINT>(h);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g.device->CreateTexture2D(&td, nullptr, &g.view_tex))) return false;
    if (FAILED(g.device->CreateShaderResourceView(g.view_tex.Get(), nullptr, &g.view_srv))) {
        g.view_tex.Reset();
        return false;
    }
    g.view_w = w;
    g.view_h = h;
    g.view_dirty = true;
    return true;
}

void render_view() {
    if (!g.view_dirty || !g.view_tex || !g.has_doc) return;
    g.view_dirty = false;
    const auto t0 = std::chrono::steady_clock::now();
    SceneRenderInput in;
    in.scene = &g.shown;
    in.owner = &g;
    in.quality = g.shown.render.preview;
    in.quality.ssaa = 1;  // エディタは表示の大きさで描くので、高品質の縮小はしない
    in.guard = text3d::win::StateGuard::Manual;  // 自前のデバイスなので軽い方で
    in.shape_of = [](const Object& o) { return g.worker ? g.worker->shape(o.id) : nullptr; };
    SceneRenderReport report;
    if (!g.renderer.render(g.view_tex.Get(), in, report)) {
        g.status = L"描画に失敗: " + report.render.error;
    }
    g.view_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

//---------------------------------------------------------------------
//	画面: 編集の確定の見張り
//---------------------------------------------------------------------
// 直前の項目を見る。changed: 値が変わった。shape: 形を変える値 (ドラッグ中は粗い形で描く)
void track(bool changed) {
    if (changed) {
        g.request_shapes = true;
        g.view_dirty = true;
        g.edited = true;
    }
    // ドラッグ・入力欄は離したとき、コンボ・チェック・ボタンは押したときに確定
    if (ImGui::IsItemDeactivatedAfterEdit() || (changed && !ImGui::IsItemActive())) g.pending_commit = true;
}

bool drag_float(const char* label, float* v, float speed, float lo, float hi, const char* fmt = "%.1f") {
    const bool c = ImGui::DragFloat(label, v, speed, lo, hi, fmt, lo < hi ? ImGuiSliderFlags_AlwaysClamp : 0);
    track(c);
    return c;
}

bool drag_vec3(const char* label, Vec3* v, float speed, const char* fmt = "%.1f") {
    float a[3] = {v->x, v->y, v->z};
    const bool c = ImGui::DragFloat3(label, a, speed, 0.0f, 0.0f, fmt);
    if (c) *v = {a[0], a[1], a[2]};
    track(c);
    return c;
}

template <typename Enum>
bool combo_enum(const char* label, Enum* value, const char* const* names, int count) {
    int cur = std::clamp(static_cast<int>(*value), 0, count - 1);
    bool changed = false;
    if (ImGui::BeginCombo(label, names[cur])) {
        for (int i = 0; i < count; ++i) {
            if (ImGui::Selectable(names[i], i == cur) && i != cur) {
                *value = static_cast<Enum>(i);
                changed = true;
                track(true);
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

//---------------------------------------------------------------------
//	画面: キーのボタン
//---------------------------------------------------------------------
// target のどれかの成分がコントロールに結び付いているか (1 から始まるコントロールの番号。無ければ 0)
int bound_control(const std::string& target) {
    for (std::size_t c = 0; c < g.scene.controls.size(); ++c) {
        for (const ControlBinding& b : g.scene.controls[c].bindings) {
            if (b.target == target) return static_cast<int>(c) + 1;
        }
    }
    return 0;
}

void draw_diamond(ImDrawList* dl, ImVec2 c, float r, ImU32 col, bool filled) {
    const ImVec2 p[4] = {ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y)};
    if (filled) {
        dl->AddQuadFilled(p[0], p[1], p[2], p[3], col);
    } else {
        dl->AddQuad(p[0], p[1], p[2], p[3], col, 1.5f);
    }
}

// 項目の左の ◇ / ◆。押すと今の時間にキーを打つ (キーがあれば消す)。
//   灰色の ◇: アニメしていない / 黄色の ◇: アニメしているが今の時間にキーが無い / 黄色の ◆: 今の時間にキーがある
void key_button(const std::string& target) {
    const float sz = ImGui::GetFrameHeight();
    ImGui::PushID(target.c_str());
    ImGui::InvisibleButton("##key", ImVec2(sz * 0.8f, sz));
    const bool hovered = ImGui::IsItemHovered();
    const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    const ImVec2 c((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f);
    const Track* tr = find_track(g.scene, target);
    const int key = tr ? find_key(*tr, g.time, key_tolerance()) : -1;
    const int control = bound_control(target);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (control > 0) {
        char buf[8];
        std::snprintf(buf, sizeof(buf), "C%d", control);
        const ImVec2 ts = ImGui::CalcTextSize(buf);
        dl->AddText(ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), IM_COL32(120, 200, 255, 255), buf);
        ImGui::SetItemTooltip("コントロール%d で動かしています (「コントロール」で外せます)", control);
    } else {
        ImU32 col = tr ? IM_COL32(255, 200, 60, 255) : IM_COL32(140, 140, 140, 255);
        if (hovered) col = tr ? IM_COL32(255, 230, 140, 255) : IM_COL32(220, 220, 220, 255);
        draw_diamond(dl, c, sz * 0.26f, col, key >= 0);
        ImGui::SetItemTooltip(key >= 0 ? "今の時間のキーを消す" : tr ? "今の時間にキーを打つ" : "今の時間にキーを打ってアニメさせる");
        if (clicked) {
            if (key >= 0) {
                remove_key(g.scene, target, key);
            } else {
                const std::vector<float> v = read_property(g.eval, target);
                set_key(g.scene, target, snap_time(g.time), v, key_tolerance());
            }
            g.view_dirty = true;
            g.request_shapes = true;
            g.pending_commit = true;
        }
    }
    ImGui::PopID();
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
}

// キーのボタンの分の空き (キーを打てない項目を揃える)
void key_space() {
    ImGui::Dummy(ImVec2(ImGui::GetFrameHeight() * 0.8f, ImGui::GetFrameHeight()));
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
}

bool drag_float_key(const char* label, float* v, float speed, float lo, float hi, const char* fmt,
                    const std::string& target) {
    key_button(target);
    ImGui::BeginDisabled(bound_control(target) > 0);
    const bool c = drag_float(label, v, speed, lo, hi, fmt);
    ImGui::EndDisabled();
    return c;
}

// 色 (表示の色 0〜1) の選択。キーも打てる
bool color_edit_key(const char* label, Vec3* v, const std::string& target) {
    key_button(target);
    ImGui::BeginDisabled(bound_control(target) > 0);
    float rgb[3] = {v->x, v->y, v->z};
    const bool c = ImGui::ColorEdit3(label, rgb, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_PickerHueWheel);
    if (c) *v = {rgb[0], rgb[1], rgb[2]};
    ImGui::EndDisabled();
    track(c);
    return c;
}

bool drag_vec3_key(const char* label, Vec3* v, float speed, const std::string& target) {
    key_button(target);
    ImGui::BeginDisabled(bound_control(target) > 0);
    const bool c = drag_vec3(label, v, speed);
    ImGui::EndDisabled();
    return c;
}

//---------------------------------------------------------------------
//	画面: 左 (一覧)
//---------------------------------------------------------------------
void draw_outliner() {
    ImGui::SeparatorText("このオブジェクト");
    if (ImGui::Selectable("文字", g.sel == Selection::Text)) g.sel = Selection::Text;
    if (ImGui::Selectable("文字アニメ", g.sel == Selection::TextAnim)) g.sel = Selection::TextAnim;
    ImGui::SeparatorText("シーン");
    if (ImGui::Selectable("カメラ", g.sel == Selection::Camera)) g.sel = Selection::Camera;
    if (ImGui::Selectable("ライティング", g.sel == Selection::Lighting)) g.sel = Selection::Lighting;
    if (ImGui::Selectable("環境", g.sel == Selection::Environment)) g.sel = Selection::Environment;
    if (ImGui::Selectable("効果", g.sel == Selection::Effects)) g.sel = Selection::Effects;
    if (ImGui::Selectable("コントロール", g.sel == Selection::Controls)) g.sel = Selection::Controls;
    if (ImGui::Selectable("設定", g.sel == Selection::Settings)) g.sel = Selection::Settings;
}

//---------------------------------------------------------------------
//	画面: 右 (設定)
//---------------------------------------------------------------------
// ダイアログの選択項目と同じ一覧から選び、選んだらダイアログへ書き戻す
void dialog_combo(const char* label, const wchar_t* item, int current, const std::vector<SelectChoice>& list,
                  const std::function<void(int)>& apply_local) {
    const char* preview = "?";
    for (const SelectChoice& c : list) {
        if (c.value == current) preview = c.label.c_str();
    }
    if (ImGui::BeginCombo(label, preview)) {
        for (const SelectChoice& c : list) {
            if (ImGui::Selectable(c.label.c_str(), c.value == current) && c.value != current) {
                apply_local(c.value);  // 本体が描き直すまでの間もエディタはすぐ変える
                g.request_shapes = true;
                g.view_dirty = true;
                const int v = c.value;
                later([item, v] { write_dialog_select(item, v); });
            }
        }
        ImGui::EndCombo();
    }
}

void draw_text_inspector() {
    ImGui::TextWrapped("テキスト・フォント・形・縁取り・配置は、本体のオブジェクトのダイアログで変えます。");
    if (!g.has_look) {
        ImGui::Spacing();
        ImGui::TextDisabled("本体のプレビューにこのオブジェクトが一度表示されると、ここに文字が出ます。");
        return;
    }
    TextLook& l = g.look;
    ImGui::SeparatorText("文字");
    ImGui::TextWrapped("%s", l.text.string.empty() ? "(空)" : l.text.string.c_str());
    ImGui::TextDisabled("%s / サイズ %.1f / 奥行き %.1f / 縁取り %d 本", l.text.font.c_str(), static_cast<double>(l.text.size),
                        static_cast<double>(l.text.depth), l.border_count);

    ImGui::SeparatorText("ダイアログと共通");
    static const std::vector<SelectChoice> materials = material_choices();
    static const std::vector<SelectChoice> profiles = bevel_profile_choices();
    dialog_combo("文字の質感", kItemMaterial, static_cast<int>(l.face_material), materials, [](int v) {
        g.look.face_material = static_cast<text3d::MaterialPreset>(v);
        g.look.side_material = g.look.face_material;
    });
    dialog_combo("ベベルの形", kItemBevelProfile, bevel_profile_dialog_value(l.bevel.profile), profiles,
                 [](int v) { g.look.bevel.profile = bevel_profile_from_dialog(v); });
    static const std::vector<SelectChoice> notches = bevel_notch_choices();
    dialog_combo("ベベルのくびれ", kItemBevelNotch, static_cast<int>(l.bevel.notch), notches, [](int v) {
        g.look.bevel.notch = v == static_cast<int>(text3d::BevelNotch::Sharp) ? text3d::BevelNotch::Sharp
                                                                              : text3d::BevelNotch::Round;
    });
    ImGui::TextDisabled("ここで変えると本体のダイアログも変わります (本体の「元に戻す」で戻せます)");
}

// 本体のカメラ制御との連携の状態
void draw_host_camera_section() {
    ImGui::SeparatorText("本体のカメラ制御");
    if (!g.has_host_time) {
        ImGui::TextDisabled("本体がまだこのオブジェクトを描いていません");
        return;
    }
    const ObjectTime& h = g.host_time;
    if (!h.link_camera) {
        ImGui::TextDisabled("ダイアログの「本体のカメラに合わせる」がオフです");
    } else if (h.host_camera.valid) {
        ImGui::TextUnformatted("本体のカメラで描いています");
        ImGui::TextDisabled("本体の画角 %.1f 度・傾き %.1f 度", static_cast<double>(h.host_camera.fov),
                            static_cast<double>(h.host_camera.roll));
    } else {
        ImGui::TextWrapped("本体のカメラに合わせるには、カメラ制御に「3Dシーンのカメラ」(カメラ効果) を付けてください");
    }
    ImGui::BeginDisabled(!h.host_camera.valid);
    if (ImGui::Checkbox("視点を本体のカメラにする", &g.view_host_camera)) g.view_dirty = true;
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("本体のカーソルの時間のカメラで見ます。その間はマウスでカメラを動かせません");
    if (h.host_camera.valid && h.camera_mode == static_cast<int>(CAMERA_MODE::ON)) {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "このオブジェクトがカメラ制御の対象なので、2 回写されます");
        if (ImGui::Button("カメラ制御の対象から外す")) later([] { clear_camera_target(); });
    }
}

void draw_camera_inspector() {
    Camera* c = edit_camera();
    if (!c) {
        if (ImGui::Button("カメラを作る")) {
            Camera cam;
            cam.id = make_unique_id(g.eval, "c");
            cam.name = "カメラ";
            g.eval.cameras.push_back(cam);
            g.eval.active_camera = cam.id;
            track(true);
        }
        return;
    }
    key_space();
    track(ImGui::InputText("名前", &c->name));
    const std::string id = c->id;
    drag_vec3_key("位置", &c->position, 1.0f, id + ".position");
    drag_vec3_key("注視点", &c->target, 1.0f, id + ".target");
    const float fov_before = c->fov;
    if (drag_float_key("画角 (縦、度)", &c->fov, 0.1f, 1.0f, 170.0f, "%.1f", id + ".fov") && g.lens_keep_size) {
        // レンズ: 注視点の大きさを保って、遠近の強さだけ変える (広げると近づいて遠近が強くなる)
        c->position = dolly_zoom_eye(c->position, c->target, fov_before, c->fov);
    }
    ImGui::SetItemTooltip(g.lens_keep_size ? "大きくすると広角 (遠近が強い)。注視点の大きさは保ちます (カメラ位置が前後に動きます)"
                                           : "大きくすると広角。カメラ位置はそのままなので、絵が小さくなります");
    drag_float_key("傾き (度)", &c->roll, 0.1f, -180.0f, 180.0f, "%.1f", id + ".roll");
    ImGui::SetItemTooltip("視線のまわりに回します。正で絵が時計回りに回ります");
    key_space();
    ImGui::Checkbox("画角を変えても大きさを保つ (レンズ)", &g.lens_keep_size);
    key_space();
    int wheel = g.wheel_lens ? 1 : 0;
    const char* const wheel_names[] = {"カメラ位置", "レンズ (画角)"};
    if (ImGui::Combo("ホイール", &wheel, wheel_names, 2)) g.wheel_lens = wheel == 1;
    ImGui::SetItemTooltip("視点の上でホイールを回したときの動き。Ctrl を押しながら回すと、もう一方になります。\n"
                          "レンズは注視点の大きさを保って画角を変えます");
    ImGui::SeparatorText("被写界深度 (ピントとぼけ)");
    drag_float_key("ぼけの強さ (px)", &c->aperture, 0.1f, 0.0f, text3d::kDofMaxBlur, "%.1f", id + ".aperture");
    ImGui::SetItemTooltip("一番ぼけた所のぼけの半径 (出力の px)。0 なら被写界深度なし");
    ImGui::BeginDisabled(c->aperture <= 0.0f);
    drag_float_key("ピントの距離", &c->focus, 1.0f, 0.0f, 100000.0f, "%.0f", id + ".focus");
    ImGui::SetItemTooltip("カメラからピントが合う所までの距離。0 なら注視点に合わせます");
    if (c->focus <= 0.0f) {
        ImGui::SameLine();
        ImGui::TextDisabled("(注視点)");
    }
    drag_float_key("ピントの幅", &c->focus_range, 0.5f, 0.0f, 100000.0f, "%.0f", id + ".focus_range");
    ImGui::SetItemTooltip("ピントが合っている奥行きの幅。この中はぼけません");
    drag_float_key("ぼけきるまで", &c->focus_falloff, 1.0f, 0.0f, 100000.0f, "%.0f", id + ".focus_falloff");
    ImGui::SetItemTooltip("ピントの幅の端から、一番ぼけるまでの奥行き。0 なら幅の外はすぐぼけます");
    key_space();
    if (ImGui::Button("ピントを注視点に")) {
        c->focus = 0.0f;
        track(true);
    }
    ImGui::EndDisabled();
    draw_host_camera_section();
    if (ImGui::Button("正面に戻す")) {
        c->target = {0.0f, 0.0f, 0.0f};
        c->position = {0.0f, 0.0f, -1000.0f};
        c->fov = 40.0f;
        c->roll = 0.0f;
        track(true);
    }
    ImGui::TextDisabled("視点の上で: 右ドラッグ=回り込み / 中ドラッグか Shift+右ドラッグ=平行移動 / ホイール=上で選んだ動き (Ctrl で逆)");
}

// キーライト = 最初の平行光源 (描画もこれだけ使う)。create なら無いとき作る
Light* key_light(bool create) {
    for (Light& l : g.eval.lights) {
        if (l.type == LightType::Directional) return &l;
    }
    if (!create) return nullptr;
    Light l;
    l.id = make_unique_id(g.eval, "l");
    l.name = "キーライト";
    l.type = LightType::Directional;
    l.direction = {0.45f, 0.8f, 0.55f};  // 3Dtext の既定のキーライトと同じ向き
    g.eval.lights.push_back(l);
    return &g.eval.lights.back();
}

void draw_lighting_inspector() {
    drag_float_key("露出", &g.eval.effects.exposure, 0.01f, 0.0f, 8.0f, "%.2f", "effects.exposure");
    ImGui::SeparatorText("キーライト");
    Light* existing = key_light(false);
    // まだ無ければ既定の値を見せ、触ったときに作る
    Light preview;
    preview.direction = {0.45f, 0.8f, 0.55f};
    Light& l = existing ? *existing : preview;
    float intensity = l.intensity;
    // 向き: 光が来る方向を 左右 (0 = 正面、+ = 右から) と 高さ (+ = 上から) で
    const Vec3 from = text3d::normalize(-l.direction);
    float elevation = std::asin(std::clamp(-from.y, -1.0f, 1.0f)) * 180.0f / 3.14159265f;
    float azimuth = std::atan2(from.x, -from.z) * 180.0f / 3.14159265f;
    bool power = false, aim = false;
    if (existing) {
        power = drag_float_key("強さ", &intensity, 0.01f, 0.0f, 8.0f, "%.2f", existing->id + ".intensity");
        aim |= drag_float_key("左右 (度)", &azimuth, 0.5f, -180.0f, 180.0f, "%.1f", existing->id + ".direction");
        aim |= drag_float_key("高さ (度)", &elevation, 0.5f, -89.0f, 89.0f, "%.1f", existing->id + ".direction");
    } else {
        key_space();
        power = drag_float("強さ", &intensity, 0.01f, 0.0f, 8.0f, "%.2f");
        key_space();
        aim |= drag_float("左右 (度)", &azimuth, 0.5f, -180.0f, 180.0f);
        key_space();
        aim |= drag_float("高さ (度)", &elevation, 0.5f, -89.0f, 89.0f);
    }
    if (power || aim) {
        Light& target = existing ? *existing : *key_light(true);
        // 変えた方だけ書く (アニメしている向きに、強さを変えただけでキーが増えないように)
        if (aim) {
            const float a = azimuth * 3.14159265f / 180.0f, e = elevation * 3.14159265f / 180.0f;
            const Vec3 f{std::cos(e) * std::sin(a), -std::sin(e), -std::cos(e) * std::cos(a)};
            target.direction = -f;
        }
        if (power) target.intensity = intensity;
    }
    ImGui::TextDisabled("周りからの光は「環境」で変えます");
}

// % で見せる値 (中は割合)
bool drag_percent(const char* label, float* v, float speed, float lo, float hi) {
    float pct = *v * 100.0f;
    const bool c = drag_float(label, &pct, speed, lo, hi, "%.1f%%");
    if (c) *v = pct / 100.0f;
    return c;
}

bool drag_percent_key(const char* label, float* v, float speed, float lo, float hi, const std::string& target) {
    key_button(target);
    ImGui::BeginDisabled(bound_control(target) > 0);
    const bool c = drag_percent(label, v, speed, lo, hi);
    ImGui::EndDisabled();
    return c;
}

// 下で定義 (イージングの一覧・曲線の窓)
const char* ease_label(Ease e);
bool ease_menu_items(Ease& ease);
bool has_curve_shape(Ease e);
void open_curve_for_key();
void open_curve_for_anim(const std::string& id);

// 文字アニメ (エディタ): 登場・退場とディレイを上から順に重ねる。値は ◇ でキーを打てる
const char* text_anim_kind_label(TextAnimKind kind) {
    switch (kind) {
        case TextAnimKind::Entrance: return "登場・退場";
        case TextAnimKind::Arc: return "弧に並べる";
        case TextAnimKind::Wiggle: return "ゆらぎ";
        case TextAnimKind::Delay: break;
    }
    return "ディレイ";
}

void draw_text_anim_inspector() {
    static const char* const kUnits[] = {"文字", "文字 (空白を除く)", "単語", "行", "全体"};
    static const char* const kOrders[] = {"先頭から", "末尾から", "ランダム", "中央から", "外側から"};
    static const char* const kDirections[] = {"登場", "退場"};
    ImGui::TextWrapped("文字を 1 文字ずつ動かします。上から順に重ねてかかります (ダイアログの文字アニメはその前)。"
                       "値の左の ◇ でキーを打てます。");
    std::vector<TextAnimator>& list = g.eval.text_animators;
    const bool full = static_cast<int>(list.size()) >= kMaxTextAnimators;
    ImGui::BeginDisabled(full);
    const auto add = [&](TextAnimKind kind) {
        TextAnimator a = make_text_animator(kind, make_unique_id(g.eval, "textanim"));
        if (kind == TextAnimKind::Entrance) a.start = static_cast<float>(snap_time(g.time));
        list.push_back(std::move(a));
        g.edited = true;
        g.request_shapes = true;
        g.view_dirty = true;
        g.pending_commit = true;
    };
    if (ImGui::Button("＋ 登場・退場")) add(TextAnimKind::Entrance);
    ImGui::SetItemTooltip("始まりから長さの間に、1 文字ずつ「変形した状態 → 元の位置」(登場) か「元の位置 → 変形した状態」(退場) へ動く");
    ImGui::SameLine();
    if (ImGui::Button("＋ ディレイ")) add(TextAnimKind::Delay);
    ImGui::SetItemTooltip("位置・回転などにキーを打って作った動きを、1 文字ずつ遅らせて同じように動かす");
    ImGui::SameLine();
    if (ImGui::Button("＋ 弧に並べる")) add(TextAnimKind::Arc);
    ImGui::SetItemTooltip("文字を 3 次元の弧 (円) に沿って並べる。曲げ・向き・送りにキーを打てる");
    ImGui::SameLine();
    if (ImGui::Button("＋ ゆらぎ")) add(TextAnimKind::Wiggle);
    ImGui::SetItemTooltip("文字を 1 つずつばらばらに、なめらかに揺らす。揺れ幅にキーを打って強弱を付けられる");
    ImGui::EndDisabled();
    if (full) ImGui::TextDisabled("文字アニメは %d つまでです", kMaxTextAnimators);
    if (list.empty()) {
        ImGui::Spacing();
        ImGui::TextDisabled("まだありません。上のボタンで足します。");
        return;
    }
    int remove = -1, move_up = -1;
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        TextAnimator& a = list[static_cast<std::size_t>(i)];
        ImGui::PushID(a.id.c_str());
        const bool entrance = a.kind == TextAnimKind::Entrance;
        const bool arc = a.kind == TextAnimKind::Arc;
        const bool wiggle = a.kind == TextAnimKind::Wiggle;
        char title[128];
        std::snprintf(title, sizeof(title), "%d. %s%s###head", i + 1, text_anim_kind_label(a.kind), a.enabled ? "" : " (オフ)");
        const bool open = ImGui::CollapsingHeader(title, ImGuiTreeNodeFlags_DefaultOpen);
        if (open) {
            bool on = a.enabled;
            const bool toggled = ImGui::Checkbox("使う", &on);
            if (toggled) a.enabled = on;
            track(toggled);
            ImGui::SameLine();
            ImGui::BeginDisabled(i == 0);
            if (ImGui::SmallButton("上へ")) move_up = i;
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(i + 1 >= static_cast<int>(list.size()));
            if (ImGui::SmallButton("下へ")) move_up = i + 1;
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::SmallButton("消す")) remove = i;

            if (arc) {
                drag_float_key("曲げ (度)", &a.bend, 0.5f, -3600.0f, 3600.0f, "%.1f", a.id + ".bend");
                ImGui::SetItemTooltip("文字列の幅を何度の弧にするか。0 でまっすぐ、360 で 1 周 (輪)。負で逆へ曲がる");
                drag_float_key("曲げる向き (度)", &a.bend_direction, 0.5f, -3600.0f, 3600.0f, "%.1f", a.id + ".bend_direction");
                ImGui::SetItemTooltip("0 = 両端が奥へ (円柱の外側)、90 = 下へ (虹の形)、-90 = 上へ、180 = 手前へ");
                drag_float_key("送り (度)", &a.arc_rotate, 0.5f, -36000.0f, 36000.0f, "%.1f", a.id + ".arc_rotate");
                ImGui::SetItemTooltip("文字を弧に沿って送る (輪にしたときに回す)");
                key_space();
                bool align = a.arc_align;
                const bool c = ImGui::Checkbox("文字の向きを弧に合わせる", &align);
                if (c) a.arc_align = align;
                track(c);
                drag_vec3_key("中心", &a.pivot, 0.5f, a.id + ".pivot");
                ImGui::SetItemTooltip("弧の曲がらない所 (文字列の中心) をずらす");
                ImGui::PopID();
                continue;
            }
            if (wiggle) {
                key_space();
                combo_enum("単位", &a.unit, kUnits, 5);
                key_space();
                int seed = a.seed;
                const bool c = ImGui::DragInt("乱数", &seed, 0.2f, 1, 100000, "%d", ImGuiSliderFlags_AlwaysClamp);
                if (c) a.seed = seed;
                track(c);
                drag_float_key("揺れ / 秒", &a.wiggle_speed, 0.02f, 0.0f, 100.0f, "%.2f", a.id + ".wiggle_speed");
                ImGui::SetItemTooltip("1 秒に何回揺れるか");
                drag_float_key("そろい具合 (%)", &a.wiggle_correlation, 0.5f, 0.0f, 100.0f, "%.1f", a.id + ".wiggle_correlation");
                ImGui::SetItemTooltip("0%% で文字ごとにばらばら、100%% で全部の文字が同じ揺れ");
                ImGui::TextDisabled("下の値は揺れ幅 (0 の欄は揺れない)");
                drag_vec3_key("位置", &a.position, 0.5f, a.id + ".position");
                drag_vec3_key("回転 (度)", &a.rotation, 0.5f, a.id + ".rotation");
                drag_float_key("拡大率 (%)", &a.wiggle_scale, 0.5f, 0.0f, 1000.0f, "%.1f", a.id + ".wiggle_scale");
                drag_vec3_key("中心", &a.pivot, 0.5f, a.id + ".pivot");
                ImGui::SetItemTooltip("回転・拡大の中心を、文字の中心からずらす");
                ImGui::PopID();
                continue;
            }
            key_space();
            combo_enum("単位", &a.unit, kUnits, 5);
            key_space();
            combo_enum("順番", &a.order, kOrders, 5);
            if (a.order == text3d::AnimOrder::Random) {
                key_space();
                int seed = a.seed;
                const bool c = ImGui::DragInt("乱数", &seed, 0.2f, 1, 100000, "%d", ImGuiSliderFlags_AlwaysClamp);
                if (c) a.seed = seed;
                track(c);
            }
            if (entrance) {
                key_space();
                combo_enum("向き", &a.direction, kDirections, 2);
                drag_float_key("始まり (秒)", &a.start, 0.01f, -10000.0f, 10000.0f, "%.2f", a.id + ".start");
                drag_float_key("長さ (秒)", &a.duration, 0.01f, 0.0f, 10000.0f, "%.2f", a.id + ".duration");
                drag_float_key("重なり (%)", &a.overlap, 0.5f, 0.0f, 100.0f, "%.1f", a.id + ".overlap");
                ImGui::SetItemTooltip("100%% で全部同時、0%% で前の文字が終わってから次");
                key_space();
                if (ImGui::BeginCombo("カーブ", ease_label(a.curve.ease))) {
                    const bool c = ease_menu_items(a.curve.ease);
                    if (c && has_curve_shape(a.curve.ease)) open_curve_for_anim(a.id);
                    track(c);
                    ImGui::EndCombo();
                }
                if (has_curve_shape(a.curve.ease)) {
                    key_space();
                    if (ImGui::SmallButton("曲線を編集")) open_curve_for_anim(a.id);
                    ImGui::SameLine();
                    bool rev = a.curve.reverse;
                    const bool c = ImGui::Checkbox("反転", &rev);
                    if (c) a.curve.reverse = rev;
                    track(c);
                }
                ImGui::TextDisabled(a.direction == text3d::AnimDirection::In ? "下の値は動き始めの状態 (そこから元の位置へ)"
                                                                             : "下の値は動き終わりの状態 (元の位置から)");
            } else {
                drag_float_key("ディレイ (秒)", &a.delay, 0.002f, -10.0f, 10.0f, "%.3f", a.id + ".delay");
                ImGui::SetItemTooltip("1 文字ごとの遅れ。2 文字目はこの秒数、3 文字目は 2 倍遅れて同じ動きをする");
                ImGui::TextDisabled("下の値にキーを打って動きを作ります (1 文字目の動き)");
            }
            drag_vec3_key("位置", &a.position, 0.5f, a.id + ".position");
            drag_vec3_key("回転 (度)", &a.rotation, 0.5f, a.id + ".rotation");
            drag_float_key("拡大率 (%)", &a.scale, 0.5f, 0.0f, 10000.0f, "%.1f", a.id + ".scale");
            drag_float_key("不透明度 (%)", &a.opacity, 0.5f, 0.0f, 100.0f, "%.1f", a.id + ".opacity");
            drag_vec3_key("中心", &a.pivot, 0.5f, a.id + ".pivot");
            ImGui::SetItemTooltip("回転・拡大の中心を、文字の中心 (単位が「全体」なら文字列の中心) からずらす");
        }
        ImGui::PopID();
    }
    if (move_up > 0) {
        std::swap(list[static_cast<std::size_t>(move_up - 1)], list[static_cast<std::size_t>(move_up)]);
    } else if (remove >= 0) {
        list.erase(list.begin() + remove);
    }
    if (move_up > 0 || remove >= 0) {
        g.edited = true;
        g.request_shapes = true;
        g.view_dirty = true;
        g.pending_commit = true;
    }
}

void draw_effects_inspector() {
    Effects& fx = g.eval.effects;
    ImGui::SeparatorText("ブルーム");
    ImGui::TextDisabled("明るい所 (発光する縁・強いハイライト) が周りににじむ");
    drag_percent_key("強さ##bloom", &fx.bloom.intensity, 0.5f, 0.0f, 1000.0f, "effects.bloom.intensity");
    drag_float_key("しきい値##bloom", &fx.bloom.threshold, 0.01f, 0.0f, 10.0f, "%.2f", "effects.bloom.threshold");
    drag_percent_key("広がり##bloom", &fx.bloom.scatter, 0.2f, 0.0f, 100.0f, "effects.bloom.scatter");
    ImGui::SeparatorText("グリント");
    ImGui::TextDisabled("強いハイライトから星形に伸びる光の筋");
    drag_percent_key("強さ##glint", &fx.glint.intensity, 1.0f, 0.0f, 5000.0f, "effects.glint.intensity");
    drag_float_key("しきい値##glint", &fx.glint.threshold, 0.01f, 0.0f, 20.0f, "%.2f", "effects.glint.threshold");
    key_space();
    int rays = fx.glint.rays;
    const bool c = ImGui::DragInt("本数", &rays, 0.05f, 2, text3d::kMaxGlintRays, "%d", ImGuiSliderFlags_AlwaysClamp);
    if (c) fx.glint.rays = rays;
    track(c);
    drag_float_key("角度", &fx.glint.angle, 0.5f, -360.0f, 360.0f, "%.1f", "effects.glint.angle");
    drag_percent_key("長さ", &fx.glint.length, 0.05f, 0.0f, 50.0f, "effects.glint.length");
    drag_percent_key("間隔", &fx.glint.spacing, 0.05f, 0.0f, 12.0f, "effects.glint.spacing");
    ImGui::TextDisabled("間隔 0%% = 間引かない (明るい所すべてから筋が出る)");
    ImGui::SeparatorText("すき間の陰り");
    ImGui::TextDisabled("文字の付け根や縁取りのすき間など、光が届きにくい所を暗くする");
    drag_percent_key("強さ##ao", &fx.ao.strength, 0.5f, 0.0f, 100.0f, "effects.ao.strength");
    drag_float_key("範囲##ao", &fx.ao.radius, 0.5f, 1.0f, 1000.0f, "%.1f", "effects.ao.radius");
    ImGui::SetItemTooltip("どこまでのすき間を調べるか (シーンの単位。文字の大きさ 200 なら 10〜50 くらい)");
    ImGui::SeparatorText("影");
    ImGui::TextDisabled("描いた文字の形の影を、ずらして後ろに重ねる");
    drag_percent_key("濃さ##shadow", &fx.shadow.opacity, 0.5f, 0.0f, 100.0f, "effects.shadow.opacity");
    color_edit_key("色##shadow", &fx.shadow.color, "effects.shadow.color");
    drag_float_key("距離##shadow", &fx.shadow.distance, 0.2f, 0.0f, 2000.0f, "%.1f", "effects.shadow.distance");
    drag_float_key("向き (度)##shadow", &fx.shadow.angle, 0.5f, -360.0f, 360.0f, "%.1f", "effects.shadow.angle");
    ImGui::SetItemTooltip("0 = 右、90 = 下 (時計回り)");
    drag_float_key("ぼかし##shadow", &fx.shadow.blur, 0.2f, 0.0f, 500.0f, "%.1f", "effects.shadow.blur");
}

void draw_environment_inspector() {
    Environment& e = g.eval.environment;
    combo_enum("種類", &e.preset, kEnvNames, text3d::kEnvPresetCount);
    std::string file = e.file.empty() ? "(なし: 上の種類を使う)" : e.file.path;
    ImGui::TextWrapped("画像: %s", file.c_str());
    if (!e.file.empty()) ImGui::SetItemTooltip("プロジェクトファイルからの相対で持ちます (保存前に選んだものは絶対パス)");
    if (ImGui::Button("画像を選ぶ...")) {
        later([] {
            std::wstring chosen;
            if (!choose_open_path(
                    g.hwnd, L"環境の画像",
                    L"画像 (*.hdr;*.png;*.jpg;*.jpeg;*.bmp)\0*.hdr;*.png;*.jpg;*.jpeg;*.bmp\0すべてのファイル (*.*)\0*.*\0",
                    chosen)) {
                return;
            }
            g.scene.environment.file = make_asset_path(u8(chosen), project_file());  // プロジェクトからの相対
            g.view_dirty = true;
            g.pending_commit = true;
        });
    }
    if (!e.file.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("画像をやめる")) {
            e.file = AssetPath{};
            track(true);
        }
    }
    drag_float_key("明るさ", &e.intensity, 0.01f, 0.0f, 16.0f, "%.2f", "environment.intensity");
    drag_float_key("回転 (度)", &e.rotation, 0.5f, -3600.0f, 3600.0f, "%.1f", "environment.rotation");
}

void draw_settings_inspector() {
    Settings& s = g.eval.settings;
    int size[2] = {s.width, s.height};
    const bool c = ImGui::DragInt2("大きさ (px)", size, 1.0f, 16, text3d::win::kMaxTextureSize, "%d",
                                   ImGuiSliderFlags_AlwaysClamp);
    if (c) {
        s.width = size[0];
        s.height = size[1];
    }
    track(c);
    float fps = static_cast<float>(s.fps);
    if (drag_float("フレームレート", &fps, 0.1f, 1.0f, 240.0f, "%.2f")) s.fps = fps;
    float dur = static_cast<float>(s.duration);
    if (drag_float("長さ (秒)", &dur, 0.05f, 0.0f, 3600.0f, "%.2f")) s.duration = dur;
    if (ImGui::Button("本体のシーンに合わせる")) {
        const Settings h = host_settings();
        s.width = h.width;
        s.height = h.height;
        s.fps = h.fps;
        track(true);
    }
    ImGui::SeparatorText("プレビューの品質");
    const char* const msaa_names[] = {"なし", "2倍", "4倍", "8倍"};
    const int msaa_values[] = {1, 2, 4, 8};
    for (RenderQuality* q : {&g.eval.render.preview, &g.eval.render.final}) {
        ImGui::PushID(q);
        if (q == &g.eval.render.final) ImGui::SeparatorText("出力の品質");
        int idx = 0;
        for (int i = 0; i < 4; ++i) {
            if (msaa_values[i] == q->msaa) idx = i;
        }
        if (ImGui::Combo("アンチエイリアス", &idx, msaa_names, 4)) {
            q->msaa = msaa_values[idx];
            track(true);
        }
        int ss = std::clamp(q->ssaa, 1, 3) - 1;
        const char* const ss_names[] = {"なし", "2×2", "3×3"};
        if (ImGui::Combo("高品質の縮小", &ss, ss_names, 3)) {
            q->ssaa = ss + 1;
            track(true);
        }
        ImGui::PopID();
    }
}

//---------------------------------------------------------------------
//	プロパティの名前 (タイムライン・コントロールの一覧に出す)
//---------------------------------------------------------------------
const char* const kEaseNames[] = {
    "直線", "止める (次のキーで切り替え)", "加速", "減速", "加減速", "加速 (強)", "減速 (強)", "加減速 (強)",
    "加速 (なめらか)", "減速 (なめらか)", "加減速 (なめらか)", "少し戻ってから進む", "行き過ぎて戻る",
    "戻って行き過ぎる", "ベジェ曲線", "Elastic", "Bounce",
};
static_assert(std::size(kEaseNames) == static_cast<std::size_t>(Ease::Count), "Ease と合わせる");
// 選べるイージング (12/10 ゆむさん指定の 5 つと順番)。加速・減速は本体の移動と同じ 2 乗。
// ほかの種類は読み込んだキーにあれば名前を出して残す (データとしては今までどおり使える)
// 12/11 要望で Elastic・Bounce を追加 (グラフで形を変えられる)
constexpr Ease kEaseMenu[] = {Ease::Linear, Ease::Bezier, Ease::Elastic, Ease::Bounce, Ease::InQuad, Ease::OutQuad, Ease::InOutQuad};
const char* ease_label(Ease e) {
    const int i = static_cast<int>(e);
    return i >= 0 && i < static_cast<int>(Ease::Count) ? kEaseNames[i] : "?";
}
// イージングを選ぶ一覧。選んだら true
bool ease_menu_items(Ease& ease) {
    bool changed = false;
    for (const Ease e : kEaseMenu) {
        if (ImGui::Selectable(ease_label(e), ease == e) && ease != e) {
            ease = e;
            changed = true;
        }
    }
    return changed;
}
const char* const kAxisNames[] = {"X", "Y", "Z"};

std::string property_label(const Scene& s, const std::string& target) {
    const std::size_t dot = target.find('.');
    if (dot == std::string::npos) return target;
    const std::string id = target.substr(0, dot);
    const std::string name = target.substr(dot + 1);
    struct Name {
        const char* key;
        const char* label;
    };
    static const Name kNames[] = {
        {"position", "位置"}, {"target", "注視点"}, {"fov", "画角"}, {"roll", "傾き"}, {"focus", "ピントの距離"}, {"aperture", "ぼけの強さ"},
        {"color", "色"}, {"direction", "向き"}, {"intensity", "強さ"}, {"cone", "広がり"}, {"rotation", "回転"},
        {"scale", "拡大率"}, {"base_color", "色"}, {"emission", "発光"}, {"metallic", "金属感"},
        {"roughness", "粗さ"}, {"exposure", "露出"}, {"bloom.intensity", "ブルームの強さ"},
        {"bloom.threshold", "ブルームのしきい値"}, {"bloom.scatter", "ブルームの広がり"},
        {"glint.intensity", "グリントの強さ"}, {"glint.threshold", "グリントのしきい値"},
        {"glint.angle", "グリントの角度"}, {"glint.length", "グリントの長さ"}, {"glint.spacing", "グリントの間隔"},
        {"ao.strength", "陰りの強さ"}, {"ao.radius", "陰りの範囲"}, {"shadow.opacity", "影の濃さ"},
        {"shadow.color", "影の色"}, {"shadow.distance", "影の距離"}, {"shadow.angle", "影の向き"},
        {"shadow.blur", "影のぼかし"}, {"focus_range", "ピントの幅"}, {"focus_falloff", "ぼけきるまで"},
        {"text.size", "サイズ"}, {"text.depth", "奥行き"}, {"text.letter_spacing", "字間"},
        {"text.line_spacing", "行間"}, {"bevel.width", "ベベルの幅"}, {"bevel.depth", "ベベルの深さ"},
        {"opacity", "不透明度"}, {"pivot", "中心"}, {"delay", "ディレイ"}, {"start", "始まり"}, {"duration", "長さ"},
        {"overlap", "重なり"}, {"bend", "曲げ"}, {"bend_direction", "曲げる向き"}, {"arc_rotate", "送り"},
        {"wiggle_speed", "揺れ / 秒"}, {"wiggle_correlation", "そろい具合"}, {"wiggle_scale", "拡大率の揺れ"},
    };
    std::string what = name;
    for (const Name& n : kNames) {
        if (name == n.key) what = n.label;
    }
    if (name.rfind("borders.", 0) == 0) what = "縁取り" + std::to_string(std::atoi(name.c_str() + 8) + 1) + "の太さ";
    std::string who = id;
    if (id == "environment") {
        who = "環境";
        if (name == "intensity") what = "明るさ";
    } else if (id == "effects") {
        who = "効果";
    } else {
        for (const Camera& c : s.cameras) {
            if (c.id == id) who = c.name.empty() ? "カメラ" : c.name;
        }
        for (const Light& l : s.lights) {
            if (l.id == id) who = l.name.empty() ? "ライト" : l.name;
        }
        for (const Material& m : s.materials) {
            if (m.id == id) who = m.name.empty() ? "質感" : m.name;
        }
        for (const Object& o : s.objects) {
            if (o.id == id) who = o.name.empty() ? "オブジェクト" : o.name;
        }
        for (std::size_t i = 0; i < s.text_animators.size(); ++i) {
            const TextAnimator& a = s.text_animators[i];
            if (a.id != id) continue;
            who = "文字アニメ" + std::to_string(i + 1) + " (" + text_anim_kind_label(a.kind) + ")";
        }
    }
    return who + ": " + what;
}

void draw_controls_inspector() {
    ImGui::TextWrapped("本体の「コントロール1〜4」のトラックバーで、シーンの好きな値を動かせます。");
    ImGui::TextDisabled("値 = ずらし + 倍率 × コントロールの値 (キーより優先)");
    std::vector<Control>& cs = g.eval.controls;
    const std::vector<std::string> targets = list_properties(g.eval);
    int remove = -1;
    for (std::size_t i = 0; i < cs.size() && i < kControlCount; ++i) {
        Control& c = cs[i];
        ImGui::PushID(static_cast<int>(i));
        char title[48];
        std::snprintf(title, sizeof(title), "コントロール%d", static_cast<int>(i) + 1);
        ImGui::SeparatorText(title);
        if (g.has_host_time) ImGui::TextDisabled("本体の値: %.2f", static_cast<double>(g.host_time.controls[i]));
        track(ImGui::InputText("名前", &c.name));
        drag_float("既定値", &c.default_value, 0.1f, 0.0f, 0.0f, "%.2f");
        float range[2] = {c.min, c.max};
        const bool rc = ImGui::DragFloat2("範囲", range, 0.1f, 0.0f, 0.0f, "%.2f");
        if (rc) {
            c.min = range[0];
            c.max = range[1];
        }
        track(rc);
        ImGui::SetItemTooltip("本体の値をこの範囲に収めます (最小・最大)");
        for (std::size_t b = 0; b < c.bindings.size(); ++b) {
            ControlBinding& bd = c.bindings[b];
            ImGui::PushID(static_cast<int>(b));
            ImGui::Spacing();
            const std::string current = property_label(g.eval, bd.target);
            if (ImGui::BeginCombo("動かす値", current.c_str())) {
                for (const std::string& t : targets) {
                    const std::string label = property_label(g.eval, t);
                    if (ImGui::Selectable(label.c_str(), t == bd.target) && t != bd.target) {
                        bd.target = t;
                        bd.index = 0;
                        track(true);
                    }
                }
                ImGui::EndCombo();
            }
            const int dims = property_info(g.eval, bd.target).dims;
            if (dims > 1) {
                int axis = std::clamp(bd.index, 0, dims - 1);
                if (ImGui::Combo("成分", &axis, kAxisNames, dims)) {
                    bd.index = axis;
                    track(true);
                }
            }
            drag_float("倍率", &bd.scale, 0.01f, 0.0f, 0.0f, "%.3f");
            drag_float("ずらし", &bd.offset, 0.1f, 0.0f, 0.0f, "%.2f");
            const bool drop = ImGui::SmallButton("この値を外す");
            ImGui::PopID();
            if (drop) {
                c.bindings.erase(c.bindings.begin() + static_cast<std::ptrdiff_t>(b));
                track(true);
                break;
            }
        }
        if (ImGui::Button("値を結び付ける") && !targets.empty()) {
            ControlBinding bd;
            bd.target = targets.front();
            c.bindings.push_back(bd);
            track(true);
        }
        ImGui::SameLine();
        if (ImGui::Button("このコントロールを消す")) remove = static_cast<int>(i);
        ImGui::SetItemTooltip("後ろのコントロールは番号が 1 つずつ前に詰まります");
        ImGui::PopID();
    }
    if (remove >= 0) {
        cs.erase(cs.begin() + remove);
        track(true);
    }
    if (cs.size() < kControlCount && ImGui::Button("コントロールを足す")) {
        Control c;
        c.id = make_unique_id(g.eval, "k");
        c.name = "コントロール" + std::to_string(cs.size() + 1);
        cs.push_back(c);
        track(true);
    }
}

void draw_inspector() {
    switch (g.sel) {
        case Selection::Text:
            draw_text_inspector();
            return;
        case Selection::TextAnim:
            draw_text_anim_inspector();
            return;
        case Selection::Lighting:
            draw_lighting_inspector();
            return;
        case Selection::Effects:
            draw_effects_inspector();
            return;
        case Selection::Camera:
            draw_camera_inspector();
            return;
        case Selection::Environment:
            draw_environment_inspector();
            return;
        case Selection::Controls:
            draw_controls_inspector();
            return;
        case Selection::Settings:
            draw_settings_inspector();
            return;
        case Selection::None:
            break;
    }
    ImGui::TextDisabled("左の一覧から選んでください");
}

//---------------------------------------------------------------------
//	画面: 中 (視点)
//---------------------------------------------------------------------
void handle_view_mouse(ImVec2 size) {
    ImGuiIO& io = ImGui::GetIO();
    Camera* cam = edit_camera();
    if (!cam) return;
    if (showing_host_camera()) {
        // 本体のカメラで見ている間は、エディタのカメラを動かさない
        if (ImGui::IsItemHovered() && (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || io.MouseWheel != 0.0f)) {
            g.status = L"本体のカメラで見ています (カメラを動かすには「視点を本体のカメラにする」を外してください)";
        }
        return;
    }
    const float scene_h = static_cast<float>(std::max(g.scene.settings.height, 1));
    // 視点の 1px が、注視点の距離で何単位か (出力の焦点距離 × 表示の倍率)
    const float focal_view = text3d::focal_px_from_fov_y(scene_h, std::clamp(cam->fov, 1.0f, 170.0f)) * (size.y / scene_h);

    if (ImGui::IsItemActive() && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
        const float dx = io.MouseDelta.x, dy = io.MouseDelta.y;
        const CameraBasis b = camera_basis(cam->position, cam->target);
        const bool pan = ImGui::IsMouseDown(ImGuiMouseButton_Middle) ||
                         (ImGui::IsMouseDown(ImGuiMouseButton_Right) && io.KeyShift);
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !pan) {
            // 左ドラッグではカメラを動かさない (後でオブジェクトの選択・移動に使う)
        } else if (!pan) {
            // 右ドラッグ: 注視点のまわりを回る (向きは本体のカメラ制御に合わせる)
            OrbitAngles a = orbit_angles(cam->target, cam->position);
            if (a.distance > 0.0f) {
                a.yaw_deg += dx * 0.3f;
                a.pitch_deg = std::clamp(a.pitch_deg + dy * 0.3f, -89.0f, 89.0f);
                cam->position = text3d::orbit_eye(cam->target, a.yaw_deg, a.pitch_deg, a.distance);
                g.view_drag_changed = true;
                g.edited = true;
            }
        } else {
            // 平行移動 (絵がマウスに付いてくる向き)
            const float dist = text3d::length(cam->target - cam->position);
            const Vec3 shift = (b.right * dx + b.down * dy) * (-dist / focal_view);
            cam->position = cam->position + shift;
            cam->target = cam->target + shift;
            g.view_drag_changed = true;
            g.edited = true;
        }
        g.view_dirty = true;
    }
    if (ImGui::IsItemDeactivated() && g.view_drag_changed) {
        g.view_drag_changed = false;
        g.pending_commit = true;
    }
    if (ImGui::IsItemHovered() && io.MouseWheel != 0.0f) {
        if (g.wheel_lens != io.KeyCtrl) {
            // レンズ: 画角を変え、注視点の大きさを保つよう視点を前後に動かす (奥へ回すと広角)
            const float from = std::clamp(cam->fov, 1.0f, 170.0f);
            const float to = std::clamp(from * std::pow(1.1f, -io.MouseWheel), 1.0f, 150.0f);
            cam->fov = to;
            cam->position = dolly_zoom_eye(cam->position, cam->target, from, to);
        } else {
            const Vec3 d = cam->position - cam->target;
            const float scale = std::pow(0.9f, io.MouseWheel);
            const float len = std::clamp(text3d::length(d) * scale, 10.0f, 1.0e6f);
            const float cur = text3d::length(d);
            if (cur > 0.0f) cam->position = cam->target + d * (len / cur);
        }
        g.view_dirty = true;
        g.edited = true;
        g.wheel_pending = true;
        g.wheel_deadline = std::chrono::steady_clock::now() + kWheelCommitDelay;
    }
}

void draw_view() {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float aspect = static_cast<float>(std::max(g.scene.settings.width, 1)) /
                         static_cast<float>(std::max(g.scene.settings.height, 1));
    ImVec2 size = avail;
    if (size.x / std::max(size.y, 1.0f) > aspect) {
        size.x = size.y * aspect;
    } else {
        size.y = size.x / aspect;
    }
    size.x = std::max(std::floor(size.x), 1.0f);
    size.y = std::max(std::floor(size.y), 1.0f);
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    const ImVec2 pos(cursor.x + std::floor((avail.x - size.x) * 0.5f), cursor.y + std::floor((avail.y - size.y) * 0.5f));
    // 出力の透明な所が分かるよう、暗い灰色を敷く
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(40, 40, 44, 255));
    if (ensure_view_texture(static_cast<int>(size.x), static_cast<int>(size.y))) {
        dl->AddImage(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(g.view_srv.Get()))), pos,
                     ImVec2(pos.x + size.x, pos.y + size.y));
    }
    ImGui::SetCursorScreenPos(pos);
    ImGui::InvisibleButton("view", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    handle_view_mouse(size);
}

//---------------------------------------------------------------------
//	画面: 下 (タイムライン)
//---------------------------------------------------------------------
// 本体のカーソルを今の時間へ動かす (フレームの外で。call_edit_section を使うため)
void seek_host() {
    g.seek_pending = false;
    g.last_seek = std::chrono::steady_clock::now();
    if (!g.object || !g.has_host_time) return;
    const ObjectTime& h = g.host_time;
    const std::optional<double> ot =
        object_time_for_scene_time(h.mode, g.time, h.offset, h.speed, g.scene.settings.duration, h.object_time);
    if (!ot) {
        g.status = h.mode == TimeMode::Direct ? L"「時間の指定」が直接指定なので、本体のカーソルは動かしません"
                                              : L"この時間は本体のオブジェクトの前です (開始のずらし・速さを見てください)";
        return;
    }
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_edit_section_param) return;
    struct Param {
        OBJECT_HANDLE object;
        double object_time;
        double fps;
        int start, end, layer;
        bool clamped = false;
        bool moved = false;
    } p{g.object, *ot, h.fps, h.frame_start, h.frame_end, h.layer};
    const bool called = edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        if (es->get_object_layer_frame) {
            const OBJECT_LAYER_FRAME lf = es->get_object_layer_frame(q.object);
            q.start = lf.start;
            q.end = lf.end;
            q.layer = lf.layer;
        }
        if (!es->set_cursor_layer_frame) return;
        long long frame = q.start + std::llround(q.object_time * q.fps);
        if (frame > q.end) {
            frame = q.end;
            q.clamped = true;
        }
        es->set_cursor_layer_frame(q.layer, static_cast<int>(frame));
        q.moved = true;
    });
    if (!called || !p.moved) {
        g.status = L"本体のカーソルを動かせませんでした (再生・出力中?)";
    } else if (p.clamped) {
        g.status = L"この時間は本体のオブジェクトの後です (カーソルはオブジェクトの終わりに置きました)";
    } else if (g.status.find(L"カーソル") != std::wstring::npos || g.status.find(L"オブジェクトの前") != std::wstring::npos) {
        g.status.clear();
    }
}

void set_time(double t) {
    g.playing = false;
    g.time = snap_time(t);
    g.seek_pending = true;
    g.view_dirty = true;
    g.request_shapes = true;
}

// 再生の長さ: 「設定」の長さ (0 ならキーの最後まで)
double play_length() {
    double len = g.scene.settings.duration;
    if (len <= 0.0) {
        for (const Track& t : g.scene.animation) {
            if (!t.keys.empty()) len = std::max(len, t.keys.back().t);
        }
    }
    return len;
}

void start_playback() {
    if (play_length() <= 0.0) return;
    g.playing = true;
    g.play_from = g.time >= play_length() - 0.5 / edit_fps() ? 0.0 : g.time;
    g.play_wall = std::chrono::steady_clock::now();
    request_frame();
}

void stop_playback() {
    if (!g.playing) return;
    g.playing = false;
    g.time = snap_time(g.time);
    g.seek_pending = true;  // 止めた所へ本体のカーソルを合わせる
    g.view_dirty = true;
    request_frame();
}

// 再生中: 実時間で進め、長さの終わりで先頭に戻る
void advance_playback() {
    if (!g.playing) return;
    const double len = play_length();
    if (len <= 0.0) {
        stop_playback();
        return;
    }
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - g.play_wall).count();
    const double t = std::fmod(g.play_from + elapsed, len);
    const double snapped = snap_time(t);
    if (snapped != g.time) {
        g.time = snapped;
        g.view_dirty = true;
    }
}

double timeline_length() {
    double len = g.scene.settings.duration;
    for (const Track& t : g.scene.animation) {
        if (!t.keys.empty()) len = std::max(len, t.keys.back().t);
    }
    return std::max({len, g.time, 1.0});
}

// キーを選んでいるときの設定 (イージング)
void draw_key_panel() {
    Track* tr = find_track(g.scene, g.key_target);
    if (!tr || g.key_index < 0 || g.key_index >= static_cast<int>(tr->keys.size())) {
        g.key_index = -1;
        return;
    }
    Key& k = tr->keys[static_cast<std::size_t>(g.key_index)];
    ImGui::SameLine();
    ImGui::TextDisabled("| キー %.2f秒", k.t);
    ImGui::SameLine();
    const bool last = g.key_index + 1 >= static_cast<int>(tr->keys.size());
    ImGui::BeginDisabled(last);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
    if (ImGui::BeginCombo("##ease", ease_label(k.ease))) {
        if (ease_menu_items(k.ease)) {
            if (has_curve_shape(k.ease)) open_curve_for_key();
            g.view_dirty = true;
            g.pending_commit = true;
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip(last ? "最後のキーです (イージングは次のキーまでの動き方)" : "このキーから次のキーまでの動き方");
    if (has_curve_shape(k.ease)) {
        ImGui::SameLine();
        if (ImGui::SmallButton("曲線を編集")) open_curve_for_key();
        ImGui::SameLine();
        if (ImGui::Checkbox("反転", &k.reverse)) {
            g.view_dirty = true;
            g.pending_commit = true;
        }
    }
    // 動き方の形を小さく描く
    ImGui::SameLine();
    const float h = ImGui::GetFrameHeight();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(h * 1.6f, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRect(p0, ImVec2(p0.x + h * 1.6f, p0.y + h), IM_COL32(90, 90, 90, 255));
    ImVec2 prev = p0;
    for (int i = 0; i <= 24; ++i) {
        const float u = static_cast<float>(i) / 24.0f;
        const float v = last ? u : apply_key_ease(k, u);
        const ImVec2 q(p0.x + u * h * 1.6f, p0.y + h - std::clamp(v, -0.2f, 1.2f) * h * 0.8f - h * 0.1f);
        if (i > 0) dl->AddLine(prev, q, IM_COL32(255, 200, 60, 255), 1.5f);
        prev = q;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::SmallButton("キーを消す")) {
        remove_key(g.scene, g.key_target, g.key_index);
        g.key_index = -1;
        g.view_dirty = true;
        g.request_shapes = true;
        g.pending_commit = true;
    }
}

void draw_timeline() {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float dpi = style.FontScaleDpi;
    const double fps = edit_fps();

    // 上の行: 再生、前・次のキー、今の時間、選んだキーの設定
    if (ImGui::Button(g.playing ? "停止" : "再生")) {
        if (g.playing) {
            stop_playback();
        } else {
            start_playback();
        }
    }
    ImGui::SetItemTooltip("エディタの中だけで再生します (スペースキー)。止めた所へ本体のカーソルを合わせます");
    ImGui::SameLine();
    if (ImGui::ArrowButton("##prev", ImGuiDir_Left)) {
        if (const auto t = previous_key_time(g.scene, g.time, key_tolerance())) set_time(*t);
    }
    ImGui::SetItemTooltip("前のキーへ");
    ImGui::SameLine();
    if (ImGui::ArrowButton("##next", ImGuiDir_Right)) {
        if (const auto t = next_key_time(g.scene, g.time, key_tolerance())) set_time(*t);
    }
    ImGui::SetItemTooltip("次のキーへ");
    ImGui::SameLine();
    ImGui::Text("%.2f 秒 (%lld フレーム)", g.time, static_cast<long long>(std::llround(g.time * fps)));
    if (!g.has_host_time) {
        ImGui::SameLine();
        ImGui::TextDisabled("(本体のプレビューにこのオブジェクトが出ると、本体のカーソルに合わせます)");
    } else if (g.host_time.mode == TimeMode::Direct) {
        ImGui::SameLine();
        ImGui::TextDisabled("(時間の指定: 直接指定)");
    }
    draw_key_panel();

    // 時間の目盛り (ドラッグで時間を動かす。本体のカーソルも動く)
    const float label_w = 180.0f * dpi;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float area_x0 = origin.x + label_w;
    const float area_w = std::max(ImGui::GetContentRegionAvail().x - label_w - 10.0f * dpi, 50.0f);
    const double len = timeline_length();
    const auto x_of = [&](double t) { return area_x0 + static_cast<float>(t / len) * area_w; };
    const auto t_of = [&](float x) { return std::clamp(static_cast<double>((x - area_x0) / area_w) * len, 0.0, len); };
    const float ruler_h = ImGui::GetFrameHeight();
    ImGui::SetCursorScreenPos(ImVec2(area_x0, origin.y));
    ImGui::InvisibleButton("##ruler", ImVec2(area_w, ruler_h));
    if (ImGui::IsItemActive()) {
        g.playing = false;
        g.scrubbing = true;
        const double t = snap_time(t_of(ImGui::GetIO().MousePos.x));
        if (t != g.time) set_time(t);
    }
    if (ImGui::IsItemDeactivated()) {
        g.scrubbing = false;
        g.seek_pending = true;
    }
    ImGui::SetItemTooltip("ドラッグで時間を動かす (本体のカーソルも動きます)");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(area_x0, origin.y), ImVec2(area_x0 + area_w, origin.y + ruler_h), IM_COL32(35, 35, 40, 255));
    static const double kSteps[] = {0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 30.0, 60.0, 300.0};
    double step = kSteps[std::size(kSteps) - 1];
    for (const double s : kSteps) {
        if (s / len * area_w >= 60.0f * dpi) {
            step = s;
            break;
        }
    }
    for (int i = 0;; ++i) {
        const double t = step * i;
        if (t > len + 1e-9) break;
        const float x = x_of(t);
        dl->AddLine(ImVec2(x, origin.y + ruler_h * 0.55f), ImVec2(x, origin.y + ruler_h), IM_COL32(120, 120, 120, 255));
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%gs", t);
        dl->AddText(ImVec2(x + 3.0f, origin.y), IM_COL32(170, 170, 170, 255), buf);
    }
    // シーンの長さ (設定の「長さ」) の終わり
    if (g.scene.settings.duration > 0.0 && g.scene.settings.duration < len) {
        const float x = x_of(g.scene.settings.duration);
        dl->AddLine(ImVec2(x, origin.y), ImVec2(x, origin.y + ruler_h), IM_COL32(90, 160, 255, 255), 1.5f);
    }

    // トラック (1 行 = 1 つのプロパティ)
    const float rows_top = origin.y + ruler_h + style.ItemSpacing.y;
    ImGui::SetCursorScreenPos(ImVec2(origin.x, rows_top));
    ImGui::BeginChild("##tracks", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    ImDrawList* rdl = ImGui::GetWindowDrawList();
    const float row_h = ImGui::GetFrameHeight();
    if (g.scene.animation.empty()) {
        ImGui::TextDisabled("キーはまだありません。右の設定の ◇ を押すと、今の時間にキーを打てます。");
    }
    bool changed_keys = false;
    for (std::size_t ti = 0; ti < g.scene.animation.size() && !changed_keys; ++ti) {
        Track& tr = g.scene.animation[ti];
        ImGui::PushID(static_cast<int>(ti));
        const ImVec2 row = ImGui::GetCursorScreenPos();
        const bool selected_row = tr.target == g.key_target;
        rdl->AddRectFilled(ImVec2(area_x0, row.y), ImVec2(area_x0 + area_w, row.y + row_h),
                           selected_row ? IM_COL32(50, 50, 58, 255) : IM_COL32(40, 40, 46, 255));
        const std::string label = property_label(g.scene, tr.target);
        rdl->PushClipRect(row, ImVec2(area_x0 - 4.0f, row.y + row_h), true);
        rdl->AddText(ImVec2(row.x + 4.0f, row.y + (row_h - ImGui::GetFontSize()) * 0.5f), IM_COL32(210, 210, 210, 255),
                     label.c_str());
        rdl->PopClipRect();
        // キーとキーの間に線 (動いている区間)
        for (std::size_t k = 1; k < tr.keys.size(); ++k) {
            const float y = row.y + row_h * 0.5f;
            const bool hold = tr.keys[k - 1].ease == Ease::Hold;
            rdl->AddLine(ImVec2(x_of(tr.keys[k - 1].t), y), ImVec2(x_of(tr.keys[k].t), y),
                         hold ? IM_COL32(110, 110, 110, 255) : IM_COL32(150, 125, 60, 255), 1.0f);
        }
        for (std::size_t k = 0; k < tr.keys.size(); ++k) {
            const ImVec2 c(x_of(tr.keys[k].t), row.y + row_h * 0.5f);
            ImGui::SetCursorScreenPos(ImVec2(c.x - row_h * 0.4f, row.y));
            ImGui::PushID(static_cast<int>(k));
            ImGui::InvisibleButton("##key", ImVec2(row_h * 0.8f, row_h),
                                   ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
            const bool selected = selected_row && g.key_index == static_cast<int>(k);
            if (ImGui::IsItemActivated() || ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                g.key_target = tr.target;
                g.key_index = static_cast<int>(k);
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("##keymenu");
            ImU32 col = selected ? IM_COL32(255, 240, 170, 255) : IM_COL32(255, 200, 60, 255);
            if (ImGui::IsItemHovered()) col = IM_COL32(255, 255, 220, 255);
            draw_diamond(rdl, c, row_h * 0.3f, col, true);
            if (selected) draw_diamond(rdl, c, row_h * 0.38f, IM_COL32(255, 255, 255, 255), false);
            ImGui::SetItemTooltip("%.2f秒 (ドラッグで動かす・右クリックでイージング)", tr.keys[k].t);
            // ドラッグで時間を動かす (動かしている間はキーの番号が変わるので、下でまとめて扱う)
            if (ImGui::IsItemActive() && !g.key_dragging && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
                g.key_target = tr.target;
                g.key_index = static_cast<int>(k);
                g.key_dragging = true;
            }
            if (ImGui::BeginPopup("##keymenu")) {
                ImGui::TextDisabled("このキーから次のキーまで");
                if (!changed_keys && ease_menu_items(tr.keys[k].ease)) {
                    if (has_curve_shape(tr.keys[k].ease)) {
                        g.key_target = tr.target;
                        g.key_index = static_cast<int>(k);
                        open_curve_for_key();
                    }
                    g.view_dirty = true;
                    g.pending_commit = true;
                }
                ImGui::Separator();
                if (ImGui::Selectable("キーを消す")) {
                    remove_key(g.scene, tr.target, static_cast<int>(k));
                    g.key_index = -1;
                    g.view_dirty = true;
                    g.request_shapes = true;
                    g.pending_commit = true;
                    changed_keys = true;
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
            if (changed_keys) break;
        }
        ImGui::SetCursorScreenPos(ImVec2(row.x, row.y + row_h + 2.0f * dpi));
        ImGui::PopID();
    }
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
    // キーのドラッグ: 選んだキーをマウスの時間へ。別のキーがある時間には置かない (飛び越えはする)
    if (g.key_dragging) {
        Track* dragged = find_track(g.scene, g.key_target);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || !dragged || g.key_index < 0 ||
            g.key_index >= static_cast<int>(dragged->keys.size())) {
            g.key_dragging = false;
            g.pending_commit = true;
        } else {
            const double t = snap_time(t_of(ImGui::GetIO().MousePos.x));
            const int other = find_key(*dragged, t, key_tolerance());
            if (t != dragged->keys[static_cast<std::size_t>(g.key_index)].t && (other < 0 || other == g.key_index)) {
                g.key_index = move_key(g.scene, g.key_target, g.key_index, t, key_tolerance());
                g.view_dirty = true;
            }
        }
    }
    // 今の時間の線
    {
        const float x = x_of(g.time);
        const ImVec2 wmin = ImGui::GetWindowPos();
        const ImVec2 wsize = ImGui::GetWindowSize();
        rdl->AddLine(ImVec2(x, wmin.y), ImVec2(x, wmin.y + wsize.y), IM_COL32(255, 80, 80, 255), 1.5f);
    }
    // Delete キーで選んだキーを消す
    if (g.key_index >= 0 && ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput &&
        ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
        remove_key(g.scene, g.key_target, g.key_index);
        g.key_index = -1;
        g.view_dirty = true;
        g.request_shapes = true;
        g.pending_commit = true;
    }
    ImGui::EndChild();
    const float x = x_of(g.time);
    dl->AddLine(ImVec2(x, origin.y), ImVec2(x, origin.y + ruler_h), IM_COL32(255, 80, 80, 255), 2.0f);
}

//---------------------------------------------------------------------
//	画面: イージングの曲線 (ベジェ曲線・Elastic・Bounce をグラフで編集する窓)
//---------------------------------------------------------------------
// 形をグラフで編集できる動き方か
bool has_curve_shape(Ease e) { return e == Ease::Bezier || e == Ease::Elastic || e == Ease::Bounce; }

// 窓で編集している動き方: 選んだキー、または文字アニメ (登場・退場)
EaseCurve* curve_target() {
    if (!g.curve_anim.empty()) {
        for (TextAnimator& a : g.eval.text_animators) {
            if (a.id == g.curve_anim && a.kind == TextAnimKind::Entrance) return &a.curve;
        }
        return nullptr;
    }
    Track* tr = find_track(g.scene, g.key_target);
    if (!tr || g.key_index < 0 || g.key_index >= static_cast<int>(tr->keys.size())) return nullptr;
    return &tr->keys[static_cast<std::size_t>(g.key_index)];
}

// 窓をキーに向けて開く / 文字アニメに向けて開く
void open_curve_for_key() {
    g.curve_anim.clear();
    g.curve_open = true;
}
void open_curve_for_anim(const std::string& id) {
    g.curve_anim = id;
    g.curve_open = true;
}

// 曲線の点の番号。ベジェ曲線: 0 = 始点から出るハンドル、1 = 終点に入るハンドル、
// 2 + 3i = 中継点 i、3 + 3i = その入るハンドル、4 + 3i = その出るハンドル。
// Elastic: 0 = 山の時刻と揺れの減り方のつまみ、1・2 = 山の高さの線の左右の端。Bounce: 0 = 1 回目の谷。
// 位置は反転する前の形で返す (画面に描くときに反転する)
ImVec2 curve_point_pos(const EaseCurve& k, int id) {
    if (k.ease == Ease::Elastic) {
        if (id == 0) return ImVec2(k.elastic.peak, k.elastic.decay);
        return ImVec2(id == 1 ? 0.0f : 1.0f, 1.0f + k.elastic.amplitude);
    }
    if (k.ease == Ease::Bounce) return ImVec2(k.bounce.x, k.bounce.y);
    if (id == 0) return ImVec2(k.bezier[0], k.bezier[1]);
    if (id == 1) return ImVec2(k.bezier[2], k.bezier[3]);
    const CurvePoint& p = k.curve[static_cast<std::size_t>((id - 2) / 3)];
    switch ((id - 2) % 3) {
        case 0: return ImVec2(p.x, p.y);
        case 1: return ImVec2(p.in_x, p.in_y);
        default: return ImVec2(p.out_x, p.out_y);
    }
}
int curve_point_count(const EaseCurve& k) {
    if (k.ease == Ease::Elastic) return 3;
    if (k.ease == Ease::Bounce) return 1;
    return 2 + static_cast<int>(k.curve.size()) * 3;
}

// 点の左右の端 (中継点・ハンドルが時間を戻さないように x を収める範囲)
void curve_neighbors(const EaseCurve& k, std::size_t i, float& lo, float& hi) {
    lo = i == 0 ? 0.0f : k.curve[i - 1].x;
    hi = i + 1 < k.curve.size() ? k.curve[i + 1].x : 1.0f;
}

// ハンドルを連動させる: moved を動かしたら、反対側を一直線に (長さはそのまま)
void mirror_handle(CurvePoint& p, bool moved_out) {
    if (p.split) return;
    const float mx = moved_out ? p.out_x - p.x : p.in_x - p.x;
    const float my = moved_out ? p.out_y - p.y : p.in_y - p.y;
    const float ml = std::sqrt(mx * mx + my * my);
    float& ox = moved_out ? p.in_x : p.out_x;
    float& oy = moved_out ? p.in_y : p.out_y;
    const float ol = std::sqrt((ox - p.x) * (ox - p.x) + (oy - p.y) * (oy - p.y));
    if (ml < 1e-6f) return;
    ox = p.x - mx / ml * ol;
    oy = p.y - my / ml * ol;
}

// (x, y) は反転する前の形の位置
void set_curve_point(EaseCurve& k, int id, float x, float y) {
    if (k.ease == Ease::Elastic) {
        if (id == 0) {
            k.elastic.peak = std::clamp(x, kElasticPeakMin, kElasticPeakMax);
            k.elastic.decay = std::clamp(y, 0.0f, 1.0f);
        } else {
            k.elastic.amplitude = std::clamp(y - 1.0f, 0.0f, kElasticAmplitudeMax);
        }
        return;
    }
    if (k.ease == Ease::Bounce) {
        k.bounce.x = std::clamp(x, 0.05f, 0.98f);
        k.bounce.y = std::clamp(y, 0.02f, 0.99f);
        return;
    }
    y = std::clamp(y, -1.0f, 2.0f);
    if (id == 0 || id == 1) {
        k.bezier[id == 0 ? 0 : 2] = std::clamp(x, 0.0f, 1.0f);
        k.bezier[id == 0 ? 1 : 3] = y;
        return;
    }
    const std::size_t i = static_cast<std::size_t>((id - 2) / 3);
    CurvePoint& p = k.curve[i];
    float lo = 0.0f, hi = 1.0f;
    curve_neighbors(k, i, lo, hi);
    switch ((id - 2) % 3) {
        case 0: {
            // 中継点: ハンドルも一緒に動かす
            const float nx = std::clamp(x, lo + 0.001f, hi - 0.001f);
            const float dx = nx - p.x, dy = y - p.y;
            p.x = nx;
            p.y = y;
            p.in_x += dx;
            p.in_y += dy;
            p.out_x += dx;
            p.out_y += dy;
            break;
        }
        case 1:
            p.in_x = std::clamp(x, lo, p.x);
            p.in_y = y;
            mirror_handle(p, false);
            break;
        default:
            p.out_x = std::clamp(x, p.x, hi);
            p.out_y = y;
            mirror_handle(p, true);
            break;
    }
}

// x の所に中継点を足す (曲線の上に、そこの傾きに沿ったハンドルで)。x は反転する前の形の位置
void add_curve_point(EaseCurve& k, float x) {
    x = std::clamp(x, 0.02f, 0.98f);
    EaseCurve plain = k;
    plain.reverse = false;
    const float y = apply_ease_curve(plain, x);
    const float d = 0.01f;
    const float slope =
        (apply_ease_curve(plain, std::min(x + d, 1.0f)) - apply_ease_curve(plain, std::max(x - d, 0.0f))) / (2.0f * d);
    float lo = 0.0f, hi = 1.0f;
    for (const CurvePoint& p : k.curve) {
        if (p.x < x) lo = p.x;
        else if (p.x > x) {
            hi = p.x;
            break;
        }
    }
    const float h = std::min({0.1f, (x - lo) * 0.5f, (hi - x) * 0.5f});
    CurvePoint p{x, y, x - h, y - slope * h, x + h, y + slope * h, false};
    k.curve.push_back(p);
    std::stable_sort(k.curve.begin(), k.curve.end(), [](const CurvePoint& a, const CurvePoint& b) { return a.x < b.x; });
}

// 曲線を変えたことを知らせる: キーはシーンを直接、文字アニメは画面の値 (g.eval) を変えている
void curve_changed(bool commit) {
    g.view_dirty = true;
    if (!g.curve_anim.empty()) {
        g.edited = true;
        g.request_shapes = true;
    }
    if (commit) g.pending_commit = true;
}

void draw_curve_editor() {
    g.curve_hovered = false;
    if (!g.curve_open) return;
    EaseCurve* target = curve_target();
    if (!target || !has_curve_shape(target->ease)) {
        g.curve_open = false;
        g.curve_drag = -1;
        return;
    }
    EaseCurve& k = *target;
    const float dpi = ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowSize(ImVec2(360.0f * dpi, 460.0f * dpi), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("イージングの曲線", &g.curve_open,
                      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        g.curve_hovered = false;
        ImGui::End();
        return;
    }
    bool changed = false;
    if (!g.curve_anim.empty()) {
        ImGui::TextDisabled("文字アニメ (登場・退場) の動き方");
    } else {
        ImGui::TextDisabled("%s のキー", property_label(g.scene, g.key_target).c_str());
    }
    // 種類 (ベジェ曲線・Elastic・Bounce) と反転
    for (const Ease e : {Ease::Bezier, Ease::Elastic, Ease::Bounce}) {
        if (ImGui::RadioButton(ease_label(e), k.ease == e) && k.ease != e) {
            k.ease = e;
            g.curve_drag = -1;
            changed = true;
        }
        ImGui::SameLine();
    }
    if (ImGui::Checkbox("反転", &k.reverse)) changed = true;
    ImGui::SetItemTooltip("グラフを 180 度回した形にする (最後に行き過ぎる・跳ねる形 ⇄ 最初に行き過ぎる・跳ねる形)");
    if (k.ease == Ease::Bezier) {
        if (ImGui::Button("中継点を足す")) {
            // いちばん広い区間の真ん中に
            float best_lo = 0.0f, best_w = -1.0f, prev = 0.0f;
            for (std::size_t i = 0; i <= k.curve.size(); ++i) {
                const float next = i < k.curve.size() ? k.curve[i].x : 1.0f;
                if (next - prev > best_w) {
                    best_w = next - prev;
                    best_lo = prev;
                }
                prev = next;
            }
            add_curve_point(k, best_lo + best_w * 0.5f);
            changed = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("直線に戻す")) {
            k.curve.clear();
            k.bezier = {1.0f / 3.0f, 1.0f / 3.0f, 2.0f / 3.0f, 2.0f / 3.0f};
            changed = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("なめらか")) {
            k.curve.clear();
            k.bezier = {0.25f, 0.1f, 0.25f, 1.0f};
            changed = true;
        }
        ImGui::TextDisabled("点をドラッグ / ダブルクリックで中継点を足す / 中継点を右クリックでハンドル分離・削除");
    } else if (k.ease == Ease::Elastic) {
        if (ImGui::Button("初めの形に戻す")) {
            k.elastic = ElasticShape{};
            changed = true;
        }
        ImGui::TextDisabled("つまみ: 左右 = 揺れの速さ、上下 = 揺れの減り方 (下ほど長く揺れる)。横線: 最初の山の高さ");
    } else {
        if (ImGui::Button("初めの形に戻す")) {
            k.bounce = BounceShape{};
            changed = true;
        }
        ImGui::TextDisabled("1 回目の谷をドラッグ: 左へ寄せるほど跳ねる回数が増え、下げるほど高く跳ねる");
    }

    // 反転したときは点も 180 度回して描く
    const auto flip = [&](ImVec2 p) { return k.reverse ? ImVec2(1.0f - p.x, 1.0f - p.y) : p; };
    // 表示範囲: 拡大していなければ、曲線とつまみが入るように縦を決める (ドラッグ中は動かさない)
    if (!g.curve_zoomed && g.curve_drag < 0) {
        float lo = -0.25f, hi = 1.25f;
        for (int i = 0; i <= 200; ++i) {
            const float v = apply_ease_curve(k, static_cast<float>(i) / 200.0f);
            lo = std::min(lo, v - 0.1f);
            hi = std::max(hi, v + 0.1f);
        }
        for (int id = 0; id < curve_point_count(k); ++id) {
            const ImVec2 p = flip(curve_point_pos(k, id));
            lo = std::min(lo, p.y - 0.1f);
            hi = std::max(hi, p.y + 0.1f);
        }
        if (k.ease == Ease::Elastic) {  // 山の高さを上げられるように少し余裕を持たせる
            if (k.reverse) lo = std::min(lo, -k.elastic.amplitude - 0.35f);
            else hi = std::max(hi, 1.0f + k.elastic.amplitude + 0.35f);
        }
        g.curve_x0 = 0.0f;
        g.curve_x1 = 1.0f;
        g.curve_y0 = std::max(lo, -3.0f);
        g.curve_y1 = std::min(hi, 4.0f);
    }
    if (g.curve_zoomed) {
        ImGui::SameLine();
        if (ImGui::SmallButton("全体を表示")) g.curve_zoomed = false;
    }
    ImGui::TextDisabled("Ctrl+ホイール: 拡大縮小 / 中ドラッグ: 移動 / Shift: 縦か横だけ / Alt: グリッドに合わせる");

    // グラフ: 横 = 時間、縦 = 進み具合
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 size(std::max(avail.x, 100.0f), std::max(avail.y, 100.0f));
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##curve", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    g.curve_hovered = hovered || ImGui::IsItemActive();
    const float pad_l = 34.0f * dpi, pad = 14.0f * dpi;
    const float gw = size.x - pad_l - pad, gh = size.y - pad * 2.0f;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // Ctrl+ホイール: カーソルの所を中心に拡大縮小。中ドラッグ: 移動
    {
        const ImGuiIO& io = ImGui::GetIO();
        const float sx = (g.curve_x1 - g.curve_x0) / gw, sy = (g.curve_y1 - g.curve_y0) / gh;
        if (hovered && io.KeyCtrl && io.MouseWheel != 0.0f) {
            const float mx = g.curve_x0 + (mouse.x - o.x - pad_l) * sx;
            const float my = g.curve_y1 - (mouse.y - o.y - pad) * sy;
            const float f = std::pow(0.8f, io.MouseWheel);
            const float w = std::clamp((g.curve_x1 - g.curve_x0) * f, 0.002f, 4.0f);
            const float h = std::clamp((g.curve_y1 - g.curve_y0) * f, 0.002f, 8.0f);
            const float rx = (mx - g.curve_x0) / (g.curve_x1 - g.curve_x0), ry = (my - g.curve_y0) / (g.curve_y1 - g.curve_y0);
            g.curve_x0 = mx - rx * w;
            g.curve_x1 = g.curve_x0 + w;
            g.curve_y0 = my - ry * h;
            g.curve_y1 = g.curve_y0 + h;
            g.curve_zoomed = true;
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f)) {
            g.curve_x0 -= io.MouseDelta.x * sx;
            g.curve_x1 -= io.MouseDelta.x * sx;
            g.curve_y0 += io.MouseDelta.y * sy;
            g.curve_y1 += io.MouseDelta.y * sy;
            g.curve_zoomed = true;
        }
    }
    const float x0 = g.curve_x0, x1 = g.curve_x1, y_min = g.curve_y0, y_max = g.curve_y1;
    const auto to_screen = [&](ImVec2 p) {
        return ImVec2(o.x + pad_l + (p.x - x0) / (x1 - x0) * gw, o.y + pad + (y_max - p.y) / (y_max - y_min) * gh);
    };
    const auto from_screen = [&](ImVec2 q) {
        return ImVec2(x0 + (q.x - o.x - pad_l) / gw * (x1 - x0), y_max - (q.y - o.y - pad) / gh * (y_max - y_min));
    };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(o, ImVec2(o.x + size.x, o.y + size.y), IM_COL32(30, 30, 34, 255));
    dl->PushClipRect(ImVec2(o.x + pad_l, o.y + pad), ImVec2(o.x + pad_l + gw, o.y + pad + gh), true);
    // グリッド: 見えている幅に合わせて間隔を細かくする (0.25 → 0.1 → 0.05 → …)。さらに 1/5 の細い線
    const auto grid_step = [](float range) {
        static const float kSteps[] = {0.25f, 0.1f, 0.05f, 0.025f, 0.01f, 0.005f, 0.0025f, 0.001f, 0.0005f};
        for (const float st : kSteps) {
            if (range / st >= 4.0f) return st;
        }
        return 0.0002f;
    };
    const float step_x = grid_step(x1 - x0), step_y = grid_step(y_max - y_min);
    const float fine_x = step_x / 5.0f, fine_y = step_y / 5.0f;
    const bool show_fine_x = fine_x / (x1 - x0) * gw >= 6.0f, show_fine_y = fine_y / (y_max - y_min) * gh >= 6.0f;
    const auto grid_lines = [&](float lo, float hi, float st, bool vertical, ImU32 col, bool labels) {
        for (float v = std::ceil(lo / st) * st; v <= hi; v += st) {
            const bool edge = std::abs(v) < st * 1e-3f || std::abs(v - 1.0f) < st * 1e-3f;
            const ImU32 c = labels && edge ? IM_COL32(120, 120, 120, 255) : col;
            if (vertical) dl->AddLine(to_screen(ImVec2(v, y_min)), to_screen(ImVec2(v, y_max)), c);
            else dl->AddLine(to_screen(ImVec2(x0, v)), to_screen(ImVec2(x1, v)), c);
        }
    };
    if (show_fine_x) grid_lines(x0, x1, fine_x, true, IM_COL32(42, 42, 47, 255), false);
    if (show_fine_y) grid_lines(y_min, y_max, fine_y, false, IM_COL32(42, 42, 47, 255), false);
    grid_lines(x0, x1, step_x, true, IM_COL32(62, 62, 68, 255), true);
    grid_lines(y_min, y_max, step_y, false, IM_COL32(62, 62, 68, 255), true);
    dl->PopClipRect();
    // 縦の目盛りの数字
    for (float v = std::ceil(y_min / step_y) * step_y; v <= y_max; v += step_y) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%g", std::abs(v) < step_y * 1e-3f ? 0.0 : static_cast<double>(v));
        const ImVec2 q = to_screen(ImVec2(x0, v));
        dl->AddText(ImVec2(o.x + 2.0f * dpi, q.y - ImGui::GetFontSize() * 0.5f), IM_COL32(150, 150, 150, 255), buf);
    }
    // Alt で合わせるグリッド (見えている細かい方)
    const float snap_x = show_fine_x ? fine_x : step_x, snap_y = show_fine_y ? fine_y : step_y;
    dl->PushClipRect(ImVec2(o.x + pad_l - 6.0f * dpi, o.y), ImVec2(o.x + size.x, o.y + size.y), true);
    // 曲線 (実際の計算で描く。Elastic・Bounce は細かく折れるので点を多めに)
    const int steps = k.ease == Ease::Bezier ? 240 : 800;
    ImVec2 prev = to_screen(ImVec2(0.0f, 0.0f));
    for (int i = 1; i <= steps; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(steps);
        const ImVec2 q = to_screen(ImVec2(u, apply_ease_curve(k, u)));
        dl->AddLine(prev, q, IM_COL32(255, 200, 60, 255), 2.0f);
        prev = q;
    }
    // ハンドルの線
    const ImU32 handle_col = IM_COL32(150, 190, 255, 255);
    const auto line = [&](ImVec2 a, ImVec2 b) { dl->AddLine(to_screen(flip(a)), to_screen(flip(b)), handle_col); };
    if (k.ease == Ease::Bezier) {
        line(ImVec2(0.0f, 0.0f), curve_point_pos(k, 0));
        line(ImVec2(1.0f, 1.0f), curve_point_pos(k, 1));
        for (const CurvePoint& p : k.curve) {
            line(ImVec2(p.in_x, p.in_y), ImVec2(p.x, p.y));
            line(ImVec2(p.x, p.y), ImVec2(p.out_x, p.out_y));
        }
    } else if (k.ease == Ease::Elastic) {
        line(ImVec2(k.elastic.peak, 1.0f), curve_point_pos(k, 0));
        line(curve_point_pos(k, 1), curve_point_pos(k, 2));
    }
    // 点
    const int count = curve_point_count(k);
    int hit = -1;
    float hit_d = 9.0f * dpi;
    for (int id = 0; id < count; ++id) {
        const ImVec2 q = to_screen(flip(curve_point_pos(k, id)));
        const float d = std::sqrt((q.x - mouse.x) * (q.x - mouse.x) + (q.y - mouse.y) * (q.y - mouse.y));
        if (d < hit_d) {
            hit_d = d;
            hit = id;
        }
    }
    if (hit < 0 && k.ease == Ease::Elastic) {
        // 山の高さの線は、端でなくても線の上ならつかめる
        const float ly = to_screen(flip(curve_point_pos(k, 1))).y;
        if (std::abs(mouse.y - ly) < 5.0f * dpi && mouse.x >= o.x + pad_l && mouse.x <= o.x + pad_l + gw) hit = 1;
    }
    for (int id = 0; id < count; ++id) {
        const ImVec2 q = to_screen(flip(curve_point_pos(k, id)));
        const bool hot = id == hit || id == g.curve_drag || (k.ease == Ease::Elastic && id >= 1 && (hit >= 1 || g.curve_drag >= 1));
        const bool anchor = k.ease != Ease::Bezier || (id >= 2 && (id - 2) % 3 == 0);
        if (anchor) {
            const float r = 5.0f * dpi;
            dl->AddRectFilled(ImVec2(q.x - r, q.y - r), ImVec2(q.x + r, q.y + r),
                              hot ? IM_COL32(255, 255, 255, 255) : IM_COL32(255, 200, 60, 255));
        } else {
            dl->AddCircleFilled(q, 4.5f * dpi, hot ? IM_COL32(255, 255, 255, 255) : handle_col);
        }
    }
    dl->AddCircleFilled(to_screen(ImVec2(0.0f, 0.0f)), 3.5f * dpi, IM_COL32(200, 200, 200, 255));
    dl->AddCircleFilled(to_screen(ImVec2(1.0f, 1.0f)), 3.5f * dpi, IM_COL32(200, 200, 200, 255));
    dl->PopClipRect();

    // 操作
    if (ImGui::IsItemActivated() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        g.curve_drag = hit;
        if (hit >= 0) g.curve_drag_from = flip(curve_point_pos(k, hit));
    }
    if (g.curve_drag >= 0 && g.curve_drag < count && ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        // 画面 (反転した後) の位置で決める: Alt でグリッドに合わせ、Shift で縦か横だけに動かす
        ImVec2 q = from_screen(mouse);
        const ImGuiIO& io = ImGui::GetIO();
        if (io.KeyAlt) {
            q.x = std::round(q.x / snap_x) * snap_x;
            q.y = std::round(q.y / snap_y) * snap_y;
        }
        if (io.KeyShift) {
            const ImVec2 a = to_screen(g.curve_drag_from), b = to_screen(q);
            if (std::abs(b.x - a.x) >= std::abs(b.y - a.y)) q.y = g.curve_drag_from.y;
            else q.x = g.curve_drag_from.x;
        }
        const ImVec2 p = flip(q);
        set_curve_point(k, g.curve_drag, p.x, p.y);
        curve_changed(false);
    }
    if (ImGui::IsItemDeactivated() && g.curve_drag >= 0) {
        g.curve_drag = -1;
        curve_changed(true);
    }
    if (k.ease == Ease::Bezier && hovered && hit < 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        g.curve_drag = -1;
        add_curve_point(k, flip(from_screen(mouse)).x);
        changed = true;
    }
    static int menu_point = -1;
    if (k.ease == Ease::Bezier && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hit >= 2) {
        menu_point = (hit - 2) / 3;
        ImGui::OpenPopup("##curvemenu");
    }
    if (ImGui::BeginPopup("##curvemenu")) {
        if (k.ease == Ease::Bezier && menu_point >= 0 && menu_point < static_cast<int>(k.curve.size())) {
            CurvePoint& p = k.curve[static_cast<std::size_t>(menu_point)];
            if (ImGui::Selectable(p.split ? "ハンドルを連動させる" : "ハンドルを分離する")) {
                p.split = !p.split;
                if (!p.split) mirror_handle(p, true);
                changed = true;
            }
            if (ImGui::Selectable("中継点を消す")) {
                k.curve.erase(k.curve.begin() + menu_point);
                changed = true;
            }
        }
        ImGui::EndPopup();
    }
    if (changed) curve_changed(true);
    ImGui::End();
}

//---------------------------------------------------------------------
//	画面: 全体
//---------------------------------------------------------------------
void draw_toolbar() {
    if (g.has_doc) {
        ImGui::BeginDisabled(!g.history.can_undo());
        if (ImGui::Button("元に戻す")) later(undo);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!g.history.can_redo());
        if (ImGui::Button("やり直す")) later(redo);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::Checkbox("ドラッグ中も本体に反映", &g.live_update);
        ImGui::SetItemTooltip("オフ: 離したときに本体へ反映 (軽い)。オン: ドラッグ中も 0.15 秒ごとに反映");
        ImGui::SameLine();
        ImGui::TextDisabled("| 視点 %.1fms 形 %.1fms", g.view_ms, g.worker ? g.worker->last_build_ms() : 0.0);
        if (g.worker && !g.worker->idle()) {
            ImGui::SameLine();
            ImGui::TextDisabled("| 形を作っています...");
        }
    }
    if (!g.status.empty()) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%s", u8(g.status).c_str());
    if (!g.device_error.empty()) ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", u8(g.device_error).c_str());
}

void draw_no_document() {
    ImGui::TextWrapped("「3Dシーン」オブジェクトを選ぶと、そのシーンを編集できます。");
    ImGui::Spacing();
    ImGui::TextDisabled("本体でメディアオブジェクト「3Dシーン」を追加して選ぶか、「エディタで開く」を押してください。");
}

void draw_ui() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##editor", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    // 再生・出力中は編集を受け付けない (本体へ書き戻せないため)
    const bool locked = g.edit_state != EDIT_HANDLE::EDIT_STATE_EDIT;
    draw_toolbar();
    if (!g.has_doc) {
        draw_no_document();
        ImGui::End();
        return;
    }
    if (locked) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "再生・出力中は編集できません");
    ImGui::BeginDisabled(locked);
    const float left_w = 190.0f * ImGui::GetStyle().FontScaleDpi;
    const float right_w = 330.0f * ImGui::GetStyle().FontScaleDpi;
    const float timeline_h = 170.0f * ImGui::GetStyle().FontScaleDpi;
    const float top_h = std::max(ImGui::GetContentRegionAvail().y - timeline_h - ImGui::GetStyle().ItemSpacing.y, 100.0f);
    ImGui::BeginChild("outliner", ImVec2(left_w, top_h), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    draw_outliner();
    ImGui::EndChild();
    ImGui::SameLine();
    const float mid_w = std::max(ImGui::GetContentRegionAvail().x - right_w - ImGui::GetStyle().ItemSpacing.x, 50.0f);
    ImGui::BeginChild("view", ImVec2(mid_w, top_h), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    g.view_min = ImGui::GetWindowPos();
    g.view_max = ImVec2(g.view_min.x + ImGui::GetWindowSize().x, g.view_min.y + ImGui::GetWindowSize().y);
    draw_view();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("inspector", ImVec2(0.0f, top_h), ImGuiChildFlags_Borders);
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 7.0f);
    draw_inspector();
    ImGui::PopItemWidth();
    ImGui::EndChild();
    ImGui::BeginChild("timeline", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    draw_timeline();
    ImGui::EndChild();
    ImGui::EndDisabled();

    // 元に戻す・やり直す (入力欄で文字を打っているときは入力欄の方が優先)
    if (!locked && !ImGui::GetIO().WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false) && !ImGui::GetIO().KeyCtrl) {
            if (g.playing) {
                stop_playback();
            } else {
                start_playback();
            }
        }
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) later(undo);
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y) ||
            ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z)) {
            later(redo);
        }
    }
    ImGui::End();
    if (!locked) draw_curve_editor();
}

// 1 フレーム描く
void frame() {
    if (!ensure_imgui()) return;
    ensure_back_buffer();
    if (!g.back_rtv) return;

    g.in_frame = true;
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    if (g.has_doc) {
        if (g.playing && g.edit_state != EDIT_HANDLE::EDIT_STATE_EDIT) g.playing = false;
        advance_playback();
        refresh_eval();
        g.eval_before = g.eval;
        g.edited = false;
    }
    draw_ui();
    // 項目・視点・曲線の上、メニューを出しているときは、右クリックで本体の窓のメニューを出さない
    g.block_context_menu = ImGui::IsAnyItemHovered() || ImGui::IsAnyItemActive() ||
                           ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    ImGui::Render();
    g.in_frame = false;
    // 画面で変えた値をシーンへ戻す (アニメしている値は今の時間のキーへ)
    if (g.has_doc && g.edited) {
        g.scene = apply_edit(g.scene, g.eval_before, g.eval, snap_time(g.time), key_tolerance());
        g.view_dirty = true;
        stop_playback();  // 値を変えたら止める (動いている時間にキーを打たないように)
    }

    // 操作の確定・形の頼み直し
    const auto now = std::chrono::steady_clock::now();
    const bool interacting = ImGui::IsAnyItemActive();
    if (g.has_doc && (g.request_shapes || g.view_dirty)) update_shown();
    if (g.has_doc) {
        if (g.wheel_pending && now >= g.wheel_deadline && !interacting) {
            g.wheel_pending = false;
            g.pending_commit = true;
        }
        if (!g.pending_commit && g.live_update && interacting && g.view_dirty && now - g.last_live >= kLiveCommitInterval) {
            g.last_live = now;
            g.live_push = true;
        }
        // 本体のカーソルを動かす (時間をドラッグしている間は間引く)
        if (g.seek_pending && (!g.scrubbing || now - g.last_seek >= kSeekInterval)) {
            g.seek_pending = false;
            later(seek_host);
        }
        if (g.worker && (g.request_shapes || interacting != g.interacting)) {
            g.worker->request(g.shown, interacting);
            g.request_shapes = false;
        }
    }
    g.interacting = interacting;

    render_view();

    const float clear[4] = {0.08f, 0.08f, 0.09f, 1.0f};
    ID3D11RenderTargetView* rtv = g.back_rtv.Get();
    g.context->OMSetRenderTargets(1, &rtv, nullptr);
    g.context->ClearRenderTargetView(rtv, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g.swap_chain->Present(1, 0);

    // 操作中・入力中・確定待ちは描き続ける。それ以外は入力が来るまで描かない
    if (!g.deferred.empty() || g.pending_commit || g.live_push) PostMessageW(g.hwnd, WM_APP_DEFERRED, 0, 0);
    if (g.extra_frames > 0) --g.extra_frames;
    const bool keep = interacting || g.playing || ImGui::GetIO().WantTextInput || g.extra_frames > 0 || g.wheel_pending ||
                      (g.worker && !g.worker->idle());
    if (keep) {
        SetTimer(g.hwnd, kFrameTimer, kFrameTimerMs, nullptr);
    } else {
        KillTimer(g.hwnd, kFrameTimer);
    }
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (g.imgui_ready && ImGui::GetCurrentContext()) {
        if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wparam, lparam)) return TRUE;
    }
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            if (g.in_frame) return 0;  // 入れ子にしない
            try {
                frame();
            } catch (...) {
                log_warn(L"[scene3d] エディタの描画で例外が発生しました");
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
            request_frame();
            return 0;
        case WM_TIMER:
            if (wparam == kFrameTimer) InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_RBUTTONDOWN: {
            const auto x = static_cast<float>(GET_X_LPARAM(lparam)), y = static_cast<float>(GET_Y_LPARAM(lparam));
            g.right_down_in_view = x >= g.view_min.x && x < g.view_max.x && y >= g.view_min.y && y < g.view_max.y;
            [[fallthrough]];
        }
        case WM_LBUTTONDOWN:
        case WM_MBUTTONDOWN:
            // 本体の中にはめ込まれた窓でもキーボード (日本語入力を含む) を受け取れるように
            if (GetFocus() != hwnd) SetFocus(hwnd);
            request_frame();
            break;
        case WM_SYSCOMMAND:
            // 曲線の窓で Alt (グリッドに合わせる) を使うので、本体のメニューを開かない
            if ((wparam & 0xFFF0) == SC_KEYMENU && g.curve_hovered) return 0;
            break;
        case WM_MOUSEMOVE:
        case WM_MOUSEWHEEL:
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
        case WM_MBUTTONUP:
        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP:
            request_frame();
            if (wparam == VK_MENU && g.curve_hovered) return 0;  // 本体のメニューに Alt を渡さない
            break;
        case WM_CHAR:
        case WM_IME_COMPOSITION:
        case WM_IME_ENDCOMPOSITION:
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
        case WM_MOUSELEAVE:
            request_frame();
            break;
        case WM_CONTEXTMENU:
            // 右クリック・右ドラッグはエディタで使うので、本体の窓のメニューに渡さない (何もない所では渡す)
            if (g.block_context_menu || g.right_down_in_view) {
                g.right_down_in_view = false;
                return 0;
            }
            {
                // 視点 (絵のまわりの暗い所も含む) は右ドラッグで使うので、項目の状態によらず止める
                POINT pt{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
                if (pt.x == -1 && pt.y == -1) break;  // キーボードから (Shift+F10 など)
                ScreenToClient(hwnd, &pt);
                const auto x = static_cast<float>(pt.x), y = static_cast<float>(pt.y);
                if (x >= g.view_min.x && x < g.view_max.x && y >= g.view_min.y && y < g.view_max.y) return 0;
            }
            break;
        case WM_GETDLGCODE:
            // 矢印キー・Tab・Enter も自分で受け取る (本体のダイアログ処理に取られないように)
            return DLGC_WANTALLKEYS | DLGC_WANTCHARS | DLGC_WANTARROWS | DLGC_WANTTAB;
        case WM_SHOWWINDOW:
            if (wparam) follow_focus(false, nullptr);
            break;
        case WM_APP_EVENT: {
            const auto type = static_cast<EVENT_TYPE>(wparam);
            if (type == EVENT_TYPE::CHANGE_FOCUS_OBJECT || type == EVENT_TYPE::UPDATE_OBJECT) {
                follow_focus(false, nullptr);
            } else if (type == EVENT_TYPE::CHANGE_EDIT_STATE) {
                refresh_focus();
                if (g.edit_state == EDIT_HANDLE::EDIT_STATE_EDIT && g.status.find(L"再生・出力中") != std::wstring::npos) {
                    g.status.clear();
                    if (g.has_doc) push_to_host(false);  // 止めたら、再生中に反映できなかった分を反映する
                }
                request_frame();
            }
            return 0;
        }
        case WM_APP_OPEN:
            follow_focus(true, reinterpret_cast<OBJECT_HANDLE>(lparam));
            return 0;
        case WM_APP_DEFERRED: {
            try {
                auto tasks = std::move(g.deferred);
                g.deferred.clear();
                for (auto& t : tasks) t();
                if (g.pending_commit) {
                    g.pending_commit = false;
                    g.request_shapes = true;
                    commit();
                } else if (g.live_push) {
                    push_to_host(true);
                }
                g.live_push = false;
            } catch (...) {
                log_warn(L"[scene3d] エディタの処理で例外が発生しました");
            }
            request_frame();
            return 0;
        }
        case WM_APP_RENDERED:
            if (g.has_doc) {
                const std::uint64_t before = g.look_version;
                const bool had = g.has_look;
                const std::uint64_t time_before = g.host_time_version;
                refresh_look();
                refresh_host_time();
                if (g.look_version != before || g.has_look != had || g.host_time_version != time_before) request_frame();
            }
            return 0;
        case WM_APP_SHAPES:
            g.view_dirty = true;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace

//---------------------------------------------------------------------
//	公開
//---------------------------------------------------------------------
void editor_create(HOST_APP_TABLE* host) {
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = window_proc;
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc)) {
        log_warn(L"[scene3d] エディタの窓のクラスを登録できません");
        return;
    }
    // 親を指定せずに WS_CHILD は作れないので WS_POPUP で作る (SDK サンプル WindowClient.cpp と同じ)
    g.hwnd = CreateWindowExW(0, kWindowClass, kWindowName, WS_POPUP, CW_USEDEFAULT, CW_USEDEFAULT, 960, 600, nullptr,
                             nullptr, inst, nullptr);
    if (!g.hwnd) {
        log_warn(L"[scene3d] エディタの窓を作れません");
        return;
    }
    g.glyphs = std::make_unique<DWriteGlyphFactory>(state().dwrite.Get());
    const HWND hwnd = g.hwnd;
    g.worker = std::make_unique<ShapeWorker>(*g.glyphs, &state().shapes,
                                             [hwnd] { PostMessageW(hwnd, WM_APP_SHAPES, 0, 0); });
    host->register_window_client(kWindowName, g.hwnd);
}

void editor_on_event(EVENT_TYPE type) {
    if (g.hwnd) PostMessageW(g.hwnd, WM_APP_EVENT, static_cast<WPARAM>(type), 0);
}

void editor_open_object(OBJECT_HANDLE object) {
    if (g.hwnd) PostMessageW(g.hwnd, WM_APP_OPEN, 0, reinterpret_cast<LPARAM>(object));
}

void editor_notify_rendered(OBJECT_HANDLE) {
    // ダイアログの文字が変わったかもしれない (本体のスレッドから。窓のスレッドで調べる)
    if (g.hwnd) PostMessageW(g.hwnd, WM_APP_RENDERED, 0, 0);
}

void editor_shutdown() {
    g.worker.reset();  // 裏のスレッドを止める
    if (g.imgui_ready) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        g.imgui_ready = false;
    }
    if (g.has_doc && g.object) SceneStore::instance().release(g.object);
    g.renderer.reset();
    g.view_srv.Reset();
    g.view_tex.Reset();
    g.back_rtv.Reset();
    g.swap_chain.Reset();
    g.context.Reset();
    g.device.Reset();
    g.glyphs.reset();
}

}  // namespace scene3d::plugin
