#include "environment_thumbs.hpp"

#include <cstdint>
#include <exception>
#include <utility>
#include <variant>

#include "image_file.hpp"
#include "text3d/environment_thumbnail.hpp"

namespace scene3d::plugin {

namespace {

text3d::Rgba8Image load_thumb(const std::wstring& path, const text3d::EnvAdjust& adjust, std::wstring& error) {
    text3d::win::ImageReadOptions options;
    options.shrink_width = kEnvironmentThumbWidth;
    text3d::win::ImageData data;
    if (!text3d::win::read_image_file(path, options, data, error)) return {};
    if (const auto* hdr = std::get_if<text3d::EnvImage>(&data)) return text3d::environment_thumbnail(*hdr, kEnvironmentThumbWidth, adjust);
    if (const auto* rgba = std::get_if<text3d::Rgba8Image>(&data)) {
        return text3d::environment_thumbnail(
            text3d::environment_from_srgb8(rgba->pixels.data(), rgba->width, rgba->height, rgba->width * 4), kEnvironmentThumbWidth,
            adjust);
    }
    return {};
}

}  // namespace

EnvironmentThumbnails::Thumb EnvironmentThumbnails::get(const std::wstring& path) { return request({path, path, -1, {}, {}}); }

EnvironmentThumbnails::Thumb EnvironmentThumbnails::get(text3d::EnvPreset preset) {
    const int n = static_cast<int>(preset);
    return request({L"preset:" + std::to_wstring(n), {}, n, text3d::Atmosphere{}, {}});
}

EnvironmentThumbnails::Thumb EnvironmentThumbnails::get(const Environment& environment, const std::wstring& path) {
    Job job{{}, path, path.empty() ? static_cast<int>(environment.preset) : -1, environment.sky(), environment.adjust};
    job.adjust.tint = text3d::srgb_to_linear(job.adjust.tint);
    const bool sky = environment.uses_atmosphere();
    if (!sky && !job.adjust.colors()) return path.empty() ? get(environment.preset) : get(path);
    // 絵に効く値を並べて鍵にする
    job.key = path + L"|" + std::to_wstring(job.preset);
    const auto add = [&](float v) { job.key += L"," + std::to_wstring(v); };
    for (const float v : {job.adjust.tint.x, job.adjust.tint.y, job.adjust.tint.z, job.adjust.saturation, job.adjust.contrast}) add(v);
    if (sky) {
        const text3d::Atmosphere& a = job.sky;
        for (const float v : {a.sun_elevation, a.sun_size, a.air, a.dust, a.ozone, a.ground.x, a.ground.y, a.ground.z}) add(v);
    }
    return request(std::move(job));
}

EnvironmentThumbnails::Thumb EnvironmentThumbnails::request(Job job) {
    const auto [it, added] = entries_.try_emplace(job.key);
    if (added) {
        ++waiting_;
        {
            const std::lock_guard lock(mutex_);
            jobs_.push_back(std::move(job));
            if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
        }
        wake_.notify_one();
    }
    const Entry& e = it->second;
    return {e.srv ? static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(e.srv.Get())) : ImTextureID{}, e.error};
}

void EnvironmentThumbnails::run() {
    for (;;) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
            if (stop_) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        Done d;
        d.key = std::move(job.key);
        try {
            if (job.preset >= 0) {
                const auto preset = static_cast<text3d::EnvPreset>(job.preset);
                d.image = text3d::environment_thumbnail(preset == text3d::EnvPreset::Atmosphere
                                                            ? text3d::make_atmosphere_environment(job.sky, kEnvironmentThumbWidth)
                                                            : text3d::make_preset_environment(preset, kEnvironmentThumbWidth),
                                                        kEnvironmentThumbWidth, job.adjust);
            } else {
                d.image = load_thumb(job.path, job.adjust, d.error);
            }
        } catch (const std::exception&) {
            d.error = L"メモリが足りません";
        }
        if (d.image.empty() && d.error.empty()) d.error = L"画像が空です";
        const std::lock_guard lock(mutex_);
        done_.push_back(std::move(d));
    }
}

bool EnvironmentThumbnails::upload(ID3D11Device* device) {
    std::deque<Done> done;
    {
        const std::lock_guard lock(mutex_);
        done.swap(done_);
    }
    for (Done& d : done) {
        --waiting_;
        const auto it = entries_.find(d.key);
        if (it == entries_.end()) continue;
        it->second.error = std::move(d.error);
        if (d.image.empty() || !device) continue;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(d.image.width);
        td.Height = static_cast<UINT>(d.image.height);
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const D3D11_SUBRESOURCE_DATA init{d.image.pixels.data(), td.Width * 4, 0};
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        if (SUCCEEDED(device->CreateTexture2D(&td, &init, &tex))) {
            device->CreateShaderResourceView(tex.Get(), nullptr, &it->second.srv);
        }
    }
    return !done.empty();
}

void EnvironmentThumbnails::reset() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
        jobs_.clear();
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    stop_ = false;
    done_.clear();
    entries_.clear();
    waiting_ = 0;
}

}  // namespace scene3d::plugin
