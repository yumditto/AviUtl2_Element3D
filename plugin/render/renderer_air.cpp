// 描画 (Renderer) の空気の物: 霧と光の筋・煙と雲・浮遊物 (docs/code-map.md)
#include "renderer_internal.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>

#include "renderer_shaders.hpp"
#include "text3d/fog.hpp"
#include "text3d/motes.hpp"
#include "text3d/volume.hpp"

namespace text3d::win {

namespace {

// fog.hlsl の cbuffer Fog (b9。M2-54)
struct FogConstants {
    float view_proj[16];
    float first;
    float log;
    float slices;
    std::uint32_t on;
    float center[3];
    float thick;
    float right[3];
    float start;
    float down[3];
    float range;
    float color[3];
    float side;
    float ambient[3];
    float light;
    float base;
    float fade;
    float noise;
    float noise_scale;
    float noise_offset[3];
    float noise_cos;
    std::uint32_t cells[3];
    float noise_sin;
    std::uint32_t steps;
    float pixel[2];
    float pad;
    float gain[kMaxSceneLights];
};
static_assert(sizeof(FogConstants) == 224 + 4 * kMaxSceneLights);

// volume.hlsl の cbuffer Volume (b10。M2-55)
struct VolumeConstants {
    float to_local[16];
    float to_world[16];
    float rect[4];
    float eye[3];
    float density;
    float center[3];
    float edge;
    float right[3];
    float noise;
    float down[3];
    float noise_scale;
    float half[3];
    float puff;
    float offset[3];
    float cos;
    float color[3];
    float sin;
    float ambient[3];
    float light;
    float glow[3];
    float side;
    std::uint32_t cells[3];
    float shadow;
    std::uint32_t lit_cells[3];
    std::uint32_t shape;
    std::uint32_t octaves, split, steps, shadow_steps;
    float depth_a, depth_b;
    std::uint32_t samples;
    float exposure;
};
static_assert(sizeof(VolumeConstants) == 352);

// motes.hlsl の cbuffer Motes (b10。M2-56)
struct MotesConstants {
    float view_proj[16];
    float eye[3];
    float exposure;
    float wide[2];
    float px[2];
    float lens_at[2];
    float jitter[2];
    float blur;
    float scale;
    float depth_a, depth_b;
    float area;
    float rim;
    float max_alpha;
    std::uint32_t samples;
    std::uint32_t first, count;
    std::uint32_t pad[2];
    DofEdges edges;
};
static_assert(sizeof(MotesConstants) == 160 + 4 * kDofEdges);
static_assert(sizeof(MoteDot) == 32 && sizeof(MoteLook) == 48);

}  // namespace

// ---- 霧と光の筋 (M2-54。docs/m2-volume.md) ----

bool Renderer::draws_fog(const FrameParams& params) { return params.fog.params.visible() && params.view_mode == 0; }

bool Renderer::ensure_fog(const FrameParams& params, RenderReport& report) {
    HRESULT hr = S_OK;
    if (!fog_cs_) {
        if (device_->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) {
            report.fog_error = L"Direct3D 11 に対応した GPU が要ります";
            return false;
        }
        if (!params.wait_crystal && !fog_shaders_ready()) {
            report.fog_pending = true;
            return false;
        }
        const std::shared_ptr<const FogBlobs> b = fog_blobs_future().get();
        if (!b->error.empty()) {
            report.fog_error = b->error;
            return false;
        }
        const auto pixel = [&](const ComPtr<ID3DBlob>& blob, ComPtr<ID3D11PixelShader>& ps) {
            if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, ps.ReleaseAndGetAddressOf());
        };
        pixel(b->back_ps, fog_back_ps_);
        pixel(b->ray_ps, fog_ray_ps_);
        pixel(b->ao_ps[0], fog_ao_ps_[0]);
        pixel(b->ao_ps[1], fog_ao_ps_[1]);
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cb.ByteWidth = sizeof(FogConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, fog_cb_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->sum_cs->GetBufferPointer(), b->sum_cs->GetBufferSize(), nullptr, fog_sum_cs_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->cs->GetBufferPointer(), b->cs->GetBufferSize(), nullptr, &fog_cs_);
    }
    // 升目の大きさは出力の枠から決め、枠の外 (エディタの視点。M2-66) へ同じ大きさで続ける
    const InnerFrame frame = inner_frame(params);
    FogGrid grid = fog_grid(params.fog.quality, static_cast<int>(frame.width) / ssaa_, static_cast<int>(frame.height) / ssaa_);
    const auto widen = [](int cells, UINT whole, UINT part) {
        return static_cast<int>((static_cast<std::uint64_t>(cells) * whole + part - 1) / part);
    };
    grid.width = widen(grid.width, width_, frame.width);
    grid.height = widen(grid.height, height_, frame.height);
    if (SUCCEEDED(hr) && (!fog_uav_[1] || grid.width != fog_grid_.width || grid.height != fog_grid_.height || grid.slices != fog_grid_.slices)) {
        release_fog();
        D3D11_TEXTURE3D_DESC td{};
        td.Width = static_cast<UINT>(grid.width);
        td.Height = static_cast<UINT>(grid.height);
        td.Depth = static_cast<UINT>(grid.slices);
        td.MipLevels = 1;
        td.Format = kColorFormat;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        for (std::size_t i = 0; i < fog_uav_.size() && SUCCEEDED(hr); ++i) {
            ComPtr<ID3D11Texture3D> tex;
            hr = device_->CreateTexture3D(&td, nullptr, &tex);
            if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(tex.Get(), nullptr, &fog_srv_[i]);
            if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(tex.Get(), nullptr, &fog_uav_[i]);
        }
        report.resources_recreated = true;
    }
    fog_grid_ = grid;
    if (FAILED(hr)) {
        report.fog_error = hr_text(L"霧の準備に失敗", hr);
        release_fog();
        return false;
    }
    return true;
}

void Renderer::release_fog() {
    fog_srv_ = {};
    fog_uav_ = {};
    fog_grid_ = {};
    fog_ready_ = false;
}

void Renderer::build_fog(ID3D11DeviceContext* ctx, const FrameParams& params, bool shadows, RenderReport& report) {
    const FogParams& f = params.fog.params;
    ViewRays rays;
    if (!view_rays(params.view_proj, 0.0f, EnvAdjust{}, rays)) return;
    // 奥行きは正面の向きに測るので、霧の始まりは、出力の枠で一番斜めの向き (角) に合わせる
    const InnerFrame frame = inner_frame(params);
    const float share_x = static_cast<float>(frame.width) / static_cast<float>(width_), share_y = static_cast<float>(frame.height) / static_cast<float>(height_);
    float longest = 1.0f;
    for (const float x : {-share_x, share_x}) {
        for (const float y : {-share_y, share_y}) longest = std::max(longest, length(rays.center + rays.right * x + rays.down * y));
    }
    const FogSlices slices{std::max(f.start, 0.0f) / longest, f.range};
    FogConstants c{};
    const auto put = [](float (&out)[3], Vec3 v) {
        out[0] = v.x;
        out[1] = v.y;
        out[2] = v.z;
    };
    copy_matrix(c.view_proj, params.view_proj);
    c.first = slices.first;
    c.log = 1.0f / std::log2(1.0f + (slices.last - slices.first) / kFogSliceScale);
    c.slices = static_cast<float>(fog_grid_.slices - 1);
    c.on = 1u;
    put(c.center, rays.center);
    put(c.right, rays.right);
    put(c.down, rays.down);
    c.thick = f.density;
    c.start = f.start;
    c.range = f.range;
    put(c.color, f.color);
    c.side = f.anisotropy;
    put(c.ambient, f.ambient);
    c.light = f.light;
    c.base = f.height_base;
    c.fade = f.height_fade > 0.0f ? 3.0f / f.height_fade : 0.0f;
    c.noise = f.noise;
    c.noise_scale = 1.0f / std::max(f.noise_size, 1e-3f);
    put(c.noise_offset, f.noise_offset);
    c.noise_cos = std::cos(f.noise_phase);
    c.noise_sin = std::sin(f.noise_phase);
    c.cells[0] = static_cast<std::uint32_t>(fog_grid_.width);
    c.cells[1] = static_cast<std::uint32_t>(fog_grid_.height);
    c.cells[2] = static_cast<std::uint32_t>(fog_grid_.slices);
    c.steps = static_cast<std::uint32_t>(fog_grid_.steps);
    c.pixel[0] = 1.0f / static_cast<float>(width_);
    c.pixel[1] = 1.0f / static_cast<float>(height_);
    for (std::size_t i = 0; i < std::min<std::size_t>(params.lights.size(), kMaxSceneLights); ++i) c.gain[i] = params.lights[i].fog;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(fog_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(fog_cb_.Get(), 0);
    if (!bind_air_lights(ctx, params, shadows)) return;
    ID3D11Buffer* cb = fog_cb_.Get();
    ctx->CSSetConstantBuffers(kFogCb, 1, &cb);
    ID3D11ShaderResourceView* none = nullptr;
    const auto run = [&](ID3D11ComputeShader* cs, std::size_t to, UINT group, UINT depth) {
        ID3D11ShaderResourceView* from = to == 0 ? nullptr : fog_srv_[0].Get();
        ID3D11UnorderedAccessView* uav = fog_uav_[to].Get();
        ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
        ctx->CSSetShaderResources(kFogSrv, 1, &from);
        ctx->CSSetShader(cs, nullptr, 0);
        ctx->Dispatch((c.cells[0] + group - 1) / group, (c.cells[1] + group - 1) / group, depth);
        ctx->CSSetShaderResources(kFogSrv, 1, &none);
        uav = nullptr;
        ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    };
    run(fog_cs_.Get(), 0, 4, (c.cells[2] + 3) / 4);
    run(fog_sum_cs_.Get(), 1, 8, 1);
    unbind_air_lights(ctx);
    fog_ready_ = true;
    report.fog_cells = fog_grid_.width * fog_grid_.height * fog_grid_.slices;
}

bool Renderer::bind_air_lights(ID3D11DeviceContext* ctx, const FrameParams& params, bool shadows) {
    const auto scene = std::make_unique<SceneConstants>();
    scene->eye[0] = params.eye.x;
    scene->eye[1] = params.eye.y;
    scene->eye[2] = params.eye.z;
    scene->exposure = params.exposure;
    put_lights(*scene, params, shadows);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(scene_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    std::memcpy(mapped.pData, scene.get(), sizeof(SceneConstants));
    ctx->Unmap(scene_cb_.Get(), 0);

    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
    ID3D11Buffer* cbs[2] = {scene_cb_.Get(), shadows_cb_.Get()};
    ctx->CSSetConstantBuffers(0, 2, cbs);
    ID3D11SamplerState* samplers[2] = {linear_clamp_.Get(), shadow_cmp_.Get()};
    ctx->CSSetSamplers(0, 2, samplers);
    ID3D11ShaderResourceView* shadow = shadows ? shadow_srv_.Get() : nullptr;
    ctx->CSSetShaderResources(1, 1, &shadow);
    ID3D11ShaderResourceView* profiles = params.light_profiles.empty() ? nullptr : profile_srv_.Get();
    ctx->CSSetShaderResources(kProfileSrv, 1, &profiles);
    return true;
}

void Renderer::unbind_air_lights(ID3D11DeviceContext* ctx) {
    ID3D11ShaderResourceView* none = nullptr;
    ctx->CSSetShaderResources(1, 1, &none);
    ctx->CSSetShaderResources(kProfileSrv, 1, &none);
    ctx->CSSetShader(nullptr, nullptr, 0);
}

void Renderer::bind_fog(ID3D11DeviceContext* ctx, bool compute) const {
    ID3D11Buffer* cb = fog_ready_ ? fog_cb_.Get() : nullptr;  // 置かなければ 0 (霧なし)
    ID3D11ShaderResourceView* srv = fog_ready_ ? fog_srv_[1].Get() : nullptr;
    if (compute) {
        ctx->CSSetConstantBuffers(kFogCb, 1, &cb);
        ctx->CSSetShaderResources(kFogSrv, 1, &srv);
    } else {
        ctx->PSSetConstantBuffers(kFogCb, 1, &cb);
        ctx->PSSetShaderResources(kFogSrv, 1, &srv);
    }
}

void Renderer::unbind_fog(ID3D11DeviceContext* ctx, bool compute) {
    ID3D11ShaderResourceView* none = nullptr;
    if (compute) {
        ctx->CSSetShaderResources(kFogSrv, 1, &none);
    } else {
        ctx->PSSetShaderResources(kFogSrv, 1, &none);
    }
}

void Renderer::draw_fog_backdrop(ID3D11DeviceContext* ctx) {
    begin_glow_passes(ctx);
    ctx->RSSetState(rs_nocull_.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->OMSetBlendState(blend_under_.Get(), nullptr, 0xffffffff);
    bind_fog(ctx);
    ctx->PSSetShader(fog_back_ps_.Get(), nullptr, 0);
    ctx->Draw(3, 0);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
}

// ---- 煙・雲 (M2-55。docs/m2-volume.md) ----

bool Renderer::draws_volumes(const FrameParams& params) { return !params.volumes.empty() && params.view_mode == 0; }

bool Renderer::ensure_volumes(const FrameParams& params, RenderReport& report) {
    HRESULT hr = S_OK;
    if (!volume_cs_) {
        if (device_->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) {
            report.volume_error = L"Direct3D 11 に対応した GPU が要ります";
            return false;
        }
        if (!params.wait_crystal && !volume_shaders_ready()) {
            report.volume_pending = true;
            return false;
        }
        const std::shared_ptr<const VolumeBlobs> b = volume_blobs_future().get();
        if (!b->error.empty()) {
            report.volume_error = b->error;
            return false;
        }
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cb.ByteWidth = sizeof(VolumeConstants);
        hr = device_->CreateBuffer(&cb, nullptr, volume_cb_.ReleaseAndGetAddressOf());
        const auto code = [](const ComPtr<ID3DBlob>& blob) { return std::pair{blob->GetBufferPointer(), blob->GetBufferSize()}; };
        const auto [vs, vs_size] = code(b->vs);
        if (SUCCEEDED(hr)) hr = device_->CreateVertexShader(vs, vs_size, nullptr, volume_vs_.ReleaseAndGetAddressOf());
        const auto [ps, ps_size] = code(b->ps);
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(ps, ps_size, nullptr, volume_ps_.ReleaseAndGetAddressOf());
        const auto [depth, depth_size] = code(b->depth_ps);
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(depth, depth_size, nullptr, volume_depth_ps_.ReleaseAndGetAddressOf());
        const auto [light, light_size] = code(b->light_cs);
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(light, light_size, nullptr, volume_light_cs_.ReleaseAndGetAddressOf());
        D3D11_TEXTURE3D_DESC td{};
        td.Width = td.Height = td.Depth = static_cast<UINT>(kVolumeNoiseTexels);
        td.MipLevels = 1;
        td.Format = DXGI_FORMAT_R16G16_SNORM;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{};
        data.pSysMem = b->pattern.data();
        data.SysMemPitch = td.Width * 4;
        data.SysMemSlicePitch = data.SysMemPitch * td.Height;
        ComPtr<ID3D11Texture3D> tex;
        if (SUCCEEDED(hr)) hr = device_->CreateTexture3D(&td, &data, &tex);
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(tex.Get(), nullptr, volume_pattern_srv_.ReleaseAndGetAddressOf());
        const auto [cs, cs_size] = code(b->cs);
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(cs, cs_size, nullptr, &volume_cs_);
    }
    volume_cells_.resize(params.volumes.size());
    for (std::size_t i = 0; i < params.volumes.size() && SUCCEEDED(hr); ++i) {
        VolumeCells& v = volume_cells_[i];
        const VolumeGrid grid = volume_grid(params.volume_quality, params.volumes[i].params);
        const auto make = [&](const std::array<int, 3>& size, DXGI_FORMAT format, ComPtr<ID3D11ShaderResourceView>& srv, ComPtr<ID3D11UnorderedAccessView>& uav) {
            srv.Reset();
            uav.Reset();
            D3D11_TEXTURE3D_DESC td{};
            td.Width = static_cast<UINT>(size[0]);
            td.Height = static_cast<UINT>(size[1]);
            td.Depth = static_cast<UINT>(size[2]);
            td.MipLevels = 1;
            td.Format = format;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            ComPtr<ID3D11Texture3D> tex;
            hr = device_->CreateTexture3D(&td, nullptr, &tex);
            if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(tex.Get(), nullptr, &srv);
            if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(tex.Get(), nullptr, &uav);
            report.resources_recreated = true;
        };
        if (!v.value_uav || v.grid.cells != grid.cells) {
            v.ready = false;
            make(grid.cells, DXGI_FORMAT_R16_FLOAT, v.value, v.value_uav);
        }
        if (SUCCEEDED(hr) && (!v.lit_uav || v.grid.lit != grid.lit)) make(grid.lit, kColorFormat, v.lit, v.lit_uav);
        if (v.grid.split != grid.split) v.ready = false;
        v.grid = grid;
    }
    if (FAILED(hr)) {
        report.volume_error = hr_text(L"煙・雲の準備に失敗", hr);
        release_volumes();
        return false;
    }
    return true;
}

void Renderer::release_volumes() {
    volume_cells_.clear();
    volumes_ready_ = false;
}

bool Renderer::put_volume(ID3D11DeviceContext* ctx, const FrameParams& params, std::size_t index) {
    const SceneVolume& v = params.volumes[index];
    const VolumeParams& p = v.params;
    const VolumeGrid& grid = volume_cells_[index].grid;
    ViewRays rays;
    if (!view_rays(params.view_proj, 0.0f, EnvAdjust{}, rays)) return false;
    Bounds bounds{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    float nearest = std::numeric_limits<float>::infinity(), farthest = 0.0f;
    for (int i = 0; i < 8; ++i) {
        const Vec4 w = v.world * Vec4{(i & 1) ? p.half.x : -p.half.x, (i & 2) ? p.half.y : -p.half.y, (i & 4) ? p.half.z : -p.half.z, 1.0f};
        bounds.min = {std::min(bounds.min.x, w.x), std::min(bounds.min.y, w.y), std::min(bounds.min.z, w.z)};
        bounds.max = {std::max(bounds.max.x, w.x), std::max(bounds.max.y, w.y), std::max(bounds.max.z, w.z)};
        const float depth = (params.view_proj * w).w;
        nearest = std::min(nearest, depth);
        farthest = std::max(farthest, depth);
    }
    if (!(farthest > 0.0f)) return false;  // 視点の後ろ
    const ScreenRect r = item_rect(params, bounds, 0.0f);
    VolumeConstants c{};
    c.rect[0] = std::max(r.lo.x, -1.0f);
    c.rect[1] = std::max(r.lo.y, -1.0f);
    c.rect[2] = std::min(r.hi.x, 1.0f);
    c.rect[3] = std::min(r.hi.y, 1.0f);
    if (!(c.rect[0] < c.rect[2]) || !(c.rect[1] < c.rect[3])) return false;  // 画面の外
    Vec3 eye = params.eye, center = rays.center;
    if (lens_) {
        // レンズの位置をずらした絵 (scene.hlsl の vsmain と同じずれ)。ずれ × 奥行き が奥行きの 1 次式なので、視点と画素の向きをずらせばよい
        const DofLensSlab s = dof_lens_chord(lens_->slabs, std::max(nearest, params.proj_near), farthest);
        eye = eye - (rays.right * lens_->at.x - rays.down * lens_->at.y) * s.slope;
        center = center - rays.right * (s.offset * lens_->at.x + lens_->jitter.x) + rays.down * (s.offset * lens_->at.y + lens_->jitter.y);
    }
    const auto put = [](float (&out)[3], Vec3 value) {
        out[0] = value.x;
        out[1] = value.y;
        out[2] = value.z;
    };
    copy_matrix(c.to_local, v.local);
    copy_matrix(c.to_world, v.world);
    put(c.eye, eye);
    c.density = p.density;
    put(c.center, center);
    c.edge = std::clamp(p.edge, 1e-3f, 1.0f);
    put(c.right, rays.right);
    c.noise = p.noise;
    put(c.down, rays.down);
    c.noise_scale = 1.0f / std::max(p.noise_size, 1e-3f);
    put(c.half, p.half);
    c.puff = p.puff;
    put(c.offset, p.noise_offset);
    c.cos = std::cos(p.noise_phase);
    c.sin = std::sin(p.noise_phase);
    put(c.color, v.color);
    put(c.ambient, v.ambient);
    c.light = v.light;
    put(c.glow, v.glow);
    c.side = v.anisotropy;
    for (std::size_t i = 0; i < 3; ++i) {
        c.cells[i] = static_cast<std::uint32_t>(grid.cells[i]);
        c.lit_cells[i] = static_cast<std::uint32_t>(grid.lit[i]);
    }
    c.shadow = v.shadow;
    c.shape = static_cast<std::uint32_t>(p.shape);
    c.octaves = p.noise > 0.0f ? static_cast<std::uint32_t>(std::clamp(p.detail, 1, kVolumeMaxDetail)) : 0u;
    c.split = std::min(static_cast<std::uint32_t>(grid.split), c.octaves);
    c.steps = static_cast<std::uint32_t>(grid.steps);
    c.shadow_steps = static_cast<std::uint32_t>(grid.shadow_steps);
    // 深度 = z の行 ÷ w の行。向きの成分は平行なので、比 a と、残りの定数 b で表せる
    const auto& m = params.view_proj.m;
    const Vec3 z{m[2][0], m[2][1], m[2][2]}, w{m[3][0], m[3][1], m[3][2]};
    c.depth_a = dot(z, w) / std::max(dot(w, w), 1e-20f);
    c.depth_b = m[2][3] - c.depth_a * m[3][3];
    c.samples = ray_ ? 0u : static_cast<std::uint32_t>(msaa_);
    c.exposure = params.exposure;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(volume_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(volume_cb_.Get(), 0);
    return true;
}

void Renderer::build_volumes(ID3D11DeviceContext* ctx, const FrameParams& params, bool shadows, RenderReport& report) {
    if (!bind_air_lights(ctx, params, shadows)) return;
    ID3D11Buffer* cb = volume_cb_.Get();
    ctx->CSSetConstantBuffers(kVolumeCb, 1, &cb);
    ID3D11SamplerState* samplers[2] = {linear_wrap_.Get(), linear_clamp_.Get()};
    ctx->CSSetSamplers(kVolumeSampler, 2, samplers);
    for (std::size_t i = 0; i < params.volumes.size(); ++i) {
        if (!put_volume(ctx, params, i)) continue;  // 写らない
        VolumeCells& v = volume_cells_[i];
        const auto run = [&](ID3D11ComputeShader* cs, UINT slot, ID3D11UnorderedAccessView* uav, const std::array<int, 3>& size) {
            ctx->CSSetUnorderedAccessViews(slot, 1, &uav, nullptr);
            ctx->CSSetShader(cs, nullptr, 0);
            const auto groups = [&](std::size_t axis) { return static_cast<UINT>(size[axis] + 3) / 4; };
            ctx->Dispatch(groups(0), groups(1), groups(2));
            uav = nullptr;
            ctx->CSSetUnorderedAccessViews(slot, 1, &uav, nullptr);
        };
        ID3D11ShaderResourceView* srvs[3] = {nullptr, nullptr, volume_pattern_srv_.Get()};
        ctx->CSSetShaderResources(kVolumeSrvFirst, 3, srvs);
        if (!v.ready || !same_volume_value(v.built, params.volumes[i].params)) {
            run(volume_cs_.Get(), kVolumeUav, v.value_uav.Get(), v.grid.cells);
            v.built = params.volumes[i].params;
            v.ready = true;
            ++report.volumes_built;
        }
        srvs[0] = v.value.Get();
        ctx->CSSetShaderResources(kVolumeSrvFirst, 3, srvs);
        run(volume_light_cs_.Get(), kVolumeUav + 1, v.lit_uav.Get(), v.grid.lit);
    }
    ID3D11ShaderResourceView* none[3] = {};
    ctx->CSSetShaderResources(kVolumeSrvFirst, 3, none);
    unbind_air_lights(ctx);
    volumes_ready_ = true;
    report.volumes = static_cast<int>(params.volumes.size());
}

bool Renderer::draws_air(const AirPass& air) const { return air.volume >= 0 ? volumes_ready_ : motes_ready_ && !motes_late_; }

void Renderer::draw_air(ID3D11DeviceContext* ctx, const FrameParams& params, const AirPass& air) {
    if (air.volume >= 0) draw_volume(ctx, params, static_cast<std::size_t>(air.volume), false);
    else draw_motes(ctx, params, air.first, air.count, nullptr, 1.0f);
}

void Renderer::draw_volume(ID3D11DeviceContext* ctx, const FrameParams& params, std::size_t index, bool depth) {
    if (!put_volume(ctx, params, index)) return;
    begin_glow_passes(ctx);
    ctx->RSSetState(rs_nocull_.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    if (depth) {
        ctx->OMSetRenderTargets(0, nullptr, dsv_.Get());
        ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
    } else {
        // 深度はシェーダが読んで、後ろの物の手前までを足す
        ID3D11RenderTargetView* rtv = msaa_ > 1 ? color_ms_rtv_.Get() : resolved_rtv_.Get();
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->OMSetBlendState(blend_premultiplied_.Get(), nullptr, 0xffffffff);
    }
    const VolumeCells& v = volume_cells_[index];
    ID3D11Buffer* cb = volume_cb_.Get();
    ctx->VSSetConstantBuffers(kVolumeCb, 1, &cb);
    ctx->PSSetConstantBuffers(kVolumeCb, 1, &cb);
    ID3D11SamplerState* samplers[2] = {linear_wrap_.Get(), linear_clamp_.Get()};
    ctx->PSSetSamplers(kVolumeSampler, 2, samplers);
    ID3D11ShaderResourceView* srvs[kVolumeSrvs] = {v.value.Get(), v.lit.Get(), volume_pattern_srv_.Get()};
    if (!depth) {
        if (ray_) {
            srvs[5] = ray_targets_[0].srv.Get();
            srvs[6] = ray_targets_[1].srv.Get();
        } else {
            srvs[msaa_ > 1 ? 4 : 3] = depth_srv_.Get();
        }
    }
    ctx->PSSetShaderResources(kVolumeSrvFirst, kVolumeSrvs, srvs);
    bind_fog(ctx);
    ctx->VSSetShader(volume_vs_.Get(), nullptr, 0);
    ctx->PSSetShader(depth ? volume_depth_ps_.Get() : volume_ps_.Get(), nullptr, 0);
    ctx->Draw(4, 0);
    unbind_fog(ctx);
    ID3D11ShaderResourceView* none[kVolumeSrvs] = {};
    ctx->PSSetShaderResources(kVolumeSrvFirst, kVolumeSrvs, none);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(ds_off_.Get(), 0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (depth) ctx->OMSetRenderTargets(0, nullptr, nullptr);
}

// ---- 空気中の浮遊物 (M2-56。docs/m2-volume.md) ----

bool Renderer::draws_motes(const FrameParams& params) { return !params.motes.empty() && !params.mote_looks.empty() && params.view_mode == 0; }

bool Renderer::ensure_motes(const FrameParams& params, RenderReport& report) {
    HRESULT hr = S_OK;
    if (!motes_cs_) {
        if (device_->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) {
            report.motes_error = L"Direct3D 11 に対応した GPU が要ります";
            return false;
        }
        if (!params.wait_crystal && !motes_shaders_ready()) {
            report.motes_pending = true;
            return false;
        }
        const std::shared_ptr<const MotesBlobs> b = motes_blobs_future().get();
        if (!b->error.empty()) {
            report.motes_error = b->error;
            return false;
        }
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cb.ByteWidth = sizeof(MotesConstants);
        hr = device_->CreateBuffer(&cb, nullptr, motes_cb_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = device_->CreateVertexShader(b->vs->GetBufferPointer(), b->vs->GetBufferSize(), nullptr, motes_vs_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(b->ps->GetBufferPointer(), b->ps->GetBufferSize(), nullptr, motes_ps_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(b->alpha_ps->GetBufferPointer(), b->alpha_ps->GetBufferSize(), nullptr, motes_alpha_ps_.ReleaseAndGetAddressOf());
        // 色だけ・不透明度だけ・不透明度だけ (大きいほうを残す)
        D3D11_BLEND_DESC bd{};
        D3D11_RENDER_TARGET_BLEND_DESC& rt = bd.RenderTarget[0];
        rt.BlendEnable = TRUE;
        rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;
        rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
        if (SUCCEEDED(hr)) hr = device_->CreateBlendState(&bd, blend_motes_[0].ReleaseAndGetAddressOf());
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALPHA;
        if (SUCCEEDED(hr)) hr = device_->CreateBlendState(&bd, blend_motes_[1].ReleaseAndGetAddressOf());
        rt.BlendOpAlpha = D3D11_BLEND_OP_MAX;
        if (SUCCEEDED(hr)) hr = device_->CreateBlendState(&bd, blend_motes_[2].ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->cs->GetBufferPointer(), b->cs->GetBufferSize(), nullptr, &motes_cs_);
    }
    // 粒の数は毎フレーム少し変わるので、余裕を持たせて作り直しを減らす
    const auto room = [](std::size_t want) { return std::bit_ceil(std::max<std::size_t>(want, 1024)); };
    const auto upload_buffer = [&](std::size_t count, UINT stride, ComPtr<ID3D11Buffer>& buffer, ComPtr<ID3D11ShaderResourceView>& srv) {
        buffer.Reset();
        srv.Reset();
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = static_cast<UINT>(count) * stride;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = stride;
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&bd, nullptr, &buffer);
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(buffer.Get(), nullptr, &srv);
        report.resources_recreated = true;
    };
    if (SUCCEEDED(hr) && motes_room_ < params.motes.size()) {
        const std::size_t count = room(params.motes.size());
        upload_buffer(count, sizeof(MoteDot), motes_dots_, motes_dots_srv_);
        motes_lit_srv_.Reset();
        motes_lit_uav_.Reset();
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = static_cast<UINT>(count) * 8;
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        ComPtr<ID3D11Buffer> lit;
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&bd, nullptr, &lit);
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = kColorFormat;
        sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        sv.Buffer.NumElements = static_cast<UINT>(count);
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(lit.Get(), &sv, &motes_lit_srv_);
        D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};
        uv.Format = kColorFormat;
        uv.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        uv.Buffer.NumElements = static_cast<UINT>(count);
        if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(lit.Get(), &uv, &motes_lit_uav_);
        motes_room_ = SUCCEEDED(hr) ? count : 0;
    }
    if (SUCCEEDED(hr) && motes_looks_room_ < params.mote_looks.size()) {
        const std::size_t count = std::bit_ceil(std::max<std::size_t>(params.mote_looks.size(), 8));
        upload_buffer(count, sizeof(MoteLook), motes_looks_, motes_looks_srv_);
        motes_looks_room_ = SUCCEEDED(hr) ? count : 0;
    }
    if (FAILED(hr)) {
        report.motes_error = hr_text(L"浮遊物の準備に失敗", hr);
        release_motes();
        return false;
    }
    return true;
}

void Renderer::release_motes() {
    motes_dots_.Reset();
    motes_dots_srv_.Reset();
    motes_lit_srv_.Reset();
    motes_lit_uav_.Reset();
    motes_room_ = 0;
    motes_ready_ = false;
}

void Renderer::build_motes(ID3D11DeviceContext* ctx, const FrameParams& params, bool shadows, RenderReport& report) {
    if (!bind_air_lights(ctx, params, shadows)) return;
    MotesConstants c{};
    c.eye[0] = params.eye.x;
    c.eye[1] = params.eye.y;
    c.eye[2] = params.eye.z;
    c.exposure = params.exposure;
    c.count = static_cast<std::uint32_t>(params.motes.size());
    const auto fill = [&](ID3D11Buffer* buffer, const void* data, std::size_t bytes) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
        std::memcpy(mapped.pData, data, bytes);
        ctx->Unmap(buffer, 0);
        return true;
    };
    if (fill(motes_cb_.Get(), &c, sizeof(c)) && fill(motes_dots_.Get(), params.motes.data(), params.motes.size() * sizeof(MoteDot)) &&
        fill(motes_looks_.Get(), params.mote_looks.data(), params.mote_looks.size() * sizeof(MoteLook))) {
        bind_fog(ctx, true);
        ID3D11Buffer* cb = motes_cb_.Get();
        ctx->CSSetConstantBuffers(kMotesCb, 1, &cb);
        ID3D11ShaderResourceView* srvs[3] = {motes_dots_srv_.Get(), nullptr, motes_looks_srv_.Get()};
        ctx->CSSetShaderResources(kMotesSrvFirst, 3, srvs);
        ID3D11UnorderedAccessView* uav = motes_lit_uav_.Get();
        ctx->CSSetUnorderedAccessViews(kMotesUav, 1, &uav, nullptr);
        ctx->CSSetShader(motes_cs_.Get(), nullptr, 0);
        ctx->Dispatch((c.count + 63) / 64, 1, 1);
        uav = nullptr;
        ctx->CSSetUnorderedAccessViews(kMotesUav, 1, &uav, nullptr);
        srvs[0] = srvs[2] = nullptr;
        ctx->CSSetShaderResources(kMotesSrvFirst, 3, srvs);
        unbind_fog(ctx, true);
        motes_ready_ = true;
        report.motes = static_cast<int>(c.count);
    }
    unbind_air_lights(ctx);
}

void Renderer::draw_motes(ID3D11DeviceContext* ctx, const FrameParams& params, std::uint32_t first, std::uint32_t count, const DofLensView* view,
                          float max_alpha) {
    const auto& m = params.view_proj.m;
    const Vec3 across{m[0][0], m[0][1], m[0][2]}, down{m[1][0], m[1][1], m[1][2]}, z{m[2][0], m[2][1], m[2][2]}, w{m[3][0], m[3][1], m[3][2]};
    MotesConstants c{};
    copy_matrix(c.view_proj, params.view_proj);
    c.wide[0] = length(across);
    c.wide[1] = length(down);
    c.px[0] = 2.0f * static_cast<float>(ssaa_) / static_cast<float>(width_);
    c.px[1] = 2.0f * static_cast<float>(ssaa_) / static_cast<float>(height_);
    if (lens_) {
        c.lens_at[0] = lens_->at.x;
        c.lens_at[1] = lens_->at.y;
        c.jitter[0] = lens_->jitter.x;
        c.jitter[1] = lens_->jitter.y;
    }
    c.blur = view ? view->size : 1.0f;
    c.scale = static_cast<float>(ssaa_);
    // 深度 → 奥行き (put_volume と同じ)
    c.depth_a = dot(z, w) / std::max(dot(w, w), 1e-20f);
    c.depth_b = m[2][3] - c.depth_a * m[3][3];
    // ぼけの形。高品質の 1 回分は、レンズの区切りの形 (縁の明るさは、足すときの重みに入っている)
    c.edges = view ? dof_edges(*view) : dof_edges(params.dof.shape);
    c.area = dof_edges_radius(c.edges);
    c.rim = view ? 0.0f : std::clamp(params.dof.shape.rim, -1.0f, 1.0f);
    c.samples = static_cast<std::uint32_t>(msaa_);
    c.first = first;
    c.count = count;
    c.max_alpha = max_alpha;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(motes_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(motes_cb_.Get(), 0);

    begin_glow_passes(ctx);
    ctx->RSSetState(rs_nocull_.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    // 深度はシェーダが読んで、物に近い所をなめらかに消す。ぼかした後の絵は MSAA でない
    ID3D11RenderTargetView* rtv = msaa_ > 1 && !motes_late_ ? color_ms_rtv_.Get() : resolved_rtv_.Get();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ID3D11Buffer* cb = motes_cb_.Get();
    ctx->VSSetConstantBuffers(kMotesCb, 1, &cb);
    ctx->PSSetConstantBuffers(kMotesCb, 1, &cb);
    ID3D11ShaderResourceView* from[kMotesVsSrvs] = {motes_dots_srv_.Get(), motes_lit_srv_.Get()};
    ctx->VSSetShaderResources(kMotesSrvFirst, kMotesVsSrvs, from);
    ID3D11ShaderResourceView* depth[2] = {msaa_ > 1 ? nullptr : depth_srv_.Get(), msaa_ > 1 ? depth_srv_.Get() : nullptr};
    ctx->PSSetShaderResources(kMotesSrvFirst + 3, 2, depth);
    ctx->VSSetShader(motes_vs_.Get(), nullptr, 0);
    // 色と不透明度は互いに影響しないので、全部の粒を 2 回描いても、1 粒ずつ重ねたのと同じになる
    ctx->OMSetBlendState(blend_motes_[0].Get(), nullptr, 0xffffffff);
    ctx->PSSetShader(motes_ps_.Get(), nullptr, 0);
    ctx->Draw(count * 6, 0);
    ctx->OMSetBlendState(blend_motes_[max_alpha > 1.0f ? 2 : 1].Get(), nullptr, 0xffffffff);
    ctx->PSSetShader(motes_alpha_ps_.Get(), nullptr, 0);
    ctx->Draw(count * 6, 0);
    from[0] = from[1] = depth[0] = depth[1] = nullptr;
    ctx->VSSetShaderResources(kMotesSrvFirst, kMotesVsSrvs, from);
    ctx->PSSetShaderResources(kMotesSrvFirst + 3, 2, depth);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
}

}  // namespace text3d::win
