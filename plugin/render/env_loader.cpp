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
    int width = 0;
    std::shared_ptr<const EnvMips> env;
    std::wstring error;
    bool hdr = false;
};

std::mutex g_mutex;
std::list<CacheEntry> g_cache;  // 前ほど最近使った

CacheEntry load(const FileStamp& stamp, int width) try {
    CacheEntry e;
    e.stamp = stamp;
    e.width = width;
    EnvImage img;
    if (!read_environment_image(stamp.path, width, img, e.hdr, e.error)) return e;
    e.env = environment_from_image(img, width);
    if (!e.env) e.error = L"画像が空です";
    return e;
} catch (const std::exception&) {
    // 16K の HDRI など、とても大きな画像
    CacheEntry e;
    e.stamp = stamp;
    e.width = width;
    e.error = L"メモリが足りません";
    return e;
}

}  // namespace

bool read_environment_image(const std::wstring& path, int shrink_width, EnvImage& out, bool& high_dynamic_range, std::wstring& error) {
    ImageReadOptions options;
    options.shrink_width = shrink_width;
    ImageData data;
    if (!read_image_file(path, options, data, error)) return false;
    high_dynamic_range = std::holds_alternative<EnvImage>(data);
    if (auto* hdr = std::get_if<EnvImage>(&data)) {
        out = std::move(*hdr);
    } else if (const auto* rgba = std::get_if<Rgba8Image>(&data)) {
        out = environment_from_srgb8(rgba->pixels.data(), rgba->width, rgba->height, rgba->width * 4);
        expand_ldr_highlights(out, kLdrHighlightGain);
    }
    return true;
}

EnvFileResult load_environment_file(const std::wstring& path, int width) {
    EnvFileResult r;
    FileStamp stamp;
    if (path.empty() || !stamp_of(path, stamp)) {
        r.error = L"ファイルが見つかりません";
        return r;
    }
    const std::lock_guard lock(g_mutex);
    for (auto it = g_cache.begin(); it != g_cache.end(); ++it) {
        if (it->stamp == stamp && it->width == width) {
            g_cache.splice(g_cache.begin(), g_cache, it);
            r.env = it->env;
            r.error = it->error;
            r.high_dynamic_range = it->hdr;
            return r;
        }
    }
    // 読むのは数百 ms かかるが、同じファイルを 2 回読まないよう鍵をかけたまま読む
    const auto t0 = std::chrono::steady_clock::now();
    CacheEntry e = load(stamp, width);
    r.load_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    r.env = e.env;
    r.error = e.error;
    r.high_dynamic_range = e.hdr;
    // 同じパスの古い版は捨てる (解像度だけ違うものは残す: 2 つのシーンが違う解像度で使っていても、毎フレーム読み直さない)
    g_cache.remove_if([&](const CacheEntry& c) { return c.stamp.path == stamp.path && !(c.stamp == stamp); });
    g_cache.push_front(std::move(e));
    while (g_cache.size() > static_cast<size_t>(kEnvFileCacheSize)) g_cache.pop_back();
    return r;
}

}  // namespace text3d::win
