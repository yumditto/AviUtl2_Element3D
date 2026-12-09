#include "scene3d/text_look.hpp"

#include <algorithm>
#include <cmath>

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
    out.push_back(make_preset_material(material_id("front"), look.face_material, look.roughness_scale));
    out.push_back(make_preset_material(material_id("side"), look.side_material, look.roughness_scale));
    for (int i = 0; i < border_count(look); ++i) {
        const BorderLook& b = look.borders[static_cast<std::size_t>(i)];
        const float glow = std::max(finite_or(b.glow, 0.0f), 0.0f);
        out.push_back(make_preset_material(material_id(("border" + std::to_string(i + 1)).c_str()), b.material,
                                           look.roughness_scale, b.color, b.color * glow));
    }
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
