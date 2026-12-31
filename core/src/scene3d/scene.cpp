#include "scene3d/scene.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>

#include "scene3d/animation.hpp"
#include "scene3d/text_anim_edit.hpp"
#include "text3d/surface_shader.hpp"

namespace scene3d {

namespace {
constexpr std::string_view kEaseNames[] = {
    "linear", "hold",  "inQuad", "outQuad", "inOutQuad", "inCubic", "outCubic", "inOutCubic",
    "inSine", "outSine", "inOutSine", "inBack", "outBack", "inOutBack", "bezier", "elastic", "bounce",
};
static_assert(std::size(kEaseNames) == static_cast<std::size_t>(Ease::Count));

template <class T>
const T* find_by_id(const std::vector<T>& list, std::string_view id) {
    for (const T& item : list) {
        if (item.id == id) return &item;
    }
    return nullptr;
}
}  // namespace

text3d::Atmosphere Environment::sky() const {
    text3d::Atmosphere a = text3d::sanitized(atmosphere.sky);
    a.ground = text3d::srgb_to_linear(a.ground);
    return a;
}

std::string_view ease_name(Ease e) {
    const auto i = static_cast<std::size_t>(e);
    return i < std::size(kEaseNames) ? kEaseNames[i] : kEaseNames[0];
}

std::optional<Ease> ease_from_name(std::string_view name) {
    for (std::size_t i = 0; i < std::size(kEaseNames); ++i) {
        if (kEaseNames[i] == name) return static_cast<Ease>(i);
    }
    return std::nullopt;
}

namespace {
bool transform_is_rest(const text3d::AnimTransform& t) {
    return t.position.x == 0.0f && t.position.y == 0.0f && t.position.z == 0.0f && t.rotation_deg.x == 0.0f &&
           t.rotation_deg.y == 0.0f && t.rotation_deg.z == 0.0f && t.scale.x == 1.0f && t.scale.y == 1.0f &&
           t.scale.z == 1.0f && t.opacity >= 1.0f;
}
bool range_at_rest(const text3d::TextAnimParams& p, float progress) {
    return p.direction == text3d::AnimDirection::In ? progress >= 1.0f : progress <= 0.0f;
}
}  // namespace

bool text_anim_at_rest(const TextAnimation& a) {
    if (a.enabled && a.active && !range_at_rest(a.params, a.progress)) return false;
    for (const TextAnimLayer& l : a.layers) {
        if (l.arc) {
            if (!text3d::arc_at_rest(l.arc_params)) return false;
        } else if (l.range) {
            if (!text3d::range_at_rest(l.range_params)) return false;
        } else if (l.delay) {
            for (const text3d::AnimTransform& t : l.by_rank) {
                if (!transform_is_rest(t)) return false;
            }
        } else if (!range_at_rest(l.params, l.progress)) {
            return false;
        }
    }
    return true;
}

bool text_anim_per_glyph(const TextAnimation& a) {
    if (a.enabled && a.params.unit != text3d::AnimUnit::Whole) return true;
    for (const TextAnimLayer& l : a.layers) {
        if (l.arc) return true;
        const text3d::AnimUnit unit = l.range ? l.range_params.unit : l.delay ? l.delay_params.unit : l.params.unit;
        if (unit != text3d::AnimUnit::Whole) return true;
    }
    return false;
}

TextAnimator make_text_animator(TextAnimKind kind, std::string id) {
    TextAnimator a;
    a.id = std::move(id);
    a.kind = kind;
    if (kind == TextAnimKind::Entrance) {
        a.name = "登場・退場";
        a.position = {0.0f, 0.0f, -300.0f};
        a.rotation = {0.0f, 90.0f, 0.0f};
        a.scale = 0.0f;
    } else if (kind == TextAnimKind::Arc) {
        a.name = "弧に並べる";
    } else if (kind == TextAnimKind::Wiggle) {
        a.name = "ゆらぎ";
        a.unit = text3d::AnimUnit::Characters;
        a.position = {6.0f, 6.0f, 0.0f};
        a.rotation = {0.0f, 0.0f, 8.0f};
    } else if (kind == TextAnimKind::Wave) {
        a.name = "波";
        a.unit = text3d::AnimUnit::Characters;
        a.wiggle_speed = 1.0f;
        a.position = {0.0f, 24.0f, 0.0f};
    } else if (kind == TextAnimKind::Scatter) {
        a.name = "ばらつき";
        a.unit = text3d::AnimUnit::Characters;
        a.position = {80.0f, 60.0f, 0.0f};
        a.rotation = {0.0f, 0.0f, 20.0f};
    } else if (kind == TextAnimKind::Range) {
        a.name = "範囲";
        a.range_end = 30.0f;
        a.position = {0.0f, -40.0f, 0.0f};
        a.scale = 130.0f;
    } else if (kind == TextAnimKind::Typewriter) {
        a.name = "タイプライター";
    } else {
        a.name = "ディレイ";
    }
    return a;
}

const Material* find_material(const Scene& scene, std::string_view id) { return find_by_id(scene.materials, id); }
const Object* find_object(const Scene& scene, std::string_view id) { return find_by_id(scene.objects, id); }

ProfileParams profile_params(const ExtrudeProps& e) {
    ProfileParams p;
    p.kind = e.kind;
    p.width = e.size.x;
    p.height = e.size.y;
    p.sides = e.sides;
    p.inner = e.inner;
    p.corner = e.corner;
    p.frame = e.frame;
    if (e.kind == ProfileKind::Path) p.path = e.path;
    return p;
}

Scene copy_without_animation(const Scene& scene) {
    Scene out;
    out.settings = scene.settings;
    out.materials = scene.materials;
    out.objects = scene.objects;
    out.active_camera = scene.active_camera;
    out.environment = scene.environment;
    out.fog = scene.fog;
    out.effects = scene.effects;
    out.render = scene.render;
    // animation は写さない
    out.controls = scene.controls;
    out.text_animators = scene.text_animators;
    out.next_id = scene.next_id;
    return out;
}

SceneIds::SceneIds(const Scene& scene) {
    const auto fill = [](Map& m, const auto& list) {
        m.reserve(list.size());
        for (std::size_t i = 0; i < list.size(); ++i) m.emplace(std::string_view(list[i].id), i);  // 先のものを残す
    };
    fill(objects_, scene.objects);
    fill(materials_, scene.materials);
    fill(animators_, scene.text_animators);
}

const Object* find_object(const Scene& scene, std::string_view id, const SceneIds* ids) {
    if (!ids) return find_object(scene, id);
    const std::size_t i = ids->object(id);
    return i < scene.objects.size() ? &scene.objects[i] : nullptr;
}

const Material* find_material(const Scene& scene, std::string_view id, const SceneIds* ids) {
    if (!ids) return find_material(scene, id);
    const std::size_t i = ids->material(id);
    return i < scene.materials.size() ? &scene.materials[i] : nullptr;
}

const Object* active_camera_object(const Scene& scene) {
    // 描画カメラ。出す範囲の外 (M2-5) なら、範囲の中のカメラの先頭 (AE のカメラのレイヤーを切って切り替えるように)。
    // どれも範囲の外なら描画カメラのまま
    const Object* first = nullptr;
    const Object* active = nullptr;
    const Object* first_in = nullptr;
    for (const Object& o : scene.objects) {
        if (o.type != ObjectType::Camera) continue;
        if (o.id == scene.active_camera) active = &o;
        if (!first) first = &o;
        if (!first_in && o.in_range) first_in = &o;
    }
    const Object* chosen = active ? active : first;
    if (chosen && !chosen->in_range && first_in) return first_in;
    return chosen;
}

bool object_in_range(const Object& object, double time) {
    const double in = object.time_in;
    if (std::isfinite(in) && time < in - same_time_width(in)) return false;  // 時間が NaN なら出す
    if (std::isfinite(object.time_out) && object.time_out >= 0.0f && time_reached(time, static_cast<double>(object.time_out))) {
        return false;
    }
    return true;
}

Object* active_camera_object(Scene& scene) {
    return const_cast<Object*>(active_camera_object(static_cast<const Scene&>(scene)));
}

// シェーダーの種類 (M2-26): 種類の値を入れ、その種類で使わない項目は効かない値にする (UI では薄く出す)
static void resolve_shader(const Material& m, text3d::PbrMaterial& p) {
    p.shader = m.shader;
    const auto finite = [](float v, float lo, float hi, float def) { return std::isfinite(v) ? std::clamp(v, lo, hi) : def; };
    const auto unit = [&](float v) { return finite(v, 0.0f, 1.0f, 0.0f); };
    const auto radians = [&](float deg) { return std::fmod(finite(deg, -1e6f, 1e6f, 0.0f), 360.0f) * (3.14159265358979f / 180.0f); };
    switch (m.shader) {
        case ShaderType::Standard:
        case ShaderType::Flat: break;
        case ShaderType::Clearcoat:
            p.shader_color = m.clearcoat.color;
            p.shader_params = {unit(m.clearcoat.strength), unit(m.clearcoat.roughness), 0.0f, 0.0f};
            break;
        case ShaderType::Hairline:
            p.shader_color = {static_cast<float>(m.hairline.shape), 0.0f, 0.0f};  // 色は無いので、筋の形を入れる
            p.shader_params = {unit(m.hairline.anisotropy),
                               m.hairline.shape == text3d::HairlineShape::Straight ? radians(m.hairline.angle) : 0.0f,
                               unit(m.hairline.streak), finite(m.hairline.size, 0.1f, 10000.0f, 2.0f)};
            break;
        case ShaderType::Glitter:
            p.shader_color = m.glitter.color;
            p.shader_params = {unit(m.glitter.density), finite(m.glitter.size, 0.1f, 10000.0f, 6.0f),
                               finite(m.glitter.strength, 0.0f, 100.0f, 0.0f), unit(m.glitter.spread)};
            break;
        case ShaderType::Velvet:
            p.shader_color = m.velvet.color;
            p.shader_params = {finite(m.velvet.strength, 0.0f, 100.0f, 0.0f), finite(m.velvet.roughness, 0.0f, 1.0f, 0.4f), 0.0f, 0.0f};
            break;
        case ShaderType::Subsurface:
            p.shader_color = m.subsurface.color;
            p.shader_params = {unit(m.subsurface.strength), unit(m.subsurface.spread), finite(m.subsurface.through, 0.0f, 100.0f, 0.0f), 0.0f};
            break;
        case ShaderType::Fresnel:
            p.shader_color = m.fresnel.color * finite(m.fresnel.brightness, 0.0f, 1000.0f, 1.0f);
            p.shader_params = {unit(m.fresnel.strength), finite(m.fresnel.power, 0.01f, 100.0f, 3.0f), 0.0f, 0.0f};
            break;
        case ShaderType::Toon:
            p.shader_color = m.toon.shadow_color;
            p.shader_params = {static_cast<float>(std::clamp(m.toon.steps, text3d::kMinToonSteps, text3d::kMaxToonSteps)),
                               finite(m.toon.border, 0.001f, 1000.0f, 0.5f), unit(m.toon.softness), unit(m.toon.highlight)};
            break;
        case ShaderType::Halftone:
            p.shader_color = m.halftone.color;
            p.shader_params = {finite(m.halftone.size, 1.0f, 10000.0f, 12.0f), radians(m.halftone.angle),
                               finite(m.halftone.border, 0.001f, 1000.0f, 1.0f), unit(m.halftone.highlight)};
            break;
    }
    const text3d::ShaderUses uses = text3d::shader_uses(m.shader);
    if (!uses.metallic) p.metallic = 0.0f;
    if (!uses.transmission) p.transmission = p.see_through = p.thickness = 0.0f;
    if (!uses.iridescence) p.iridescence = 0.0f;
}

text3d::PbrMaterial resolve_material(const Material& m) {
    text3d::PbrMaterial p;
    p.base_color = m.base_color;
    p.metallic = m.metallic;
    p.roughness = m.roughness;
    p.emission = m.emission * m.emission_strength;
    p.transmission = m.transmission;
    p.ior = m.ior;
    p.dispersion = m.dispersion;
    p.see_through = m.see_through;
    p.iridescence = m.iridescence;
    p.film_thickness = m.film_thickness;
    // M1-2: 透明の扱い・両面・スペキュラー・屈折の強さ
    p.opacity = m.opacity;
    p.specular = m.specular;
    p.refraction = m.refraction;
    p.thickness = m.thickness;  // M1-6
    p.emission_edge = m.emission_edge;  // M1-8
    p.alpha_mode = m.alpha_mode;
    p.alpha_cutoff = m.alpha_cutoff;
    p.double_sided = m.double_sided;
    p.projection = m.projection;
    resolve_shader(m, p);
    // 不透明度が画素ごとに変わるか (基本色の画像のαも不透明度に掛ける)
    p.alpha_image = m.alpha_mode != AlphaMode::Opaque &&
                    (m.texture(TextureKind::Opacity).active() || m.texture(TextureKind::BaseColor).active());
    return p;
}

std::string_view texture_key(TextureKind kind) {
    switch (kind) {
        case TextureKind::BaseColor: return "base_color";
        case TextureKind::Metallic: return "metallic";
        case TextureKind::Roughness: return "roughness";
        case TextureKind::MetallicRoughness: return "metallic_roughness";
        case TextureKind::Normal: return "normal";
        case TextureKind::Occlusion: return "occlusion";
        case TextureKind::Emission: return "emission";
        case TextureKind::Opacity: return "opacity";
        case TextureKind::Height: return "height";
    }
    return {};
}

std::string_view texture_label(TextureKind kind) {
    switch (kind) {
        case TextureKind::BaseColor: return "基本色";
        case TextureKind::Metallic: return "金属感";
        case TextureKind::Roughness: return "粗さ";
        case TextureKind::MetallicRoughness: return "金属感・粗さ";
        case TextureKind::Normal: return "法線";
        case TextureKind::Occlusion: return "AO";
        case TextureKind::Emission: return "発光";
        case TextureKind::Opacity: return "不透明度";
        case TextureKind::Height: return "高さ";
    }
    return {};
}

bool has_textures(const Material& m) {
    return std::any_of(m.textures.begin(), m.textures.end(), [](const TextureSlot& t) { return t.active(); });
}

text3d::TextureMaps resolve_texture_maps(const Material& m) {
    text3d::TextureMaps out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        const TextureSlot& t = m.textures[i];
        text3d::TextureMap& map = out[i];
        map.on = t.active();
        if (!map.on) continue;
        map.uv = text3d::texture_uv_matrix({{t.scale_x, t.scale_y}, {t.offset_x, t.offset_y}, t.rotation});
        const auto kind = static_cast<TextureKind>(i);
        if (kind == TextureKind::Normal) {
            map.strength = std::isfinite(m.normal_scale) ? m.normal_scale : 1.0f;
        } else {
            const float s = kind == TextureKind::Occlusion ? m.occlusion : kind == TextureKind::Height ? m.height_scale : t.strength;
            map.strength = std::isfinite(s) ? std::clamp(s, 0.0f, 1.0f) : 1.0f;
        }
        map.channel = std::clamp(t.channel, 0, 3);
        map.invert = t.invert;
        map.wrap = t.wrap;
        map.relief = kind == TextureKind::Height && m.relief;
    }
    return out;
}

DofProps new_camera_dof() {
    DofProps d;
    d.dof = false;
    d.focus_target = FocusTarget::LookAt;
    d.blur_mode = BlurMode::Lens;
    return d;
}

Object default_camera_object(std::string id) {
    Object cam;
    cam.id = std::move(id);
    cam.name = "カメラ";
    cam.type = ObjectType::Camera;
    cam.transform.position = Camera{}.position;
    static_cast<DofProps&>(cam.camera) = new_camera_dof();
    return cam;
}

Scene make_default_scene(const Settings& settings) {
    Scene s;
    s.settings = settings;
    Material gold;
    gold.id = "m1";
    gold.name = "金";
    apply_preset_values(gold, text3d::MaterialPreset::Gold);
    s.materials.push_back(gold);

    Object text;
    text.id = "o1";
    text.name = "文字";
    text.type = ObjectType::Text;
    text.text.string = "3D";
    text.text.size = static_cast<float>(settings.height) * 0.25f;
    text.text.depth = text.text.size * 0.2f;
    text.bevel.width = text.text.size * 0.03f;
    text.bevel.depth = text.bevel.width;
    text.materials.front = "m1";
    s.objects.push_back(text);

    s.objects.push_back(default_camera_object("c1"));
    s.active_camera = "c1";
    s.next_id = 2;
    return s;
}

Scene make_default_stage(const Settings& settings) {
    Scene s;
    s.settings = settings;
    s.objects.push_back(default_camera_object("c1"));
    s.active_camera = "c1";
    s.next_id = 2;
    return s;
}

Scene make_new_scene(const Settings& settings) {
    Scene s = make_default_stage(settings);
    s.render.preview.crystal = CrystalQuality::Standard;
    s.render.final.crystal = CrystalQuality::High;
    s.render.preview.reflection = ReflectionQuality::Standard;
    s.render.final.reflection = ReflectionQuality::High;
    s.render.final.fog = FogQuality::High;
    return s;
}

std::string make_unique_id(Scene& scene, std::string_view prefix) {
    std::set<std::string> used;
    for (const auto& m : scene.materials) used.insert(m.id);
    for (const auto& o : scene.objects) used.insert(o.id);
    for (const auto& c : scene.controls) used.insert(c.id);
    for (const auto& a : scene.text_animators) used.insert(a.id);
    for (std::uint32_t n = std::max<std::uint32_t>(scene.next_id, 1u);; ++n) {
        std::string id = std::string(prefix) + std::to_string(n);
        if (!used.count(id)) {
            scene.next_id = n + 1;
            return id;
        }
    }
}

bool remove_object(Scene& scene, std::string_view id) {
    const auto it = std::find_if(scene.objects.begin(), scene.objects.end(), [&](const Object& o) { return o.id == id; });
    if (it == scene.objects.end()) return false;
    scene.objects.erase(it);
    for (Object& o : scene.objects) {
        if (o.parent == id) o.parent.clear();
        // この形を使うくり抜き・合体の段も (M2-46)
        std::erase_if(o.deforms, [&](const Deformer& d) { return d.combines() && d.object == id; });
        for (Deformer& d : o.deforms) {  // この表面に置いている散布 (M2-50) は、置くオブジェクトが未選択に戻る
            if (d.scatter.surface == id) d.scatter.surface.clear();
            std::erase_if(d.scatter.weights, [&](const MixWeight& w) { return w.object == id; });  // 混ぜる割合 (M2-51)
        }
    }
    // 描画カメラを消した: 残ったカメラの先頭を描画カメラにする (無ければ空)
    if (scene.active_camera == id) {
        scene.active_camera.clear();
        if (const Object* c = active_camera_object(scene)) scene.active_camera = c->id;
    }
    const auto owned = [&](const std::string& target) { return std::string_view(target).substr(0, target.find('.')) == id; };
    std::erase_if(scene.animation, [&](const Track& t) { return owned(t.target); });
    for (Control& c : scene.controls) {
        std::erase_if(c.bindings, [&](const ControlBinding& b) { return owned(b.target); });
    }
    remove_text_animators_of(scene, id);  // この文字に掛けていた文字アニメ (M2-81)
    return true;
}

std::vector<std::string> validate(const Scene& scene) {
    std::vector<std::string> problems;
    std::set<std::string, std::less<>> ids;
    const auto check_id = [&](const std::string& id, const char* what) {
        if (id.empty()) {
            problems.push_back(std::string(what) + " の id が空です");
        } else if (id == "environment" || id == "fog" || id.find('.') != std::string::npos) {
            problems.push_back(std::string(what) + " の id「" + id + "」は使えません");
        } else if (!ids.insert(id).second) {
            problems.push_back("id「" + id + "」が重複しています");
        }
    };
    for (const auto& m : scene.materials) check_id(m.id, "質感");
    for (const auto& o : scene.objects) check_id(o.id, "オブジェクト");
    for (const auto& c : scene.controls) check_id(c.id, "コントロール");
    for (const auto& a : scene.text_animators) check_id(a.id, "文字アニメ");

    // 親子: 親が在ること、輪になっていないこと (親を辿る回数はオブジェクトの数まで)
    for (const Object& o : scene.objects) {
        if (o.parent.empty()) continue;
        if (!find_object(scene, o.parent)) {
            problems.push_back("オブジェクト「" + o.id + "」の親「" + o.parent + "」がありません");
            continue;
        }
        const Object* p = &o;
        std::size_t steps = 0;
        while (p && !p->parent.empty() && steps <= scene.objects.size()) {
            p = find_object(scene, p->parent);
            ++steps;
        }
        if (steps > scene.objects.size()) problems.push_back("オブジェクト「" + o.id + "」の親子が輪になっています");
    }

    // くり抜き・合体の段 (M2-46): 組み合わせる形が、直接の子にあること
    for (const Object& o : scene.objects) {
        for (const Deformer& d : o.deforms) {
            if (!d.combines()) continue;
            const Object* tool = find_object(scene, d.object);
            if (!tool || tool->parent != o.id) {
                problems.push_back("オブジェクト「" + o.id + "」のくり抜き・合体の形「" + d.object + "」が、その中にありません");
            }
        }
    }

    // 文字アニメ (M2-81): 掛ける文字があること
    for (const TextAnimator& a : scene.text_animators) {
        const Object* text = find_object(scene, a.object);
        if (!text || text->type != ObjectType::Text) {
            problems.push_back("文字アニメ「" + a.id + "」を掛ける文字「" + a.object + "」がありません");
        }
    }

    // 質感の参照
    const auto check_material = [&](const std::string& id, const std::string& owner) {
        if (!id.empty() && !find_material(scene, id)) problems.push_back(owner + " の質感「" + id + "」がありません");
    };
    for (const Object& o : scene.objects) {
        check_material(o.materials.front, o.id);
        check_material(o.materials.bevel, o.id);
        check_material(o.materials.side, o.id);
        check_material(o.materials.back, o.id);
        for (const Border& b : o.borders) check_material(b.material, o.id);
        for (const std::string& m : o.model.materials) check_material(m, o.id);
        for (const ModelSlot& s : o.model.slots) check_material(s.material, o.id);
    }
    if (const Object* ac = scene.active_camera.empty() ? nullptr : find_object(scene, scene.active_camera);
        !scene.active_camera.empty() && (!ac || ac->type != ObjectType::Camera)) {
        problems.push_back("使うカメラ「" + scene.active_camera + "」がありません");
    }

    // アニメ・コントロールの行き先
    for (const Track& t : scene.animation) {
        const PropertyInfo info = property_info(scene, t.target);
        if (info.dims == 0) {
            problems.push_back("アニメの行き先「" + t.target + "」がありません");
            continue;
        }
        for (const Key& k : t.keys) {
            if (static_cast<int>(k.v.size()) != info.dims) {
                problems.push_back("アニメ「" + t.target + "」のキーの値の数が " + std::to_string(info.dims) + " ではありません");
                break;
            }
        }
    }
    for (const Control& c : scene.controls) {
        for (const ControlBinding& b : c.bindings) {
            const PropertyInfo info = property_info(scene, b.target);
            if (info.dims == 0) {
                problems.push_back("コントロール「" + c.id + "」の行き先「" + b.target + "」がありません");
            } else if (b.index < 0 || b.index >= info.dims) {
                problems.push_back("コントロール「" + c.id + "」の成分の番号 " + std::to_string(b.index) + " が範囲外です");
            }
        }
    }
    return problems;
}

}  // namespace scene3d
