#include "scene3d/animation.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <type_traits>

#include "scene3d/light.hpp"
#include "scene3d/scene_text.hpp"
#include "scene3d/shader_fields.hpp"
#include "scene3d/text_style_fields.hpp"

namespace scene3d {

namespace {

PropertyRef make_ref(bool affects_shape, std::initializer_list<float*> components) {
    PropertyRef ref;
    int i = 0;
    for (float* c : components) ref.components[static_cast<std::size_t>(i++)] = c;
    ref.info.dims = i;
    ref.info.affects_shape = affects_shape;
    return ref;
}
PropertyRef vec3_ref(Vec3& v) { return make_ref(false, {&v.x, &v.y, &v.z}); }
PropertyRef scalar_ref(float& f, bool affects_shape = false) { return make_ref(affects_shape, {&f}); }
// シェーダーの種類の値 (shader_fields.hpp)。数値と色だけキーを打てる
template <class T>
constexpr bool kShaderKeyable = std::is_same_v<T, float> || std::is_same_v<T, Vec3>;
template <class T>
PropertyRef shader_ref(T& value) {
    if constexpr (std::is_same_v<T, float>) return scalar_ref(value);
    else if constexpr (std::is_same_v<T, Vec3>) return vec3_ref(value);
    else return {};
}

PropertyRef camera_property(CameraProps& c, std::string_view name);

// シーンの文字の縁取りの値 (M2-80)。厚みの分割は、底まで切ると本物の段差になる (make_text_object) ので、形を作り直す値
constexpr bool border_field_shapes(std::string_view name) { return name == "split_width" || name == "split_depth" || name == "split_height"; }
PropertyRef border_property(Border& b, std::string_view name) {
    if (name == "step_back") return scalar_ref(b.step_back, true);
    if (name == "thickness") return scalar_ref(b.thickness, true);
    if (name == "bevel") return scalar_ref(b.bevel, true);
    PropertyRef ref;
    for_each_border_field(b.style, [&](std::string_view key, auto& value) {
        if (key == name) ref = shader_ref(value);
    });
    ref.info.affects_shape = border_field_shapes(name);
    return ref;
}

PropertyRef object_property(Object& o, std::string_view name) {
    if (name == "position") return vec3_ref(o.transform.position);
    if (o.type == ObjectType::Camera) {
        if (PropertyRef r = camera_property(o.camera, name)) return r;
    }
    if (name == "rotation") return vec3_ref(o.transform.rotation);
    if (name == "scale") return vec3_ref(o.transform.scale);
    if (name == "pivot") return vec3_ref(o.transform.pivot);
    // 変形 (S6-5): deform.<id>.<名前>。形は作り直さない (描くときに頂点シェーダで掛ける)
    if (constexpr std::string_view kDeform = "deform."; name.substr(0, kDeform.size()) == kDeform) {
        const std::string_view rest = name.substr(kDeform.size());
        const std::size_t dot = rest.find('.');
        if (dot == std::string_view::npos) return {};
        const std::string_view did = rest.substr(0, dot), field = rest.substr(dot + 1);
        for (Deformer& d : o.deforms) {
            if (d.id != did) continue;
            if (d.combines()) return {};  // くり抜き・合体の段に値は無い (動かすのは中の形のほう。M2-46)
            if (d.scatters()) {  // 散布 (M2-49)
                ScatterSettings& s = d.scatter;
                if (field == "size") return vec3_ref(s.size);
                if (field == "count") return scalar_ref(s.count);
                if (field == "density") return scalar_ref(s.density);
                if (field == "spacing") return scalar_ref(s.spacing);
                if (field == "rotation") return vec3_ref(s.rotation);
                if (field == "rotation_random") return vec3_ref(s.rotation_random);
                if (field == "scale_min") return scalar_ref(s.scale_min);
                if (field == "scale_max") return scalar_ref(s.scale_max);
                if (field == "slope") return scalar_ref(s.slope);
                if (field == "align") return scalar_ref(s.align);
                if (field == "lift") return scalar_ref(s.lift);
                return {};
            }
            if (field == "amount") return scalar_ref(d.amount);
            if (field == "base" && d.type != DeformType::Noise) return scalar_ref(d.base);
            if (d.type == DeformType::Bend || d.type == DeformType::Wave) {
                if (field == "direction") return scalar_ref(d.direction);
            }
            if (d.type == DeformType::Wave || d.type == DeformType::Noise) {
                if (field == "wavelength") return scalar_ref(d.wavelength);
                if (field == "phase") return scalar_ref(d.phase);
            }
            if (d.type == DeformType::Noise) {
                if (field == "axes") return vec3_ref(d.axes);
                if (field == "offset") return vec3_ref(d.offset);
            }
            return {};
        }
        return {};
    }
    if (o.type == ObjectType::Shape) {
        // 図形の大きさ・丸みは形を作り直す (図形は 1ms 未満で作れるので「重い」にはしない)
        if (name == "shape.size") return vec3_ref(o.shape.size);
        if (name == "shape.roundness") return scalar_ref(o.shape.roundness);
        // 宝石・水晶 (M2-43)。水晶の群晶は結晶どうしを合わせるので少し掛かるが、数 ms なので同じ扱い
        if (name == "shape.gem.table") return scalar_ref(o.shape.gem.table);
        if (name == "shape.gem.crown") return scalar_ref(o.shape.gem.crown);
        if (name == "shape.gem.girdle") return scalar_ref(o.shape.gem.girdle);
        if (name == "shape.quartz.tip") return scalar_ref(o.shape.quartz.tip);
        if (name == "shape.quartz.irregular") return scalar_ref(o.shape.quartz.irregular);
        if (name == "shape.quartz.spread") return scalar_ref(o.shape.quartz.spread);
        return {};
    }
    if (o.type == ObjectType::Model) {
        // SVG の奥行き・ベベルは形を作り直す (文字と同じく重い)
        if (name == "model.depth") return scalar_ref(o.model.depth, true);
        if (name == "bevel.width") return scalar_ref(o.bevel.width, true);
        if (name == "bevel.depth") return scalar_ref(o.bevel.depth, true);
        return {};
    }
    if (o.type == ObjectType::Volume) {  // 煙・雲 (M2-55)
        VolumeProps& c = o.volume;
        if (name == "volume.size") return vec3_ref(c.size);
        if (name == "volume.color") return vec3_ref(c.color);
        if (name == "volume.glow_color") return vec3_ref(c.glow_color);
        if (name == "volume.noise_speed") return vec3_ref(c.noise_speed);
        if (name == "volume.density") return scalar_ref(c.density);
        if (name == "volume.edge") return scalar_ref(c.edge);
        if (name == "volume.noise") return scalar_ref(c.noise);
        if (name == "volume.noise_size") return scalar_ref(c.noise_size);
        if (name == "volume.puff") return scalar_ref(c.puff);
        if (name == "volume.noise_change") return scalar_ref(c.noise_change);
        if (name == "volume.light") return scalar_ref(c.light);
        if (name == "volume.anisotropy") return scalar_ref(c.anisotropy);
        if (name == "volume.ambient") return scalar_ref(c.ambient);
        if (name == "volume.shadow") return scalar_ref(c.shadow);
        if (name == "volume.glow") return scalar_ref(c.glow);
    }
    if (o.type == ObjectType::Motes) {  // 空気中の浮遊物 (M2-56)
        MotesProps& c = o.motes;
        if (name == "motes.size") return vec3_ref(c.size);
        if (name == "motes.edge") return scalar_ref(c.edge);
        if (name == "motes.count") return scalar_ref(c.count);
        if (name == "motes.mote_size") return scalar_ref(c.mote_size);
        if (name == "motes.size_random") return scalar_ref(c.size_random);
        if (name == "motes.color") return vec3_ref(c.color);
        if (name == "motes.opacity") return scalar_ref(c.opacity);
        if (name == "motes.soft") return scalar_ref(c.soft);
        if (name == "motes.flow") return vec3_ref(c.flow);
        if (name == "motes.flow_random") return scalar_ref(c.flow_random);
        if (name == "motes.sway") return scalar_ref(c.sway);
        if (name == "motes.sway_speed") return scalar_ref(c.sway_speed);
        if (name == "motes.twinkle") return scalar_ref(c.twinkle);
        if (name == "motes.twinkle_speed") return scalar_ref(c.twinkle_speed);
        if (name == "motes.light") return scalar_ref(c.light);
        if (name == "motes.anisotropy") return scalar_ref(c.anisotropy);
        if (name == "motes.ambient") return scalar_ref(c.ambient);
        if (name == "motes.glow_color") return vec3_ref(c.glow_color);
        if (name == "motes.glow") return scalar_ref(c.glow);
        return {};
    }
    if (o.type == ObjectType::Light) {
        LightProps& l = o.light;
        if (name == "light.color") return vec3_ref(l.color);
        if (name == "light.intensity") return scalar_ref(l.intensity);
        if (name == "light.cone") return scalar_ref(l.cone);
        if (name == "light.feather") return scalar_ref(l.feather);
        if (name == "light.width") return scalar_ref(l.width);
        if (name == "light.height") return scalar_ref(l.height);
        if (name == "light.radius") return scalar_ref(l.radius);
        if (name == "light.falloff_distance") return scalar_ref(l.falloff_distance);
        if (name == "light.shadow_darkness") return scalar_ref(l.shadow_darkness);
        if (name == "light.shadow_diffusion") return scalar_ref(l.shadow_diffusion);
        if (name == "light.caustics") return scalar_ref(l.caustics);
        if (name == "light.fog") return scalar_ref(l.fog);
        if (name == "light.target") return vec3_ref(l.target);
        return {};
    }
    if (o.type == ObjectType::Revolve) {
        // 回す角度は形を作り直す (S6-3)
        if (name == "revolve.angle") return scalar_ref(o.revolve.angle, true);
        return {};
    }
    if (o.type == ObjectType::Sweep) {
        // スイープの値は形を作り直す (S6-4)
        SweepProps& w = o.sweep;
        if (name == "sweep.start") return scalar_ref(w.start, true);
        if (name == "sweep.end") return scalar_ref(w.end, true);
        if (name == "sweep.twist") return scalar_ref(w.twist, true);
        if (name == "sweep.scale") return scalar_ref(w.scale, true);
        if (name == "sweep.radius") return scalar_ref(w.radius, true);  // 円の断面の半径 (M2-7)
        if (name == "sweep.depth") return scalar_ref(w.depth, true);    // 奥行き (12/22 螺旋)
        if (name == "sweep.turns") return scalar_ref(w.turns, true);    // 巻き数
        if (name == "sweep.coil_start") return scalar_ref(w.coil_start, true);  // 巻く半径 (M2-16)
        if (name == "sweep.coil_end") return scalar_ref(w.coil_end, true);
        if (name == "sweep.coil_start_range") return scalar_ref(w.coil_start_range, true);
        if (name == "sweep.coil_end_range") return scalar_ref(w.coil_end_range, true);
        return {};
    }
    if (o.type == ObjectType::Extrude) {
        // 押し出しの値は形を作り直す (文字と同じく重い)。ベベル・縁取りの幅は下の文字と同じもの
        ExtrudeProps& e = o.extrude;
        if (name == "extrude.size") return make_ref(true, {&e.size.x, &e.size.y, &e.size.z});
        if (name == "extrude.inner") return scalar_ref(e.inner, true);
        if (name == "extrude.corner") return scalar_ref(e.corner, true);
        if (name == "extrude.frame") return scalar_ref(e.frame, true);
    } else if (o.type != ObjectType::Text) {
        return {};
    } else {
        if (name == "text.size") return scalar_ref(o.text.size, true);
        if (name == "text.depth") return scalar_ref(o.text.depth, true);
        if (name == "text.letter_spacing") return scalar_ref(o.text.letter_spacing, true);
        if (name == "text.line_spacing") return scalar_ref(o.text.line_spacing, true);
        if (name == "text.string" && is_scene_text(o)) {  // どの文字列を出すか (M2-80)。間の値は無い
            PropertyRef ref = scalar_ref(o.text.string_index, true);
            ref.info.hold_only = true;
            return ref;
        }
        if (name == "pieces.merge") return scalar_ref(o.pieces.merge, true);  // 文字分解 (M2-84)
        // 文字ごとのカーニング (M2-10): kern.<id> = (横, 縦)。形を作り直す
        if (constexpr std::string_view kKern = "kern."; name.substr(0, kKern.size()) == kKern) {
            const std::string_view kid = name.substr(kKern.size());
            for (LetterKern& l : o.kerning.letters) {
                if (l.id == kid) return make_ref(true, {&l.x, &l.y});
            }
            return {};
        }
    }
    if (name == "bevel.width") return scalar_ref(o.bevel.width, true);
    if (name == "bevel.depth") return scalar_ref(o.bevel.depth, true);
    // borders.<番号>.<名前>
    if (constexpr std::string_view kBorders = "borders."; name.starts_with(kBorders)) {
        const std::string_view rest = name.substr(kBorders.size());
        const std::size_t dot = rest.find('.');
        if (dot == std::string_view::npos || dot == 0) return {};
        std::size_t index = 0;
        for (const char c : rest.substr(0, dot)) {
            if (c < '0' || c > '9' || index > 1000) return {};
            index = index * 10 + static_cast<std::size_t>(c - '0');
        }
        if (index >= o.borders.size()) return {};
        Border& b = o.borders[index];
        const std::string_view field = rest.substr(dot + 1);
        if (field == "width") return scalar_ref(b.width, true);
        if (is_scene_text(o)) return border_property(b, field);
    }
    // シーンの文字の見た目 (M2-80): look.<名前> (text_style_fields.hpp の表)
    if (constexpr std::string_view kLook = "look."; is_scene_text(o) && name.starts_with(kLook)) {
        PropertyRef ref;
        with_keyable_style_field(o.style, name.substr(kLook.size()), [&](auto& value) { ref = shader_ref(value); });
        return ref;
    }
    return {};
}

// カメラのオブジェクトの値 (M2-1。名前は版 5 までの cameras[] と同じなので、キー・コントロールはそのまま)
PropertyRef camera_property(CameraProps& c, std::string_view name) {
    if (name == "target") return vec3_ref(c.target);
    if (name == "fov") return scalar_ref(c.fov);
    if (name == "roll") return scalar_ref(c.roll);
    if (name == "focus") return scalar_ref(c.focus);
    if (name == "aperture") return scalar_ref(c.aperture);
    if (name == "focus_range") return scalar_ref(c.focus_range);
    if (name == "focus_falloff") return scalar_ref(c.focus_falloff);
    if (name == "focus_offset") return scalar_ref(c.focus_offset);
    if (name == "pull") return scalar_ref(c.pull);
    if (name == "pull_focus") return scalar_ref(c.pull_focus);
    if (name == "f_stop") return scalar_ref(c.f_stop);
    if (name == "blur_max") return scalar_ref(c.blur_max);
    if (name == "blur_near") return scalar_ref(c.blur_near);
    if (name == "blade_rotation") return scalar_ref(c.blade_rotation);
    if (name == "blade_round") return scalar_ref(c.blade_round);
    if (name == "bokeh_aspect") return scalar_ref(c.bokeh_aspect);
    if (name == "bokeh_rim") return scalar_ref(c.bokeh_rim);
    return {};
}

PropertyRef material_property(Material& m, std::string_view name) {
    if (name == "base_color") return vec3_ref(m.base_color);
    if (name == "emission") return vec3_ref(m.emission);
    if (name == "metallic") return scalar_ref(m.metallic);
    if (name == "roughness") return scalar_ref(m.roughness);
    // 版 5 (M1-1) で足した項目
    if (name == "opacity") return scalar_ref(m.opacity);
    if (name == "specular") return scalar_ref(m.specular);
    if (name == "ior") return scalar_ref(m.ior);
    if (name == "transmission") return scalar_ref(m.transmission);
    if (name == "refraction") return scalar_ref(m.refraction);
    if (name == "dispersion") return scalar_ref(m.dispersion);
    if (name == "thickness") return scalar_ref(m.thickness);
    if (name == "see_through") return scalar_ref(m.see_through);
    if (name == "iridescence") return scalar_ref(m.iridescence);
    if (name == "film_thickness") return scalar_ref(m.film_thickness);
    if (name == "alpha_cutoff") return scalar_ref(m.alpha_cutoff);
    if (name == "emission_strength") return scalar_ref(m.emission_strength);
    if (name == "emission_edge") return scalar_ref(m.emission_edge);
    if (name == "normal_scale") return scalar_ref(m.normal_scale);
    if (name == "height_scale") return scalar_ref(m.height_scale);
    if (name == "occlusion") return scalar_ref(m.occlusion);
    // シェーダーの種類の値 (M2-26)
    for (std::size_t i = 0; i < kShaderTypeNames.size(); ++i) {
        const std::string_view type = kShaderTypeNames[i];
        if (name.size() <= type.size() || name.substr(0, type.size()) != type || name[type.size()] != '.') continue;
        PropertyRef ref;
        for_each_shader_field(m, static_cast<ShaderType>(i), [&](std::string_view key, auto& value) {
            if (key == name.substr(type.size() + 1)) ref = shader_ref(value);
        });
        return ref;
    }
    // 画像 (M1-5): tex.<スロット>.offset など。流れる模様は offset にキーを打つ
    if (constexpr std::string_view kTex = "tex."; name.substr(0, kTex.size()) == kTex) {
        const std::string_view rest = name.substr(kTex.size());
        const std::size_t dot = rest.find('.');
        if (dot == std::string_view::npos) return {};
        const std::string_view prop = rest.substr(dot + 1);
        for (std::size_t i = 0; i < m.textures.size(); ++i) {
            if (texture_key(static_cast<TextureKind>(i)) != rest.substr(0, dot)) continue;
            TextureSlot& t = m.textures[i];
            if (prop == "offset") return make_ref(false, {&t.offset_x, &t.offset_y});
            if (prop == "scale") return make_ref(false, {&t.scale_x, &t.scale_y});
            if (prop == "rotation") return scalar_ref(t.rotation);
            if (prop == "strength") return scalar_ref(t.strength);
            return {};
        }
    }
    return {};
}

PropertyRef fog_property(Fog& f, std::string_view name) {
    if (name == "color") return vec3_ref(f.color);
    if (name == "density") return scalar_ref(f.density);
    if (name == "start") return scalar_ref(f.start);
    if (name == "range") return scalar_ref(f.range);
    if (name == "height_base") return scalar_ref(f.height_base);
    if (name == "height_fade") return scalar_ref(f.height_fade);
    if (name == "noise") return scalar_ref(f.noise);
    if (name == "noise_size") return scalar_ref(f.noise_size);
    if (name == "noise_speed") return vec3_ref(f.noise_speed);
    if (name == "noise_change") return scalar_ref(f.noise_change);
    if (name == "light") return scalar_ref(f.light);
    if (name == "anisotropy") return scalar_ref(f.anisotropy);
    if (name == "ambient") return scalar_ref(f.ambient);
    if (name == "glow") return scalar_ref(f.glow);
    return {};
}

PropertyRef effects_property(Effects& fx, std::string_view name) {
    if (name == "exposure") return scalar_ref(fx.exposure);
    if (name == "bloom.intensity") return scalar_ref(fx.bloom.intensity);
    if (name == "bloom.threshold") return scalar_ref(fx.bloom.threshold);
    if (name == "bloom.scatter") return scalar_ref(fx.bloom.scatter);
    if (name == "glint.intensity") return scalar_ref(fx.glint.intensity);
    if (name == "glint.threshold") return scalar_ref(fx.glint.threshold);
    if (name == "glint.angle") return scalar_ref(fx.glint.angle);
    if (name == "glint.length") return scalar_ref(fx.glint.length);
    if (name == "glint.spacing") return scalar_ref(fx.glint.spacing);
    if (name == "ao.strength") return scalar_ref(fx.ao.strength);
    if (name == "ao.radius") return scalar_ref(fx.ao.radius);
    return {};
}

PropertyRef text_animator_property(TextAnimator& a, std::string_view name) {
    if (name == "position") return vec3_ref(a.position);
    if (name == "rotation") return vec3_ref(a.rotation);
    if (name == "scale") return scalar_ref(a.scale);
    if (name == "opacity") return scalar_ref(a.opacity);
    if (name == "pivot") return vec3_ref(a.pivot);
    if (name == "delay") return scalar_ref(a.delay);
    if (name == "start") return scalar_ref(a.start);
    if (name == "duration") return scalar_ref(a.duration);
    if (name == "overlap") return scalar_ref(a.overlap);
    if (name == "bend") return scalar_ref(a.bend);
    if (name == "bend_direction") return scalar_ref(a.bend_direction);
    if (name == "arc_rotate") return scalar_ref(a.arc_rotate);
    if (name == "wiggle_speed") return scalar_ref(a.wiggle_speed);
    if (name == "wiggle_correlation") return scalar_ref(a.wiggle_correlation);
    if (name == "wiggle_scale") return scalar_ref(a.wiggle_scale);
    if (name == "wave_length") return scalar_ref(a.wave_length);
    if (name == "scatter_opacity") return scalar_ref(a.scatter_opacity);
    if (name == "range_start") return scalar_ref(a.range_start);
    if (name == "range_end") return scalar_ref(a.range_end);
    if (name == "range_offset") return scalar_ref(a.range_offset);
    if (name == "type_speed") return scalar_ref(a.type_speed);
    return {};
}

}  // namespace

PropertyRef find_property(Scene& scene, std::string_view target) { return find_property(scene, target, nullptr); }

PropertyRef find_property(Scene& scene, std::string_view target, const SceneIds* ids) {
    const std::size_t dot = target.find('.');
    if (dot == std::string_view::npos || dot == 0) return {};
    const std::string_view id = target.substr(0, dot);
    const std::string_view name = target.substr(dot + 1);
    if (id == "environment") {
        if (name == "intensity") return scalar_ref(scene.environment.intensity);
        if (name == "rotation") return scalar_ref(scene.environment.rotation);
        if (name == "tilt_x") return scalar_ref(scene.environment.adjust.tilt_x);
        if (name == "tilt_z") return scalar_ref(scene.environment.adjust.tilt_z);
        if (name == "reflection") return scalar_ref(scene.environment.adjust.reflection);
        if (name == "diffuse") return scalar_ref(scene.environment.adjust.diffuse);
        if (name == "color") return vec3_ref(scene.environment.adjust.tint);
        if (name == "saturation") return scalar_ref(scene.environment.adjust.saturation);
        if (name == "contrast") return scalar_ref(scene.environment.adjust.contrast);
        if (name == "atmosphere.sun_elevation") return scalar_ref(scene.environment.atmosphere.sky.sun_elevation);
        if (name == "atmosphere.sun_size") return scalar_ref(scene.environment.atmosphere.sky.sun_size);
        if (name == "atmosphere.sun_intensity") return scalar_ref(scene.environment.atmosphere.sun_intensity);
        if (name == "atmosphere.air") return scalar_ref(scene.environment.atmosphere.sky.air);
        if (name == "atmosphere.dust") return scalar_ref(scene.environment.atmosphere.sky.dust);
        if (name == "atmosphere.ozone") return scalar_ref(scene.environment.atmosphere.sky.ozone);
        if (name == "atmosphere.ground") return vec3_ref(scene.environment.atmosphere.sky.ground);
        if (name == "background.blur") return scalar_ref(scene.environment.background.blur);
        if (name == "background.brightness") return scalar_ref(scene.environment.background.brightness);
        if (name == "background.opacity") return scalar_ref(scene.environment.background.opacity);
        return {};
    }
    if (id == "fog") return fog_property(scene.fog, name);
    if (id == "effects") return effects_property(scene.effects, name);
    if (ids) {
        // 表で探す (順に調べるときと同じく オブジェクト → 質感 → 文字アニメ の順)
        if (const std::size_t i = ids->object(id); i < scene.objects.size()) return object_property(scene.objects[i], name);
        if (const std::size_t i = ids->material(id); i < scene.materials.size()) {
            return material_property(scene.materials[i], name);
        }
        if (const std::size_t i = ids->text_animator(id); i < scene.text_animators.size()) {
            return text_animator_property(scene.text_animators[i], name);
        }
        return {};
    }
    for (Object& o : scene.objects) {
        if (o.id == id) return object_property(o, name);
    }
    for (Material& m : scene.materials) {
        if (m.id == id) return material_property(m, name);
    }
    for (TextAnimator& a : scene.text_animators) {
        if (a.id == id) return text_animator_property(a, name);
    }
    return {};
}

PropertyInfo property_info(const Scene& scene, std::string_view target) {
    // 書き込まずに形だけ調べる
    return find_property(const_cast<Scene&>(scene), target).info;
}

std::vector<std::string> list_properties(const Scene& scene) {
    std::vector<std::string> out;
    const auto add = [&](std::string_view id, std::initializer_list<std::string_view> names) {
        for (const std::string_view n : names) {
            std::string t(id);
            t += '.';
            t += n;
            out.push_back(std::move(t));
        }
    };
    add("environment", {"intensity", "rotation", "tilt_x", "tilt_z", "reflection", "diffuse", "color", "saturation", "contrast",
                        "background.blur", "background.brightness", "background.opacity"});
    if (scene.environment.uses_atmosphere()) {
        add("environment", {"atmosphere.sun_elevation", "atmosphere.sun_size", "atmosphere.sun_intensity", "atmosphere.air",
                            "atmosphere.dust", "atmosphere.ozone", "atmosphere.ground"});
    }
    if (scene.fog.enabled) {
        add("fog", {"color", "density", "start", "range", "height_base", "height_fade", "noise", "noise_size", "noise_speed",
                    "noise_change", "light", "anisotropy", "ambient", "glow"});
    }
    add("effects", {"exposure", "bloom.intensity", "bloom.threshold", "bloom.scatter", "glint.intensity",
                    "glint.threshold", "glint.angle", "glint.length", "glint.spacing", "ao.strength", "ao.radius"});
    for (const Material& m : scene.materials) {
        add(m.id, {"base_color", "emission", "metallic", "roughness", "opacity", "specular", "ior", "transmission", "refraction",
                   "dispersion", "thickness", "see_through", "emission_strength", "emission_edge", "normal_scale", "occlusion",
                   "iridescence", "film_thickness", "alpha_cutoff", "height_scale"});
        // シェーダーの種類の値は、選んでいる種類のものだけ (M2-26)
        for_each_shader_field(m, m.shader, [&](std::string_view key, const auto& value) {
            if (!kShaderKeyable<std::remove_cvref_t<decltype(value)>>) return;
            out.push_back(m.id + "." + std::string(kShaderTypeNames[static_cast<std::size_t>(m.shader)]) + "." + std::string(key));
        });
        for (std::size_t i = 0; i < m.textures.size(); ++i) {
            if (m.textures[i].file.empty()) continue;
            const auto kind = static_cast<TextureKind>(i);
            const std::string p = "tex." + std::string(texture_key(kind)) + ".";
            add(m.id, {p + "offset", p + "scale", p + "rotation"});
            // 法線・AO・高さの強さは質感の項目 (normal_scale・occlusion・height_scale)
            if (kind != TextureKind::Normal && kind != TextureKind::Occlusion && kind != TextureKind::Height) add(m.id, {p + "strength"});
        }
    }
    for (const TextAnimator& a : scene.text_animators) {
        if (a.kind == TextAnimKind::Arc) {
            add(a.id, {"bend", "bend_direction", "arc_rotate", "pivot"});
            continue;
        }
        if (a.kind == TextAnimKind::Wiggle) {
            add(a.id, {"wiggle_speed", "wiggle_correlation", "position", "rotation", "wiggle_scale", "pivot"});
            continue;
        }
        if (a.kind == TextAnimKind::Wave) {
            add(a.id, {"wiggle_speed", "wave_length", "position", "rotation", "wiggle_scale", "pivot"});
            continue;
        }
        if (a.kind == TextAnimKind::Scatter) {
            add(a.id, {"position", "rotation", "wiggle_scale", "scatter_opacity", "pivot"});
            continue;
        }
        if (a.kind == TextAnimKind::Typewriter) {
            add(a.id, {"start", "type_speed"});
            continue;
        }
        if (a.kind == TextAnimKind::Range) add(a.id, {"range_start", "range_end", "range_offset"});
        if (a.kind == TextAnimKind::Entrance) {
            add(a.id, {"start", "duration", "overlap"});
        } else if (a.kind == TextAnimKind::Delay) {
            add(a.id, {"delay"});
        }
        add(a.id, {"position", "rotation", "scale", "opacity", "pivot"});
    }
    for (const Object& o : scene.objects) {
        if (o.type == ObjectType::Camera) {
            // カメラは拡大率を使わない。回転は「注視点を向く」がオフのときの向き (M2-1c)
            add(o.id, {"position", "target", "rotation", "fov", "roll", "focus", "aperture", "focus_range", "focus_falloff",
                       "focus_offset", "pull", "pull_focus", "f_stop", "blur_max", "blur_near",
                       "blade_rotation", "blade_round", "bokeh_aspect", "bokeh_rim"});
            continue;
        }
        add(o.id, {"position", "rotation", "scale", "pivot"});
        for (const Deformer& d : o.deforms) {
            if (d.combines()) continue;
            const std::string p = "deform." + d.id + ".";
            if (d.scatters()) {
                for (const char* n : {"size", "count", "density", "spacing", "rotation", "rotation_random", "scale_min", "scale_max", "slope", "align", "lift"}) {
                    out.push_back(o.id + "." + p + n);
                }
                continue;
            }
            out.push_back(o.id + "." + p + "amount");
            if (d.type != DeformType::Noise) out.push_back(o.id + "." + p + "base");
            if (d.type == DeformType::Bend || d.type == DeformType::Wave) out.push_back(o.id + "." + p + "direction");
            if (d.type == DeformType::Wave || d.type == DeformType::Noise) {
                out.push_back(o.id + "." + p + "wavelength");
                out.push_back(o.id + "." + p + "phase");
            }
            if (d.type == DeformType::Noise) {
                out.push_back(o.id + "." + p + "axes");
                out.push_back(o.id + "." + p + "offset");
            }
        }
        if (o.type == ObjectType::Shape) {
            add(o.id, {"shape.size", "shape.roundness"});
            if (o.shape.kind == BasicShapeKind::Gem) add(o.id, {"shape.gem.table", "shape.gem.crown", "shape.gem.girdle"});
            if (o.shape.kind == BasicShapeKind::Quartz) add(o.id, {"shape.quartz.tip", "shape.quartz.irregular", "shape.quartz.spread"});
        }
        if (o.type == ObjectType::Model) add(o.id, {"model.depth", "bevel.width", "bevel.depth"});
        if (o.type == ObjectType::Revolve) add(o.id, {"revolve.angle"});
        if (o.type == ObjectType::Sweep) {
            add(o.id, {"sweep.start", "sweep.end", "sweep.twist", "sweep.scale", "sweep.radius", "sweep.depth", "sweep.turns",
                       "sweep.coil_start", "sweep.coil_start_range", "sweep.coil_end", "sweep.coil_end_range"});
        }
        if (o.type == ObjectType::Volume) {
            add(o.id, {"volume.size", "volume.color", "volume.density", "volume.edge", "volume.noise", "volume.noise_size",
                       "volume.puff", "volume.noise_speed", "volume.noise_change", "volume.light", "volume.anisotropy",
                       "volume.ambient", "volume.shadow", "volume.glow_color", "volume.glow"});
        }
        if (o.type == ObjectType::Motes) {
            add(o.id, {"motes.size", "motes.edge", "motes.count", "motes.mote_size", "motes.size_random", "motes.color", "motes.opacity",
                       "motes.soft", "motes.flow", "motes.flow_random", "motes.sway", "motes.sway_speed", "motes.twinkle",
                       "motes.twinkle_speed", "motes.light", "motes.anisotropy", "motes.ambient", "motes.glow_color", "motes.glow"});
        }
        if (o.type == ObjectType::Light) {
            add(o.id, {"light.color", "light.intensity", "light.cone", "light.feather", "light.width", "light.height",
                       "light.radius", "light.falloff_distance", "light.shadow_darkness", "light.shadow_diffusion",
                       "light.caustics", "light.fog", "light.target"});
        }
        if (o.type == ObjectType::Extrude) {
            add(o.id, {"extrude.size", "extrude.inner", "extrude.corner", "extrude.frame", "bevel.width", "bevel.depth"});
        } else if (o.type == ObjectType::Text) {
            add(o.id, {"text.size", "text.depth", "text.letter_spacing", "text.line_spacing", "bevel.width", "bevel.depth"});
            for (const LetterKern& l : o.kerning.letters) out.push_back(o.id + ".kern." + l.id);
            if (o.pieces.enabled) add(o.id, {"pieces.merge"});
        } else {
            continue;
        }
        if (o.id == kTextObjectId) continue;  // ダイアログの文字の縁取りは質感の割り当てだけ (太さはダイアログ。M1-10)
        const bool text = is_scene_text(o);
        if (text) add(o.id, {"text.string"});
        for (std::size_t i = 0; i < o.borders.size(); ++i) {
            const std::string p = o.id + ".borders." + std::to_string(i) + ".";
            out.push_back(p + "width");
            if (!text) continue;
            for (const char* n : {"step_back", "thickness", "bevel"}) out.push_back(p + n);
            const BorderStyle& style = o.borders[i].style;
            for_each_border_field(style, [&](std::string_view key, const auto& value) {
                if (!kTextFieldKeyable<decltype(value)>) return;
                // オフのグラデーション・厚みの分割の値は並べない
                if ((key.starts_with("gradient") && !style.gradient) || (key.starts_with("split") && style.splits <= 0)) return;
                out.push_back(p + std::string(key));
            });
        }
        if (text) for_each_keyable_style_field(o.style, [&](const std::string& name, const auto&) { out.push_back(o.id + ".look." + name); });
    }
    return out;
}

//---------------------------------------------------------------------
//	イージング
//---------------------------------------------------------------------
float cubic_bezier(float x1, float y1, float x2, float y2, float t) {
    x1 = std::clamp(x1, 0.0f, 1.0f);
    x2 = std::clamp(x2, 0.0f, 1.0f);
    t = std::clamp(t, 0.0f, 1.0f);
    const auto bez = [](float p1, float p2, float s) {
        const float u = 1.0f - s;
        return 3.0f * u * u * s * p1 + 3.0f * u * s * s * p2 + s * s * s;
    };
    const auto dbez = [](float p1, float p2, float s) {
        const float u = 1.0f - s;
        return 3.0f * u * u * p1 + 6.0f * u * s * (p2 - p1) + 3.0f * s * s * (1.0f - p2);
    };
    // x(s) = t を解く。まずニュートン法、収まらなければ二分法 (x は s について単調増加)
    float s = t;
    for (int i = 0; i < 8; ++i) {
        const float err = bez(x1, x2, s) - t;
        if (std::abs(err) < 1e-6f) return bez(y1, y2, s);
        const float d = dbez(x1, x2, s);
        if (std::abs(d) < 1e-6f) break;
        s -= err / d;
        if (s < 0.0f || s > 1.0f) break;
    }
    float lo = 0.0f, hi = 1.0f;
    s = t;
    for (int i = 0; i < 40; ++i) {
        const float x = bez(x1, x2, s);
        if (std::abs(x - t) < 1e-7f) break;
        if (x < t) lo = s;
        else hi = s;
        s = 0.5f * (lo + hi);
    }
    return bez(y1, y2, s);
}

float apply_ease(Ease ease, float t, const std::array<float, 4>& bezier) {
    if (!std::isfinite(t)) t = 0.0f;
    t = std::clamp(t, 0.0f, 1.0f);
    constexpr float kPi = std::numbers::pi_v<float>;
    constexpr float c1 = 1.70158f;
    constexpr float c2 = c1 * 1.525f;
    constexpr float c3 = c1 + 1.0f;
    switch (ease) {
        case Ease::Linear: return t;
        case Ease::Hold: return t >= 1.0f ? 1.0f : 0.0f;
        case Ease::InQuad: return t * t;
        case Ease::OutQuad: return 1.0f - (1.0f - t) * (1.0f - t);
        case Ease::InOutQuad: return t < 0.5f ? 2.0f * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 2.0f) / 2.0f;
        case Ease::InCubic: return t * t * t;
        case Ease::OutCubic: return 1.0f - std::pow(1.0f - t, 3.0f);
        case Ease::InOutCubic: return t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) / 2.0f;
        case Ease::InSine: return 1.0f - std::cos(t * kPi / 2.0f);
        case Ease::OutSine: return std::sin(t * kPi / 2.0f);
        case Ease::InOutSine: return -(std::cos(kPi * t) - 1.0f) / 2.0f;
        case Ease::InBack: return c3 * t * t * t - c1 * t * t;
        case Ease::OutBack: return 1.0f + c3 * std::pow(t - 1.0f, 3.0f) + c1 * std::pow(t - 1.0f, 2.0f);
        case Ease::InOutBack:
            return t < 0.5f ? (std::pow(2.0f * t, 2.0f) * ((c2 + 1.0f) * 2.0f * t - c2)) / 2.0f
                            : (std::pow(2.0f * t - 2.0f, 2.0f) * ((c2 + 1.0f) * (t * 2.0f - 2.0f) + c2) + 2.0f) / 2.0f;
        case Ease::Bezier: return cubic_bezier(bezier[0], bezier[1], bezier[2], bezier[3], t);
        case Ease::Elastic: return elastic_ease(ElasticShape{}, t);
        case Ease::Bounce: return bounce_ease(BounceShape{}, t);
        case Ease::Count: break;
    }
    return t;
}

namespace {
// 1 区間の 3 次ベジェ。x は区間の中で単調に増える前提 (ハンドルの x を区間に収めてあれば成り立つ)
float bezier_segment(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, float t) {
    const auto at = [](float p0, float p1, float p2, float p3, float s) {
        const float u = 1.0f - s;
        return u * u * u * p0 + 3.0f * u * u * s * p1 + 3.0f * u * s * s * p2 + s * s * s * p3;
    };
    if (x3 - x0 <= 1e-7f) return y3;
    float lo = 0.0f, hi = 1.0f, s = (t - x0) / (x3 - x0);
    for (int i = 0; i < 50; ++i) {
        const float x = at(x0, x1, x2, x3, s);
        if (std::abs(x - t) < 1e-7f) break;
        if (x < t) lo = s;
        else hi = s;
        s = 0.5f * (lo + hi);
    }
    return at(y0, y1, y2, y3, s);
}
}  // namespace

float bezier_curve(const std::array<float, 4>& ends, std::span<const CurvePoint> mids, float t) {
    if (!std::isfinite(t)) t = 0.0f;
    t = std::clamp(t, 0.0f, 1.0f);
    if (mids.empty()) return cubic_bezier(ends[0], ends[1], ends[2], ends[3], t);
    // 点の並び: (0,0) → 中継点 → (1,1)。中継点の x は前の点より右に収める
    struct Anchor {
        float x, y, in_x, in_y, out_x, out_y;
    };
    std::vector<Anchor> a;
    a.reserve(mids.size() + 2);
    a.push_back({0.0f, 0.0f, 0.0f, 0.0f, ends[0], ends[1]});
    for (const CurvePoint& p : mids) {
        const float x = std::clamp(std::isfinite(p.x) ? p.x : 0.5f, a.back().x, 1.0f);
        a.push_back({x, p.y, p.in_x, p.in_y, p.out_x, p.out_y});
    }
    a.push_back({1.0f, 1.0f, ends[2], ends[3], 1.0f, 1.0f});
    std::size_t i = 0;
    while (i + 2 < a.size() && t > a[i + 1].x) ++i;
    const Anchor& p = a[i];
    const Anchor& q = a[i + 1];
    const float x1 = std::clamp(p.out_x, p.x, q.x);
    const float x2 = std::clamp(q.in_x, p.x, q.x);
    return bezier_segment(p.x, p.y, x1, p.out_y, x2, q.in_y, q.x, q.y, t);
}

namespace {
// ばねの揺れ (山から測った時間 u)。山で傾き 0 から始まり、半周期 half ごとに振れ幅が q 倍になる
float elastic_tail(float a, float half, float k, float u) {
    const float w = std::numbers::pi_v<float> / half;
    return 1.0f + a * std::exp(-k * u) * (std::cos(w * u) + k / w * std::sin(w * u));
}
}  // namespace

float elastic_ease(const ElasticShape& shape, float t) {
    if (!std::isfinite(t) || t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    const float peak = std::clamp(std::isfinite(shape.peak) ? shape.peak : 0.15f, kElasticPeakMin, kElasticPeakMax);
    const float decay = std::clamp(std::isfinite(shape.decay) ? shape.decay : 0.4f, 0.0f, 1.0f);
    const float a = std::clamp(std::isfinite(shape.amplitude) ? shape.amplitude : 0.5f, 0.0f, kElasticAmplitudeMax);
    // 山まで: 0 から 1 + a へ (山で傾き 0)
    if (t < peak) return (1.0f + a) * std::sin(std::numbers::pi_v<float> * 0.5f * t / peak);
    // 山から: 揺れながら 1 へ。半周期は山までの時間と同じ。半周期ごとに 0.86 倍 (decay 0) 〜 0.12 倍 (decay 1)
    const float half = peak;
    const float k = (0.15f + 2.0f * decay) / half;
    const float u = t - peak;
    // 1 で 1 ちょうどになるよう、残りのずれを山から 1 までに少しずつ引く
    const float rest = elastic_tail(a, half, k, 1.0f - peak) - 1.0f;
    const float s = u / (1.0f - peak);
    return elastic_tail(a, half, k, u) - rest * s * s;
}

float bounce_ease(const BounceShape& shape, float t) {
    if (!std::isfinite(t) || t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    const float vx = std::clamp(std::isfinite(shape.x) ? shape.x : 0.55f, 0.05f, 0.98f);
    const float vy = std::clamp(std::isfinite(shape.y) ? shape.y : 0.75f, 0.02f, 0.99f);
    // 落ちる (0 → 1) のに t1、高さ h の跳ねは上がり下がりで 2 × t1 × √h。1 回目の谷が (vx, vy) になる t1
    const float h1 = 1.0f - vy;
    const float s1 = std::sqrt(h1);
    const float t1 = vx / (1.0f + s1);
    // 跳ねるたびに高さが r 倍 (√r = e)。全部の時間 t1 × (1 + 2√h1 / (1 - e)) が 1 になる e
    float e = 1.0f - 2.0f * s1 * t1 / std::max(1.0f - t1, 1e-4f);
    e = std::clamp(e, 0.0f, 0.95f);
    const float total = t1 * (1.0f + 2.0f * s1 / (1.0f - e));  // e を収めたときは 1 にならないので時間を合わせる
    float u = t * total;
    if (u < t1) return (u / t1) * (u / t1);
    u -= t1;
    float h = h1;
    for (int n = 0; n < 64 && h > 1e-5f; ++n) {
        const float half = t1 * std::sqrt(h);
        if (u < 2.0f * half) {
            const float x = (u - half) / t1;
            return 1.0f - h + x * x;
        }
        u -= 2.0f * half;
        h *= e * e;
    }
    return 1.0f;
}

float apply_ease_curve(const EaseCurve& c, float t) {
    if (!std::isfinite(t)) t = 0.0f;
    t = std::clamp(t, 0.0f, 1.0f);
    const auto base = [&](float x) {
        switch (c.ease) {
            case Ease::Bezier:
                if (!c.curve.empty()) return bezier_curve(c.bezier, c.curve, x);
                break;
            case Ease::Elastic: return elastic_ease(c.elastic, x);
            case Ease::Bounce: return bounce_ease(c.bounce, x);
            default: break;
        }
        return apply_ease(c.ease, x, c.bezier);
    };
    if (c.reverse && c.ease != Ease::Hold) return 1.0f - base(1.0f - t);
    return base(t);
}

bool sample_track(const Track& track, double time, std::vector<float>& out, bool hold_only) {
    const std::vector<Key>& keys = track.keys;
    if (keys.empty()) return false;
    if (!(time > keys.front().t)) {  // NaN も最初の値
        out = keys.front().v;
        return true;
    }
    if (time >= keys.back().t) {
        out = keys.back().v;
        return true;
    }
    // time を挟む区間 [a, b] (a.t <= time < b.t)
    const auto it = std::upper_bound(keys.begin(), keys.end(), time, [](double t, const Key& k) { return t < k.t; });
    const Key& b = *it;
    const Key& a = *(it - 1);
    const double span = b.t - a.t;
    const float u = span > 0.0 ? static_cast<float>((time - a.t) / span) : 1.0f;
    // 「止める」は次のキーの時間ちょうどで切り替える (時間の丸めの誤差で 1 フレーム遅れないように、割合でなく時間で比べる)
    const float e = hold_only || a.ease == Ease::Hold ? (time >= b.t - kSameTime ? 1.0f : 0.0f) : apply_key_ease(a, u);
    out.resize(a.v.size());
    for (std::size_t i = 0; i < a.v.size(); ++i) {
        const float va = a.v[i];
        const float vb = i < b.v.size() ? b.v[i] : va;
        out[i] = va + (vb - va) * e;
    }
    return true;
}

bool integrate_track(const Track& track, double time, std::vector<double>& out) {
    std::vector<float> value;
    if (!sample_track(track, 0.0, value)) return false;
    out.assign(value.size(), 0.0);
    if (!std::isfinite(time)) return true;
    const double lo = std::min(time, 0.0), hi = std::max(time, 0.0);
    // キーとキーの間ごとに、細かく分けて足す (動き方の曲線がどんな形でもよいように)
    const auto add = [&](double a, double b, int parts) {
        const double step = (b - a) / parts;
        for (int i = 0; i < parts; ++i) {
            sample_track(track, a + (i + 0.5) * step, value);
            for (std::size_t k = 0; k < std::min(out.size(), value.size()); ++k) out[k] += static_cast<double>(value[k]) * step;
        }
    };
    double from = lo;
    for (const Key& key : track.keys) {
        const double to = std::clamp(static_cast<double>(key.t), lo, hi);
        if (to <= from) continue;
        add(from, to, &key == &track.keys.front() ? 1 : 32);  // 最初のキーまでは値が変わらない
        from = to;
    }
    if (hi > from) add(from, hi, 1);
    if (time < 0.0) {
        for (double& v : out) v = -v;
    }
    return true;
}

//---------------------------------------------------------------------
//	その瞬間のシーン
//---------------------------------------------------------------------
namespace {

// 速さの値 target (今は now) で time までに進んだ量。速さにキーがあれば、速さを足していく
// (今の速さ × 時間にすると、速さを変えたときに模様や粒が飛ぶ)。コントロールの値はその瞬間しか分からないので、今の速さ × 時間
void move_by(const Scene& base, double time, const std::string& target, std::initializer_list<float> now, std::initializer_list<float*> to) {
    std::vector<double> sum;
    const auto bound = [&](const Control& c) {
        return std::any_of(c.bindings.begin(), c.bindings.end(), [&](const ControlBinding& b) { return b.target == target; });
    };
    if (std::none_of(base.controls.begin(), base.controls.end(), bound)) {
        for (const Track& t : base.animation) {
            if (t.target == target && t.keys.size() > 1) integrate_track(t, time, sum);
        }
    }
    std::size_t i = 0;
    for (float* f : to) {
        const double v = i < sum.size() ? sum[i] : static_cast<double>(now.begin()[i]) * time;
        *f = std::isfinite(v) ? static_cast<float>(v) : 0.0f;
        ++i;
    }
}
void move_by(const Scene& base, double time, const std::string& target, Vec3 now, Vec3& to) {
    move_by(base, time, target, {now.x, now.y, now.z}, {&to.x, &to.y, &to.z});
}
void move_by(const Scene& base, double time, const std::string& target, float now, float& to) { move_by(base, time, target, {now}, {&to}); }

void move_patterns(Scene& scene, const Scene& base, double time) {
    if (!std::isfinite(time)) return;
    if (Fog& f = scene.fog; f.enabled && f.noise > 0.0f) {
        move_by(base, time, "fog.noise_speed", f.noise_speed, f.noise_moved);
        move_by(base, time, "fog.noise_change", f.noise_change, f.noise_turned);
    }
    for (Object& o : scene.objects) {
        if (VolumeProps& c = o.volume; o.type == ObjectType::Volume && c.noise > 0.0f) {
            move_by(base, time, o.id + ".volume.noise_speed", c.noise_speed, c.noise_moved);
            move_by(base, time, o.id + ".volume.noise_change", c.noise_change, c.noise_turned);
        }
        if (MotesProps& c = o.motes; o.type == ObjectType::Motes) {
            move_by(base, time, o.id + ".motes.flow", c.flow, c.flow_moved);
            move_by(base, time, o.id + ".motes.sway_speed", c.sway_speed, c.sway_turned);
            move_by(base, time, o.id + ".motes.twinkle_speed", c.twinkle_speed, c.twinkle_turned);
        }
    }
}

void write_component(PropertyRef& ref, int index, float value, EvaluateReport& report) {
    if (index < 0 || index >= ref.info.dims || !std::isfinite(value)) return;
    float* dst = ref.components[static_cast<std::size_t>(index)];
    if (ref.info.affects_shape && *dst != value) report.shape_animated = true;
    *dst = value;
}

}  // namespace

namespace {
Scene evaluate_into(Scene scene, const Scene& base, double time, std::span<const float> controls,
                    EvaluateReport* report_out) {
    EvaluateReport report;
    std::vector<float> value;
    // id の表は base から 1 回だけ作る (写しの scene も並びは同じ)。トラックごとに全部を調べると数の 2 乗になる
    const bool many = base.animation.size() + base.controls.size() > 4;
    const std::optional<SceneIds> ids = many ? std::optional<SceneIds>(std::in_place, base) : std::nullopt;
    const SceneIds* idp = ids ? &*ids : nullptr;
    for (const Track& track : base.animation) {
        PropertyRef ref = find_property(scene, track.target, idp);
        if (!ref) {
            ++report.unknown_targets;
            continue;
        }
        if (!sample_track(track, time, value, ref.info.hold_only)) continue;
        const int n = std::min(ref.info.dims, static_cast<int>(value.size()));
        for (int i = 0; i < n; ++i) write_component(ref, i, value[static_cast<std::size_t>(i)], report);
    }
    for (std::size_t c = 0; c < base.controls.size(); ++c) {
        const Control& control = base.controls[c];
        float v = c < controls.size() && std::isfinite(controls[c]) ? controls[c] : control.default_value;
        const float lo = std::min(control.min, control.max);
        const float hi = std::max(control.min, control.max);
        v = std::clamp(v, lo, hi);
        for (const ControlBinding& bind : control.bindings) {
            PropertyRef ref = find_property(scene, bind.target, idp);
            if (!ref) {
                ++report.unknown_targets;
                continue;
            }
            write_component(ref, bind.index, bind.offset + bind.scale * v, report);
        }
    }
    for (Object& o : scene.objects) o.in_range = object_in_range(o, time);  // 出す範囲 (M2-5)
    move_patterns(scene, base, time);  // 霧・煙の模様 (M2-54・M2-55)
    aim_lights(scene);  // 注視点を向けるライトは、動いた位置・注視点から向きを決める (M2-3)
    if (report_out) *report_out = report;
    return scene;
}
}  // namespace

Scene evaluate(const Scene& base, double time, std::span<const float> controls, EvaluateReport* report_out) {
    return evaluate_into(base, base, time, controls, report_out);
}

Scene evaluate_frame(const Scene& base, double time, std::span<const float> controls, EvaluateReport* report_out) {
    return evaluate_into(copy_without_animation(base), base, time, controls, report_out);
}

double scene_time(TimeMode mode, double object_time, double offset, double speed_percent, double direct_time,
                  double duration) {
    if (mode == TimeMode::Direct) return std::isfinite(direct_time) ? direct_time : 0.0;
    double t = offset + object_time * speed_percent / 100.0;
    if (!std::isfinite(t)) return 0.0;
    if (mode == TimeMode::Loop && duration > 0.0) {
        t = std::fmod(t, duration);
        if (t < 0.0) t += duration;
    }
    return t;
}

}  // namespace scene3d
