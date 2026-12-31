#pragma once
// 描画の前後で、本体のデバイスコンテキストの状態を退避・復元・比較する所 (M2-60。docs/code-map.md)。d3d_renderer.cpp の render だけが使う。
// シェーダの番号 (renderer_internal.hpp) を足したら、ここの退避と復元にも足す
#include <algorithm>
#include <iterator>
#include <string>

#include "renderer_internal.hpp"

namespace text3d::win {

// 描画の前後で比べる、本体側の主要な状態 (検証 #9)。ポインタの一致だけを見る
struct StateSnapshot {
    ComPtr<ID3D11RenderTargetView> rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
    ComPtr<ID3D11DepthStencilView> dsv;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11GeometryShader> gs;
    ComPtr<ID3D11InputLayout> layout;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ComPtr<ID3D11Buffer> vb0;
    UINT vb0_stride = 0, vb0_offset = 0;
    ComPtr<ID3D11Buffer> vs_cb0, vs_lens_cb, ps_cb0, ps_cb1, ps_cb2;
    ComPtr<ID3D11ShaderResourceView> ps_srv0, ps_srv1, ps_srv2, ps_srv3;  // t0 = 環境マップ・HDR、t1 = ブルーム、t2 = グリント、t3 = 本体が使っていれば戻す
    ComPtr<ID3D11SamplerState> ps_sampler0, ps_sampler1, ps_sampler2;
    // 質感の画像 (M1-5): b3・t4〜t12・s3〜s11
    ComPtr<ID3D11Buffer> ps_cb3, ps_cb4;  // b4 = シェーダーの種類 (M2-26)
    ComPtr<ID3D11ShaderResourceView> tex_srvs[kTexSlots];
    ComPtr<ID3D11SamplerState> tex_samplers[kTexSlots];
    ComPtr<ID3D11SamplerState> mirror_sampler;  // s12
    ComPtr<ID3D11ShaderResourceView> profile_srv;  // t13
    ComPtr<ID3D11Buffer> rays_cb;                  // b6・t14〜t18 (レイトレーシング。M2-34)
    ComPtr<ID3D11ShaderResourceView> ray_srvs[kRaySrvs];
    // 計算シェーダ (M2-36・M2-37・M2-39・M2-54・M2-55): b0・b1・b5〜b10、t0〜t27・t29〜t32、s0〜s2・s13・s14、u0〜u4
    static constexpr UINT kComputeCbs[] = {0, 1, kLensCb, kRaysCb, kRayRoundCb, kCausticsCb, kFogCb, kVolumeCb};
    ComPtr<ID3D11ComputeShader> cs;
    ComPtr<ID3D11Buffer> cs_cbs[std::size(kComputeCbs)];
    ComPtr<ID3D11ShaderResourceView> cs_srvs[kComputeSrvs];
    ComPtr<ID3D11SamplerState> cs_samplers[3];
    ComPtr<ID3D11UnorderedAccessView> cs_uavs[kRayUavs];
    ComPtr<ID3D11Buffer> crystal_cb;               // b7・t19〜t27 (クリスタルの中を通る光・映り込み・集光模様。M2-35・M2-39・M2-37)
    ComPtr<ID3D11ShaderResourceView> late_srvs[kLateSrvs];
    ComPtr<ID3D11Buffer> caustics_cb, splat_cb;    // b8、頂点シェーダの b7・t24 (クリスタルを通ったライトの光。M2-37)
    ComPtr<ID3D11ShaderResourceView> splat_srv;
    ComPtr<ID3D11ShaderResourceView> vs_copies, ps_copies;  // 頂点・ピクセルシェーダの t28 (写しの行列。M2-49)
    ComPtr<ID3D11Buffer> fog_cb;                            // b9・t29 (霧。M2-54)
    ComPtr<ID3D11ShaderResourceView> ps_fog, cs_fog;
    ComPtr<ID3D11Buffer> vs_volume_cb, ps_volume_cb;        // b10・t30〜t36・s13・s14 (煙・雲。M2-55)
    ComPtr<ID3D11ShaderResourceView> ps_volume[kVolumeSrvs], cs_volume[kVolumeSrvs];
    ComPtr<ID3D11SamplerState> ps_volume_samplers[2], cs_volume_samplers[2];
    ComPtr<ID3D11ShaderResourceView> vs_motes[kMotesVsSrvs];  // 頂点シェーダの t30・t31 (空気中の浮遊物。M2-56)
    ComPtr<ID3D11Buffer> effects_cb;                          // b11・計算シェーダの t37・t38 (文字の質感の効果。M2-79)
    ComPtr<ID3D11ShaderResourceView> cs_effects[kEffectsSrvs];
    ComPtr<ID3D11RasterizerState> rs;
    UINT viewport_count = 0;
    D3D11_VIEWPORT viewport0{};
    ComPtr<ID3D11BlendState> blend;
    float blend_factor[4] = {};
    UINT sample_mask = 0;
    ComPtr<ID3D11DepthStencilState> dss;
    UINT stencil_ref = 0;

    void capture(ID3D11DeviceContext* ctx) {
        ID3D11RenderTargetView* r[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
        ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, r, &dsv);
        for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) rtv[i].Attach(r[i]);
        ctx->VSGetShader(&vs, nullptr, nullptr);
        ctx->PSGetShader(&ps, nullptr, nullptr);
        ctx->GSGetShader(&gs, nullptr, nullptr);
        ctx->IAGetInputLayout(&layout);
        ctx->IAGetPrimitiveTopology(&topology);
        ctx->IAGetVertexBuffers(0, 1, &vb0, &vb0_stride, &vb0_offset);
        ctx->VSGetConstantBuffers(0, 1, &vs_cb0);
        ctx->VSGetConstantBuffers(kLensCb, 1, &vs_lens_cb);
        ctx->PSGetConstantBuffers(0, 1, &ps_cb0);
        ctx->PSGetConstantBuffers(1, 1, &ps_cb1);
        ctx->PSGetConstantBuffers(2, 1, &ps_cb2);
        ctx->PSGetShaderResources(0, 1, &ps_srv0);
        ctx->PSGetShaderResources(1, 1, &ps_srv1);
        ctx->PSGetShaderResources(2, 1, &ps_srv2);
        ctx->PSGetShaderResources(3, 1, &ps_srv3);
        ctx->PSGetSamplers(0, 1, &ps_sampler0);
        ctx->PSGetSamplers(1, 1, &ps_sampler1);
        ctx->PSGetSamplers(2, 1, &ps_sampler2);
        ctx->PSGetConstantBuffers(3, 1, &ps_cb3);
        ctx->PSGetConstantBuffers(4, 1, &ps_cb4);
        for (UINT i = 0; i < kTexSlots; ++i) {
            ctx->PSGetShaderResources(kTexSrvFirst + i, 1, &tex_srvs[i]);
            ctx->PSGetSamplers(kTexSamplerFirst + i, 1, &tex_samplers[i]);
        }
        ctx->PSGetSamplers(kMirrorSampler, 1, &mirror_sampler);
        ctx->PSGetShaderResources(kProfileSrv, 1, &profile_srv);
        ctx->PSGetConstantBuffers(kRaysCb, 1, &rays_cb);
        for (UINT i = 0; i < kRaySrvs; ++i) ctx->PSGetShaderResources(kRaySrvFirst + i, 1, &ray_srvs[i]);
        ctx->CSGetShader(&cs, nullptr, nullptr);
        for (UINT i = 0; i < std::size(kComputeCbs); ++i) ctx->CSGetConstantBuffers(kComputeCbs[i], 1, &cs_cbs[i]);
        for (UINT i = 0; i < std::size(cs_srvs); ++i) ctx->CSGetShaderResources(i, 1, &cs_srvs[i]);
        for (UINT i = 0; i < std::size(cs_samplers); ++i) ctx->CSGetSamplers(i, 1, &cs_samplers[i]);
        for (UINT i = 0; i < kRayUavs; ++i) ctx->CSGetUnorderedAccessViews(i, 1, &cs_uavs[i]);
        ctx->PSGetConstantBuffers(kCrystalCb, 1, &crystal_cb);
        for (UINT i = 0; i < kLateSrvs; ++i) ctx->PSGetShaderResources(kCrystalSrvFirst + i, 1, &late_srvs[i]);
        ctx->PSGetConstantBuffers(kCausticsCb, 1, &caustics_cb);
        ctx->VSGetConstantBuffers(kPhotonsCb, 1, &splat_cb);
        ctx->VSGetShaderResources(kSplatSrv, 1, &splat_srv);
        ctx->VSGetShaderResources(kCopiesSrv, 1, &vs_copies);
        ctx->PSGetShaderResources(kCopiesSrv, 1, &ps_copies);
        ctx->PSGetConstantBuffers(kFogCb, 1, &fog_cb);
        ctx->PSGetShaderResources(kFogSrv, 1, &ps_fog);
        ctx->CSGetShaderResources(kFogSrv, 1, &cs_fog);
        ctx->VSGetConstantBuffers(kVolumeCb, 1, &vs_volume_cb);
        ctx->PSGetConstantBuffers(kVolumeCb, 1, &ps_volume_cb);
        for (UINT i = 0; i < kVolumeSrvs; ++i) {
            ctx->PSGetShaderResources(kVolumeSrvFirst + i, 1, &ps_volume[i]);
            ctx->CSGetShaderResources(kVolumeSrvFirst + i, 1, &cs_volume[i]);
        }
        for (UINT i = 0; i < 2; ++i) {
            ctx->PSGetSamplers(kVolumeSampler + i, 1, &ps_volume_samplers[i]);
            ctx->CSGetSamplers(kVolumeSampler + i, 1, &cs_volume_samplers[i]);
        }
        for (UINT i = 0; i < kMotesVsSrvs; ++i) ctx->VSGetShaderResources(kMotesSrvFirst + i, 1, &vs_motes[i]);
        ctx->PSGetConstantBuffers(kEffectsCb, 1, &effects_cb);
        for (UINT i = 0; i < kEffectsSrvs; ++i) ctx->CSGetShaderResources(kEffectsSrvFirst + i, 1, &cs_effects[i]);
        ctx->RSGetState(&rs);
        viewport_count = 1;
        ctx->RSGetViewports(&viewport_count, &viewport0);
        ctx->OMGetBlendState(&blend, blend_factor, &sample_mask);
        ctx->OMGetDepthStencilState(&dss, &stencil_ref);
    }

    // 違っていた項目の名前を並べる (空なら一致)
    std::wstring diff(const StateSnapshot& o) const {
        std::wstring d;
        auto add = [&d](bool same, const wchar_t* name) {
            if (same) return;
            if (!d.empty()) d += L",";
            d += name;
        };
        for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) add(rtv[i] == o.rtv[i], L"RTV");
        add(dsv == o.dsv, L"DSV");
        add(vs == o.vs, L"VS");
        add(ps == o.ps, L"PS");
        add(gs == o.gs, L"GS");
        add(layout == o.layout, L"InputLayout");
        add(topology == o.topology, L"Topology");
        add(vb0 == o.vb0 && vb0_stride == o.vb0_stride && vb0_offset == o.vb0_offset, L"VB0");
        add(vs_cb0 == o.vs_cb0, L"VS_CB0");
        add(vs_lens_cb == o.vs_lens_cb, L"VS_CB5");
        add(ps_cb0 == o.ps_cb0, L"PS_CB0");
        add(ps_cb1 == o.ps_cb1, L"PS_CB1");
        add(ps_cb2 == o.ps_cb2, L"PS_CB2");
        add(ps_srv0 == o.ps_srv0, L"PS_SRV0");
        add(ps_srv1 == o.ps_srv1, L"PS_SRV1");
        add(ps_srv2 == o.ps_srv2, L"PS_SRV2");
        add(ps_srv3 == o.ps_srv3, L"PS_SRV3");
        add(ps_sampler0 == o.ps_sampler0, L"PS_Sampler0");
        add(ps_sampler1 == o.ps_sampler1, L"PS_Sampler1");
        add(ps_sampler2 == o.ps_sampler2, L"PS_Sampler2");
        add(ps_cb3 == o.ps_cb3, L"PS_CB3");
        add(ps_cb4 == o.ps_cb4, L"PS_CB4");
        add(std::equal(std::begin(tex_srvs), std::end(tex_srvs), std::begin(o.tex_srvs)), L"PS_SRV4-12");
        add(std::equal(std::begin(tex_samplers), std::end(tex_samplers), std::begin(o.tex_samplers)), L"PS_Sampler3-11");
        add(mirror_sampler == o.mirror_sampler, L"PS_Sampler12");
        add(profile_srv == o.profile_srv, L"PS_SRV13");
        add(rays_cb == o.rays_cb, L"PS_CB6");
        add(std::equal(std::begin(ray_srvs), std::end(ray_srvs), std::begin(o.ray_srvs)), L"PS_SRV14-18");
        add(cs == o.cs, L"CS");
        add(std::equal(std::begin(cs_cbs), std::end(cs_cbs), std::begin(o.cs_cbs)), L"CS_CB");
        add(std::equal(std::begin(cs_srvs), std::end(cs_srvs), std::begin(o.cs_srvs)), L"CS_SRV");
        add(std::equal(std::begin(cs_samplers), std::end(cs_samplers), std::begin(o.cs_samplers)), L"CS_Sampler");
        add(std::equal(std::begin(cs_uavs), std::end(cs_uavs), std::begin(o.cs_uavs)), L"CS_UAV");
        add(crystal_cb == o.crystal_cb, L"PS_CB7");
        add(std::equal(std::begin(late_srvs), std::end(late_srvs), std::begin(o.late_srvs)), L"PS_SRV19-27");
        add(caustics_cb == o.caustics_cb, L"PS_CB8");
        add(splat_cb == o.splat_cb && splat_srv == o.splat_srv, L"VS_CB7/SRV24");
        add(vs_copies == o.vs_copies && ps_copies == o.ps_copies, L"SRV28");
        add(fog_cb == o.fog_cb && ps_fog == o.ps_fog && cs_fog == o.cs_fog, L"PS_CB9/SRV29");
        add(vs_volume_cb == o.vs_volume_cb && ps_volume_cb == o.ps_volume_cb, L"CB10");
        add(std::equal(std::begin(ps_volume), std::end(ps_volume), std::begin(o.ps_volume)) &&
                std::equal(std::begin(cs_volume), std::end(cs_volume), std::begin(o.cs_volume)),
            L"SRV30-36");
        add(std::equal(std::begin(ps_volume_samplers), std::end(ps_volume_samplers), std::begin(o.ps_volume_samplers)) &&
                std::equal(std::begin(cs_volume_samplers), std::end(cs_volume_samplers), std::begin(o.cs_volume_samplers)),
            L"Sampler13-14");
        add(std::equal(std::begin(vs_motes), std::end(vs_motes), std::begin(o.vs_motes)), L"VS_SRV30-31");
        add(effects_cb == o.effects_cb && std::equal(std::begin(cs_effects), std::end(cs_effects), std::begin(o.cs_effects)), L"PS_CB11/CS_SRV37-38");
        add(rs == o.rs, L"Rasterizer");
        add(viewport_count == o.viewport_count && viewport0.TopLeftX == o.viewport0.TopLeftX &&
                viewport0.TopLeftY == o.viewport0.TopLeftY && viewport0.Width == o.viewport0.Width &&
                viewport0.Height == o.viewport0.Height && viewport0.MinDepth == o.viewport0.MinDepth &&
                viewport0.MaxDepth == o.viewport0.MaxDepth,
            L"Viewport");
        add(blend == o.blend && std::equal(std::begin(blend_factor), std::end(blend_factor), std::begin(o.blend_factor)) &&
                sample_mask == o.sample_mask,
            L"Blend");
        add(dss == o.dss && stencil_ref == o.stencil_ref, L"DepthStencil");
        // 同じ名前が複数回入らないよう RTV はまとめる
        const std::wstring rtv_twice = L"RTV,RTV";
        for (size_t p; (p = d.find(rtv_twice)) != std::wstring::npos;) d.erase(p, 4);
        return d;
    }
};

// Manual 方式: このレンダラが触るスロットをすべて退避し、デストラクタで戻す
class ManualStateBackup {
public:
    explicit ManualStateBackup(ID3D11DeviceContext* ctx) : ctx_(ctx) {
        snap_.capture(ctx);
        ctx->HSGetShader(&hs_, nullptr, nullptr);
        ctx->DSGetShader(&ds_, nullptr, nullptr);
        ctx->IAGetIndexBuffer(&ib_, &ib_format_, &ib_offset_);
        scissor_count_ = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        ctx->RSGetScissorRects(&scissor_count_, scissors_);
        viewport_count_ = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        ctx->RSGetViewports(&viewport_count_, viewports_);
    }
    ~ManualStateBackup() {
        ID3D11RenderTargetView* r[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
        for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) r[i] = snap_.rtv[i].Get();
        ctx_->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, r, snap_.dsv.Get());
        ctx_->VSSetShader(snap_.vs.Get(), nullptr, 0);
        ctx_->PSSetShader(snap_.ps.Get(), nullptr, 0);
        ctx_->GSSetShader(snap_.gs.Get(), nullptr, 0);
        ctx_->HSSetShader(hs_.Get(), nullptr, 0);
        ctx_->DSSetShader(ds_.Get(), nullptr, 0);
        ctx_->IASetInputLayout(snap_.layout.Get());
        ctx_->IASetPrimitiveTopology(snap_.topology);
        ID3D11Buffer* vb = snap_.vb0.Get();
        ctx_->IASetVertexBuffers(0, 1, &vb, &snap_.vb0_stride, &snap_.vb0_offset);
        ctx_->IASetIndexBuffer(ib_.Get(), ib_format_, ib_offset_);
        ID3D11Buffer* cb = snap_.vs_cb0.Get();
        ctx_->VSSetConstantBuffers(0, 1, &cb);
        ID3D11Buffer* lens_cb = snap_.vs_lens_cb.Get();
        ctx_->VSSetConstantBuffers(kLensCb, 1, &lens_cb);
        ID3D11Buffer* ps_cbs[5] = {snap_.ps_cb0.Get(), snap_.ps_cb1.Get(), snap_.ps_cb2.Get(), snap_.ps_cb3.Get(), snap_.ps_cb4.Get()};
        ctx_->PSSetConstantBuffers(0, 5, ps_cbs);
        ID3D11ShaderResourceView* srvs[4] = {snap_.ps_srv0.Get(), snap_.ps_srv1.Get(), snap_.ps_srv2.Get(), snap_.ps_srv3.Get()};
        ctx_->PSSetShaderResources(0, 4, srvs);
        ID3D11SamplerState* smp[3] = {snap_.ps_sampler0.Get(), snap_.ps_sampler1.Get(), snap_.ps_sampler2.Get()};
        ctx_->PSSetSamplers(0, 3, smp);
        for (UINT i = 0; i < kTexSlots; ++i) {
            ID3D11ShaderResourceView* srv = snap_.tex_srvs[i].Get();
            ID3D11SamplerState* sampler = snap_.tex_samplers[i].Get();
            ctx_->PSSetShaderResources(kTexSrvFirst + i, 1, &srv);
            ctx_->PSSetSamplers(kTexSamplerFirst + i, 1, &sampler);
        }
        ID3D11SamplerState* mirror_sampler = snap_.mirror_sampler.Get();
        ctx_->PSSetSamplers(kMirrorSampler, 1, &mirror_sampler);
        ID3D11ShaderResourceView* profile_srv = snap_.profile_srv.Get();
        ctx_->PSSetShaderResources(kProfileSrv, 1, &profile_srv);
        ID3D11Buffer* rays_cb = snap_.rays_cb.Get();
        ctx_->PSSetConstantBuffers(kRaysCb, 1, &rays_cb);
        for (UINT i = 0; i < kRaySrvs; ++i) {
            ID3D11ShaderResourceView* srv = snap_.ray_srvs[i].Get();
            ctx_->PSSetShaderResources(kRaySrvFirst + i, 1, &srv);
        }
        ctx_->CSSetShader(snap_.cs.Get(), nullptr, 0);
        for (UINT i = 0; i < std::size(StateSnapshot::kComputeCbs); ++i) {
            ID3D11Buffer* compute_cb = snap_.cs_cbs[i].Get();
            ctx_->CSSetConstantBuffers(StateSnapshot::kComputeCbs[i], 1, &compute_cb);
        }
        for (UINT i = 0; i < kRayUavs; ++i) {
            ID3D11UnorderedAccessView* uav = snap_.cs_uavs[i].Get();
            ctx_->CSSetUnorderedAccessViews(i, 1, &uav, nullptr);
        }
        for (UINT i = 0; i < std::size(snap_.cs_srvs); ++i) {
            ID3D11ShaderResourceView* srv = snap_.cs_srvs[i].Get();
            ctx_->CSSetShaderResources(i, 1, &srv);
        }
        for (UINT i = 0; i < std::size(snap_.cs_samplers); ++i) {
            ID3D11SamplerState* compute_sampler = snap_.cs_samplers[i].Get();
            ctx_->CSSetSamplers(i, 1, &compute_sampler);
        }
        ID3D11Buffer* crystal_cb = snap_.crystal_cb.Get();
        ctx_->PSSetConstantBuffers(kCrystalCb, 1, &crystal_cb);
        for (UINT i = 0; i < kLateSrvs; ++i) {
            ID3D11ShaderResourceView* srv = snap_.late_srvs[i].Get();
            ctx_->PSSetShaderResources(kCrystalSrvFirst + i, 1, &srv);
        }
        ID3D11Buffer* caustics_cb = snap_.caustics_cb.Get();
        ctx_->PSSetConstantBuffers(kCausticsCb, 1, &caustics_cb);
        ID3D11Buffer* splat_cb = snap_.splat_cb.Get();
        ctx_->VSSetConstantBuffers(kPhotonsCb, 1, &splat_cb);
        ID3D11ShaderResourceView* splat_srv = snap_.splat_srv.Get();
        ctx_->VSSetShaderResources(kSplatSrv, 1, &splat_srv);
        ID3D11ShaderResourceView* copy_srvs[2] = {snap_.vs_copies.Get(), snap_.ps_copies.Get()};
        ctx_->VSSetShaderResources(kCopiesSrv, 1, &copy_srvs[0]);
        ctx_->PSSetShaderResources(kCopiesSrv, 1, &copy_srvs[1]);
        ID3D11Buffer* fog_cb = snap_.fog_cb.Get();
        ctx_->PSSetConstantBuffers(kFogCb, 1, &fog_cb);
        ID3D11ShaderResourceView* fog_srvs[2] = {snap_.ps_fog.Get(), snap_.cs_fog.Get()};
        ctx_->PSSetShaderResources(kFogSrv, 1, &fog_srvs[0]);
        ctx_->CSSetShaderResources(kFogSrv, 1, &fog_srvs[1]);
        ID3D11Buffer* volume_cbs[2] = {snap_.vs_volume_cb.Get(), snap_.ps_volume_cb.Get()};
        ctx_->VSSetConstantBuffers(kVolumeCb, 1, &volume_cbs[0]);
        ctx_->PSSetConstantBuffers(kVolumeCb, 1, &volume_cbs[1]);
        for (UINT i = 0; i < kVolumeSrvs; ++i) {
            ID3D11ShaderResourceView* volume_srvs[2] = {snap_.ps_volume[i].Get(), snap_.cs_volume[i].Get()};
            ctx_->PSSetShaderResources(kVolumeSrvFirst + i, 1, &volume_srvs[0]);
            ctx_->CSSetShaderResources(kVolumeSrvFirst + i, 1, &volume_srvs[1]);
        }
        for (UINT i = 0; i < 2; ++i) {
            ID3D11SamplerState* volume_samplers[2] = {snap_.ps_volume_samplers[i].Get(), snap_.cs_volume_samplers[i].Get()};
            ctx_->PSSetSamplers(kVolumeSampler + i, 1, &volume_samplers[0]);
            ctx_->CSSetSamplers(kVolumeSampler + i, 1, &volume_samplers[1]);
        }
        for (UINT i = 0; i < kMotesVsSrvs; ++i) {
            ID3D11ShaderResourceView* motes_srv = snap_.vs_motes[i].Get();
            ctx_->VSSetShaderResources(kMotesSrvFirst + i, 1, &motes_srv);
        }
        ID3D11Buffer* effects_cb = snap_.effects_cb.Get();
        ctx_->PSSetConstantBuffers(kEffectsCb, 1, &effects_cb);
        for (UINT i = 0; i < kEffectsSrvs; ++i) {
            ID3D11ShaderResourceView* srv = snap_.cs_effects[i].Get();
            ctx_->CSSetShaderResources(kEffectsSrvFirst + i, 1, &srv);
        }
        ctx_->RSSetState(snap_.rs.Get());
        ctx_->RSSetViewports(viewport_count_, viewports_);
        ctx_->RSSetScissorRects(scissor_count_, scissors_);
        ctx_->OMSetBlendState(snap_.blend.Get(), snap_.blend_factor, snap_.sample_mask);
        ctx_->OMSetDepthStencilState(snap_.dss.Get(), snap_.stencil_ref);
    }
    ManualStateBackup(const ManualStateBackup&) = delete;
    ManualStateBackup& operator=(const ManualStateBackup&) = delete;

private:
    ID3D11DeviceContext* ctx_;
    StateSnapshot snap_;
    ComPtr<ID3D11HullShader> hs_;
    ComPtr<ID3D11DomainShader> ds_;
    ComPtr<ID3D11Buffer> ib_;
    DXGI_FORMAT ib_format_ = DXGI_FORMAT_UNKNOWN;
    UINT ib_offset_ = 0;
    UINT scissor_count_ = 0;
    D3D11_RECT scissors_[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    UINT viewport_count_ = 0;
    D3D11_VIEWPORT viewports_[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
};

}  // namespace text3d::win
