#include "text3d/crystal_light.hpp"

#include <algorithm>
#include <cmath>

#include "text3d/ray_sampling.hpp"

namespace text3d {

CrystalQuality crystal_quality(int level, bool moving, bool single) {
    CrystalQuality q;
    if (level >= kCrystalHigh) {
        q = {16, 6, 16, 0.03f, 0.02f, true};
    } else {
        q = {8, 2, 10, 0.1f, 0.05f, false};
    }
    if (single) {
        q.samples = q.enough = 1;
        q.waves = false;  // 1 回では色がそろわない
    } else if (moving) {
        q = {4, 2, 8, 0.1f, 0.05f, false};
    }
    return q;
}

Vec3 crystal_sample(int sample, int samples) {
    if (samples <= 1) return {0.5f, 0.5f, 0.5f};
    const float i = static_cast<float>(sample);
    const auto frac = [](float v) { return v - std::floor(v); };
    return {frac(0.65f + i * 0.7548776662f), frac(0.65f + i * 0.5698402910f), frac(0.5f + i * 0.6180339887f)};
}

Vec3 crystal_wave(float t) {
    const auto hill = [t](float at) { return std::max(1.0f - std::abs(t - at) * 3.0f, 0.0f); };
    return {hill(1.0f / 6.0f), hill(0.5f), hill(5.0f / 6.0f)};
}

float crystal_wave_shift(float t) { return (t - 0.5f) * 3.0f; }

GlassBeam reflect_beam(const GlassBeam& in, Vec3 n, float tilt, float roughness) {
    return {in.d - n * (2.0f * dot(in.d, n)), in.fan - n * (2.0f * dot(in.fan, n)), in.spread + 2.0f * (tilt + roughness * roughness)};
}

GlassBeam refract_beam(const GlassBeam& in, Vec3 n, float ior, float dispersion, bool leaving, float tilt, float roughness, float& reflected) {
    // 屈折した向き = d·eta + n·(eta·cos_i − cos_t)。eta と d を屈折率のずれで微分したものが、出ていく束の fan
    const float eta = leaving ? ior : 1.0f / ior, turn = leaving ? dispersion : -dispersion / (ior * ior);
    const float cos_i = std::clamp(-dot(in.d, n), 0.0f, 1.0f);
    float cos_t = 0.0f;
    reflected = fresnel_dielectric(cos_i, eta, cos_t);
    const float dci = -dot(in.fan, n);
    const float dct = -(eta * turn * (1.0f - cos_i * cos_i) - eta * eta * cos_i * dci) / std::max(cos_t, 0.05f);
    GlassBeam out;
    out.d = refract_ray(in.d, n, eta, cos_i, cos_t);
    out.fan = in.d * turn + in.fan * eta + n * (turn * cos_i + eta * dci - dct);
    out.spread = in.spread * eta + std::abs(eta * cos_i - cos_t) * (tilt + roughness * roughness);
    return out;
}

float crystal_light_disc(float offset, float size) {
    size = std::max(size, kCrystalLightSize);
    return std::exp(-(offset * offset) / (size * size)) / (size * size);
}

CrystalView crystal_view(const Mat4& view_proj, Vec3 eye, Vec2 shift, Vec2 slide) {
    // クリップ座標の x・y・w の行を、視点からの向きについて解く (それぞれの行だけを 1 にする向き)
    const auto row = [&](int r) { return Vec3{view_proj.m[r][0], view_proj.m[r][1], view_proj.m[r][2]}; };
    const Vec3 x = row(0), y = row(1), w = row(3);
    const float det = dot(x, cross(y, w)), k = det != 0.0f ? 1.0f / det : 0.0f;
    CrystalView v;
    v.right = cross(y, w) * k;
    v.up = cross(w, x) * k;
    // 画面の位置 = もとの位置 + shift + slide ÷ 奥行き なので、同じ画面の点に写るもとの点は、視点を slide だけ戻した所からの直線に並ぶ
    v.dir = cross(x, y) * k - v.right * shift.x - v.up * shift.y;
    v.origin = eye - v.right * slide.x - v.up * slide.y;
    return v;
}

int crystal_pixels(int width, int height) { return (std::max(width, 0) + 7) / 8 * ((std::max(height, 0) + 7) / 8) * 64; }

CrystalPixel crystal_pixel(int index, int width) {
    const int tiles = std::max((width + 7) / 8, 1), tile = index / 64;
    const auto even_bits = [](int i) {  // 0・2・4 ビット目を集める
        i &= 0x15;
        i = (i | i >> 1) & 0x33;
        return (i | i >> 2) & 7;
    };
    return {tile % tiles * 8 + even_bits(index), tile / tiles * 8 + even_bits(index >> 1)};
}

int crystal_batches(int pixels, int samples) {
    constexpr double kBatch = 2e6;  // 1 度に渡す大きさ (画素 × 回数)
    const double work = static_cast<double>(std::max(pixels, 0)) * std::max(samples, 1);
    return std::max(static_cast<int>(std::ceil(work / kBatch)), 1);
}

int crystal_bands(int width, int height, int samples) {
    constexpr double kBand = 5e5;  // 1 度に渡す大きさ (画素 × 回数)
    const double work = static_cast<double>(std::max(width, 0)) * std::max(height, 0) * std::max(samples, 1);
    return std::clamp(static_cast<int>(std::ceil(work / kBand)), 1, std::max(height, 1));
}

}  // namespace text3d
