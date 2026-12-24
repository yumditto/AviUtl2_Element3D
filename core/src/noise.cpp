#include "text3d/noise.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace text3d {

namespace {

// 1 段の値のほとんど (99.9%) が -1〜1 に入る倍率 (tests/test_noise.cpp で確かめる)
constexpr float kNoiseScale = 1.8f;

// 格子の番号 → ばらばらの 96 ビット (Jarzynski・Olano 2020 の pcg3d)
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

// 32 ビットから -1〜1 の値を 3 つ
Vec3 gradient(std::uint32_t h) {
    const auto v = [](std::uint32_t bits) { return static_cast<float>(bits & 1023u) * (2.0f / 1023.0f) - 1.0f; };
    return {v(h), v(h >> 10), v(h >> 20)};
}

float fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }

// 1 段。cs = (cos 変化, sin 変化)
Vec3 noise_octave(Vec3 p, std::uint32_t seed, float c, float s) {
    const float fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    const Vec3 f{p.x - fx, p.y - fy, p.z - fz};
    const Vec3 w{fade(f.x), fade(f.y), fade(f.z)};
    const auto ix = static_cast<std::uint32_t>(static_cast<std::int32_t>(fx));
    const auto iy = static_cast<std::uint32_t>(static_cast<std::int32_t>(fy));
    const auto iz = static_cast<std::uint32_t>(static_cast<std::int32_t>(fz));
    const float c2 = c * c - s * s, s2 = 2.0f * c * s;  // 2 倍の速さで変わる角
    Vec3 sum{0.0f, 0.0f, 0.0f};
    for (std::uint32_t k = 0; k < 8; ++k) {
        const std::uint32_t ox = k & 1u, oy = (k >> 1) & 1u, oz = k >> 2;
        std::uint32_t hx = ix + ox, hy = iy + oy, hz = iz + oz + seed;
        pcg3d(hx, hy, hz);
        const Vec3 d{f.x - static_cast<float>(ox), f.y - static_cast<float>(oy), f.z - static_cast<float>(oz)};
        const Vec3 gx = gradient(hx), gy = gradient(hy), gz = gradient(hz);
        const float a = dot(gx, d), b = dot(gy, d), e = dot(gz, d);
        // 変化: 角ごとに、2 つの向きの間を 1 周か 2 周する (どちらへ回るかも角ごと)。0 と 2π で同じ
        const float cc = (hx >> 30) & 1u ? c2 : c;
        const float ss = ((hx >> 30) & 1u ? s2 : s) * ((hx >> 31) != 0u ? -1.0f : 1.0f);
        const float e2 = gz.y * d.x + gz.z * d.y + gz.x * d.z;
        const Vec3 v{cc * a + ss * b, cc * b - ss * a, cc * e + ss * e2};
        const float weight = (ox ? w.x : 1.0f - w.x) * (oy ? w.y : 1.0f - w.y) * (oz ? w.z : 1.0f - w.z);
        sum = sum + v * weight;
    }
    return sum;
}

// とがり: 0 の所を尾根にする。頂上はわずかに丸める (三角形の細かさで描けない角を作らない)。
// 0.3 は平均を 0 にする値 (形全体がずれないように)
float ridge(float n) { return 1.4f * (0.3f - std::sqrt(n * n + 0.004f)); }

}  // namespace

Vec3 vector_noise(const NoiseField& f, Vec3 p) {
    const float c = std::cos(f.phase), s = std::sin(f.phase);
    Vec3 q = p * f.frequency - f.offset;
    Vec3 sum{0.0f, 0.0f, 0.0f};
    float amp = 1.0f;
    const int detail = std::clamp(f.detail, 1, kMaxNoiseDetail);
    for (int i = 0; i < detail; ++i) {
        Vec3 n = noise_octave(q, static_cast<std::uint32_t>(i) * 1013u, c, s) * kNoiseScale;
        // 尾根は手前 (-Z)・上 (-Y)・右 (+X) へ出す (位置だけで決めるので、反対側の面では谷になる)
        if (f.kind == NoiseKind::Ridged) n = {ridge(n.x), -ridge(n.y), -ridge(n.z)};
        sum = sum + n * amp;
        amp *= 0.5f;
        // 段ごとに格子をずらす (格子の点の上はどの段も 0 になるので、重なると動かない点が残る)
        q = q * 2.0f + Vec3{0.37f, 0.71f, 0.53f};
    }
    return sum;
}

float noise_limit(const NoiseField& f) {
    // 段どうしの山が重なることはまれなので、足し算ではなく 2 乗和の平方根で広げる
    float sum = 0.0f;
    for (int i = 0; i < std::clamp(f.detail, 1, kMaxNoiseDetail); ++i) sum += std::ldexp(1.0f, -2 * i);
    return 1.2f * std::sqrt(sum);
}

}  // namespace text3d
