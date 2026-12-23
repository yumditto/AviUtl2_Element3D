#include "text3d/surface_shader.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

namespace {

float saturate(float x) { return std::isfinite(x) ? std::clamp(x, 0.0f, 1.0f) : 0.0f; }
float luminance(Vec3 c) { return c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f; }
float smooth(float lo, float hi, float x) {
    const float t = saturate((x - lo) / (hi - lo));
    return t * t * (3.0f - 2.0f * t);
}
float param(const PbrMaterial& m, int index) { return m.shader_params[static_cast<std::size_t>(index)]; }
// 光の色 (一番明るい色を 1 にしたもの)。光が無ければ白
Vec3 light_tint(Vec3 light) {
    constexpr float kEps = 1e-3f;
    const float k = 1.0f / (std::max({light.x, light.y, light.z, 0.0f}) + kEps);
    return {(light.x + kEps) * k, (light.y + kEps) * k, (light.z + kEps) * k};
}
// 粗さ (0〜1) → Charlie の分布の α の逆数。0 は毛足がそろいすぎて輪郭の線だけになるので、分布の粗さ 0.3 から使う
float velvet_inverse_alpha(float roughness) {
    const float r = 0.3f + 0.7f * saturate(roughness);
    return 1.0f / (r * r);
}

}  // namespace

float toon_level(float x, float steps, float blur) {
    const float last = std::max(steps, static_cast<float>(kMinToonSteps)) - 1.0f;
    const float y = std::isfinite(x) ? std::max(x, 0.0f) * last : last + 1.0f;
    const float half = std::clamp(blur, 1e-4f, 1.0f) * 0.5f;
    const float edge = std::max(std::floor(y + 0.5f), 1.0f);  // 一番近い段の境目
    return std::min(edge - 1.0f + smooth(edge - half, edge + half, y), last) / last;
}

float toon_highlight(float mirror_luminance, float blur) {
    const float half = std::clamp(blur, 1e-4f, 1.0f) * 0.5f;
    return smooth(1.0f - half, 1.0f + half, mirror_luminance / kToonHighlightStart);
}

Vec3 toon_color(const PbrMaterial& m, Vec3 diffuse_light, Vec3 mirror_light) {
    const float metal = saturate(m.metallic);
    const Vec3 light = diffuse_light * (1.0f - metal) + mirror_light * metal;
    const float scale = 1.0f / std::max(param(m, kToonBorder), 1e-3f);
    const float level = toon_level(luminance(light) * scale, param(m, kToonSteps), param(m, kToonSoftness));
    const Vec3 tint = light_tint(light);
    const Vec3 paint = m.shader_color * (1.0f - level) + Vec3{1.0f, 1.0f, 1.0f} * level;
    const Vec3 color{m.base_color.x * tint.x * paint.x, m.base_color.y * tint.y * paint.y, m.base_color.z * tint.z * paint.z};
    const float shine = toon_highlight(luminance(mirror_light), param(m, kToonSoftness)) * saturate(param(m, kToonHighlight));
    return color * (1.0f - shine) + light_tint(mirror_light) * shine;
}

float fresnel_rim(const PbrMaterial& m, float n_dot_v) {
    return saturate(param(m, kFresnelStrength)) * std::pow(1.0f - saturate(n_dot_v), std::max(param(m, kFresnelPower), 0.01f));
}

float velvet_lobe(float n_dot_l, float n_dot_v, float n_dot_h, float roughness) {
    if (n_dot_l <= 0.0f) return 0.0f;
    const float inv = velvet_inverse_alpha(roughness);
    const float sin_h = std::sqrt(std::max(1.0f - n_dot_h * n_dot_h, 0.0f));
    const float d = (2.0f + inv) * std::pow(sin_h, inv) * 0.5f;  // 1 / π は拡散と同じく光の側に含める
    return d * n_dot_l / (4.0f * (n_dot_l + n_dot_v - n_dot_l * n_dot_v));
}

float velvet_albedo(float n_dot_v, float roughness) {
    // 数値積分した値に合わせた近似 (差は 0.025 まで。tests/test_surface_shader.cpp)
    const float r = saturate(roughness), nv = saturate(n_dot_v);
    const float a = 0.32f + (-1.74f + 1.0f * r) * r;
    const float b = -0.51f + (1.63f - 1.7f * r) * r;
    const float c = -3.74f + (4.11f - 1.29f * r) * r;
    return std::min(std::exp(a + b * std::sqrt(nv) + c * nv), 1.0f);
}

}  // namespace text3d
