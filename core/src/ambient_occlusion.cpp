#include "text3d/ambient_occlusion.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

namespace {

// 整数ハッシュ (シェーダの ao_hash と同じ)
std::uint32_t ao_hash(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

float ao_rand(std::uint32_t seed) { return static_cast<float>(ao_hash(seed) >> 8) * (1.0f / 16777216.0f); }

}  // namespace

float ao_view_z(float depth, const AoCamera& cam) {
    // d = f / (f - n) × (1 - n / z)  →  z = n / (1 - d (f - n) / f)
    const float k = 1.0f - depth * (cam.far_z - cam.near_z) / cam.far_z;
    return cam.near_z / std::max(k, 1e-7f);
}

Vec3 ao_view_position(float px, float py, float view_z, const AoCamera& cam) {
    return {(px - 0.5f * static_cast<float>(cam.width)) * view_z / cam.focal_px,
            (py - 0.5f * static_cast<float>(cam.height)) * view_z / cam.focal_px, view_z};
}

Vec3 ao_kernel(int i) {
    const std::uint32_t s = static_cast<std::uint32_t>(i) * 3u;
    // 半球の向き: z = cos θ (0.15〜1)、方位は一様
    const float z = 0.15f + 0.85f * ao_rand(s + 1u);
    const float phi = 6.28318530717959f * ao_rand(s + 2u);
    const float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
    // 長さ: 近くを多めに (0.1〜1)
    float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(kAoSamples);
    t = 0.1f + 0.9f * t * t;
    return Vec3{r * std::cos(phi), r * std::sin(phi), z} * t;
}

Vec3 ao_noise(int x, int y) {
    const std::uint32_t s = static_cast<std::uint32_t>((x & 3) + 4 * (y & 3)) + 101u;
    const float a = 6.28318530717959f * ao_rand(s);
    return {std::cos(a), std::sin(a), 0.0f};
}

float ao_bias(const AoParams& p) { return 0.5f + 0.03f * std::max(p.radius, 0.0f); }

std::vector<float> compute_ao_raw(const std::vector<float>& depth, const AoCamera& cam, const AoParams& p) {
    const int w = cam.width, h = cam.height;
    std::vector<float> out(depth.size(), 1.0f);
    if (w <= 0 || h <= 0 || depth.size() != static_cast<size_t>(w) * static_cast<size_t>(h) || !(p.radius > 0.0f)) return out;
    auto d_at = [&](int x, int y) { return depth[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)]; };
    auto pos_at = [&](int x, int y) {
        return ao_view_position(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, ao_view_z(d_at(x, y), cam), cam);
    };
    const float bias = ao_bias(p);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float d = d_at(x, y);
            if (d >= 1.0f) continue;
            const Vec3 P = pos_at(x, y);
            // 法線: 左右・上下のうち、奥行きの差が小さい側との差
            auto pick = [&](int ax, int ay, int bx, int by) {
                const bool a_ok = ax >= 0 && ax < w && ay >= 0 && ay < h && d_at(ax, ay) < 1.0f;
                const bool b_ok = bx >= 0 && bx < w && by >= 0 && by < h && d_at(bx, by) < 1.0f;
                const Vec3 A = a_ok ? pos_at(ax, ay) : P, B = b_ok ? pos_at(bx, by) : P;
                const float da = a_ok ? std::fabs(A.z - P.z) : 1e30f, db = b_ok ? std::fabs(B.z - P.z) : 1e30f;
                if (!a_ok && !b_ok) return Vec3{};
                return da <= db ? P - A : B - P;  // どちらも +方向の差
            };
            const Vec3 dx = pick(x - 1, y, x + 1, y);
            const Vec3 dy = pick(x, y - 1, x, y + 1);
            Vec3 n = cross(dx, dy);
            if (length(n) < 1e-12f) continue;
            n = normalize(n);
            if (dot(n, P) > 0.0f) n = n * -1.0f;  // カメラの方を向かせる
            const Vec3 r = ao_noise(x, y);
            Vec3 t = r - n * dot(r, n);
            if (length(t) < 1e-6f) t = std::fabs(n.x) < 0.9f ? cross(n, Vec3{1, 0, 0}) : cross(n, Vec3{0, 1, 0});
            t = normalize(t);
            const Vec3 b = cross(n, t);
            float occ = 0.0f;
            for (int i = 0; i < kAoSamples; ++i) {
                const Vec3 k = ao_kernel(i);
                const Vec3 S = P + (t * k.x + b * k.y + n * k.z) * p.radius;
                if (S.z <= cam.near_z) continue;
                const float sx = S.x * cam.focal_px / S.z + 0.5f * static_cast<float>(w);
                const float sy = S.y * cam.focal_px / S.z + 0.5f * static_cast<float>(h);
                const int ix = static_cast<int>(std::floor(sx)), iy = static_cast<int>(std::floor(sy));
                if (ix < 0 || iy < 0 || ix >= w || iy >= h) continue;
                const float sd = d_at(ix, iy);
                if (sd >= 1.0f) continue;
                const float scene_z = ao_view_z(sd, cam);
                if (scene_z <= S.z - bias) {
                    const float range = p.radius / std::max(std::fabs(P.z - scene_z), 1e-4f);
                    occ += std::clamp(range, 0.0f, 1.0f);
                }
            }
            out[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] = 1.0f - occ / static_cast<float>(kAoSamples);
        }
    }
    return out;
}

std::vector<float> blur_ao(const std::vector<float>& ao, const std::vector<float>& depth, const AoCamera& cam, const AoParams& p) {
    const int w = cam.width, h = cam.height;
    std::vector<float> out(ao);
    if (w <= 0 || h <= 0 || ao.size() != depth.size() || ao.size() != static_cast<size_t>(w) * static_cast<size_t>(h)) return out;
    const float limit = 0.5f * std::max(p.radius, 1.0f);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t c = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
            if (depth[c] >= 1.0f) continue;
            const float zc = ao_view_z(depth[c], cam);
            float sum = 0.0f, wsum = 0.0f;
            for (int j = -2; j < 2; ++j) {
                for (int i = -2; i < 2; ++i) {
                    const int xx = std::clamp(x + i, 0, w - 1), yy = std::clamp(y + j, 0, h - 1);
                    const size_t k = static_cast<size_t>(yy) * static_cast<size_t>(w) + static_cast<size_t>(xx);
                    if (depth[k] >= 1.0f || std::fabs(ao_view_z(depth[k], cam) - zc) > limit) continue;
                    sum += ao[k];
                    wsum += 1.0f;
                }
            }
            if (wsum > 0.0f) out[c] = sum / wsum;
        }
    }
    return out;
}

}  // namespace text3d
