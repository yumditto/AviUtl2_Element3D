// 描画 (Renderer) の環境: 環境の画像・ライトの配光・背景・大気の空 (docs/code-map.md)
#include "renderer_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>

#include "text3d/half.hpp"

namespace text3d::win {

namespace {

// 既定の環境マップの大きさ: 幅 1024 (鏡の映り込み用) から 6 段 (粗さ 0, 0.2, …, 1.0)
constexpr int kEnvLevels = 6;
constexpr int kEnvSamples = 64;

}  // namespace

const EnvMips& default_environment() { return preset_environment(EnvPreset::Studio); }

const EnvMips& preset_environment(EnvPreset preset) {
    // 種類ごとに初めて使うときに作り、終了まで持つ (1 つ 数百 ms・約 11 MB)
    static std::mutex mutex;
    static std::unique_ptr<EnvMips> cache[kEnvPresetCount];
    int i = static_cast<int>(preset);
    if (i < 0 || i >= kEnvPresetCount) i = 0;
    std::lock_guard lock(mutex);
    if (!cache[i]) {
        cache[i] = std::make_unique<EnvMips>(
            prefilter_environment(make_preset_environment(static_cast<EnvPreset>(i), kEnvWidth), kEnvLevels, kEnvSamples));
    }
    return *cache[i];
}

std::shared_ptr<const EnvMips> environment_from_image(const EnvImage& image, int width) {
    if (image.empty()) return nullptr;
    return std::make_shared<const EnvMips>(prefilter_environment(resample_equirect(image, width), kEnvLevels, kEnvSamples));
}

bool Renderer::ensure_environment(const EnvMips& env, RenderReport& report) {
    // 同じ番号なら送り直さない (番号は prefilter_environment が作るたびに変える。0 は番号なし → アドレスで見る)
    if (env_srv_ && (env.id != 0 ? env_id_ == env.id : env_source_ == &env)) return true;
    env_mirror_tex_.Reset();
    env_mirror_srv_.Reset();
    env_tex_.Reset();
    env_srv_.Reset();
    env_source_ = nullptr;
    env_id_ = 0;
    if (env.empty()) {
        report.error = L"環境マップが空";
        return false;
    }
    const auto t0 = std::chrono::steady_clock::now();
    // 縦横が半分ずつになっている段までを 1 枚のテクスチャのミップにする
    const auto make_texture = [this](const std::vector<const EnvImage*>& images, ComPtr<ID3D11Texture2D>& tex,
                                     ComPtr<ID3D11ShaderResourceView>& srv) {
        const EnvImage& base = *images.front();
        UINT levels = 0;
        for (const EnvImage* lv : images) {
            if (lv->width != std::max(1, base.width >> levels) || lv->height != std::max(1, base.height >> levels)) break;
            ++levels;
        }
        std::vector<std::vector<std::uint16_t>> data(levels);
        std::vector<D3D11_SUBRESOURCE_DATA> init(levels);
        for (UINT i = 0; i < levels; ++i) {
            const EnvImage& lv = *images[i];
            data[i].resize(lv.texels.size() * 4);
            for (size_t k = 0; k < lv.texels.size(); ++k) {
                const Vec3 c = fit_half_range(lv.texels[k]);
                data[i][k * 4 + 0] = float_to_half(c.x);
                data[i][k * 4 + 1] = float_to_half(c.y);
                data[i][k * 4 + 2] = float_to_half(c.z);
                data[i][k * 4 + 3] = float_to_half(1.0f);
            }
            init[i].pSysMem = data[i].data();
            init[i].SysMemPitch = static_cast<UINT>(lv.width) * 8u;
        }
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(base.width);
        td.Height = static_cast<UINT>(base.height);
        td.MipLevels = levels;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const HRESULT hr = device_->CreateTexture2D(&td, init.data(), &tex);
        return SUCCEEDED(hr) ? device_->CreateShaderResourceView(tex.Get(), nullptr, &srv) : hr;
    };
    // 鏡 (粗さ 0) はふつうの縮小版付き、粗さ 1 段目からは別のテクスチャ (同じ絵を 2 回持たない)。
    // prefilter_environment は必ず 2 段以上作る
    std::vector<const EnvImage*> mirror{&env.levels.front()}, rough;
    for (const EnvImage& lv : env.mirror_mips) mirror.push_back(&lv);
    for (size_t i = 1; i < env.levels.size(); ++i) rough.push_back(&env.levels[i]);
    if (rough.empty()) rough.push_back(&env.levels.front());
    HRESULT hr = make_texture(mirror, env_mirror_tex_, env_mirror_srv_);
    if (SUCCEEDED(hr)) hr = make_texture(rough, env_tex_, env_srv_);
    if (FAILED(hr)) {
        report.error = hr_text(L"環境マップのテクスチャを作れません", hr);
        env_mirror_tex_.Reset();
        env_mirror_srv_.Reset();
        env_tex_.Reset();
        env_srv_.Reset();
        return false;
    }
    D3D11_TEXTURE2D_DESC made{};
    env_tex_->GetDesc(&made);
    env_source_ = &env;
    env_id_ = env.id;
    env_inv_average_ = 1.0f / std::max(env.average, 1e-4f);
    env_max_level_ = static_cast<float>(made.MipLevels);  // 粗さ 1 = env_map の最後の段 (鏡の段を 0 と数える)
    report.env_upload_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

bool Renderer::ensure_light_profiles(const std::vector<LightProfileImage>& profiles, RenderReport& report) {
    if (profiles.empty()) return true;  // 使わない間も持っておく (小さい)
    std::vector<std::uint64_t> ids;
    for (const LightProfileImage& p : profiles) ids.push_back(p.id);
    if (profile_srv_ && ids == profile_ids_) return true;
    profile_srv_.Reset();
    profile_ids_.clear();
    const int width = profiles.front().width, height = profiles.front().height;
    std::vector<std::vector<std::uint16_t>> data;
    std::vector<D3D11_SUBRESOURCE_DATA> init;
    for (const LightProfileImage& p : profiles) {
        const std::size_t n = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        std::vector<std::uint16_t> half(n);
        if (p.texels && p.width == width && p.height == height) std::transform(p.texels, p.texels + n, half.begin(), float_to_half);
        data.push_back(std::move(half));
        init.push_back({data.back().data(), static_cast<UINT>(width) * 2u, 0});
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(width);
    td.Height = static_cast<UINT>(height);
    td.MipLevels = 1;
    td.ArraySize = static_cast<UINT>(profiles.size());
    td.Format = DXGI_FORMAT_R16_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> tex;
    HRESULT hr = device_->CreateTexture2D(&td, init.data(), &tex);
    if (SUCCEEDED(hr)) {
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};  // 1 枚でも配列として読む
        vd.Format = td.Format;
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        vd.Texture2DArray.MipLevels = 1;
        vd.Texture2DArray.ArraySize = td.ArraySize;
        hr = device_->CreateShaderResourceView(tex.Get(), &vd, &profile_srv_);
    }
    if (FAILED(hr)) {
        report.error = hr_text(L"配光のテクスチャを作れません", hr);
        return false;
    }
    profile_ids_ = std::move(ids);
    return true;
}

static_assert(sizeof(Renderer::BackgroundConstants) == 160, "background.hlsl の cbuffer Background と合わせる");

// 環境を背景に描けるなら、描くための値を c に入れる
bool Renderer::background_constants(const FrameParams& params, BackgroundConstants& c) const {
    const auto unit = [](float v, float fallback) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : fallback; };
    c = {};
    c.opacity = unit(params.background.opacity, 0.0f);
    ViewRays rays;
    // レンズの位置をずらしているときは、無限に遠い物のぼけの半径だけずれる
    Mat4 view_proj = params.view_proj;
    if (lens_) {
        const float far_radius = lens_->slabs.back().offset;
        for (int i = 0; i < 4; ++i) {
            view_proj.m[0][i] += (far_radius * lens_->at.x + lens_->jitter.x) * view_proj.m[3][i];
            view_proj.m[1][i] += (far_radius * lens_->at.y + lens_->jitter.y) * view_proj.m[3][i];
        }
    }
    if (params.view_mode != 0 || c.opacity <= 0.0f || !view_rays(view_proj, params.env_rotation_deg, sanitized(params.env_adjust), rays)) {
        return false;
    }
    const auto put = [](float (&out)[3], Vec3 v) {
        out[0] = v.x;
        out[1] = v.y;
        out[2] = v.z;
    };
    put(c.center, rays.center);
    put(c.right, rays.right);
    put(c.down, rays.down);
    c.level = unit(params.background.blur, 0.0f) * env_max_level_;
    const float bright = std::isfinite(params.background.brightness) ? std::max(params.background.brightness, 0.0f) : 1.0f;
    c.scale = params.env_intensity * bright * params.exposure;
    c.size[0] = static_cast<float>(width_);
    c.size[1] = static_cast<float>(height_);
    const EnvAdjust adjust = sanitized(params.env_adjust);
    c.inv_average = env_inv_average_;
    c.contrast = adjust.contrast;
    put(c.tint, adjust.tint);
    c.saturation = adjust.saturation;
    c.colors = adjust.colors() ? 1u : 0u;
    if (const AtmosphereSky* sky = params.background.sky; sky && sky_srv_ && sky_id_ == sky->id()) {
        const AtmosphereSky::Drawing& d = sky->drawing();
        c.sky = 1u;
        c.sun_side[0] = d.sun_side.x;
        c.sun_side[1] = d.sun_side.y;
        put(c.sun, d.sun);
        c.sky_gain = d.gain;
        put(c.disc, d.disc);
        c.disc_radius = d.disc_radius;
        put(c.ground, d.ground);
        put(c.haze, d.haze);
    }
    return true;
}

// 大気の空の表を GPU へ送る (空気・もや・何度も散らばった光を横に並べた 1 枚)。作れなければ環境の画像を描く
void Renderer::ensure_sky(const FrameParams& params) {
    const AtmosphereSky* sky = params.background.opacity > 0.0f ? params.background.sky : nullptr;
    if (!sky || (sky_srv_ && sky_id_ == sky->id())) return;
    sky_srv_.Reset();
    constexpr std::size_t kRows = AtmosphereSky::kRows, kColumns = AtmosphereSky::kColumns;
    std::vector<float> data(kRows * kColumns * 3 * 4);
    for (std::size_t i = 0; i < kRows * kColumns; ++i) {
        const AtmosphereSky::Entry& e = sky->table()[i];
        const Vec3 parts[3] = {e.rayleigh, e.mie, e.multi};
        for (std::size_t k = 0; k < 3; ++k) {
            float* to = &data[(i / kColumns * kColumns * 3 + k * kColumns + i % kColumns) * 4];
            to[0] = parts[k].x;
            to[1] = parts[k].y;
            to[2] = parts[k].z;
        }
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(kColumns * 3);
    td.Height = static_cast<UINT>(kRows);
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA init{data.data(), td.Width * 16u, 0};
    ComPtr<ID3D11Texture2D> tex;
    if (SUCCEEDED(device_->CreateTexture2D(&td, &init, &tex)) && SUCCEEDED(device_->CreateShaderResourceView(tex.Get(), nullptr, &sky_srv_))) {
        sky_id_ = sky->id();
    }
}

// 今の描画先に描いてある絵の下に環境を敷く (深度は見ない・書かない)。シェーダ・定数・画像は、この後で描く物が付け直す
void Renderer::draw_background(ID3D11DeviceContext* ctx, const BackgroundConstants& c) {
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(background_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(background_cb_.Get(), 0);
    ctx->OMSetDepthStencilState(ds_off_.Get(), 0);
    ctx->OMSetBlendState(blend_under_.Get(), nullptr, 0xffffffff);
    ctx->RSSetState(rs_nocull_.Get());
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(background_vs_.Get(), nullptr, 0);
    ctx->PSSetShader(background_ps_.Get(), nullptr, 0);
    ctx->GSSetShader(nullptr, nullptr, 0);
    ctx->HSSetShader(nullptr, nullptr, 0);
    ctx->DSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer* cb = background_cb_.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ID3D11ShaderResourceView* srvs[3] = {env_srv_.Get(), backdrop_srv_ ? backdrop_srv_.Get() : env_mirror_srv_.Get(), sky_srv_.Get()};
    ctx->PSSetShaderResources(0, 3, srvs);
    ID3D11SamplerState* smp[2] = {env_sampler_.Get(), env_mirror_sampler_.Get()};
    ctx->PSSetSamplers(0, 2, smp);
    ctx->Draw(3, 0);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);  // この後の後処理・書き出しは上書き
}

}  // namespace text3d::win
