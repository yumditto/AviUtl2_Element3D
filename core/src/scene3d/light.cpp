#include "scene3d/light.hpp"

#include <algorithm>
#include <cmath>

#include "scene3d/frame.hpp"
#include "text3d/pbr.hpp"

namespace scene3d {

namespace {

constexpr float kDeg = 180.0f / 3.14159265f;
constexpr float kPi = 3.14159265f;

float smoothstep01(float x) {
    const float t = std::clamp(x, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float finite_or(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

Vec3 mat_dir(const text3d::Mat4& m, Vec3 v) {
    return {m.m[0][0] * v.x + m.m[0][1] * v.y + m.m[0][2] * v.z, m.m[1][0] * v.x + m.m[1][1] * v.y + m.m[1][2] * v.z,
            m.m[2][0] * v.x + m.m[2][1] * v.y + m.m[2][2] * v.z};
}

// 面 (エリア) の上で、平面上の点 q に一番近い点
Vec3 clamp_to_area(const ShadeLight& l, Vec3 q) {
    const float rr = std::max(dot(l.half_right, l.half_right), 1e-6f);
    const float uu = std::max(dot(l.half_up, l.half_up), 1e-6f);
    const Vec3 d = q - l.position;
    float x = dot(d, l.half_right) / rr;  // -1〜1 が面の中
    float y = dot(d, l.half_up) / uu;
    if (l.disc) {
        const float len = std::sqrt(x * x + y * y);
        if (len > 1.0f) {
            x /= len;
            y /= len;
        }
    } else {
        x = std::clamp(x, -1.0f, 1.0f);
        y = std::clamp(y, -1.0f, 1.0f);
    }
    return l.position + l.half_right * x + l.half_up * y;
}

}  // namespace

const char* light_type_label(LightType type) {
    switch (type) {
        case LightType::Directional: return "ディレクショナルライト";
        case LightType::Point: return "ポイントライト";
        case LightType::Spot: return "スポットライト";
        case LightType::Area: return "エリアライト";
        case LightType::Ambient: return "環境光";
    }
    return "ライト";
}

Vec3 light_forward(Vec3 r) {
    return text3d::normalize(text3d::rotation_xyz(r.x, r.y, r.z) * Vec3{0.0f, 0.0f, 1.0f});
}

Vec3 rotation_toward(Vec3 dir) {
    const Vec3 d = text3d::normalize(dir);
    if (text3d::length(d) <= 0.0f) return {};
    // forward = (sin y cos x, -sin x, cos y cos x)
    const float x = std::asin(std::clamp(-d.y, -1.0f, 1.0f)) * kDeg;
    const float y = (std::fabs(d.x) < 1e-7f && std::fabs(d.z) < 1e-7f) ? 0.0f : std::atan2(d.x, d.z) * kDeg;
    return {x, y, 0.0f};
}

bool light_uses_profile(const LightProps& light) {
    return !light.ies.empty() && (light.type == LightType::Point || light.type == LightType::Spot);
}

bool light_has_direction(const LightProps& light) {
    return light.type == LightType::Directional || light.type == LightType::Spot || light.type == LightType::Area || light_uses_profile(light);
}

bool light_aims(const LightProps& light) { return light.aim && light_has_direction(light); }

void aim_lights(Scene& scene) {
    for (Object& o : scene.objects) {
        if (o.type != ObjectType::Light || !light_aims(o.light)) continue;
        const Vec3 dir = o.light.target - o.transform.position;
        if (text3d::length(dir) <= 1e-3f) continue;
        o.transform.rotation = rotation_toward(dir);
    }
}

LightRig resolve_lights(const Scene& scene) {
    LightRig rig;
    bool any = false;
    // 大気の太陽 (M2-22)。いつも照らすように一番前に入れる
    if (const Environment& e = scene.environment; e.uses_atmosphere() && e.atmosphere.sun_light) {
        any = true;
        const text3d::Atmosphere sky = e.sky();
        text3d::EnvAdjust look = e.adjust;  // 景色と同じ色・彩度にする (コントラストは景色の中の明暗なので使わない)
        look.contrast = 1.0f;
        look.tint = text3d::srgb_to_linear(look.tint);
        look = text3d::sanitized(look);
        const float strength = std::max(finite_or(e.intensity, 1.0f), 0.0f) * std::max(finite_or(e.atmosphere.sun_intensity, 1.0f), 0.0f);
        const Vec3 color = text3d::adjust_environment_color(text3d::atmosphere_sun_light(sky) * strength, look, 1.0f);
        if (std::max({color.x, color.y, color.z}) > 0.0f) {
            ShadeLight l;
            l.type = LightType::Directional;
            l.radiance = color;
            l.forward = -text3d::normalize(text3d::environment_world_direction(text3d::atmosphere_sun_direction(sky), finite_or(e.rotation, 0.0f), look));
            l.shadows = e.atmosphere.sun_shadows;
            l.source_radius = std::tan(std::min(text3d::sanitized(sky).sun_size, 60.0f) * 0.5f / kDeg);
            rig.lights.push_back(l);
            rig.sun = true;
        }
    }
    for (const Object& o : scene.objects) {
        if (o.type != ObjectType::Light) continue;
        any = true;
        if (!is_visible(scene, o)) continue;
        const LightProps& p = o.light;
        const float intensity = std::max(finite_or(p.intensity, 0.0f), 0.0f);
        const Vec3 c{std::clamp(finite_or(p.color.x, 1.0f), 0.0f, 1.0f), std::clamp(finite_or(p.color.y, 1.0f), 0.0f, 1.0f),
                     std::clamp(finite_or(p.color.z, 1.0f), 0.0f, 1.0f)};
        const Vec3 radiance = text3d::srgb_to_linear(c) * intensity;
        if (p.type == LightType::Ambient) {
            rig.ambient = rig.ambient + radiance;
            continue;
        }
        if (static_cast<int>(rig.lights.size()) >= kMaxLights) {
            ++rig.dropped;
            continue;
        }
        const text3d::Mat4 w = world_matrix(scene, o);
        ShadeLight l;
        l.type = p.type;
        l.radiance = radiance;
        l.position = {w.m[0][3], w.m[1][3], w.m[2][3]};
        // 拡大率は使わないので、向きは長さ 1 にする (親の拡大率で歪んでも直交はほぼ保たれる)
        Vec3 fwd = text3d::normalize(mat_dir(w, {0.0f, 0.0f, 1.0f}));
        if (text3d::length(fwd) <= 0.0f) fwd = {0.0f, 0.0f, 1.0f};
        l.forward = fwd;
        const Vec3 right = text3d::normalize(mat_dir(w, {1.0f, 0.0f, 0.0f}));
        const Vec3 up = text3d::normalize(mat_dir(w, {0.0f, -1.0f, 0.0f}));  // 上 = -Y
        l.disc = p.area_shape == AreaShape::Disc;
        const float width = std::max(finite_or(p.width, 0.0f), 0.0f);
        const float height = l.disc ? width : std::max(finite_or(p.height, 0.0f), 0.0f);
        l.half_right = right * (width * 0.5f);
        l.half_up = up * (height * 0.5f);
        if (light_uses_profile(p)) {
            l.ies = p.ies;
            l.half_right = right;
            l.half_up = up;
        }
        l.falloff = p.falloff;
        l.radius = std::max(finite_or(p.radius, 0.0f), 0.0f);
        l.falloff_distance = std::max(finite_or(p.falloff_distance, 0.0f), 0.0f);
        const float outer = std::clamp(finite_or(p.cone, 60.0f), 0.0f, 179.0f) * 0.5f;
        const float inner = outer * (1.0f - std::clamp(finite_or(p.feather, 0.0f), 0.0f, 100.0f) / 100.0f);
        l.cos_outer = std::cos(outer / kDeg);
        l.cos_inner = std::cos(inner / kDeg);
        l.fog = std::max(finite_or(p.fog, 100.0f), 0.0f) / 100.0f;
        // 影: 落とすライトは一覧の順に kMaxShadowLights まで
        if (p.casts_shadows) {
            int count = 0;
            for (const ShadeLight& x : rig.lights) count += x.shadows ? 1 : 0;
            if (count < kMaxShadowLights) {
                l.shadows = true;
                l.shadow_darkness = std::clamp(finite_or(p.shadow_darkness, 100.0f), 0.0f, 100.0f) / 100.0f;
                l.caustics = std::max(finite_or(p.caustics, 100.0f), 0.0f) / 100.0f;
                const float diffusion = std::max(finite_or(p.shadow_diffusion, 0.0f), 0.0f);
                if (p.type == LightType::Directional) {
                    l.source_radius = diffusion / kDirectionalDiffusionDistance;
                } else if (p.type == LightType::Area) {
                    // 面と同じ広さの円の半径 + 拡散
                    const float area = l.disc ? kPi * width * height * 0.25f : width * height;
                    l.source_radius = std::sqrt(area / kPi) + diffusion;
                } else {
                    l.source_radius = diffusion;
                }
            } else {
                ++rig.shadow_dropped;
            }
        }
        rig.lights.push_back(l);
    }
    if (!any) {
        ShadeLight key;
        key.type = LightType::Directional;
        key.forward = text3d::normalize(kDefaultKeyDirection);
        rig.lights.push_back(key);
        rig.fallback = true;
    }
    return rig;
}

float light_falloff(const ShadeLight& l, float distance) {
    if (l.type == LightType::Directional || l.type == LightType::Ambient) return 1.0f;
    const float d = std::max(distance, 0.0f);
    if (l.falloff == LightFalloff::None || d <= l.radius) return 1.0f;
    if (l.falloff == LightFalloff::Smooth) {
        if (l.falloff_distance <= 0.0f) return 0.0f;
        return 1.0f - smoothstep01((d - l.radius) / l.falloff_distance);
    }
    const float r = std::max(l.radius, 1.0f);
    return (r * r) / std::max(d * d, r * r);
}

text3d::DirectLight sample_light(const ShadeLight& l, Vec3 p, Vec3 n, Vec3 v, float roughness) {
    text3d::DirectLight out;
    out.radiance = {};
    switch (l.type) {
        case LightType::Ambient:
            return out;
        case LightType::Directional:
            out.diffuse_dir = out.specular_dir = -l.forward;
            out.radiance = l.radiance;
            return out;
        case LightType::Point:
        case LightType::Spot: {
            const Vec3 to = l.position - p;
            const float dist = text3d::length(to);
            if (dist <= 1e-4f) return out;
            const Vec3 dir = to * (1.0f / dist);
            float k = light_falloff(l, dist);
            if (l.type == LightType::Spot) {
                const float c = dot(l.forward, -dir);
                k *= l.cos_inner > l.cos_outer ? smoothstep01((c - l.cos_outer) / (l.cos_inner - l.cos_outer))
                                               : (c >= l.cos_outer ? 1.0f : 0.0f);
            }
            if (l.profile) k *= l.profile->sample(dot(l.half_right, -dir), dot(l.half_up, -dir), dot(l.forward, -dir));
            out.diffuse_dir = out.specular_dir = dir;
            out.radiance = l.radiance * k;
            return out;
        }
        case LightType::Area: {
            // 面の前 (forward の側) だけを照らす。拡散は「中心」と「一番近い点」の間の向き、ハイライトは映り込みの
            // 向きに一番近い面の点 (representative point。Karis 2013)。面が大きいほどハイライトが広がる分を割る
            const float front = dot(p - l.position, l.forward);
            if (front <= 0.0f) return out;
            const Vec3 q = p - l.forward * front;  // 面の平面へ落とした点
            const Vec3 near_pt = clamp_to_area(l, q);
            const Vec3 to_near = near_pt - p;
            const float dist = std::max(text3d::length(to_near), 1e-4f);
            const Vec3 dir_near = to_near * (1.0f / dist);
            const Vec3 dir_center = text3d::normalize(l.position - p);
            out.diffuse_dir = text3d::normalize(dir_near + dir_center);
            // 面から見た向き (近い点から): 真正面の範囲は 1、横へ外れるほど暗い
            const float facing = std::max(dot(l.forward, -dir_near), 0.0f);
            const Vec3 nn = text3d::normalize(n);
            const Vec3 vv = text3d::normalize(v);
            const Vec3 r = nn * (2.0f * dot(nn, vv)) - vv;
            const float denom = dot(r, l.forward);
            Vec3 spec_pt = near_pt;
            if (denom < -1e-4f) {
                const float t = dot(l.position - p, l.forward) / denom;
                if (t > 0.0f) spec_pt = clamp_to_area(l, p + r * t);
            }
            const Vec3 to_spec = spec_pt - p;
            const float spec_dist = std::max(text3d::length(to_spec), 1e-4f);
            out.specular_dir = to_spec * (1.0f / spec_dist);
            const float area_radius = std::sqrt(text3d::length(l.half_right) * text3d::length(l.half_up) * (l.disc ? 1.0f : 4.0f / kPi));
            const float a = std::max(roughness * roughness, 0.002f);
            const float a2 = std::min(a + area_radius / (2.0f * spec_dist), 1.0f);
            out.specular_scale = (a / a2) * (a / a2);
            out.radiance = l.radiance * (light_falloff(l, dist) * facing);
            return out;
        }
    }
    return out;
}

float new_light_shadow_diffusion(LightType type) {
    return type == LightType::Area || type == LightType::Ambient ? 0.0f : 30.0f;
}

std::string add_light(Scene& scene, LightType type) {
    Object o;
    o.id = make_unique_id(scene, "l");
    o.type = ObjectType::Light;
    o.name = light_type_label(type);
    o.light.type = type;
    o.light.casts_shadows = type != LightType::Ambient;  // 新しく足したライトは影を落とす (S4-6)
    o.light.shadow_diffusion = new_light_shadow_diffusion(type);
    Vec3 pos{-300.0f, -300.0f, -400.0f};
    Vec3 aim = kDefaultKeyDirection;
    switch (type) {
        case LightType::Directional:
            pos = text3d::normalize(kDefaultKeyDirection) * -600.0f;
            break;
        case LightType::Point:
            break;
        case LightType::Spot:
            pos = {0.0f, -500.0f, -600.0f};
            aim = -pos;  // 原点へ向ける
            o.light.intensity = 1.5f;
            break;
        case LightType::Area:
            pos = {0.0f, -300.0f, -500.0f};
            aim = -pos;
            break;
        case LightType::Ambient:
            pos = {0.0f, -400.0f, 0.0f};
            o.light.intensity = 0.3f;
            break;
    }
    o.transform.position = pos;
    if (type != LightType::Point && type != LightType::Ambient) o.transform.rotation = rotation_toward(aim);
    scene.objects.push_back(std::move(o));
    return scene.objects.back().id;
}

}  // namespace scene3d
