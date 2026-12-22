#include "text3d/lighting.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

namespace {
// クリスタルの屈折の曲がりの強調 (scene.hlsl の REFRACTION_BOOST と同じ)
constexpr float kRefractionBoost = 3.0f;
}  // namespace

Vec3 shade_surface(const PbrMaterial& m, Vec3 n_in, Vec3 v_in, const EnvMips& env, const LightingParams& p) {
    Vec3 n = normalize(n_in);
    const Vec3 v = normalize(v_in);
    if (dot(n, v) < 0.0f) n = -n;

    const float rough = std::clamp(m.roughness, 0.0f, 1.0f);
    const float n_dot_v = std::max(dot(n, v), 1e-4f);
    const Vec3 r = n * (2.0f * dot(n, v)) - v;
    const Vec3 f0 = iridescent_f0(m, n_dot_v);  // 虹色の映り込み (なければ specular_f0)

    // 映り込み (split-sum: ぼかした環境 × 反射の強さ)
    const Vec3 env_spec = env.sample(rotate_environment_direction(r, p.env_rotation_deg), rough) * p.env_intensity;
    const Vec3 brdf = env_brdf_approx(f0, rough, n_dot_v);
    // 多重散乱の補正 (Fdez-Agüera 2019 / Filament): 粗い金属が暗くなりすぎないよう、失われる分を F0 で足し戻す
    const float e = std::max(env_brdf_approx({1, 1, 1}, rough, n_dot_v).x, 1e-3f);
    const Vec3 comp = Vec3{1, 1, 1} + f0 * (1.0f / e - 1.0f);
    Vec3 color{env_spec.x * brdf.x * comp.x, env_spec.y * brdf.y * comp.y, env_spec.z * brdf.z * comp.z};
    // AO (テクスチャ。M1-5): 周りから来る光だけを減らす。ライトの光は影で決まる
    const float occlusion = std::clamp(m.occlusion, 0.0f, 1.0f);
    color = color * occlusion;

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
    // キーライト
    const Vec3 l = normalize(p.key_dir);
    const float n_dot_l = std::max(dot(n, l), 0.0f);
    if (p.key_light > 0.0f) highlight(l, Vec3{1, 1, 1} * p.key_light);
    // ほかのライト (3Dシーン)
    Vec3 direct = Vec3{1, 1, 1} * (n_dot_l * p.key_light);
    for (const DirectLight& dl : p.lights) {
        highlight(normalize(dl.specular_dir), dl.radiance * dl.specular_scale);
        direct = direct + dl.radiance * std::max(dot(n, normalize(dl.diffuse_dir)), 0.0f);
    }

    // 拡散 (非金属のみ)。周囲の光は一番ぼかしたレベルで近似する
    const Vec3 diff = diffuse_color(m);
    if (diff.x > 0.0f || diff.y > 0.0f || diff.z > 0.0f) {
        const Vec3 ambient = env.sample(rotate_environment_direction(n, p.env_rotation_deg), 1.0f) * p.env_intensity;
        const Vec3 light = (ambient + p.ambient) * occlusion + direct;
        color = color + Vec3{diff.x * light.x, diff.y * light.y, diff.z * light.z};
    }
    // クリスタル: 中へ屈折した向きの環境 (奥に見える景色) を、反射しなかった分だけ通す。
    // 赤・緑・青で屈折率をずらして虹色ににじませる (分散)。中での吸収・裏面での屈折は省く
    const float trans = std::clamp(m.transmission, 0.0f, 1.0f) * (1.0f - std::clamp(m.metallic, 0.0f, 1.0f));
    if (trans > 0.0f) {
        const float ior = std::isfinite(m.ior) ? std::clamp(m.ior, 1.0f, 4.0f) : 1.5f;
        const float disp = std::isfinite(m.dispersion) ? std::clamp(m.dispersion, 0.0f, 0.5f) : 0.0f;
        // 透けて見える分は環境を足さず、出力のαを下げて後ろの映像を見せる (transmission_terms)
        const float w = transmission_terms(m, n, v).env_weight;
        // 屈折の強さ (0 = まっすぐ透ける)
        const float bend = kRefractionBoost * (std::isfinite(m.refraction) ? std::clamp(m.refraction, 0.0f, 1.0f) : 1.0f);
        auto through = [&](float channel_ior) {
            // 曲がりを kRefractionBoost 倍に強調する (面ごとに違う所の景色が映り、角がきらめいて見える)
            const Vec3 t0 = refract_into(v, n, 1.0f / std::max(channel_ior, 1.0f));
            const Vec3 t = normalize(-v + (t0 + v) * bend);
            return env.sample(rotate_environment_direction(t, p.env_rotation_deg), rough) * p.env_intensity;
        };
        Vec3 seen;
        if (disp > 0.0f) {
            seen = {through(ior - disp).x, through(ior).y, through(ior + disp).z};
        } else {
            seen = through(ior);
        }
        color = color + Vec3{seen.x * m.base_color.x, seen.y * m.base_color.y, seen.z * m.base_color.z} * w;
    }
    // 発光 (光を受けなくても見える明るさ)
    color = color + m.emission;
    // 透明の扱い (半透明は乗算済みαなので色にも掛ける。αは surface_coverage)
    return color * (p.exposure * material_alpha(m));
}

}  // namespace text3d
