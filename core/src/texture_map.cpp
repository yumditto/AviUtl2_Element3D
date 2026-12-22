#include "text3d/texture_map.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

namespace {

float finite_or(float v, float fallback) { return std::isfinite(v) ? v : fallback; }
float mix1(float x, float s) { return 1.0f + (x - 1.0f) * s; }
const TextureMap& at(const TextureMaps& maps, TextureKind k) { return maps[static_cast<std::size_t>(k)]; }
const Texel& at(const Texels& t, TextureKind k) { return t[static_cast<std::size_t>(k)]; }

}  // namespace

UvMatrix texture_uv_matrix(const TextureTransform& t) {
    const float sx = finite_or(t.scale.x, 1.0f), sy = finite_or(t.scale.y, 1.0f);
    const float ox = finite_or(t.offset.x, 0.0f), oy = finite_or(t.offset.y, 0.0f);
    const float a = degrees_to_radians(finite_or(t.rotation, 0.0f));
    const float c = std::cos(a), s = std::sin(a);
    // 画像を時計回り (v が下向き) に a 回すには、座標を -a 回す
    UvMatrix m;
    m.u0 = c * sx;
    m.u1 = s * sy;
    m.v0 = -s * sx;
    m.v1 = c * sy;
    m.u2 = 0.5f - ox - 0.5f * (m.u0 + m.u1);
    m.v2 = 0.5f - oy - 0.5f * (m.v0 + m.v1);
    return m;
}

Vec2 transform_uv(const UvMatrix& m, Vec2 uv) {
    return {m.u0 * uv.x + m.u1 * uv.y + m.u2, m.v0 * uv.x + m.v1 * uv.y + m.v2};
}

float wrap_coordinate(TextureWrap wrap, float t) {
    if (!std::isfinite(t)) return 0.0f;
    if (wrap == TextureWrap::Clamp) return std::clamp(t, 0.0f, 1.0f);
    const float cell = std::floor(t);
    const float f = t - cell;
    if (wrap == TextureWrap::Mirror && std::fmod(std::fabs(cell), 2.0f) == 1.0f) return 1.0f - f;
    return f;
}

float texture_scalar(const TextureMap& map, const Texel& t) {
    float v = map.channel == 1 ? t.g : map.channel == 2 ? t.b : map.channel == 3 ? t.a : t.r;
    if (map.invert) v = 1.0f - v;
    return mix1(v, map.strength);
}

PbrMaterial apply_texture_maps(const PbrMaterial& m, const TextureMaps& maps, const Texels& texels) {
    PbrMaterial out = m;
    const auto tint = [](Vec3 c, const TextureMap& map, const Texel& t) {
        return Vec3{c.x * mix1(t.r, map.strength), c.y * mix1(t.g, map.strength), c.z * mix1(t.b, map.strength)};
    };
    if (const TextureMap& map = at(maps, TextureKind::BaseColor); map.on) {
        const Texel& t = at(texels, TextureKind::BaseColor);
        out.base_color = tint(out.base_color, map, t);
        out.opacity *= mix1(t.a, map.strength);
    }
    if (const TextureMap& map = at(maps, TextureKind::Metallic); map.on) {
        out.metallic *= texture_scalar(map, at(texels, TextureKind::Metallic));
    }
    if (const TextureMap& map = at(maps, TextureKind::Roughness); map.on) {
        out.roughness *= texture_scalar(map, at(texels, TextureKind::Roughness));
    }
    if (const TextureMap& map = at(maps, TextureKind::MetallicRoughness); map.on) {
        const Texel& t = at(texels, TextureKind::MetallicRoughness);
        out.metallic *= mix1(t.b, map.strength);
        out.roughness *= mix1(t.g, map.strength);
    }
    if (const TextureMap& map = at(maps, TextureKind::Occlusion); map.on) {
        out.occlusion *= std::clamp(texture_scalar(map, at(texels, TextureKind::Occlusion)), 0.0f, 1.0f);
    }
    if (const TextureMap& map = at(maps, TextureKind::Emission); map.on) {
        out.emission = tint(out.emission, map, at(texels, TextureKind::Emission));
    }
    if (const TextureMap& map = at(maps, TextureKind::Opacity); map.on) {
        out.opacity *= texture_scalar(map, at(texels, TextureKind::Opacity));
    }
    return out;
}

Vec3 mapped_normal(Vec3 n, Vec3 px, Vec3 py, Vec2 uvx, Vec2 uvy, const TextureMap& map, const Texel& t) {
    // 面の上で u・v が増える向き (長さは増える速さ)。det は画面の向きと法線の向きの表裏
    const Vec3 a = cross(py, n), b = cross(n, px);
    const float sign = dot(px, a) < 0.0f ? -1.0f : 1.0f;
    const Vec3 tu = (a * uvx.x + b * uvy.x) * sign;
    const Vec3 tv = (a * uvx.y + b * uvy.y) * sign;
    const float len2 = std::max(dot(tu, tu), dot(tv, tv));
    if (!(len2 > 0.0f) || !std::isfinite(len2)) return n;  // 画像の座標が変わらない面 (UV なし)
    const float k = map.strength / std::sqrt(len2);
    const float x = t.r * 2.0f - 1.0f;
    const float y = (t.g * 2.0f - 1.0f) * (map.invert ? 1.0f : -1.0f);  // 緑が上 = v が減る向き
    const float z = std::max(t.b * 2.0f - 1.0f, 0.0f);
    const Vec3 out = tu * (x * k) + tv * (y * k) + n * z;
    const float len = length(out);
    return len > 1e-6f ? out * (1.0f / len) : n;
}

}  // namespace text3d
