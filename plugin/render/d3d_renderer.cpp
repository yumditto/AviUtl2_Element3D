#include "d3d_renderer.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iterator>

#include "renderer_internal.hpp"
#include "renderer_shaders.hpp"
#include "renderer_state.hpp"
#include "text3d/crystal_light.hpp"
#include "text3d/reflection.hpp"
#include "text3d/supersample.hpp"

namespace text3d::win {

namespace {

constexpr std::uint64_t kCopyKeepRenders = 8;  // 使わなくなった写しのバッファを捨てるまでの、render の回数
constexpr int kRayKeepRenders = 60;  // 使わなくなってから、絵と形のメモリを放すまでに描く回数 (何個ものオブジェクトを交互に描くことがある)

}  // namespace

void Renderer::reset() { *this = Renderer{}; }

void Renderer::forget(const void* cache_key) {
    meshes_.erase(cache_key);
    ray_scene_.forget(cache_key);
}

bool Renderer::ensure_device(ID3D11Device* device, RenderReport& report) {
    if (device_.Get() == device && scene_ps_) return true;
    reset();
    device_ = device;
    report.resources_recreated = true;

    {
        wchar_t buf[256];
        std::swprintf(buf, std::size(buf), L"device=%p feature_level=0x%X creation_flags=0x%X", static_cast<void*>(device),
                      static_cast<unsigned>(device->GetFeatureLevel()), device->GetCreationFlags());
        device_summary_ = buf;
    }

    // シェーダ: プロセスで 1 回だけコンパイルしたものを使う (まだなら出来るまで待つ)
    const auto t0 = std::chrono::steady_clock::now();
    const std::shared_ptr<const ShaderBlobs> blobs = shader_blobs_future().get();
    if (!blobs->error.empty()) {
        report.error = blobs->error;
        return false;
    }
    const ShaderBlobs& b = *blobs;
    // 待った時間 (裏で作り終わっていれば 0 に近い)。作るのにかかった時間はログの別の値
    report.shader_compile_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    report.shader_build_ms = b.compile_ms;

    HRESULT hr = device->CreateVertexShader(b.vs->GetBufferPointer(), b.vs->GetBufferSize(), nullptr, &scene_vs_);
    if (SUCCEEDED(hr)) hr = device->CreatePixelShader(b.ps->GetBufferPointer(), b.ps->GetBufferSize(), nullptr, &scene_ps_);
    if (SUCCEEDED(hr))
        hr = device->CreateVertexShader(b.post_vs->GetBufferPointer(), b.post_vs->GetBufferSize(), nullptr, &post_vs_);
    if (SUCCEEDED(hr))
        hr = device->CreatePixelShader(b.post_ps->GetBufferPointer(), b.post_ps->GetBufferSize(), nullptr, &post_ps_);
    if (SUCCEEDED(hr))
        hr = device->CreateVertexShader(b.bloom_vs->GetBufferPointer(), b.bloom_vs->GetBufferSize(), nullptr, &bloom_vs_);
    if (SUCCEEDED(hr))
        hr = device->CreatePixelShader(b.bloom_pre->GetBufferPointer(), b.bloom_pre->GetBufferSize(), nullptr,
                                       &bloom_prefilter_ps_);
    if (SUCCEEDED(hr))
        hr = device->CreatePixelShader(b.bloom_down->GetBufferPointer(), b.bloom_down->GetBufferSize(), nullptr, &bloom_down_ps_);
    if (SUCCEEDED(hr))
        hr = device->CreatePixelShader(b.bloom_up->GetBufferPointer(), b.bloom_up->GetBufferSize(), nullptr, &bloom_up_ps_);
    const auto make_ps = [&](ID3DBlob* blob, ComPtr<ID3D11PixelShader>& out) {
        if (SUCCEEDED(hr)) hr = device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &out);
    };
    make_ps(b.glint_bright.Get(), glint_bright_ps_);
    make_ps(b.glint_rowmax.Get(), glint_rowmax_ps_);
    make_ps(b.glint_select.Get(), glint_select_ps_);
    make_ps(b.glint_streak.Get(), glint_streak_ps_);
    for (int i = 0; i < 2; ++i) {
        make_ps(b.ao_ps[i].Get(), ao_ps_[i]);
        make_ps(b.ao_blur[i].Get(), ao_blur_ps_[i]);
    }
    make_ps(b.ao_apply.Get(), ao_apply_ps_);
    make_ps(b.dof_far.Get(), dof_far_ps_);
    make_ps(b.dof_tile.Get(), dof_tile_ps_);
    make_ps(b.dof_spread.Get(), dof_spread_ps_);
    make_ps(b.dof_near.Get(), dof_near_ps_);
    for (int i = 0; i < 2; ++i) {
        make_ps(b.dof_split[i].Get(), dof_split_ps_[i]);
        make_ps(b.dof_apply[i].Get(), dof_apply_ps_[i]);
    }
    make_ps(b.background_ps.Get(), background_ps_);
    if (SUCCEEDED(hr))
        hr = device->CreateVertexShader(b.background_vs->GetBufferPointer(), b.background_vs->GetBufferSize(), nullptr,
                                        &background_vs_);
    if (SUCCEEDED(hr))
        hr = device->CreateVertexShader(b.shadow_vs->GetBufferPointer(), b.shadow_vs->GetBufferSize(), nullptr, &shadow_vs_);
    if (FAILED(hr)) {
        report.error = hr_text(L"シェーダの作成に失敗", hr);
        return false;
    }

    hr = device->CreateInputLayout(kVertexElements, static_cast<UINT>(std::size(kVertexElements)), b.vs->GetBufferPointer(),
                                   b.vs->GetBufferSize(), &layout_);
    if (FAILED(hr)) {
        report.error = hr_text(L"InputLayout の作成に失敗", hr);
        return false;
    }

    D3D11_BUFFER_DESC cb{};
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    cb.ByteWidth = sizeof(SceneConstants);
    hr = device->CreateBuffer(&cb, nullptr, &scene_cb_);
    cb.ByteWidth = sizeof(RangeConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &range_cb_);
    cb.ByteWidth = sizeof(PostConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &post_cb_);
    cb.ByteWidth = sizeof(GlowConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &bloom_cb_);
    cb.ByteWidth = sizeof(AoConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &ao_cb_);
    cb.ByteWidth = sizeof(DofConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &dof_cb_);
    cb.ByteWidth = kDofPoints * 4 * sizeof(float);  // dof.hlsl の cbuffer DofKernel
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &dof_kernel_cb_);
    cb.ByteWidth = sizeof(BackgroundConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &background_cb_);
    cb.ByteWidth = sizeof(ShadowPassConstants);  // shadow.hlsl の cbuffer ShadowPass
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &shadow_pass_cb_);
    cb.ByteWidth = sizeof(ShadowsConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &shadows_cb_);
    cb.ByteWidth = sizeof(TexturesConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &textures_cb_);
    cb.ByteWidth = sizeof(StylesConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &styles_cb_);

    D3D11_RASTERIZER_DESC rs{};
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_BACK;
    rs.FrontCounterClockwise = FALSE;  // 画面で時計回りが表 (core の頂点順の規約、tests/test_camera.cpp)
    rs.DepthClipEnable = TRUE;
    rs.MultisampleEnable = TRUE;
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&rs, &rs_cull_);
    rs.CullMode = D3D11_CULL_FRONT;
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&rs, &rs_back_);
    rs.CullMode = D3D11_CULL_NONE;
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&rs, &rs_nocull_);
    rs.MultisampleEnable = FALSE;
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&rs, &rs_post_);
    // 影のスライス: 両面を描き、傾いた面ほど奥へ少しずらす (自分の影の縞を減らす。ずらしの主はシェーダの法線方向のずらし)
    rs.SlopeScaledDepthBias = 1.0f;
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&rs, &rs_shadow_);

    D3D11_DEPTH_STENCIL_DESC ds{};
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    ds.DepthFunc = D3D11_COMPARISON_LESS;
    if (SUCCEEDED(hr)) hr = device->CreateDepthStencilState(&ds, &ds_test_);
    ds.DepthEnable = FALSE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    if (SUCCEEDED(hr)) hr = device->CreateDepthStencilState(&ds, &ds_off_);
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    if (SUCCEEDED(hr)) hr = device->CreateDepthStencilState(&ds, &ds_equal_);

    // 半透明の文字: 乗算済みαで重ねる (scene.hlsl は色 × α を出す)
    D3D11_BLEND_DESC bd{};
    D3D11_RENDER_TARGET_BLEND_DESC& rt = bd.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = D3D11_BLEND_ONE;
    rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOp = D3D11_BLEND_OP_ADD;
    rt.SrcBlendAlpha = D3D11_BLEND_ONE;
    rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&bd, &blend_premultiplied_);
    rt.BlendEnable = FALSE;
    rt.SrcBlend = D3D11_BLEND_ONE;
    rt.DestBlend = D3D11_BLEND_ZERO;
    rt.SrcBlendAlpha = D3D11_BLEND_ONE;
    rt.DestBlendAlpha = D3D11_BLEND_ZERO;
    rt.RenderTargetWriteMask = 0;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&bd, &blend_no_color_);
    // グリントの筋を足し合わせる
    rt.BlendEnable = TRUE;
    rt.SrcBlend = D3D11_BLEND_ONE;
    rt.DestBlend = D3D11_BLEND_ONE;
    rt.BlendOp = D3D11_BLEND_OP_ADD;
    rt.SrcBlendAlpha = D3D11_BLEND_ONE;
    rt.DestBlendAlpha = D3D11_BLEND_ONE;
    rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&bd, &blend_additive_);
    // すき間の陰り: 色 = 色 × 出力、α はそのまま
    rt.SrcBlend = D3D11_BLEND_ZERO;
    rt.DestBlend = D3D11_BLEND_SRC_COLOR;
    rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
    rt.DestBlendAlpha = D3D11_BLEND_ONE;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&bd, &blend_multiply_);
    // 今ある絵 (乗算済みα) の下に敷く: 今の絵 + 出力 × (1 − 今のα)
    rt.SrcBlend = D3D11_BLEND_INV_DEST_ALPHA;
    rt.DestBlend = D3D11_BLEND_ONE;
    rt.SrcBlendAlpha = D3D11_BLEND_INV_DEST_ALPHA;
    rt.DestBlendAlpha = D3D11_BLEND_ONE;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&bd, &blend_under_);
    // 霧 (M2-54)。どちらもαはそのまま。すき間の陰りと霧: 出力 + 今の色 × 出力のα、レイトレーシングの面: 出力 × 今のα + 今の色 × 出力のα
    rt.SrcBlend = D3D11_BLEND_ONE;
    rt.DestBlend = D3D11_BLEND_SRC_ALPHA;
    rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
    rt.DestBlendAlpha = D3D11_BLEND_ONE;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&bd, &blend_fog_ao_);
    rt.SrcBlend = D3D11_BLEND_DEST_ALPHA;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&bd, &blend_fog_ray_);

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;   // 方位は一周つながる
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;  // 真上・真下は端で止める
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &env_sampler_);
    // 鏡の環境: 曲面の映り込みは細長くつぶれるので、長い方に沿ってならす (小さな鏡面のちらつき対策)
    sd.Filter = D3D11_FILTER_ANISOTROPIC;
    sd.MaxAnisotropy = static_cast<UINT>(kEnvAnisotropy);
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &env_mirror_sampler_);
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.MaxAnisotropy = 0;
    // ブルーム: 線形補間・端で止める (core の sample_bilinear と同じ)
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &linear_clamp_);
    // 煙・雲のムラの模様 (M2-55): 線形補間・どの向きにも繰り返す
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &linear_wrap_);
    // グリントの筋: 画像の外は 0 (core の sample_bilinear の border_zero と同じ)
    sd.AddressU = D3D11_TEXTURE_ADDRESS_BORDER;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_BORDER;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
    sd.BorderColor[0] = sd.BorderColor[1] = sd.BorderColor[2] = sd.BorderColor[3] = 0.0f;
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &border_zero_);
    // 影: 比べて 2×2 を線形補間 (core の compare_bilinear と同じ) と、遮る物を探す Gather 用 (どちらも端で止める)
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    sd.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
    sd.MaxLOD = 0.0f;
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &shadow_cmp_);
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &point_clamp_);
    // 質感の画像 (M1-5): 貼り方ごと。斜めから見た面もぼけにくいように異方性フィルタ
    sd.Filter = D3D11_FILTER_ANISOTROPIC;
    sd.MaxAnisotropy = 8;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    constexpr D3D11_TEXTURE_ADDRESS_MODE kWraps[kTextureWrapCount] = {
        D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_MIRROR, D3D11_TEXTURE_ADDRESS_CLAMP};  // TextureWrap の順
    for (std::size_t i = 0; i < texture_samplers_.size(); ++i) {
        sd.AddressU = sd.AddressV = kWraps[i];
        if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &texture_samplers_[i]);
    }

    D3D11_QUERY_DESC q{};
    q.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
    if (SUCCEEDED(hr)) hr = device->CreateQuery(&q, &q_disjoint_);
    q.Query = D3D11_QUERY_TIMESTAMP;
    if (SUCCEEDED(hr)) hr = device->CreateQuery(&q, &q_begin_);
    if (SUCCEEDED(hr)) hr = device->CreateQuery(&q, &q_end_);
    if (FAILED(hr)) {
        report.error = hr_text(L"描画ステートの作成に失敗", hr);
        return false;
    }

    // Swap 方式用の自前の状態。本体のデバイスが SINGLETHREADED で作られていれば合わせる
    ComPtr<ID3D11Device1> device1;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&device1)))) {
        const D3D_FEATURE_LEVEL level = device->GetFeatureLevel();
        const UINT flags = (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
                               ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED
                               : 0;
        hr = device1->CreateDeviceContextState(flags, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr,
                                               &state_);
        if (FAILED(hr)) device_summary_ += L" " + hr_text(L"CreateDeviceContextState 失敗", hr);
    } else {
        device_summary_ += L" ID3D11Device1 なし";
    }
    return true;
}

bool Renderer::ensure_targets(UINT width, UINT height, int msaa, RenderReport& report) {
    // 使える MSAA の数まで下げる
    int samples = 1;
    for (int s : {8, 4, 2}) {
        if (s > msaa) continue;
        UINT quality = 0;
        if (SUCCEEDED(device_->CheckMultisampleQualityLevels(kColorFormat, static_cast<UINT>(s), &quality)) && quality > 0 &&
            SUCCEEDED(device_->CheckMultisampleQualityLevels(kDepthFormat, static_cast<UINT>(s), &quality)) && quality > 0) {
            samples = s;
            break;
        }
    }
    report.msaa_used = samples;
    if (width == width_ && height == height_ && samples == msaa_ && resolved_) return true;

    color_ms_.Reset();
    color_ms_rtv_.Reset();
    depth_.Reset();
    dsv_.Reset();
    depth_srv_.Reset();
    resolved_.Reset();
    resolved_rtv_.Reset();
    resolved_srv_.Reset();
    copy_.Reset();
    copy_srv_.Reset();
    crystal_depth_.Reset();
    crystal_depth_srv_.Reset();
    reflect_depth_.Reset();
    reflect_dsv_.Reset();
    width_ = height_ = 0;
    msaa_ = 0;
    report.resources_recreated = true;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = width;
    td.Height = height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = kColorFormat;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    HRESULT hr = device_->CreateTexture2D(&td, nullptr, &resolved_);
    if (SUCCEEDED(hr)) hr = device_->CreateRenderTargetView(resolved_.Get(), nullptr, &resolved_rtv_);
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(resolved_.Get(), nullptr, &resolved_srv_);
    if (SUCCEEDED(hr) && samples > 1) {
        td.SampleDesc.Count = static_cast<UINT>(samples);
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        hr = device_->CreateTexture2D(&td, nullptr, &color_ms_);
        if (SUCCEEDED(hr)) hr = device_->CreateRenderTargetView(color_ms_.Get(), nullptr, &color_ms_rtv_);
    }
    // 深度は すき間の陰り (AO) で読むので、型なしで作り DSV (D32_FLOAT) と SRV (R32_FLOAT) を付ける
    td.Format = DXGI_FORMAT_R32_TYPELESS;
    td.SampleDesc.Count = static_cast<UINT>(samples);
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    if (SUCCEEDED(hr)) hr = device_->CreateTexture2D(&td, nullptr, &depth_);
    if (SUCCEEDED(hr)) {
        D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
        dd.Format = kDepthFormat;
        dd.ViewDimension = samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
        hr = device_->CreateDepthStencilView(depth_.Get(), &dd, &dsv_);
    }
    if (SUCCEEDED(hr)) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = DXGI_FORMAT_R32_FLOAT;
        sv.ViewDimension = samples > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
        if (samples <= 1) sv.Texture2D.MipLevels = 1;
        hr = device_->CreateShaderResourceView(depth_.Get(), &sv, &depth_srv_);
    }
    if (FAILED(hr)) {
        report.error = hr_text(L"描画用テクスチャの作成に失敗", hr);
        resolved_.Reset();
        return false;
    }
    width_ = width;
    height_ = height;
    msaa_ = samples;
    return true;
}

// 後ろの物の屈折 (M1-6): 描いている途中の絵の写し (全部のミップ付き)。使うフレームで初めて作る
bool Renderer::ensure_scene_copy(RenderReport& report) {
    if (copy_srv_) return true;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = width_;
    td.Height = height_;
    td.MipLevels = 0;  // 1×1 まで
    td.ArraySize = 1;
    td.Format = kColorFormat;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    HRESULT hr = device_->CreateTexture2D(&td, nullptr, &copy_);
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(copy_.Get(), nullptr, &copy_srv_);
    if (FAILED(hr)) {
        copy_.Reset();
        report.error = hr_text(L"屈折用の絵の写しの作成に失敗", hr);
        return false;
    }
    return true;
}

void Renderer::copy_scene(ID3D11DeviceContext* ctx, RenderReport& report) {
    if (msaa_ > 1) {
        ctx->ResolveSubresource(copy_.Get(), 0, color_ms_.Get(), 0, kColorFormat);
    } else {
        ctx->CopySubresourceRegion(copy_.Get(), 0, 0, 0, 0, resolved_.Get(), 0, nullptr);
    }
    ctx->GenerateMips(copy_srv_.Get());
    ++report.scene_copies;
}

bool Renderer::draw_scene(ID3D11DeviceContext* ctx, ID3D11Texture2D* target, const std::vector<DrawItem>& items,
                          const FrameParams& params, RenderReport& report) {
    // 書き込み先 (本体の object 画像) の RTV。SDK サンプル case 3 と同じく、画像の Format のまま作る
    D3D11_RENDER_TARGET_VIEW_DESC rtv_desc{};
    rtv_desc.Format = report.target_desc.Format;
    rtv_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11RenderTargetView> target_rtv;
    HRESULT hr = device_->CreateRenderTargetView(target, &rtv_desc, &target_rtv);
    if (FAILED(hr)) {
        report.error = hr_text(L"object 画像の RTV を作れません", hr);
        return false;
    }

    const bool measure = params.measure_gpu;
    if (measure) {
        ctx->Begin(q_disjoint_.Get());
        ctx->End(q_begin_.Get());
    }

    caustics_ready_ = caustics_tried_ = fog_ready_ = volumes_ready_ = motes_ready_ = false;
    // 0. 頂点バッファと、質感ごとの描く範囲 (M1-2。影と色の両方で使う)
    std::vector<MeshBuffer*> buffers(items.size(), nullptr);
    std::vector<ItemPlan> plans(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (!items[i].vertices) continue;
        buffers[i] = vertex_buffer(items[i], report);
        if (buffers[i]) plans[i] = plan_item(items[i], *buffers[i], params);
    }
    if (!prepare_textures(plans, params, report)) return false;  // 質感の画像 (M1-5)
    const bool rays = ray_traced(params);
    if (rays && !prepare_rays(ctx, items, plans, params, buffers, report)) {
        // 光線で調べる形を GPU に置けない (メモリ不足など): 今までの描き方で描く
        if (measure) {
            ctx->End(q_end_.Get());
            ctx->End(q_disjoint_.Get());
        }
        FrameParams plain = params;
        plain.ray_passes = 0;
        return ensure_targets(width_, height_, plain.msaa, report) && draw_scene(ctx, target, items, plain, report);
    }
    bool ray_scene_ready = false;  // 光線で調べる形は、クリスタルと映り込みで同じものを使う
    const auto rays_ready = [&] { return ray_scene_ready || (ray_scene_ready = prepare_rays(ctx, items, plans, params, buffers, report)); };
    // クリスタルの中を通る光 (M2-35)。使えない・まだ使えないときは、表面だけから計算する (M1-6)
    if (traces_crystals(params) && std::any_of(plans.begin(), plans.end(), [](const ItemPlan& p) { return p.refract; }) &&
        (!ensure_crystal(params, report) || !rays_ready())) {
        if (report.crystal_error.empty()) report.crystal_error = std::exchange(report.ray_error, {});
        if (measure) {
            ctx->End(q_end_.Get());
            ctx->End(q_disjoint_.Get());
        }
        FrameParams plain = params;
        plain.crystal = kCrystalOff;
        return draw_scene(ctx, target, items, plain, report);
    }
    // 映り込み (M2-39)。使えない・まだ使えないときは、環境だけが映る今までの描き方で描く
    const bool reflections = std::any_of(plans.begin(), plans.end(), [](const ItemPlan& p) { return p.reflect; });
    if (reflections && (!ensure_reflection(params, report) || !ensure_scene_copy(report) || !rays_ready())) {
        if (report.reflection_error.empty()) report.reflection_error = std::exchange(report.ray_error, {});
        if (measure) {
            ctx->End(q_end_.Get());
            ctx->End(q_disjoint_.Get());
        }
        FrameParams plain = params;
        plain.reflection = kReflectionOff;
        return draw_scene(ctx, target, items, plain, report);
    }
    if (!rays && std::any_of(plans.begin(), plans.end(), [](const ItemPlan& p) { return p.any_styled; }) && !ensure_style_shader(report)) return false;
    // 後ろの物を屈折させる質感 (M1-6) があるときだけ、描いている途中の絵の写しを使う
    const bool refraction = std::any_of(plans.begin(), plans.end(), [](const ItemPlan& p) { return p.refract; });
    if (refraction && !ensure_scene_copy(report)) return false;

    // 霧 (M2-54)。使えない・まだ使えないときは、霧なしで描く
    const bool fog = draws_fog(params) && ensure_fog(params, report);
    // 煙・雲 (M2-55) も同じ
    const bool volumes = draws_volumes(params) && ensure_volumes(params, report);
    // 空気中の浮遊物 (M2-56) も同じ
    const bool motes = draws_motes(params) && ensure_motes(params, report);
    const bool in_air = fog || volumes || motes;

    // 1. ライトの影のスライス (S4-6)。影を受ける物か霧・煙・雲・浮遊物があり、影を落とすライトがあるときだけ
    const int slice_count = std::min(static_cast<int>(params.shadow_slices.size()), kMaxShadowSlices);
    const bool shadows = slice_count > 0 && (in_air || std::any_of(items.begin(), items.end(), [](const DrawItem& it) {
        return it.receive_shadows || it.shadow_only;
    }));
    if (shadows && (!rays || in_air)) {  // レイトレーシングは影も光線で調べる (霧・煙・雲・浮遊物に落ちる影は同じ絵を使う)
        const int res = std::clamp(params.shadow_resolution, 256, 4096);
        if (!ensure_shadow_maps(res, slice_count, report)) return false;
        draw_shadow_maps(ctx, items, buffers, plans, params, report);
    }
    {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(ctx->Map(shadows_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            auto* sc = static_cast<ShadowsConstants*>(mapped.pData);
            std::memset(sc, 0, sizeof(ShadowsConstants));
            for (int i = 0; shadows && i < slice_count; ++i) {
                const SceneShadowSlice& sl = params.shadow_slices[static_cast<std::size_t>(i)];
                GpuShadowSlice& g = sc->slices[i];
                copy_matrix(g.mat, sl.view_proj);
                g.near_z = sl.near_z;
                g.far_z = sl.far_z;
                g.scale = sl.scale;
                g.flags = (sl.ortho ? 1u : 0u) | (sl.empty ? 2u : 0u);
            }
            sc->info[0] = static_cast<float>(shadow_res_ > 0 ? shadow_res_ : 1);
            sc->info[1] = 1.0f / sc->info[0];
            ctx->Unmap(shadows_cb_.Get(), 0);
        }
    }
    if (fog) build_fog(ctx, params, shadows, report);
    if (volumes) build_volumes(ctx, params, shadows, report);
    if (motes) build_motes(ctx, params, shadows, report);

    // 2. メッシュを描いて HDR の絵 (resolved_) を作る。被写界深度の高品質なら、レンズの位置をずらした何十枚もの平均。
    // レイトレーシングも、光線の向きを変えた何十枚もの平均
    if (rays || (params.dof_views > 1 && dof_max_radius(params.dof) >= 1.0f)) {
        if (!ensure_lens(report)) return false;
        draw_lens_views(ctx, items, params, buffers, plans, shadows, refraction, report);
    } else {
        draw_view(ctx, items, params, buffers, plans, shadows, refraction, params.dof, nullptr, report);
    }
    texture_sets_.clear();

    // 3. ブルーム・グリント (HDR のまま)
    ID3D11ShaderResourceView* bloom_srv = run_bloom(ctx, params, report);
    ID3D11ShaderResourceView* glint_srv = run_glint(ctx, params, report);

    // 4. トーンマップして object 画像へ書き込む (乗算済みα)
    ID3D11RenderTargetView* out_rtv = target_rtv.Get();
    ctx->OMSetRenderTargets(1, &out_rtv, nullptr);
    ctx->OMSetDepthStencilState(ds_off_.Get(), 0);
    ctx->RSSetState(rs_post_.Get());
    ctx->IASetInputLayout(nullptr);
    ID3D11Buffer* no_vb = nullptr;
    const UINT zero = 0;
    ctx->IASetVertexBuffers(0, 1, &no_vb, &zero, &zero);
    ctx->VSSetShader(post_vs_.Get(), nullptr, 0);
    ctx->PSSetShader(post_ps_.Get(), nullptr, 0);
    const D3D11_VIEWPORT post_vp{0.0f, 0.0f, static_cast<float>(report.target_desc.Width),
                                 static_cast<float>(report.target_desc.Height), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &post_vp);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(ctx->Map(post_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        const PostConstants pc{params.tonemap ? 1u : 0u,
                               params.output_srgb ? 1u : 0u,
                               bloom_srv ? params.bloom.intensity : 0.0f,
                               glint_srv ? params.glint.intensity : 0.0f,
                               {static_cast<float>(width_), static_cast<float>(height_)},
                               static_cast<std::uint32_t>(ssaa_),
                               0.0f};
        std::memcpy(mapped.pData, &pc, sizeof(pc));
        ctx->Unmap(post_cb_.Get(), 0);
    }
    ID3D11Buffer* cb = post_cb_.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ID3D11ShaderResourceView* srvs[3] = {resolved_srv_.Get(), bloom_srv, glint_srv};
    ctx->PSSetShaderResources(0, 3, srvs);
    ID3D11SamplerState* post_smp[1] = {linear_clamp_.Get()};
    ctx->PSSetSamplers(0, 1, post_smp);
    ctx->Draw(3, 0);

    // 自前のリソースを外しておく (本体の画像を参照し続けないため)
    ID3D11ShaderResourceView* no_srv[3] = {nullptr, nullptr, nullptr};
    ctx->PSSetShaderResources(0, 3, no_srv);
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);

    if (measure) {
        ctx->End(q_end_.Get());
        ctx->End(q_disjoint_.Get());
    }
    return true;
}

void Renderer::draw_view(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const FrameParams& params,
                         const std::vector<MeshBuffer*>& buffers, const std::vector<ItemPlan>& plans, bool shadows, bool refraction,
                         const DofParams& dof, const DofLensView* view, RenderReport& report) {
    motes_late_ = dof_enabled(dof);
    const auto late_motes = [&] {  // 浮遊物は粒ごとにぼかすので、絵をぼかした後に重ねる
        if (motes_ready_ && motes_late_) draw_motes(ctx, params, 0, static_cast<std::uint32_t>(params.motes.size()), view, dof.max_alpha);
    };
    if (ray_) {
        if (ray_->timed) ctx->End(ray_times_[0].Get());
        for (ray_->band = 0; ray_->band < ray_->bands; ++ray_->band) {
            draw_items(ctx, items, params, buffers, plans, shadows, false, report);
            if (ray_->bands > 1) ctx->Flush();
        }
        if (ray_->timed) ctx->End(ray_times_[1].Get());
        trace_rays(ctx, params);
        if (ray_->timed) ctx->End(ray_times_[2].Get());
        if (fog_ready_) {  // 最初に見える面までの霧 (M2-54) を掛ける
            bind_fog(ctx);
            ID3D11ShaderResourceView* seen[2] = {ray_targets_[0].srv.Get(), ray_targets_[1].srv.Get()};
            ctx->PSSetShaderResources(0, 2, seen);
            ctx->OMSetBlendState(blend_fog_ray_.Get(), nullptr, 0xffffffff);
            ctx->PSSetShader(fog_ray_ps_.Get(), nullptr, 0);
            ctx->Draw(3, 0);
            seen[0] = seen[1] = nullptr;
            ctx->PSSetShaderResources(0, 2, seen);
            if (params.fog.backdrop) draw_fog_backdrop(ctx);
            unbind_fog(ctx);
        }
        // 最初に見える面の手前の煙・雲 (M2-55) と浮遊物 (M2-56)
        for (const AirPass& air : params.airs) {
            if (draws_air(air)) draw_air(ctx, params, air);
        }
        if (volumes_ready_ || motes_ready_) {
            ID3D11RenderTargetView* rtv = resolved_rtv_.Get();
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
        }
        if (BackgroundConstants backdrop; background_constants(params, backdrop)) draw_background(ctx, backdrop);
        ID3D11RenderTargetView* none = nullptr;
        ctx->OMSetRenderTargets(1, &none, nullptr);
        if (volumes_ready_ && dof_enabled(dof)) {
            for (std::size_t i = 0; i < params.volumes.size(); ++i) draw_volume(ctx, params, i, true);
        }
        run_dof(ctx, params, dof, view, report);  // すき間の陰り (run_ao) は、光線が本当に調べているので掛けない
        late_motes();
        return;
    }
    draw_items(ctx, items, params, buffers, plans, shadows, refraction, report);
    if (msaa_ > 1) ctx->ResolveSubresource(resolved_.Get(), 0, color_ms_.Get(), 0, kColorFormat);
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
    if (!ao_done_) run_ao(ctx, params, resolved_rtv_.Get(), report);  // すき間の陰り (色を暗くする)
    if (volumes_ready_ && dof_enabled(dof)) {  // 煙・雲のある所は、煙・雲の奥行きでぼかす
        for (std::size_t i = 0; i < params.volumes.size(); ++i) draw_volume(ctx, params, i, true);
    }
    run_dof(ctx, params, dof, view, report);  // 被写界深度 (陰りの後)
    late_motes();
}

void Renderer::wait_for_gpu(ID3D11DeviceContext* ctx, ID3D11Query* query) const {
    const auto start = std::chrono::steady_clock::now();
    while (ctx->GetData(query, nullptr, 0, 0) == S_FALSE) {  // GPU が止められたときは失敗が返るので抜ける
        Sleep(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(2) ? 0 : 1);
    }
}

bool Renderer::render(ID3D11Texture2D* target, const std::vector<DrawItem>& items, const FrameParams& params,
                      RenderReport& report) {
    report = RenderReport{};
    const auto t_start = std::chrono::steady_clock::now();
    if (!target) {
        report.error = L"get_image_texture2d() が null";
        return false;
    }
    target->GetDesc(&report.target_desc);
    if (report.target_desc.Width == 0 || report.target_desc.Height == 0 || report.target_desc.Width > kMaxSize ||
        report.target_desc.Height > kMaxSize) {
        report.error = L"object 画像の大きさが範囲外";
        return false;
    }

    ComPtr<ID3D11Device> device;
    target->GetDevice(&device);
    if (!ensure_device(device.Get(), report)) return false;
    // 高品質の縮小: 内部は出力の ssaa 倍で描く (view_proj も呼び出し側がその大きさで作っている)
    ssaa_ = supersample_scale(params.ssaa, static_cast<int>(report.target_desc.Width),
                              static_cast<int>(report.target_desc.Height), static_cast<int>(kMaxSize));
    report.ssaa_used = ssaa_;
    // 使わなくなった写しの並びを捨てる (値が動いている間は毎フレーム新しい並びになる)
    ++copy_tick_;
    std::erase_if(copy_buffers_, [this](const auto& b) { return b.second.last_used + kCopyKeepRenders < copy_tick_; });
    std::erase_if(picked_copies_, [this](const PickedCopies& p) { return p.buffer.last_used + kCopyKeepRenders < copy_tick_; });
    copies_in_view_ = 0;
    if (ray_traced(params) || traces_crystals(params) || traces_reflections(params)) {
        ray_idle_ = 0;
    } else if ((ray_targets_[0].tex || crystal_light_.tex || reflect_work_.tex) && ++ray_idle_ > kRayKeepRenders) {
        ray_targets_ = {};
        ray_queues_ = RayQueues{};
        ray_first_ = BloomLevel{};
        ray_stop_ = {};
        ray_scene_ = RayScene{};
        release_crystal();
        release_reflection();
    }
    if (draws_fog(params)) {
        fog_idle_ = 0;
    } else if (fog_uav_[0] && ++fog_idle_ > kRayKeepRenders) {
        release_fog();
    }
    if (draws_volumes(params)) {
        volume_idle_ = 0;
    } else if (!volume_cells_.empty() && ++volume_idle_ > kRayKeepRenders) {
        release_volumes();
    }
    if (draws_motes(params)) {
        motes_idle_ = 0;
    } else if (motes_room_ > 0 && ++motes_idle_ > kRayKeepRenders) {
        release_motes();
    }
    if (ray_traced(params) && !ensure_ray_shaders(report.ray_error)) {  // 使えなければ今までの描き方で描く
        FrameParams plain = params;
        plain.ray_passes = 0;
        const std::wstring why = std::move(report.ray_error);
        const bool drawn = render(target, items, plain, report);
        report.ray_error = why;
        return drawn;
    }
    // 重ねる MSAA は内部の大きさが大きいぶん下げる (GPU メモリを使いすぎない)。レイトレーシングは描くたびに縁をずらすので要らない
    const int msaa = ray_traced(params) ? 1
                                        : supersample_msaa(params.msaa, ssaa_, static_cast<int>(report.target_desc.Width),
                                                           static_cast<int>(report.target_desc.Height));
    if (!ensure_targets(report.target_desc.Width * static_cast<UINT>(ssaa_), report.target_desc.Height * static_cast<UINT>(ssaa_),
                        msaa, report)) {
        return false;
    }
    {
        const auto te = std::chrono::steady_clock::now();
        if (!ensure_environment(params.environment ? *params.environment : default_environment(), report)) return false;
        ensure_sky(params);
        if (report.env_upload_ms >= 0.0)
            report.env_upload_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - te).count();
    }
    if (!ensure_light_profiles(params.light_profiles, report)) return false;

    ComPtr<ID3D11DeviceContext> ctx;
    device->GetImmediateContext(&ctx);
    ComPtr<ID3D11DeviceContext1> ctx1;
    ctx.As(&ctx1);

    StateSnapshot before;
    before.capture(ctx.Get());

    bool ok = false;
    if (params.guard == StateGuard::Swap && ctx1 && state_) {
        report.guard_used = StateGuard::Swap;
        ComPtr<ID3DDeviceContextState> host_state;
        ctx1->SwapDeviceContextState(state_.Get(), &host_state);
        ok = draw_scene(ctx.Get(), target, items, params, report);
        ctx->ClearState();  // 自前の状態に本体のリソースを残さない (ClearState は今の=自前の状態だけを消す)
        ctx1->SwapDeviceContextState(host_state.Get(), nullptr);
    } else {
        report.guard_used = StateGuard::Manual;
        ManualStateBackup backup(ctx.Get());
        ok = draw_scene(ctx.Get(), target, items, params, report);
    }

    StateSnapshot after;
    after.capture(ctx.Get());
    report.state_diff = before.diff(after);
    report.state_unchanged = report.state_diff.empty();

    if (ok && report.ray_passes > 0) {
        // 長い仕事なので、Windows に GPU を止められていないかを見る (止められると本体の描画も止まる。理由をログに残す)
        if (const HRESULT hr = device->GetDeviceRemovedReason(); FAILED(hr)) {
            report.error = hr_text(L"レイトレーシングの途中で GPU が止まりました", hr);
            ok = false;
        }
    }
    const auto t_submitted = std::chrono::steady_clock::now();
    report.copies_in_view = copies_in_view_;
    report.submit_ms = std::chrono::duration<double, std::milli>(t_submitted - t_start).count();
    if (ok && params.measure_gpu) {
        // GPU の完了を待つ (最大 measure_wait_ms。レイトレーシングは長くかかるので 2 分)。検証用なので待つ。本番では次のフレームで読むなど待たない形にする
        const auto limit = std::chrono::milliseconds(report.ray_passes > 0 ? 120000 : params.measure_wait_ms);
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
        const auto start = std::chrono::steady_clock::now();
        const auto wait_for = [&](ID3D11Query* query, void* data, UINT size) {
            HRESULT hr = S_FALSE;
            while ((hr = ctx->GetData(query, data, size, 0)) == S_FALSE) {
                if (std::chrono::steady_clock::now() - start > limit) break;
                Sleep(report.ray_passes > 0 ? 1 : 0);
            }
            return hr == S_OK;
        };
        UINT64 t0 = 0, t1 = 0;
        // 終わりの時刻も待つ (disjoint が先に届く環境がある。M2-59)
        if (wait_for(q_disjoint_.Get(), &disjoint, sizeof(disjoint)) && wait_for(q_end_.Get(), &t1, sizeof(t1)) &&
            wait_for(q_begin_.Get(), &t0, sizeof(t0)) && !disjoint.Disjoint && disjoint.Frequency > 0 && t1 >= t0) {
            const double to_ms = 1000.0 / static_cast<double>(disjoint.Frequency);
            report.gpu_ms = static_cast<double>(t1 - t0) * to_ms;
            UINT64 at[3] = {};
            bool timed = report.ray_passes > 1;
            for (std::size_t i = 0; timed && i < ray_times_.size(); ++i) timed = ctx->GetData(ray_times_[i].Get(), &at[i], sizeof(at[i]), 0) == S_OK;
            if (timed && at[1] >= at[0] && at[2] >= at[1]) {
                report.ray_surface_ms = static_cast<double>(at[1] - at[0]) * to_ms;
                report.ray_trace_ms = static_cast<double>(at[2] - at[1]) * to_ms;
            }
        }
        report.wait_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_submitted).count();
    }
    report.ok = ok;
    return ok;
}

}  // namespace text3d::win
