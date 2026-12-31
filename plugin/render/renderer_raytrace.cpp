// 描画 (Renderer) のレイトレーシング: 光線の入れ物・追う順番・粒が消えた画素を早く終える所 (docs/code-map.md)
#include "renderer_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <limits>

#include "renderer_shaders.hpp"
#include "text3d/ray_sampling.hpp"

namespace text3d::win {

namespace {

constexpr UINT kRayGroup = 64;          // raytrace.hlsl の RAY_GROUP
// 詰め直すまでに進める回数 (raytrace.hlsl の ray_steps)。最後 (RAY_STEPS) は残りの全部。はね返るほど続く光線は減るので、後の方はまとめる
// (RTX 3080 で 9 通り計った。1 回ごとに 6 段まで分けても 1% しか変わらない。docs/m2-raytracing.md の「重さ」)
constexpr std::uint32_t kRayRounds[] = {1, 1, 2, 56};

// raytrace.hlsl の cbuffer Rays (b6。M2-34)
struct RaysConstants {
    std::uint32_t index;
    std::uint32_t mask;
    float share;
    float shift;
    float weight[3];
    float backdrop;
    float backdrop_gain;
    std::uint32_t pad[3];
};
static_assert(sizeof(RaysConstants) == 48);

// raytrace.hlsl の cbuffer RayRound (b7。M2-36)
struct RayRoundConstants {
    std::uint32_t tile[4] = {0, 0, 0, 0};
    std::uint32_t begin = 0;
    std::uint32_t steps = 0;
    std::uint32_t capacity = 0;
    std::uint32_t pad = 0;
};
static_assert(sizeof(RayRoundConstants) == 32);

// 光線の先の面の質感 (raytrace.hlsl の ray_materials。M2-34)。画像は全体の平均の値で、段に分ける種類・光を使わない種類は
// 近い見え方の標準の質感で代用する (最初に見える面は psmain がそのまま描くので、変わるのは映り込みなどの中だけ)
GpuMaterial to_gpu_ray(const PbrMaterial& material, const TextureMaps* maps, const Texels* average) {
    PbrMaterial m = maps && average ? apply_texture_maps(material, *maps, *average) : material;
    switch (m.shader) {
        case ShaderType::Flat:  // 基本色のまま光る面
            m.emission = m.emission + m.base_color;
            m.emission_edge = 0.0f;
            m.base_color = {};
            m.metallic = 0.0f;
            m.transmission = 0.0f;
            m.specular = 0.0f;
            m.roughness = 1.0f;
            break;
        case ShaderType::Toon:
        case ShaderType::Halftone:
        case ShaderType::Velvet:
            m.specular = 0.0f;
            m.roughness = 1.0f;
            break;
        default: break;
    }
    GpuMaterial g = to_gpu(m);
    // 画像の不透明度: 画素ごとには切り抜けないので、見える割合だけ光線を止める
    if (m.alpha_image && m.alpha_mode != AlphaMode::Opaque) g.opacity = std::clamp(m.opacity, 0.0f, 1.0f);
    return g;
}

}  // namespace

// 粒が消えた画素を早く終えるための絵・シェーダ (1 画素 16 バイト)
bool Renderer::ensure_ray_stop(std::size_t checks, std::wstring& error) {
    HRESULT hr = S_OK;
    if (!ray_stop_cb_) {
        const std::shared_ptr<const RayBlobs> b = ray_blobs_future().get();
        for (const auto& [blob, ps] : std::initializer_list<std::pair<ID3DBlob*, ComPtr<ID3D11PixelShader>*>>{
                 {b->noise_ps.Get(), &ray_noise_ps_}, {b->stop_ps.Get(), &ray_stop_ps_}, {b->hide_ps.Get(), &ray_hide_ps_},
                 {b->add_ps.Get(), &ray_add_ps_}, {b->mean_ps.Get(), &ray_mean_ps_}}) {
            if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, ps->ReleaseAndGetAddressOf());
        }
        D3D11_DEPTH_STENCIL_DESC ds{};
        ds.DepthEnable = TRUE;
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc = D3D11_COMPARISON_ALWAYS;
        if (SUCCEEDED(hr)) hr = device_->CreateDepthStencilState(&ds, ds_ray_hide_.ReleaseAndGetAddressOf());
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cb.ByteWidth = sizeof(RayStopConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &ray_stop_cb_);
    }
    D3D11_QUERY_DESC q{};
    q.Query = D3D11_QUERY_OCCLUSION;
    while (SUCCEEDED(hr) && ray_counts_.size() < checks + 1) {
        ComPtr<ID3D11Query> query;
        hr = device_->CreateQuery(&q, &query);
        if (SUCCEEDED(hr)) ray_counts_.push_back(std::move(query));
    }
    const auto level = [&](BloomLevel& lv, DXGI_FORMAT format) {
        if (SUCCEEDED(hr) && (!lv.tex || lv.width != width_ || lv.height != height_)) hr = create_level(width_, height_, format, lv);
    };
    level(ray_first_, kColorFormat);
    level(ray_stop_[0], DXGI_FORMAT_R32_FLOAT);
    level(ray_stop_[1], DXGI_FORMAT_R32_FLOAT);
    if (SUCCEEDED(hr)) return true;
    error = hr_text(L"粒が消えた画素を早く終える準備に失敗 (全部の画素を最後まで描きます)", hr);
    ray_stop_cb_.Reset();
    ray_first_ = BloomLevel{};
    ray_stop_ = {};
    return false;
}

// 全画面の 1 回: ray_stop.hlsl の t0〜 に inputs を置いて、to へ描く
void Renderer::ray_stop_pass(ID3D11DeviceContext* ctx, ID3D11PixelShader* ps, std::initializer_list<ID3D11ShaderResourceView*> inputs,
                             ID3D11RenderTargetView* to, ID3D11BlendState* blend, float weight, const RayStopConstants& c) {
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(ray_stop_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(ray_stop_cb_.Get(), 0);
    begin_glow_passes(ctx);
    ctx->OMSetRenderTargets(1, &to, nullptr);
    const float factor[4] = {weight, weight, weight, weight};
    ctx->OMSetBlendState(blend, factor, 0xffffffff);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    ID3D11Buffer* cb = ray_stop_cb_.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ctx->PSSetShaderResources(0, static_cast<UINT>(inputs.size()), inputs.begin());
    ctx->PSSetShader(ps, nullptr, 0);
    ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none[4] = {};
    ctx->PSSetShaderResources(0, static_cast<UINT>(std::size(none)), none);
    end_glow_passes(ctx);
}

void Renderer::check_ray_noise(ID3D11DeviceContext* ctx, RayStopConstants c, ID3D11Query* count) {
    c.size[0] = static_cast<std::int32_t>(width_);
    c.size[1] = static_cast<std::int32_t>(height_);
    // 見える面の絵は、次の回で描き直すまで空いているので、途中の計算に使う (R16G16B16A16_FLOAT の 1 枚)
    const BloomLevel& work = ray_targets_[6];
    const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    ctx->ClearRenderTargetView(work.rtv.Get(), clear);
    if (count) ctx->Begin(count);
    ray_stop_pass(ctx, ray_noise_ps_.Get(), {lens_sum_.srv.Get(), ray_first_.srv.Get(), ray_stop_[0].srv.Get()}, work.rtv.Get(), nullptr, 1.0f, c);
    if (count) ctx->End(count);
    ray_stop_pass(ctx, ray_stop_ps_.Get(), {lens_sum_.srv.Get(), nullptr, ray_stop_[0].srv.Get(), work.srv.Get()}, ray_stop_[1].rtv.Get(), nullptr, 1.0f, c);
    std::swap(ray_stop_[0], ray_stop_[1]);
}

// ---- レイトレーシング (M2-34。docs/m2-raytracing.md) ----

bool Renderer::ensure_ray_shaders(std::wstring& error) {
    if (rays_cb_) return true;
    const std::shared_ptr<const RayBlobs> b = ray_blobs_future().get();
    if (!b->error.empty()) {
        error = b->error;
        return false;
    }
    HRESULT hr = device_->CreatePixelShader(b->surface_ps->GetBufferPointer(), b->surface_ps->GetBufferSize(), nullptr, &ray_surface_ps_);
    if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(b->mix_ps->GetBufferPointer(), b->mix_ps->GetBufferSize(), nullptr, &ray_mix_ps_);
    if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->list_cs->GetBufferPointer(), b->list_cs->GetBufferSize(), nullptr, &ray_list_cs_);
    if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->trace_cs->GetBufferPointer(), b->trace_cs->GetBufferSize(), nullptr, &ray_trace_cs_);
    D3D11_RASTERIZER_DESC rs{};
    if (SUCCEEDED(hr)) {
        rs_cull_->GetDesc(&rs);
        rs.ScissorEnable = TRUE;
        hr = device_->CreateRasterizerState(&rs, &rs_ray_cull_);
        rs.CullMode = D3D11_CULL_NONE;
        if (SUCCEEDED(hr)) hr = device_->CreateRasterizerState(&rs, &rs_ray_nocull_);
    }
    D3D11_QUERY_DESC q{};
    q.Query = D3D11_QUERY_EVENT;
    for (auto& query : ray_done_) {
        if (SUCCEEDED(hr)) hr = device_->CreateQuery(&q, &query);
    }
    q.Query = D3D11_QUERY_TIMESTAMP;
    for (auto& query : ray_times_) {
        if (SUCCEEDED(hr)) hr = device_->CreateQuery(&q, query.ReleaseAndGetAddressOf());
    }
    D3D11_BUFFER_DESC cb{};
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    cb.ByteWidth = sizeof(RaysConstants);
    if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &rays_cb_);
    cb.ByteWidth = sizeof(RayRoundConstants);
    if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &ray_round_cb_);
    if (FAILED(hr)) {
        error = hr_text(L"レイトレーシングの準備に失敗", hr);
        rays_cb_.Reset();
        return false;
    }
    return true;
}

// 最初に見える面を書く 8 枚の絵 (raytrace.hlsl の RayTargets の順。1 画素 68 バイト)
bool Renderer::ensure_ray_targets(std::wstring& error) {
    if (ray_targets_[0].width == width_ && ray_targets_[0].height == height_) return true;
    static constexpr DXGI_FORMAT kFormats[kRayTargets] = {
        kColorFormat, DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R16G16B16A16_SNORM, kColorFormat,
        kColorFormat, kColorFormat, kColorFormat, DXGI_FORMAT_R16G16_SNORM};
    ray_targets_ = {};
    HRESULT hr = S_OK;
    for (std::size_t i = 0; i < kRayTargets && SUCCEEDED(hr); ++i) hr = create_level(width_, height_, kFormats[i], ray_targets_[i]);
    if (FAILED(hr)) {
        error = hr_text(L"レイトレーシング用テクスチャの作成に失敗", hr);
        ray_targets_ = {};
        return false;
    }
    return true;
}

bool Renderer::prepare_rays(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const std::vector<ItemPlan>& plans, const FrameParams& params,
                            const std::vector<MeshBuffer*>& buffers, RenderReport& report) {
    if (ray_traced(params) && (!ensure_ray_targets(report.ray_error) || !ensure_ray_queues(report.ray_error))) return false;
    if (!ensure_effect_table(ctx, report.ray_error)) return false;
    static const TextEffectParams kNoEffects;
    ray_objects_.assign(items.size(), std::numeric_limits<std::size_t>::max());
    std::vector<RayScene::Object> objects;
    std::vector<GpuMaterial> table;  // 並びは raytrace.hlsl の ray_materials
    const auto put = [&](const PbrMaterial& m) {
        const auto it = m.textures != 0 && m.textures <= params.textures.size() ? texture_sets_.find(m.textures) : texture_sets_.end();
        if (it == texture_sets_.end()) {
            table.push_back(to_gpu_ray(m, nullptr, nullptr));
            return;
        }
        TextureMaps maps = params.textures[m.textures - 1].maps;
        for (std::size_t k = 0; k < maps.size(); ++k) maps[k].on = (it->second.bits >> k & 1u) != 0u;
        table.push_back(to_gpu_ray(m, &maps, &it->second.average));
    };
    const auto put_faces = [&](const FaceMaterials& f) {
        for (const PbrMaterial* m : {&f.front, &f.bevel, &f.side, &f.back}) put(*m);
    };
    for (std::size_t i = 0; i < items.size(); ++i) {
        const DrawItem& item = items[i];
        if (!buffers[i] || item.shadow_only) continue;  // 影だけの床は、ほかの物に映らない
        const MeshMaterials& materials = item.materials ? *item.materials : params.materials;
        ray_objects_[i] = objects.size();
        objects.push_back({&item, &materials, static_cast<std::uint32_t>(table.size()), plans[i].effects, traces_crystals(params) && plans[i].refract});
        put_faces(materials.text);
        for (const FaceMaterials& f : materials.borders) put_faces(f);
        const TextEffectParams& effects = item.effects ? *item.effects : kNoEffects;
        for (const SideGrooveInlay& g : effects.groove_inlays) put(g.material);
        for (const LetterMaterial& l : effects.letter_materials) put_faces(l.materials);
        if (item.ranges && item.range_materials) {
            for (const PbrMaterial& m : *item.range_materials) put(m);
        }
    }
    const std::span<const std::byte> bytes = std::as_bytes(std::span(table));
    ray_materials_.assign(bytes.begin(), bytes.end());
    return ray_scene_.update(device_.Get(), ctx, objects, bytes, sizeof(GpuMaterial), report.ray_scene, report.ray_error);
}

// 光線を詰め直しながら追うための入れ物。1 画素 16 バイトの絵 + 16 バイトの並び + 32 バイトの途中の光線
bool Renderer::ensure_ray_queues(std::wstring& error) {
    if (ray_queues_.light[0].width == width_ && ray_queues_.light[0].height == height_) return true;
    ray_queues_ = RayQueues{};
    RayQueues q;
    const UINT pixels = width_ * height_;
    q.capacity = std::max(pixels / 2, 65536u);
    HRESULT hr = S_OK;
    const auto make = [&](UINT stride, UINT count, UINT misc, ComPtr<ID3D11Buffer>& buffer, ComPtr<ID3D11ShaderResourceView>* srv,
                          ComPtr<ID3D11UnorderedAccessView>& uav) {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = stride * count;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        if (srv) d.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = misc;
        const bool raw = (misc & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) == 0;
        d.StructureByteStride = raw ? 0u : stride;
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&d, nullptr, &buffer);
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};
        u.Format = raw ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_UNKNOWN;
        u.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        u.Buffer.NumElements = count;
        if (raw) u.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(buffer.Get(), &u, &uav);
        if (!srv) return;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};
        v.Format = u.Format;
        v.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        v.BufferEx.NumElements = count;
        if (raw) v.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(buffer.Get(), &v, &*srv);
    };
    for (std::size_t i = 0; i < 2; ++i) {
        // 初めの並びは 1 画素に 2 本まで、次からは paths に入る数まで。[1] は初めの並びにはならない
        make(4, i == 0 ? std::max(pixels * 2, q.capacity) : q.capacity, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, q.queue[i].list, &q.queue[i].list_srv, q.queue[i].list_uav);
        make(4, 4, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS | D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, q.queue[i].size, &q.queue[i].size_srv, q.queue[i].size_uav);
        if (SUCCEEDED(hr)) hr = create_level(width_, height_, kColorFormat, q.light[i], 1, D3D11_BIND_UNORDERED_ACCESS);
        if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(q.light[i].tex.Get(), nullptr, &q.light_uav[i]);
    }
    make(64, q.capacity, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, q.paths, nullptr, q.paths_uav);
    if (FAILED(hr)) {
        error = hr_text(L"光線を追うためのメモリの確保に失敗", hr);
        return false;
    }
    ray_queues_ = std::move(q);
    return true;
}

// 見えている面へ周りから来る光を集め、resolved_ に書く。長い仕事を 1 度に渡すと Windows に止められるので、何枚かに分けて渡す
void Renderer::trace_rays(ID3D11DeviceContext* ctx, const FrameParams& params) {
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
    ID3D11Buffer* cbs[2] = {scene_cb_.Get(), rays_cb_.Get()};
    ctx->CSSetConstantBuffers(0, 1, &cbs[0]);
    ctx->CSSetConstantBuffers(kRaysCb, 1, &cbs[1]);
    ID3D11Buffer* round_cb = ray_round_cb_.Get();
    ctx->CSSetConstantBuffers(kRayRoundCb, 1, &round_cb);
    ID3D11SamplerState* sampler = env_sampler_.Get();
    ctx->CSSetSamplers(0, 1, &sampler);
    ID3D11ShaderResourceView* mirror = env_mirror_srv_.Get();
    ctx->CSSetShaderResources(3, 1, &mirror);
    ID3D11ShaderResourceView* seen[kRayTargets];
    for (std::size_t i = 0; i < kRayTargets; ++i) seen[i] = ray_targets_[i].srv.Get();
    ctx->CSSetShaderResources(kTexSrvFirst, static_cast<UINT>(kRayTargets), seen);
    ID3D11ShaderResourceView* profiles = params.light_profiles.empty() ? nullptr : profile_srv_.Get();
    ctx->CSSetShaderResources(kProfileSrv, 1, &profiles);
    ray_scene_.bind_compute(ctx);
    bind_effect_table(ctx);

    RayQueues& q = ray_queues_;
    const float black[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    for (const auto& uav : q.light_uav) ctx->ClearUnorderedAccessViewFloat(uav.Get(), black);
    ID3D11UnorderedAccessView* fixed[2] = {q.light_uav[0].Get(), q.light_uav[1].Get()};
    ctx->CSSetUnorderedAccessViews(0, 2, fixed, nullptr);
    ID3D11UnorderedAccessView* paths = q.paths_uav.Get();
    ctx->CSSetUnorderedAccessViews(4, 1, &paths, nullptr);
    RayRoundConstants round;
    round.capacity = q.capacity;
    // from の並びを読んで、続きを to に並べる
    const auto run = [&](ID3D11ComputeShader* cs, const RayQueue* from, const RayQueue& to) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(ray_round_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
        std::memcpy(mapped.pData, &round, sizeof(round));
        ctx->Unmap(ray_round_cb_.Get(), 0);
        const std::uint32_t empty[4] = {0, 1, 1, 0};
        ctx->UpdateSubresource(to.size.Get(), 0, nullptr, empty, 0, 0);
        ID3D11UnorderedAccessView* out[2] = {to.list_uav.Get(), to.size_uav.Get()};
        ctx->CSSetUnorderedAccessViews(2, 2, out, nullptr);
        ID3D11ShaderResourceView* in[2] = {from ? from->list_srv.Get() : nullptr, from ? from->size_srv.Get() : nullptr};
        ctx->CSSetShaderResources(kRayListSrv, 2, in);
        ctx->CSSetShader(cs, nullptr, 0);
        if (from) ctx->DispatchIndirect(from->size.Get(), 0);
        else ctx->Dispatch((round.tile[2] + 7) / 8, (round.tile[3] + 7) / 8, 2);
    };
    // 1 度の Dispatch は 65535 組まで
    UINT n = static_cast<UINT>(ray_->tiles);
    while (static_cast<std::uint64_t>(width_ / n + 1) * (height_ / n + 1) * 2 > 65535ull * kRayGroup) ++n;
    for (UINT i = 0; i < n * n; ++i) {
        const UINT x0 = width_ * (i % n) / n, x1 = width_ * (i % n + 1) / n, y0 = height_ * (i / n) / n, y1 = height_ * (i / n + 1) / n;
        if (x0 == x1 || y0 == y1) continue;
        round.tile[0] = x0;
        round.tile[1] = y0;
        round.tile[2] = x1 - x0;
        round.tile[3] = y1 - y0;
        run(ray_list_cs_.Get(), nullptr, q.queue[0]);
        for (std::size_t k = 0; k < std::size(kRayRounds); ++k) {
            round.begin = k == 0 ? 1u : 0u;
            round.steps = kRayRounds[k];
            run(ray_trace_cs_.Get(), &q.queue[k % 2], q.queue[(k + 1) % 2]);
        }
        if (n > 1) ctx->Flush();
    }
    ID3D11UnorderedAccessView* no_uav[kRayUavs] = {};
    ctx->CSSetUnorderedAccessViews(0, kRayUavs, no_uav, nullptr);
    ID3D11ShaderResourceView* none[kRayListSrv + 2] = {};
    ctx->CSSetShaderResources(0, static_cast<UINT>(std::size(none)), none);
    bind_effect_table(ctx, false);
    ctx->CSSetShader(nullptr, nullptr, 0);

    // 2 本の光と、見えている面の光を足す
    begin_glow_passes(ctx);
    ID3D11RenderTargetView* rtv = resolved_rtv_.Get();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    const D3D11_VIEWPORT whole{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &whole);
    ctx->PSSetConstantBuffers(0, 1, &cbs[0]);
    ID3D11ShaderResourceView* light[2] = {q.light[0].srv.Get(), q.light[1].srv.Get()};
    ctx->PSSetShaderResources(kRayLightSrv, 2, light);
    ctx->PSSetShaderResources(kTexSrvFirst, 1, seen);
    ctx->PSSetShader(ray_mix_ps_.Get(), nullptr, 0);
    ctx->Draw(3, 0);
    ctx->PSSetShaderResources(kRayLightSrv, 2, none);
    ctx->PSSetShaderResources(kTexSrvFirst, 1, none);
}

bool Renderer::put_ray_constants(ID3D11DeviceContext* ctx, const FrameParams& params, const RayPass& ray) {
    RaysConstants c{};
    c.index = static_cast<std::uint32_t>(ray.index);
    c.mask = ray_index_mask(ray.passes);
    c.share = 1.0f / static_cast<float>(ray.passes);
    const RaySpectrum spectrum = ray_spectrum(ray.index, ray.passes);
    c.shift = spectrum.shift;
    c.weight[0] = spectrum.weight.x;
    c.weight[1] = spectrum.weight.y;
    c.weight[2] = spectrum.weight.z;
    if (BackgroundConstants backdrop; background_constants(params, backdrop)) {
        c.backdrop = backdrop.opacity;
        c.backdrop_gain = std::isfinite(params.background.brightness) ? std::max(params.background.brightness, 0.0f) : 1.0f;
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(rays_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(rays_cb_.Get(), 0);
    return true;
}

}  // namespace text3d::win
