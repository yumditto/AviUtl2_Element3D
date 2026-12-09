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
#include <functional>
#include <iterator>
#include <memory>
#include <string>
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
#include "scene3d/scene_io.hpp"
#include "scene3d/shape_worker.hpp"
#include "scene_renderer.hpp"
#include "scene_store.hpp"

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
constexpr UINT_PTR kFrameTimer = 1;           // 操作中・入力中に画面を描き続けるタイマー
constexpr UINT kFrameTimerMs = 16;
constexpr auto kWheelCommitDelay = std::chrono::milliseconds(400);  // ホイールが止まってから保存するまで
constexpr auto kLiveCommitInterval = std::chrono::milliseconds(150);  // 「ドラッグ中も本体に反映」の間隔
constexpr int kMaxViewportSize = 4096;

const char* const kBevelNames[] = {"平ら", "丸み", "くぼみ", "階段", "二段面取り", "S字", "溝", "玉縁"};
const char* const kEnvNames[] = {"スタジオ", "暖色スタジオ", "ネオン", "屋外", "黒バック"};
const char* const kMaterialNames[] = {"金",        "銀",          "銅",           "クローム",
                                      "赤メタ",    "青メタ",      "緑メタ",       "ピンクゴールド",
                                      "白プラスチック", "黒プラスチック", "クリスタル", "ダイヤ"};
const char* const kAlignNames[] = {"左揃え", "中央揃え", "右揃え"};
static_assert(std::size(kBevelNames) == text3d::kBevelProfileCount, "BevelProfile と合わせる");
static_assert(std::size(kEnvNames) == text3d::kEnvPresetCount, "EnvPreset と合わせる");
static_assert(std::size(kMaterialNames) == text3d::kMaterialPresetCount, "MaterialPreset と合わせる");

enum class Selection { None, Object, Material, Camera, Environment, Settings };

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

    // 開いているシーン
    bool has_doc = false;
    std::wstring path;
    Scene scene;      // 編集中 (ドラッグ中の値も入る)
    Scene committed;  // 最後に確定した値 (元に戻すの履歴に積む「操作の前」)
    History history;
    std::wstring save_error;
    bool request_shapes = true;  // 形を頼み直す
    bool pending_commit = false;
    bool view_drag_changed = false;
    bool wheel_pending = false;
    std::chrono::steady_clock::time_point wheel_deadline{};
    bool live_update = false;  // ドラッグ中も本体に反映
    std::chrono::steady_clock::time_point last_live{};
    bool interacting = false;

    // 本体のオブジェクト
    OBJECT_HANDLE object = nullptr;      // 開いているシーンを描いているオブジェクト (内部データを書き換える先)
    OBJECT_HANDLE focus = nullptr;       // 選択中のオブジェクト
    bool focus_is_ours = false;
    std::wstring focus_path;             // 選択中のオブジェクトのシーンファイル
    int edit_state = EDIT_HANDLE::EDIT_STATE_EDIT;
    std::wstring status;

    // 選択
    Selection sel = Selection::None;
    std::string sel_id;

    // フォント名の一覧 (本体の enum_font_name)
    std::vector<std::string> fonts;
    bool fonts_loaded = false;
    std::string font_filter;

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

const char* or_dash(const std::string& s) { return s.empty() ? "(名前なし)" : s.c_str(); }

// フレームを描き終えてから行う (WM_APP_DEFERRED)
void later(std::function<void()> fn) { g.deferred.push_back(std::move(fn)); }

Object* selected_object() {
    if (g.sel != Selection::Object) return nullptr;
    for (Object& o : g.scene.objects) {
        if (o.id == g.sel_id) return &o;
    }
    return nullptr;
}

Material* selected_material() {
    if (g.sel != Selection::Material) return nullptr;
    for (Material& m : g.scene.materials) {
        if (m.id == g.sel_id) return &m;
    }
    return nullptr;
}

Camera* edit_camera() {
    for (Camera& c : g.scene.cameras) {
        if (c.id == g.scene.active_camera) return &c;
    }
    return g.scene.cameras.empty() ? nullptr : &g.scene.cameras.front();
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
        std::string path;
    } p;
    edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        q.focus = es->get_focus_object ? es->get_focus_object() : nullptr;
        if (!q.focus || !es->find_effect) return;
        EFFECT_HANDLE effect = es->find_effect(q.focus, kFilterName);
        q.ours = effect != nullptr;
        if (effect && es->get_effect_item_value) {
            if (const char* v = es->get_effect_item_value(effect, kItemSceneFile)) q.path = v;
        }
    });
    g.focus = p.focus;
    g.focus_is_ours = p.ours;
    g.focus_path = from_utf8(p.path);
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

// 本体のフォント名の一覧 (初めて要るときに読む)
void load_fonts() {
    if (g.fonts_loaded) return;
    g.fonts_loaded = true;
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->enum_font_name) return;
    edit->enum_font_name(&g.fonts, [](void* param, LPCWSTR name) {
        if (name) static_cast<std::vector<std::string>*>(param)->push_back(to_utf8(name));
    });
    std::sort(g.fonts.begin(), g.fonts.end());
    g.fonts.erase(std::unique(g.fonts.begin(), g.fonts.end()), g.fonts.end());
}

// 本体が持つフォント (本体のフォントフォルダの分を含む) を、裏のスレッドで使えるように覚える
void remember_scene_fonts() {
    EDIT_HANDLE* edit = state().edit;
    if (!g.glyphs || !edit || !edit->call_read_section_param) return;
    std::vector<std::string> wanted;
    for (const Object& o : g.scene.objects) {
        if (o.type == ObjectType::Text && !o.text.font.empty() && !g.glyphs->knows_font(o.text.font)) {
            wanted.push_back(o.text.font);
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
    if (g.has_doc) SceneStore::instance().release(g.path);
    g.has_doc = false;
    g.path.clear();
    g.scene = Scene{};
    g.committed = Scene{};
    g.history.clear();
    g.save_error.clear();
    g.view_dirty = true;
}

void select_first() {
    if (!g.scene.objects.empty()) {
        g.sel = Selection::Object;
        g.sel_id = g.scene.objects.front().id;
    } else {
        g.sel = Selection::Camera;
        g.sel_id.clear();
    }
}

bool open_document(const std::wstring& path, OBJECT_HANDLE object) {
    if (g.has_doc && normalize_path_key(path) == normalize_path_key(g.path)) {
        g.object = object;
        return true;
    }
    std::string bytes;
    Scene loaded;
    if (!read_file_bytes(path, bytes)) {
        g.status = L"シーンファイルを読めません: " + path;
        return false;
    }
    const LoadResult r = parse_scene(bytes, loaded);
    if (!r.ok) {
        g.status = L"シーンファイルの形式が違います (" + from_utf8(r.error) + L"): " + path;
        log_warn(L"[scene3d] " + g.status);
        return false;
    }
    close_document();
    g.has_doc = true;
    g.path = path;
    g.object = object;
    g.scene = std::move(loaded);
    g.committed = g.scene;
    g.status.clear();
    for (const std::string& w : r.warnings) log_warn(L"[scene3d] " + from_utf8(w) + L": " + path);
    SceneStore::instance().publish(g.path, std::make_shared<const Scene>(g.scene));
    select_first();
    remember_scene_fonts();
    g.request_shapes = true;
    g.view_dirty = true;
    return true;
}

bool save_document() {
    if (!g.has_doc) return false;
    if (!write_file_atomic(g.path, write_scene(g.scene))) {
        g.save_error = L"保存できませんでした";
        log_warn(L"[scene3d] シーンファイルを保存できません: " + g.path);
        return false;
    }
    g.save_error.clear();
    return true;
}

// 本体へ今の中身を渡す (live: ドラッグ中の途中経過。ファイルには保存しない)
void push_to_host(bool live) {
    SceneStore::instance().publish(g.path, std::make_shared<const Scene>(g.scene));
    if (!live) save_document();
    const bool bumped = bump_host_revision();
    if (live) return;
    if (bumped) {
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

// 選択中の「3Dシーン」オブジェクトに新しいシーンを作って結び付ける
void create_scene_for_focus() {
    if (!g.focus || !g.focus_is_ours) return;
    std::wstring chosen;
    if (!choose_save_path(g.hwnd, L"新しい3Dシーンの保存先", L"", L"scene.t3dscene", chosen)) return;
    if (!create_scene_file(chosen, host_settings())) {
        g.status = L"シーンファイルを作れません: " + chosen;
        return;
    }
    EDIT_HANDLE* edit = state().edit;
    struct Param {
        OBJECT_HANDLE object;
        std::string path;
        bool ok = false;
    } p{g.focus, u8(chosen)};
    const bool called = edit && edit->call_edit_section_param &&
                        edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
                            auto& q = *static_cast<Param*>(param);
                            EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
                            q.ok = effect && es->set_effect_item_value &&
                                   es->set_effect_item_value(effect, kItemSceneFile, q.path.c_str());
                        });
    if (!called || !p.ok) {
        g.status = L"オブジェクトのシーンファイルを書き換えられません (再生・出力中?)";
        return;
    }
    open_document(chosen, g.focus);
}

// 選択中のオブジェクトが変わった・「エディタで開く」が押された: そのシーンを開く
void follow_focus(bool forced, OBJECT_HANDLE forced_object) {
    refresh_focus();
    if (forced && forced_object) {
        g.focus = forced_object;
        g.focus_is_ours = true;
    }
    if (g.focus && g.focus_is_ours && !g.focus_path.empty()) {
        open_document(g.focus_path, g.focus);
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
    in.scene = &g.scene;
    in.owner = &g;
    in.scene_dir = directory_of(g.path);
    in.quality = g.scene.render.preview;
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

// 質感の id を選ぶ (allow_empty: 「前面と同じ」などの空の選択肢)
bool combo_material(const char* label, std::string* id, const char* empty_label) {
    const Material* cur = id->empty() ? nullptr : find_material(g.scene, *id);
    const std::string preview = cur ? or_dash(cur->name) : (id->empty() ? empty_label : "(無い質感)");
    bool changed = false;
    if (ImGui::BeginCombo(label, preview.c_str())) {
        if (empty_label && ImGui::Selectable(empty_label, id->empty()) && !id->empty()) {
            id->clear();
            changed = true;
            track(true);
        }
        for (const Material& m : g.scene.materials) {
            ImGui::PushID(m.id.c_str());
            if (ImGui::Selectable(or_dash(m.name), m.id == *id) && m.id != *id) {
                *id = m.id;
                changed = true;
                track(true);
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return changed;
}

//---------------------------------------------------------------------
//	画面: 左 (一覧)
//---------------------------------------------------------------------
void add_text_object() {
    Object o;
    o.id = make_unique_id(g.scene, "o");
    o.name = "文字";
    o.type = ObjectType::Text;
    o.text.string = "大当り";
    o.text.size = static_cast<float>(g.scene.settings.height) * 0.2f;
    o.text.depth = o.text.size * 0.2f;
    o.bevel.width = o.text.size * 0.03f;
    o.bevel.depth = o.bevel.width;
    if (!g.scene.materials.empty()) o.materials.front = g.scene.materials.front().id;
    g.scene.objects.push_back(o);
    g.sel = Selection::Object;
    g.sel_id = o.id;
    g.request_shapes = true;
    g.view_dirty = true;
    g.pending_commit = true;
}

void add_material() {
    Material m;
    m.id = make_unique_id(g.scene, "m");
    m.name = "銀";
    m.preset = text3d::MaterialPreset::Silver;
    const text3d::PbrMaterial p = text3d::preset_material(*m.preset);
    m.base_color = p.base_color;
    m.metallic = p.metallic;
    m.roughness = p.roughness;
    m.emission = p.emission;
    g.scene.materials.push_back(m);
    g.sel = Selection::Material;
    g.sel_id = m.id;
    g.view_dirty = true;
    g.pending_commit = true;
}

void delete_selected() {
    if (g.sel == Selection::Object) {
        auto& v = g.scene.objects;
        const auto it = std::find_if(v.begin(), v.end(), [](const Object& o) { return o.id == g.sel_id; });
        if (it == v.end()) return;
        // 子は親なしにする (アニメの行き先は validate で警告になるので、ここでは消さない)
        for (Object& o : v) {
            if (o.parent == g.sel_id) o.parent.clear();
        }
        v.erase(it);
    } else if (g.sel == Selection::Material) {
        auto& v = g.scene.materials;
        const auto it = std::find_if(v.begin(), v.end(), [](const Material& m) { return m.id == g.sel_id; });
        if (it == v.end()) return;
        // この質感を使っていた所は「既定」に戻す
        for (Object& o : g.scene.objects) {
            for (std::string* id : {&o.materials.front, &o.materials.bevel, &o.materials.side, &o.materials.back}) {
                if (*id == g.sel_id) id->clear();
            }
            for (Border& b : o.borders) {
                if (b.material == g.sel_id) b.material.clear();
            }
        }
        v.erase(it);
    } else {
        return;
    }
    g.sel = Selection::None;
    g.sel_id.clear();
    g.request_shapes = true;
    g.view_dirty = true;
    g.pending_commit = true;
}

void draw_outliner() {
    ImGui::SeparatorText("オブジェクト");
    for (const Object& o : g.scene.objects) {
        ImGui::PushID(o.id.c_str());
        const bool selected = g.sel == Selection::Object && g.sel_id == o.id;
        const std::string label = (o.type == ObjectType::Text ? "文字: " : "空: ") + std::string(or_dash(o.name));
        if (ImGui::Selectable(label.c_str(), selected)) {
            g.sel = Selection::Object;
            g.sel_id = o.id;
        }
        ImGui::PopID();
    }
    if (ImGui::Button("+ 文字")) add_text_object();

    ImGui::SeparatorText("質感");
    for (const Material& m : g.scene.materials) {
        ImGui::PushID(m.id.c_str());
        if (ImGui::Selectable(or_dash(m.name), g.sel == Selection::Material && g.sel_id == m.id)) {
            g.sel = Selection::Material;
            g.sel_id = m.id;
        }
        ImGui::PopID();
    }
    if (ImGui::Button("+ 質感")) add_material();

    ImGui::SeparatorText("シーン");
    if (ImGui::Selectable("カメラ", g.sel == Selection::Camera)) g.sel = Selection::Camera;
    if (ImGui::Selectable("環境", g.sel == Selection::Environment)) g.sel = Selection::Environment;
    if (ImGui::Selectable("設定", g.sel == Selection::Settings)) g.sel = Selection::Settings;
}

//---------------------------------------------------------------------
//	画面: 右 (設定)
//---------------------------------------------------------------------
void font_combo(std::string* font) {
    const std::string preview = font->empty() ? "(既定: Yu Gothic UI)" : *font;
    if (ImGui::BeginCombo("フォント", preview.c_str(), ImGuiComboFlags_HeightLarge)) {
        load_fonts();
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::InputTextWithHint("##filter", "絞り込み", &g.font_filter);
        for (const std::string& f : g.fonts) {
            if (!g.font_filter.empty() && f.find(g.font_filter) == std::string::npos) continue;
            if (ImGui::Selectable(f.c_str(), f == *font) && f != *font) {
                *font = f;
                track(true);
            }
        }
        if (g.fonts.empty()) ImGui::TextDisabled("本体からフォントの一覧を読めませんでした");
        ImGui::EndCombo();
    }
}

void draw_object_inspector(Object& o) {
    ImGui::InputText("名前", &o.name);
    track(false);
    if (ImGui::Checkbox("表示する", &o.visible)) track(true);

    if (o.type == ObjectType::Text && ImGui::CollapsingHeader("文字", ImGuiTreeNodeFlags_DefaultOpen)) {
        const bool c = ImGui::InputTextMultiline("##text", &o.text.string, ImVec2(-1.0f, ImGui::GetTextLineHeight() * 3.5f));
        track(c);
        font_combo(&o.text.font);
        drag_float("大きさ", &o.text.size, 1.0f, 1.0f, 4000.0f);
        drag_float("奥行き", &o.text.depth, 0.5f, 0.0f, 4000.0f);
        drag_float("字間", &o.text.letter_spacing, 0.5f, -1000.0f, 1000.0f);
        drag_float("行間", &o.text.line_spacing, 0.5f, -1000.0f, 1000.0f);
        combo_enum("揃え", &o.text.align, kAlignNames, 3);
    }
    if (o.type == ObjectType::Text && ImGui::CollapsingHeader("ベベル", ImGuiTreeNodeFlags_DefaultOpen)) {
        combo_enum("形", &o.bevel.profile, kBevelNames, text3d::kBevelProfileCount);
        drag_float("幅", &o.bevel.width, 0.1f, 0.0f, 500.0f);
        drag_float("深さ", &o.bevel.depth, 0.1f, 0.0f, 2000.0f);
        int seg = o.bevel.segments;
        const bool c = ImGui::DragInt("段数", &seg, 0.1f, 0, text3d::kMaxBevelSegments, seg == 0 ? "自動" : "%d",
                                      ImGuiSliderFlags_AlwaysClamp);
        if (c) o.bevel.segments = seg;
        track(c);
    }
    if (o.type == ObjectType::Text && ImGui::CollapsingHeader("縁取り", ImGuiTreeNodeFlags_DefaultOpen)) {
        int remove = -1;
        for (std::size_t i = 0; i < o.borders.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            ImGui::Text("縁 %d", static_cast<int>(i + 1));
            ImGui::SameLine();
            if (ImGui::SmallButton("削除")) remove = static_cast<int>(i);
            drag_float("太さ", &o.borders[i].width, 0.1f, 0.0f, 1000.0f);
            combo_material("質感", &o.borders[i].material, "文字の前面と同じ");
            ImGui::PopID();
        }
        if (remove >= 0) {
            o.borders.erase(o.borders.begin() + remove);
            track(true);
        }
        if (static_cast<int>(o.borders.size()) < text3d::kMaxBorderLayers && ImGui::Button("+ 縁")) {
            const float w = o.borders.empty() ? std::max(o.text.size * 0.04f, 1.0f) : o.borders.back().width;
            o.borders.push_back({w, ""});
            track(true);
        }
    }
    if (o.type == ObjectType::Text && ImGui::CollapsingHeader("質感", ImGuiTreeNodeFlags_DefaultOpen)) {
        combo_material("前面", &o.materials.front, "既定 (金)");
        combo_material("ベベル", &o.materials.bevel, "前面と同じ");
        combo_material("側面", &o.materials.side, "前面と同じ");
        combo_material("背面", &o.materials.back, "側面と同じ");
    }
    if (ImGui::CollapsingHeader("位置・回転・拡大", ImGuiTreeNodeFlags_DefaultOpen)) {
        drag_vec3("位置", &o.transform.position, 1.0f);
        drag_vec3("回転", &o.transform.rotation, 0.5f);
        drag_vec3("拡大", &o.transform.scale, 0.01f, "%.3f");
    }
    ImGui::Separator();
    if (ImGui::Button("このオブジェクトを削除")) delete_selected();
}

void draw_material_inspector(Material& m) {
    ImGui::InputText("名前", &m.name);
    track(false);
    int preset = m.preset ? static_cast<int>(*m.preset) : 0;
    if (ImGui::BeginCombo("元にするプリセット", m.preset ? kMaterialNames[preset] : "(なし)")) {
        for (int i = 0; i < text3d::kMaterialPresetCount; ++i) {
            if (ImGui::Selectable(kMaterialNames[i], m.preset && i == preset)) {
                // プリセットの値で置き換える
                m.preset = static_cast<text3d::MaterialPreset>(i);
                const text3d::PbrMaterial p = text3d::preset_material(*m.preset);
                m.base_color = p.base_color;
                m.metallic = p.metallic;
                m.roughness = p.roughness;
                m.emission = p.emission;
                track(true);
            }
        }
        ImGui::EndCombo();
    }
    float srgb[3] = {text3d::linear_to_srgb(m.base_color.x), text3d::linear_to_srgb(m.base_color.y),
                     text3d::linear_to_srgb(m.base_color.z)};
    const bool c = ImGui::ColorEdit3("色", srgb);
    if (c) m.base_color = text3d::srgb_to_linear(Vec3{srgb[0], srgb[1], srgb[2]});
    track(c);
    drag_float("金属らしさ", &m.metallic, 0.01f, 0.0f, 1.0f, "%.2f");
    drag_float("粗さ", &m.roughness, 0.005f, 0.0f, 1.0f, "%.3f");
    drag_vec3("発光", &m.emission, 0.01f, "%.2f");
    ImGui::Separator();
    if (ImGui::Button("この質感を削除")) delete_selected();
}

void draw_camera_inspector() {
    Camera* c = edit_camera();
    if (!c) {
        if (ImGui::Button("カメラを作る")) {
            Camera cam;
            cam.id = make_unique_id(g.scene, "c");
            cam.name = "カメラ";
            g.scene.cameras.push_back(cam);
            g.scene.active_camera = cam.id;
            track(true);
        }
        return;
    }
    ImGui::InputText("名前", &c->name);
    track(false);
    drag_vec3("位置", &c->position, 1.0f);
    drag_vec3("注視点", &c->target, 1.0f);
    drag_float("画角 (縦、度)", &c->fov, 0.1f, 1.0f, 170.0f);
    ImGui::BeginDisabled();
    drag_float("ピントの距離", &c->focus, 1.0f, 0.0f, 100000.0f);
    drag_float("絞り", &c->aperture, 0.01f, 0.0f, 100.0f, "%.2f");
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("被写界深度は S3 で使えるようにします");
    if (ImGui::Button("正面に戻す")) {
        c->target = {0.0f, 0.0f, 0.0f};
        c->position = {0.0f, 0.0f, -1000.0f};
        c->fov = 40.0f;
        track(true);
    }
    ImGui::TextDisabled("視点の上で: 左ドラッグ=回り込み / 右・中ドラッグ=平行移動 / ホイール=近づく");
}

void draw_environment_inspector() {
    Environment& e = g.scene.environment;
    combo_enum("種類", &e.preset, kEnvNames, text3d::kEnvPresetCount);
    std::string file = e.file.empty() ? "(なし: 上の種類を使う)" : e.file;
    ImGui::TextWrapped("画像: %s", file.c_str());
    if (ImGui::Button("画像を選ぶ...")) {
        later([] {
            std::wstring chosen;
            if (!choose_open_path(
                    g.hwnd, L"環境の画像",
                    L"画像 (*.hdr;*.png;*.jpg;*.jpeg;*.bmp)\0*.hdr;*.png;*.jpg;*.jpeg;*.bmp\0すべてのファイル (*.*)\0*.*\0",
                    chosen)) {
                return;
            }
            // シーンと同じフォルダかその下なら相対パスで持つ (フォルダごと動かしても切れない)
            const std::wstring dir = directory_of(g.path);
            std::wstring stored = chosen;
            if (!dir.empty() && normalize_path_key(chosen).rfind(normalize_path_key(dir) + L"\\", 0) == 0) {
                stored = chosen.substr(dir.size() + 1);
            }
            g.scene.environment.file = u8(stored);
            g.view_dirty = true;
            g.pending_commit = true;
        });
    }
    if (!e.file.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("画像をやめる")) {
            e.file.clear();
            track(true);
        }
    }
    drag_float("明るさ", &e.intensity, 0.01f, 0.0f, 16.0f, "%.2f");
    drag_float("回転 (度)", &e.rotation, 0.5f, -3600.0f, 3600.0f);
}

void draw_settings_inspector() {
    Settings& s = g.scene.settings;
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
    for (RenderQuality* q : {&g.scene.render.preview, &g.scene.render.final}) {
        ImGui::PushID(q);
        if (q == &g.scene.render.final) ImGui::SeparatorText("出力の品質");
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

void draw_inspector() {
    switch (g.sel) {
        case Selection::Object:
            if (Object* o = selected_object()) {
                ImGui::PushID(o->id.c_str());
                draw_object_inspector(*o);
                ImGui::PopID();
                return;
            }
            break;
        case Selection::Material:
            if (Material* m = selected_material()) {
                ImGui::PushID(m->id.c_str());
                draw_material_inspector(*m);
                ImGui::PopID();
                return;
            }
            break;
        case Selection::Camera:
            draw_camera_inspector();
            return;
        case Selection::Environment:
            draw_environment_inspector();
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
    const float scene_h = static_cast<float>(std::max(g.scene.settings.height, 1));
    // 視点の 1px が、注視点の距離で何単位か (出力の焦点距離 × 表示の倍率)
    const float focal_view = text3d::focal_px_from_fov_y(scene_h, std::clamp(cam->fov, 1.0f, 170.0f)) * (size.y / scene_h);

    if (ImGui::IsItemActive() && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
        const float dx = io.MouseDelta.x, dy = io.MouseDelta.y;
        const CameraBasis b = camera_basis(cam->position, cam->target);
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && io.KeyCtrl) {
            // 選択中のオブジェクトを画面と平行に動かす
            if (Object* o = selected_object()) {
                const float depth = std::max(text3d::dot(o->transform.position - cam->position, b.forward), 1.0f);
                o->transform.position = o->transform.position + (b.right * dx + b.down * dy) * (depth / focal_view);
                g.view_drag_changed = true;
            }
        } else if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            // 注視点のまわりを回る
            OrbitAngles a = orbit_angles(cam->target, cam->position);
            if (a.distance > 0.0f) {
                a.yaw_deg -= dx * 0.3f;
                a.pitch_deg = std::clamp(a.pitch_deg - dy * 0.3f, -89.0f, 89.0f);
                cam->position = text3d::orbit_eye(cam->target, a.yaw_deg, a.pitch_deg, a.distance);
                g.view_drag_changed = true;
            }
        } else {
            // 平行移動 (絵がマウスに付いてくる向き)
            const float dist = text3d::length(cam->target - cam->position);
            const Vec3 shift = (b.right * dx + b.down * dy) * (-dist / focal_view);
            cam->position = cam->position + shift;
            cam->target = cam->target + shift;
            g.view_drag_changed = true;
        }
        g.view_dirty = true;
    }
    if (ImGui::IsItemDeactivated() && g.view_drag_changed) {
        g.view_drag_changed = false;
        g.pending_commit = true;
    }
    if (ImGui::IsItemHovered() && io.MouseWheel != 0.0f) {
        const Vec3 d = cam->position - cam->target;
        const float scale = std::pow(0.9f, io.MouseWheel);
        const float len = std::clamp(text3d::length(d) * scale, 10.0f, 1.0e6f);
        const float cur = text3d::length(d);
        if (cur > 0.0f) cam->position = cam->target + d * (len / cur);
        g.view_dirty = true;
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
        ImGui::TextDisabled("%s%s", u8(file_name_of(g.path)).c_str(), g.save_error.empty() ? "" : " (保存できませんでした)");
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
    if (g.focus && g.focus_is_ours) {
        if (g.focus_path.empty()) {
            ImGui::TextWrapped("選択中のオブジェクトにはシーンファイルがありません。");
            if (ImGui::Button("新しいシーンを作る...")) later(create_scene_for_focus);
        } else {
            ImGui::TextWrapped("シーンファイルを開けません: %s", u8(g.focus_path).c_str());
            if (ImGui::Button("もう一度読む")) later([] { follow_focus(false, nullptr); });
        }
    } else {
        ImGui::TextDisabled("本体でメディアオブジェクト「3Dシーン」を追加し、「エディタで開く」を押してください。");
    }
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
    ImGui::BeginChild("outliner", ImVec2(left_w, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    draw_outliner();
    ImGui::EndChild();
    ImGui::SameLine();
    const float mid_w = std::max(ImGui::GetContentRegionAvail().x - right_w - ImGui::GetStyle().ItemSpacing.x, 50.0f);
    ImGui::BeginChild("view", ImVec2(mid_w, 0.0f), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    draw_view();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("inspector", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 7.0f);
    draw_inspector();
    ImGui::PopItemWidth();
    ImGui::EndChild();
    ImGui::EndDisabled();

    // 元に戻す・やり直す (入力欄で文字を打っているときは入力欄の方が優先)
    if (!locked && !ImGui::GetIO().WantTextInput) {
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) later(undo);
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y) ||
            ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z)) {
            later(redo);
        }
    }
    ImGui::End();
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
    draw_ui();
    ImGui::Render();
    g.in_frame = false;

    // 操作の確定・形の頼み直し
    const auto now = std::chrono::steady_clock::now();
    const bool interacting = ImGui::IsAnyItemActive();
    if (g.has_doc) {
        if (g.wheel_pending && now >= g.wheel_deadline && !interacting) {
            g.wheel_pending = false;
            g.pending_commit = true;
        }
        if (!g.pending_commit && g.live_update && interacting && g.view_dirty && now - g.last_live >= kLiveCommitInterval) {
            g.last_live = now;
            g.live_push = true;
        }
        if (g.worker && (g.request_shapes || interacting != g.interacting)) {
            g.worker->request(g.scene, interacting);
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
    const bool keep = interacting || ImGui::GetIO().WantTextInput || g.extra_frames > 0 || g.wheel_pending ||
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
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
            // 本体の中にはめ込まれた窓でもキーボード (日本語入力を含む) を受け取れるように
            if (GetFocus() != hwnd) SetFocus(hwnd);
            request_frame();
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
        case WM_CHAR:
        case WM_IME_COMPOSITION:
        case WM_IME_ENDCOMPOSITION:
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
        case WM_MOUSELEAVE:
            request_frame();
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
    // S1 では使わない (本体が描いた結果をエディタで見せるのは S2 のタイムライン同期で考える)
}

void editor_shutdown() {
    g.worker.reset();  // 裏のスレッドを止める
    if (g.imgui_ready) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        g.imgui_ready = false;
    }
    if (g.has_doc) SceneStore::instance().release(g.path);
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
