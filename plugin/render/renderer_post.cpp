// 描画 (Renderer) の後処理: 全画面の描き方・ブルーム・すき間の陰り (AO)・グリント (docs/code-map.md)
#include "renderer_internal.hpp"

#include <algorithm>
#include <cstring>

#include "text3d/ambient_occlusion.hpp"
#include "text3d/bloom.hpp"

namespace text3d::win {

Renderer::InnerFrame Renderer::inner_frame(const FrameParams& params) const {
    const FrameParams::OutputFrame& f = params.frame;
    const InnerFrame whole{0, 0, width_, height_};
    if (f.width <= 0 || f.height <= 0 || f.x < 0 || f.y < 0) return whole;
    const UINT k = static_cast<UINT>(ssaa_);
    const InnerFrame in{static_cast<UINT>(f.x) * k, static_cast<UINT>(f.y) * k, static_cast<UINT>(f.width) * k, static_cast<UINT>(f.height) * k};
    return in.x + in.width <= width_ && in.y + in.height <= height_ ? in : whole;
}

bool Renderer::ensure_bloom(GlowTargets& to, UINT width, UINT height, int levels, RenderReport& report) {
    const auto matches = [&](const std::vector<BloomLevel>& v, int count) {
        if (static_cast<int>(v.size()) != count) return false;
        for (int i = 0; i < count; ++i) {
            if (v[static_cast<size_t>(i)].width != static_cast<UINT>(bloom_level_size(static_cast<int>(width), i)) ||
                v[static_cast<size_t>(i)].height != static_cast<UINT>(bloom_level_size(static_cast<int>(height), i)))
                return false;
        }
        return true;
    };
    if (matches(to.down, levels) && matches(to.up, levels - 1)) return true;
    to.down.clear();
    to.up.clear();
    const auto make = [&](std::vector<BloomLevel>& v, int count) {
        for (int i = 0; i < count; ++i) {
            BloomLevel lv;
            const HRESULT hr = create_level(static_cast<UINT>(bloom_level_size(static_cast<int>(width), i)),
                                            static_cast<UINT>(bloom_level_size(static_cast<int>(height), i)), kColorFormat, lv);
            if (FAILED(hr)) {
                report.error = hr_text(L"ブルーム用テクスチャの作成に失敗", hr);
                return false;
            }
            v.push_back(std::move(lv));
        }
        return true;
    };
    if (!make(to.down, levels) || !make(to.up, levels - 1)) {
        to.down.clear();
        to.up.clear();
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
ID3D11ShaderResourceView* Renderer::run_bloom(ID3D11DeviceContext* ctx, const FrameParams& params, const GlowSource& image,
                                              GlowTargets& to, RenderReport& report) {
    if (!(params.bloom.intensity > 0.0f)) return nullptr;
    // にじみの広さは段の数で決まるので、出力の大きさから数える
    const int levels = bloom_level_count(static_cast<int>(image.frame_width), static_cast<int>(image.frame_height), params.bloom.max_levels);
    if (!ensure_bloom(to, image.width, image.height, levels, report)) return nullptr;
    begin_glow_passes(ctx);
    GlowConstants c{};
    c.threshold = params.bloom.threshold;
    c.knee = params.bloom.knee;
    c.scatter = std::clamp(params.bloom.scatter, 0.0f, 1.0f);

    glow_pass(ctx, bloom_prefilter_ps_.Get(), image.srv, nullptr, image.width, image.height, to.down[0], c, nullptr);
    for (int i = 1; i < levels; ++i) {
        const BloomLevel& prev = to.down[static_cast<size_t>(i - 1)];
        glow_pass(ctx, bloom_down_ps_.Get(), prev.srv.Get(), nullptr, prev.width, prev.height,
                  to.down[static_cast<size_t>(i)], c, nullptr);
    }
    // 拡大: up[i] = lerp(down[i], 拡大 (up[i+1]), scatter)。一番小さい段は down をそのまま使う
    const BloomLevel* lower = &to.down[static_cast<size_t>(levels - 1)];
    for (int i = levels - 2; i >= 0; --i) {
        const BloomLevel& dst = to.up[static_cast<size_t>(i)];
        glow_pass(ctx, bloom_up_ps_.Get(), lower->srv.Get(), to.down[static_cast<size_t>(i)].srv.Get(), lower->width,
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

bool Renderer::ensure_glint(GlowTargets& to, UINT width, UINT height, RenderReport& report) {
    const UINT w = static_cast<UINT>(bloom_level_size(static_cast<int>(width), 0));
    const UINT h = static_cast<UINT>(bloom_level_size(static_cast<int>(height), 0));
    if (to.glint.size() == kGlintTextures && to.glint[0].width == w && to.glint[0].height == h) return true;
    to.glint.clear();
    for (size_t i = 0; i < kGlintTextures; ++i) {
        BloomLevel lv;
        const HRESULT hr = create_level(w, h, kColorFormat, lv);
        if (FAILED(hr)) {
            report.error = hr_text(L"グリント用テクスチャの作成に失敗", hr);
            to.glint.clear();
            return false;
        }
        to.glint.push_back(std::move(lv));
    }
    report.resources_recreated = true;
    return true;
}

// グリント (core の compute_glint と同じ手順)。筋 (1/2 の大きさ) の SRV を返す。失敗・なしなら null
ID3D11ShaderResourceView* Renderer::run_glint(ID3D11DeviceContext* ctx, const FrameParams& params, const GlowSource& image,
                                              GlowTargets& to, RenderReport& report) {
    const GlintParams& gp = params.glint;
    if (!(gp.intensity > 0.0f)) return nullptr;
    if (!ensure_glint(to, image.width, image.height, report)) return nullptr;
    // 筋の長さと間隔は、出力の高さに対する割合
    const int frame_height = bloom_level_size(static_cast<int>(image.frame_height), 0);
    BloomLevel& bright = to.glint[0];
    BloomLevel& rowmax = to.glint[1];
    BloomLevel& source = to.glint[2];
    BloomLevel& ping = to.glint[3];
    BloomLevel& pong = to.glint[4];
    BloomLevel& accum = to.glint[5];
    const float a = glint_attenuation(gp, frame_height);
    const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    ctx->ClearRenderTargetView(accum.rtv.Get(), clear);
    if (a <= 0.0f) return accum.srv.Get();

    begin_glow_passes(ctx);
    GlowConstants c{};
    c.threshold = gp.threshold;
    c.knee = gp.knee;
    c.glint_radius = glint_spacing_radius(gp, frame_height);
    // 1. 明るい所を抜き出し、2. まわりで一番明るい点だけ残す
    glow_pass(ctx, glint_bright_ps_.Get(), image.srv, nullptr, image.width, image.height, bright, c, nullptr);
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

// ---- 仕上げ ----

// area (内部の px) をトーンマップして target へ書く。bloom・glint は、area と同じ所の光 (1/2 の大きさ)
void Renderer::post_pass(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* target, const FrameParams& params, const InnerFrame& area,
                         ID3D11ShaderResourceView* bloom, ID3D11ShaderResourceView* glint) {
    ctx->OMSetRenderTargets(1, &target, nullptr);
    ctx->OMSetDepthStencilState(ds_off_.Get(), 0);
    ctx->RSSetState(rs_post_.Get());
    ctx->IASetInputLayout(nullptr);
    ID3D11Buffer* no_vb = nullptr;
    const UINT zero = 0;
    ctx->IASetVertexBuffers(0, 1, &no_vb, &zero, &zero);
    ctx->VSSetShader(post_vs_.Get(), nullptr, 0);
    ctx->PSSetShader(post_ps_.Get(), nullptr, 0);
    const UINT k = static_cast<UINT>(ssaa_);
    const D3D11_VIEWPORT vp{static_cast<float>(area.x / k), static_cast<float>(area.y / k), static_cast<float>(area.width / k),
                            static_cast<float>(area.height / k), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(ctx->Map(post_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        const PostConstants pc{params.tonemap ? 1u : 0u,
                               params.output_srgb ? 1u : 0u,
                               bloom ? params.bloom.intensity : 0.0f,
                               glint ? params.glint.intensity : 0.0f,
                               {static_cast<float>(area.width), static_cast<float>(area.height)},
                               static_cast<std::uint32_t>(ssaa_),
                               0.0f,
                               {static_cast<float>(area.x), static_cast<float>(area.y)},
                               {}};
        std::memcpy(mapped.pData, &pc, sizeof(pc));
        ctx->Unmap(post_cb_.Get(), 0);
    }
    ID3D11Buffer* cb = post_cb_.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ID3D11ShaderResourceView* srvs[3] = {resolved_srv_.Get(), bloom, glint};
    ctx->PSSetShaderResources(0, 3, srvs);
    ID3D11SamplerState* smp[1] = {linear_clamp_.Get()};
    ctx->PSSetSamplers(0, 1, smp);
    ctx->Draw(3, 0);

    // 自前のリソースを外しておく (本体の画像を参照し続けないため)
    ID3D11ShaderResourceView* no_srv[3] = {nullptr, nullptr, nullptr};
    ctx->PSSetShaderResources(0, 3, no_srv);
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
}

void Renderer::finish_image(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* target, const FrameParams& params, RenderReport& report) {
    const InnerFrame whole{0, 0, width_, height_}, frame = inner_frame(params);
    const auto finish = [&](const InnerFrame& area, ID3D11ShaderResourceView* image, GlowTargets& to) {
        const GlowSource source{image, area.width, area.height, frame.width, frame.height};
        ID3D11ShaderResourceView* bloom = run_bloom(ctx, params, source, to, report);
        ID3D11ShaderResourceView* glint = run_glint(ctx, params, source, to, report);
        post_pass(ctx, target, params, area, bloom, glint);
    };
    finish(whole, resolved_srv_.Get(), glow_whole_);
    // 枠の中は、枠の中だけの絵から作った光で書き直す (M2-66)。光が無ければ同じ絵なので要らない
    const bool glows = params.bloom.intensity > 0.0f || params.glint.intensity > 0.0f;
    if (!params.frame.own_glow || !glows || (frame.width == width_ && frame.height == height_)) return;
    if (!frame_copy_.tex || frame_copy_.width != frame.width || frame_copy_.height != frame.height) {
        if (const HRESULT hr = create_level(frame.width, frame.height, kColorFormat, frame_copy_); FAILED(hr)) {
            frame_copy_ = BloomLevel{};
            report.error = hr_text(L"出力の枠の写しの作成に失敗", hr);
            return;
        }
        report.resources_recreated = true;
    }
    const D3D11_BOX box{frame.x, frame.y, 0, frame.x + frame.width, frame.y + frame.height, 1};
    ctx->CopySubresourceRegion(frame_copy_.tex.Get(), 0, 0, 0, 0, resolved_.Get(), 0, &box);
    finish(frame, frame_copy_.srv.Get(), glow_frame_);
}

}  // namespace text3d::win
