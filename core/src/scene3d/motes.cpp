#include "scene3d/motes.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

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

const char* motes_preset_label(MotesPreset preset) {
    switch (preset) {
        case MotesPreset::Dust: return "ほこり";
        case MotesPreset::Glow: return "光の粒";
        case MotesPreset::Snow: return "雪";
    }
    return "ほこり";
}

MotesProps motes_preset(MotesPreset preset) {
    MotesProps m;
    if (preset == MotesPreset::Glow) {
        m.count = 250.0f;
        m.mote_size = 12.0f;
        m.size_random = 80.0f;
        m.color = {1.0f, 1.0f, 1.0f};
        m.opacity = 80.0f;
        m.soft = 100.0f;
        m.flow = {0.0f, -25.0f, 0.0f};  // 上へ
        m.sway = 60.0f;
        m.sway_speed = 50.0f;
        m.twinkle = 60.0f;
        m.twinkle_speed = 150.0f;
        m.light = 0.0f;
        m.ambient = 0.0f;
        m.glow = 250.0f;
    } else if (preset == MotesPreset::Snow) {
        m.count = 3000.0f;
        m.mote_size = 7.0f;
        m.size_random = 60.0f;
        m.color = {1.0f, 1.0f, 1.0f};
        m.opacity = 95.0f;
        m.soft = 60.0f;
        m.flow = {30.0f, 160.0f, 0.0f};  // 下へ
        m.flow_random = 40.0f;
        m.sway = 25.0f;
        m.sway_speed = 90.0f;
        m.twinkle = 0.0f;
        m.light = 100.0f;
        m.anisotropy = 0.0f;
        m.ambient = 100.0f;
    }
    return m;
}

std::string add_motes(Scene& scene, MotesPreset preset) {
    Object o;
    o.id = make_unique_id(scene, "o");
    o.type = ObjectType::Motes;
    o.name = motes_preset_label(preset);
    o.motes = motes_preset(preset);
    scene.objects.push_back(std::move(o));
    return scene.objects.back().id;
}

MotesLook motes_look(const MotesProps& props, Vec3 environment, Vec3 ambient) {
    const MotesProps def;
    MotesLook l;
    text3d::MotesParams& p = l.params;
    p.shape = props.shape;
    const auto half = [](float v, float fallback) { return std::clamp(finite_or(v, fallback), 1.0f, 1.0e6f) * 0.5f; };
    p.half = {half(props.size.x, def.size.x), half(props.size.y, def.size.y), half(props.size.z, def.size.z)};
    p.edge = std::min(share(props.edge, def.edge), 1.0f);
    p.count = static_cast<int>(std::lround(std::clamp(finite_or(props.count, 0.0f), 0.0f, static_cast<float>(text3d::kMaxMotes))));
    p.seed = static_cast<std::uint32_t>(props.seed);
    p.size = std::clamp(finite_or(props.mote_size, def.mote_size), 0.0f, 1.0e5f);
    p.size_random = std::min(share(props.size_random, 0.0f), 1.0f);
    p.opacity = std::min(share(props.opacity, 0.0f), 1.0f);
    p.moved = {finite_or(props.flow_moved.x, 0.0f), finite_or(props.flow_moved.y, 0.0f), finite_or(props.flow_moved.z, 0.0f)};
    p.move_random = std::min(share(props.flow_random, 0.0f), 1.0f);
    p.sway = std::max(finite_or(props.sway, 0.0f), 0.0f);
    constexpr float kRadians = 3.14159265358979f / 180.0f;
    p.sway_phase = finite_or(props.sway_turned, 0.0f) * kRadians;
    p.twinkle = std::min(share(props.twinkle, 0.0f), 1.0f);
    p.twinkle_phase = finite_or(props.twinkle_turned, 0.0f) * kRadians;
    l.color = linear(props.color);
    l.light = share(props.light, def.light);
    l.anisotropy = std::clamp(finite_or(props.anisotropy, 0.0f), -95.0f, 95.0f) / 100.0f;
    l.soft = std::min(share(props.soft, def.soft), 1.0f);
    l.ambient = (environment + ambient) * share(props.ambient, def.ambient);
    l.glow = linear(props.glow_color) * share(props.glow, 0.0f);
    return l;
}

text3d::Bounds motes_bounds(const MotesProps& props) {
    const Vec3 half = motes_look(props, {}, {}).params.half;
    return {{-half.x, -half.y, -half.z}, half};
}

std::string pick_motes(const Scene& scene, const FrameCamera& camera, float width, float height, float x, float y) {
    constexpr float kSlack = 4.0f;   // 粒の外でも選べる幅 (px)
    constexpr float kSeen = 0.05f;   // これより薄い粒は、何も無いのと同じ
    std::string best;
    float best_distance = kSlack;
    const SceneIds ids(scene);
    text3d::MoteView view;
    view.view_proj = camera.view_proj;
    view.width = width;
    view.height = height;
    std::vector<text3d::MoteDot> dots;
    for (const Object& o : scene.objects) {
        if (o.type != ObjectType::Motes || !is_visible(scene, o, &ids)) continue;
        const MotesLook look = motes_look(o.motes, {}, {});
        if (!look.visible()) continue;
        dots.clear();
        text3d::place_motes(text3d::make_motes(look.params), world_matrix(scene, o, &ids), view, 0, dots);
        for (const text3d::MoteDot& d : dots) {
            if (d.alpha < kSeen) continue;
            const text3d::Vec4 c = camera.view_proj * text3d::Vec4{d.position.x, d.position.y, d.position.z, 1.0f};
            const float dx = (0.5f + 0.5f * c.x / c.w) * width - x, dy = (0.5f - 0.5f * c.y / c.w) * height - y;
            const float distance = std::hypot(dx, dy) - d.radius * camera.focal_px / c.w;
            if (distance < best_distance) {
                best_distance = distance;
                best = o.id;
            }
        }
    }
    return best;
}

}  // namespace scene3d
