#include "text3d/surface_shader.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

namespace {

constexpr float kPi = 3.14159265358979f;

float saturate(float x) { return std::isfinite(x) ? std::clamp(x, 0.0f, 1.0f) : 0.0f; }
float luminance(Vec3 c) { return c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f; }
Vec3 mul(Vec3 a, Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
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

ShaderUses shader_uses(ShaderType type) {
    ShaderUses u;
    switch (type) {
        case ShaderType::Standard:
        case ShaderType::Clearcoat:
        case ShaderType::Hairline:
        case ShaderType::Glitter:
        case ShaderType::Fresnel: break;
        case ShaderType::Velvet: u = {false, false, false, false, false, true}; break;
        case ShaderType::Subsurface: u.metallic = u.transmission = false; break;
        case ShaderType::Toon:
        case ShaderType::Halftone: u.specular = u.transmission = u.iridescence = false; break;
        case ShaderType::Flat: u = {false, false, false, false, false, false}; break;
    }
    return u;
}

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


float coat_reflectance(const PbrMaterial& m, float n_dot_v) {
    return saturate(param(m, kCoatStrength)) * (kCoatF0 + (1.0f - kCoatF0) * std::pow(1.0f - saturate(n_dot_v), 5.0f));
}

Vec3 coat_tint(const PbrMaterial& m, float n_dot_v) {
    const float nv = saturate(n_dot_v);
    const float cos_t = std::sqrt(1.0f - (1.0f - nv * nv) / (1.5f * 1.5f));  // 膜の中を進む向き
    const float k = saturate(param(m, kCoatStrength)) / cos_t;
    const auto channel = [&](float c) { return std::pow(std::max(saturate(c), 1e-4f), k); };
    return {channel(m.shader_color.x), channel(m.shader_color.y), channel(m.shader_color.z)};
}

HairlineFrame hairline_frame(Vec3 n_in, Vec3 p, float angle, HairlineShape shape) {
    if (shape == HairlineShape::CircleY) {  // 縦の軸と奥行きの軸を入れ替えて、同じ式を使う
        const auto swap = [](Vec3 a) { return Vec3{a.x, a.z, a.y}; };
        const Vec3 along = swap(hairline_frame(swap(n_in), swap(p), 0.0f, HairlineShape::CircleZ).along);
        return {along, cross(normalize(n_in), along)};
    }
    const bool circular = shape == HairlineShape::CircleZ;
    const Vec3 n = normalize(n_in);
    const float c = std::cos(angle), s = std::sin(angle);
    if (std::fabs(n.z) < kHairlineSide) {
        const Vec3 around = normalize(Vec3{-n.y, n.x, 0.0f});  // 輪郭に沿う向き
        const Vec3 axis = circular ? around : around * c + Vec3{0.0f, 0.0f, s};
        const Vec3 along = normalize(axis - n * dot(axis, n));
        return {along, cross(n, along)};
    }
    // 筋の間を分ける向き (直線 = 筋に直角な向き、円 = 中心から離れる向き)。筋はこの向きと法線の両方に直角
    const float r = std::hypot(p.x, p.y);
    const Vec3 apart = circular && r > 1e-4f ? Vec3{p.x / r, p.y / r, 0.0f} : Vec3{-s, c, 0.0f};
    const Vec3 along = normalize(cross(apart, n)) * (n.z < 0.0f ? -1.0f : 1.0f);
    return {along, cross(n, along)};
}

float hairline_alpha(float alpha, float anisotropy) {
    const float s = saturate(anisotropy);
    return alpha + (1.0f - alpha) * s * s;
}

float anisotropic_ggx(float h_along, float h_across, float n_dot_h, float a_along, float a_across) {
    const float x = h_along / a_along, y = h_across / a_across;
    const float d = x * x + y * y + n_dot_h * n_dot_h;
    return 1.0f / (kPi * a_along * a_across * d * d);
}

float hairline_tap(int k, float a_across) {
    const float u = (2.0f * static_cast<float>(k) + 1.0f) / static_cast<float>(kHairlineTaps) - 1.0f;
    return a_across * u / std::sqrt(1.0f - u * u);
}

float hairline_tap_roughness(float alpha, float a_across) {
    const float step = 1.5f * (a_across - alpha) / static_cast<float>(kHairlineTaps);
    return std::sqrt(std::sqrt(alpha * alpha + step * step));
}

float area_highlight_scale(float specular_scale, float rough, float alpha) {
    const float a = std::max(rough * rough, 0.002f);
    const float size = a / std::sqrt(std::clamp(specular_scale, 1e-8f, 1.0f)) - a;  // 光る面の見かけの大きさ
    const float k = alpha / std::min(alpha + size, 1.0f);
    return std::min(k * k, 1.0f);
}

float glitter_coverage(float density) {
    // 1 つの層のマスごとに確率 density で半径 0.25〜0.45 の円。2 層重ねる
    const float empty = 1.0f - 0.395f * saturate(density);
    return 0.6f * (1.0f - empty * empty);
}

Vec3 subsurface_light(const PbrMaterial& m, float n_dot_l, float v_dot_through, float shadow) {
    const float strength = saturate(param(m, kScatterStrength)), spread = saturate(param(m, kScatterSpread));
    const float lit = std::max(n_dot_l, 0.0f);
    const float through = param(m, kScatterThrough) * std::pow(saturate(v_dot_through), 3.0f);
    // 影は、光の横の面 (N・L が 0 に近い所) では弱める。影の側へにじんだ光とつながるように
    const float reach = 1.0f + (shadow - 1.0f) * saturate(n_dot_l * 4.0f);
    const auto channel = [&](float color) {
        const float w = spread * saturate(color);
        const float wrapped = std::max(n_dot_l + w, 0.0f) / ((1.0f + w) * (1.0f + w));  // 全体の明るさは変えない
        return (lit + (wrapped - lit) * strength + through * std::max(color, 0.0f)) * reach;
    };
    return {channel(m.shader_color.x), channel(m.shader_color.y), channel(m.shader_color.z)};
}

float halftone_pattern(float u, float v) {
    return 0.5f + 0.25f * (std::cos(2.0f * kPi * u) + std::cos(2.0f * kPi * v));
}

float halftone_ink(float pattern, float darkness, float width) {
    const float w = std::clamp(width, 1e-4f, 1.0f) * 0.5f;
    // 模様の高さは真ん中 (0.5) に集まるので、暗さと塗る面積が比例に近くなるように直す
    const float d = saturate(darkness) - 0.5f;
    const float level = 0.5f + d * (0.62f + 1.52f * d * d);  // 0・0.5・1 はそのまま
    const float edge = -w + level * (1.0f + 2.0f * w);
    return 1.0f - smooth(edge - w, edge + w, 1.0f - pattern);
}

Vec3 halftone_color(const PbrMaterial& m, Vec3 diffuse_light, Vec3 mirror_light, float pattern, float width) {
    const float metal = saturate(m.metallic);
    const Vec3 light = diffuse_light * (1.0f - metal) + mirror_light * metal;
    const float ink = halftone_ink(pattern, 1.0f - luminance(light) / std::max(param(m, kHalftoneBorder), 1e-3f), width);
    const Vec3 paint = m.shader_color * ink + Vec3{1.0f, 1.0f, 1.0f} * (1.0f - ink);
    const Vec3 color = mul(mul(m.base_color, light_tint(light)), paint);
    const float shine = toon_highlight(luminance(mirror_light), 0.05f) * saturate(param(m, kHalftoneHighlight));
    return color * (1.0f - shine) + light_tint(mirror_light) * shine;
}

}  // namespace text3d
