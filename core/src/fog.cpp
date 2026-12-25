#include "text3d/fog.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

namespace {

// 格子の番号 → ばらばらの 96 ビット (noise.cpp と同じ pcg3d)
void pcg3d(std::uint32_t& x, std::uint32_t& y, std::uint32_t& z) {
    x = x * 1664525u + 1013904223u;
    y = y * 1664525u + 1013904223u;
    z = z * 1664525u + 1013904223u;
    x += y * z;
    y += z * x;
    z += x * y;
    x ^= x >> 16;
    y ^= y >> 16;
    z ^= z >> 16;
    x += y * z;
    y += z * x;
    z += x * y;
}

Vec3 gradient(std::uint32_t h) {
    const auto v = [](std::uint32_t bits) { return static_cast<float>(bits & 1023u) * (2.0f / 1023.0f) - 1.0f; };
    return {v(h), v(h >> 10), v(h >> 20)};
}

float fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }

// 1 段。角ごとに 2 つの向きの間を回して模様を変える (phase = 2π で元に戻る)
float octave(Vec3 p, std::uint32_t seed, float c, float s) {
    const float fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    const Vec3 f{p.x - fx, p.y - fy, p.z - fz};
    const Vec3 w{fade(f.x), fade(f.y), fade(f.z)};
    const auto ix = static_cast<std::uint32_t>(static_cast<std::int32_t>(fx));
    const auto iy = static_cast<std::uint32_t>(static_cast<std::int32_t>(fy));
    const auto iz = static_cast<std::uint32_t>(static_cast<std::int32_t>(fz));
    float sum = 0.0f;
    for (std::uint32_t k = 0; k < 8; ++k) {
        const std::uint32_t ox = k & 1u, oy = (k >> 1) & 1u, oz = k >> 2;
        std::uint32_t hx = ix + ox, hy = iy + oy, hz = iz + oz + seed;
        pcg3d(hx, hy, hz);
        const Vec3 d{f.x - static_cast<float>(ox), f.y - static_cast<float>(oy), f.z - static_cast<float>(oz)};
        const float turn = (hx >> 31) != 0u ? -s : s;
        const float v = c * dot(gradient(hx), d) + turn * dot(gradient(hy), d);
        sum += v * (ox ? w.x : 1.0f - w.x) * (oy ? w.y : 1.0f - w.y) * (oz ? w.z : 1.0f - w.z);
    }
    return sum;
}

}  // namespace

float fog_density_from_cover(float cover) {
    if (!std::isfinite(cover)) return 0.0f;
    return -std::log(1.0f - std::clamp(cover, 0.0f, kFogMaxCover)) / kFogCoverDistance;
}

float fog_noise(Vec3 q, float phase) {
    const float c = std::cos(phase), s = std::sin(phase);
    float n = 0.0f, amp = 1.0f;
    for (std::uint32_t i = 0; i < 3; ++i) {
        n += octave(q, i * 1013u, c, s) * amp;
        amp *= 0.5f;
        q = q * 2.0f + Vec3{0.37f, 0.71f, 0.53f};
    }
    return std::clamp(1.0f + 2.6f * n, 0.0f, 2.0f);
}

float fog_density(const FogParams& f, Vec3 p) {
    float d = f.density;
    if (f.height_fade > 0.0f) d *= std::exp(-3.0f * std::max(f.height_base - p.y, 0.0f) / f.height_fade);
    if (f.noise > 0.0f) d *= 1.0f + f.noise * (fog_noise((p - f.noise_offset) * (1.0f / std::max(f.noise_size, 1.0f)), f.noise_phase) - 1.0f);
    return d;
}

float fog_phase(float cos_angle, float anisotropy) {
    const float g = std::clamp(anisotropy, -0.95f, 0.95f);
    const float d = std::max(1.0f + g * g - 2.0f * g * cos_angle, 1e-4f);
    return (1.0f - g * g) / (d * std::sqrt(d));
}

float fog_slice_depth(const FogSlices& s, float w) {
    const float span = std::max(s.last - s.first, 1e-3f);
    return s.first + kFogSliceScale * (std::exp2(w * std::log2(1.0f + span / kFogSliceScale)) - 1.0f);
}

float fog_slice_coord(const FogSlices& s, float z) {
    const float span = std::max(s.last - s.first, 1e-3f);
    return std::clamp(std::log2(1.0f + std::max(z - s.first, 0.0f) / kFogSliceScale) / std::log2(1.0f + span / kFogSliceScale), 0.0f, 1.0f);
}

FogGrid fog_grid(FogQuality quality, int width, int height) {
    FogGrid g;
    int cell = 4;       // 升目 1 つの大きさの下限 (出力の px)
    int longest = 480;  // 長い方の辺の升目の数の上限 (GPU のメモリ: 1 升 16 バイト × 区切りの数)
    switch (quality) {
        case FogQuality::Light: cell = 8; longest = 240; g.slices = 40; break;
        case FogQuality::Standard: cell = 4; longest = 480; g.slices = 64; break;
        case FogQuality::High: cell = 3; longest = 640; g.slices = 80; g.steps = 2; break;
    }
    const int side = std::max({width, height, 1});
    const float size = std::max(static_cast<float>(cell), static_cast<float>(side) / static_cast<float>(longest));
    g.width = std::max(static_cast<int>(std::ceil(static_cast<float>(std::max(width, 1)) / size)), 1);
    g.height = std::max(static_cast<int>(std::ceil(static_cast<float>(std::max(height, 1)) / size)), 1);
    return g;
}

FogSample fog_step(const FogSample& s, float density, Vec3 light, float length) {
    const float t = std::exp(-std::max(density, 0.0f) * std::max(length, 0.0f));
    return {s.light + light * (s.through * (1.0f - t)), s.through * t};
}

FogPixel fog_over(const FogSample& s, const FogPixel& c) { return {c.color * s.through + s.light * c.alpha, c.alpha}; }

FogPixel fog_cover(const FogSample& s, const FogPixel& c) { return {c.color * s.through + s.light, 1.0f - s.through * (1.0f - c.alpha)}; }

FogPixel fog_remove(const FogSample& front, const FogPixel& c) {
    const float inverse = 1.0f / std::max(front.through, kFogMinThrough);
    const Vec3 v = (c.color - front.light) * inverse;
    return {{std::max(v.x, 0.0f), std::max(v.y, 0.0f), std::max(v.z, 0.0f)}, std::clamp(1.0f - (1.0f - c.alpha) * inverse, 0.0f, 1.0f)};
}

}  // namespace text3d
