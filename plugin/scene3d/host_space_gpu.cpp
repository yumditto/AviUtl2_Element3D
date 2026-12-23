#include "host_space_gpu.hpp"

#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>

#include "common.hpp"

namespace scene3d::plugin::host_space_gpu {

namespace {

using Microsoft::WRL::ComPtr;

// 深度は使わないので、奥行きの面で切られないように真ん中にする (手前は core で切ってある)
constexpr char kShader[] = R"(
cbuffer Params : register(b0) { row_major float4x4 m; };
float4 vsmain(float3 pos : POSITION) : SV_Position {
    float4 p = mul(m, float4(pos, 1.0));
    p.z = 0.5 * p.w;
    return p;
}
float4 psmain() : SV_Target { return 0.0; }
)";

struct State {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3DDeviceContextState> context;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> cb;
    ComPtr<ID3D11Buffer> vb;
    UINT vb_bytes = 0;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> depth;
};
State g_state;

bool ensure(ID3D11Device* device, std::wstring& error) {
    if (g_state.device.Get() == device) return true;
    g_state = State{};
    ComPtr<ID3D11Device1> device1;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&device1)))) {
        error = L"ID3D11Device1 が使えません";
        return false;
    }
    State s;
    const D3D_FEATURE_LEVEL level = device->GetFeatureLevel();
    const UINT flags = (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) != 0
                           ? static_cast<UINT>(D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED)
                           : 0u;
    ComPtr<ID3DBlob> vs, ps, log;
    const auto compile = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& out) {
        return SUCCEEDED(D3DCompile(kShader, sizeof(kShader) - 1, "scene3d_host_space", nullptr, nullptr, entry, target, 0, 0,
                                    &out, &log));
    };
    const D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(text3d::Mat4);
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    CD3D11_DEPTH_STENCIL_DESC dd{CD3D11_DEFAULT()};
    dd.DepthEnable = FALSE;
    if (FAILED(device1->CreateDeviceContextState(flags, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr,
                                                 &s.context)) ||
        !compile("vsmain", "vs_5_0", vs) || !compile("psmain", "ps_5_0", ps) ||
        FAILED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &s.vs)) ||
        FAILED(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &s.ps)) ||
        FAILED(device->CreateInputLayout(&element, 1, vs->GetBufferPointer(), vs->GetBufferSize(), &s.layout)) ||
        FAILED(device->CreateBuffer(&cb, nullptr, &s.cb)) || FAILED(device->CreateRasterizerState(&rd, &s.raster)) ||
        FAILED(device->CreateDepthStencilState(&dd, &s.depth))) {
        error = L"3D配置の描画の準備に失敗";
        return false;
    }
    s.device = device;
    g_state = std::move(s);
    return true;
}

// 本体のバッファを CPU で読むための置き場 (描くたびに作らないように持っておく)
struct Readback {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11Buffer> buffer;
    UINT size = 0;
    UINT offset = 0, bytes = 0;  // 今回読む範囲
};
Readback g_constants, g_vertices;

// GPU に写しを頼む (待たない)。範囲がバッファに無ければ false
bool begin_read(ID3D11DeviceContext* ctx, ID3D11Buffer* source, UINT offset, UINT bytes, Readback& to) {
    D3D11_BUFFER_DESC d{};
    source->GetDesc(&d);
    if (d.ByteWidth < offset + bytes) return false;
    const bool whole = (d.BindFlags & D3D11_BIND_CONSTANT_BUFFER) != 0;  // 定数バッファは一部だけを写せないことがある
    const UINT size = whole ? d.ByteWidth : bytes;
    ComPtr<ID3D11Device> device;
    ctx->GetDevice(&device);
    if (!to.buffer || to.device != device || to.size != size) {
        to = Readback{};
        D3D11_BUFFER_DESC sd{};
        sd.ByteWidth = size;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateBuffer(&sd, nullptr, &to.buffer))) return false;
        to.device = device;
        to.size = size;
    }
    if (whole) {
        ctx->CopyResource(to.buffer.Get(), source);
    } else {
        const D3D11_BOX box{offset, 0, 0, offset + bytes, 1, 1};
        ctx->CopySubresourceRegion(to.buffer.Get(), 0, 0, 0, 0, source, 0, &box);
    }
    to.offset = whole ? offset : 0;
    to.bytes = bytes;
    return true;
}
// 頼んだ写しを読む (GPU が写し終わるのを待つ)
bool finish_read(ID3D11DeviceContext* ctx, const Readback& from, void* out) {
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(from.buffer.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    std::memcpy(out, static_cast<const char*>(m.pData) + from.offset, from.bytes);
    ctx->Unmap(from.buffer.Get(), 0);
    return true;
}

}  // namespace

std::vector<HostVertex> probe_vertices() {
    const HostVertex o{};
    HostVertex x = o, y = o, z = o;
    x.x = y.y = z.z = kProbeLength;
    return {o, o, x, o, o, y, o, o, z};
}

HostMatrix read_matrix(ID3D11DeviceContext* ctx) {
    HostMatrix r;
    if (!ctx) {
        r.note = L"デバイスがありません";
        return r;
    }
    const auto t0 = std::chrono::steady_clock::now();
    // 2 つの写しを頼んでから読む (GPU を待つのは 1 回)
    ComPtr<ID3D11Buffer> cb;
    ctx->VSGetConstantBuffers(0, 1, &cb);
    const bool constants = cb && begin_read(ctx, cb.Get(), 0, sizeof(r.matrix.m), g_constants);
    ComPtr<ID3D11Buffer> vb;
    UINT stride = 0, offset = 0;
    ctx->IAGetVertexBuffers(0, 1, &vb, &stride, &offset);
    const bool vertices = vb && stride >= sizeof(float) * 3 && stride <= 256 &&
                          begin_read(ctx, vb.Get(), offset, stride * static_cast<UINT>(kProbeVertices), g_vertices);
    if (!cb) {
        r.note = L"頂点シェーダの定数がありません";
    } else if (!constants || !finish_read(ctx, g_constants, r.matrix.m)) {
        r.note = L"頂点シェーダの定数を読めません";
    } else {
        r.ok = true;
    }
    // 渡した頂点を本体がそのまま使ったか (オブジェクトの位置・回転を先に掛けていないか)
    if (vertices) {
        std::vector<char> bytes(static_cast<std::size_t>(stride) * kProbeVertices);
        if (finish_read(ctx, g_vertices, bytes.data())) {
            const auto at = [&](int i) {
                float p[3];
                std::memcpy(p, bytes.data() + static_cast<std::size_t>(stride) * static_cast<std::size_t>(i), sizeof(p));
                return text3d::Vec3{p[0], p[1], p[2]};
            };
            const text3d::Vec3 o = at(0), axis[3] = {at(2) - o, at(5) - o, at(8) - o};
            const float l = text3d::length(axis[0]);
            const bool same = std::isfinite(l) && l > 1e-3f && std::abs(text3d::length(axis[1]) - l) < l * 0.01f &&
                              std::abs(text3d::length(axis[2]) - l) < l * 0.01f;
            r.note += format(L" 頂点[%u] 原点=(%.2f,%.2f,%.2f) X=(%.2f,%.2f,%.2f) Y=(%.2f,%.2f,%.2f) Z=(%.2f,%.2f,%.2f)", stride, o.x,
                             o.y, o.z, axis[0].x, axis[0].y, axis[0].z, axis[1].x, axis[1].y, axis[1].z, axis[2].x, axis[2].y,
                             axis[2].z);
            if (same) {
                r.vertices_read = true;
                for (int c = 0; c < 3; ++c) {
                    r.object.m[0][c] = axis[c].x / kProbeLength;
                    r.object.m[1][c] = axis[c].y / kProbeLength;
                    r.object.m[2][c] = axis[c].z / kProbeLength;
                }
                r.object.m[0][3] = o.x;
                r.object.m[1][3] = o.y;
                r.object.m[2][3] = o.z;
                r.matrix = r.matrix * r.object;
            }
        }
    } else {
        r.note += L" 頂点バッファなし";
    }
    r.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return r;
}

bool make_halo(ID3D11Texture2D* image, ID3D11Texture2D* halo, const std::vector<HostVertex>& triangles,
               const text3d::Mat4& matrix, std::wstring& error) {
    if (!image || !halo) {
        error = L"画像がありません";
        return false;
    }
    ComPtr<ID3D11Device> device;
    image->GetDevice(&device);
    if (!ensure(device.Get(), error)) return false;
    ComPtr<ID3D11DeviceContext> ctx;
    device->GetImmediateContext(&ctx);
    ComPtr<ID3D11DeviceContext1> ctx1;
    if (FAILED(ctx.As(&ctx1))) {
        error = L"ID3D11DeviceContext1 が使えません";
        return false;
    }
    ctx->CopyResource(halo, image);
    if (triangles.empty()) return true;
    ComPtr<ID3D11RenderTargetView> rtv;
    if (FAILED(device->CreateRenderTargetView(halo, nullptr, &rtv))) {
        error = L"描き込めない画像です";
        return false;
    }
    if (triangles.size() > std::numeric_limits<UINT>::max() / sizeof(HostVertex)) {
        error = L"三角形が多すぎます";
        return false;
    }
    const UINT bytes = static_cast<UINT>(triangles.size() * sizeof(HostVertex));
    if (!g_state.vb || g_state.vb_bytes < bytes) {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = std::max(bytes + std::min(bytes / 2, 64u << 20), 1u << 16);
        d.Usage = D3D11_USAGE_DYNAMIC;
        d.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        g_state.vb.Reset();
        if (FAILED(device->CreateBuffer(&d, nullptr, &g_state.vb))) {
            g_state.vb_bytes = 0;
            error = L"頂点バッファを作れません";
            return false;
        }
        g_state.vb_bytes = d.ByteWidth;
    }
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(g_state.vb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
    std::memcpy(m.pData, triangles.data(), bytes);
    ctx->Unmap(g_state.vb.Get(), 0);
    if (FAILED(ctx->Map(g_state.cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
    std::memcpy(m.pData, matrix.m, sizeof(matrix.m));
    ctx->Unmap(g_state.cb.Get(), 0);

    D3D11_TEXTURE2D_DESC desc{};
    halo->GetDesc(&desc);
    ComPtr<ID3DDeviceContextState> host;
    ctx1->SwapDeviceContextState(g_state.context.Get(), &host);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(desc.Width), static_cast<float>(desc.Height), 0.0f, 1.0f};
    const UINT stride = sizeof(HostVertex), offset = 0;
    ctx->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    ctx->OMSetDepthStencilState(g_state.depth.Get(), 0);
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetState(g_state.raster.Get());
    ctx->IASetInputLayout(g_state.layout.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetVertexBuffers(0, 1, g_state.vb.GetAddressOf(), &stride, &offset);
    ctx->VSSetShader(g_state.vs.Get(), nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, g_state.cb.GetAddressOf());
    ctx->PSSetShader(g_state.ps.Get(), nullptr, 0);
    ctx->Draw(static_cast<UINT>(triangles.size()), 0);
    ctx->ClearState();
    ctx1->SwapDeviceContextState(host.Get(), nullptr);
    return true;
}

void reset() {
    g_state = State{};
    g_constants = Readback{};
    g_vertices = Readback{};
}

}  // namespace scene3d::plugin::host_space_gpu
