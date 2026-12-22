#include "view_grid_gpu.hpp"

#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>

#include "imgui_impl_dx11.h"
#include "ui_theme.hpp"

namespace scene3d::plugin::view_grid_gpu {

namespace {

using Microsoft::WRL::ComPtr;

// ImGui の頂点シェーダの出力 (imgui_impl_dx11.cpp の PS_INPUT と同じ並び)。
// uv.x = 線の奥行き (z / w)、uv.y = 線の幅の向きの位置 (-1〜1。縁を薄くする)
constexpr char kShader[] = R"(
cbuffer GridParams : register(b0) {
    float2 origin;      // 視点の絵の左上 (フレームバッファの px)
    float2 to_texel;    // フレームバッファの px → 深度のテクセル
    float2 limit;       // 深度の大きさ (テクセル)
    float near_z;
    float far_z;
    float half_width;   // 線の幅の半分 (フレームバッファの px)
    float use_depth;    // 0 なら深度で切らない (まだ描いていない・大きさが合わない)
    float2 pad;
};
struct PS_INPUT {
    float4 pos : SV_POSITION;
    float4 col : COLOR0;
    float2 uv  : TEXCOORD0;
};
#if GRID_MSAA
Texture2DMS<float> scene_depth : register(t1);
#else
Texture2D<float> scene_depth : register(t1);
#endif
// クリップ座標の z / w → 視点からの奥行き (text3d::perspective_px の逆)
float linear_depth(float z) { return near_z * far_z / max(far_z - z * (far_z - near_z), 1e-6); }
float4 main(PS_INPUT input) : SV_Target {
    if (use_depth > 0.5) {
        int2 p = int2((input.pos.xy - origin) * to_texel);
        if (p.x >= 0 && p.y >= 0 && p.x < (int)limit.x && p.y < (int)limit.y) {
#if GRID_MSAA
            float d = scene_depth.Load(p, 0);
#else
            float d = scene_depth.Load(int3(p, 0));
#endif
            // 物の面より奥の線は描かない (床に置いた物の接する所がちらつかないよう、少しだけ余裕を持つ)
            if (d < 1.0 && linear_depth(input.uv.x) > linear_depth(d) * 1.002 + 0.05) discard;
        }
    }
    float a = saturate((1.0 - abs(input.uv.y)) * half_width);
    return float4(input.col.rgb, input.col.a * a);
}
)";

struct Params {
    float origin[2];
    float to_texel[2];
    float limit[2];
    float near_z;
    float far_z;
    float half_width;
    float use_depth;
    float pad[2];
};
static_assert(sizeof(Params) % 16 == 0);

struct State {
    ComPtr<ID3D11PixelShader> ps[2];  // [0] 1 サンプル・[1] MSAA
    ComPtr<ID3D11Buffer> cb;
    std::function<text3d::win::DepthView()> depth;
};
State* g_state = nullptr;
float g_half_width = 1.0f;  // 今の begin の線の幅の半分 (ImGui の座標)。頂点はこの幅で置き、縁はシェーダで薄くする

// begin() のコールバックへ渡す値 (ImGui がコピーして持つ)
struct Begin {
    float origin[2];  // ImGui の座標
    float size[2];
    float near_z;
    float far_z;
    float half_width;  // ImGui の座標の px
};

bool compile(ID3D11Device* device, bool msaa, ComPtr<ID3D11PixelShader>& out) {
    const D3D_SHADER_MACRO defines[] = {{"GRID_MSAA", msaa ? "1" : "0"}, {nullptr, nullptr}};
    ComPtr<ID3DBlob> code, error;
    if (FAILED(D3DCompile(kShader, sizeof(kShader) - 1, "scene3d_view_grid", defines, nullptr, "main", "ps_5_0", 0, 0, &code,
                          &error))) {
        return false;
    }
    return SUCCEEDED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &out));
}

void on_begin(const ImDrawList*, const ImDrawCmd* cmd) {
    ImGui_ImplDX11_RenderState* rs = ImGui_ImplDX11_GetRenderState();
    if (!g_state || !rs || !rs->DeviceContext) return;
    ID3D11DeviceContext* ctx = rs->DeviceContext;
    Begin b;
    std::memcpy(&b, cmd->UserCallbackData, sizeof(b));
    const ImVec2 fb = ImGui::GetIO().DisplayFramebufferScale;
    const text3d::win::DepthView dv = g_state->depth ? g_state->depth() : text3d::win::DepthView{};
    Params p{};
    p.origin[0] = b.origin[0] * fb.x;
    p.origin[1] = b.origin[1] * fb.y;
    const float w = b.size[0] * fb.x, h = b.size[1] * fb.y;
    const bool use = dv.srv && dv.width > 0 && dv.height > 0 && w >= 1.0f && h >= 1.0f;
    p.to_texel[0] = use ? static_cast<float>(dv.width) / w : 1.0f;
    p.to_texel[1] = use ? static_cast<float>(dv.height) / h : 1.0f;
    p.limit[0] = static_cast<float>(dv.width);
    p.limit[1] = static_cast<float>(dv.height);
    p.near_z = b.near_z;
    p.far_z = b.far_z;
    p.half_width = std::max(b.half_width * fb.x, 0.5f);
    p.use_depth = use ? 1.0f : 0.0f;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(g_state->cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    std::memcpy(m.pData, &p, sizeof(p));
    ctx->Unmap(g_state->cb.Get(), 0);
    const int k = use && dv.samples > 1 ? 1 : 0;
    ctx->PSSetShader(g_state->ps[k].Get(), nullptr, 0);
    ID3D11Buffer* cb = g_state->cb.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ID3D11ShaderResourceView* srv = use ? dv.srv : nullptr;
    ctx->PSSetShaderResources(1, 1, &srv);
}

void on_end(const ImDrawList*, const ImDrawCmd*) {
    ImGui_ImplDX11_RenderState* rs = ImGui_ImplDX11_GetRenderState();
    if (!rs || !rs->DeviceContext) return;
    // 深度を外す (次に描くときに深度として使うため)。シェーダは次の ResetRenderState が戻す
    ID3D11ShaderResourceView* none = nullptr;
    rs->DeviceContext->PSSetShaderResources(1, 1, &none);
    ID3D11Buffer* no_cb = nullptr;
    rs->DeviceContext->PSSetConstantBuffers(0, 1, &no_cb);
}

}  // namespace

bool init(ID3D11Device* device, std::function<text3d::win::DepthView()> depth) {
    shutdown();
    if (!device) return false;
    auto* s = new State;
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(Params);
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (!compile(device, false, s->ps[0]) || !compile(device, true, s->ps[1]) ||
        FAILED(device->CreateBuffer(&bd, nullptr, &s->cb))) {
        delete s;
        return false;
    }
    s->depth = std::move(depth);
    g_state = s;
    return true;
}

void shutdown() {
    delete g_state;
    g_state = nullptr;
}

bool ready() { return g_state != nullptr; }

void begin(ImDrawList* dl, ImVec2 pos, ImVec2 size, float near_z, float far_z, float line_width) {
    g_half_width = (std::max(line_width, 0.0f) + 1.0f) * 0.5f;
    Begin b{{pos.x, pos.y}, {size.x, size.y}, near_z, far_z, g_half_width};
    dl->AddCallback(on_begin, &b, sizeof(b));
}

void line(ImDrawList* dl, ImVec2 a, float depth_a, ImVec2 b, float depth_b, ImU32 col) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (!(len > 1e-4f)) return;
    const float h = g_half_width;
    const ImVec2 n(-dy / len * h, dx / len * h);
    dl->PrimReserve(6, 4);
    dl->PrimQuadUV(ImVec2(a.x + n.x, a.y + n.y), ImVec2(b.x + n.x, b.y + n.y), ImVec2(b.x - n.x, b.y - n.y),
                   ImVec2(a.x - n.x, a.y - n.y), ImVec2(depth_a, 1.0f), ImVec2(depth_b, 1.0f), ImVec2(depth_b, -1.0f),
                   ImVec2(depth_a, -1.0f), col);
}

void end(ImDrawList* dl) {
    dl->AddCallback(on_end, nullptr);
    dl->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
}

void draw(ImDrawList* dl, ImVec2 pos, ImVec2 size, const FrameCamera& cam, float line_width) {
    const float distance = text3d::length(cam.target - cam.eye);
    const auto faded = [](ImU32 col, float k) {
        const auto a = static_cast<std::uint32_t>(static_cast<float>((col >> IM_COL32_A_SHIFT) & 0xFFu) * std::clamp(k, 0.0f, 1.0f));
        return (col & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
    };
    const bool depth_test = ready();
    if (depth_test) begin(dl, pos, size, cam.near_z, cam.far_z, line_width);
    for (const GridLine& l : grid_lines(cam.target.x, cam.target.z, grid_spacing(distance), 20)) {
        text3d::ScreenPoint a, b;
        if (!project_segment(cam.view_proj, l.a, l.b, size.x, size.y, cam.near_z, a, b)) continue;
        ImU32 col = l.major ? ui::color::grid_major : ui::color::grid;
        if (l.axis == 0) col = (ui::color::axis_x & ~IM_COL32_A_MASK) | (ui::color::grid_axis_alpha << IM_COL32_A_SHIFT);
        if (l.axis == 2) col = (ui::color::axis_z & ~IM_COL32_A_MASK) | (ui::color::grid_axis_alpha << IM_COL32_A_SHIFT);
        col = faded(col, l.axis >= 0 ? 1.0f : l.fade);
        const ImVec2 pa(pos.x + a.x, pos.y + a.y), pb(pos.x + b.x, pos.y + b.y);
        if (depth_test) {
            line(dl, pa, a.depth, pb, b.depth, col);
        } else {
            dl->AddLine(pa, pb, col, line_width);
        }
    }
    if (depth_test) end(dl);
}

}  // namespace scene3d::plugin::view_grid_gpu
