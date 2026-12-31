// 描画 (Renderer) の映り込み: 見えている面から光線を出して、映った物の色を書く (docs/code-map.md)
#include "renderer_internal.hpp"

#include <algorithm>
#include <cstring>

#include "renderer_shaders.hpp"
#include "text3d/crystal_light.hpp"
#include "text3d/reflection.hpp"

namespace text3d::win {

namespace {

// reflect.hlsl の cbuffer Reflect (b7。M2-39)
struct ReflectConstants {
    std::uint32_t origin[2];
    std::uint32_t end[2];
    float copy_size[2];
    float copy_pixel;
    std::uint32_t copy_samples;
    float near_z;
    float far_z;
    float pixel;
    float least;
    std::uint32_t samples;
    std::uint32_t enough;
    std::uint32_t rays;
    std::uint32_t first;
    std::uint32_t lens;
    std::uint32_t rough;
    std::uint32_t stride;
    std::uint32_t pad;
};
static_assert(sizeof(ReflectConstants) == 80);

}  // namespace

// ---- 映り込み (M2-39。docs/m2-reflection.md) ----

bool Renderer::ensure_reflection(const FrameParams& params, RenderReport& report) {
    HRESULT hr = S_OK;
    if (!reflect_cs_) {
        if (device_->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) {
            report.reflection_error = L"Direct3D 11 に対応した GPU が要ります";
            return false;
        }
        if (!params.wait_crystal && !reflection_shaders_ready()) {
            report.reflection_pending = true;
            return false;
        }
        const std::shared_ptr<const ReflectBlobs> b = reflect_blobs_future().get();
        if (!b->error.empty()) {
            report.reflection_error = b->error;
            return false;
        }
        hr = device_->CreatePixelShader(b->surface_ps->GetBufferPointer(), b->surface_ps->GetBufferSize(), nullptr, &reflect_surface_ps_);
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(b->draw_ps->GetBufferPointer(), b->draw_ps->GetBufferSize(), nullptr, &reflect_draw_ps_);
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->blur_cs->GetBufferPointer(), b->blur_cs->GetBufferSize(), nullptr, &reflect_blur_cs_);
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cb.ByteWidth = sizeof(ReflectConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &reflect_cb_);
        cb.ByteWidth = sizeof(SceneConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &reflect_scene_cb_);
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->trace_cs->GetBufferPointer(), b->trace_cs->GetBufferSize(), nullptr, &reflect_cs_);
    }
    const UINT w = width_ / static_cast<UINT>(ssaa_), h = height_ / static_cast<UINT>(ssaa_);
    if (SUCCEEDED(hr) && (!reflect_dsv_ || reflect_position_.width != w || reflect_position_.height != h)) {
        hr = create_level(w, h, DXGI_FORMAT_R32G32B32A32_FLOAT, reflect_position_);
        if (SUCCEEDED(hr)) hr = create_level(w, h, DXGI_FORMAT_R16G16B16A16_SNORM, reflect_normals_);
        const auto writable = [&](DXGI_FORMAT format, BloomLevel& lv, ComPtr<ID3D11UnorderedAccessView>& uav) {
            if (SUCCEEDED(hr)) hr = create_level(w, h, format, lv, 1, D3D11_BIND_UNORDERED_ACCESS);
            if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(lv.tex.Get(), nullptr, uav.ReleaseAndGetAddressOf());
        };
        writable(kColorFormat, reflect_seen_, reflect_seen_uav_);
        writable(DXGI_FORMAT_R16_FLOAT, reflect_width_, reflect_width_uav_);
        writable(kColorFormat, reflect_work_, reflect_work_uav_);
        D3D11_TEXTURE2D_DESC td{};
        td.Width = w;
        td.Height = h;
        td.MipLevels = td.ArraySize = 1;
        td.Format = kDepthFormat;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (SUCCEEDED(hr)) hr = device_->CreateTexture2D(&td, nullptr, reflect_depth_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = device_->CreateDepthStencilView(reflect_depth_.Get(), nullptr, reflect_dsv_.ReleaseAndGetAddressOf());
    }
    if (SUCCEEDED(hr)) hr = ensure_depth_copy();
    if (FAILED(hr)) {
        report.reflection_error = hr_text(L"映り込みの準備に失敗", hr);
        release_reflection();
        return false;
    }
    return true;
}

void Renderer::release_reflection() {
    reflect_surface_ps_.Reset();
    reflect_draw_ps_.Reset();
    reflect_cs_.Reset();
    reflect_blur_cs_.Reset();
    reflect_cb_.Reset();
    reflect_scene_cb_.Reset();
    reflect_position_ = reflect_normals_ = reflect_seen_ = reflect_width_ = reflect_work_ = BloomLevel{};
    reflect_seen_uav_.Reset();
    reflect_width_uav_.Reset();
    reflect_work_uav_.Reset();
    reflect_depth_.Reset();
    reflect_dsv_.Reset();
}

void Renderer::trace_reflection(ID3D11DeviceContext* ctx, const ScreenRect& rect, const FrameParams& params, RenderReport& report) {
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
    const UINT w = reflect_work_.width, h = reflect_work_.height;
    const float unknown[4] = {0.0f, 0.0f, 0.0f, -1.0f};
    ctx->ClearUnorderedAccessViewFloat(reflect_seen_uav_.Get(), unknown);
    ctx->ClearUnorderedAccessViewFloat(reflect_work_uav_.Get(), unknown);
    // 写る所 (縁の画素が隣を使えるように、少し広げる)
    const auto edge = [](float ndc, UINT size, float margin) {
        return static_cast<UINT>(std::clamp((ndc * 0.5f + 0.5f) * static_cast<float>(size) + margin, 0.0f, static_cast<float>(size)));
    };
    const UINT x0 = edge(rect.lo.x, w, -2.0f), x1 = edge(rect.hi.x, w, 3.0f), y0 = edge(-rect.hi.y, h, -2.0f), y1 = edge(-rect.lo.y, h, 3.0f);
    if (x0 < x1 && y0 < y1) {
        const ReflectionQuality q = reflection_quality(params.reflection, params.crystal_moving, lens_ != nullptr);
        const float across = length(crystal_view(params.view_proj, params.eye, {}, {}).right) * 2.0f;
        ReflectConstants c{};
        c.copy_size[0] = static_cast<float>(width_);
        c.copy_size[1] = static_cast<float>(height_);
        c.copy_pixel = across / static_cast<float>(width_);
        c.copy_samples = static_cast<std::uint32_t>(msaa_);
        c.near_z = params.proj_near;
        c.far_z = params.proj_far;
        c.pixel = across / static_cast<float>(w);
        c.least = q.least;
        c.samples = static_cast<std::uint32_t>(q.samples);
        c.enough = static_cast<std::uint32_t>(q.enough);
        c.rough = static_cast<std::uint32_t>(q.rough);
        c.rays = static_cast<std::uint32_t>(q.rays);
        c.first = lens_ ? static_cast<std::uint32_t>(lens_view_) : 0u;
        c.lens = lens_ ? 1u : 0u;

        ID3D11Buffer* cbs[2] = {reflect_scene_cb_.Get(), shadows_cb_.Get()};
        ctx->CSSetConstantBuffers(0, 2, cbs);
        ID3D11Buffer* lens_cb = lens_ ? lens_cb_.Get() : nullptr;
        ctx->CSSetConstantBuffers(kLensCb, 1, &lens_cb);
        ID3D11Buffer* cb = reflect_cb_.Get();
        ctx->CSSetConstantBuffers(kReflectCb, 1, &cb);
        ID3D11SamplerState* samplers[3] = {env_sampler_.Get(), shadow_cmp_.Get(), point_clamp_.Get()};
        ctx->CSSetSamplers(0, 3, samplers);
        ID3D11ShaderResourceView* scene[4] = {env_srv_.Get(), shadow_srv_.Get(), copy_srv_.Get(), env_mirror_srv_.Get()};
        ctx->CSSetShaderResources(0, 4, scene);
        ID3D11ShaderResourceView* profiles = params.light_profiles.empty() ? nullptr : profile_srv_.Get();
        ctx->CSSetShaderResources(kProfileSrv, 1, &profiles);
        ray_scene_.bind_compute(ctx);
        bind_effect_table(ctx);
        ID3D11ShaderResourceView* late[2 + kReflectSrvs] = {msaa_ > 1 ? nullptr : crystal_depth_srv_.Get(), msaa_ > 1 ? crystal_depth_srv_.Get() : nullptr,
                                                             reflect_position_.srv.Get(), reflect_normals_.srv.Get(), nullptr, nullptr};
        ctx->CSSetShaderResources(kReflectSrvFirst - 2, 2 + kReflectSrvs, late);
        ID3D11Buffer* caustics_cb = caustics_ready_ ? caustics_cb_.Get() : nullptr;  // 映った面にも集光模様 (M2-37)
        ctx->CSSetConstantBuffers(kCausticsCb, 1, &caustics_cb);
        ID3D11ShaderResourceView* caustics[kCausticSrvs] = {caustics_ready_ ? caustic_map_srv_.Get() : nullptr,
                                                            caustics_ready_ ? caustic_depth_srv_.Get() : nullptr};
        ctx->CSSetShaderResources(kCausticSrvFirst, kCausticSrvs, caustics);
        bind_fog(ctx, true);
        // 1 度に渡す仕事が長くなりすぎないように、横長の帯に分ける
        const auto run = [&](ID3D11ComputeShader* cs, UINT bands) {
            ctx->CSSetShader(cs, nullptr, 0);
            for (UINT i = 0; i < bands; ++i) {
                c.origin[0] = x0;
                c.origin[1] = y0 + (y1 - y0) * i / bands;
                c.end[0] = x1;
                c.end[1] = y0 + (y1 - y0) * (i + 1) / bands;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (FAILED(ctx->Map(reflect_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
                std::memcpy(mapped.pData, &c, sizeof(c));
                ctx->Unmap(reflect_cb_.Get(), 0);
                ctx->Dispatch((c.end[0] - c.origin[0] + 7) / 8, (c.end[1] - c.origin[1] + 7) / 8, 1);
                if (bands > 1) ctx->Flush();
            }
        };
        ID3D11UnorderedAccessView* out[2] = {reflect_seen_uav_.Get(), reflect_width_uav_.Get()};
        ctx->CSSetUnorderedAccessViews(0, 2, out, nullptr);
        run(reflect_cs_.Get(), static_cast<UINT>(crystal_bands(static_cast<int>(x1 - x0), static_cast<int>(y1 - y0), q.samples)));
        // 粗い面をならす (reflect_seen_ → reflect_work_ → reflect_seen_)
        out[1] = nullptr;
        for (const std::uint32_t stride : {1u, 4u}) {
            out[0] = nullptr;
            ctx->CSSetUnorderedAccessViews(0, 2, out, nullptr);
            ID3D11ShaderResourceView* found[2] = {(stride == 1 ? reflect_seen_ : reflect_work_).srv.Get(), reflect_width_.srv.Get()};
            ctx->CSSetShaderResources(kReflectSrvFirst + 2, 2, found);
            out[0] = (stride == 1 ? reflect_work_uav_ : reflect_seen_uav_).Get();
            ctx->CSSetUnorderedAccessViews(0, 2, out, nullptr);
            c.stride = stride;
            run(reflect_blur_cs_.Get(), 1);
        }
        out[0] = nullptr;
        ctx->CSSetUnorderedAccessViews(0, 2, out, nullptr);
        ID3D11ShaderResourceView* none[kComputeSrvs] = {};
        ctx->CSSetShaderResources(0, kComputeSrvs, none);
        bind_effect_table(ctx, false);
        unbind_fog(ctx, true);
        ctx->CSSetShader(nullptr, nullptr, 0);
        ++report.reflections;
    }
    ID3D11ShaderResourceView* seen[kReflectSrvs] = {reflect_position_.srv.Get(), reflect_normals_.srv.Get(), reflect_seen_.srv.Get(), nullptr};
    ctx->PSSetShaderResources(kReflectSrvFirst, kReflectSrvs, seen);
}

}  // namespace text3d::win
