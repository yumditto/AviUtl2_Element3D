// 描画 (Renderer) の被写界深度: 1 枚の絵をぼかす描き方と、レンズの位置を変えて何回も描く高品質 (レイトレーシングの平均も同じ道) (docs/code-map.md)
#include "renderer_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <limits>

#include "renderer_shaders.hpp"
#include "text3d/depth_of_field.hpp"
#include "text3d/ray_sampling.hpp"

namespace text3d::win {

namespace {

// レイトレーシング: GPU に 1 度に渡す仕事の長さの目安 (Windows は 2 秒を超えた仕事を止める)、分ける数 (縦横それぞれ) の上限、
// フレームの最初の 1 回の下限 (前のフレームが軽くても、急に重いシーンになることがある)、先に積んでおく仕事の長さ
constexpr double kRayTileMs = 40.0;
constexpr int kRayTilesMax = 8;
constexpr int kRayTilesFirst = 4;
constexpr double kRayAheadMs = 60.0;

}  // namespace

static_assert(sizeof(Renderer::DofConstants) == 112, "dof.hlsl の cbuffer Dof と合わせる");

// 被写界深度のテクスチャ (dof_ の並び)。層は段々に縮めた絵 (ミップ) を持つ
enum DofTexture : std::size_t {
    kDofFarColor,
    kDofFarData,
    kDofNearColor,
    kDofNearData,
    kDofFocus,
    kDofFarBlur,
    kDofRest,
    kDofRestWeight,
    kDofTile1,
    kDofTile2,
    kDofNearBlur,
    kDofNearCover,
    kDofTextures
};

bool Renderer::ensure_dof(UINT layer_w, UINT layer_h, UINT tile_w, UINT tile_h, RenderReport& report) {
    if (dof_.size() == kDofTextures && dof_[0].width == layer_w && dof_[0].height == layer_h && dof_[kDofTile1].width == tile_w &&
        dof_[kDofTile1].height == tile_h && dof_sharp_.width == width_ && dof_sharp_.height == height_) {
        return true;
    }
    dof_.clear();
    dof_sharp_ = BloomLevel{};
    struct Format {
        DXGI_FORMAT format;
        bool mips;
    };
    static constexpr DXGI_FORMAT kData = DXGI_FORMAT_R16G16B16A16_FLOAT, kWeights = DXGI_FORMAT_R16G16_FLOAT, kOne = DXGI_FORMAT_R16_FLOAT;
    static constexpr Format kFormats[kDofTextures] = {
        {kColorFormat, true}, {kData, true}, {kColorFormat, true}, {kData, true}, {kColorFormat, false}, {kColorFormat, false},
        {kColorFormat, true}, {kWeights, true}, {kOne, false}, {kOne, false}, {kColorFormat, false}, {kOne, false}};
    HRESULT hr = S_OK;
    for (std::size_t i = 0; i < kDofTextures && SUCCEEDED(hr); ++i) {
        const bool tile = i == kDofTile1 || i == kDofTile2;
        BloomLevel lv;
        hr = create_level(tile ? tile_w : layer_w, tile ? tile_h : layer_h, kFormats[i].format, lv,
                          kFormats[i].mips ? static_cast<UINT>(kDofMips) : 1u);
        dof_.push_back(std::move(lv));
    }
    if (SUCCEEDED(hr)) hr = create_level(width_, height_, kColorFormat, dof_sharp_);
    if (FAILED(hr)) {
        report.error = hr_text(L"被写界深度用テクスチャの作成に失敗", hr);
        dof_.clear();
        dof_sharp_ = BloomLevel{};
        return false;
    }
    report.resources_recreated = true;
    return true;
}

// 被写界深度 (core の apply_depth_of_field と同じ手順)。resolved_ をぼかした画像に置き換える
void Renderer::run_dof(ID3D11DeviceContext* ctx, const FrameParams& params, const DofParams& dp, const DofLensView* view, RenderReport& report) {
    if (!dof_enabled(dp) || !depth_srv_) return;
    const int factor = dof_downsample_factor(ssaa_);
    const int sw = dof_small_size(static_cast<int>(width_), factor), sh = dof_small_size(static_cast<int>(height_), factor);
    const UINT lw = static_cast<UINT>(dof_layer_size(sw)), lh = static_cast<UINT>(dof_layer_size(sh));
    const UINT tw = static_cast<UINT>((sw + kDofTile - 1) / kDofTile), th = static_cast<UINT>((sh + kDofTile - 1) / kDofTile);
    if (!ensure_dof(lw, lh, tw, th, report)) return;
    const int ms = msaa_ > 1 ? 1 : 0;
    DofConstants c{};
    c.full_size[0] = static_cast<float>(width_);
    c.full_size[1] = static_cast<float>(height_);
    c.small_size[0] = c.full_size[0] / static_cast<float>(factor);
    c.small_size[1] = c.full_size[1] / static_cast<float>(factor);
    c.layer_size[0] = static_cast<float>(lw);
    c.layer_size[1] = static_cast<float>(lh);
    c.near_z = params.proj_near;
    c.far_z = params.proj_far;
    c.focus_z = params.dof_focus_z;
    c.blur = dp.blur;
    c.focus_range = dp.focus_range;
    c.falloff = dp.falloff;
    c.lens = dp.lens;
    c.near_scale = dp.near_scale;
    c.limit = dp.limit;
    c.empty_radius = dof_empty_radius(params.dof_focus_z, dp);
    c.rim = view ? 0.0f : std::clamp(dp.shape.rim, -1.0f, 1.0f);
    c.max_rings = std::clamp(dp.rings, 2, kDofMaxRings);
    c.sharp = dp.sharp;
    c.soft = dp.soft;
    c.max_alpha = dp.max_alpha;
    c.favor_small = dp.favor_small ? 1u : 0u;
    c.to_small = static_cast<float>(ssaa_) / static_cast<float>(factor);
    c.factor = static_cast<std::uint32_t>(factor);
    c.span = static_cast<std::int32_t>(std::ceil((dof_max_radius(dp) * c.to_small + 1.0f) / static_cast<float>(kDofTile))) + 1;
    BackgroundConstants unused;
    c.backdrop = background_constants(params, unused) ? 1u : 0u;
    auto upload = [&](float dx, float dy) {
        c.dir[0] = dx;
        c.dir[1] = dy;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(dof_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
        std::memcpy(mapped.pData, &c, sizeof(c));
        ctx->Unmap(dof_cb_.Get(), 0);
        return true;
    };
    if (!upload(1.0f, 0.0f)) return;
    {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(dof_kernel_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
        float* out = static_cast<float*>(mapped.pData);
        for (const DofPoint& k : view ? view->points : dof_shape_points(dp.shape)) {
            const float v[4] = {k.x, k.y, k.weight, 0.0f};
            std::memcpy(out, v, sizeof(v));
            out += 4;
        }
        ctx->Unmap(dof_kernel_cb_.Get(), 0);
    }

    // 元の画像をコピー (読みながら resolved_ へ書くため)
    ctx->CopyResource(dof_sharp_.tex.Get(), resolved_.Get());

    begin_glow_passes(ctx);
    ID3D11Buffer* cbs[2] = {dof_cb_.Get(), dof_kernel_cb_.Get()};
    ctx->PSSetConstantBuffers(0, 2, cbs);
    // 読む絵 (dof.hlsl の t0〜t12) と書く絵を付けて 1 回描く。使わない所は空にする (書く絵を同時に読まないように)
    constexpr UINT kSlots = 13;
    struct Input {
        UINT slot;
        ID3D11ShaderResourceView* srv;
    };
    const auto srv = [&](DofTexture t) { return dof_[t].srv.Get(); };
    const auto rtv = [&](DofTexture t) { return dof_[t].rtv.Get(); };
    auto pass = [&](ID3D11PixelShader* ps, std::initializer_list<ID3D11RenderTargetView*> targets, UINT w, UINT h,
                    std::initializer_list<Input> inputs) {
        ID3D11ShaderResourceView* srvs[kSlots] = {};
        ctx->PSSetShaderResources(0, kSlots, srvs);
        ctx->OMSetRenderTargets(static_cast<UINT>(targets.size()), targets.begin(), nullptr);
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
        ctx->RSSetViewports(1, &vp);
        for (const Input& in : inputs) srvs[in.slot] = in.srv;
        ctx->PSSetShaderResources(0, kSlots, srvs);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->Draw(3, 0);
    };
    const auto make_mips = [&](std::initializer_list<DofTexture> textures) {
        ID3D11RenderTargetView* none[5] = {};
        ctx->OMSetRenderTargets(5, none, nullptr);
        for (const DofTexture t : textures) ctx->GenerateMips(srv(t));
    };
    pass(dof_split_ps_[ms].Get(), {rtv(kDofFarColor), rtv(kDofFarData), rtv(kDofNearColor), rtv(kDofNearData), rtv(kDofFocus)}, lw, lh,
         {{0, dof_sharp_.srv.Get()}, {1, depth_srv_.Get()}});
    make_mips({kDofFarColor, kDofFarData, kDofNearColor, kDofNearData});
    pass(dof_far_ps_.Get(), {rtv(kDofFarBlur), rtv(kDofRest), rtv(kDofRestWeight)}, lw, lh,
         {{2, srv(kDofFarColor)}, {3, srv(kDofFarData)}, {5, srv(kDofNearData)}, {6, srv(kDofFocus)}});
    make_mips({kDofRest, kDofRestWeight});
    pass(dof_tile_ps_.Get(), {rtv(kDofTile1)}, tw, th, {{5, srv(kDofNearData)}});
    pass(dof_spread_ps_.Get(), {rtv(kDofTile2)}, tw, th, {{10, srv(kDofTile1)}});
    if (upload(0.0f, 1.0f)) {
        pass(dof_spread_ps_.Get(), {rtv(kDofTile1)}, tw, th, {{10, srv(kDofTile2)}});
        pass(dof_near_ps_.Get(), {rtv(kDofNearBlur), rtv(kDofNearCover)}, lw, lh,
             {{4, srv(kDofNearColor)}, {5, srv(kDofNearData)}, {10, srv(kDofTile1)}});
        pass(dof_apply_ps_[ms].Get(), {resolved_rtv_.Get()}, width_, height_,
             {{0, dof_sharp_.srv.Get()}, {1, depth_srv_.Get()}, {7, srv(kDofFarBlur)}, {8, srv(kDofRest)}, {9, srv(kDofRestWeight)},
              {11, srv(kDofNearBlur)}, {12, srv(kDofNearCover)}});
    }
    ID3D11ShaderResourceView* none[kSlots] = {};
    ctx->PSSetShaderResources(0, kSlots, none);
    end_glow_passes(ctx);
}

// ---- 被写界深度の高品質 (M2-25d) ----

bool Renderer::ensure_lens(RenderReport& report) {
    HRESULT hr = S_OK;
    if (!lens_cb_) {
        const LensBlobs& b = lens_blobs();
        if (!b.error.empty()) {
            report.error = b.error;
            return false;
        }
        hr = device_->CreateVertexShader(b.vs->GetBufferPointer(), b.vs->GetBufferSize(), nullptr, &lens_vs_);
        if (SUCCEEDED(hr)) hr = device_->CreateInputLayout(kVertexElements, static_cast<UINT>(std::size(kVertexElements)),
                                                           b.vs->GetBufferPointer(), b.vs->GetBufferSize(), &lens_layout_);
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(b.add_ps->GetBufferPointer(), b.add_ps->GetBufferSize(), nullptr, &dof_add_ps_);
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(b.mean_ps->GetBufferPointer(), b.mean_ps->GetBufferSize(), nullptr, &dof_mean_ps_);
        D3D11_BLEND_DESC bd{};
        D3D11_RENDER_TARGET_BLEND_DESC& rt = bd.RenderTarget[0];
        rt.BlendEnable = TRUE;
        rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_BLEND_FACTOR;
        rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_ONE;
        rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (SUCCEEDED(hr)) hr = device_->CreateBlendState(&bd, &blend_weighted_);
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cb.ByteWidth = sizeof(LensConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &lens_cb_);
    }
    if (SUCCEEDED(hr) && (!lens_sum_.tex || lens_sum_.width != width_ || lens_sum_.height != height_)) {
        lens_sum_ = BloomLevel{};
        // 何十枚も足すので 32 ビット (16 ビットだと丸めの差が積もって縞になる)。混ぜられない GPU だけ 16 ビット
        UINT support = 0;
        const bool wide = SUCCEEDED(device_->CheckFormatSupport(DXGI_FORMAT_R32G32B32A32_FLOAT, &support)) &&
                          (support & D3D11_FORMAT_SUPPORT_BLENDABLE) != 0;
        hr = create_level(width_, height_, wide ? DXGI_FORMAT_R32G32B32A32_FLOAT : kColorFormat, lens_sum_);
        report.resources_recreated = true;
    }
    if (FAILED(hr)) {
        report.error = hr_text(L"被写界深度 (高品質) の準備に失敗", hr);
        lens_cb_.Reset();
        lens_sum_ = BloomLevel{};
        return false;
    }
    return true;
}

ScreenRect Renderer::item_rect(const FrameParams& params, const Bounds& bounds, float reach) const {
    ScreenRect r = screen_rect(params.view_proj, bounds, reach);
    if (lens_) {
        const float x = std::abs(lens_->at.x) * lens_->reach + std::abs(lens_->jitter.x);
        const float y = std::abs(lens_->at.y) * lens_->reach + std::abs(lens_->jitter.y);
        r.lo = {r.lo.x - x, r.lo.y - y};
        r.hi = {r.hi.x + x, r.hi.y + y};
    }
    return r;
}

std::pair<UINT, UINT> Renderer::lens_slabs_of(const LensDraw& lens, const FrameParams& params, const DrawItem& item) {
    const UINT all = static_cast<UINT>(lens.slabs.size());
    float lo = std::numeric_limits<float>::infinity(), hi = 0.0f;
    for (int i = 0; i < 8; ++i) {
        const Bounds& b = item.bounds;
        const Vec4 c = params.view_proj * Vec4{(i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z, 1.0f};
        if (!std::isfinite(c.w)) return {0u, all};
        lo = std::min(lo, c.w);
        hi = std::max(hi, c.w);
    }
    const float margin = 1e-3f * std::max(hi, 1.0f);  // 頂点シェーダの計算との丸めの差
    UINT first = 0, last = all - 1;
    while (first < last && lens.slabs[first].to < lo - margin) ++first;
    while (last > first && lens.slabs[last].from > hi + margin) --last;
    return {first, last - first + 1};
}

// レンズの区切りごとに描いて、重みを掛けて足し、resolved_ に平均を書く。深度は最後に描く真ん中の絵のものが残る。
// レイトレーシング (M2-34) も、光線の向きを変えながら同じように平均する (ぼけが無ければレンズの位置は真ん中のまま、縁だけずらす)
void Renderer::draw_lens_views(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const FrameParams& params,
                               const std::vector<MeshBuffer*>& buffers, const std::vector<ItemPlan>& plans, bool shadows,
                               bool refraction, RenderReport& report) {
    const bool rays = ray_traced(params), blurred = dof_max_radius(params.dof) >= 1.0f;
    const int passes = std::clamp(params.ray_passes, 1, kMaxRayPasses);
    std::vector<DofLensView> views;
    if (blurred) {
        views = dof_lens_views(params.dof.shape, rays ? dof_ray_lens_count(passes) : params.dof_views);
        const std::size_t lens = views.size(), repeat = rays ? std::max<std::size_t>(static_cast<std::size_t>(passes) / lens, 1) : 1;
        for (DofLensView& v : views) v.weight /= static_cast<float>(repeat);
        views.reserve(lens * repeat);
        for (std::size_t i = lens; i < lens * repeat; ++i) views.push_back(views[i - lens]);
    } else {
        views.resize(static_cast<std::size_t>(passes));
        for (int i = 0; i < passes; ++i) {
            views[static_cast<std::size_t>(i)].jitter = ray_pixel_offset(i, passes);
            views[static_cast<std::size_t>(i)].weight = 1.0f / static_cast<float>(passes);
        }
    }
    // 出力の 1 px は、クリップ座標で 2 ÷ 出力の大きさ (上が正)
    const float px = 2.0f * static_cast<float>(ssaa_) / static_cast<float>(width_), py = -2.0f * static_cast<float>(ssaa_) / static_cast<float>(height_);
    LensDraw draw;
    draw.slabs = blurred ? dof_lens_slabs(params.dof_focus_z, params.dof) : std::vector<DofLensSlab>{{0.0f, 1e9f, 0.0f, 0.0f}};
    draw.reach = blurred ? dof_max_radius(params.dof) : 0.0f;
    for (const DofLensView& v : views) {
        draw.margin.x = std::max(draw.margin.x, (std::abs(v.at.x) * draw.reach * 1.05f + std::abs(v.jitter.x)) * std::abs(px));
        draw.margin.y = std::max(draw.margin.y, (std::abs(v.at.y) * draw.reach * 1.05f + std::abs(v.jitter.y)) * std::abs(py));
    }
    LensConstants c{};
    for (std::size_t i = 0; i < draw.slabs.size() && i < kDofMaxLensSlabs; ++i) {
        const DofLensSlab& s = draw.slabs[i];
        // 隣の区切りとの間に、丸めの差で画素のすき間ができないように少し重ねる
        c.slabs[i][0] = s.from * (1.0f - 3e-5f);
        c.slabs[i][1] = std::min(s.to * (1.0f + 3e-5f), 1e9f);
        c.slabs[i][2] = s.offset;
        c.slabs[i][3] = s.slope;
    }
    // 全画面の 1 回: 今の絵を足す / 足した絵を書き戻す
    const auto pass = [&](ID3D11PixelShader* ps, ID3D11ShaderResourceView* from, ID3D11RenderTargetView* to, ID3D11BlendState* blend, float weight) {
        begin_glow_passes(ctx);
        ctx->OMSetRenderTargets(1, &to, nullptr);
        const float factor[4] = {weight, weight, weight, weight};
        ctx->OMSetBlendState(blend, factor, 0xffffffff);
        const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
        ctx->RSSetViewports(1, &vp);
        ctx->PSSetShaderResources(0, 1, &from);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->Draw(3, 0);
        end_glow_passes(ctx);
    };
    const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    ctx->ClearRenderTargetView(lens_sum_.rtv.Get(), clear);
    lens_ = &draw;
    RayPass ray;
    ray.passes = static_cast<int>(views.size());
    std::size_t ahead = 1;  // GPU へ先に積んでおく回数
    if (rays) ray_ = &ray;
    // 粒が消えた画素を早く終える (M2-36): checks の回の後に見て、終えた画素は次の回から描かない。
    // 被写界深度があるときは使わない (ぼけた光の粒は、レンズの位置によって初めて届くので、途中では終わったかが分からない)
    std::vector<RayCheck> checks = rays && !blurred ? ray_checks(ray.passes) : std::vector<RayCheck>{};
    if (!checks.empty() && !ensure_ray_stop(checks.size(), report.ray_error)) checks.clear();  // 作れなければ全部の画素を最後まで
    std::size_t checked = 0;
    float added = 0.0f, first = 0.0f;  // 今までに足した重み、そのうち前に見たときまでの分
    if (!checks.empty()) ctx->ClearRenderTargetView(ray_stop_[0].rtv.Get(), clear);
    const double all_pixels = static_cast<double>(width_) * static_cast<double>(height_);
    const auto count_of = [&](ID3D11Query* query, bool wait) {  // 数え終わっていなければ -1
        UINT64 n = 0;
        if (wait) wait_for_gpu(ctx, query);
        return ctx->GetData(query, &n, sizeof(n), wait ? 0 : D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK ? static_cast<double>(n) : -1.0;
    };
    for (std::size_t index = 0; index < views.size(); ++index) {
        const DofLensView& view = views[index];
        const auto t0 = std::chrono::steady_clock::now();
        ray.index = lens_view_ = static_cast<int>(index);
        ray.tiles = index == 0 ? std::max(ray_tiles_, kRayTilesFirst) : ray_tiles_;
        ray.bands = std::max(ray.tiles / 2, 1);
        ray.timed = rays && params.measure_gpu && index == 1;
        ray.hide = checked == 0 ? nullptr : ray_stop_[0].srv.Get();
        ray.hidden = checked > 0 && static_cast<int>(index) == checks[checked - 1].at ? ray_counts_[checked].Get() : nullptr;
        draw.at = {view.at.x * px, view.at.y * py};
        draw.jitter = {view.jitter.x * px, view.jitter.y * py};
        c.at[0] = draw.at.x;
        c.at[1] = draw.at.y;
        c.jitter[0] = draw.jitter.x;
        c.jitter[1] = draw.jitter.y;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(lens_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) continue;
        std::memcpy(mapped.pData, &c, sizeof(c));
        ctx->Unmap(lens_cb_.Get(), 0);
        if (rays && !put_ray_constants(ctx, params, ray)) continue;
        draw_view(ctx, items, params, buffers, plans, shadows, refraction, dof_view_params(params.dof, view), &view, report);
        if (checked > 0) {
            ray_stop_pass(ctx, ray_add_ps_.Get(), {resolved_srv_.Get(), nullptr, ray_stop_[0].srv.Get()}, lens_sum_.rtv.Get(),
                          blend_weighted_.Get(), view.weight, {});
        } else {
            pass(dof_add_ps_.Get(), resolved_srv_.Get(), lens_sum_.rtv.Get(), blend_weighted_.Get(), view.weight);
        }
        added += view.weight;
        const int drawn = static_cast<int>(index) + 1;
        if (checked < checks.size() && drawn == checks[checked].at) {
            RayStopConstants stop;
            stop.first_inverse = 1.0f / std::max(first, 1e-6f);
            stop.rest_inverse = 1.0f / std::max(added - first, 1e-6f);
            stop.all_inverse = 1.0f / std::max(added, 1e-6f);
            stop.noise_scale = ray_noise_scale(first, added - first);
            stop.noise_limit = ray_noise_limit(ray.passes);
            stop.tonemap = params.tonemap ? 1u : 0u;
            check_ray_noise(ctx, stop, checked == 0 ? ray_counts_[0].Get() : nullptr);
            ++checked;
        }
        if (checked < checks.size() && drawn == checks[checked].since) {
            pass(dof_add_ps_.Get(), lens_sum_.srv.Get(), ray_first_.rtv.Get(), nullptr, 1.0f);
            first = added;
        }
        ID3D11Query* done = rays ? ray_done_[index % kRayQueue].Get() : nullptr;
        if (done) ctx->End(done);
        ctx->Flush();  // 1 枚ごとに GPU へ渡す (まとめると 1 回が長くなり、Windows に止められることがある)
        if (!rays) {
            ++report.dof_views;
            continue;
        }
        report.ray_passes = ray.passes;
        if (index == 0) {
            // 最初の 1 回の時間から、1 度に渡す仕事が長くなりすぎない分け方と、先に積む回数を決める
            wait_for_gpu(ctx, done);
            report.ray_pass_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            ray_tiles_ = std::clamp(static_cast<int>(std::ceil(std::sqrt(report.ray_pass_ms / kRayTileMs))), 1, kRayTilesMax);
            ahead = static_cast<std::size_t>(std::clamp(kRayAheadMs / std::max(report.ray_pass_ms, 1.0), 1.0, static_cast<double>(kRayQueue - 1)));
            report.ray_tiles = ray_tiles_ * ray_tiles_;
        } else if (index >= ahead) {
            wait_for_gpu(ctx, ray_done_[(index - ahead) % kRayQueue].Get());
        }
        // 全部の画素が終わったら、残りの回は描かない
        if (checked > 0 && drawn > checks[checked - 1].at && count_of(ray_counts_[checked].Get(), false) >= all_pixels) break;
    }
    lens_ = nullptr;
    ray_ = nullptr;
    if (checked > 0) {
        ray_stop_pass(ctx, ray_mean_ps_.Get(), {lens_sum_.srv.Get(), nullptr, ray_stop_[0].srv.Get()}, resolved_rtv_.Get(), nullptr, 1.0f, {});
    } else {
        pass(dof_mean_ps_.Get(), lens_sum_.srv.Get(), resolved_rtv_.Get(), nullptr, 1.0f);
    }
    if (rays && params.measure_gpu) {
        // 物のある画素 1 つあたりの、描いた回数の平均
        report.ray_mean_passes = static_cast<double>(ray.passes);
        if (checked > 0) {
            const double lit = std::max(count_of(ray_counts_[0].Get(), true), 1.0);
            double drawn = lit * checks[0].at;
            for (std::size_t i = 1; i <= checked; ++i) {
                const double hidden = count_of(ray_counts_[i].Get(), true);
                drawn += std::max(all_pixels - hidden, 0.0) * ((i < checked ? checks[i].at : ray.passes) - checks[i - 1].at);
            }
            report.ray_mean_passes = drawn / lit;
        }
    }
}

}  // namespace text3d::win
