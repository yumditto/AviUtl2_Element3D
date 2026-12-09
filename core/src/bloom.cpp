#include "text3d/bloom.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace text3d {

namespace {

Vec4 add(Vec4 a, Vec4 b) { return {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
Vec4 scale(Vec4 a, float s) { return {a.x * s, a.y * s, a.z * s, a.w * s}; }
Vec4 lerp(Vec4 a, Vec4 b, float t) { return add(scale(a, 1.0f - t), scale(b, t)); }

}  // namespace

int bloom_level_count(int width, int height, int max_levels) {
    int levels = 1;
    int side = std::min(width, height) / 2;
    while (levels < max_levels && side / 2 >= 8) {
        side /= 2;
        ++levels;
    }
    return std::max(1, std::min(levels, std::max(1, max_levels)));
}

int bloom_level_size(int full, int level) { return std::max(1, full >> (level + 1)); }

Vec3 bloom_prefilter(Vec3 c, float threshold, float knee) {
    const float br = std::max({c.x, c.y, c.z});
    const float k = std::max(threshold * std::clamp(knee, 0.0f, 1.0f), 1e-5f);
    float rq = std::clamp(br - threshold + k, 0.0f, 2.0f * k);
    rq = rq * rq / (4.0f * k + 1e-5f);
    const float contrib = std::max(rq, br - threshold) / std::max(br, 1e-5f);
    return c * contrib;
}

Vec4 sample_bilinear(const HdrImage& img, float u, float v) { return sample_bilinear(img, u, v, false); }

Vec4 sample_bilinear(const HdrImage& img, float u, float v, bool border_zero) {
    if (img.width <= 0 || img.height <= 0) return {};
    const float x = u * static_cast<float>(img.width) - 0.5f;
    const float y = v * static_cast<float>(img.height) - 0.5f;
    const float fx = std::floor(x), fy = std::floor(y);
    const float tx = x - fx, ty = y - fy;
    const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
    const auto texel = [&](int px, int py) -> Vec4 {
        if (border_zero && (px < 0 || py < 0 || px >= img.width || py >= img.height)) return {};
        return img.at(std::clamp(px, 0, img.width - 1), std::clamp(py, 0, img.height - 1));
    };
    const Vec4 a = lerp(texel(ix, iy), texel(ix + 1, iy), tx);
    const Vec4 b = lerp(texel(ix, iy + 1), texel(ix + 1, iy + 1), tx);
    return lerp(a, b, ty);
}

HdrImage bloom_downsample(const HdrImage& src, int dst_w, int dst_h) {
    HdrImage dst(dst_w, dst_h);
    const float ox = 1.0f / static_cast<float>(src.width), oy = 1.0f / static_cast<float>(src.height);
    for (int y = 0; y < dst_h; ++y) {
        for (int x = 0; x < dst_w; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(dst_w);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(dst_h);
            Vec4 s = scale(sample_bilinear(src, u, v), 4.0f);
            s = add(s, sample_bilinear(src, u - ox, v - oy));
            s = add(s, sample_bilinear(src, u + ox, v - oy));
            s = add(s, sample_bilinear(src, u - ox, v + oy));
            s = add(s, sample_bilinear(src, u + ox, v + oy));
            dst.at(x, y) = scale(s, 1.0f / 8.0f);
        }
    }
    return dst;
}

HdrImage bloom_upsample(const HdrImage& src, int dst_w, int dst_h) {
    HdrImage dst(dst_w, dst_h);
    const float hx = 0.5f / static_cast<float>(src.width), hy = 0.5f / static_cast<float>(src.height);
    for (int y = 0; y < dst_h; ++y) {
        for (int x = 0; x < dst_w; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(dst_w);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(dst_h);
            Vec4 s = sample_bilinear(src, u - 2.0f * hx, v);
            s = add(s, sample_bilinear(src, u + 2.0f * hx, v));
            s = add(s, sample_bilinear(src, u, v - 2.0f * hy));
            s = add(s, sample_bilinear(src, u, v + 2.0f * hy));
            s = add(s, scale(sample_bilinear(src, u - hx, v - hy), 2.0f));
            s = add(s, scale(sample_bilinear(src, u + hx, v - hy), 2.0f));
            s = add(s, scale(sample_bilinear(src, u - hx, v + hy), 2.0f));
            s = add(s, scale(sample_bilinear(src, u + hx, v + hy), 2.0f));
            dst.at(x, y) = scale(s, 1.0f / 12.0f);
        }
    }
    return dst;
}

HdrImage compute_bloom(const HdrImage& hdr, const BloomParams& params) {
    if (!(params.intensity > 0.0f) || hdr.width <= 0 || hdr.height <= 0) return {};
    const int levels = bloom_level_count(hdr.width, hdr.height, params.max_levels);
    std::vector<HdrImage> down;
    down.reserve(static_cast<std::size_t>(levels));
    // 1. 縮小しながら抜き出す
    HdrImage first = bloom_downsample(hdr, bloom_level_size(hdr.width, 0), bloom_level_size(hdr.height, 0));
    for (Vec4& p : first.pixels) {
        const Vec3 c = bloom_prefilter({p.x, p.y, p.z}, params.threshold, params.knee);
        p = {c.x, c.y, c.z, 0.0f};
    }
    down.push_back(std::move(first));
    // 2. 縮小
    for (int i = 1; i < levels; ++i) {
        down.push_back(bloom_downsample(down.back(), bloom_level_size(hdr.width, i), bloom_level_size(hdr.height, i)));
    }
    // 3. 拡大しながら重ねる
    const float scatter = std::clamp(params.scatter, 0.0f, 1.0f);
    HdrImage up = std::move(down.back());
    for (int i = levels - 2; i >= 0; --i) {
        const HdrImage& d = down[static_cast<std::size_t>(i)];
        HdrImage u = bloom_upsample(up, d.width, d.height);
        for (std::size_t k = 0; k < u.pixels.size(); ++k) u.pixels[k] = lerp(d.pixels[k], u.pixels[k], scatter);
        up = std::move(u);
    }
    return up;
}

Vec4 bloom_composite(Vec4 pixel, Vec3 bloom) {
    const float g = std::clamp(std::max({bloom.x, bloom.y, bloom.z}), 0.0f, 1.0f);
    return {pixel.x + bloom.x, pixel.y + bloom.y, pixel.z + bloom.z, pixel.w + g * (1.0f - pixel.w)};
}

Vec2f glint_ray_direction(const GlintParams& params, int k) {
    const int rays = std::clamp(params.rays, 1, kMaxGlintRays);
    const float a = (params.angle_deg + 360.0f * static_cast<float>(k) / static_cast<float>(rays)) * 3.14159265358979f / 180.0f;
    return {std::cos(a), std::sin(a)};
}

float glint_attenuation(const GlintParams& params, int src_height) {
    // 長さ L 画素で a^L = 0.05 (明るさ 5%)
    const float len = std::max(params.length, 0.0f) * static_cast<float>(std::max(src_height, 1));
    if (len < 1.0f) return 0.0f;
    return std::exp(std::log(0.05f) / len);
}

HdrImage glint_streak_pass(const HdrImage& src, Vec2f dir, int step, float attenuation, float gain) {
    HdrImage dst(src.width, src.height);
    float w[4];
    for (int i = 0; i < 4; ++i) w[i] = std::pow(attenuation, static_cast<float>(step * i)) * gain;
    const float dx = dir.x * static_cast<float>(step) / static_cast<float>(src.width);
    const float dy = dir.y * static_cast<float>(step) / static_cast<float>(src.height);
    for (int y = 0; y < src.height; ++y) {
        for (int x = 0; x < src.width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(src.width);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(src.height);
            Vec4 s{};
            for (int i = 0; i < 4; ++i) {
                const float fi = static_cast<float>(i);
                s = add(s, scale(sample_bilinear(src, u - dx * fi, v - dy * fi, true), w[i]));
            }
            dst.at(x, y) = s;
        }
    }
    return dst;
}

float glint_hash(int x, int y) {
    std::uint32_t h = static_cast<std::uint32_t>(x) * 1973u + static_cast<std::uint32_t>(y) * 9277u + 0x68E31DA4u;
    h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
    h = (h ^ (h >> 12)) * 0x297A2D39u;
    h ^= h >> 15;
    return static_cast<float>(h & 0xffffu) / 65535.0f;
}

int glint_spacing_radius(const GlintParams& params, int src_height) {
    const float r = std::max(params.spacing, 0.0f) * static_cast<float>(std::max(src_height, 1));
    return std::clamp(static_cast<int>(std::lround(r)), 0, kMaxGlintSpacing);
}

HdrImage glint_source(const HdrImage& hdr, const GlintParams& params) {
    HdrImage bright = bloom_downsample(hdr, bloom_level_size(hdr.width, 0), bloom_level_size(hdr.height, 0));
    // rgb = 抜き出した明るさ、w = 比べるための値 (明るさの最大 × 乱数で少しずらす)
    for (int y = 0; y < bright.height; ++y) {
        for (int x = 0; x < bright.width; ++x) {
            Vec4& p = bright.at(x, y);
            const Vec3 c = bloom_prefilter({p.x, p.y, p.z}, params.threshold, params.knee);
            const float br = std::max({c.x, c.y, c.z});
            p = {c.x, c.y, c.z, br > 0.0f ? br * (1.0f + 0.05f * glint_hash(x, y)) : 0.0f};
        }
    }
    const int r = glint_spacing_radius(params, bright.height);
    if (r <= 0) return bright;
    // まわりの最大 (横 → 縦の 2 回に分ける)。画像の外は 0
    const auto key_at = [](const HdrImage& img, int x, int y) {
        if (x < 0 || y < 0 || x >= img.width || y >= img.height) return 0.0f;
        return img.at(x, y).w;
    };
    HdrImage rowmax(bright.width, bright.height);
    for (int y = 0; y < bright.height; ++y) {
        for (int x = 0; x < bright.width; ++x) {
            float m = 0.0f;
            for (int d = -r; d <= r; ++d) m = std::max(m, key_at(bright, x + d, y));
            rowmax.at(x, y).w = m;
        }
    }
    HdrImage out(bright.width, bright.height);
    for (int y = 0; y < bright.height; ++y) {
        for (int x = 0; x < bright.width; ++x) {
            float m = 0.0f;
            for (int d = -r; d <= r; ++d) m = std::max(m, key_at(rowmax, x, y + d));
            const Vec4& p = bright.at(x, y);
            if (p.w > 0.0f && p.w >= m) out.at(x, y) = {p.x, p.y, p.z, 0.0f};
        }
    }
    return out;
}

HdrImage compute_glint(const HdrImage& hdr, const GlintParams& params) {
    if (!(params.intensity > 0.0f) || hdr.width <= 0 || hdr.height <= 0) return {};
    const HdrImage bright = glint_source(hdr, params);
    const float a = glint_attenuation(params, bright.height);
    HdrImage sum(bright.width, bright.height);
    if (a <= 0.0f) return sum;
    const int rays = std::clamp(params.rays, 1, kMaxGlintRays);
    for (int k = 0; k < rays; ++k) {
        const Vec2f d = glint_ray_direction(params, k);
        HdrImage cur = bright;
        int step = 1;
        for (int p = 0; p < kGlintPasses; ++p) {
            const float sc = p == kGlintPasses - 1 ? (1.0f - a) : 1.0f;
            cur = glint_streak_pass(cur, d, step, a, sc);
            step *= 4;
        }
        for (std::size_t i = 0; i < sum.pixels.size(); ++i) sum.pixels[i] = add(sum.pixels[i], cur.pixels[i]);
    }
    return sum;
}

void apply_glow(HdrImage& hdr, const BloomParams& bloom, const GlintParams& glint) {
    const HdrImage b = compute_bloom(hdr, bloom);
    const HdrImage g = compute_glint(hdr, glint);
    if (b.pixels.empty() && g.pixels.empty()) return;
    for (int y = 0; y < hdr.height; ++y) {
        for (int x = 0; x < hdr.width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(hdr.width);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(hdr.height);
            Vec3 light{};
            if (!b.pixels.empty()) {
                const Vec4 s = sample_bilinear(b, u, v);
                light = light + Vec3{s.x, s.y, s.z} * bloom.intensity;
            }
            if (!g.pixels.empty()) {
                const Vec4 s = sample_bilinear(g, u, v);
                light = light + Vec3{s.x, s.y, s.z} * glint.intensity;
            }
            hdr.at(x, y) = bloom_composite(hdr.at(x, y), light);
        }
    }
}

void apply_bloom(HdrImage& hdr, const BloomParams& params) { apply_glow(hdr, params, GlintParams{}); }

}  // namespace text3d
