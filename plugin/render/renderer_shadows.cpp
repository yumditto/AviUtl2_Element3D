// 描画 (Renderer) のライトの影: 影のスライスと、物の奥行き (docs/code-map.md)
#include "renderer_internal.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

namespace text3d::win {

// 影のスライス (R32 の配列) を用意する。数が増えたときと縦横が変わったときだけ作り直す
bool Renderer::ensure_shadow_maps(int resolution, int count, RenderReport& report) {
    if (shadow_tex_ && resolution == shadow_res_ && count <= shadow_count_) return true;
    shadow_tex_.Reset();
    shadow_srv_.Reset();
    shadow_dsv_.clear();
    shadow_keys_.clear();
    shadow_res_ = shadow_count_ = 0;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = static_cast<UINT>(resolution);
    td.MipLevels = 1;
    td.ArraySize = static_cast<UINT>(count);
    td.Format = DXGI_FORMAT_R32_TYPELESS;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    HRESULT hr = device_->CreateTexture2D(&td, nullptr, &shadow_tex_);
    if (SUCCEEDED(hr)) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = DXGI_FORMAT_R32_FLOAT;
        sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        sv.Texture2DArray.MipLevels = 1;
        sv.Texture2DArray.ArraySize = static_cast<UINT>(count);
        hr = device_->CreateShaderResourceView(shadow_tex_.Get(), &sv, &shadow_srv_);
    }
    for (int i = 0; SUCCEEDED(hr) && i < count; ++i) {
        D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
        dd.Format = kDepthFormat;
        dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
        dd.Texture2DArray.FirstArraySlice = static_cast<UINT>(i);
        dd.Texture2DArray.ArraySize = 1;
        ComPtr<ID3D11DepthStencilView> dsv;
        hr = device_->CreateDepthStencilView(shadow_tex_.Get(), &dd, &dsv);
        shadow_dsv_.push_back(dsv);
    }
    if (FAILED(hr)) {
        report.error = hr_text(L"影のテクスチャの作成に失敗", hr);
        shadow_tex_.Reset();
        shadow_srv_.Reset();
        shadow_dsv_.clear();
        return false;
    }
    shadow_res_ = resolution;
    shadow_count_ = count;
    shadow_keys_.assign(static_cast<std::size_t>(count), {});
    report.resources_recreated = true;
    return true;
}

// 1.5 ライトの影: スライスごとに、そのスライスに写る「影を落とす物」の奥行きだけを描く。
// 写る物の形・場所・変形とライトの行列が前の絵と同じスライスは描き直さない (カメラだけ動く・質感を調整しているとき。M2-24)
void Renderer::draw_shadow_maps(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items,
                                const std::vector<MeshBuffer*>& buffers, const std::vector<ItemPlan>& plans,
                                const FrameParams& params, RenderReport& report) {
    ID3D11ShaderResourceView* no_srv = nullptr;
    ctx->PSSetShaderResources(1, 1, &no_srv);  // 前のフレームで読んでいたものを外す (書き込む前に)
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(shadow_res_), static_cast<float>(shadow_res_), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetState(rs_shadow_.Get());
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
    ctx->IASetInputLayout(layout_.Get());  // 位置だけを読む (余分な要素は使わない)
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(shadow_vs_.Get(), nullptr, 0);
    ctx->PSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer* cb = shadow_pass_cb_.Get();
    ctx->VSSetConstantBuffers(0, 1, &cb);
    struct Caster {
        std::size_t index;
        ShadowPassConstants constants;
    };
    std::vector<Caster> casters;
    std::vector<unsigned char> key;
    const auto add_key = [&key](const auto& value) {
        const auto* bytes = reinterpret_cast<const unsigned char*>(&value);
        key.insert(key.end(), bytes, bytes + sizeof(value));
    };
    const int count = std::min(static_cast<int>(params.shadow_slices.size()), kMaxShadowSlices);
    for (int si = 0; si < count; ++si) {
        const SceneShadowSlice& slice = params.shadow_slices[static_cast<std::size_t>(si)];
        if (slice.empty) continue;  // 調べない (シェーダは影なしにする)
        casters.clear();
        key.clear();
        add_key(slice.view_proj);
        bool reusable = true;
        for (std::size_t i = 0; i < items.size(); ++i) {
            const DrawItem& item = items[i];
            const MeshBuffer* mb = buffers[i];
            if (!mb || ((item.shadow_slices >> si) & 1u) == 0) continue;
            const ItemPlan& plan = plans[i];
            if (plan.any_hidden && plan.segments.empty() && plan.limit == (mb->ib ? mb->index_count : mb->count)) continue;
            // 見えない範囲・画像で切り抜く範囲がある物は、質感と画像で影の形が変わるので使い回さない
            if (plan.any_hidden || plan.any_clip) reusable = false;
            Caster& c = casters.emplace_back(Caster{i, {}});
            ShadowPassConstants& sc = c.constants;
            copy_matrix(sc.slice_world_view_proj, slice.view_proj * item.world);
            put_deforms(item, sc.deforms, sc.deform_count, sc.deform_eps);
            put_deform_space(item, sc.deform_space, sc.deform_in_group);
            sc.proj_inv_planar = item.projection.inv_planar;
            sc.proj_inv_box = item.projection.inv_box;
            sc.proj_center[0] = item.projection.center.x;
            sc.proj_center[1] = item.projection.center.y;
            sc.proj_center[2] = item.projection.center.z;
            sc.copy_count = item.copies ? static_cast<std::uint32_t>(item.copies->items.size()) : 0u;
            add_key(mb->serial);
            add_key(sc);
            add_key(item.copies ? item.copies->serial : std::uint64_t{0});
        }
        std::vector<unsigned char>& drawn = shadow_keys_[static_cast<std::size_t>(si)];
        if (reusable && key == drawn) {
            ++report.shadow_reused;
            continue;
        }
        drawn = reusable ? key : std::vector<unsigned char>{};
        ID3D11RenderTargetView* no_rtv = nullptr;
        ctx->OMSetRenderTargets(1, &no_rtv, shadow_dsv_[static_cast<std::size_t>(si)].Get());
        ctx->ClearDepthStencilView(shadow_dsv_[static_cast<std::size_t>(si)].Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
        ++report.shadow_slices;
        for (const Caster& c : casters) {
            const MeshBuffer* mb = buffers[c.index];
            const ItemPlan& plan = plans[c.index];
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(ctx->Map(shadow_pass_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                drawn.clear();
                continue;
            }
            std::memcpy(mapped.pData, &c.constants, sizeof(c.constants));
            ctx->Unmap(shadow_pass_cb_.Get(), 0);
            bind_copies(ctx, items[c.index], slice.view_proj * items[c.index].world);
            if (!plan.any_hidden && !plan.any_clip) {
                const UINT n = draw_mesh(ctx, *mb, std::numeric_limits<UINT>::max());  // 半透明の文字も影を落とす (薄くはしない)
                report.shadow_triangles += n / 3 * std::size_t{copies_};
                continue;
            }
            // 切り抜きで見えない範囲 (M1-2) は影も落とさない。画像で切り抜く範囲 (M1-5) は画像を読んで影も切り抜く
            const auto set_mask = [&](const SegmentState& state) {
                const bool mask = state.clip && bind_textures(ctx, state.textures, params);
                ctx->VSSetShader(mask ? shadow_mask_vs_.Get() : shadow_vs_.Get(), nullptr, 0);
                ctx->PSSetShader(mask ? shadow_mask_ps_.Get() : nullptr, nullptr, 0);
            };
            ctx->PSSetConstantBuffers(0, 1, &cb);
            bind_mesh(ctx, *mb);
            for (const DrawSegment& seg : plan.segments) {
                set_mask(seg.state);
                draw_segment(ctx, *mb, seg);
                report.shadow_triangles += seg.count / 3 * std::size_t{copies_};
            }
            const UINT total = mb->ib ? mb->index_count : mb->count;
            if (plan.limit < total) {  // 半透明の文字
                if (plan.letters_by_slot) {
                    ctx->IASetIndexBuffer(mb->letters_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                    for (std::size_t k = 0; k < mb->letters_start.size(); ++k) {
                        for_letter_groups(*mb, plan, k, [&](UINT first, UINT n, const SegmentState& state) {
                            set_mask(state);
                            draw(ctx, n, first, true);
                        });
                    }
                } else {
                    set_mask(SegmentState{});
                    draw(ctx, total - plan.limit, plan.limit, false);
                }
                report.shadow_triangles += (total - plan.limit) / 3 * std::size_t{copies_};
            }
            set_mask(SegmentState{});
        }
    }
    copies_ = 1;
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
}

}  // namespace text3d::win
