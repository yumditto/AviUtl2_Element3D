#include "text3d/ray_sampling.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "text3d/pbr.hpp"

namespace text3d {

namespace {

constexpr float kPi = 3.14159265358979f;

std::uint32_t reverse_bits(std::uint32_t x) {
    x = (x << 16) | (x >> 16);
    x = ((x & 0x00ff00ffu) << 8) | ((x & 0xff00ff00u) >> 8);
    x = ((x & 0x0f0f0f0fu) << 4) | ((x & 0xf0f0f0f0u) >> 4);
    x = ((x & 0x33333333u) << 2) | ((x & 0xccccccccu) >> 2);
    x = ((x & 0x55555555u) << 1) | ((x & 0xaaaaaaaau) >> 1);
    return x;
}

// 上の桁から順に、種で決まる入れ替えをする (Owen のかき混ぜ)
std::uint32_t scramble(std::uint32_t x, std::uint32_t seed) {
    x = reverse_bits(x);
    x += seed;
    x ^= x * 0x6c50b47cu;
    x ^= x * 0xb82f1e52u;
    x ^= x * 0xc7afe638u;
    x ^= x * 0x8d22f6e6u;
    return reverse_bits(x);
}

float to_unit(std::uint32_t x) { return static_cast<float>(x >> 8) * (1.0f / 16777216.0f); }

}  // namespace

std::uint32_t ray_hash(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

std::uint32_t ray_seed(std::uint32_t seed, std::uint32_t v) { return ray_hash(seed ^ (v + 0x9e3779b9u + (seed << 6) + (seed >> 2))); }

std::uint32_t ray_index_mask(int passes) {
    std::uint32_t n = 1;
    while (n < static_cast<std::uint32_t>(std::clamp(passes, 1, kMaxRayPasses))) n *= 2;
    return n - 1;
}

Vec2 ray_random(std::uint32_t index, std::uint32_t mask, std::uint32_t seed) {
    index = scramble(index, seed) & mask;
    const std::uint32_t x = reverse_bits(index);
    std::uint32_t y = 0;
    for (std::uint32_t i = index, v = 0x80000000u; i != 0; i >>= 1, v ^= v >> 1) {
        if ((i & 1u) != 0u) y ^= v;
    }
    return {to_unit(scramble(x, ray_seed(seed, 1u))), to_unit(scramble(y, ray_seed(seed, 2u)))};
}

Vec2 ray_pixel_offset(int pass, int passes) {
    if (passes <= 1) return {};
    const Vec2 u = ray_random(static_cast<std::uint32_t>(pass), ray_index_mask(passes), 0x5bd1e995u);
    return {u.x - 0.5f, u.y - 0.5f};
}

std::vector<RayCheck> ray_checks(int passes) {
    std::vector<RayCheck> out;
    int since = 8;
    for (int at = 16; at < std::min(passes, kMaxRayPasses);) {
        out.push_back({at, since});
        since = at;
        at += (at & (at - 1)) == 0 ? at / 2 : at / 3;  // 16 → 24 → 32 → 48 → 64 …
    }
    return out;
}

float ray_noise_scale(float first, float rest) { return std::sqrt(std::max(first * rest, 0.0f)) / std::max(first + rest, 1e-6f); }

float ray_noise_limit(int passes) { return 2.0f * std::sqrt(128.0f / static_cast<float>(std::clamp(passes, 1, kMaxRayPasses))); }

float ray_noise_masking(float contrast) { return std::clamp(1.0f + (contrast - 3.0f) * 0.1f, 1.0f, 3.0f); }

void ray_frame(Vec3 n, Vec3& t, Vec3& b) {
    // Duff ほか 2017。z が -1 に近くても 0 で割らない
    const float s = n.z < 0.0f ? -1.0f : 1.0f;
    const float a = -1.0f / (s + n.z), c = n.x * n.y * a;
    t = {1.0f + s * n.x * n.x * a, s * c, -s * n.x};
    b = {c, s + n.y * n.y * a, -n.y};
}

Vec3 sample_cosine(Vec3 n, Vec2 u) {
    Vec3 t, b;
    ray_frame(n, t, b);
    const float r = std::sqrt(u.x), phi = 2.0f * kPi * u.y;
    return normalize(t * (r * std::cos(phi)) + b * (r * std::sin(phi)) + n * std::sqrt(std::max(1.0f - u.x, 0.0f)));
}

Vec3 sample_ggx_normal(Vec3 n, Vec3 v, float alpha, Vec2 u) {
    if (alpha < kMirrorAlpha) return n;
    Vec3 t, b;
    ray_frame(n, t, b);
    const Vec3 l = normalize(Vec3{dot(v, t) * alpha, dot(v, b) * alpha, std::max(dot(v, n), 1e-4f)});
    const float phi = 2.0f * kPi * u.x;
    const float z = (1.0f - u.y) * (1.0f + l.z) - l.z;
    const float s = std::sqrt(std::clamp(1.0f - z * z, 0.0f, 1.0f));
    const Vec3 h{(s * std::cos(phi) + l.x) * alpha, (s * std::sin(phi) + l.y) * alpha, std::max(z + l.z, 1e-6f)};
    return normalize(t * h.x + b * h.y + n * h.z);
}

float ggx_reflection_density(float n_dot_v, float n_dot_h, float alpha) {
    const float a = std::max(alpha, kMirrorAlpha), a2 = a * a;
    const float h2 = n_dot_h * n_dot_h, d = (1.0f - h2) + h2 * a2;
    return a2 / (kPi * d * d) / (2.0f * (n_dot_v + std::sqrt(a2 + (1.0f - a2) * n_dot_v * n_dot_v)));
}

float ray_alpha(float roughness) { return roughness * roughness; }

float fresnel_dielectric(float cos_i, float eta, float& cos_t) {
    const float k = 1.0f - eta * eta * (1.0f - cos_i * cos_i);
    if (k <= 0.0f) {
        cos_t = 0.0f;
        return 1.0f;
    }
    cos_t = std::sqrt(k);
    const float s = (eta * cos_i - cos_t) / (eta * cos_i + cos_t);
    const float p = (cos_i - eta * cos_t) / (cos_i + eta * cos_t);
    return 0.5f * (s * s + p * p);
}

Vec3 refract_ray(Vec3 d, Vec3 n, float eta, float cos_i, float cos_t) { return normalize(d * eta + n * (eta * cos_i - cos_t)); }

float ray_ior(float ior, float refraction) {
    return std::max(1.0f + (std::clamp(ior, 1.0f, 4.0f) - 1.0f) * std::clamp(refraction, 0.0f, 1.0f), 1.0f);
}

Vec3 glass_absorption(Vec3 color, float distance) {
    const float k = std::max(distance, 0.0f) / kAbsorptionDistance;
    const auto one = [k](float c) { return std::pow(std::clamp(c, 0.0f, 1.0f), k); };
    return {one(color.x), one(color.y), one(color.z)};
}

RaySpectrum ray_spectrum(int pass, int passes) {
    if (passes < 3) return {};  // 3 色に分けられない
    // 回の順のままだと、画素の中の位置やレンズの位置と色がそろってしまうので、とびとびに並べる
    int step = std::max(static_cast<int>(static_cast<float>(passes) * 0.618034f), 1);
    while (std::gcd(step, passes) != 1) ++step;
    const auto at = [&](int i) { return (static_cast<float>(i) + 0.5f) / static_cast<float>(passes); };
    const auto tents = [](float t) {
        const auto tent = [t](float center) { return std::max(1.0f - std::abs(t - center) * 3.0f, 0.0f); };
        return Vec3{tent(1.0f / 6.0f), tent(0.5f), tent(5.0f / 6.0f)};
    };
    Vec3 sum{};
    for (int i = 0; i < passes; ++i) sum = sum + tents(at(i));
    const float t = at(static_cast<int>(static_cast<long long>(pass) * step % passes));
    const Vec3 w = tents(t);
    const auto n = static_cast<float>(passes);
    return {(t - 0.5f) * 3.0f, {w.x * n / sum.x, w.y * n / sum.y, w.z * n / sum.z}};
}

float environment_level(float solid_angle, int width) {
    const float texel = 2.0f * kPi / static_cast<float>(std::max(width, 1));
    return std::max(0.5f * std::log2(std::max(solid_angle, 1e-12f) / (texel * texel)), 0.0f);
}

}  // namespace text3d
