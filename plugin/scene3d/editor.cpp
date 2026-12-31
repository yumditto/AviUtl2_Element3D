#include "editor.hpp"

#include <windowsx.h>
#include <imm.h>

#include <algorithm>

#include "common.hpp"
#include "editor_internal.hpp"
#include "height_images.hpp"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "imgui_internal.h"
#include "perf_panel.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene_store.hpp"
#include "view_grid_gpu.hpp"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

namespace scene3d::plugin::editor {

namespace {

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

constexpr auto kLiveCommitInterval = std::chrono::milliseconds(150);  // 「ドラッグ中も本体に反映」の間隔
constexpr auto kSeekInterval = std::chrono::milliseconds(60);         // 時間をドラッグ中に本体のカーソルを動かす間隔
constexpr double kThumbBudgetMs = 12.0;  // 質感のサムネイルを 1 フレームに描く時間 (1 つは必ず描く。M1-3)

}  // namespace

Editor g;

namespace {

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

bool ensure_imgui() {
    if (g.imgui_ready) return true;
    if (!ensure_device()) return false;
    try {
        text3d::win::warm_up_style_shaders();  // 質感のシェーダーの種類を選んだときに待たないように、裏で作っておく
        text3d::win::warm_up_crystal_shaders();
        text3d::win::warm_up_reflection_shaders();
        text3d::win::warm_up_fog_shaders();
        text3d::win::warm_up_volume_shaders();
        text3d::win::warm_up_motes_shaders();
    } catch (...) {
        // スレッドを作れなければ使うときに作る
    }
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // 区画の配置は自前のファイルに残す (load_preferences)
    // Ctrl+Tab の窓の切り替えは使わない (キーボードでの移動は prepare_keys)
    ImGui::GetCurrentContext()->ConfigNavWindowingKeyNext = ImGui::GetCurrentContext()->ConfigNavWindowingKeyPrev = 0;
    ui::apply_style(ImGui_ImplWin32_GetDpiScaleForHwnd(g.hwnd));  // 色・余白・角の丸み (ui_theme.hpp)
    ui::load_fonts();
    ImGui_ImplWin32_Init(g.hwnd);
    // 日本語入力は、文字の欄を打っている間だけこの窓につなぐ。つないだままだと、オンのときに Shift+A や W などのキーを取られる。
    // オンかオフかは Windows が覚えていて、つなぎ直すと戻る
    static const auto place_ime = ImGui::GetPlatformIO().Platform_SetImeDataFn;
    ImGui::GetPlatformIO().Platform_SetImeDataFn = [](ImGuiContext* c, ImGuiViewport* viewport, ImGuiPlatformImeData* data) {
        ImmAssociateContextEx(g.hwnd, nullptr, data->WantTextInput ? IACE_DEFAULT : 0);
        place_ime(c, viewport, data);
    };
    ImmAssociateContextEx(g.hwnd, nullptr, 0);
    ImGui_ImplDX11_Init(g.device.Get(), g.context.Get());
    // 視点のグリッドを物で隠す (12/22)。作れなければ今まで通り線を重ねるだけ
    view_grid_gpu::init(g.device.Get(), shown_depth);
    load_preferences();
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

// ImGui のフレームの前: キーの扱いを決める (M2-64)。
// ImGui のキーボードでの移動 (Tab・Space・矢印・Alt) は、開いているメニューと入力欄の中だけ。ほかでは命令の表のキーとぶつかる
void prepare_keys() {
    ImGuiContext& c = *ImGui::GetCurrentContext();
    g.popup_open = c.OpenPopupStack.Size > 0;
    g.typing = c.IO.WantTextInput;
    g.dragging = ImGui::IsAnyItemActive();
    if (g.popup_open) {
        c.IO.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    } else {
        c.IO.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
        ImGui::SetNavCursorVisible(false);
    }
    c.ConfigNavEnableTabbing = g.popup_open || g.typing;
}

// 1 フレーム描く
void frame() {
    if (!ensure_imgui()) return;
    ensure_back_buffer();
    if (!g.back_rtv) return;

    // 質感のサムネイル・プレビュー (前のフレームで頼まれた分。M1-3)。このフレームの画面で新しい絵を使う
    if (g.has_doc && g.thumbs.render_pending(g.device.Get(), g.glyphs.get(), kThumbBudgetMs)) {
        g.extra_frames = std::max(g.extra_frames, 1);
    }
    update_presets();
    refresh_backdrop_image();
    g.drop_hint.clear();
    g.texture_used.clear();

    g.in_frame = true;
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    prepare_keys();
    ImGui::NewFrame();
    if (g.has_doc) {
        if (g.playing && g.edit_state != EDIT_HANDLE::EDIT_STATE_EDIT) g.playing = false;
        advance_playback();
        refresh_eval();
        g.eval_before = g.eval;
        g.edited = false;
    }
    draw_ui();
    ImGui::Render();
    g.in_frame = false;
    // 画面で変えた値をシーンへ戻す (アニメしている値は今の時間のキーへ)
    if (g.has_doc && g.edited) {
        g.scene = apply_edit(g.scene, g.eval_before, g.eval, snap_time(g.time), key_tolerance());
        g.view_dirty = true;
        stop_playback(true);  // 値を変えたら止める (動いている時間にキーを打たないように)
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
        if (!g.pending_commit && g.settings.live_update && interacting && g.view_dirty && now - g.last_live >= kLiveCommitInterval) {
            g.last_live = now;
            g.live_push = true;
        }
        // 本体のカーソルを動かす (時間をドラッグしている間は間引く)
        if (g.seek_pending && (!g.scrubbing || now - g.last_seek >= kSeekInterval)) {
            g.seek_pending = false;
            later(seek_host);
        }
        if (g.worker && (g.request_shapes || interacting != g.interacting)) {
            g.worker->request(g.shown, interacting, project_file());
            g.request_shapes = false;
            forget_play_shapes();
        }
    }
    g.interacting = interacting;
    if (!interacting) save_preferences();  // 設定・区画の配置 (ドラッグの途中では書かない)
    poll_perf();

    if (g.crystal_pending && text3d::win::crystal_shaders_ready()) g.view_dirty = true;
    if (g.reflection_pending && text3d::win::reflection_shaders_ready()) g.view_dirty = true;
    if (g.fog_pending && text3d::win::fog_shaders_ready()) g.view_dirty = true;
    if (g.volume_pending && text3d::win::volume_shaders_ready()) g.view_dirty = true;
    if (g.motes_pending && text3d::win::motes_shaders_ready()) g.view_dirty = true;
    update_play_cache();
    const bool handling = interacting || g.wheel_pending || g.view_turn;
    render_view(handling || g.playing, g.playing && !handling);

    const ImVec4 clear = ui::vec4(ui::color::bg);
    ID3D11RenderTargetView* rtv = g.back_rtv.Get();
    g.context->OMSetRenderTargets(1, &rtv, nullptr);
    g.context->ClearRenderTargetView(rtv, &clear.x);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g.swap_chain->Present(1, 0);
    advance_play_ahead();

    // 操作中・入力中・確定待ちは描き続ける。それ以外は入力が来るまで描かない
    if (!g.deferred.empty() || g.pending_commit || g.live_push) PostMessageW(g.hwnd, WM_APP_DEFERRED, 0, 0);
    if (g.extra_frames > 0) --g.extra_frames;
    if (ui::tooltip_waiting()) g.extra_frames = std::max(g.extra_frames, 2);  // 吹き出しは、出したフレームで大きさを決め、次のフレームから見える
    const bool keep = interacting || g.playing || ImGui::GetIO().WantTextInput || g.extra_frames > 0 || g.wheel_pending || ui::animating() ||
                      (g.worker && !g.worker->idle()) || (g.has_doc && (g.thumbs.pending() || g.crystal_pending || g.reflection_pending || g.fog_pending || g.volume_pending || g.motes_pending)) || presets_pending() ||
                      g.view_turn || g.backdrop.pending() || play_ahead_busy();
    if (keep) {
        SetTimer(g.hwnd, kFrameTimer, kFrameTimerMs, nullptr);
    } else {
        KillTimer(g.hwnd, kFrameTimer);
    }
    schedule_play_frame();
    update_idle_timer();
}

void on_editor_closed() {
    end_solo();
    clear_play_cache();
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (g.imgui_ready && ImGui::GetCurrentContext()) {
        const KeyRoute route = route_key_message(msg, wparam, lparam);
        if (route == KeyRoute::Nobody) return 0;
        if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wparam, lparam)) return TRUE;
        if (route == KeyRoute::ImGuiOnly) {
            request_frame();
            return 0;
        }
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
            if (wparam == kNoticeTimer) expire_notice();
            if (wparam == kAheadTimer) check_idle_ahead();
            if (wparam == kPlacesTimer && g.imgui_ready) check_places();
            return 0;
        case WM_RBUTTONDOWN:
        case WM_LBUTTONDOWN:
        case WM_MBUTTONDOWN:
            // 本体の中にはめ込まれた窓でもキーボード (日本語入力を含む) を受け取れるように
            if (GetFocus() != hwnd) SetFocus(hwnd);
            request_frame();
            break;
        case WM_SYSCOMMAND:
            // 曲線の窓で Alt (グリッドに合わせる) を使うので、本体のメニューを開かない
            if ((wparam & 0xFFF0) == SC_KEYMENU && (g.curve_hovered || g.path_hovered)) return 0;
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
            if (wparam == VK_MENU && (g.curve_hovered || g.path_hovered)) return 0;  // 本体のメニューに Alt を渡さない
            break;
        case WM_CHAR:
        case WM_IME_COMPOSITION:
        case WM_IME_ENDCOMPOSITION:
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
        case WM_MOUSELEAVE:
            request_frame();
            break;
        case WM_CONTEXTMENU: {
            // エディタの中の右クリックでは、どこでも本体の窓のメニューを出さない (12/14 ゆむさん)。
            // キーボードから (Shift+F10 など) は本体に渡す
            const POINT pt{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            if (pt.x == -1 && pt.y == -1) break;
            return 0;
        }
        case WM_GETDLGCODE:
            // 矢印キー・Tab・Enter も自分で受け取る (本体のダイアログ処理に取られないように)
            return DLGC_WANTALLKEYS | DLGC_WANTCHARS | DLGC_WANTARROWS | DLGC_WANTTAB;
        case WM_SHOWWINDOW:
            if (wparam) follow_focus(false, nullptr);
            else if (lparam == 0) on_editor_closed();  // エディタを閉じた (lparam が 0 でないのは、本体の最小化など)
            break;
        case WM_APP_EVENT: {
            if (!IsWindowVisible(hwnd)) on_editor_closed();  // 親の窓ごと閉じたときは WM_SHOWWINDOW が来ない
            const auto type = static_cast<EVENT_TYPE>(wparam);
            if (type == EVENT_TYPE::CHANGE_FOCUS_OBJECT || type == EVENT_TYPE::UPDATE_OBJECT) {
                follow_focus(false, nullptr);
            } else if (type == EVENT_TYPE::CHANGE_EDIT_STATE) {
                refresh_focus();
                if (g.edit_state != EDIT_HANDLE::EDIT_STATE_EDIT) cancel_perf();  // 本体の描画と重なると正しく測れず、本体も遅くなる
                if (g.edit_state == EDIT_HANDLE::EDIT_STATE_EDIT && has_trouble(Trouble::HostPaused)) {
                    set_trouble(Trouble::HostPaused, {});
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
        case WM_APP_PRESETS:
            presets_changed();
            return 0;
        case WM_DROPFILES:
            drop_places(reinterpret_cast<HDROP>(wparam));
            return 0;
        case WM_APP_SHAPES:
            g.view_dirty = true;
            // 再生中は次のコマで出す。形のキーでは毎コマここへ来るので、すぐに描くと描き続けになり、本体の画面に時間が回らない
            if (!g.playing) InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace

}  // namespace scene3d::plugin::editor

namespace scene3d::plugin {

using namespace editor;  // g・window_proc など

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
                                             [hwnd] { PostMessageW(hwnd, WM_APP_SHAPES, 0, 0); }, &height_images());
    start_presets();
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
    stop_presets();
    release_play_clock();
    clear_play_cache();
    release_play_ahead();
    shutdown_perf();
    if (g.imgui_ready) {
        save_preferences();
        view_grid_gpu::shutdown();
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        g.imgui_ready = false;
    }
    if (g.has_doc && g.object) SceneStore::instance().release(g.object);
    g.renderer.reset();
    g.thumbs.reset();
    g.backdrop.reset();
    g.texture_used.clear();
    g.textures.reset();
    g.view_blend.Reset();
    g.view_srv.Reset();
    g.view_tex.Reset();
    g.back_rtv.Reset();
    g.swap_chain.Reset();
    g.context.Reset();
    g.device.Reset();
    g.glyphs.reset();
}

}  // namespace scene3d::plugin
