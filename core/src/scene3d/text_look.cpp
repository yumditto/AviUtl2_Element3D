#include "scene3d/text_look.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace scene3d {

namespace {

float finite_or(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

text3d::MaterialPreset clamp_preset(text3d::MaterialPreset p) {
    const int v = std::clamp(static_cast<int>(p), 0, text3d::kMaterialPresetCount - 1);
    return static_cast<text3d::MaterialPreset>(v);
}

std::string material_id(const char* suffix) { return std::string(kTextMaterialPrefix) + suffix; }

int border_count(const TextLook& look) { return std::clamp(look.border_count, 0, text3d::kMaxBorderLayers); }

}  // namespace

Material make_preset_material(std::string id, text3d::MaterialPreset preset, float roughness_scale, Vec3 tint,
                              Vec3 emission) {
    const text3d::MaterialPreset p = clamp_preset(preset);
    const text3d::PbrMaterial base = text3d::tinted(text3d::preset_material(p), tint);
    Material m;
    m.id = std::move(id);
    m.name = m.id;
    m.preset = p;
    m.base_color = base.base_color;
    m.metallic = base.metallic;
    m.roughness = std::clamp(base.roughness * std::max(finite_or(roughness_scale, 1.0f), 0.0f), 0.0f, 1.0f);
    m.emission = base.emission + emission;
    return m;
}

Object make_text_object(const TextLook& look) {
    Object o;
    o.id = kTextObjectId;
    o.name = "文字";
    o.type = ObjectType::Text;
    o.transform = look.transform;
    o.text = look.text;
    o.bevel = look.bevel;
    o.border_join = look.border_join;
    o.materials.front = material_id("front");
    o.materials.bevel = o.materials.front;
    o.materials.side = material_id("side");
    o.materials.back = o.materials.side;
    o.effects = make_text_effects(look);
    for (int i = 0; i < border_count(look); ++i) {
        const BorderLook& b = look.borders[static_cast<std::size_t>(i)];
        Border out;
        out.width = b.width;
        out.step_back = b.step_back;
        out.thickness = b.thickness;
        out.bevel = b.bevel;
        out.bevel_profile = b.bevel_profile;
        out.material = material_id(("border" + std::to_string(i + 1)).c_str());
        o.borders.push_back(std::move(out));
    }
    return o;
}

std::vector<Material> make_text_materials(const TextLook& look) {
    std::vector<Material> out;
    // 質感の色は「色のメタル」のときだけ掛ける (ほかのプリセットは元の色のまま)
    const auto tint = [&](text3d::MaterialPreset p) {
        return p == text3d::MaterialPreset::ColorMetal ? look.color : Vec3{1.0f, 1.0f, 1.0f};
    };
    out.push_back(make_preset_material(material_id("front"), look.face_material, look.roughness_scale,
                                       tint(look.face_material)));
    out.push_back(make_preset_material(material_id("side"), look.side_material, look.roughness_scale,
                                       tint(look.side_material)));
    for (int i = 0; i < border_count(look); ++i) {
        const BorderLook& b = look.borders[static_cast<std::size_t>(i)];
        const float glow = std::max(finite_or(b.glow, 0.0f), 0.0f);
        out.push_back(make_preset_material(material_id(("border" + std::to_string(i + 1)).c_str()), b.material,
                                           look.roughness_scale, b.color, b.color * glow));
    }
    return out;
}

TextEffects make_text_effects(const TextLook& look) {
    TextEffects e;
    // 文字のグラデーション: 色を等間隔に並べる
    const TextGradientLook& g = look.gradient;
    const int n = std::clamp(g.count, 0, static_cast<int>(g.colors.size()));
    if (n >= 2) {
        e.gradient.enabled = true;
        e.gradient.count = n;
        for (int i = 0; i < n; ++i) {
            e.gradient.stops[static_cast<std::size_t>(i)].color = g.colors[static_cast<std::size_t>(i)];
            e.gradient.stops[static_cast<std::size_t>(i)].position = static_cast<float>(i) / static_cast<float>(n - 1);
        }
        e.gradient.angle_deg = finite_or(g.angle, 0.0f);
        e.gradient.range = g.range;
        e.gradient.blend = g.blend;
        const int target = std::clamp(static_cast<int>(g.target), 0, static_cast<int>(text3d::GradientTarget::Count) - 1);
        e.gradient.slot_mask = text3d::gradient_slot_mask(static_cast<text3d::GradientTarget>(target));
    }
    // 縁取り 1〜4 のグラデーション: 縁取りの色 → グラデーションの色 (質感の色を置き換え、前面・ベベル・側面)
    const int borders = std::min(border_count(look), text3d::kEffectBorderLayers);
    for (int i = 0; i < borders; ++i) {
        const BorderLook& b = look.borders[static_cast<std::size_t>(i)];
        if (!b.gradient) continue;
        text3d::ColorGradient& bg = e.border_gradients[static_cast<std::size_t>(i)];
        bg.enabled = true;
        bg.count = 2;
        bg.stops[0] = {b.color, 0.0f};
        bg.stops[1] = {b.gradient_color, 1.0f};
        bg.angle_deg = finite_or(b.gradient_angle, 0.0f);
        bg.blend = text3d::GradientBlend::Replace;
        bg.slot_mask = text3d::border_gradient_slot_mask(i + 1, text3d::GradientTarget::TextWithSide);
        e.border_glow[static_cast<std::size_t>(i)] = std::max(finite_or(b.glow, 0.0f), 0.0f);
    }
    e.glow = look.glow;
    e.glow.strength = std::max(finite_or(look.glow.strength, 0.0f), 0.0f);
    // 縁取りの厚みの分割: 縁取りの側面に等間隔の溝
    if (border_count(look) > 0 && look.border_splits > 0) {
        e.groove.count = std::clamp(look.border_splits, 0, text3d::kMaxSideGrooves);
        e.groove.width = std::max(finite_or(look.border_split_width, 4.0f), 0.0f);
        e.groove.depth = std::max(finite_or(look.border_split_depth, 2.0f), 0.0f);
        e.groove.slot_mask = text3d::side_groove_slot_mask(2);  // 縁取りの側面
    }
    return e;
}

std::string text_effects_key(const TextEffects& e) {
    std::string out;
    char buf[160];
    const auto gradient = [&](const text3d::ColorGradient& g) {
        std::snprintf(buf, sizeof(buf), "g%d,%d,%g,%d,%d,%u;", g.enabled ? 1 : 0, g.count, static_cast<double>(g.angle_deg),
                      static_cast<int>(g.blend), static_cast<int>(g.range), g.slot_mask);
        out += buf;
        for (int i = 0; i < g.count && i < text3d::kMaxGradientStops; ++i) {
            const text3d::GradientStop& s = g.stops[static_cast<std::size_t>(i)];
            std::snprintf(buf, sizeof(buf), "%g,%g,%g,%g;", static_cast<double>(s.color.x), static_cast<double>(s.color.y),
                          static_cast<double>(s.color.z), static_cast<double>(s.position));
            out += buf;
        }
    };
    gradient(e.gradient);
    for (const text3d::ColorGradient& g : e.border_gradients) gradient(g);
    for (float v : e.border_glow) {
        std::snprintf(buf, sizeof(buf), "b%g;", static_cast<double>(v));
        out += buf;
    }
    std::snprintf(buf, sizeof(buf), "l%g,%g,%g,%g,%d,%u,%g,%g;", static_cast<double>(e.glow.strength),
                  static_cast<double>(e.glow.color.x), static_cast<double>(e.glow.color.y),
                  static_cast<double>(e.glow.color.z), static_cast<int>(e.glow.mode), e.glow.slot_mask,
                  static_cast<double>(e.glow.pulse_speed), static_cast<double>(e.glow.pulse_depth));
    out += buf;
    std::snprintf(buf, sizeof(buf), "s%d,%g,%g,%g,%u", e.groove.count, static_cast<double>(e.groove.width),
                  static_cast<double>(e.groove.depth), static_cast<double>(e.groove.darkness), e.groove.slot_mask);
    out += buf;
    return out;
}

Scene compose_text_scene(const Scene& stage, const TextLook& look) {
    Scene s = stage;
    std::erase_if(s.objects, [](const Object& o) { return o.type == ObjectType::Text || o.id == kTextObjectId; });
    std::erase_if(s.materials, [](const Material& m) { return m.id.rfind(kTextMaterialPrefix, 0) == 0; });
    s.objects.push_back(make_text_object(look));
    for (Material& m : make_text_materials(look)) s.materials.push_back(std::move(m));
    return s;
}

}  // namespace scene3d
