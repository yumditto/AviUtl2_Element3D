#include "text3d/surface_pattern.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

namespace {

constexpr float kPi = 3.14159265358979f;
// 法線を傾ける強さ (模様の座標 1 あたりの高さの変化 × これ)
constexpr float kReliefBump = 0.35f;
// 凹んだ所を粗くする量 (強さ 1・最も凹んだ所で粗さに足す)
constexpr float kReliefRough = 0.3f;
// 傾きを測る差分の幅 (模様の座標)
constexpr float kGradientStep = 0.03f;

float frac(float x) { return x - std::floor(x); }
float smooth01(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// 線分 a-b までの距離
float segment_distance(float px, float py, float ax, float ay, float bx, float by) {
    const float dx = bx - ax, dy = by - ay;
    const float len2 = dx * dx + dy * dy;
    const float t = len2 > 0.0f ? std::clamp(((px - ax) * dx + (py - ay) * dy) / len2, 0.0f, 1.0f) : 0.0f;
    const float ex = px - (ax + dx * t), ey = py - (ay + dy * t);
    return std::sqrt(ex * ex + ey * ey);
}

}  // namespace

bool pattern_is_relief(PatternType type) {
    return type == PatternType::Hairline || type == PatternType::Scratch || type == PatternType::Satin;
}

std::uint32_t pattern_slot_mask(PatternTarget target) {
    switch (target) {
        case PatternTarget::TextFront:
            return 0x1u;
        case PatternTarget::TextBevel:
            return 0x2u;
        case PatternTarget::TextSide:
            return 0x4u;
        case PatternTarget::TextAll:
            return 0xfu;
        case PatternTarget::Border1:
        case PatternTarget::Border2:
        case PatternTarget::Border3:
        case PatternTarget::Border4:
            return 0xfu << (4 * (static_cast<int>(target) - static_cast<int>(PatternTarget::Border1) + 1));
        case PatternTarget::BordersAll:
            return ((1u << ((kEffectBorderLayers + 1) * 4)) - 1u) & ~0xfu;
        case PatternTarget::Everything:
        case PatternTarget::Count:
            break;
    }
    return (1u << ((kEffectBorderLayers + 1) * 4)) - 1u;
}

float pattern_hash(int x, int y, std::uint32_t seed) {
    std::uint32_t h = static_cast<std::uint32_t>(x) * 1973u + static_cast<std::uint32_t>(y) * 9277u + seed * 26699u + 0x68E31DA4u;
    h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
    h = (h ^ (h >> 12)) * 0x297A2D39u;
    h ^= h >> 15;
    return static_cast<float>(h & 0xffffu) / 65535.0f;
}

float value_noise(float x, float y, std::uint32_t seed) {
    const float fx = std::floor(x), fy = std::floor(y);
    const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
    float tx = x - fx, ty = y - fy;
    tx = tx * tx * (3.0f - 2.0f * tx);
    ty = ty * ty * (3.0f - 2.0f * ty);
    const float a = pattern_hash(ix, iy, seed), b = pattern_hash(ix + 1, iy, seed);
    const float c = pattern_hash(ix, iy + 1, seed), d = pattern_hash(ix + 1, iy + 1, seed);
    return (a + (b - a) * tx) + ((c + (d - c) * tx) - (a + (b - a) * tx)) * ty;
}

float pattern_value(PatternType type, float u, float v) {
    switch (type) {
        case PatternType::Hairline:
            // u の向きに長く伸びた細い筋 (v の向きの 1 周期 = 太い筋 1 本、細かい筋を重ねる)
            return value_noise(u * 0.02f, v, 1u) * 0.5f + value_noise(u * 0.04f + 17.0f, v * 3.1f, 2u) * 0.3f +
                   value_noise(u * 0.08f + 31.0f, v * 7.3f, 10u) * 0.2f;
        case PatternType::Scratch: {
            // 格子の 1 マスに 2 本まで、ばらばらの向き・長さ・深さ・太さの細い溝 (まわりの 3×3 マスを見る)
            const int cx = static_cast<int>(std::floor(u)), cy = static_cast<int>(std::floor(v));
            float groove = 0.0f;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int kx = cx + dx, ky = cy + dy;
                    for (std::uint32_t j = 0; j < 2u; ++j) {
                        const std::uint32_t sd = j * 16u;
                        if (pattern_hash(kx, ky, 7u + sd) < 0.3f) continue;  // 傷のないマス
                        const float mx = static_cast<float>(kx) + pattern_hash(kx, ky, 3u + sd);
                        const float my = static_cast<float>(ky) + pattern_hash(kx, ky, 4u + sd);
                        const float ang = pattern_hash(kx, ky, 5u + sd) * kPi;
                        const float half = 0.3f + 0.8f * pattern_hash(kx, ky, 6u + sd);
                        const float depth = 0.35f + 0.65f * pattern_hash(kx, ky, 11u + sd);
                        const float width = 0.025f + 0.025f * pattern_hash(kx, ky, 12u + sd);
                        const float ex = std::cos(ang) * half, ey = std::sin(ang) * half;
                        const float d = segment_distance(u, v, mx - ex, my - ey, mx + ex, my + ey);
                        groove = std::max(groove, (1.0f - smooth01(0.0f, width, d)) * depth);
                    }
                }
            }
            return 1.0f - groove;  // 溝は低い
        }
        case PatternType::Satin:
            return value_noise(u, v, 8u) * 0.6f + value_noise(u * 2.3f + 5.0f, v * 2.3f + 9.0f, 9u) * 0.4f;
        case PatternType::Stripe:
            return smooth01(-0.15f, 0.15f, std::sin(2.0f * kPi * u));
        case PatternType::Checker:
            return smooth01(-0.08f, 0.08f, std::sin(kPi * u) * std::sin(kPi * v));
        case PatternType::Dot: {
            const float x = frac(u) - 0.5f, y = frac(v) - 0.5f;
            return 1.0f - smooth01(0.26f, 0.3f, std::sqrt(x * x + y * y));
        }
        case PatternType::Hex: {
            // 正六角形の格子の線 (1 周期 = 六角形の横の間隔)
            const float sq3 = 1.7320508f;
            float ax = frac(u) - 0.5f, ay = frac(v / sq3) * sq3 - sq3 * 0.5f;
            float bx = frac(u + 0.5f) - 0.5f, by = frac(v / sq3 + 0.5f) * sq3 - sq3 * 0.5f;
            if (ax * ax + ay * ay > bx * bx + by * by) {
                ax = bx;
                ay = by;
            }
            // 中心からの六角形の距離 (0.5 で辺)
            const float qx = std::abs(ax), qy = std::abs(ay);
            const float hd = std::max(qx, (qx + sq3 * qy) * 0.5f);
            return smooth01(0.42f, 0.47f, hd);
        }
        case PatternType::None:
        case PatternType::Count:
            break;
    }
    return 0.0f;
}

void apply_surface_patterns(const SurfacePatterns& patterns, int slot, Vec3 p, Vec3& n, PbrMaterial& m) {
    const Vec3 n0 = n;  // 投影する平面は模様をかける前の法線で選ぶ (重ねても同じ平面)
    for (const SurfacePattern& pat : patterns) {
        if (pat.type == PatternType::None || pat.strength <= 0.0f || slot < 0 || slot >= kMeshMaterialSlots ||
            ((pat.slot_mask >> effect_slot(slot)) & 1u) == 0u)
            continue;
        const float strength = std::clamp(pat.strength, 0.0f, 1.0f);
        const float scale = std::max(std::isfinite(pat.scale) ? pat.scale : 1.0f, 0.1f);
        // 投影する平面の 2 軸 (前面・背面・ベベルは xy、側面は法線に近い縦の平面)
        Vec3 ta{1, 0, 0}, tb{0, 1, 0};
        if (slot % 4 == 2) {
            if (std::abs(n0.x) > std::abs(n0.y)) {
                ta = {0, 0, 1};  // 左右を向いた側面: zy
            } else {
                tb = {0, 0, 1};  // 上下を向いた側面: xz
            }
        }
        const float pa = dot(p, ta), pb = dot(p, tb);
        const float ang = (std::isfinite(pat.angle_deg) ? pat.angle_deg : 0.0f) * kPi / 180.0f;
        const float c = std::cos(ang), s = std::sin(ang);
        // 模様の座標: 平面の座標を -角度 だけ回して大きさで割る (模様の u 軸が平面で 角度 の向き)
        const float u = (pa * c + pb * s) / scale;
        const float v = (-pa * s + pb * c) / scale;
        const float h = pattern_value(pat.type, u, v);
        if (pattern_is_relief(pat.type)) {
            const float e = kGradientStep;
            const float gu = (pattern_value(pat.type, u + e, v) - pattern_value(pat.type, u - e, v)) / (2.0f * e);
            const float gv = (pattern_value(pat.type, u, v + e) - pattern_value(pat.type, u, v - e)) / (2.0f * e);
            // 模様の座標の傾き → 平面の 2 軸の向き
            const Vec3 du = ta * c + tb * s;
            const Vec3 dv = ta * -s + tb * c;
            const Vec3 bent = n - (du * gu + dv * gv) * (kReliefBump * strength);
            const float len = length(bent);
            if (len > 1e-6f) n = bent * (1.0f / len);
            m.roughness = std::clamp(m.roughness + (1.0f - h) * kReliefRough * strength, 0.0f, 1.0f);
        } else {
            const float k = h * strength;
            m.base_color = m.base_color + (pat.color - m.base_color) * k;
        }
    }
}

}  // namespace text3d
