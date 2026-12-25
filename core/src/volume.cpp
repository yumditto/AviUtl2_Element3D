#include "text3d/volume.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

#include "text3d/parallel.hpp"

namespace text3d {

namespace {

constexpr float kOctaveGain = 1.6f;      // 1 段の値をおよそ -1〜1 にする
constexpr float kNoiseGain = 1.1f;       // 1 段目がムラを動かす幅
constexpr float kNoiseCut = 0.7f;        // 強さ 100% のとき、ムラの平均が値から引く量
constexpr float kSharpest = 0.15f;       // 強さ 100% のときの、濃さ 0 から 1 までの値の幅

// 格子の番号 → ばらばらの 96 ビット (fog.cpp と同じ pcg3d)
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

struct Pair {
    float a = 0.0f, b = 0.0f;
};

// 繰り返す模様の 2 成分 (変化は、この 2 つの間を回す)
Pair octave_pair(Vec3 q) {
    const float fx = std::floor(q.x), fy = std::floor(q.y), fz = std::floor(q.z);
    const Vec3 f{q.x - fx, q.y - fy, q.z - fz};
    const Vec3 w{fade(f.x), fade(f.y), fade(f.z)};
    const auto cell = [](float v) { return static_cast<std::uint32_t>(static_cast<std::int32_t>(v)); };
    constexpr std::uint32_t kWrap = kVolumeNoiseCells - 1;
    static_assert((kVolumeNoiseCells & (kVolumeNoiseCells - 1)) == 0);
    Pair sum;
    for (std::uint32_t k = 0; k < 8; ++k) {
        const std::uint32_t ox = k & 1u, oy = (k >> 1) & 1u, oz = k >> 2;
        std::uint32_t hx = (cell(fx) + ox) & kWrap, hy = (cell(fy) + oy) & kWrap, hz = (cell(fz) + oz) & kWrap;
        pcg3d(hx, hy, hz);
        const Vec3 d{f.x - static_cast<float>(ox), f.y - static_cast<float>(oy), f.z - static_cast<float>(oz)};
        const float weight = (ox ? w.x : 1.0f - w.x) * (oy ? w.y : 1.0f - w.y) * (oz ? w.z : 1.0f - w.z);
        sum.a += dot(gradient(hx), d) * weight;
        sum.b += ((hx >> 31) != 0u ? -1.0f : 1.0f) * dot(gradient(hy), d) * weight;
    }
    return sum;
}

float smooth(float edge, float t) {
    const float x = std::clamp(t / std::max(edge, 1e-3f), 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

// from 段目から to 段目の手前までが、ムラ (0〜1) を動かす量
float octaves_sum(const VolumeParams& v, Vec3 p, int from, int to) {
    Vec3 q = (p - v.noise_offset) * (1.0f / std::max(v.noise_size, 1.0f));
    float sum = 0.0f, amp = kNoiseGain;
    for (int i = 0; i < std::min({to, v.detail, kVolumeMaxDetail}); ++i) {
        if (i >= from) {
            const float n = volume_octave(q, v.noise_phase);
            sum += amp * (n + (0.6f - 2.0f * std::abs(n) - n) * v.puff);
        }
        amp *= 0.5f;
        q = q * 2.0f + Vec3{0.37f, 0.71f, 0.53f};
    }
    return sum;
}

}  // namespace

float volume_body(const VolumeParams& v, Vec3 p) {
    const Vec3 u{p.x / std::max(v.half.x, 1e-3f), p.y / std::max(v.half.y, 1e-3f), p.z / std::max(v.half.z, 1e-3f)};
    float t = 0.0f;
    switch (v.shape) {
        case VolumeShape::Box: t = 1.0f - std::max({std::abs(u.x), std::abs(u.y), std::abs(u.z)}); break;
        case VolumeShape::Sphere: t = 1.0f - length(u); break;
        case VolumeShape::Cylinder: t = 1.0f - std::max(std::sqrt(u.x * u.x + u.z * u.z), std::abs(u.y)); break;
    }
    return smooth(v.edge, t);
}

float volume_value(const VolumeParams& v, Vec3 p, int octaves) {
    const float body = volume_body(v, p);
    return v.noise > 0.0f ? body - v.noise * (kNoiseCut - octaves_sum(v, p, 0, octaves)) : body;
}

float volume_fine(const VolumeParams& v, Vec3 p, int from) { return v.noise > 0.0f ? v.noise * octaves_sum(v, p, from, kVolumeMaxDetail) : 0.0f; }

float volume_cover(const VolumeParams& v, float value, float body) {
    return std::clamp(std::min(value, body) / std::max(1.0f - v.noise, kSharpest), 0.0f, 1.0f);
}

float volume_cover_mean(float a, float b) {
    const auto filled = [](float x) { return x <= 0.0f ? 0.0f : x < 1.0f ? 0.5f * x * x : x - 0.5f; };  // 0 から x までの面積
    return std::abs(b - a) < 1e-3f ? std::clamp(0.5f * (a + b), 0.0f, 1.0f) : (filled(b) - filled(a)) / (b - a);
}

float volume_density(const VolumeParams& v, Vec3 p) { return v.density * volume_cover(v, volume_value(v, p), volume_body(v, p)); }

bool volume_span(const VolumeParams& v, Vec3 origin, Vec3 dir, float& enter, float& leave) {
    float t0 = 0.0f, t1 = std::numeric_limits<float>::max();
    const auto slab = [&](float o, float d, float h) {
        if (std::abs(d) < 1e-12f) {
            if (std::abs(o) >= h) t1 = -1.0f;
            return;
        }
        const float a = (-h - o) / d, b = (h - o) / d;
        t0 = std::max(t0, std::min(a, b));
        t1 = std::min(t1, std::max(a, b));
    };
    // 丸い形: 大きさで割って、半径 1 の球か円柱に直す
    const auto round = [&](Vec3 o, Vec3 d) {
        const float a = dot(d, d), b = dot(o, d), c = dot(o, o) - 1.0f;
        if (a < 1e-20f) {
            if (c >= 0.0f) t1 = -1.0f;
            return;
        }
        const float disc = b * b - a * c;
        if (disc <= 0.0f) {
            t1 = -1.0f;
            return;
        }
        const float root = std::sqrt(disc);
        t0 = std::max(t0, (-b - root) / a);
        t1 = std::min(t1, (-b + root) / a);
    };
    const Vec3 h{std::max(v.half.x, 1e-3f), std::max(v.half.y, 1e-3f), std::max(v.half.z, 1e-3f)};
    const Vec3 o{origin.x / h.x, origin.y / h.y, origin.z / h.z}, d{dir.x / h.x, dir.y / h.y, dir.z / h.z};
    switch (v.shape) {
        case VolumeShape::Box:
            slab(origin.x, dir.x, h.x);
            slab(origin.y, dir.y, h.y);
            slab(origin.z, dir.z, h.z);
            break;
        case VolumeShape::Sphere: round(o, d); break;
        case VolumeShape::Cylinder:
            slab(origin.y, dir.y, h.y);
            round({o.x, 0.0f, o.z}, {d.x, 0.0f, d.z});
            break;
    }
    if (!(t1 > t0)) return false;
    enter = t0;
    leave = t1;
    return true;
}

bool same_volume_value(const VolumeParams& a, const VolumeParams& b) {
    const auto same = [](Vec3 u, Vec3 v) { return u.x == v.x && u.y == v.y && u.z == v.z; };
    if (a.shape != b.shape || !same(a.half, b.half) || a.edge != b.edge || a.noise != b.noise) return false;
    if (!(a.noise > 0.0f)) return true;
    return a.noise_size == b.noise_size && a.detail == b.detail && a.puff == b.puff && same(a.noise_offset, b.noise_offset) && a.noise_phase == b.noise_phase;
}

VolumeGrid volume_grid(FogQuality quality, const VolumeParams& v) {
    VolumeGrid g;
    int cells = 128, lit = 48;
    g.steps = 64;
    g.shadow_steps = 12;
    if (quality == FogQuality::Light) {
        cells = 64;
        lit = 32;
        g.steps = 32;
        g.shadow_steps = 8;
    } else if (quality == FogQuality::High) {
        cells = 192;
        lit = 64;
        g.steps = 128;
        g.shadow_steps = 20;
    }
    // 一番長い辺をこの数に分け、ほかの辺も同じ升目の大きさにする
    const std::array<float, 3> half{v.half.x, v.half.y, v.half.z};
    const float longest = std::max({half[0], half[1], half[2], 1e-3f});
    const auto along = [&](std::size_t axis, int most) {
        return std::clamp(static_cast<int>(std::ceil(static_cast<float>(most) * half[axis] / longest)), 8, most);
    };
    for (std::size_t i = 0; i < 3; ++i) {
        g.cells[i] = along(i, cells);
        g.lit[i] = along(i, lit);
    }
    // 模様の 1 周期 (一番大きいムラの大きさ ÷ 2 の段の番号乗) が 4 升目より細かい段は、格子では形が崩れる
    const float finest = 4.0f * 2.0f * longest / static_cast<float>(cells);
    const int detail = std::clamp(v.detail, 1, kVolumeMaxDetail);
    for (float size = v.noise_size; g.split < detail && size >= finest; size *= 0.5f) ++g.split;
    return g;
}

float volume_octave(Vec3 q, float phase) {
    const Pair n = octave_pair(q);
    return kOctaveGain * (std::cos(phase) * n.a + std::sin(phase) * n.b);
}

std::vector<std::int16_t> volume_noise_image(int texels) {
    const auto n = static_cast<std::size_t>(std::max(texels, 1));
    std::vector<std::int16_t> out(n * n * n * 2);
    const float step = static_cast<float>(kVolumeNoiseCells) / static_cast<float>(n);
    const auto pack = [](float v) { return static_cast<std::int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f)); };
    parallel_for(n, [&](std::size_t z) {
        std::int16_t* to = out.data() + z * n * n * 2;
        for (std::size_t y = 0; y < n; ++y) {
            for (std::size_t x = 0; x < n; ++x) {
                const Pair v = octave_pair({(static_cast<float>(x) + 0.5f) * step, (static_cast<float>(y) + 0.5f) * step, (static_cast<float>(z) + 0.5f) * step});
                *to++ = pack(v.a);
                *to++ = pack(v.b);
            }
        }
    });
    return out;
}

}  // namespace text3d
