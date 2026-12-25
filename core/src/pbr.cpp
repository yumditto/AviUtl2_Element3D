#include "text3d/pbr.hpp"

#include <algorithm>
#include <cmath>

#include "text3d/surface_shader.hpp"

namespace text3d {

namespace {

constexpr float kPi = 3.14159265358979f;

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

Vec3 lerp(Vec3 a, Vec3 b, float t) { return a + (b - a) * t; }

}  // namespace

float dielectric_f0(float ior) {
    const float i = std::isfinite(ior) ? std::clamp(ior, 1.0f, 4.0f) : 1.5f;
    const float r = (i - 1.0f) / (i + 1.0f);
    return r * r;
}

float dielectric_specular_f0(const PbrMaterial& m) {
    const float s = std::isfinite(m.specular) ? std::max(m.specular, 0.0f) : 1.0f;
    return std::min(dielectric_f0(m.ior) * s, 1.0f);
}

Vec3 specular_f0(const PbrMaterial& m) {
    const float d = dielectric_specular_f0(m);
    return lerp(Vec3{d, d, d}, m.base_color, clamp01(m.metallic));
}

float material_alpha(const PbrMaterial& m) {
    const float o = std::isfinite(m.opacity) ? clamp01(m.opacity) : 1.0f;
    switch (m.alpha_mode) {
        case AlphaMode::Mask: return o >= (std::isfinite(m.alpha_cutoff) ? m.alpha_cutoff : 0.5f) ? 1.0f : 0.0f;
        case AlphaMode::Blend: return o;
        default: return 1.0f;
    }
}

bool is_translucent(const PbrMaterial& m) {
    if (m.transmission > 0.0f && m.see_through > 0.0f && m.metallic < 1.0f) return true;
    return m.alpha_mode == AlphaMode::Blend && (material_alpha(m) < 1.0f || m.alpha_image);
}

Vec3 thin_film_reflectance(float cos_i, float thickness_nm, Vec3 base_f0) {
    const float c = std::clamp(std::isfinite(cos_i) ? cos_i : 1.0f, 0.0f, 1.0f);
    const float n2 = kFilmIor;
    const float sin2_t = (1.0f - c * c) / (n2 * n2);
    const float cos_t = std::sqrt(std::max(1.0f - sin2_t, 0.0f));
    // 空気 → 膜の振幅反射率 (s 偏光と p 偏光)。膜の方が屈折率が高いので負
    const float rs = (c - n2 * cos_t) / (c + n2 * cos_t);
    const float rp = (cos_t - n2 * c) / (cos_t + n2 * c);  // 正面で rs と同じになる符号の取り方
    const float r23 = -kFilmBaseAmplitude;  // 膜 → 下の面 (下の方が屈折率が高い想定で負)
    const float d = std::isfinite(thickness_nm) ? std::max(thickness_nm, 0.0f) : 0.0f;
    const float lambda[3] = {650.0f, 532.0f, 450.0f};
    float out[3];
    for (int k = 0; k < 3; ++k) {
        const float phase = 4.0f * 3.14159265358979f * n2 * d * cos_t / lambda[k];
        const float cp = std::cos(phase);
        auto airy = [&](float r12) {
            const float num = r12 * r12 + r23 * r23 + 2.0f * r12 * r23 * cp;
            const float den = 1.0f + r12 * r12 * r23 * r23 + 2.0f * r12 * r23 * cp;
            return num / std::max(den, 1e-6f);
        };
        out[k] = 0.5f * (airy(rs) + airy(rp));
    }
    const float mean = (out[0] + out[1] + out[2]) / 3.0f;
    const float target = (base_f0.x + base_f0.y + base_f0.z) / 3.0f;
    const float k = mean > 1e-6f ? target / mean : 0.0f;
    // 3 波長だけの色は実物よりくすむので、彩度を kFilmSaturation 倍に強める (平均の明るさはそのまま)
    const Vec3 gray{target, target, target};
    const Vec3 col = gray + (Vec3{out[0] * k, out[1] * k, out[2] * k} - gray) * kFilmSaturation;
    return {std::clamp(col.x, 0.0f, 1.0f), std::clamp(col.y, 0.0f, 1.0f), std::clamp(col.z, 0.0f, 1.0f)};
}

Vec3 iridescent_f0(const PbrMaterial& m, float n_dot_v) {
    const Vec3 f0 = specular_f0(m);
    const float a = std::isfinite(m.iridescence) ? clamp01(m.iridescence) : 0.0f;
    if (a <= 0.0f) return f0;
    return lerp(f0, thin_film_reflectance(n_dot_v, m.film_thickness, f0), a);
}

Vec3 diffuse_color(const PbrMaterial& m) {
    return m.base_color * ((1.0f - clamp01(m.metallic)) * (1.0f - clamp01(m.transmission)));
}

TransmissionTerms transmission_terms(const PbrMaterial& m, Vec3 n, Vec3 v, float scene_alpha) {
    TransmissionTerms out;
    const float trans = clamp01(m.transmission) * (1.0f - clamp01(m.metallic));
    if (trans <= 0.0f) return out;
    const float ior = std::isfinite(m.ior) ? std::clamp(m.ior, 1.0f, 4.0f) : 1.5f;
    const float f0 = dielectric_specular_f0(m);
    const float n_dot_v = std::clamp(dot(n, v), 0.0f, 1.0f);
    const float fresnel = f0 + (1.0f - f0) * std::pow(1.0f - n_dot_v, 5.0f);
    const Vec3 t = refract_into(v, n, 1.0f / ior);
    const float refraction = std::isfinite(m.refraction) ? clamp01(m.refraction) : 1.0f;
    const float bend = length(t + v) * refraction;
    const float b = clamp01((bend - kCrystalBendStart) / (kCrystalBendFull - kCrystalBendStart));
    const float see = clamp01(m.see_through) * (1.0f - b * b * (3.0f - 2.0f * b));
    const float pass = trans * (1.0f - fresnel);
    // シーンの物が写る割合 (cov) の分は、曲げた先の絵を見せる。残りは後ろの映像 (αを下げる) と環境
    const float cov = clamp01(scene_alpha);
    const float see_scene = see + (clamp01(m.see_through) - see) * volume_blend(m);
    out.env_weight = pass * (1.0f - see * (1.0f - cov) - see_scene * cov);
    out.coverage = 1.0f - pass * see * (1.0f - cov);
    out.scene_color = Vec3{1.0f, 1.0f, 1.0f} * (pass * see_scene);
    out.env_color = m.base_color * out.env_weight;
    if (std::isfinite(m.thickness) && m.thickness > 0.0f) {
        const Vec3 a = volume_absorption(m, n, v);
        const float through = std::min({a.x, a.y, a.z});  // 後ろの映像を透かす割合 (どの色も同じだけ)
        const float w = out.env_weight, s = pass * see * (1.0f - cov);
        out.scene_color = a * (pass * see_scene);
        const Vec3 k{a.x * w + (a.x - through) * s, a.y * w + (a.y - through) * s, a.z * w + (a.z - through) * s};
        out.env_color = {m.base_color.x * k.x, m.base_color.y * k.y, m.base_color.z * k.z};
        out.coverage = 1.0f - s * through;
    }
    return out;
}

float surface_coverage(const PbrMaterial& m, Vec3 n, Vec3 v) {
    float coverage = transmission_terms(m, n, v).coverage;
    if (m.shader == ShaderType::Fresnel) coverage += (1.0f - coverage) * fresnel_rim(m, dot(n, v));
    if (m.shader == ShaderType::Glitter) coverage += (1.0f - coverage) * glitter_coverage(m.shader_params[kGlitterDensity]);
    return coverage * material_alpha(m);
}

Vec3 refracted_direction(const PbrMaterial& m, Vec3 n, Vec3 v, float channel_ior) {
    const float strength = std::isfinite(m.refraction) ? clamp01(m.refraction) : 1.0f;
    // 曲がりを kRefractionBoost 倍に強調する (面ごとに違う所の景色が映り、角がきらめいて見える)
    const Vec3 t0 = refract_into(v, n, 1.0f / std::max(channel_ior, 1.0f));
    return normalize(-v + (t0 + v) * (kRefractionBoost * strength));
}

float volume_blend(const PbrMaterial& m) {
    return std::isfinite(m.thickness) ? clamp01(m.thickness / kVolumeFull) : 0.0f;
}

Vec3 volume_absorption(const PbrMaterial& m, Vec3 n, Vec3 v) {
    if (!std::isfinite(m.thickness) || m.thickness <= 0.0f) return {1.0f, 1.0f, 1.0f};
    const float eta = 1.0f / (std::isfinite(m.ior) ? std::clamp(m.ior, 1.0f, 4.0f) : 1.5f);
    const float n_dot_v = std::clamp(dot(n, v), 0.0f, 1.0f);
    const float cos_t = std::sqrt(std::max(1.0f - eta * eta * (1.0f - n_dot_v * n_dot_v), 0.0f));
    const float t = m.thickness / (kAbsorptionDistance * std::max(cos_t, 0.1f));
    return {std::pow(clamp01(m.base_color.x), t), std::pow(clamp01(m.base_color.y), t), std::pow(clamp01(m.base_color.z), t)};
}

Vec3 refract_into(Vec3 v, Vec3 n, float eta) {
    // 入射の向き i = -v。GLSL/HLSL の refract(i, n, eta) と同じ式
    const float cos_i = dot(n, v);
    const float k = 1.0f - eta * eta * (1.0f - cos_i * cos_i);
    if (k < 0.0f) return -v;
    return normalize(v * -eta + n * (eta * cos_i - std::sqrt(k)));
}

float edge_emission(const PbrMaterial& m, float n_dot_v) {
    const float edge = std::isfinite(m.emission_edge) ? clamp01(m.emission_edge) : 0.0f;
    return 1.0f + edge * (std::pow(1.0f - clamp01(n_dot_v), kEdgePower) - 1.0f);
}

namespace {
// 透き通った宝石。厚みがあるので、中を長く通った光ほど color に濃く染まる (100 px ごとに 1 回掛かる)
PbrMaterial gem(Vec3 color, float ior, float dispersion, float roughness = 0.01f) {
    PbrMaterial m{color, 0.0f, roughness, {}, 1.0f, ior, dispersion, 0.7f};
    m.thickness = 60.0f;
    return m;
}
}  // namespace

PbrMaterial preset_material(MaterialPreset preset) {
    // 金属の F0 (リニア) は Hoffman "Physics and Math of Shading" (SIGGRAPH 2015) などの表に近い値
    switch (preset) {
        case MaterialPreset::Gold:
            return {{1.000f, 0.766f, 0.336f}, 1.0f, 0.18f};
        case MaterialPreset::Silver:
            return {{0.972f, 0.960f, 0.915f}, 1.0f, 0.15f};
        case MaterialPreset::Copper:
            return {{0.955f, 0.638f, 0.538f}, 1.0f, 0.22f};
        case MaterialPreset::Chrome:
            return {{0.550f, 0.556f, 0.554f}, 1.0f, 0.05f};
        case MaterialPreset::RedMetal:
            return {{0.900f, 0.060f, 0.045f}, 1.0f, 0.20f};
        case MaterialPreset::BlueMetal:
            return {{0.080f, 0.300f, 0.950f}, 1.0f, 0.20f};
        case MaterialPreset::GreenMetal:
            return {{0.120f, 0.800f, 0.180f}, 1.0f, 0.20f};
        case MaterialPreset::PinkGold:
            return {{0.980f, 0.600f, 0.560f}, 1.0f, 0.18f};
        case MaterialPreset::WhitePlastic:
            return {{0.800f, 0.800f, 0.800f}, 0.0f, 0.30f};
        case MaterialPreset::BlackPlastic:
            return {{0.020f, 0.020f, 0.020f}, 0.0f, 0.25f};
        case MaterialPreset::Crystal:
            return {{0.960f, 0.980f, 1.000f}, 0.0f, 0.03f, {}, 1.0f, 1.55f, 0.02f, 0.85f};
        case MaterialPreset::Diamond:
            return {{1.000f, 1.000f, 1.000f}, 0.0f, 0.01f, {}, 1.0f, 2.42f, 0.05f, 0.7f};
        case MaterialPreset::ColorMetal:
            return {{1.000f, 1.000f, 1.000f}, 1.0f, 0.20f};
        case MaterialPreset::Aluminum:
            return {{0.913f, 0.922f, 0.924f}, 1.0f, 0.38f};
        case MaterialPreset::Glass: {
            // 板ガラスの、わずかに緑がかった色。厚みで後ろの物を曲げて見せる
            PbrMaterial m{{0.900f, 0.975f, 0.950f}, 0.0f, 0.02f, {}, 1.0f, 1.5f, 0.0f, 0.95f};
            m.thickness = 40.0f;
            return m;
        }
        case MaterialPreset::Plastic:
            return {{0.700f, 0.030f, 0.035f}, 0.0f, 0.28f};
        case MaterialPreset::Rubber: {
            PbrMaterial m{{0.022f, 0.022f, 0.024f}, 0.0f, 0.80f};
            m.specular = 0.6f;
            return m;
        }
        case MaterialPreset::Ceramic: {
            // うわぐすりの、くっきりした映り込み
            PbrMaterial m{{0.830f, 0.815f, 0.770f}, 0.0f, 0.06f};
            m.ior = 1.6f;
            return m;
        }
        case MaterialPreset::Wood:
        case MaterialPreset::Concrete:
            // 色と粗さは画像の値 (画像に掛けるので白・1)
            return {{1.000f, 1.000f, 1.000f}, 0.0f, 1.0f};
        case MaterialPreset::Emissive: {
            PbrMaterial m{{0.010f, 0.010f, 0.010f}, 0.0f, 0.40f};
            m.emission = {0.04f, 0.90f, 4.00f};
            return m;
        }
        case MaterialPreset::Hologram: {
            // 走査線 (不透明度の画像) は scene3d の apply_preset_values が入れる
            PbrMaterial m{{0.010f, 0.030f, 0.040f}, 0.0f, 0.30f};
            m.specular = 0.4f;
            m.emission = {0.20f, 2.80f, 4.00f};
            m.emission_edge = 0.88f;
            m.opacity = 0.65f;
            m.alpha_mode = AlphaMode::Blend;
            return m;
        }
        case MaterialPreset::Ruby:
            return gem({0.930f, 0.020f, 0.070f}, 1.77f, 0.018f);
        case MaterialPreset::Garnet:
            return gem({0.500f, 0.035f, 0.045f}, 1.77f, 0.024f);
        case MaterialPreset::PinkSapphire:
            return gem({1.000f, 0.170f, 0.510f}, 1.77f, 0.018f);
        case MaterialPreset::RoseQuartz:
            return gem({1.000f, 0.660f, 0.710f}, 1.55f, 0.013f, 0.15f);
        case MaterialPreset::Topaz:
            return gem({1.000f, 0.400f, 0.090f}, 1.62f, 0.014f);
        case MaterialPreset::Citrine:
            return gem({1.000f, 0.710f, 0.080f}, 1.55f, 0.013f);
        case MaterialPreset::Peridot:
            return gem({0.520f, 0.870f, 0.070f}, 1.67f, 0.020f);
        case MaterialPreset::Emerald:
            return gem({0.030f, 0.640f, 0.200f}, 1.58f, 0.014f);
        case MaterialPreset::Paraiba:
            return gem({0.040f, 0.870f, 0.800f}, 1.63f, 0.017f);
        case MaterialPreset::Aquamarine:
            return gem({0.450f, 0.870f, 1.000f}, 1.58f, 0.014f);
        case MaterialPreset::Sapphire:
            return gem({0.025f, 0.120f, 0.860f}, 1.77f, 0.018f);
        case MaterialPreset::Tanzanite:
            return gem({0.330f, 0.160f, 0.880f}, 1.70f, 0.030f);
        case MaterialPreset::Amethyst:
            return gem({0.500f, 0.120f, 0.780f}, 1.55f, 0.013f);
        case MaterialPreset::SmokyQuartz:
            return gem({0.450f, 0.290f, 0.170f}, 1.55f, 0.013f);
        case MaterialPreset::Count:
            break;
    }
    return {};
}

int face_material_slot(FaceGroup group) {
    switch (group) {
        case FaceGroup::Front:
            return 0;
        case FaceGroup::FrontBevel:
        case FaceGroup::BackBevel:
            return 1;
        case FaceGroup::Side:
            return 2;
        case FaceGroup::Back:
            return 3;
    }
    return 0;
}

const PbrMaterial& face_material(const FaceMaterials& m, FaceId face) {
    switch (face_material_slot(face.group)) {
        case 1:
            return m.bevel;
        case 2:
            return m.side;
        case 3:
            return m.back;
        default:
            return m.front;
    }
}

float ggx_distribution(float n_dot_h, float roughness) {
    const float a = std::max(roughness * roughness, 0.002f);
    const float a2 = a * a;
    const float d = n_dot_h * n_dot_h * (a2 - 1.0f) + 1.0f;
    return a2 / (kPi * d * d);
}

Vec3 env_brdf_approx(Vec3 f0, float roughness, float n_dot_v) {
    // r = roughness * c0 + c1。c0 = (-1, -0.0275, -0.572, 0.022), c1 = (1, 0.0425, 1.04, -0.04)
    const float r0 = roughness * -1.0f + 1.0f;
    const float r1 = roughness * -0.0275f + 0.0425f;
    const float r2 = roughness * -0.572f + 1.04f;
    const float r3 = roughness * 0.022f - 0.04f;
    const float a004 = std::min(r0 * r0, std::exp2(-9.28f * n_dot_v)) * r0 + r1;
    const float scale = a004 * -1.04f + r2;
    const float bias = a004 * 1.04f + r3;
    return f0 * scale + Vec3{bias, bias, bias};
}

Vec3 tonemap_aces(Vec3 c) {
    auto f = [](float x) {
        x = std::max(x, 0.0f);
        return clamp01((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f));
    };
    return {f(c.x), f(c.y), f(c.z)};
}

float srgb_to_linear(float c) {
    c = clamp01(c);
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float linear_to_srgb(float c) {
    c = clamp01(c);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

Vec3 srgb_to_linear(Vec3 c) { return {srgb_to_linear(c.x), srgb_to_linear(c.y), srgb_to_linear(c.z)}; }

FaceMaterials uniform_face_materials(const PbrMaterial& m) { return {m, m, m, m}; }

PbrMaterial tinted(const PbrMaterial& m, Vec3 tint) {
    PbrMaterial out = m;
    out.base_color = {m.base_color.x * tint.x, m.base_color.y * tint.y, m.base_color.z * tint.z};
    return out;
}

const PbrMaterial& mesh_material(const MeshMaterials& m, FaceId face) {
    if (face.layer == 0) return face_material(m.text, face);
    const int i = std::min<int>(face.layer, kMaxBorderLayers) - 1;
    return face_material(m.borders[static_cast<size_t>(i)], face);
}

int mesh_material_slot(FaceId face) {
    return std::min<int>(face.layer, kMaxBorderLayers) * 4 + face_material_slot(face.group);
}

}  // namespace text3d
