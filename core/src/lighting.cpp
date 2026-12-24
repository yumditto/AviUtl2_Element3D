#include "text3d/lighting.hpp"

#include <algorithm>
#include <cmath>

#include "text3d/surface_shader.hpp"

namespace text3d {

Vec3 shade_surface(const PbrMaterial& m, Vec3 n_in, Vec3 v_in, const EnvMips& env, const LightingParams& p) {
    Vec3 n = normalize(n_in);
    const Vec3 v = normalize(v_in);
    if (dot(n, v) < 0.0f) n = -n;

    // 光を受けない種類 (M2-26)
    if (m.shader == ShaderType::Flat) {
        return (m.base_color + m.emission * edge_emission(m, std::max(dot(n, v), 1e-4f))) * (p.exposure * material_alpha(m));
    }
    const bool toon = m.shader == ShaderType::Toon, velvet = m.shader == ShaderType::Velvet;

    const float rough = std::clamp(m.roughness, 0.0f, 1.0f);
    const float n_dot_v = std::max(dot(n, v), 1e-4f);
    const Vec3 r = n * (2.0f * dot(n, v)) - v;
    // 虹色の映り込み (なければ specular_f0)。トゥーンは映り込みの光をそのまま集めて、後で段に分ける
    const Vec3 f0 = toon ? Vec3{1.0f, 1.0f, 1.0f} : iridescent_f0(m, n_dot_v);

    // 環境を読む (回転・傾き・色の調節・明るさ。M2-21)
    const EnvAdjust adjust = sanitized(p.env_adjust);
    const auto environment = [&](Vec3 dir, float roughness) {
        return adjust_environment_color(env.sample(environment_direction(dir, p.env_rotation_deg, adjust), roughness), adjust, env.average) *
               p.env_intensity;
    };
    // 映り込み (split-sum: ぼかした環境 × 反射の強さ)
    const Vec3 env_spec = environment(r, rough) * adjust.reflection;
    const Vec3 brdf = env_brdf_approx(f0, rough, n_dot_v);
    // 多重散乱の補正 (Fdez-Agüera 2019 / Filament): 粗い金属が暗くなりすぎないよう、失われる分を F0 で足し戻す
    const float e = std::max(env_brdf_approx({1, 1, 1}, rough, n_dot_v).x, 1e-3f);
    const Vec3 comp = Vec3{1, 1, 1} + f0 * (1.0f / e - 1.0f);
    Vec3 color{env_spec.x * brdf.x * comp.x, env_spec.y * brdf.y * comp.y, env_spec.z * brdf.z * comp.z};
    // AO (テクスチャ。M1-5): 周りから来る光だけを減らす。ライトの光は影で決まる
    const float occlusion = std::clamp(m.occlusion, 0.0f, 1.0f);
    color = color * (velvet ? 0.0f : occlusion);  // ベルベットの面は映り込まない

    // GGX ハイライト (遮蔽項は 1/4 で近似)。l: 表面から光へ向かう向き (長さ 1)
    const auto highlight = [&](Vec3 l, Vec3 radiance) {
        const float n_dot_l = std::max(dot(n, l), 0.0f);
        if (n_dot_l <= 0.0f) return;
        const Vec3 h = normalize(l + v);
        const float n_dot_h = std::max(dot(n, h), 0.0f);
        const float v_dot_h = std::max(dot(v, h), 0.0f);
        const float fw = std::pow(1.0f - v_dot_h, 5.0f);
        const Vec3 f = f0 + (Vec3{1, 1, 1} - f0) * fw;
        const float d = std::min(ggx_distribution(n_dot_h, rough), 1000.0f) * 0.25f * n_dot_l;
        color = color + Vec3{f.x * radiance.x, f.y * radiance.y, f.z * radiance.z} * d;
    };
    // 面に当たる光 (拡散)。ベルベットは毛足に当たる光も
    Vec3 direct{0.0f, 0.0f, 0.0f}, fuzz{0.0f, 0.0f, 0.0f};
    const auto diffuse = [&](Vec3 l, Vec3 radiance) {
        const float n_dot_l = std::max(dot(n, l), 0.0f);
        direct = direct + radiance * n_dot_l;
        if (velvet) fuzz = fuzz + radiance * velvet_lobe(n_dot_l, n_dot_v, dot(n, normalize(l + v)), m.shader_params[kVelvetRoughness]);
    };
    // キーライト
    const Vec3 key = normalize(p.key_dir), white{1.0f, 1.0f, 1.0f};
    if (p.key_light > 0.0f && !velvet) highlight(key, white * p.key_light);
    diffuse(key, white * p.key_light);
    // ほかのライト (3Dシーン)
    for (const DirectLight& dl : p.lights) {
        if (!velvet) highlight(normalize(dl.specular_dir), dl.radiance * dl.specular_scale);
        diffuse(normalize(dl.diffuse_dir), dl.radiance);
    }

    // 拡散 (非金属のみ)。周囲の光は一番ぼかしたレベルで近似する
    Vec3 diff = diffuse_color(m);
    if (toon) {
        const Vec3 around = (environment(n, 1.0f) * adjust.diffuse + p.ambient) * occlusion;
        color = toon_color(m, around + direct, color);
        diff = {0.0f, 0.0f, 0.0f};
    } else if (velvet) {
        // 毛足の光: 周りの光は拡散と同じものを使う (向きを分けない)。返した分だけ下地へ届く光を減らす
        const float strength = std::max(m.shader_params[kVelvetStrength], 0.0f);
        const float albedo = velvet_albedo(n_dot_v, m.shader_params[kVelvetRoughness]);
        const Vec3 around = (environment(n, 1.0f) * adjust.diffuse + p.ambient) * (occlusion * albedo);
        const Vec3 light = (around + fuzz) * strength;
        const Vec3 c = m.shader_color;
        color = {c.x * light.x, c.y * light.y, c.z * light.z};
        diff = diff * (1.0f - std::min(std::max({c.x, c.y, c.z, 0.0f}) * strength * albedo, 1.0f));
    }
    if (diff.x > 0.0f || diff.y > 0.0f || diff.z > 0.0f) {
        const Vec3 ambient = environment(n, 1.0f) * adjust.diffuse;
        const Vec3 light = (ambient + p.ambient) * occlusion + direct;
        color = color + Vec3{diff.x * light.x, diff.y * light.y, diff.z * light.z};
    }
    // クリスタル: 中へ屈折した向きの環境 (奥に見える景色) を、反射しなかった分だけ通す。
    // 赤・緑・青で屈折率をずらして虹色ににじませる (分散)。中での吸収は厚みから (M1-6)、裏面での屈折は省く
    const float trans = std::clamp(m.transmission, 0.0f, 1.0f) * (1.0f - std::clamp(m.metallic, 0.0f, 1.0f));
    if (trans > 0.0f) {
        const float ior = std::isfinite(m.ior) ? std::clamp(m.ior, 1.0f, 4.0f) : 1.5f;
        const float disp = std::isfinite(m.dispersion) ? std::clamp(m.dispersion, 0.0f, 0.5f) : 0.0f;
        // 透けて見える分は環境を足さず、出力のαを下げて後ろの映像を見せる (transmission_terms)
        const Vec3 w = transmission_terms(m, n, v).env_color;
        auto through = [&](float channel_ior) {
            return environment(refracted_direction(m, n, v, channel_ior), rough);
        };
        Vec3 seen;
        if (disp > 0.0f) {
            seen = {through(ior - disp).x, through(ior).y, through(ior + disp).z};
        } else {
            seen = through(ior);
        }
        color = color + Vec3{seen.x * w.x, seen.y * w.y, seen.z * w.z};
    }
    if (m.shader == ShaderType::Fresnel) {
        const float rim = fresnel_rim(m, n_dot_v);
        color = color * (1.0f - rim) + m.shader_color * rim;
    }
    // 発光 (光を受けなくても見える明るさ)
    color = color + m.emission * edge_emission(m, n_dot_v);
    // 透明の扱い (半透明は乗算済みαなので色にも掛ける。αは surface_coverage)
    return color * (p.exposure * material_alpha(m));
}

}  // namespace text3d
