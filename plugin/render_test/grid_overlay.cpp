#include "grid_overlay.hpp"

#include <wrl/client.h>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "scene3d/camera_object.hpp"
#include "scene3d/frame.hpp"
#include "view_grid_gpu.hpp"

namespace scene3d::render_test {

namespace {

const plugin::SceneRenderer* g_renderer = nullptr;  // 今重ねている絵を描いたもの (深度を読む)
bool g_ready = false;

bool ensure_imgui(ID3D11Device* device, ID3D11DeviceContext* context, std::string& error) {
    if (g_ready) return true;
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    if (!ImGui_ImplDX11_Init(device, context)) {
        error = "ImGui の DX11 を作れません";
        return false;
    }
    if (!plugin::view_grid_gpu::init(device, [] {
            return g_renderer ? g_renderer->depth_view() : text3d::win::DepthView{};
        })) {
        error = "グリッドのシェーダを作れません";
        return false;
    }
    g_ready = true;
    return true;
}

}  // namespace

bool overlay_view_grid(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* target,
                       const plugin::SceneRenderer& renderer, const Scene& scene, std::string& error) {
    if (!ensure_imgui(device, context, error)) return false;
    D3D11_TEXTURE2D_DESC td{};
    target->GetDesc(&td);
    const float w = static_cast<float>(td.Width), h = static_cast<float>(td.Height);
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(w, h);
    io.DeltaTime = 1.0f / 60.0f;
    ImGui_ImplDX11_NewFrame();
    ImGui::NewFrame();
    // エディタの視点と同じカメラ (描いた大きさ = 視点の大きさ)
    const float scene_h = static_cast<float>(scene.settings.height > 0 ? scene.settings.height : static_cast<int>(td.Height));
    const std::optional<Camera> cam = active_camera(scene);
    const FrameCamera fc = make_frame_camera(cam ? &*cam : nullptr, w, h, scene_h, h / scene_h);
    plugin::view_grid_gpu::draw(ImGui::GetForegroundDrawList(), ImVec2(0.0f, 0.0f), ImVec2(w, h), fc, 1.0f);
    ImGui::Render();

    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
    if (FAILED(device->CreateRenderTargetView(target, nullptr, &rtv))) {
        error = "グリッドを描く先を作れません";
        return false;
    }
    ID3D11RenderTargetView* rt = rtv.Get();
    context->OMSetRenderTargets(1, &rt, nullptr);
    g_renderer = &renderer;
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g_renderer = nullptr;
    ID3D11RenderTargetView* none = nullptr;
    context->OMSetRenderTargets(1, &none, nullptr);
    return true;
}

}  // namespace scene3d::render_test
