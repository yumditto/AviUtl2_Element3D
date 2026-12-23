#include "text3d/image_mips.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

#include "text3d/parallel.hpp"
#include "text3d/pbr.hpp"

namespace text3d {

namespace {

// 縮めた 1 画素が読む元の画素 (多くて 3 つ) と重み (合計 1)
struct Taps {
    int first = 0;
    int count = 1;
    std::array<float, 3> weight{1.0f, 0.0f, 0.0f};
};

std::vector<Taps> make_taps(int src, int dst) {
    std::vector<Taps> out(static_cast<std::size_t>(dst));
    const double step = static_cast<double>(src) / static_cast<double>(dst);  // 1〜3
    for (int i = 0; i < dst; ++i) {
        const double lo = step * i, hi = std::min(step * (i + 1), static_cast<double>(src));
        Taps t;
        t.first = std::clamp(static_cast<int>(std::floor(lo + 1e-9)), 0, src - 1);
        t.count = 0;
        for (int k = t.first; k < src && t.count < 3; ++k) {
            const double w = std::min(hi, k + 1.0) - std::max(lo, static_cast<double>(k));
            if (w <= 1e-6) break;
            t.weight[static_cast<std::size_t>(t.count++)] = static_cast<float>(w / (hi - lo));
        }
        t.count = std::max(t.count, 1);
        out[static_cast<std::size_t>(i)] = t;
    }
    return out;
}

struct ColorTables {
    std::array<float, 256> to_linear{};
    static constexpr int kSteps = 16384;  // 暗い所でも 1 段が 8 ビットの 0.2 段分
    std::vector<std::uint8_t> to_srgb;
    ColorTables() : to_srgb(static_cast<std::size_t>(kSteps) + 1) {
        for (std::size_t i = 0; i < to_linear.size(); ++i) to_linear[i] = srgb_to_linear(static_cast<float>(i) / 255.0f);
        for (std::size_t i = 0; i < to_srgb.size(); ++i) {
            const float v = linear_to_srgb(static_cast<float>(i) / static_cast<float>(kSteps));
            to_srgb[i] = static_cast<std::uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
        }
    }
    std::uint8_t encode(float v) const {
        return to_srgb[static_cast<std::size_t>(std::clamp(v, 0.0f, 1.0f) * static_cast<float>(kSteps) + 0.5f)];
    }
};
const ColorTables& tables() {
    static const ColorTables t;
    return t;
}

// 行の束に分けて並べて行う (小さな画像は 1 つの束)
template <class F>
void for_rows(int width, int height, F&& row) {
    const int band = std::max(1, 65536 / std::max(width, 1));
    const auto bands = static_cast<std::size_t>((height + band - 1) / band);
    parallel_for(bands, [&](std::size_t b) {
        const int y0 = static_cast<int>(b) * band, y1 = std::min(y0 + band, height);
        for (int y = y0; y < y1; ++y) row(y);
    });
}

Rgba8Image halve(const Rgba8Image& src, bool color) {
    Rgba8Image dst;
    dst.width = std::max(1, src.width / 2);
    dst.height = std::max(1, src.height / 2);
    dst.pixels.resize(static_cast<std::size_t>(dst.width) * static_cast<std::size_t>(dst.height) * 4);
    const std::vector<Taps> tx = make_taps(src.width, dst.width), ty = make_taps(src.height, dst.height);
    const ColorTables& tab = tables();
    for_rows(dst.width, dst.height, [&](int y) {
        const Taps& vy = ty[static_cast<std::size_t>(y)];
        std::uint8_t* out = dst.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(dst.width) * 4;
        for (int x = 0; x < dst.width; ++x, out += 4) {
            const Taps& vx = tx[static_cast<std::size_t>(x)];
            float sum[4] = {}, weighted[3] = {};
            for (int j = 0; j < vy.count; ++j) {
                const std::uint8_t* p = src.pixels.data() + (static_cast<std::size_t>(vy.first + j) * static_cast<std::size_t>(src.width) +
                                                             static_cast<std::size_t>(vx.first)) * 4;
                for (int i = 0; i < vx.count; ++i, p += 4) {
                    const float w = vy.weight[static_cast<std::size_t>(j)] * vx.weight[static_cast<std::size_t>(i)];
                    const float a = static_cast<float>(p[3]) * w;
                    sum[3] += a;
                    for (int c = 0; c < 3; ++c) {
                        const float v = color ? tab.to_linear[p[c]] : static_cast<float>(p[c]);
                        sum[c] += v * w;
                        if (color) weighted[c] += v * a;
                    }
                }
            }
            for (int c = 0; c < 3; ++c) {
                if (color) {
                    out[c] = tab.encode(sum[3] > 0.0f ? weighted[c] / sum[3] : sum[c]);  // 全部透明なら普通の平均
                } else {
                    out[c] = static_cast<std::uint8_t>(std::clamp(sum[c] + 0.5f, 0.0f, 255.0f));
                }
            }
            out[3] = static_cast<std::uint8_t>(std::clamp(sum[3] + 0.5f, 0.0f, 255.0f));
        }
    });
    return dst;
}

Rgba16Image halve(const Rgba16Image& src) {
    Rgba16Image dst;
    dst.width = std::max(1, src.width / 2);
    dst.height = std::max(1, src.height / 2);
    dst.pixels.resize(static_cast<std::size_t>(dst.width) * static_cast<std::size_t>(dst.height) * 4);
    const std::vector<Taps> tx = make_taps(src.width, dst.width), ty = make_taps(src.height, dst.height);
    for_rows(dst.width, dst.height, [&](int y) {
        const Taps& vy = ty[static_cast<std::size_t>(y)];
        std::uint16_t* out = dst.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(dst.width) * 4;
        for (int x = 0; x < dst.width; ++x, out += 4) {
            const Taps& vx = tx[static_cast<std::size_t>(x)];
            std::array<float, 4> sum{};
            for (int j = 0; j < vy.count; ++j) {
                const std::uint16_t* p = src.pixels.data() + (static_cast<std::size_t>(vy.first + j) * static_cast<std::size_t>(src.width) +
                                                              static_cast<std::size_t>(vx.first)) * 4;
                for (int i = 0; i < vx.count; ++i, p += 4) {
                    const float w = vy.weight[static_cast<std::size_t>(j)] * vx.weight[static_cast<std::size_t>(i)];
                    for (std::size_t c = 0; c < 4; ++c) sum[c] += static_cast<float>(p[c]) * w;
                }
            }
            for (std::size_t c = 0; c < 4; ++c) out[c] = static_cast<std::uint16_t>(std::clamp(sum[c] + 0.5f, 0.0f, 65535.0f));
        }
    });
    return dst;
}

EnvImage halve(const EnvImage& src) {
    EnvImage dst;
    dst.width = std::max(1, src.width / 2);
    dst.height = std::max(1, src.height / 2);
    dst.texels.resize(static_cast<std::size_t>(dst.width) * static_cast<std::size_t>(dst.height));
    const std::vector<Taps> tx = make_taps(src.width, dst.width), ty = make_taps(src.height, dst.height);
    for_rows(dst.width, dst.height, [&](int y) {
        const Taps& vy = ty[static_cast<std::size_t>(y)];
        for (int x = 0; x < dst.width; ++x) {
            const Taps& vx = tx[static_cast<std::size_t>(x)];
            Vec3 sum{};
            for (int j = 0; j < vy.count; ++j) {
                for (int i = 0; i < vx.count; ++i) {
                    sum = sum + src.at(vx.first + i, vy.first + j) *
                                    (vy.weight[static_cast<std::size_t>(j)] * vx.weight[static_cast<std::size_t>(i)]);
                }
            }
            dst.texels[static_cast<std::size_t>(y) * static_cast<std::size_t>(dst.width) + static_cast<std::size_t>(x)] = sum;
        }
    });
    return dst;
}

template <class Image, class Halve>
std::vector<Image> chain(Image base, Halve&& half) {
    std::vector<Image> out;
    if (base.empty() || base.width <= 0 || base.height <= 0) return out;
    out.push_back(std::move(base));
    while (out.back().width > 1 || out.back().height > 1) {
        Image next = half(out.back());
        out.push_back(std::move(next));
    }
    return out;
}

template <typename T>
ChannelRanges integer_ranges(const std::vector<T>& pixels) {
    ChannelRanges out{};
    if (pixels.size() < 4) return out;
    std::array<T, 4> lo{pixels[0], pixels[1], pixels[2], pixels[3]}, hi = lo;
    for (std::size_t i = 0; i + 3 < pixels.size(); i += 4) {
        for (std::size_t c = 0; c < 4; ++c) {
            lo[c] = std::min(lo[c], pixels[i + c]);
            hi[c] = std::max(hi[c], pixels[i + c]);
        }
    }
    constexpr float kMax = static_cast<float>(std::numeric_limits<T>::max());
    for (std::size_t c = 0; c < 4; ++c) out[c] = {static_cast<float>(lo[c]) / kMax, static_cast<float>(hi[c]) / kMax};
    return out;
}

}  // namespace

std::vector<Rgba8Image> build_mips(Rgba8Image base, bool color) {
    return chain(std::move(base), [&](const Rgba8Image& s) { return halve(s, color); });
}

std::vector<Rgba16Image> build_mips(Rgba16Image base) {
    return chain(std::move(base), [](const Rgba16Image& s) { return halve(s); });
}

std::vector<EnvImage> build_mips(EnvImage base) {
    return chain(std::move(base), [](const EnvImage& s) { return halve(s); });
}

ChannelRanges channel_ranges(const Rgba8Image& image) { return integer_ranges(image.pixels); }
ChannelRanges channel_ranges(const Rgba16Image& image) { return integer_ranges(image.pixels); }

ChannelRanges channel_ranges(const EnvImage& image) {
    ChannelRanges out{};
    out[3] = {1.0f, 1.0f};
    if (image.texels.empty()) return out;
    Vec3 lo = image.texels.front(), hi = lo;
    for (const Vec3& t : image.texels) {
        lo = {std::min(lo.x, t.x), std::min(lo.y, t.y), std::min(lo.z, t.z)};
        hi = {std::max(hi.x, t.x), std::max(hi.y, t.y), std::max(hi.z, t.z)};
    }
    const auto unit = [](float v) { return std::clamp(v, 0.0f, 1.0f); };
    out[0] = {unit(lo.x), unit(hi.x)};
    out[1] = {unit(lo.y), unit(hi.y)};
    out[2] = {unit(lo.z), unit(hi.z)};
    return out;
}

}  // namespace text3d
