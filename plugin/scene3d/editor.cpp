#include "editor.hpp"

#include <windowsx.h>

#include <algorithm>

#include "common.hpp"
#include "editor_internal.hpp"
#include "height_images.hpp"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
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
    io.IniFilename = nullptr;  // 画面の配置は保存しない
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ui::apply_style(ImGui_ImplWin32_GetDpiScaleForHwnd(g.hwnd));  // 色・余白・角の丸み (ui_theme.hpp)
    ui::load_fonts();
    ImGui_ImplWin32_Init(g.hwnd);
    ImGui_ImplDX11_Init(g.device.Get(), g.context.Get());
    // 視点のグリッドを物で隠す (12/22)。作れなければ今まで通り線を重ねるだけ
    view_grid_gpu::init(g.device.Get(), [] { return g.renderer.depth_view(); });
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

// 下の区画のタブ (タイムライン / 質感 / モデル)。同じ行に続けて区画の中身の 1 行目を置く
void draw_bottom_tabs() {
    const auto tab = [](const char* label, BottomTab which, const char* help) {
        const bool pressed = ui::tab(label, g.bottom_tab == which, help);
        if (pressed) g.bottom_tab = which;
        return pressed;
    };
    tab("タイムライン", BottomTab::Timeline, "キーとイージング");
    ImGui::SameLine(0.0f, 0.0f);
    tab("質感", BottomTab::Materials, "質感の一覧 (サムネイルを視点の立体へドラッグで割り当て)");
    ImGui::SameLine(0.0f, 0.0f);
    if (tab("モデル", BottomTab::Models, "モデルのプリセットの一覧 (サムネイルを視点へドラッグでシーンに追加)")) {
        later([] {  // フォルダに足したファイルも出す
            g.model_presets.reload();
            g.model_thumbs.refresh();
        });
    }
    ImGui::SameLine(0.0f, ui::px(ui::space::l));
}

//---------------------------------------------------------------------
//	画面: 全体
//---------------------------------------------------------------------
void draw_toolbar() {
    if (g.has_doc) {
        ImGui::BeginDisabled(!g.history.can_undo());
        if (ui::button("元に戻す", "Ctrl + Z")) later(undo);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!g.history.can_redo());
        if (ui::button("やり直す", "Ctrl + Y")) later(redo);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ui::check_inline("ドラッグ中も本体に反映", &g.live_update,
                         "オフ: 離したときに本体へ反映 (軽い)。オン: ドラッグ中も 0.15 秒ごとに反映");
        ImGui::SameLine();
        ui::note_inline("| 視点 %.1fms 形 %.1fms", g.view_ms, g.worker ? g.worker->last_build_ms() : 0.0);
        if (g.worker && !g.worker->idle()) {
            ImGui::SameLine();
            ui::note_inline("| 形を作っています...");
        }
    }
    if (!g.status.empty()) ui::warn(u8(g.status).c_str());
    if (!g.device_error.empty()) ui::error(u8(g.device_error).c_str());
}

void draw_no_document() {
    ImGui::TextWrapped("「3Dシーン」オブジェクトを選ぶと、そのシーンを編集できます。");
    ui::note("本体でメディアオブジェクト「3Dシーン」を追加して選ぶか、「エディタで開く」を押してください。");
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
    if (locked) ui::warn("再生・出力中は編集できません");
    ImGui::BeginDisabled(locked);
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float min_area = ui::px(ui::kMinArea);
    const float gap = ui::px(ui::space::s);  // 区画の間 (境目のつまみ)
    // 一覧・右の設定の幅、下の区画の高さ: 境目のドラッグで変えられる範囲 (ui_theme の表) と、窓に収まる範囲に
    if (g.inspector_w <= 0.0f) g.inspector_w = ui::px(ui::kInspectorWidth);
    if (g.timeline_h <= 0.0f) g.timeline_h = ui::px(ui::kTimelineHeight);
    const float timeline_min = ui::px(ui::kTimelineMin);
    const float timeline_max = std::max(vp->WorkSize.y * ui::kTimelineMaxRatio, timeline_min);
    const float timeline_h = std::clamp(std::clamp(g.timeline_h, timeline_min, timeline_max), min_area, std::max(avail.y - min_area - gap, min_area));
    const float top_h = std::max(avail.y - timeline_h - gap, min_area);
    ImGui::SetNextWindowSizeConstraints(ImVec2(ui::px(ui::kOutlinerMin), 0.0f), ImVec2(ui::px(ui::kOutlinerMax), FLT_MAX));
    ImGui::BeginChild("outliner", ImVec2(ui::px(ui::kOutlinerWidth), top_h),
                      ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_ResizeX);
    draw_outliner();
    ImGui::EndChild();
    ImGui::SameLine();
    const float row_x = ImGui::GetContentRegionAvail().x;  // 一覧の右から窓の右まで
    // 窓が狭いときは、視点の幅を残すように右の設定を縮める (範囲の下限まで。それでも足りなければ視点を縮める)
    const float right_min = ui::px(ui::kInspectorMin);
    const float right_fit = std::max(row_x - gap - ui::px(ui::kViewMinWidth), right_min);
    const float right_w = std::clamp(std::clamp(g.inspector_w, right_min, std::min(ui::px(ui::kInspectorMax), right_fit)), min_area,
                                     std::max(row_x - min_area - gap, min_area));
    const float mid_w = std::max(row_x - right_w - gap, min_area);
    // 視点はパネルにしない (一番奥の背景のまま)
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::color::bg);
    ImGui::BeginChild("view", ImVec2(mid_w, top_h), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    g.view_focused = ImGui::IsWindowFocused();
    draw_view();
    ImGui::EndChild();
    // 視点と右の設定の境目 (左へドラッグで設定が広がる)
    ImGui::SameLine(0.0f, 0.0f);
    if (const float d = ui::splitter("##split_inspector", true, ImVec2(gap, top_h)); d != 0.0f) {
        g.inspector_w = right_w - d;
    }
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::BeginChild("inspector", ImVec2(0.0f, top_h), ImGuiChildFlags_AlwaysUseWindowPadding);
    draw_inspector();
    ImGui::EndChild();
    // 上の区画とタイムラインの境目 (上へドラッグでタイムラインが広がる)
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - style.ItemSpacing.y);
    if (const float d = ui::splitter("##split_timeline", false, ImVec2(avail.x, gap)); d != 0.0f) {
        g.timeline_h = timeline_h - d;
    }
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - style.ItemSpacing.y);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::color::panel_dark);
    ImGui::BeginChild("timeline", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    // 下の区画はタイムラインと質感・モデルの一覧をタブで切り替える (M1-3・M2-33)
    g.timeline_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    draw_bottom_tabs();
    switch (g.bottom_tab) {
        case BottomTab::Timeline: draw_timeline(); break;
        case BottomTab::Materials: draw_material_panel(); break;
        case BottomTab::Models: draw_model_panel(); break;
    }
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
        // 一覧の操作 (タイムラインではキーの操作なので、一覧・視点にキーボードが向いているときだけ)
        if (g.outliner_focused || g.view_focused) {
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_D)) duplicate_later();
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_D)) split_later();
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C)) copy_selection();
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_V)) paste_later();
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_A)) select_all();
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_G)) group_later();
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_G)) ungroup_later();
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) delete_later();
            if (!ImGui::GetIO().KeyCtrl) {
                if (ImGui::IsKeyPressed(ImGuiKey_W, false)) g.gizmo_mode = GizmoMode::Move;
                if (ImGui::IsKeyPressed(ImGuiKey_E, false)) g.gizmo_mode = GizmoMode::Rotate;
                if (ImGui::IsKeyPressed(ImGuiKey_R, false)) g.gizmo_mode = GizmoMode::Scale;
            }
        }
        // 出す範囲 (M2-5): Alt+[ / Alt+] (AE と同じ。タイムラインからも)
        if (g.outliner_focused || g.view_focused || g.timeline_focused) {
            if (ImGui::IsKeyChordPressed(ImGuiMod_Alt | ImGuiKey_LeftBracket)) trim_picked(true);
            if (ImGui::IsKeyChordPressed(ImGuiMod_Alt | ImGuiKey_RightBracket)) trim_picked(false);
            // ずらす (12/22): [ / ] で始め / 終わりを今の時間へ (AE と同じ。範囲とキーをまとめて動かす)
            if (ImGui::IsKeyChordPressed(ImGuiKey_LeftBracket)) slide_picked_to_now(true);
            if (ImGui::IsKeyChordPressed(ImGuiKey_RightBracket)) slide_picked_to_now(false);
        }
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y) ||
            ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z)) {
            later(redo);
        }
    }
    ImGui::End();
    if (!locked) draw_curve_editor();
    if (!locked) draw_path_editor();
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
    if (g.has_doc && g.model_thumbs.render_pending(g.device.Get(), kThumbBudgetMs)) g.extra_frames = std::max(g.extra_frames, 1);
    if (g.env_thumbs.upload(g.device.Get())) g.extra_frames = std::max(g.extra_frames, 1);
    g.drop_hint.clear();
    g.texture_used.clear();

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
            g.worker->request(g.shown, interacting, project_file());
            g.request_shapes = false;
        }
    }
    g.interacting = interacting;

    if (g.crystal_pending && text3d::win::crystal_shaders_ready()) g.view_dirty = true;
    if (g.reflection_pending && text3d::win::reflection_shaders_ready()) g.view_dirty = true;
    if (g.fog_pending && text3d::win::fog_shaders_ready()) g.view_dirty = true;
    if (g.volume_pending && text3d::win::volume_shaders_ready()) g.view_dirty = true;
    if (g.motes_pending && text3d::win::motes_shaders_ready()) g.view_dirty = true;
    render_view(interacting || g.playing || g.wheel_pending);

    const ImVec4 clear = ui::vec4(ui::color::bg);
    ID3D11RenderTargetView* rtv = g.back_rtv.Get();
    g.context->OMSetRenderTargets(1, &rtv, nullptr);
    g.context->ClearRenderTargetView(rtv, &clear.x);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g.swap_chain->Present(1, 0);

    // 操作中・入力中・確定待ちは描き続ける。それ以外は入力が来るまで描かない
    if (!g.deferred.empty() || g.pending_commit || g.live_push) PostMessageW(g.hwnd, WM_APP_DEFERRED, 0, 0);
    if (g.extra_frames > 0) --g.extra_frames;
    const bool keep = interacting || g.playing || ImGui::GetIO().WantTextInput || g.extra_frames > 0 || g.wheel_pending || ui::animating() ||
                      (g.worker && !g.worker->idle()) || (g.has_doc && (g.thumbs.pending() || g.model_thumbs.pending() || g.crystal_pending || g.reflection_pending || g.fog_pending || g.volume_pending || g.motes_pending)) || g.env_thumbs.pending();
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
            // Alt+[ / Alt+] (出す範囲。M2-5) で本体のメニューを開かない・音を鳴らさない
            if ((wparam & 0xFFF0) == SC_KEYMENU && (lparam == '[' || lparam == ']')) return 0;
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
            break;
        case WM_APP_EVENT: {
            const auto type = static_cast<EVENT_TYPE>(wparam);
            if (type == EVENT_TYPE::CHANGE_FOCUS_OBJECT || type == EVENT_TYPE::UPDATE_OBJECT) {
                follow_focus(false, nullptr);
            } else if (type == EVENT_TYPE::CHANGE_EDIT_STATE) {
                refresh_focus();
                if (g.edit_state != EDIT_HANDLE::EDIT_STATE_EDIT) cancel_perf();  // 本体の描画と重なると正しく測れず、本体も遅くなる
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
    shutdown_perf();
    if (g.imgui_ready) {
        view_grid_gpu::shutdown();
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        g.imgui_ready = false;
    }
    if (g.has_doc && g.object) SceneStore::instance().release(g.object);
    g.renderer.reset();
    g.thumbs.reset();
    g.env_thumbs.reset();
    g.model_thumbs.reset();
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
