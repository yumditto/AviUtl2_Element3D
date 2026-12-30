#include "scene3d/thumb_cache.hpp"

#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <vector>

#include "model_internal.hpp"

namespace scene3d {

namespace fs = std::filesystem;

namespace {

constexpr char kMagic[4] = {'S', '3', 'T', '1'};
constexpr std::uint32_t kMaxSide = 4096;
constexpr const char* kExtension = ".thumb";

// ファイル: 印・鍵の長さ・横・縦・縮めた長さ・鍵・縮めた画素 (RGBA)
struct Header {
    char magic[4];
    std::uint32_t key = 0, width = 0, height = 0, packed = 0;
};
static_assert(sizeof(Header) == 20);

// ファイルの名前 (128 ビット。中の鍵とも比べるので、重なっても違う絵は出ない)
std::string file_name(std::string_view key) {
    std::uint64_t a = 14695981039346656037ull, b = 0x9E3779B97F4A7C15ull;
    for (const char c : key) {
        a = (a ^ static_cast<unsigned char>(c)) * 1099511628211ull;
        b = (b + static_cast<unsigned char>(c)) * 0xBF58476D1CE4E5B9ull;
        b ^= b >> 29;
    }
    char name[33];
    std::snprintf(name, sizeof(name), "%016llx%016llx", static_cast<unsigned long long>(a), static_cast<unsigned long long>(b));
    return std::string(name) + kExtension;
}

}  // namespace

std::optional<text3d::Rgba8Image> ThumbCache::load(std::string_view key) {
    if (folder_.empty()) return std::nullopt;
    const fs::path path = detail::fs_path(folder_) / file_name(key);
    std::ifstream in(path, std::ios::binary);
    Header h{};
    if (!in.read(reinterpret_cast<char*>(&h), sizeof(h)) || std::memcmp(h.magic, kMagic, sizeof(kMagic)) != 0) return std::nullopt;
    const std::size_t bytes = std::size_t{h.width} * h.height * 4;
    if (h.key != key.size() || h.width == 0 || h.height == 0 || h.width > kMaxSide || h.height > kMaxSide || h.packed > compressBound(static_cast<uLong>(bytes))) {
        return std::nullopt;
    }
    std::string stored(h.key, '\0');
    std::vector<Bytef> packed(h.packed);
    if (!in.read(stored.data(), static_cast<std::streamsize>(stored.size())) || stored != key ||
        !in.read(reinterpret_cast<char*>(packed.data()), static_cast<std::streamsize>(packed.size()))) {
        return std::nullopt;
    }
    in.close();
    text3d::Rgba8Image image{static_cast<int>(h.width), static_cast<int>(h.height), std::vector<std::uint8_t>(bytes)};
    uLongf size = static_cast<uLongf>(bytes);
    if (uncompress(image.pixels.data(), &size, packed.data(), h.packed) != Z_OK || size != bytes) return std::nullopt;
    // 最後に使った日 (古い順に消すため)。毎回は書かない
    std::error_code ec;
    const auto now = fs::file_time_type::clock::now();
    if (const auto t = fs::last_write_time(path, ec); !ec && now - t > std::chrono::hours(24)) fs::last_write_time(path, now, ec);
    return image;
}

void ThumbCache::store(std::string_view key, const text3d::Rgba8Image& image) {
    if (folder_.empty() || image.empty()) return;
    uLongf size = compressBound(static_cast<uLong>(image.pixels.size()));
    std::vector<Bytef> packed(size);
    if (compress2(packed.data(), &size, image.pixels.data(), static_cast<uLong>(image.pixels.size()), Z_BEST_SPEED) != Z_OK) return;
    Header h{};
    std::memcpy(h.magic, kMagic, sizeof(kMagic));
    h.key = static_cast<std::uint32_t>(key.size());
    h.width = static_cast<std::uint32_t>(image.width);
    h.height = static_cast<std::uint32_t>(image.height);
    h.packed = static_cast<std::uint32_t>(size);

    const std::lock_guard lock(mutex_);
    std::error_code ec;
    const fs::path folder = detail::fs_path(folder_);
    fs::create_directories(folder, ec);
    const fs::path path = folder / file_name(key);
    fs::path tmp = path;
    tmp += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp";  // ほかの AviUtl2 と重ならない名前
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(&h), sizeof(h));
        out.write(key.data(), static_cast<std::streamsize>(key.size()));
        out.write(reinterpret_cast<const char*>(packed.data()), static_cast<std::streamsize>(size));
        out.close();
        if (!out) {
            fs::remove(tmp, ec);
            return;
        }
    }
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return;
    }
    if (total_) *total_ += sizeof(h) + key.size() + size;
    if (!total_ || *total_ > limit_) trim();
}

void ThumbCache::trim() {
    struct File {
        fs::path path;
        fs::file_time_type time;
        std::uint64_t size = 0;
    };
    std::vector<File> files;
    std::uint64_t total = 0;
    std::error_code ec;
    fs::directory_iterator it(detail::fs_path(folder_), ec);
    const auto now = fs::file_time_type::clock::now();
    for (const fs::directory_iterator end; !ec && it != end; it.increment(ec)) {
        std::error_code each;
        File f{it->path(), it->last_write_time(each), it->file_size(each)};
        if (each) continue;
        const auto extension = f.path.extension();
        if (extension == ".tmp" && now - f.time > std::chrono::hours(1)) {
            fs::remove(f.path, each);  // 書いている途中で落ちたもの
        } else if (extension == kExtension) {
            total += f.size;
            files.push_back(std::move(f));
        }
    }
    if (total > limit_) {
        // 古い順に、上限の 80% まで
        std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return a.time < b.time; });
        for (const File& f : files) {
            if (total <= limit_ / 5 * 4) break;
            std::error_code each;
            if (fs::remove(f.path, each)) total -= f.size;
        }
    }
    total_ = total;
}

}  // namespace scene3d
