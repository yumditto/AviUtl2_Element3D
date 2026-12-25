#include "scene3d/volume.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include "scene3d/gizmo.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/object_edit.hpp"
#include "text3d/pbr.hpp"

namespace scene3d {

namespace {
float finite_or(float v, float fallback) { return std::isfinite(v) ? v : fallback; }
float share(float percent, float fallback) { return std::max(finite_or(percent, fallback), 0.0f) / 100.0f; }
Vec3 linear(Vec3 srgb) {
    const auto unit = [](float v) { return std::clamp(finite_or(v, 1.0f), 0.0f, 1.0f); };
    return text3d::srgb_to_linear({unit(srgb.x), unit(srgb.y), unit(srgb.z)});
}
}  // namespace

const char* volume_preset_label(VolumePreset preset) { return preset == VolumePreset::Smoke ? "煙" : "雲"; }

const char* volume_shape_label(text3d::VolumeShape shape) {
    switch (shape) {
        case text3d::VolumeShape::Box: return "直方体";
        case text3d::VolumeShape::Sphere: return "球";
        case text3d::VolumeShape::Cylinder: return "円柱";
    }
    return "球";
}

VolumeProps volume_preset(VolumePreset preset) {
    VolumeProps v;
    if (preset == VolumePreset::Cloud) return v;
    v.shape = text3d::VolumeShape::Cylinder;
    v.size = {400.0f, 700.0f, 400.0f};
    v.color = {0.8f, 0.8f, 0.8f};
    v.density = 70.0f;
    v.edge = 100.0f;
    v.noise = 75.0f;
    v.noise_size = 120.0f;
    v.detail = 6;
    v.puff = 0.0f;
    v.noise_speed = {0.0f, -80.0f, 0.0f};  // 上へ
    v.noise_change = 20.0f;
    return v;
}

std::string add_volume(Scene& scene, VolumePreset preset) {
    Object o;
    o.id = make_unique_id(scene, "o");
    o.type = ObjectType::Volume;
    o.name = volume_preset_label(preset);
    o.volume = volume_preset(preset);
    scene.objects.push_back(std::move(o));
    return scene.objects.back().id;
}

VolumeLook volume_look(const VolumeProps& props, Vec3 environment, Vec3 ambient) {
    const VolumeProps def;
    VolumeLook l;
    text3d::VolumeParams& p = l.params;
    p.shape = props.shape;
    const auto half = [](float v, float fallback) { return std::clamp(finite_or(v, fallback), 1.0f, 1.0e6f) * 0.5f; };
    p.half = {half(props.size.x, def.size.x), half(props.size.y, def.size.y), half(props.size.z, def.size.z)};
    p.density = -std::log(1.0f - std::clamp(share(props.density, 0.0f), 0.0f, 0.9999f)) / kVolumeCoverDistance;
    p.edge = std::min(share(props.edge, def.edge), 1.0f);
    p.noise = std::min(share(props.noise, 0.0f), 1.0f);
    p.noise_size = std::clamp(finite_or(props.noise_size, def.noise_size), 10.0f, 1.0e6f);
    p.detail = std::clamp(props.detail, 1, text3d::kVolumeMaxDetail);
    p.puff = std::min(share(props.puff, 0.0f), 1.0f);
    p.noise_offset = props.noise_moved;
    p.noise_phase = std::remainder(props.noise_turned, 360.0f) * (3.14159265358979f / 180.0f);
    l.color = linear(props.color);
    l.light = share(props.light, def.light) * kVolumeLightScale;
    l.anisotropy = std::clamp(finite_or(props.anisotropy, 0.0f), -95.0f, 95.0f) / 100.0f;
    l.shadow = share(props.shadow, def.shadow);
    l.ambient = (environment + ambient) * (share(props.ambient, def.ambient) * kVolumeAmbientScale);
    l.glow = linear(props.glow_color) * share(props.glow, 0.0f);
    return l;
}

text3d::Bounds volume_bounds(const VolumeProps& props) {
    const Vec3 half = volume_look(props, {}, {}).params.half;
    return {{-half.x, -half.y, -half.z}, half};
}

std::string pick_volume(const Scene& scene, const FrameCamera& camera, float width, float height, float x, float y, float behind) {
    constexpr int kSteps = 48;
    constexpr float kSeen = 0.05f;  // これより薄い所は、何も無いのと同じ
    constexpr float kHides = 0.5f;
    const ViewRay ray = view_ray(camera, width, height, {x, y});
    if (!ray.ok) return {};
    const auto depth_at = [&](Vec3 p) { return (camera.view_proj * text3d::Vec4{p.x, p.y, p.z, 1.0f}).w; };
    const float start = depth_at(ray.origin), slope = depth_at(ray.origin + ray.dir) - start;
    if (!(slope > 0.0f)) return {};
    const float stop = (behind - start) / slope;  // 後ろの面まで (視線の長さ)
    const bool open = !std::isfinite(behind);

    std::string best;
    float best_cover = 0.0f, best_enter = 0.0f;
    const SceneIds ids(scene);
    for (const Object& o : scene.objects) {
        if (o.type != ObjectType::Volume || !is_visible(scene, o, &ids)) continue;
        const text3d::VolumeParams v = volume_look(o.volume, {}, {}).params;
        const std::optional<text3d::Mat4> local = inverse_transform(world_matrix(scene, o, &ids));
        if (!(v.density > 0.0f) || !local) continue;
        const auto at = [&](Vec3 p, float w) {
            const text3d::Vec4 q = *local * text3d::Vec4{p.x, p.y, p.z, w};
            return Vec3{q.x, q.y, q.z};
        };
        // 物の座標の視線 (t は元の視線と同じ)
        const Vec3 origin = at(ray.origin, 1.0f), dir = at(ray.dir, 0.0f);
        float enter = 0.0f, leave = 0.0f;
        if (!text3d::volume_span(v, origin, dir, enter, leave)) continue;
        leave = std::min(leave, stop);
        if (!(leave > enter)) continue;
        const float step = (leave - enter) / static_cast<float>(kSteps);
        float sum = 0.0f;
        for (int i = 0; i < kSteps; ++i) sum += text3d::volume_density(v, origin + dir * (enter + step * (static_cast<float>(i) + 0.5f)));
        const float cover = 1.0f - std::exp(-sum * step * std::hypot(dir.x, dir.y, dir.z));
        if (cover < (open ? kSeen : kHides)) continue;
        // 重なっていれば、半分より多く隠しているうちの一番手前。無ければ一番濃いもの
        const bool hides = cover >= kHides, best_hides = best_cover >= kHides;
        if (best.empty() || (hides && (!best_hides || enter < best_enter)) || (!hides && !best_hides && cover > best_cover)) {
            best = o.id;
            best_cover = cover;
            best_enter = enter;
        }
    }
    return best;
}

}  // namespace scene3d
