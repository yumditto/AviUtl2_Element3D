// 描画 (Renderer) のクリスタル: 中を通る光と、通ったライトの光 (集光模様・色の付いた影) (docs/code-map.md)
#include "renderer_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

#include "renderer_shaders.hpp"
#include "text3d/caustics.hpp"
#include "text3d/crystal_light.hpp"

namespace text3d::win {

namespace {

// 1 度に GPU へ渡す束の数と、落ちた点を入れておける数 (束 1 つの枝ごとに 1 点。入りきらない弱い光は捨てる)
constexpr UINT kPhotonBatch = 1u << 16, kPhotonGroup = 64u, kSplatRoom = kPhotonBatch * 4u;
constexpr UINT kCrystalGroups = 2048;    // クリスタルを並べて追う組の数 (64 画素ずつ。M2-38)。GPU が一度に持てる数より多ければよい (余った組はすぐ終わる)

// crystal.hlsl の cbuffer Crystal (b7。M2-35)
struct CrystalConstants {
    float dir[3];
    std::uint32_t root;
    float right[3];
    std::uint32_t samples;
    float up[3];
    std::uint32_t rays;
    float origin[3];
    float least;
    float size[2];
    float pixel;
    float same;
    float copy_size[2];
    float copy_pixel;
    std::uint32_t copy_samples;
    float near_z;
    float far_z;
    float backdrop;
    float backdrop_gain;
    float shift[2];
    float slide[2];
    std::uint32_t enough;
    std::uint32_t waves;
    std::uint32_t corner[2];
    std::uint32_t area[2];
    std::uint32_t end;
    std::uint32_t pad;
};
static_assert(sizeof(CrystalConstants) == 160);

// caustics.hlsl の cbuffer Photons (b7。M2-37)
struct PhotonConstants {
    float origin[3];
    std::uint32_t ortho;
    float dir[3];
    std::uint32_t light;
    float right[3];
    std::uint32_t rays;
    float up[3];
    float least;
    float view_proj[16];
    float lo[2];
    float cell[2];
    std::uint32_t grid[2];
    std::uint32_t first;
    std::uint32_t count;
    float size;
    std::uint32_t slice;
    std::uint32_t room;
    float radius;
    float near_z;
    float far_z;
    float texel;
    std::uint32_t floors;
};
static_assert(sizeof(PhotonConstants) == 192);
constexpr UINT kSplatStride = 48;  // caustics.hlsl の PhotonSplat

// scene.hlsl の cbuffer Caustics (b8。M2-37)
constexpr std::size_t kMaxCaustics = 8;  // core の scene3d::kMaxShadowLights
struct CausticsConstants {
    struct View {
        float mat[16];
        float texel;
        float strength;
        std::uint32_t ortho;
        std::uint32_t pad;
    } views[kMaxCaustics];
    std::uint32_t of[kMaxSceneLights];  // ライトの番号 → views の番号 + 1 (0 なら無し)
};
static_assert(sizeof(CausticsConstants) == 80 * kMaxCaustics + 4 * kMaxSceneLights);

}  // namespace

// ---- クリスタルの中を通る光 (M2-35。docs/m2-crystal.md) ----

bool Renderer::ensure_crystal(const FrameParams& params, RenderReport& report) {
    HRESULT hr = S_OK;
    if (!crystal_cs_) {
        if (device_->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) {
            report.crystal_error = L"Direct3D 11 に対応した GPU が要ります";
            return false;
        }
        if (!params.wait_crystal && !crystal_shaders_ready()) {
            report.crystal_pending = true;
            return false;
        }
        const std::shared_ptr<const CrystalBlobs> b = crystal_blobs_future().get();
        if (!b->error.empty()) {
            report.crystal_error = b->error;
            return false;
        }
        hr = device_->CreateComputeShader(b->cs->GetBufferPointer(), b->cs->GetBufferSize(), nullptr, &crystal_cs_);
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cb.ByteWidth = sizeof(CrystalConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &crystal_cb_);
        cb.ByteWidth = sizeof(SceneConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &crystal_scene_cb_);
        D3D11_BUFFER_DESC next{};
        next.ByteWidth = 16;
        next.Usage = D3D11_USAGE_DEFAULT;
        next.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        next.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&next, nullptr, &crystal_next_);
        D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};
        uv.Format = DXGI_FORMAT_R32_TYPELESS;
        uv.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        uv.Buffer.NumElements = 4;
        uv.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(crystal_next_.Get(), &uv, &crystal_next_uav_);
    }
    const UINT w = width_ / static_cast<UINT>(ssaa_), h = height_ / static_cast<UINT>(ssaa_);
    if (SUCCEEDED(hr) && (!crystal_light_.tex || crystal_light_.width != w || crystal_light_.height != h)) {
        crystal_light_uav_.Reset();
        hr = create_level(w, h, kColorFormat, crystal_light_, 1, D3D11_BIND_UNORDERED_ACCESS);
        if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(crystal_light_.tex.Get(), nullptr, &crystal_light_uav_);
    }
    if (SUCCEEDED(hr)) hr = ensure_depth_copy();
    if (FAILED(hr)) {
        report.crystal_error = hr_text(L"光を追う準備に失敗", hr);
        release_crystal();
        return false;
    }
    return true;
}

void Renderer::release_crystal() {
    crystal_cs_.Reset();
    crystal_next_.Reset();
    crystal_next_uav_.Reset();
    crystal_cb_.Reset();
    crystal_scene_cb_.Reset();
    crystal_light_ = BloomLevel{};
    crystal_light_uav_.Reset();
    crystal_depth_.Reset();
    crystal_depth_srv_.Reset();
    release_caustics();
}

void Renderer::trace_crystal(ID3D11DeviceContext* ctx, std::size_t index, const DrawItem& item, const FrameParams& params, RenderReport& report) {
    const UINT w = crystal_light_.width, h = crystal_light_.height;
    ID3D11ShaderResourceView* light = nullptr;
    ctx->PSSetShaderResources(kCrystalSrvFirst, 1, &light);
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
    // 写る所 (縁の画素が隣を使えるように、少し広げる)
    const ScreenRect rect = item_rect(params, item.bounds, 0.0f);
    const auto edge = [](float ndc, UINT size, int margin) {
        const float at = (ndc * 0.5f + 0.5f) * static_cast<float>(size) + static_cast<float>(margin);
        return static_cast<int>(std::clamp(margin < 0 ? std::floor(at) : std::ceil(at), 0.0f, static_cast<float>(size)));
    };
    const int x0 = edge(rect.lo.x, w, -2), x1 = edge(rect.hi.x, w, 2), y0 = edge(-rect.hi.y, h, -2), y1 = edge(-rect.lo.y, h, 2);
    const std::uint32_t instance = index < ray_objects_.size() ? ray_scene_.instance_of(ray_objects_[index]) : RayScene::kNoInstance;
    if (instance == RayScene::kNoInstance) {
        const float none[4] = {0.0f, 0.0f, 0.0f, -1.0f};
        ctx->ClearRenderTargetView(crystal_light_.rtv.Get(), none);
    }

    const CrystalQuality q = crystal_quality(params.crystal, params.crystal_moving, lens_ != nullptr);
    Vec2 shift, slide;
    if (lens_) {  // レンズの位置をずらした投影 (scene.hlsl の vslens)。ずれ方は物の真ん中の奥行きの区切りで決める
        const auto [first, count] = lens_slabs_of(*lens_, params, item);
        const DofLensSlab& slab = lens_->slabs[first + count / 2];
        shift = {slab.offset * lens_->at.x + lens_->jitter.x, slab.offset * lens_->at.y + lens_->jitter.y};
        slide = {slab.slope * lens_->at.x, slab.slope * lens_->at.y};
    }
    const CrystalView view = crystal_view(params.view_proj, params.eye, shift, slide);
    CrystalConstants c{};
    const auto put3 = [](float (&out)[3], Vec3 v) {
        out[0] = v.x;
        out[1] = v.y;
        out[2] = v.z;
    };
    put3(c.origin, view.origin);
    put3(c.dir, view.dir);
    put3(c.right, view.right);
    put3(c.up, view.up);
    c.root = instance == RayScene::kNoInstance ? 0u : ray_scene_.root_of(ray_objects_[index]);
    c.samples = static_cast<std::uint32_t>(q.samples);
    c.enough = static_cast<std::uint32_t>(q.enough);
    c.rays = static_cast<std::uint32_t>(q.rays);
    c.least = q.least;
    c.same = q.same;
    c.waves = q.waves ? 1u : 0u;
    c.size[0] = static_cast<float>(w);
    c.size[1] = static_cast<float>(h);
    c.pixel = 2.0f * length(view.right) / static_cast<float>(w);
    c.copy_size[0] = static_cast<float>(width_);
    c.copy_size[1] = static_cast<float>(height_);
    c.copy_pixel = 2.0f * length(view.right) / static_cast<float>(width_);
    c.copy_samples = static_cast<std::uint32_t>(msaa_);
    c.near_z = params.proj_near;
    c.far_z = params.proj_far;
    if (BackgroundConstants backdrop; background_constants(params, backdrop)) {
        c.backdrop = backdrop.opacity;
        c.backdrop_gain = std::isfinite(params.background.brightness) ? std::max(params.background.brightness, 0.0f) : 1.0f;
    }
    c.shift[0] = shift.x;
    c.shift[1] = shift.y;
    c.slide[0] = slide.x;
    c.slide[1] = slide.y;
    if (instance != RayScene::kNoInstance && x0 < x1 && y0 < y1) {
        c.corner[0] = static_cast<std::uint32_t>(x0);
        c.corner[1] = static_cast<std::uint32_t>(y0);
        c.area[0] = static_cast<std::uint32_t>(x1 - x0);
        c.area[1] = static_cast<std::uint32_t>(y1 - y0);
        ID3D11Buffer* cbs[3] = {crystal_scene_cb_.Get(), shadows_cb_.Get(), crystal_cb_.Get()};
        ctx->CSSetConstantBuffers(0, 2, cbs);
        ctx->CSSetConstantBuffers(kCrystalCb, 1, &cbs[2]);
        ID3D11SamplerState* samplers[3] = {env_sampler_.Get(), shadow_cmp_.Get(), point_clamp_.Get()};
        ctx->CSSetSamplers(0, 3, samplers);
        ID3D11ShaderResourceView* scene[4] = {env_srv_.Get(), shadow_srv_.Get(), copy_srv_.Get(), env_mirror_srv_.Get()};
        ctx->CSSetShaderResources(0, 4, scene);
        ID3D11ShaderResourceView* profiles = params.light_profiles.empty() ? nullptr : profile_srv_.Get();
        ctx->CSSetShaderResources(kProfileSrv, 1, &profiles);
        ID3D11Buffer* caustics_cb = caustics_ready_ ? caustics_cb_.Get() : nullptr;  // 中に見える面にも集光模様 (M2-37)
        ctx->CSSetConstantBuffers(kCausticsCb, 1, &caustics_cb);
        ID3D11ShaderResourceView* caustics[kCausticSrvs] = {caustics_ready_ ? caustic_map_srv_.Get() : nullptr,
                                                            caustics_ready_ ? caustic_depth_srv_.Get() : nullptr};
        ctx->CSSetShaderResources(kCausticSrvFirst, kCausticSrvs, caustics);
        bind_fog(ctx, true);
        ray_scene_.bind_compute(ctx);
        bind_effect_table(ctx);
        ID3D11ShaderResourceView* depth[2] = {msaa_ > 1 ? nullptr : crystal_depth_srv_.Get(), msaa_ > 1 ? crystal_depth_srv_.Get() : nullptr};
        ctx->CSSetShaderResources(kCrystalSrvFirst + 1, 2, depth);
        ID3D11UnorderedAccessView* uavs[2] = {crystal_light_uav_.Get(), crystal_next_uav_.Get()};
        ctx->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
        ctx->CSSetShader(crystal_cs_.Get(), nullptr, 0);
        // 1 度に渡す仕事が長くなりすぎないように、画素の番号で分ける
        const int count = crystal_pixels(x1 - x0, y1 - y0), bands = crystal_batches(count, q.samples);
        for (int i = 0; i < bands; ++i) {
            const auto edge_of = [&](int band) { return static_cast<std::uint32_t>(static_cast<std::int64_t>(count) * band / bands); };
            const std::uint32_t next[4] = {edge_of(i), 0, 0, 0};
            c.end = edge_of(i + 1);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(ctx->Map(crystal_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) break;
            std::memcpy(mapped.pData, &c, sizeof(c));
            ctx->Unmap(crystal_cb_.Get(), 0);
            ctx->UpdateSubresource(crystal_next_.Get(), 0, nullptr, next, 0, 0);
            ctx->Dispatch(std::min((c.end - next[0] + 63) / 64, kCrystalGroups), 1, 1);
            if (bands > 1) ctx->Flush();
        }
        uavs[0] = uavs[1] = nullptr;
        ctx->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
        ID3D11ShaderResourceView* none[kComputeSrvs] = {};
        ctx->CSSetShaderResources(0, kComputeSrvs, none);
        bind_effect_table(ctx, false);
        unbind_fog(ctx, true);
        ctx->CSSetShader(nullptr, nullptr, 0);
        ++report.crystals;
    }
    light = crystal_light_.srv.Get();
    ctx->PSSetShaderResources(kCrystalSrvFirst, 1, &light);
}

HRESULT Renderer::ensure_depth_copy() {
    if (crystal_depth_srv_) return S_OK;
    D3D11_TEXTURE2D_DESC td{};
    depth_->GetDesc(&td);
    HRESULT hr = device_->CreateTexture2D(&td, nullptr, &crystal_depth_);
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
    depth_srv_->GetDesc(&sv);
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(crystal_depth_.Get(), &sv, &crystal_depth_srv_);
    return hr;
}

// ---- クリスタルを通ったライトの光 (M2-37。集光模様と色の付いた影。docs/m2-crystal.md) ----

bool Renderer::ensure_caustics(int size, int count, std::wstring& error) {
    HRESULT hr = S_OK;
    if (!photon_cs_) {
        const std::shared_ptr<const CrystalBlobs> b = crystal_blobs_future().get();  // ensure_crystal の後なので、もうできている
        if (!b->caustic_error.empty()) {
            error = b->caustic_error;
            return false;
        }
        hr = device_->CreateVertexShader(b->splat_vs->GetBufferPointer(), b->splat_vs->GetBufferSize(), nullptr, &splat_vs_);
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(b->splat_ps->GetBufferPointer(), b->splat_ps->GetBufferSize(), nullptr, &splat_ps_);
        D3D11_BUFFER_DESC bd{};
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        bd.ByteWidth = sizeof(PhotonConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&bd, nullptr, &photons_cb_);
        bd.ByteWidth = sizeof(CausticsConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&bd, nullptr, &caustics_cb_);
        bd = {};
        bd.ByteWidth = kSplatStride * kSplatRoom;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = kSplatStride;
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&bd, nullptr, &splats_);
        if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(splats_.Get(), nullptr, &splats_uav_);
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(splats_.Get(), nullptr, &splats_srv_);
        bd = {};
        bd.ByteWidth = 16;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS | D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&bd, nullptr, &splat_args_);
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
        ud.Format = DXGI_FORMAT_R32_TYPELESS;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = 4;
        ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(splat_args_.Get(), &ud, &splat_args_uav_);
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->photon_cs->GetBufferPointer(), b->photon_cs->GetBufferSize(), nullptr, &photon_cs_);
    }
    if (SUCCEEDED(hr) && (caustic_size_ != size || static_cast<int>(caustic_rtv_.size()) < count)) {
        caustic_key_.clear();
        caustic_rtv_.clear();
        caustic_dsv_.clear();
        // 小さな値を何千回も足すので、半精度では足した分が丸めで消える (明るい所が暗く、描くたびに少し違う絵になる)
        constexpr UINT need = D3D11_FORMAT_SUPPORT_RENDER_TARGET | D3D11_FORMAT_SUPPORT_BLENDABLE | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE;
        UINT support = 0;
        const bool full = SUCCEEDED(device_->CheckFormatSupport(DXGI_FORMAT_R32G32B32A32_FLOAT, &support)) && (support & need) == need;  // 混ぜられない GPU だけ半精度
        const DXGI_FORMAT format = full ? DXGI_FORMAT_R32G32B32A32_FLOAT : kColorFormat;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = static_cast<UINT>(size);
        td.MipLevels = 1;
        td.ArraySize = static_cast<UINT>(count);
        td.SampleDesc.Count = 1;
        td.Format = format;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        hr = device_->CreateTexture2D(&td, nullptr, &caustic_map_);
        td.Format = DXGI_FORMAT_R32_TYPELESS;
        td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        if (SUCCEEDED(hr)) hr = device_->CreateTexture2D(&td, nullptr, &caustic_depth_);
        // 1 枚でも配列として読む (シェーダは Texture2DArray)
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        sv.Texture2DArray.MipLevels = 1;
        sv.Texture2DArray.ArraySize = static_cast<UINT>(count);
        sv.Format = format;
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(caustic_map_.Get(), &sv, &caustic_map_srv_);
        sv.Format = DXGI_FORMAT_R32_FLOAT;
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(caustic_depth_.Get(), &sv, &caustic_depth_srv_);
        for (int i = 0; SUCCEEDED(hr) && i < count; ++i) {
            D3D11_RENDER_TARGET_VIEW_DESC rd{};
            rd.Format = format;
            rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
            rd.Texture2DArray.FirstArraySlice = static_cast<UINT>(i);
            rd.Texture2DArray.ArraySize = 1;
            hr = device_->CreateRenderTargetView(caustic_map_.Get(), &rd, &caustic_rtv_.emplace_back());
            D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
            dd.Format = kDepthFormat;
            dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
            dd.Texture2DArray.FirstArraySlice = static_cast<UINT>(i);
            dd.Texture2DArray.ArraySize = 1;
            if (SUCCEEDED(hr)) hr = device_->CreateDepthStencilView(caustic_depth_.Get(), &dd, &caustic_dsv_.emplace_back());
        }
        caustic_size_ = size;
    }
    if (FAILED(hr)) {
        error = hr_text(L"クリスタルを通った光の絵の準備に失敗", hr);
        release_caustics();
        return false;
    }
    return true;
}

void Renderer::release_caustics() {
    photon_cs_.Reset();
    splat_vs_.Reset();
    splat_ps_.Reset();
    photons_cb_.Reset();
    caustics_cb_.Reset();
    splats_.Reset();
    splats_uav_.Reset();
    splats_srv_.Reset();
    splat_args_.Reset();
    splat_args_uav_.Reset();
    caustic_map_.Reset();
    caustic_map_srv_.Reset();
    caustic_depth_.Reset();
    caustic_depth_srv_.Reset();
    caustic_rtv_.clear();
    caustic_dsv_.clear();
    caustic_size_ = 0;
    caustic_key_.clear();
    caustics_ready_ = false;
}

// ライトから見た、ガラスでない面の奥行き (光を止める物と、影だけの物)
void Renderer::draw_caustic_depth(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const std::vector<MeshBuffer*>& buffers,
                                  const std::vector<ItemPlan>& plans, const FrameParams& params, std::size_t index) {
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, caustic_dsv_[index].Get());
    ctx->ClearDepthStencilView(caustic_dsv_[index].Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
    ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
    ctx->RSSetState(rs_shadow_.Get());
    ctx->IASetInputLayout(layout_.Get());
    ctx->PSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer* cb = shadow_pass_cb_.Get();
    ctx->VSSetConstantBuffers(0, 1, &cb);
    ctx->PSSetConstantBuffers(0, 1, &cb);
    const Mat4& view_proj = params.caustics[index].frame.view_proj;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const DrawItem& item = items[i];
        const MeshBuffer* mb = buffers[i];
        const ItemPlan& plan = plans[i];
        if (!mb || (item.shadow_slices == 0 && !item.shadow_only)) continue;
        ShadowPassConstants sc{};
        copy_matrix(sc.slice_world_view_proj, view_proj * item.world);
        put_deforms(item, sc.deforms, sc.deform_count, sc.deform_eps);
        put_deform_space(item, sc.deform_space, sc.deform_in_group);
        sc.proj_inv_planar = item.projection.inv_planar;
        sc.proj_inv_box = item.projection.inv_box;
        sc.proj_center[0] = item.projection.center.x;
        sc.proj_center[1] = item.projection.center.y;
        sc.proj_center[2] = item.projection.center.z;
        sc.copy_count = bind_copies(ctx, item, view_proj * item.world);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(shadow_pass_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) continue;
        std::memcpy(mapped.pData, &sc, sizeof(sc));
        ctx->Unmap(shadow_pass_cb_.Get(), 0);
        // 影の絵 (draw_shadow_maps) と同じ描き方で、ガラスの範囲だけを除く
        const auto set_mask = [&](const SegmentState& state) {
            const bool mask = state.clip && bind_textures(ctx, state.textures, params);
            ctx->VSSetShader(mask ? shadow_mask_vs_.Get() : shadow_vs_.Get(), nullptr, 0);
            ctx->PSSetShader(mask ? shadow_mask_ps_.Get() : nullptr, nullptr, 0);
        };
        set_mask(SegmentState{});
        if (!plan.refract && !plan.any_hidden && !plan.any_clip) {
            draw_mesh(ctx, *mb, std::numeric_limits<UINT>::max());
            continue;
        }
        bind_mesh(ctx, *mb);
        for (const DrawSegment& seg : plan.segments) {
            if (seg.state.refract) continue;
            set_mask(seg.state);
            draw_segment(ctx, *mb, seg);
        }
        const UINT total = mb->ib ? mb->index_count : mb->count;
        if (plan.limit >= total) continue;
        if (plan.letters_by_slot) {  // 半透明の文字
            ctx->IASetIndexBuffer(mb->letters_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
            for (std::size_t k = 0; k < mb->letters_start.size(); ++k) {
                for_letter_groups(*mb, plan, k, [&](UINT first, UINT n, const SegmentState& state) {
                    if (state.refract) return;
                    set_mask(state);
                    draw(ctx, n, first, true);
                });
            }
        } else if (!plan.refract) {
            set_mask(SegmentState{});
            draw(ctx, total - plan.limit, plan.limit, false);
        }
    }
    copies_ = 1;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
}

void Renderer::draw_caustics(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const std::vector<MeshBuffer*>& buffers,
                             const std::vector<ItemPlan>& plans, const FrameParams& params, RenderReport& report) {
    const std::size_t count = std::min(params.caustics.size(), kMaxCaustics);
    const CausticQuality q = caustic_quality(params.crystal, params.crystal_moving, static_cast<int>(count));
    if (!ensure_caustics(q.map, static_cast<int>(count), report.caustic_error)) return;
    const auto size = static_cast<float>(q.map);
    std::vector<PhotonConstants> photons;
    CausticsConstants views{};
    const bool floors = std::any_of(items.begin(), items.end(), [](const DrawItem& it) { return it.shadow_only; });
    for (std::size_t i = 0; i < count; ++i) {
        const SceneCaustics& c = params.caustics[i];
        const CausticFrame& f = c.frame;
        const auto light = static_cast<std::size_t>(std::clamp(c.light, 0, kMaxSceneLights - 1));
        if (light >= params.lights.size()) return;
        const auto put3 = [](float (&out)[3], Vec3 v) {
            out[0] = v.x;
            out[1] = v.y;
            out[2] = v.z;
        };
        PhotonConstants& p = photons.emplace_back();
        put3(p.origin, f.origin);
        put3(p.dir, f.dir);
        put3(p.right, f.right);
        put3(p.up, f.up);
        p.ortho = f.ortho ? 1u : 0u;
        p.light = static_cast<std::uint32_t>(light);
        p.rays = static_cast<std::uint32_t>(q.rays);
        p.least = q.least;
        copy_matrix(p.view_proj, f.view_proj);
        const CausticGrid grid = caustic_grid(f, q.photons);
        p.grid[0] = static_cast<std::uint32_t>(grid.x);
        p.grid[1] = static_cast<std::uint32_t>(grid.y);
        p.lo[0] = f.lo.x;
        p.lo[1] = f.lo.y;
        p.cell[0] = (f.hi.x - f.lo.x) / static_cast<float>(std::max(grid.x, 1));
        p.cell[1] = (f.hi.y - f.lo.y) / static_cast<float>(std::max(grid.y, 1));
        p.size = size;
        p.slice = static_cast<std::uint32_t>(i);
        p.room = kSplatRoom;
        p.radius = std::max(params.lights[light].source_radius, 0.0f);
        p.near_z = f.near_z;
        p.far_z = f.far_z;
        p.texel = 2.0f * std::max(length(f.right), length(f.up)) / size;
        p.floors = floors ? 1u : 0u;
        CausticsConstants::View& v = views.views[i];
        copy_matrix(v.mat, f.view_proj);
        v.texel = p.texel;
        v.strength = std::isfinite(c.strength) ? std::max(c.strength, 0.0f) : 1.0f;
        v.ortho = p.ortho;
        views.of[light] = static_cast<std::uint32_t>(i + 1);
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(caustics_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memcpy(mapped.pData, &views, sizeof(views));
    ctx->Unmap(caustics_cb_.Get(), 0);

    // 同じ場面なら、前の絵のまま使う (カメラだけ動く・環境や強さを調整しているとき)
    std::vector<unsigned char> key;
    const auto add_bytes = [&key](const void* data, std::size_t bytes) {
        const auto* b = static_cast<const unsigned char*>(data);
        key.insert(key.end(), b, b + bytes);
    };
    add_bytes(photons.data(), photons.size() * sizeof(PhotonConstants));
    for (std::size_t i = 0; i < count; ++i) {
        // 絵の値は届く光の割合なので、ライトの色・強さ・減衰・影の暗さは変わってもよい
        SceneLight shape = params.lights[photons[i].light];
        const int profile = shape.profile;
        shape.radiance = {};
        shape.falloff = shape.profile = shape.shadow_first = 0;
        shape.radius = shape.falloff_distance = shape.shadow_darkness = 0.0f;
        const GpuLight light = to_gpu(shape);
        add_bytes(&light, sizeof(light));
        if (profile >= 0 && profile < static_cast<int>(params.light_profiles.size())) {
            add_bytes(&params.light_profiles[static_cast<std::size_t>(profile)].id, sizeof(std::uint64_t));
        }
    }
    bool reusable = true;
    // 文字の効果の組は、初めて使う所で中身を、次からは何番目に出てきたかだけを入れる (effect_sets_ の番号は、同じ場面でも変わりうる)
    std::vector<std::uint32_t> seen_effects(effect_sets_.size(), 0);
    std::uint32_t effects_count = 0;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const DrawItem& item = items[i];
        if (!buffers[i]) continue;
        // 画像で切り抜く範囲がある物は、画像で光の通り方が変わるので使い回さない
        if (plans[i].any_clip) reusable = false;
        const std::uint32_t flags = (item.shadow_slices != 0 ? 1u : 0u) | (item.shadow_only ? 2u : 0u);
        ShadowPassConstants shape{};
        copy_matrix(shape.slice_world_view_proj, item.world);
        put_deforms(item, shape.deforms, shape.deform_count, shape.deform_eps);
        put_deform_space(item, shape.deform_space, shape.deform_in_group);
        add_bytes(&buffers[i]->serial, sizeof(buffers[i]->serial));
        add_bytes(&flags, sizeof(flags));
        add_bytes(&shape, sizeof(shape));
        const std::uint64_t copies = item.copies ? item.copies->serial : 0;
        add_bytes(&copies, sizeof(copies));
        std::uint32_t& effects = seen_effects[plans[i].effects];
        const bool first = effects == 0;
        if (first) effects = ++effects_count;
        add_bytes(&effects, sizeof(effects));
        if (first) {
            const std::span<const std::byte> bytes = lasting_effects(plans[i]);
            add_bytes(bytes.data(), bytes.size());
        }
    }
    add_bytes(ray_materials_.data(), ray_materials_.size());
    report.caustics = static_cast<int>(count);
    caustics_ready_ = true;
    if (reusable && key == caustic_key_) return;
    caustic_key_ = reusable ? std::move(key) : std::vector<unsigned char>{};
    report.caustics_drawn = static_cast<int>(count);

    ID3D11ShaderResourceView* no_srvs[kCausticSrvs] = {};
    ctx->PSSetShaderResources(kCausticSrvFirst, kCausticSrvs, no_srvs);  // 書き込む前に外す
    const D3D11_VIEWPORT vp{0.0f, 0.0f, size, size, 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    for (std::size_t i = 0; i < count; ++i) draw_caustic_depth(ctx, items, buffers, plans, params, i);

    // 束を飛ばし、落ちた点を絵に足す
    ctx->OMSetBlendState(blend_additive_.Get(), nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(ds_off_.Get(), 0);
    ctx->RSSetState(rs_post_.Get());
    ctx->IASetInputLayout(nullptr);
    ctx->VSSetShader(splat_vs_.Get(), nullptr, 0);
    ctx->PSSetShader(splat_ps_.Get(), nullptr, 0);
    ctx->CSSetShader(photon_cs_.Get(), nullptr, 0);
    ID3D11Buffer* scene_cb = crystal_scene_cb_.Get();
    ctx->CSSetConstantBuffers(0, 1, &scene_cb);
    ID3D11Buffer* photons_cb = photons_cb_.Get();
    ctx->CSSetConstantBuffers(kPhotonsCb, 1, &photons_cb);
    ctx->VSSetConstantBuffers(kPhotonsCb, 1, &photons_cb);
    ID3D11SamplerState* samplers[3] = {env_sampler_.Get(), nullptr, point_clamp_.Get()};
    ctx->CSSetSamplers(0, 3, samplers);
    ID3D11ShaderResourceView* profiles = params.light_profiles.empty() ? nullptr : profile_srv_.Get();
    ctx->CSSetShaderResources(kProfileSrv, 1, &profiles);
    ray_scene_.bind_compute(ctx);
    bind_effect_table(ctx);
    ID3D11ShaderResourceView* depth = caustic_depth_srv_.Get();
    ctx->CSSetShaderResources(kCausticSrvFirst + 1, 1, &depth);
    for (std::size_t i = 0; i < count; ++i) {
        PhotonConstants& p = photons[i];
        const float none[4] = {};
        ctx->ClearRenderTargetView(caustic_rtv_[i].Get(), none);
        ID3D11RenderTargetView* rtv = caustic_rtv_[i].Get();
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        const UINT total = p.grid[0] * p.grid[1];
        for (UINT first = 0; first < total; first += kPhotonBatch) {
            p.first = first;
            p.count = std::min(total - first, kPhotonBatch);
            if (FAILED(ctx->Map(photons_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) break;
            std::memcpy(mapped.pData, &p, sizeof(p));
            ctx->Unmap(photons_cb_.Get(), 0);
            const UINT args[4] = {0, 1, 0, 0};
            ctx->UpdateSubresource(splat_args_.Get(), 0, nullptr, args, 0, 0);
            ID3D11UnorderedAccessView* uavs[2] = {splats_uav_.Get(), splat_args_uav_.Get()};
            const UINT keep[2] = {static_cast<UINT>(-1), static_cast<UINT>(-1)};
            ctx->CSSetUnorderedAccessViews(0, 2, uavs, keep);
            ctx->Dispatch((p.count + kPhotonGroup - 1) / kPhotonGroup, 1, 1);
            uavs[0] = uavs[1] = nullptr;
            ctx->CSSetUnorderedAccessViews(0, 2, uavs, keep);
            ID3D11ShaderResourceView* points = splats_srv_.Get();
            ctx->VSSetShaderResources(kSplatSrv, 1, &points);
            ctx->DrawInstancedIndirect(splat_args_.Get(), 0);
            points = nullptr;
            ctx->VSSetShaderResources(kSplatSrv, 1, &points);
            if (total > kPhotonBatch) ctx->Flush();  // 1 度に渡す仕事が長くなりすぎないように
        }
    }
    ctx->CSSetShader(nullptr, nullptr, 0);
    ID3D11ShaderResourceView* none[1 + kRaySrvs] = {};
    ctx->CSSetShaderResources(kProfileSrv, 1 + kRaySrvs, none);
    ctx->CSSetShaderResources(kCausticSrvFirst + 1, 1, none);
    bind_effect_table(ctx, false);
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
}

}  // namespace text3d::win
