#include "texture_cache.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <future>
#include <list>
#include <utility>
#include <variant>

#include "env_loader.hpp"
#include "text3d/half.hpp"
#include "text3d/parallel.hpp"
#include "text3d/pbr.hpp"

namespace text3d::win {

// GPU へ送れる形にした画像 (大きい順の全部の段)
struct DecodedLevel {
    UINT width = 0, height = 0;
    std::vector<std::uint8_t> bytes;
};
enum class PixelKind { Unorm8, Unorm16, Half, Rgb9e5 };  // 8 ビット / 16 ビット (データだけ) / リニアの HDR (.hdr・.exr など) / 背景の景色
struct DecodedTexture {
    std::vector<DecodedLevel> levels;
    PixelKind kind = PixelKind::Unorm8;
    ChannelRanges ranges{};
    std::size_t bytes = 0;
    std::wstring error;
};

namespace {

using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;

double seconds(Clock::duration d) { return std::chrono::duration<double>(d).count(); }

using DecodedPtr = std::shared_ptr<const DecodedTexture>;

void add_levels(DecodedTexture& out, EnvImage&& img) {
    out.kind = PixelKind::Half;
    for (const EnvImage& m : build_mips(std::move(img))) {
        DecodedLevel lv{static_cast<UINT>(m.width), static_cast<UINT>(m.height), {}};
        lv.bytes.resize(m.texels.size() * 8);
        auto* p = reinterpret_cast<std::uint16_t*>(lv.bytes.data());
        for (const Vec3& t : m.texels) {
            // 半精度の範囲を超える明るさは一番大きな値に (無限大にしない)
            *p++ = float_to_half(std::min(t.x, 65504.0f));
            *p++ = float_to_half(std::min(t.y, 65504.0f));
            *p++ = float_to_half(std::min(t.z, 65504.0f));
            *p++ = float_to_half(1.0f);
        }
        out.levels.push_back(std::move(lv));
    }
}

void add_levels(DecodedTexture& out, Rgba16Image&& img) {
    out.kind = PixelKind::Unorm16;
    for (const Rgba16Image& m : build_mips(std::move(img))) {
        const auto* p = reinterpret_cast<const std::uint8_t*>(m.pixels.data());
        out.levels.push_back({static_cast<UINT>(m.width), static_cast<UINT>(m.height), {p, p + m.pixels.size() * 2}});
    }
}

// 背景の景色 (M2-20)。縮小版は環境の鏡の縮小版と同じで、太陽が広い範囲を真っ白にしないように抑えてから作る
void add_backdrop_levels(DecodedTexture& out, EnvImage&& img) {
    out.kind = PixelKind::Rgb9e5;
    const auto add = [&out](const EnvImage& m) {
        DecodedLevel lv{static_cast<UINT>(m.width), static_cast<UINT>(m.height), {}};
        lv.bytes.resize(m.texels.size() * 4);
        auto* const p = reinterpret_cast<std::uint32_t*>(lv.bytes.data());
        const auto width = static_cast<std::size_t>(m.width);
        parallel_for(static_cast<std::size_t>(m.height), [&](std::size_t y) {
            for (std::size_t i = y * width; i < (y + 1) * width; ++i) p[i] = pack_rgb9e5(m.texels[i]);
        });
        out.levels.push_back(std::move(lv));
    };
    add(img);
    limit_peak(img, kMirrorMipPeak);
    const std::vector<EnvImage> mips = build_mips(std::move(img));
    for (std::size_t i = 1; i < mips.size(); ++i) add(mips[i]);
}

// 縦横が max_size 以下の段だけを残す (0 なら全部)
void keep_small(DecodedTexture& d, int max_size) {
    if (max_size <= 0) return;
    const auto small = std::find_if(d.levels.begin(), d.levels.end(),
                                    [&](const DecodedLevel& lv) { return std::max(lv.width, lv.height) <= static_cast<UINT>(max_size); });
    if (small != d.levels.end()) d.levels.erase(d.levels.begin(), small);
}

DecodedPtr decode(const FileStamp& file, TextureUse use, int max_size) {
    auto out = std::make_shared<DecodedTexture>();
    const bool color = use == TextureUse::Color;
    try {
        if (use == TextureUse::Backdrop) {
            EnvImage img;
            bool hdr = false;
            if (!read_environment_image(file.path, kBackdropWidth, img, hdr, out->error)) return out;
            if (img.width > kBackdropWidth || img.height > kBackdropWidth) img = resample_equirect(img, kBackdropWidth);
            if (!img.empty()) add_backdrop_levels(*out, std::move(img));
            if (out->levels.empty()) out->error = L"画像が空です";
            for (const DecodedLevel& lv : out->levels) out->bytes += lv.bytes.size();
            return out;
        }
        ImageReadOptions options;
        options.keep_16bit = !color;
        options.image = file.image;
        options.max_side = max_size * 2;  // 残りは縮小版を作るときに (細かい模様がちらつかないように)
        ImageData data;
        if (!read_image_file(file.path, options, data, out->error)) return out;
        if (!color) out->ranges = std::visit([](const auto& image) { return channel_ranges(image); }, data);
        if (auto* rgba = std::get_if<Rgba8Image>(&data)) {
            for (Rgba8Image& m : build_mips(std::move(*rgba), color)) {
                out->levels.push_back({static_cast<UINT>(m.width), static_cast<UINT>(m.height), std::move(m.pixels)});
            }
        } else if (auto* wide = std::get_if<Rgba16Image>(&data)) {
            add_levels(*out, std::move(*wide));
        } else if (auto* hdr = std::get_if<EnvImage>(&data)) {
            add_levels(*out, std::move(*hdr));
        }
    } catch (const std::exception&) {
        out->levels.clear();
        out->error = L"メモリが足りません";
        return out;
    }
    if (out->levels.empty()) out->error = L"画像が空です";
    keep_small(*out, max_size);
    for (const DecodedLevel& lv : out->levels) out->bytes += lv.bytes.size();
    return out;
}

// 読んだ画素の作り置き (プロセスで 1 つ)。エディタと本体が続けて使うので、GPU へ送った後も少しの間持つ
struct CpuEntry {
    FileStamp stamp;
    TextureUse use = TextureUse::Color;
    int max_size = 0;
    std::shared_future<DecodedPtr> decoded;
    Clock::time_point used;
};
std::mutex g_cpu_mutex;
std::list<CpuEntry> g_cpu;  // 前ほど最近使った

bool ready(const CpuEntry& e) { return e.decoded.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }

struct DecodeFile {
    FileStamp stamp;
    TextureUse use = TextureUse::Color;
    int max_size = 0;
};
// 読む (作り置きがあればそれ。ほかのスレッドが読んでいる途中なら待つ)。decoded: 今回読んだ数
std::vector<DecodedPtr> decode_all(const std::vector<DecodeFile>& files, int& decoded) {
    std::vector<std::shared_future<DecodedPtr>> futures(files.size());
    std::vector<std::promise<DecodedPtr>> promises(files.size());
    std::vector<std::size_t> mine;
    {
        const std::lock_guard lock(g_cpu_mutex);
        const auto now = Clock::now();
        for (std::size_t i = 0; i < files.size(); ++i) {
            const auto it = std::find_if(g_cpu.begin(), g_cpu.end(), [&](const CpuEntry& e) {
                return e.use == files[i].use && e.max_size == files[i].max_size && e.stamp == files[i].stamp;
            });
            if (it != g_cpu.end()) {
                it->used = now;
                futures[i] = it->decoded;
                g_cpu.splice(g_cpu.begin(), g_cpu, it);
                continue;
            }
            futures[i] = promises[i].get_future().share();
            g_cpu.push_front({files[i].stamp, files[i].use, files[i].max_size, futures[i], now});
            mine.push_back(i);
        }
    }
    parallel_for(mine.size(), [&](std::size_t k) {
        const std::size_t i = mine[k];
        promises[i].set_value(decode(files[i].stamp, files[i].use, files[i].max_size));
    });
    decoded += static_cast<int>(mine.size());
    std::vector<DecodedPtr> out;
    out.reserve(files.size());
    for (const auto& f : futures) out.push_back(f.get());
    return out;
}

void trim_cpu(Clock::time_point now) {
    const std::lock_guard lock(g_cpu_mutex);
    std::size_t total = 0;
    for (auto it = g_cpu.begin(); it != g_cpu.end();) {
        if (!ready(*it)) {
            ++it;
            continue;
        }
        total += it->decoded.get()->bytes;
        if (total > kTextureCpuLimit || seconds(now - it->used) > kTextureKeepSeconds) {
            total -= it->decoded.get()->bytes;
            it = g_cpu.erase(it);
        } else {
            ++it;
        }
    }
}

// 小さな絵 (画面に出す 8 ビットの値。8・16 ビットの画像はそのまま。HDR は 1 で切り、色なら sRGB に直す)
void make_thumb(ID3D11Device* device, const DecodedTexture& d, bool color, TextureResult& out) {
    const auto it = std::find_if(d.levels.begin(), d.levels.end(),
                                 [](const DecodedLevel& lv) { return std::max(lv.width, lv.height) <= 128u; });
    if (it == d.levels.end() || d.kind == PixelKind::Rgb9e5) return;
    std::vector<std::uint8_t> px = it->bytes;
    if (d.kind != PixelKind::Unorm8) {
        px.resize(std::size_t{it->width} * it->height * 4);
        const auto* src = reinterpret_cast<const std::uint16_t*>(it->bytes.data());
        for (std::size_t i = 0; i < px.size(); ++i) {
            const float v = d.kind == PixelKind::Half ? std::clamp(half_to_float(src[i]), 0.0f, 1.0f)
                                                      : static_cast<float>(src[i]) / 65535.0f;
            const bool curve = color && d.kind == PixelKind::Half && i % 4 != 3;
            px[i] = static_cast<std::uint8_t>(std::lround((curve ? linear_to_srgb(v) : v) * 255.0f));
        }
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = it->width;
    td.Height = it->height;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA init{px.data(), it->width * 4, 0};
    ComPtr<ID3D11Texture2D> tex;
    if (SUCCEEDED(device->CreateTexture2D(&td, &init, &tex))) device->CreateShaderResourceView(tex.Get(), nullptr, &out.thumb);
}

// 画像全体の平均 (一番小さい段 = 1×1 の画素。色はリニアに直す)
Texel average_of(const DecodedTexture& d, bool color) {
    const std::vector<std::uint8_t>& px = d.levels.back().bytes;
    if (d.kind == PixelKind::Rgb9e5) return {};
    const auto value = [&](std::size_t i) {
        if (d.kind == PixelKind::Unorm8) {
            const float v = static_cast<float>(px[i]) / 255.0f;
            return color && i != 3 ? srgb_to_linear(v) : v;
        }
        std::uint16_t raw = 0;
        std::memcpy(&raw, px.data() + i * 2, 2);
        return d.kind == PixelKind::Half ? half_to_float(raw) : static_cast<float>(raw) / 65535.0f;
    };
    return {value(0), value(1), value(2), value(3)};
}

bool upload(ID3D11Device* device, const DecodedTexture& d, bool color, TextureResult& out) {
    std::vector<D3D11_SUBRESOURCE_DATA> init(d.levels.size());
    const UINT pixel = d.kind == PixelKind::Unorm8 || d.kind == PixelKind::Rgb9e5 ? 4u : 8u;
    for (std::size_t i = 0; i < init.size(); ++i) {
        init[i].pSysMem = d.levels[i].bytes.data();
        init[i].SysMemPitch = d.levels[i].width * pixel;
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = d.levels.front().width;
    td.Height = d.levels.front().height;
    td.MipLevels = static_cast<UINT>(d.levels.size());
    td.ArraySize = 1;
    td.Format = d.kind == PixelKind::Half      ? DXGI_FORMAT_R16G16B16A16_FLOAT
                : d.kind == PixelKind::Unorm16 ? DXGI_FORMAT_R16G16B16A16_UNORM
                : d.kind == PixelKind::Rgb9e5  ? DXGI_FORMAT_R9G9B9E5_SHAREDEXP
                : color                        ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
                                               : DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> tex;
    HRESULT hr = device->CreateTexture2D(&td, init.data(), &tex);
    if (SUCCEEDED(hr)) hr = device->CreateShaderResourceView(tex.Get(), nullptr, &out.srv);
    if (FAILED(hr)) {
        out.srv.Reset();
        out.error = L"GPU へ画像を送れません (メモリ不足など)";
        return false;
    }
    out.width = td.Width;
    out.height = td.Height;
    out.ranges = d.ranges;
    out.average = average_of(d, color);
    make_thumb(device, d, color, out);
    return true;
}

std::mutex g_registry_mutex;
std::map<ID3D11Device*, std::weak_ptr<TextureCache>> g_registry;

}  // namespace

std::shared_ptr<const HeightPixels> load_height_pixels(const TextureRequest& request, int channel, bool invert, int max_size) {
    struct File {
        bool exists = false;
        FileStamp stamp;
        Clock::time_point at;
    };
    struct Ready {
        FileStamp stamp;
        int channel = 0;
        bool invert = false;
        int max_size = 0;
        std::shared_ptr<const HeightPixels> pixels;  // null = 読めなかった
    };
    constexpr std::size_t kKeep = 32;
    static std::mutex mutex;
    static std::unordered_map<std::wstring, File> files;
    static std::list<Ready> ready_list;  // 前ほど最近使った
    static std::uint64_t next_id = 0;
    const std::lock_guard lock(mutex);
    const auto now = Clock::now();
    if (files.size() > 256) std::erase_if(files, [&](const auto& kv) { return seconds(now - kv.second.at) > kTextureKeepSeconds; });
    const File* file = nullptr;
    for (const std::wstring& path : request.paths) {
        const auto [it, inserted] = files.try_emplace(path);
        if (inserted || seconds(now - it->second.at) > 1.0) {
            it->second.exists = !path.empty() && stamp_of(path, it->second.stamp);
            it->second.at = now;
        }
        if (it->second.exists) {
            file = &it->second;
            break;
        }
    }
    if (!file) return nullptr;
    Ready want{file->stamp, std::clamp(channel, 0, 3), invert, max_size, nullptr};
    want.stamp.image = request.image;
    for (auto it = ready_list.begin(); it != ready_list.end(); ++it) {
        if (it->stamp == want.stamp && it->channel == want.channel && it->invert == invert && it->max_size == max_size) {
            ready_list.splice(ready_list.begin(), ready_list, it);
            return it->pixels;
        }
    }
    int decoded = 0;
    const DecodedPtr d = decode_all({{want.stamp, TextureUse::Data, 0}}, decoded).front();
    if (d->error.empty() && !d->levels.empty()) {
        const auto level = std::find_if(d->levels.begin(), d->levels.end(), [&](const DecodedLevel& lv) {
            return static_cast<int>(std::max(lv.width, lv.height)) <= std::max(max_size, 1);
        });
        const DecodedLevel& lv = level == d->levels.end() ? d->levels.back() : *level;
        auto px = std::make_shared<HeightPixels>();
        px->width = static_cast<int>(lv.width);
        px->height = static_cast<int>(lv.height);
        px->range = height_range(d->ranges, want.channel, invert);
        px->id = ++next_id;
        px->values.resize(std::size_t{lv.width} * lv.height);
        const auto* wide = reinterpret_cast<const std::uint16_t*>(lv.bytes.data());
        for (std::size_t i = 0; i < px->values.size(); ++i) {
            const std::size_t at = i * 4 + static_cast<std::size_t>(want.channel);
            const float v = d->kind == PixelKind::Unorm8    ? static_cast<float>(lv.bytes[at]) / 255.0f
                            : d->kind == PixelKind::Unorm16 ? static_cast<float>(wide[at]) / 65535.0f
                                                            : std::clamp(half_to_float(wide[at]), 0.0f, 1.0f);
            px->values[i] = invert ? 1.0f - v : v;
        }
        want.pixels = std::move(px);
    }
    ready_list.push_front(want);
    while (ready_list.size() > kKeep) ready_list.pop_back();
    return want.pixels;
}

void preload_texture(TextureRequest& request) {
    for (const std::wstring& path : request.paths) {
        FileStamp stamp;
        if (path.empty() || !stamp_of(path, stamp)) continue;
        stamp.image = request.image;
        int decoded = 0;
        request.pixels = decode_all({{stamp, request.use(), request.max_size}}, decoded).front();
        request.known = std::move(stamp);
        return;
    }
}

std::shared_ptr<TextureCache> TextureCache::for_device(ID3D11Device* device) {
    const std::lock_guard lock(g_registry_mutex);
    std::erase_if(g_registry, [](const auto& kv) { return kv.second.expired(); });
    // 作り置きはデバイスを放さないので、生きている間に同じアドレスの別のデバイスはできない
    if (const auto it = g_registry.find(device); it != g_registry.end()) {
        if (auto cache = it->second.lock()) return cache;
    }
    auto cache = std::make_shared<TextureCache>(device);
    g_registry[device] = cache;
    return cache;
}

const TextureCache::Checked& TextureCache::check(const std::wstring& path, Clock::time_point now) {
    const auto [it, inserted] = checked_.try_emplace(path);
    Checked& c = it->second;
    if (inserted || seconds(now - c.at) > 1.0) {
        c.exists = !path.empty() && stamp_of(path, c.stamp);
        c.at = now;
    }
    return c;
}

std::vector<TextureResult> TextureCache::get(std::span<const TextureRequest> requests, TextureStats& stats) {
    const std::lock_guard lock(mutex_);
    const auto now = Clock::now();
    std::vector<TextureResult> out(requests.size());
    std::vector<Entry*> found(requests.size(), nullptr);
    std::vector<DecodeFile> missing;
    std::vector<Entry*> missing_entries;
    for (std::size_t i = 0; i < requests.size(); ++i) {
        const FileStamp* file = requests[i].pixels ? &requests[i].known : nullptr;
        for (const std::wstring& path : requests[i].paths) {
            if (file) break;
            if (const Checked& c = check(path, now); c.exists) file = &c.stamp;
        }
        if (!file) {
            out[i].error = L"ファイルが見つかりません";
            continue;
        }
        FileStamp stamp = *file;
        stamp.image = requests[i].image;
        Entry& e = entries_[{stamp.path, stamp.image, requests[i].use(), requests[i].max_size}];  // map なので、足しても場所は変わらない
        e.used = now;
        found[i] = &e;
        if (e.stamp == stamp) continue;  // 読んである (読めなかったことも覚えている)
        e = Entry{stamp, {}, 0, now};
        if (requests[i].pixels) {
            const DecodedTexture& d = *requests[i].pixels;
            e.result.error = d.error;
            if (d.error.empty() && upload(device_.Get(), d, requests[i].use() == TextureUse::Color, e.result)) {
                e.bytes = d.bytes;
                ++stats.uploaded;
            }
            continue;
        }
        missing.push_back({std::move(stamp), requests[i].use(), requests[i].max_size});
        missing_entries.push_back(&e);
    }
    if (!missing.empty()) {
        const std::vector<DecodedPtr> decoded = decode_all(missing, stats.decoded);
        ++revision_;
        for (std::size_t k = 0; k < missing.size(); ++k) {
            Entry& e = *missing_entries[k];
            if (!decoded[k]->error.empty()) {
                e.result.error = decoded[k]->error;
            } else if (upload(device_.Get(), *decoded[k], missing[k].use == TextureUse::Color, e.result)) {
                e.bytes = decoded[k]->bytes;
                ++stats.uploaded;
            }
        }
        stats.load_ms += std::chrono::duration<double, std::milli>(Clock::now() - now).count();
    }
    for (std::size_t i = 0; i < requests.size(); ++i) {
        if (found[i]) out[i] = found[i]->result;
    }
    trim(now);
    return out;
}

void TextureCache::trim(Clock::time_point now) {
    std::erase_if(entries_, [&](const auto& kv) { return seconds(now - kv.second.used) > kTextureKeepSeconds; });
    std::erase_if(checked_, [&](const auto& kv) { return seconds(now - kv.second.at) > kTextureKeepSeconds; });
    std::size_t total = 0;
    for (const auto& [key, e] : entries_) total += e.bytes;
    while (total > kTextureGpuLimit) {
        auto oldest = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->second.used == now || it->second.bytes == 0) continue;  // 今のフレームで使っている
            if (oldest == entries_.end() || it->second.used < oldest->second.used) oldest = it;
        }
        if (oldest == entries_.end()) break;
        total -= oldest->second.bytes;
        entries_.erase(oldest);
    }
    trim_cpu(now);
}

}  // namespace text3d::win
