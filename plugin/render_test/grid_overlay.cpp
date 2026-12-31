#include "grid_overlay.hpp"

#include <wrl/client.h>

#include <chrono>
#include <cstdint>
#include <thread>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "scene3d/camera_object.hpp"
#include "scene3d/frame.hpp"
#include "ui_theme.hpp"
#include "view_backdrop.hpp"
#include "view_grid_gpu.hpp"

namespace scene3d::render_test {

namespace {

using Microsoft::WRL::ComPtr;

plugin::view_grid_gpu::GridDepth g_depth;  // 今重ねている絵の深度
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
    if (!plugin::view_grid_gpu::init(device, [] { return g_depth; })) {
        error = "グリッドのシェーダを作れません";
        return false;
    }
    g_ready = true;
    return true;
}

// 描いた絵の写し (下敷きの上に重ねるため) と、その重ね方 (乗算済みα。エディタの視点と同じ)
struct Picture {
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11BlendState> blend;
    ID3D11DeviceContext* context = nullptr;
};
bool copy_picture(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* target, Picture& out) {
    D3D11_TEXTURE2D_DESC td{};
    target->GetDesc(&td);
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> copy;
    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA,
                          D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    if (FAILED(device->CreateTexture2D(&td, nullptr, &copy)) || FAILED(device->CreateShaderResourceView(copy.Get(), nullptr, &out.srv)) ||
        FAILED(device->CreateBlendState(&bd, &out.blend))) {
        return false;
    }
    context->CopyResource(copy.Get(), target);
    out.context = context;
    return true;
}

}  // namespace

FrameCamera overlay_camera(const TestScene& t, int width, int height) {
    const float scene_h = static_cast<float>(t.scene.settings.height > 0 ? t.scene.settings.height : height);
    const std::optional<Camera> cam = active_camera(t.scene);
    return make_frame_camera(cam ? &*cam : nullptr, static_cast<float>(width), static_cast<float>(height), scene_h,
                             static_cast<float>(t.frame.width > 0 ? t.frame.height : height) / scene_h);
}

bool overlay_view(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* target, const plugin::view_grid_gpu::GridDepth& depth,
                  const TestScene& t, std::string& error) {
    if (!ensure_imgui(device, context, error)) return false;
    D3D11_TEXTURE2D_DESC td{};
    target->GetDesc(&td);
    const float w = static_cast<float>(td.Width), h = static_cast<float>(td.Height);
    const bool framed = t.frame.width > 0;
    const ImVec2 size(w, h);
    const ImVec2 frame_min(static_cast<float>(framed ? t.frame.x : 0), static_cast<float>(framed ? t.frame.y : 0));
    const ImVec2 frame_max(framed ? static_cast<float>(t.frame.right()) : w, framed ? static_cast<float>(t.frame.bottom()) : h);
    Picture picture;
    plugin::BackdropImage image;
    if (t.background) {
        if (!copy_picture(device, context, target, picture)) {
            error = "絵の写しを作れません";
            return false;
        }
        image.want(t.background->image);
        while (image.pending()) {
            if (!image.upload(device)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (!image.error().empty()) {
            error = "背景の画像: " + image.error();
            return false;
        }
    }
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = size;
    io.DeltaTime = 1.0f / 60.0f;
    ImGui_ImplDX11_NewFrame();
    ImGui::NewFrame();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    BackdropTone tone;
    if (t.background) {
        plugin::view_backdrop::draw(dl, ImVec2(0.0f, 0.0f), size, frame_min, frame_max, *t.background, &image, plugin::ui::kBackdropCell);
        tone = plugin::view_backdrop::tone_of(*t.background, &image);
        dl->AddCallback([](const ImDrawList*, const ImDrawCmd* cmd) {
            const Picture& p = *static_cast<const Picture*>(cmd->UserCallbackData);
            p.context->OMSetBlendState(p.blend.Get(), nullptr, 0xffffffffu);
        }, &picture);
        dl->AddImage(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(picture.srv.Get()))), ImVec2(0.0f, 0.0f), size);
        dl->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
    }
    if (t.view_grid) {
        const FrameCamera fc = overlay_camera(t, static_cast<int>(td.Width), static_cast<int>(td.Height));
        plugin::view_backdrop::by_tone(dl, ImVec2(0.0f, 0.0f), size, frame_min.y, frame_max.y, tone, [&](bool dark) {
            plugin::view_grid_gpu::draw(dl, ImVec2(0.0f, 0.0f), size, fc, 1.0f, dark);
        });
    }
    ImGui::Render();

    ComPtr<ID3D11RenderTargetView> rtv;
    if (FAILED(device->CreateRenderTargetView(target, nullptr, &rtv))) {
        error = "視点の重ねる物を描く先を作れません";
        return false;
    }
    ID3D11RenderTargetView* rt = rtv.Get();
    context->OMSetRenderTargets(1, &rt, nullptr);
    g_depth = depth;
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g_depth = {};
    ID3D11RenderTargetView* none = nullptr;
    context->OMSetRenderTargets(1, &none, nullptr);
    return true;
}

}  // namespace scene3d::render_test
