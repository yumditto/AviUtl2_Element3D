// 描画 (Renderer) の後処理: 全画面の描き方・ブルーム・すき間の陰り (AO)・グリント (docs/code-map.md)
#include "renderer_internal.hpp"

#include <algorithm>
#include <cstring>

#include "text3d/ambient_occlusion.hpp"
#include "text3d/bloom.hpp"

namespace text3d::win {

bool Renderer::ensure_bloom(int levels, RenderReport& report) {
    const auto matches = [&](const std::vector<BloomLevel>& v, int count) {
        if (static_cast<int>(v.size()) != count) return false;
        for (int i = 0; i < count; ++i) {
            if (v[static_cast<size_t>(i)].width != static_cast<UINT>(bloom_level_size(static_cast<int>(width_), i)) ||
                v[static_cast<size_t>(i)].height != static_cast<UINT>(bloom_level_size(static_cast<int>(height_), i)))
                return false;
        }
        return true;
    };
    if (matches(bloom_down_, levels) && matches(bloom_up_, levels - 1)) return true;
    bloom_down_.clear();
    bloom_up_.clear();
    const auto make = [&](std::vector<BloomLevel>& v, int count) {
        for (int i = 0; i < count; ++i) {
            BloomLevel lv;
            const HRESULT hr = create_level(static_cast<UINT>(bloom_level_size(static_cast<int>(width_), i)),
                                            static_cast<UINT>(bloom_level_size(static_cast<int>(height_), i)), kColorFormat, lv);
            if (FAILED(hr)) {
                report.error = hr_text(L"ブルーム用テクスチャの作成に失敗", hr);
                return false;
            }
            v.push_back(std::move(lv));
        }
        return true;
    };
    if (!make(bloom_down_, levels) || !make(bloom_up_, levels - 1)) {
        bloom_down_.clear();
        bloom_up_.clear();
        return false;
    }
    report.resources_recreated = true;
    return true;
}

// ブルーム (core の compute_bloom と同じ手順)。にじみ (1/2 の大きさ) の SRV を返す。失敗・なしなら null
static_assert(sizeof(Renderer::GlowConstants) == 64, "bloom.hlsl の cbuffer Bloom と合わせる");

void Renderer::begin_glow_passes(ID3D11DeviceContext* ctx) {
    ctx->OMSetDepthStencilState(ds_off_.Get(), 0);
    ctx->RSSetState(rs_post_.Get());
    ctx->IASetInputLayout(nullptr);
    ID3D11Buffer* no_vb = nullptr;
    const UINT zero = 0;
    ctx->IASetVertexBuffers(0, 1, &no_vb, &zero, &zero);
    ctx->VSSetShader(bloom_vs_.Get(), nullptr, 0);
    ID3D11Buffer* cb = bloom_cb_.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ID3D11SamplerState* smp[2] = {linear_clamp_.Get(), border_zero_.Get()};
    ctx->PSSetSamplers(0, 2, smp);
}

// 1 パス: t0 (と t1) を読んで dst へ書く。blend が null なら上書き
void Renderer::glow_pass(ID3D11DeviceContext* ctx, ID3D11PixelShader* ps, ID3D11ShaderResourceView* t0,
                         ID3D11ShaderResourceView* t1, UINT src_w, UINT src_h, const BloomLevel& dst, GlowConstants c,
                         ID3D11BlendState* blend) {
    ID3D11ShaderResourceView* none[2] = {nullptr, nullptr};
    ctx->PSSetShaderResources(0, 2, none);  // 前のパスの出力を読み取りから外してから書き込み先にする
    ID3D11RenderTargetView* rtv = dst.rtv.Get();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ctx->OMSetBlendState(blend, nullptr, 0xffffffff);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(dst.width), static_cast<float>(dst.height), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    c.src_size[0] = static_cast<float>(src_w);
    c.src_size[1] = static_cast<float>(src_h);
    c.dst_size[0] = static_cast<float>(dst.width);
    c.dst_size[1] = static_cast<float>(dst.height);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(ctx->Map(bloom_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, &c, sizeof(c));
        ctx->Unmap(bloom_cb_.Get(), 0);
    }
    ID3D11ShaderResourceView* srvs[2] = {t0, t1};
    ctx->PSSetShaderResources(0, 2, srvs);
    ctx->PSSetShader(ps, nullptr, 0);
    ctx->Draw(3, 0);
}

void Renderer::end_glow_passes(ID3D11DeviceContext* ctx) {
    ID3D11ShaderResourceView* none[2] = {nullptr, nullptr};
    ctx->PSSetShaderResources(0, 2, none);
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
}

// ブルーム (core の compute_bloom と同じ手順)。にじみ (1/2 の大きさ) の SRV を返す。失敗・なしなら null
ID3D11ShaderResourceView* Renderer::run_bloom(ID3D11DeviceContext* ctx, const FrameParams& params, RenderReport& report) {
    if (!(params.bloom.intensity > 0.0f)) return nullptr;
    const int levels = bloom_level_count(static_cast<int>(width_), static_cast<int>(height_), params.bloom.max_levels);
    if (!ensure_bloom(levels, report)) return nullptr;
    begin_glow_passes(ctx);
    GlowConstants c{};
    c.threshold = params.bloom.threshold;
    c.knee = params.bloom.knee;
    c.scatter = std::clamp(params.bloom.scatter, 0.0f, 1.0f);

    glow_pass(ctx, bloom_prefilter_ps_.Get(), resolved_srv_.Get(), nullptr, width_, height_, bloom_down_[0], c, nullptr);
    for (int i = 1; i < levels; ++i) {
        const BloomLevel& prev = bloom_down_[static_cast<size_t>(i - 1)];
        glow_pass(ctx, bloom_down_ps_.Get(), prev.srv.Get(), nullptr, prev.width, prev.height,
                  bloom_down_[static_cast<size_t>(i)], c, nullptr);
    }
    // 拡大: up[i] = lerp(down[i], 拡大 (up[i+1]), scatter)。一番小さい段は down をそのまま使う
    const BloomLevel* lower = &bloom_down_[static_cast<size_t>(levels - 1)];
    for (int i = levels - 2; i >= 0; --i) {
        const BloomLevel& dst = bloom_up_[static_cast<size_t>(i)];
        glow_pass(ctx, bloom_up_ps_.Get(), lower->srv.Get(), bloom_down_[static_cast<size_t>(i)].srv.Get(), lower->width,
                  lower->height, dst, c, nullptr);
        lower = &dst;
    }
    end_glow_passes(ctx);
    return lower->srv.Get();
}

static_assert(sizeof(Renderer::AoConstants) == 32, "ao.hlsl の cbuffer Ao と合わせる");

HRESULT Renderer::create_level(UINT w, UINT h, DXGI_FORMAT format, BloomLevel& lv, UINT mips, UINT bind) {
    lv = BloomLevel{};
    lv.width = w;
    lv.height = h;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = mips;
    td.ArraySize = 1;
    td.Format = format;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | bind;
    td.MiscFlags = mips > 1 ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
    HRESULT hr = device_->CreateTexture2D(&td, nullptr, &lv.tex);
    if (SUCCEEDED(hr)) hr = device_->CreateRenderTargetView(lv.tex.Get(), nullptr, &lv.rtv);
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(lv.tex.Get(), nullptr, &lv.srv);
    return hr;
}

bool Renderer::ensure_ao(RenderReport& report) {
    if (ao_.size() == 2 && ao_[0].width == width_ && ao_[0].height == height_) return true;
    ao_.clear();
    for (int i = 0; i < 2; ++i) {
        BloomLevel lv;
        const HRESULT hr = create_level(width_, height_, kColorFormat, lv);
        if (FAILED(hr)) {
            report.error = hr_text(L"AO 用テクスチャの作成に失敗", hr);
            ao_.clear();
            return false;
        }
        ao_.push_back(std::move(lv));
    }
    report.resources_recreated = true;
    return true;
}

// すき間の陰り (core の compute_ao_raw → blur_ao → ao_factor と同じ)。target の色に掛ける
void Renderer::run_ao(ID3D11DeviceContext* ctx, const FrameParams& params, ID3D11RenderTargetView* target, RenderReport& report) {
    const AoParams& ap = params.ao;
    if (!(ap.strength > 0.0f) || !(ap.radius > 0.0f) || !(params.proj_focal_px > 0.0f) || !depth_srv_) return;
    if (!ensure_ao(report)) return;
    const int ms = msaa_ > 1 ? 1 : 0;
    AoConstants c{};
    c.size[0] = static_cast<float>(width_);
    c.size[1] = static_cast<float>(height_);
    c.focal = params.proj_focal_px;
    c.near_z = params.proj_near;
    c.far_z = params.proj_far;
    c.radius = ap.radius;
    c.bias = ao_bias(ap);
    c.strength = std::clamp(ap.strength, 0.0f, 1.0f);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(ao_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(ao_cb_.Get(), 0);

    begin_glow_passes(ctx);  // 全画面三角形の状態 (頂点シェーダは同じ全画面三角形)
    ID3D11Buffer* cb = ao_cb_.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    auto pass = [&](ID3D11PixelShader* ps, ID3D11ShaderResourceView* t1, ID3D11RenderTargetView* rtv, ID3D11BlendState* blend) {
        ID3D11ShaderResourceView* none[2] = {nullptr, nullptr};
        ctx->PSSetShaderResources(0, 2, none);
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->OMSetBlendState(blend, nullptr, 0xffffffff);
        ID3D11ShaderResourceView* srvs[2] = {depth_srv_.Get(), t1};
        ctx->PSSetShaderResources(0, 2, srvs);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->Draw(3, 0);
    };
    pass(ao_ps_[ms].Get(), nullptr, ao_[0].rtv.Get(), nullptr);
    pass(ao_blur_ps_[ms].Get(), ao_[0].srv.Get(), ao_[1].rtv.Get(), nullptr);
    if (fog_ready_) {  // 霧 (M2-54) が足した光は暗くしない
        bind_fog(ctx);
        pass(fog_ao_ps_[ms].Get(), ao_[1].srv.Get(), target, blend_fog_ao_.Get());
        unbind_fog(ctx);
    } else {
        pass(ao_apply_ps_.Get(), ao_[1].srv.Get(), target, blend_multiply_.Get());
    }
    end_glow_passes(ctx);
}

bool Renderer::ensure_glint(RenderReport& report) {
    const UINT w = static_cast<UINT>(bloom_level_size(static_cast<int>(width_), 0));
    const UINT h = static_cast<UINT>(bloom_level_size(static_cast<int>(height_), 0));
    if (glint_.size() == kGlintTextures && glint_[0].width == w && glint_[0].height == h) return true;
    glint_.clear();
    for (size_t i = 0; i < kGlintTextures; ++i) {
        BloomLevel lv;
        const HRESULT hr = create_level(w, h, kColorFormat, lv);
        if (FAILED(hr)) {
            report.error = hr_text(L"グリント用テクスチャの作成に失敗", hr);
            glint_.clear();
            return false;
        }
        glint_.push_back(std::move(lv));
    }
    report.resources_recreated = true;
    return true;
}

// グリント (core の compute_glint と同じ手順)。筋 (1/2 の大きさ) の SRV を返す。失敗・なしなら null
ID3D11ShaderResourceView* Renderer::run_glint(ID3D11DeviceContext* ctx, const FrameParams& params, RenderReport& report) {
    const GlintParams& gp = params.glint;
    if (!(gp.intensity > 0.0f)) return nullptr;
    if (!ensure_glint(report)) return nullptr;
    BloomLevel& bright = glint_[0];
    BloomLevel& rowmax = glint_[1];
    BloomLevel& source = glint_[2];
    BloomLevel& ping = glint_[3];
    BloomLevel& pong = glint_[4];
    BloomLevel& accum = glint_[5];
    const float a = glint_attenuation(gp, static_cast<int>(bright.height));
    const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    ctx->ClearRenderTargetView(accum.rtv.Get(), clear);
    if (a <= 0.0f) return accum.srv.Get();

    begin_glow_passes(ctx);
    GlowConstants c{};
    c.threshold = gp.threshold;
    c.knee = gp.knee;
    c.glint_radius = glint_spacing_radius(gp, static_cast<int>(bright.height));
    // 1. 明るい所を抜き出し、2. まわりで一番明るい点だけ残す
    glow_pass(ctx, glint_bright_ps_.Get(), resolved_srv_.Get(), nullptr, width_, height_, bright, c, nullptr);
    const BloomLevel* src = &bright;
    if (c.glint_radius > 0) {
        glow_pass(ctx, glint_rowmax_ps_.Get(), bright.srv.Get(), nullptr, bright.width, bright.height, rowmax, c, nullptr);
        glow_pass(ctx, glint_select_ps_.Get(), rowmax.srv.Get(), bright.srv.Get(), bright.width, bright.height, source, c,
                  nullptr);
        src = &source;
    }
    // 3. 向きごとに筋を伸ばして accum に足す
    const int rays = std::clamp(gp.rays, 1, kMaxGlintRays);
    for (int k = 0; k < rays; ++k) {
        const Vec2f d = glint_ray_direction(gp, k);
        c.streak_dir[0] = d.x;
        c.streak_dir[1] = d.y;
        c.streak_atten = a;
        const BloomLevel* in = src;
        int step = 1;
        for (int p = 0; p < kGlintPasses; ++p) {
            const bool last = p == kGlintPasses - 1;
            c.streak_step = static_cast<float>(step);
            c.streak_gain = last ? (1.0f - a) : 1.0f;
            const BloomLevel& out = last ? accum : (in == &ping ? pong : ping);
            glow_pass(ctx, glint_streak_ps_.Get(), in->srv.Get(), nullptr, in->width, in->height, out, c,
                      last ? blend_additive_.Get() : nullptr);
            in = &out;
            step *= 4;
        }
    }
    end_glow_passes(ctx);
    return accum.srv.Get();
}

}  // namespace text3d::win
