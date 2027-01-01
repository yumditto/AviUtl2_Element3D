#include "scene3d/scene_text.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

#include "scene3d/keyframe_edit.hpp"
#include "scene3d/shape.hpp"
#include "text3d/rich_text.hpp"

namespace scene3d {

namespace {

// 番号 (キーの値) → 0〜strings.size()
std::size_t string_slot(const TextShape& text, float index) {
    const float last = static_cast<float>(text.strings.size());
    return std::isfinite(index) ? static_cast<std::size_t>(std::lround(std::clamp(index, 0.0f, last))) : 0;
}

}  // namespace

const std::string& text_string(const TextShape& text, float index) {
    const std::size_t slot = string_slot(text, index);
    return slot == 0 ? text.string : text.strings[slot - 1];
}

std::string& shown_text_string(TextShape& text) { return const_cast<std::string&>(text_string(text, text.string_index)); }

// 下の 2 つは、構造体のメンバーを全部並べて受ける。メンバーを足すとコンパイルが通らなくなるので、写し忘れない
TextLook text_look_of(const Object& text) {
    TextLook look;
    look.text = text.text;
    look.text.string = text_string(text.text, text.text.string_index);
    look.text.strings.clear();
    look.text.string_index = 0.0f;
    look.bevel = text.bevel;
    const auto& [face_material, side_material, roughness_scale, color, gradient, glow, shine, pattern_count, patterns, anim] = text.style;
    look.face_material = face_material;
    look.side_material = side_material;
    look.roughness_scale = roughness_scale;
    look.color = color;
    look.gradient = gradient;
    look.glow = glow;
    look.shine = shine;
    look.pattern_count = pattern_count;
    look.patterns = patterns;
    look.anim = anim;
    look.border_join = text.border_join;
    look.border_count = static_cast<int>(std::min(text.borders.size(), look.borders.size()));
    for (std::size_t i = 0; i < static_cast<std::size_t>(look.border_count); ++i) {
        const auto& [width, step_back, thickness, bevel, bevel_profile, assigned, steps, style] = text.borders[i];
        BorderLook& b = look.borders[i];
        b.width = width;
        b.step_back = step_back;
        b.thickness = thickness;
        b.bevel = bevel;
        b.bevel_profile = bevel_profile;
        const auto& [material, tint, border_glow, border_gradient, gradient_color, gradient_angle, splits, split_width, split_depth, split_material,
                     split_color, split_height] = style;
        b.same_as_text = !material;
        b.material = material.value_or(face_material);
        b.color = tint;
        b.glow = border_glow;
        b.gradient = border_gradient;
        b.gradient_color = gradient_color;
        b.gradient_angle = gradient_angle;
        b.splits = splits;
        b.split_width = split_width;
        b.split_depth = split_depth;
        b.split_material = split_material ? static_cast<int>(*split_material) : -1;
        b.split_color = split_color;
        b.split_height = split_height;
    }
    look.transform = text.transform;
    return look;
}

void set_text_look(Object& text, const TextLook& look) {
    const auto& [shape, bevel, face_material, side_material, roughness_scale, color, gradient, glow, shine, pattern_count, patterns, anim, border_count,
                 border_join, borders, transform] = look;
    text.text = shape;
    text.text.strings.clear();
    text.text.string_index = 0.0f;
    text.bevel = bevel;
    text.style = {face_material, side_material, roughness_scale, color, gradient, glow, shine, pattern_count, patterns, anim};
    text.style.anim.active = false;  // 時間で決まる値は持たない
    text.style.anim.direction = text3d::AnimDirection::In;
    text.style.anim.progress = 1.0f;
    text.border_join = border_join;
    text.borders.resize(static_cast<std::size_t>(std::clamp(border_count, 0, text3d::kMaxBorderLayers)));
    for (std::size_t i = 0; i < text.borders.size(); ++i) {
        const auto& [width, step_back, thickness, border_bevel, bevel_profile, material, same_as_text, tint, border_glow, border_gradient, gradient_color,
                     gradient_angle, splits, split_width, split_depth, split_material, split_color, split_height] = borders[i];
        std::string assigned = std::move(text.borders[i].material);
        std::optional<text3d::MaterialPreset> own, inlay;
        if (!same_as_text) own = material;
        if (split_material >= 0) inlay = static_cast<text3d::MaterialPreset>(std::min(split_material, text3d::kMaterialPresetCount - 1));
        text.borders[i] = {width, step_back, thickness, border_bevel, bevel_profile, std::move(assigned), {},
                           {own, tint, border_glow, border_gradient, gradient_color, gradient_angle, splits, split_width, split_depth, inlay, split_color, split_height}};
    }
    const Vec3 pivot = text.transform.pivot;
    text.transform = transform;
    text.transform.pivot = pivot;
}

void set_text_look_values(Object& text, const TextLook& look) {
    TextShape before = std::move(text.text);
    set_text_look(text, look);
    text.text.string = std::move(before.string);
    text.text.strings = std::move(before.strings);
    text.text.string_index = before.string_index;
}

TextTime scene_text_time(const Object& text, double scene_duration, double scene_time) {
    const double in = std::isfinite(text.time_in) ? static_cast<double>(text.time_in) : 0.0;
    double end = std::numeric_limits<double>::infinity();
    if (std::isfinite(text.time_out) && text.time_out >= 0.0f) end = static_cast<double>(text.time_out);
    else if (std::isfinite(scene_duration) && scene_duration > in) end = scene_duration;
    return {scene_time - in, end - in};
}

void compose_scene_texts(Scene& shown, double time) {
    if (std::none_of(shown.objects.begin(), shown.objects.end(), is_scene_text)) return;
    std::erase_if(shown.materials, [](const Material& m) { return m.id.starts_with(kSceneTextMaterialPrefix); });
    std::vector<Material> made;
    {
        const SceneIds ids(shown);
        for (Object& o : shown.objects) {
            if (!is_scene_text(o)) continue;
            TextLook look = text_look_of(o);
            const TextTime t = scene_text_time(o, shown.settings.duration, time);
            resolve_shine_time(look, t.time);
            // 長さが無限なら、始まりから測る登場だけが動く (無限から引く退場は、始まらない)
            resolve_text_anim(look, t.time, std::isfinite(t.length) ? t.length : std::numeric_limits<float>::max());
            const std::string prefix = kSceneTextMaterialPrefix + o.id + "_";
            Object text = make_text_object(look, prefix);
            apply_text_materials(text, o, shown, &ids);
            o.text = std::move(look.text);
            o.effects = std::move(text.effects);
            o.materials = std::move(text.materials);
            for (std::size_t i = 0; i < o.borders.size() && i < text.borders.size(); ++i) {
                o.borders[i].material = std::move(text.borders[i].material);
                o.borders[i].steps = text.borders[i].steps;
            }
            // 使う質感だけを足す (割り当てた枠の分は要らない)
            const auto used = [&](const std::string& id) {
                const FaceMaterialIds& f = o.materials;
                return id == f.front || id == f.bevel || id == f.side || id == f.back ||
                       std::any_of(o.borders.begin(), o.borders.end(), [&](const Border& b) { return b.material == id; });
            };
            for (Material& m : make_text_materials(look, prefix)) {
                if (used(m.id)) made.push_back(std::move(m));
            }
        }
    }
    shown.materials.insert(shown.materials.end(), std::make_move_iterator(made.begin()), std::make_move_iterator(made.end()));
}

int set_text_string_key(Scene& scene, std::string_view id, double time, std::string_view string, double tolerance) {
    const auto it = std::find_if(scene.objects.begin(), scene.objects.end(), [&](const Object& o) { return o.id == id && is_scene_text(o); });
    if (it == scene.objects.end() || !std::isfinite(time)) return -1;
    TextShape& text = it->text;
    const std::string target = std::string(id) + std::string(kTextStringProperty);
    const Track* track = find_track(scene, target);
    const int here = track ? find_key(*track, std::max(time, 0.0), tolerance) : -1;
    // 置き換えるキーのほかから使っている番号。コントロールで動かしているなら、どの番号も出ることがある
    std::vector<bool> used(text.strings.size() + 1, is_control_bound(scene, target, 0));
    if (track) {
        for (std::size_t i = 0; i < track->keys.size(); ++i) {
            const std::vector<float>& v = track->keys[i].v;
            if (static_cast<int>(i) != here && !v.empty()) used[string_slot(text, v.front())] = true;
        }
    }
    std::optional<std::size_t> slot;
    for (std::size_t i = 0; i < used.size() && !slot; ++i) {
        if (text_string(text, static_cast<float>(i)) == string) slot = i;
    }
    for (std::size_t i = 0; i < used.size() && !slot; ++i) {
        if (used[i]) continue;
        (i == 0 ? text.string : text.strings[i - 1]) = string;
        slot = i;
    }
    if (!slot) {
        text.strings.emplace_back(string);
        slot = text.strings.size();
    }
    const float value = static_cast<float>(*slot);
    return set_key(scene, target, time, {&value, 1}, tolerance);
}

void add_text_fonts(const TextShape& text, std::vector<std::string>& fonts) {
    const auto add = [&](const std::string& name) {
        if (!name.empty() && std::find(fonts.begin(), fonts.end(), name) == fonts.end()) fonts.push_back(name);
    };
    add(text.font);
    const auto tags = [&](const std::string& s) {
        for (const text3d::RichStyle& st : text3d::parse_control_tags(utf8_to_utf32(s)).styles) add(st.font);
    };
    tags(text.string);
    for (const std::string& s : text.strings) tags(s);
}

std::vector<std::string> scene_text_fonts(const Scene& scene) {
    std::vector<std::string> fonts;
    for (const Object& o : scene.objects) {
        if (is_scene_text(o)) add_text_fonts(o.text, fonts);
    }
    return fonts;
}

}  // namespace scene3d
