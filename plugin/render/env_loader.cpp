#include "env_loader.hpp"

#include <chrono>
#include <exception>
#include <list>
#include <mutex>
#include <utility>
#include <variant>

#include "d3d_renderer.hpp"
#include "image_file.hpp"

namespace text3d::win {

namespace {

struct CacheEntry {
    FileStamp stamp;
    std::shared_ptr<const EnvMips> env;
    std::wstring error;
    bool hdr = false;
};

std::mutex g_mutex;
std::list<CacheEntry> g_cache;  // 前ほど最近使った

CacheEntry load(const FileStamp& stamp) try {
    CacheEntry e;
    e.stamp = stamp;
    ImageReadOptions options;
    options.shrink_width = kEnvWidth;
    ImageData data;
    if (!read_image_file(stamp.path, options, data, e.error)) return e;
    EnvImage img;
    if (auto* hdr = std::get_if<EnvImage>(&data)) {
        e.hdr = true;
        img = std::move(*hdr);
    } else if (const auto* rgba = std::get_if<Rgba8Image>(&data)) {
        img = environment_from_srgb8(rgba->pixels.data(), rgba->width, rgba->height, rgba->width * 4);
        expand_ldr_highlights(img, kLdrHighlightGain);
    }
    e.env = environment_from_image(img);
    if (!e.env) e.error = L"画像が空です";
    return e;
} catch (const std::exception&) {
    // 16K の HDRI など、とても大きな画像
    CacheEntry e;
    e.stamp = stamp;
    e.error = L"メモリが足りません";
    return e;
}

}  // namespace

EnvFileResult load_environment_file(const std::wstring& path) {
    EnvFileResult r;
    FileStamp stamp;
    if (path.empty() || !stamp_of(path, stamp)) {
        r.error = L"ファイルが見つかりません";
        return r;
    }
    const std::lock_guard lock(g_mutex);
    for (auto it = g_cache.begin(); it != g_cache.end(); ++it) {
        if (it->stamp == stamp) {
            g_cache.splice(g_cache.begin(), g_cache, it);
            r.env = it->env;
            r.error = it->error;
            r.high_dynamic_range = it->hdr;
            return r;
        }
    }
    // 読むのは数百 ms かかるが、同じファイルを 2 回読まないよう鍵をかけたまま読む
    const auto t0 = std::chrono::steady_clock::now();
    CacheEntry e = load(stamp);
    r.load_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    r.env = e.env;
    r.error = e.error;
    r.high_dynamic_range = e.hdr;
    // 同じパスの古い版は捨てる
    g_cache.remove_if([&](const CacheEntry& c) { return c.stamp.path == stamp.path; });
    g_cache.push_front(std::move(e));
    while (g_cache.size() > static_cast<size_t>(kEnvFileCacheSize)) g_cache.pop_back();
    return r;
}

}  // namespace text3d::win
