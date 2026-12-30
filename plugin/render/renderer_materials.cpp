// 描画 (Renderer) の質感: 画像のシェーダ・種類のシェーダ・質感の画像を置く所 (docs/code-map.md)
#include "renderer_internal.hpp"

#include <algorithm>
#include <cstring>

#include "renderer_shaders.hpp"

namespace text3d::win {

bool Renderer::ensure_texture_shaders(RenderReport& report) {
    if (scene_tex_ps_ && shadow_mask_vs_ && shadow_mask_ps_) return true;
    const std::shared_ptr<const TextureBlobs> b = texture_blobs_future().get();
    if (!b->error.empty()) {
        report.error = b->error;
        return false;
    }
    HRESULT hr = device_->CreatePixelShader(b->scene_ps->GetBufferPointer(), b->scene_ps->GetBufferSize(), nullptr, &scene_tex_ps_);
    if (SUCCEEDED(hr))
        hr = device_->CreateVertexShader(b->shadow_vs->GetBufferPointer(), b->shadow_vs->GetBufferSize(), nullptr, &shadow_mask_vs_);
    if (SUCCEEDED(hr))
        hr = device_->CreatePixelShader(b->shadow_ps->GetBufferPointer(), b->shadow_ps->GetBufferSize(), nullptr, &shadow_mask_ps_);
    if (FAILED(hr)) {
        report.error = hr_text(L"画像を読むシェーダの作成に失敗", hr);
        return false;
    }
    return true;
}

bool Renderer::ensure_style_shader(RenderReport& report) {
    if (scene_style_ps_) return true;
    const std::shared_ptr<const StyleBlobs> b = style_blobs_future().get();
    if (!b->error.empty()) {
        report.error = b->error;
        return false;
    }
    const HRESULT hr =
        device_->CreatePixelShader(b->scene_ps->GetBufferPointer(), b->scene_ps->GetBufferSize(), nullptr, &scene_style_ps_);
    if (FAILED(hr)) report.error = hr_text(L"シェーダーの種類を描くシェーダの作成に失敗", hr);
    return SUCCEEDED(hr);
}

bool Renderer::prepare_textures(const std::vector<ItemPlan>& plans, const FrameParams& params, RenderReport& report) {
    texture_sets_.clear();
    bound_textures_ = 0;
    // 描く範囲が使う組
    std::vector<std::uint32_t> sets;
    const auto use = [&](std::uint32_t set) {
        if (set != 0 && set <= params.textures.size() && std::find(sets.begin(), sets.end(), set) == sets.end()) sets.push_back(set);
    };
    for (const ItemPlan& plan : plans) {
        for (const DrawSegment& seg : plan.segments) use(seg.state.textures);
        if (plan.letters_by_slot) {
            for (const SegmentState& st : plan.states) use(st.textures);
        }
    }
    // 背景に描く景色 (M2-20)
    backdrop_srv_.Reset();
    BackgroundConstants unused;
    const bool backdrop = !params.background.files.empty() && background_constants(params, unused);
    if (sets.empty() && !backdrop && !texture_cache_) return true;
    if (!texture_cache_) texture_cache_ = TextureCache::for_device(device_.Get());

    std::vector<TextureRequest> requests;
    std::vector<std::pair<std::uint32_t, std::size_t>> where;  // (組, スロット)
    for (const std::uint32_t set : sets) {
        const MaterialTextures& m = params.textures[set - 1];
        for (std::size_t k = 0; k < m.maps.size(); ++k) {
            if (!m.maps[k].on) continue;
            if (m.files[k].loaded) {
                requests.push_back(*m.files[k].loaded);
            } else {
                requests.push_back({.paths = m.files[k].paths, .color = texture_is_color(static_cast<TextureKind>(k)), .image = m.files[k].image});
            }
            where.emplace_back(set, k);
        }
    }
    if (backdrop) requests.push_back({.paths = params.background.files, .backdrop = true});
    // 使う画像が無くても呼ぶ (使わなくなった画像を捨てるため)
    std::vector<TextureResult> results = texture_cache_->get(requests, report.texture_stats);
    if (backdrop) {
        backdrop_srv_ = std::move(results.back().srv);
        if (backdrop_srv_) report.backdrop_width = results.back().width;
        results.pop_back();
    }
    for (std::size_t i = 0; i < results.size(); ++i) {
        const auto [set, k] = where[i];
        if (!results[i].srv) {
            report.texture_errors.push_back({set - 1, static_cast<TextureKind>(k), std::move(results[i].error)});
            continue;
        }
        BoundTextures& b = texture_sets_[set];
        b.srvs[k] = std::move(results[i].srv);
        b.bits |= 1u << k;
        b.average[k] = results[i].average;
        if (static_cast<TextureKind>(k) == TextureKind::Height) {
            const TextureMap& map = params.textures[set - 1].maps[k];
            b.height = height_range(results[i].ranges, map.channel, map.invert);
            b.height_w = results[i].width;
            b.height_h = results[i].height;
        }
        ++report.textures;
    }
    return texture_sets_.empty() || ensure_texture_shaders(report);
}

void Renderer::bind_no_textures(ID3D11DeviceContext* ctx) {
    if (bound_textures_ == kNoTextures) return;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(textures_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memset(mapped.pData, 0, sizeof(TexturesConstants));  // 使っているスロットなし・切り抜きなし
    ctx->Unmap(textures_cb_.Get(), 0);
    ID3D11Buffer* cb = textures_cb_.Get();
    ctx->PSSetConstantBuffers(3, 1, &cb);
    bound_textures_ = kNoTextures;
}

ID3D11PixelShader* Renderer::color_shader(ID3D11DeviceContext* ctx, bool styled, std::uint32_t set, const FrameParams& params) {
    const bool textured = bind_textures(ctx, set, params);
    if (reflecting_) {  // 映り込みを読む版 (画像も種類も描く)
        if (!textured) bind_no_textures(ctx);
        return reflect_draw_ps_.Get();
    }
    if (!styled) return textured ? scene_tex_ps_.Get() : scene_ps_.Get();
    if (!textured) bind_no_textures(ctx);  // 種類も描く版は、画像の無い質感でも画像の設定を読む
    return scene_style_ps_.Get();
}

bool Renderer::bind_textures(ID3D11DeviceContext* ctx, std::uint32_t set, const FrameParams& params) {
    if (set == 0) return false;
    if (set == bound_textures_) return true;
    const auto it = texture_sets_.find(set);
    if (it == texture_sets_.end()) return false;  // 1 枚も読めなかった
    const MaterialTextures& m = params.textures[set - 1];
    TexturesConstants c{};
    ID3D11ShaderResourceView* srvs[kTexSlots] = {};
    ID3D11SamplerState* samplers[kTexSlots] = {};
    for (std::size_t k = 0; k < m.maps.size(); ++k) {
        const TextureMap& map = m.maps[k];
        GpuTexSlot& g = c.slots[k];
        g.u[0] = map.uv.u0;
        g.u[1] = map.uv.u1;
        g.u[2] = map.uv.u2;
        g.v[0] = map.uv.v0;
        g.v[1] = map.uv.v1;
        g.v[2] = map.uv.v2;
        g.strength = map.strength;
        g.mode = (static_cast<std::uint32_t>(map.channel) & 3u) | (map.invert ? 4u : 0u) | (map.relief ? 8u : 0u);
        srvs[k] = it->second.srvs[k].Get();
        samplers[k] = texture_samplers_[std::min<std::size_t>(static_cast<std::size_t>(map.wrap), texture_samplers_.size() - 1)].Get();
    }
    c.bits = it->second.bits;
    c.alpha_mode = static_cast<std::uint32_t>(m.alpha_mode);
    c.opacity = m.opacity;
    c.cutoff = m.alpha_cutoff;
    c.projection = static_cast<std::uint32_t>(m.projection);
    c.height_range[0] = it->second.height.lo;
    c.height_range[1] = it->second.height.hi;
    c.height_size[0] = static_cast<float>(it->second.height_w);
    c.height_size[1] = static_cast<float>(it->second.height_h);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(textures_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(textures_cb_.Get(), 0);
    ID3D11Buffer* cb = textures_cb_.Get();
    ctx->PSSetConstantBuffers(3, 1, &cb);
    ctx->PSSetShaderResources(kTexSrvFirst, kTexSlots, srvs);
    ctx->PSSetSamplers(kTexSamplerFirst, kTexSlots, samplers);
    bound_textures_ = set;
    return true;
}

}  // namespace text3d::win
