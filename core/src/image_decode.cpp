#include "text3d/image_decode.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

#include <tinyexr.h>

#include "image_shrink.hpp"
#include "text3d/half.hpp"
#include "text3d/parallel.hpp"

namespace text3d {

namespace {

constexpr int kMaxSide = 32768;
constexpr float kMaxHalf = 65504.0f;

bool fail(std::string* error, const char* what) {
    if (error) *error = what;
    return false;
}

float sanitize(float v) { return v > 0.0f ? std::min(v, kMaxHalf) : 0.0f; }  // NaN も 0

//---------------------------------------------------------------------
//	EXR
//---------------------------------------------------------------------
struct ExrFile {
    EXRHeader header{};
    EXRImage image{};
    ExrFile() {
        InitEXRHeader(&header);
        InitEXRImage(&image);
    }
    ~ExrFile() {
        FreeEXRImage(&image);
        FreeEXRHeader(&header);
    }
    ExrFile(const ExrFile&) = delete;
    ExrFile& operator=(const ExrFile&) = delete;
};

// 見出しの圧縮の種類 (無ければ -1)。tinyexr は読めない圧縮だと種類を教えてくれないので、理由を出すために自分で探す
int exr_compression(std::span<const std::uint8_t> bytes) {
    constexpr std::string_view kKey{"compression\0compression\0\x01\0\0\0", 28};
    const auto end = bytes.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(bytes.size(), 1u << 20));
    const auto it = std::search(bytes.begin(), end, kKey.begin(), kKey.end(),
                                [](std::uint8_t a, char b) { return a == static_cast<std::uint8_t>(b); });
    if (static_cast<std::size_t>(end - it) <= kKey.size()) return -1;
    return it[static_cast<std::ptrdiff_t>(kKey.size())];
}

const std::vector<float>& half_table() {
    static const std::vector<float> table = [] {
        std::vector<float> t(65536);
        for (std::size_t i = 0; i < t.size(); ++i) t[i] = sanitize(half_to_float(static_cast<std::uint16_t>(i)));
        return t;
    }();
    return table;
}

// 1 つのチャンネルの count 画素を、dst の component (0 x, 1 y, 2 z) へ
void copy_channel(const unsigned char* data, int type, std::size_t first, int count, Vec3* dst, int component) {
    float Vec3::*const member = component == 0 ? &Vec3::x : component == 1 ? &Vec3::y : &Vec3::z;
    if (type == TINYEXR_PIXELTYPE_HALF) {
        const std::vector<float>& table = half_table();
        const auto* p = reinterpret_cast<const std::uint16_t*>(data) + first;
        for (int i = 0; i < count; ++i) dst[i].*member = table[p[i]];
    } else if (type == TINYEXR_PIXELTYPE_FLOAT) {
        const auto* p = reinterpret_cast<const float*>(data) + first;
        for (int i = 0; i < count; ++i) dst[i].*member = sanitize(p[i]);
    } else {
        const auto* p = reinterpret_cast<const std::uint32_t*>(data) + first;
        for (int i = 0; i < count; ++i) dst[i].*member = sanitize(static_cast<float>(p[i]));
    }
}

// R・G・B のチャンネルの番号。見つからなければ false
bool find_rgb(const EXRHeader& h, std::array<int, 3>& rgb) {
    const auto find = [&](std::string_view name) {
        for (int c = 0; c < h.num_channels; ++c) {
            if (name == h.channels[c].name) return c;
        }
        return -1;
    };
    rgb = {find("R"), find("G"), find("B")};
    if (rgb[0] >= 0 && rgb[1] >= 0 && rgb[2] >= 0) return true;
    for (int c = 0; c < h.num_channels; ++c) {  // 層の名前の付いた色 (Blender など)
        const std::string_view name(h.channels[c].name);
        if (name.size() < 2 || name.substr(name.size() - 2) != ".R") continue;
        const std::string layer(name.substr(0, name.size() - 1));
        rgb = {c, find(layer + "G"), find(layer + "B")};
        if (rgb[1] >= 0 && rgb[2] >= 0) return true;
    }
    int one = find("Y");
    if (one < 0) one = find("R");
    if (one < 0 && h.num_channels == 1) one = 0;
    rgb = {one, one, one};
    return one >= 0;
}

//---------------------------------------------------------------------
//	TGA
//---------------------------------------------------------------------
using Pixel = std::array<std::uint8_t, 4>;

std::uint8_t expand5(unsigned v) { return static_cast<std::uint8_t>((v * 255u + 15u) / 31u); }

// ファイルの 1 画素 (bits = 8 / 15 / 16 / 24 / 32) を RGBA に
Pixel tga_pixel(const std::uint8_t* p, int bits, bool gray) {
    if (gray) return {p[0], p[0], p[0], bits == 16 ? p[1] : std::uint8_t{255}};
    if (bits <= 16) {
        const unsigned v = static_cast<unsigned>(p[0]) | (static_cast<unsigned>(p[1]) << 8);
        return {expand5((v >> 10) & 31u), expand5((v >> 5) & 31u), expand5(v & 31u), 255};
    }
    return {p[2], p[1], p[0], bits == 32 ? p[3] : std::uint8_t{255}};
}

}  // namespace

bool parse_exr(std::span<const std::uint8_t> bytes, EnvImage& out, std::string* error, int shrink_width) {
    out = EnvImage{};
    EXRVersion version{};
    if (ParseEXRVersionFromMemory(&version, bytes.data(), bytes.size()) != TINYEXR_SUCCESS) {
        return fail(error, "EXR の見出しがない");
    }
    if (version.multipart || version.non_image) return fail(error, "複数のパートや奥行きを持つ (deep) EXR は読めない");
    if (const int compression = exr_compression(bytes); compression > TINYEXR_COMPRESSIONTYPE_B44A) {
        return fail(error, compression <= TINYEXR_COMPRESSIONTYPE_DWAB
                               ? "DWAA・DWAB で圧縮した EXR は読めない (PNG・JPG か、ZIP・PIZ で圧縮した EXR なら読める)"
                               : "対応していない圧縮の EXR");
    }
    ExrFile f;
    const char* why = nullptr;  // 英語の理由は使わない
    const int parsed = ParseEXRHeaderFromMemory(&f.header, &version, bytes.data(), bytes.size(), &why);
    FreeEXRErrorMessage(why);
    if (parsed != TINYEXR_SUCCESS) return fail(error, "EXR の見出しを読めない");
    const EXRHeader& h = f.header;
    const long long w = static_cast<long long>(h.data_window.max_x) - h.data_window.min_x + 1;
    const long long ht = static_cast<long long>(h.data_window.max_y) - h.data_window.min_y + 1;
    if (w <= 0 || ht <= 0 || w > kMaxSide || ht > kMaxSide) return fail(error, "大きさがおかしい");
    std::array<int, 3> rgb{};
    if (!find_rgb(h, rgb)) return fail(error, "色 (R・G・B) が入っていない");
    for (int c = 0; c < h.num_channels; ++c) {
        if (h.channels[c].x_sampling != 1 || h.channels[c].y_sampling != 1) return fail(error, "色を間引いた EXR は読めない");
    }
    why = nullptr;
    const int loaded = LoadEXRImageFromMemory(&f.image, &h, bytes.data(), bytes.size(), &why);
    FreeEXRErrorMessage(why);
    if (loaded != TINYEXR_SUCCESS || f.image.width != w || f.image.height != ht) {
        return fail(error, "EXR の画素を読めない (壊れているか、途中で終わっている)");
    }

    const int width = f.image.width, height = f.image.height;
    const auto read_channels = [&](unsigned char* const* images, std::size_t first, int count, Vec3* dst) {
        for (int c = 0; c < 3; ++c) {
            const auto ch = static_cast<std::size_t>(rgb[static_cast<std::size_t>(c)]);
            copy_channel(images[ch], h.pixel_types[ch], first, count, dst, c);
        }
    };
    const int k = shrink_factor(width, height, shrink_width);
    EnvImage img;
    if (f.image.tiles) {
        // タイル: 一度全部を並べる (f.image は一番大きな段)
        img.width = width;
        img.height = height;
        img.texels.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
        for (int i = 0; i < f.image.num_tiles; ++i) {
            const EXRTile& t = f.image.tiles[i];
            if (t.level_x != 0 || t.level_y != 0 || !t.images) continue;
            const int x0 = t.offset_x * h.tile_size_x, y0 = t.offset_y * h.tile_size_y;
            if (x0 < 0 || y0 < 0 || x0 >= width || y0 >= height) continue;
            const int tw = std::min(t.width, width - x0), th = std::min(t.height, height - y0);
            for (int y = 0; y < th; ++y) {
                read_channels(t.images, static_cast<std::size_t>(y) * static_cast<std::size_t>(h.tile_size_x), tw,
                              img.texels.data() + static_cast<std::size_t>(y0 + y) * static_cast<std::size_t>(width) + x0);
            }
        }
        for (int s = 1; s < k; s *= 2) img = downsample(img);
        out = std::move(img);
        return true;
    }
    if (!f.image.images) return fail(error, "EXR の画素を読めない");
    img.width = width / k;
    img.height = height / k;
    img.texels.resize(static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height));
    half_table();
    constexpr int kBand = 16;
    parallel_for(static_cast<std::size_t>((img.height + kBand - 1) / kBand), [&](std::size_t band) {
        std::vector<Vec3> row(k > 1 ? static_cast<std::size_t>(width) : 0);
        const int y0 = static_cast<int>(band) * kBand, y1 = std::min(y0 + kBand, img.height);
        for (int y = y0; y < y1; ++y) {
            Vec3* dst = img.texels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(img.width);
            for (int j = 0; j < k; ++j) {
                const std::size_t first = static_cast<std::size_t>(y * k + j) * static_cast<std::size_t>(width);
                read_channels(f.image.images, first, width, k > 1 ? row.data() : dst);
                if (k > 1) add_shrunk_row(dst, img.width, row.data(), k);
            }
        }
    });
    out = std::move(img);
    return true;
}

bool parse_tga(std::span<const std::uint8_t> bytes, Rgba8Image& out, std::string* error) {
    out = Rgba8Image{};
    if (bytes.size() < 18) return fail(error, "TGA の見出しがない");
    const auto u16 = [&](std::size_t i) { return static_cast<int>(bytes[i]) | (static_cast<int>(bytes[i + 1]) << 8); };
    const int id_length = bytes[0], map_type = bytes[1], type = bytes[2];
    const int map_first = u16(3), map_length = u16(5), map_bits = bytes[7];
    const int w = u16(12), h = u16(14), bits = bytes[16], descriptor = bytes[17];
    const int kind = type & 7;  // 1 パレット、2 フルカラー、3 白黒。+8 で RLE
    const bool rle = type >= 9;
    if ((type & ~11) != 0 || kind < 1 || kind > 3 || map_type > 1) return fail(error, "TGA ではないか、対応していない種類の TGA");
    if (w <= 0 || h <= 0 || w > kMaxSide || h > kMaxSide) return fail(error, "大きさがおかしい");
    const auto color_bits = [](int b) { return b == 15 || b == 16 || b == 24 || b == 32; };
    const bool ok = kind == 1 ? (bits == 8 || bits == 16) && map_type == 1 && color_bits(map_bits)
                    : kind == 2 ? color_bits(bits)
                                : bits == 8 || bits == 16;
    if (!ok) return fail(error, "対応していないビット数の TGA");

    std::size_t pos = 18 + static_cast<std::size_t>(id_length);
    std::vector<Pixel> palette;
    if (map_type == 1) {
        const std::size_t entry = static_cast<std::size_t>(map_bits + 7) / 8;
        const std::size_t size = entry * static_cast<std::size_t>(map_length);
        if (pos + size > bytes.size()) return fail(error, "パレットが途中で終わっている");
        if (kind == 1) {
            palette.reserve(static_cast<std::size_t>(map_length));
            for (std::size_t i = 0; i < static_cast<std::size_t>(map_length); ++i) {
                palette.push_back(tga_pixel(bytes.data() + pos + i * entry, map_bits, false));
            }
        }
        pos += size;
    }

    const std::size_t step = static_cast<std::size_t>(bits + 7) / 8;
    const std::size_t count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    // 壊れた見出しで大きなメモリを取らない (RLE でも 1 画素あたり (1 + step) / 128 バイトは要る)
    if (pos > bytes.size() || (rle ? (count + 127) / 128 * (1 + step) : count * step) > bytes.size() - pos) {
        return fail(error, "画素が途中で終わっている");
    }
    Rgba8Image img{w, h, std::vector<std::uint8_t>(count * 4)};
    bool any_alpha = false, bad_index = false;
    const auto decode = [&](const std::uint8_t* p) -> Pixel {
        if (kind != 1) return tga_pixel(p, bits, kind == 3);
        const int index = (bits == 16 ? p[0] | (p[1] << 8) : p[0]) - map_first;
        if (index < 0 || index >= map_length) {
            bad_index = true;
            return {0, 0, 0, 255};
        }
        return palette[static_cast<std::size_t>(index)];
    };
    const bool from_right = (descriptor & 0x10) != 0, from_top = (descriptor & 0x20) != 0;
    const auto put = [&](std::size_t i, const Pixel& px) {
        const std::size_t x = i % static_cast<std::size_t>(w), y = i / static_cast<std::size_t>(w);
        const std::size_t dx = from_right ? static_cast<std::size_t>(w) - 1 - x : x;
        const std::size_t dy = from_top ? y : static_cast<std::size_t>(h) - 1 - y;
        std::copy(px.begin(), px.end(), img.pixels.begin() + static_cast<std::ptrdiff_t>((dy * static_cast<std::size_t>(w) + dx) * 4));
        any_alpha = any_alpha || px[3] != 0;
    };
    if (!rle) {
        for (std::size_t i = 0; i < count; ++i, pos += step) put(i, decode(bytes.data() + pos));
    } else {
        for (std::size_t i = 0; i < count;) {
            if (pos >= bytes.size()) return fail(error, "画素が途中で終わっている");
            const int head = bytes[pos++];
            const std::size_t run = std::min(static_cast<std::size_t>(head & 127) + 1, count - i);
            const std::size_t need = (head & 128) ? step : run * step;
            if (need > bytes.size() - pos) return fail(error, "画素が途中で終わっている");
            if (head & 128) {
                const Pixel px = decode(bytes.data() + pos);
                for (std::size_t k = 0; k < run; ++k) put(i++, px);
            } else {
                for (std::size_t k = 0; k < run; ++k) put(i++, decode(bytes.data() + pos + k * step));
            }
            pos += need;
        }
    }
    if (bad_index) return fail(error, "パレットに無い色がある");
    if (!any_alpha) {
        for (std::size_t i = 3; i < img.pixels.size(); i += 4) img.pixels[i] = 255;
    }
    out = std::move(img);
    return true;
}

}  // namespace text3d
