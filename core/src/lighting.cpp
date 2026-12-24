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
    const bool halftone = m.shader == ShaderType::Halftone, toon = m.shader == ShaderType::Toon || halftone;
    const bool velvet = m.shader == ShaderType::Velvet, scatter = m.shader == ShaderType::Subsurface;
    const bool hairline = m.shader == ShaderType::Hairline;
    const bool coat = m.shader == ShaderType::Clearcoat, glitter = m.shader == ShaderType::Glitter;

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
    // ヘアライン: 筋の向きと、伸びる向きの粗さ (M2-27)
    const float a_along = std::max(rough * rough, 0.002f);
    const float a_across = hairline ? hairline_alpha(a_along, m.shader_params[kHairAnisotropy]) : a_along;
    const HairlineFrame frame = hairline ? hairline_frame(n, {}, m.shader_params[kHairAngle], HairlineShape::Straight) : HairlineFrame{};
    // 映り込み (split-sum: ぼかした環境 × 反射の強さ)
    Vec3 env_spec = environment(r, rough) * adjust.reflection;
    if (hairline) {
        // 伸びる向きへ法線を振って読んだものをならす
        Vec3 sum{0.0f, 0.0f, 0.0f};
        float weight = 1e-4f;
        for (int k = 0; k < kHairlineTaps; ++k) {
            const Vec3 h = normalize(n + frame.across * hairline_tap(k, a_across));
            const Vec3 d = h * (2.0f * dot(h, v)) - v;
            const float w = std::max(dot(n, d), 0.0f);
            sum = sum + environment(d, hairline_tap_roughness(a_along, a_across)) * w;
            weight += w;
        }
        env_spec = sum * (adjust.reflection / weight);
    }
    const float brdf_rough = hairline ? std::pow(a_along * a_across, 0.25f) : rough;
    const Vec3 brdf = env_brdf_approx(f0, brdf_rough, n_dot_v);
    // 多重散乱の補正 (Fdez-Agüera 2019 / Filament): 粗い金属が暗くなりすぎないよう、失われる分を F0 で足し戻す
    const float e = std::max(env_brdf_approx({1, 1, 1}, brdf_rough, n_dot_v).x, 1e-3f);
    const Vec3 comp = Vec3{1, 1, 1} + f0 * (1.0f / e - 1.0f);
    Vec3 color{env_spec.x * brdf.x * comp.x, env_spec.y * brdf.y * comp.y, env_spec.z * brdf.z * comp.z};
    // AO (テクスチャ。M1-5): 周りから来る光だけを減らす。ライトの光は影で決まる
    const float occlusion = std::clamp(m.occlusion, 0.0f, 1.0f);
    color = color * (velvet ? 0.0f : occlusion);  // ベルベットの面は映り込まない

    // 上に重ねる層 (M2-27): クリアコートの膜・ラメの粒。映り込みとハイライトを別に求めて、最後に重ねる
    const bool layered = coat || glitter;
    const float layer_rough = coat ? std::clamp(m.shader_params[kCoatRoughness], 0.0f, 1.0f) : kGlitterFarRoughness;
    const Vec3 layer_f0 = coat ? Vec3{kCoatF0, kCoatF0, kCoatF0} : m.shader_color * m.shader_params[kGlitterStrength];
    Vec3 layer{0.0f, 0.0f, 0.0f};
    if (layered) {
        const Vec3 light = environment(r, layer_rough) * (adjust.reflection * occlusion);
        const Vec3 b = env_brdf_approx(layer_f0, layer_rough, n_dot_v);
        layer = {light.x * b.x, light.y * b.y, light.z * b.z};
    }

    // GGX ハイライト (遮蔽項は 1/4 で近似)。l: 表面から光へ向かう向き (長さ 1)、scale: 光る面の補正
    const auto highlight = [&](Vec3 l, Vec3 radiance, float scale) {
        const float n_dot_l = std::max(dot(n, l), 0.0f);
        if (n_dot_l <= 0.0f) return;
        const Vec3 h = normalize(l + v);
        const float n_dot_h = std::max(dot(n, h), 0.0f);
        const float v_dot_h = std::max(dot(v, h), 0.0f);
        const float fw = std::pow(1.0f - v_dot_h, 5.0f);
        const Vec3 f = f0 + (Vec3{1, 1, 1} - f0) * fw;
        float d = std::min(ggx_distribution(n_dot_h, rough), 1000.0f) * scale;
        if (hairline) {
            // 伸びる向きの分は、伸びた幅で補正する (筋の向きの分は sqrt(scale))
            d = std::min(anisotropic_ggx(dot(frame.along, h), dot(frame.across, h), n_dot_h, a_along, a_across), 1000.0f) *
                std::sqrt(scale * area_highlight_scale(scale, rough, a_across));
        }
        color = color + Vec3{f.x * radiance.x, f.y * radiance.y, f.z * radiance.z} * (d * 0.25f * n_dot_l);
        if (layered) {
            const Vec3 lf = layer_f0 + (Vec3{1, 1, 1} - layer_f0) * fw;
            const float a = std::max(layer_rough * layer_rough, 0.002f);
            const float ld = std::min(ggx_distribution(n_dot_h, layer_rough), 1000.0f) * area_highlight_scale(scale, rough, a);
            layer = layer + Vec3{lf.x * radiance.x, lf.y * radiance.y, lf.z * radiance.z} * (ld * 0.25f * n_dot_l);
        }
    };
    // 面に当たる光 (拡散)。ベルベットは毛足に当たる光も
    Vec3 direct{0.0f, 0.0f, 0.0f}, fuzz{0.0f, 0.0f, 0.0f};
    const auto diffuse = [&](Vec3 l, Vec3 radiance) {
        const float n_dot_l = std::max(dot(n, l), 0.0f);
        if (scatter) {  // サブサーフェス: 影の側へにじんだ光と、裏からの光も (影は GPU で掛ける)
            const Vec3 k = subsurface_light(m, dot(n, l), -dot(v, normalize(l + n * kThroughBend)), 1.0f);
            direct = direct + Vec3{radiance.x * k.x, radiance.y * k.y, radiance.z * k.z};
            return;
        }
        direct = direct + radiance * n_dot_l;
        if (velvet) fuzz = fuzz + radiance * velvet_lobe(n_dot_l, n_dot_v, dot(n, normalize(l + v)), m.shader_params[kVelvetRoughness]);
    };
    // キーライト
    const Vec3 key = normalize(p.key_dir), white{1.0f, 1.0f, 1.0f};
    if (p.key_light > 0.0f && !velvet) highlight(key, white * p.key_light, 1.0f);
    diffuse(key, white * p.key_light);
    // ほかのライト (3Dシーン)
    for (const DirectLight& dl : p.lights) {
        if (!velvet) highlight(normalize(dl.specular_dir), dl.radiance, dl.specular_scale);
        diffuse(normalize(dl.diffuse_dir), dl.radiance);
    }

    // 拡散 (非金属のみ)。周囲の光は一番ぼかしたレベルで近似する
    Vec3 diff = diffuse_color(m);
    if (toon) {
        const Vec3 around = (environment(n, 1.0f) * adjust.diffuse + p.ambient) * occlusion;
        // 網点は画面の位置で決まるので、ここでは模様の真ん中の高さで塗る
        color = halftone ? halftone_color(m, around + direct, color, 0.5f, 1.0f) : toon_color(m, around + direct, color);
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
        Vec3 ambient = environment(n, 1.0f) * adjust.diffuse;
        if (scatter) {  // 裏からの環境の光 (面の向きの半分だけ見込む)
            const Vec3 behind = environment(-n, 1.0f) * (adjust.diffuse * 0.5f * m.shader_params[kScatterThrough]);
            ambient = ambient + Vec3{behind.x * m.shader_color.x, behind.y * m.shader_color.y, behind.z * m.shader_color.z};
        }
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
    if (coat) {
        const Vec3 tint = coat_tint(m, n_dot_v) * (1.0f - coat_reflectance(m, n_dot_v));
        color = Vec3{color.x * tint.x, color.y * tint.y, color.z * tint.z} + layer * std::clamp(m.shader_params[kCoatStrength], 0.0f, 1.0f);
    }
    if (glitter) {
        const float cover = glitter_coverage(m.shader_params[kGlitterDensity]);
        color = color * (1.0f - cover) + layer * cover;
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
