#include "scene3d/text_look.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string_view>
#include <unordered_map>

#include "scene3d/animation.hpp"
#include "scene3d/kerning.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/text_anim_edit.hpp"

namespace scene3d {

namespace {

float finite_or(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

text3d::MaterialPreset clamp_preset(text3d::MaterialPreset p) {
    const int v = std::clamp(static_cast<int>(p), 0, text3d::kMaterialPresetCount - 1);
    return static_cast<text3d::MaterialPreset>(v);
}

std::string material_id(std::string_view prefix, std::string_view suffix) {
    std::string id(prefix);
    id += suffix;
    return id;
}

int border_count(const TextLook& look) { return std::clamp(look.border_count, 0, text3d::kMaxBorderLayers); }

}  // namespace

Material make_preset_material(std::string id, text3d::MaterialPreset preset, float roughness_scale, Vec3 tint,
                              Vec3 emission) {
    const text3d::MaterialPreset p = clamp_preset(preset);
    const text3d::PbrMaterial base = text3d::tinted(text3d::preset_material(p), tint);
    Material m;
    m.id = std::move(id);
    m.name = m.id;
    apply_preset_values(m, p);  // 透過・屈折率なども (版 5 は値をすべて質感に持つ)
    m.base_color = base.base_color;
    m.roughness = std::clamp(base.roughness * std::max(finite_or(roughness_scale, 1.0f), 0.0f), 0.0f, 1.0f);
    m.emission = m.emission + emission;
    return m;
}

Object make_text_object(const TextLook& look, std::string_view prefix) {
    Object o;
    o.id = kTextObjectId;
    o.name = "文字";
    o.type = ObjectType::Text;
    o.transform = look.transform;
    o.text = look.text;
    o.bevel = look.bevel;
    o.border_join = look.border_join;
    o.materials.front = material_id(prefix, "front");
    o.materials.bevel = o.materials.front;
    o.materials.side = material_id(prefix, "side");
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
        out.material = b.same_as_text ? o.materials.front : material_id(prefix, "border" + std::to_string(i + 1));
        // 厚みの分割を底まで切ったとき、底の高さが 0 でなければ本物の段差にする (形が変わる)
        if (i < text3d::kEffectBorderLayers && b.splits > 0 && finite_or(b.split_depth, 0.0f) >= 100.0f) {
            out.steps.count = std::clamp(b.splits, 0, text3d::kMaxSideGrooves);
            out.steps.width = std::max(finite_or(b.split_width, 0.0f), 0.0f);
            out.steps.height = std::clamp(finite_or(b.split_height, 0.0f), -kMaxSplitHeight, kMaxSplitHeight);
        }
        o.borders.push_back(std::move(out));
    }
    return o;
}

std::vector<Material> make_text_materials(const TextLook& look, std::string_view prefix) {
    std::vector<Material> out;
    // 質感の色は「色のメタル」のときだけ掛ける (ほかのプリセットは元の色のまま)
    const auto tint = [&](text3d::MaterialPreset p) {
        return p == text3d::MaterialPreset::ColorMetal ? look.color : Vec3{1.0f, 1.0f, 1.0f};
    };
    out.push_back(make_preset_material(material_id(prefix, "front"), look.face_material, look.roughness_scale,
                                       tint(look.face_material)));
    out.push_back(make_preset_material(material_id(prefix, "side"), look.side_material, look.roughness_scale,
                                       tint(look.side_material)));
    for (int i = 0; i < border_count(look); ++i) {
        const BorderLook& b = look.borders[static_cast<std::size_t>(i)];
        const float glow = std::max(finite_or(b.glow, 0.0f), 0.0f);
        out.push_back(make_preset_material(material_id(prefix, "border" + std::to_string(i + 1)), b.material,
                                           look.roughness_scale, b.color, b.color * glow));
    }
    return out;
}

TextEffects make_text_effects(const TextLook& look) {
    TextEffects e;
    // 文字のグラデーション: 色と位置 (位置の順に並べる)
    const TextGradientLook& g = look.gradient;
    const int n = std::clamp(g.count, 0, text3d::kMaxGradientStops);
    if (g.enabled && n >= 1) {
        e.gradient.enabled = true;
        e.gradient.count = n;
        for (int i = 0; i < n; ++i) {
            text3d::GradientStop s = g.stops[static_cast<std::size_t>(i)];
            s.position = finite_or(s.position, 0.0f);
            e.gradient.stops[static_cast<std::size_t>(i)] = s;
        }
        text3d::sort_gradient_stops(e.gradient);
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
    // 縁取り 1〜4 の厚みの分割: その縁取りの側面に等間隔の溝。深さ 100% で底まで切り、底に別の質感
    for (int i = 0; i < borders; ++i) {
        const BorderLook& b = look.borders[static_cast<std::size_t>(i)];
        if (b.splits <= 0) continue;
        text3d::SideGrooveParams& gr = e.grooves[static_cast<std::size_t>(i + 1)];
        gr.count = std::clamp(b.splits, 0, text3d::kMaxSideGrooves);
        gr.width = std::max(finite_or(b.split_width, 4.0f), 0.0f);
        const float pct = std::clamp(finite_or(b.split_depth, 50.0f), 0.0f, 100.0f);
        gr.cut = pct >= 100.0f;
        gr.depth = gr.width * pct / 100.0f;  // 壁の傾き (100% で幅と同じ深さ)
        gr.slot_mask = text3d::side_groove_slot_mask(3 + i);
        text3d::SideGrooveInlay& inlay = e.inlays[static_cast<std::size_t>(i + 1)];
        inlay.from_inner = b.split_material < 0;
        if (!inlay.from_inner) {
            const auto p = clamp_preset(static_cast<text3d::MaterialPreset>(b.split_material));
            inlay.material = text3d::tinted(text3d::preset_material(p), b.split_color);
            inlay.material.roughness = std::clamp(
                inlay.material.roughness * std::max(finite_or(look.roughness_scale, 1.0f), 0.0f), 0.0f, 1.0f);
        }
    }
    // シャイン
    const ShineLook& sh = look.shine;
    const float shine = std::max(finite_or(sh.strength, 0.0f), 0.0f);
    if (shine > 0.0f) {
        e.shine.strength = shine;
        e.shine.position = finite_or(sh.position, 0.5f);
        e.shine.angle_deg = finite_or(sh.angle, 30.0f);
        e.shine.width = std::max(finite_or(sh.width, 0.0f), 0.0f);
        e.shine.softness = std::clamp(finite_or(sh.softness, 0.5f), 0.0f, 1.0f);
        e.shine.color = sh.color;
        const int t = std::clamp(static_cast<int>(sh.target), 0, 2);
        e.shine.slot_mask = text3d::shine_slot_mask(static_cast<text3d::ShineTarget>(t));
    }
    // 傷や模様
    const auto pattern_count = static_cast<std::size_t>(std::clamp(look.pattern_count, 0, text3d::kMaxSurfacePatterns));
    for (std::size_t i = 0; i < pattern_count; ++i) {
        const PatternLook& pl = look.patterns[i];
        const int type = static_cast<int>(pl.type);
        if (type <= 0 || type >= text3d::kPatternTypeCount) continue;
        text3d::SurfacePattern& p = e.patterns[i];
        p.type = pl.type;
        const int t = std::clamp(static_cast<int>(pl.target), 0, static_cast<int>(text3d::PatternTarget::Count) - 1);
        p.slot_mask = text3d::pattern_slot_mask(static_cast<text3d::PatternTarget>(t));
        p.strength = std::clamp(finite_or(pl.strength, 0.5f), 0.0f, 1.0f);
        p.scale = std::max(finite_or(pl.scale, 8.0f), 0.1f);
        p.angle_deg = finite_or(pl.angle, 0.0f);
        p.color = pl.color;
    }
    // 文字アニメ (時間は resolve_text_anim で決めたもの)
    const TextAnimLook& al = look.anim;
    if (al.enabled) {
        TextAnimation& a = e.anim;
        a.enabled = true;
        text3d::TextAnimParams& ap = a.params;
        ap.unit = static_cast<text3d::AnimUnit>(std::clamp(static_cast<int>(al.unit), 0, 4));
        ap.order = static_cast<text3d::AnimOrder>(std::clamp(static_cast<int>(al.order), 0, 4));
        ap.easing = static_cast<text3d::Easing>(std::clamp(static_cast<int>(al.easing), 0, 7));
        ap.overlap = std::clamp(finite_or(al.overlap, 0.6f), 0.0f, 1.0f);
        ap.seed = std::max<std::uint32_t>(al.seed, 1u);
        const text3d::AnimTransform& t = al.transform;
        const auto fin3 = [](Vec3 v, float d) { return Vec3{finite_or(v.x, d), finite_or(v.y, d), finite_or(v.z, d)}; };
        ap.transform.position = fin3(t.position, 0.0f);
        ap.transform.rotation_deg = fin3(t.rotation_deg, 0.0f);
        const Vec3 sc = fin3(t.scale, 1.0f);
        ap.transform.scale = {std::max(sc.x, 0.0f), std::max(sc.y, 0.0f), std::max(sc.z, 0.0f)};
        ap.transform.opacity = std::clamp(finite_or(t.opacity, 1.0f), 0.0f, 1.0f);
        ap.transform.pivot = fin3(t.pivot, 0.0f);
        if (ap.easing == text3d::Easing::Custom) ap.custom_curve = al.custom_curve;
        ap.direction = al.direction;
        a.active = al.active;
        a.progress = std::clamp(finite_or(al.progress, 1.0f), 0.0f, 1.0f);
    }
    return e;
}

void resolve_text_anim(TextLook& look, double object_time, double total_time) {
    TextAnimLook& a = look.anim;
    a.active = false;
    a.direction = text3d::AnimDirection::In;
    a.progress = 1.0f;
    if (!a.enabled || !std::isfinite(object_time) || !std::isfinite(total_time)) return;
    a.active = text3d::anim_progress_from_time(finite_or(a.duration, 0.0f), finite_or(a.timing, 0.0f), object_time,
                                               total_time, a.direction, a.progress);
}

text3d::TextEffectParams text_effect_params(const TextEffects& e, const text3d::TextMesh& mesh) {
    const auto lo = [](const text3d::Bounds& b) { return text3d::Vec2{b.min.x, b.min.y}; };
    const auto hi = [](const text3d::Bounds& b) { return text3d::Vec2{b.max.x, b.max.y}; };
    text3d::TextEffectParams p;
    p.shine = e.shine;
    if (e.shine.strength > 0.0f) p.shine_center = text3d::shine_center(mesh.part ? mesh.whole_bounds : mesh.bounds, e.shine);
    p.patterns = e.patterns;
    p.gradient = e.gradient;
    p.gradient_lo = lo(mesh.letters_bounds);
    p.gradient_hi = hi(mesh.letters_bounds);
    p.border_gradients = e.border_gradients;
    p.border_glow = e.border_glow;
    for (std::size_t i = 0; i < p.border_gradient_lo.size(); ++i) {
        p.border_gradient_lo[i] = lo(mesh.layer_bounds[i + 1]);
        p.border_gradient_hi[i] = hi(mesh.layer_bounds[i + 1]);
    }
    p.text_glow = e.glow;
    p.side_grooves = e.grooves;
    p.groove_inlays = e.inlays;
    std::copy_n(mesh.side_z.begin(), p.side_z.size(), p.side_z.begin());
    return p;
}

void resolve_shine_time(TextLook& look, double object_time) {
    ShineLook& s = look.shine;
    if (!(s.duration > 0.0f) || !std::isfinite(object_time)) return;
    s.position = text3d::shine_auto_position(object_time, finite_or(s.delay, 0.0f), finite_or(s.interval, 0.0f), s.duration);
}

namespace {
void append_transform_key(std::string& out, const text3d::AnimTransform& t) {
    char buf[320];
    std::snprintf(buf, sizeof(buf), "%g,%g,%g,%g,%g,%g,%g,%g,%g,%g,%g,%g,%g;", static_cast<double>(t.position.x),
                  static_cast<double>(t.position.y), static_cast<double>(t.position.z), static_cast<double>(t.rotation_deg.x),
                  static_cast<double>(t.rotation_deg.y), static_cast<double>(t.rotation_deg.z), static_cast<double>(t.scale.x),
                  static_cast<double>(t.scale.y), static_cast<double>(t.scale.z), static_cast<double>(t.opacity),
                  static_cast<double>(t.pivot.x), static_cast<double>(t.pivot.y), static_cast<double>(t.pivot.z));
    out += buf;
}
// 文字分解 (M2-84)。オフなら何も足さない
void append_rule_key(std::string& out, const text3d::PieceRule& p) {
    if (!p.on) return;
    char buf[48];
    std::snprintf(buf, sizeof(buf), "P%d,%d,%d,%d,%d;", static_cast<int>(p.order), p.restart ? 1 : 0, p.letter_pivot ? 1 : 0, p.numbered ? 1 : 0,
                  p.border_last ? 1 : 0);
    out += buf;
}
void append_range_key(std::string& out, const text3d::TextAnimParams& ap, float progress, bool active) {
    char buf[200];
    std::snprintf(buf, sizeof(buf), "a%d,%d,%d,%d,%d,%d,%g,%u,%g;", active ? 1 : 0, static_cast<int>(ap.unit),
                  static_cast<int>(ap.order), static_cast<int>(ap.direction), static_cast<int>(ap.easing),
                  static_cast<int>(ap.custom_curve.size()), static_cast<double>(ap.overlap), ap.seed,
                  static_cast<double>(progress));
    out += buf;
    append_transform_key(out, ap.transform);
    append_rule_key(out, ap.pieces);
    for (float c : ap.custom_curve) {
        std::snprintf(buf, sizeof(buf), "%g,", static_cast<double>(c));
        out += buf;
    }
}
}  // namespace

std::string text_anim_key(const TextAnimation& a) {
    std::string out;
    if (a.enabled) append_range_key(out, a.params, a.progress, a.active);
    for (const TextAnimLayer& l : a.layers) {
        if (l.arc) {
            char abuf[160];
            const text3d::ArcParams& ap = l.arc_params;
            std::snprintf(abuf, sizeof(abuf), "A%g,%g,%g,%d,%g,%g,%g;", static_cast<double>(ap.bend_deg),
                          static_cast<double>(ap.direction_deg), static_cast<double>(ap.rotate_deg), ap.align ? 1 : 0,
                          static_cast<double>(ap.pivot.x), static_cast<double>(ap.pivot.y), static_cast<double>(ap.pivot.z));
            out += abuf;
            continue;
        }
        if (l.range) {
            // 範囲: 選び方と変形 (値が変われば作り置きの動かした形を作り直す)
            char rbuf[96];
            const text3d::RangeSelector& r = l.range_params;
            std::snprintf(rbuf, sizeof(rbuf), "R%d,%d,%u,%g,%g,%g,%d;", static_cast<int>(r.unit), static_cast<int>(r.order), r.seed,
                          static_cast<double>(r.start), static_cast<double>(r.end), static_cast<double>(r.offset),
                          static_cast<int>(r.shape));
            out += rbuf;
            append_transform_key(out, r.transform);
            append_rule_key(out, r.pieces);
            continue;
        }
        if (!l.delay) {
            out += "L";
            append_range_key(out, l.params, l.progress, true);
            continue;
        }
        char buf[120];
        const text3d::DelayAnimParams& d = l.delay_params;
        std::snprintf(buf, sizeof(buf), "D%d,%d,%u,%g,%zu;", static_cast<int>(d.unit), static_cast<int>(d.order), d.seed,
                      static_cast<double>(d.delay), l.by_rank.size());
        for (const int rank : l.only_ranks) out += "O" + std::to_string(rank) + ";";
        out += buf;
        append_rule_key(out, d.pieces);
        for (const text3d::AnimTransform& t : l.by_rank) append_transform_key(out, t);
    }
    return out;
}

std::string text_effects_key(const TextEffects& e) {
    std::string out;
    char buf[320];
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
    for (std::size_t l = 0; l < e.grooves.size(); ++l) {
        const text3d::SideGrooveParams& gr = e.grooves[l];
        const text3d::SideGrooveInlay& in = e.inlays[l];
        std::snprintf(buf, sizeof(buf), "s%d,%g,%g,%g,%u,%d,%d,%g,%g,%g,%g,%g;", gr.count, static_cast<double>(gr.width),
                      static_cast<double>(gr.depth), static_cast<double>(gr.darkness), gr.slot_mask, gr.cut ? 1 : 0,
                      in.from_inner ? 1 : 0, static_cast<double>(in.material.base_color.x),
                      static_cast<double>(in.material.base_color.y), static_cast<double>(in.material.base_color.z),
                      static_cast<double>(in.material.metallic), static_cast<double>(in.material.roughness));
        out += buf;
    }
    const text3d::ShineParams& sh = e.shine;
    std::snprintf(buf, sizeof(buf), "h%g,%g,%g,%g,%g,%g,%g,%g,%u;", static_cast<double>(sh.strength),
                  static_cast<double>(sh.position), static_cast<double>(sh.angle_deg), static_cast<double>(sh.width),
                  static_cast<double>(sh.softness), static_cast<double>(sh.color.x), static_cast<double>(sh.color.y),
                  static_cast<double>(sh.color.z), sh.slot_mask);
    out += buf;
    for (const text3d::SurfacePattern& p : e.patterns) {
        std::snprintf(buf, sizeof(buf), "p%d,%u,%g,%g,%g,%g,%g,%g;", static_cast<int>(p.type), p.slot_mask,
                      static_cast<double>(p.strength), static_cast<double>(p.scale), static_cast<double>(p.angle_deg),
                      static_cast<double>(p.color.x), static_cast<double>(p.color.y), static_cast<double>(p.color.z));
        out += buf;
    }
    // 文字アニメ (動かしている間は進み具合が毎フレーム変わる)
    out += text_anim_key(e.anim);
    return out;
}

void apply_text_materials(Object& text, const Object& slot, const Scene& scene, const SceneIds* ids) {
    const auto assigned = [&](const std::string& id) {
        return !id.empty() && !is_reserved_material(id) && find_material(scene, id, ids) != nullptr;
    };
    const std::string own_front = text.materials.front;
    const FaceMaterialIds& from = slot.materials;
    FaceMaterialIds& to = text.materials;
    if (assigned(from.front)) to.front = to.bevel = to.side = to.back = from.front;  // ほかの面は前面と同じ
    if (assigned(from.bevel)) to.bevel = from.bevel;
    if (assigned(from.side)) to.side = to.back = from.side;
    if (assigned(from.back)) to.back = from.back;
    for (std::size_t i = 0; i < text.borders.size(); ++i) {
        std::string& border = text.borders[i].material;
        if (i < slot.borders.size() && assigned(slot.borders[i].material)) border = slot.borders[i].material;
        else if (border == own_front) border = to.front;  // 文字の前面と同じ (same_as_text)
    }
}

void reserve_text_borders(Object& slot, int count) {
    const auto n = static_cast<std::size_t>(std::clamp(count, 0, text3d::kMaxBorderLayers));
    if (slot.borders.size() < n) slot.borders.resize(n);
}

std::optional<Material> text_look_material(const TextLook& look, int slot) {
    std::vector<Material> all = make_text_materials(look);  // 前面・側面・縁取り 1〜
    std::size_t index = 0;
    std::string label = "前面";
    if (slot == kSlotSide || slot == kSlotBack) {
        index = 1;
        label = "側面";
    } else if (slot >= kSlotBorder) {
        const auto i = static_cast<std::size_t>(slot - kSlotBorder);
        const bool same = i < look.borders.size() && static_cast<int>(i) < border_count(look) && look.borders[i].same_as_text;
        index = same ? 0 : 2 + i;
        label = "縁取り" + std::to_string(i + 1);
    }
    if (index >= all.size()) return std::nullopt;
    Material m = std::move(all[index]);
    m.id.clear();
    m.name = "3Dテキスト " + label;
    return m;
}

Scene compose_text_scene(Scene stage, const TextLook& look) {
    Scene s = std::move(stage);
    // ダイアログの文字: シーンデータに項目 (_text) があればその場所に (名前・親・表示はそちらのもの)。
    // 無ければ描かない (版 3: 一覧の「3Dテキスト」で追加したときだけ描く)
    std::erase_if(s.materials, [](const Material& m) { return m.id.rfind(kTextMaterialPrefix, 0) == 0; });
    const auto it = std::find_if(s.objects.begin(), s.objects.end(), [](const Object& o) { return o.id == kTextObjectId; });
    if (it == s.objects.end()) return s;
    Object text = make_text_object(look);
    if (!it->name.empty()) text.name = it->name;
    text.parent = it->parent;
    text.visible = it->visible;
    text.locked = it->locked;
    text.transform.pivot = it->transform.pivot;  // ピボットはシーンデータのもの (ダイアログに項目が無い)
    text.shadow = it->shadow;                    // ライトの影もシーンデータのもの (エディタで設定する)
    text.deforms = it->deforms;                  // 変形もシーンデータのもの (S6-5)
    text.boolean_op = it->boolean_op;            // くり抜き・合体での組み合わせ方 (S6-6)
    // 文字ごとのカーニングもシーンデータのもの (M2-10)。番号はダイアログの今の文字列に合わせる
    text.kerning = it->kerning;
    if (!text.kerning.empty()) remap_kerning(text.kerning, display_text(text.text.string));
    text.pieces = it->pieces;  // 文字分解も同じ (M2-84)。番号は、表を作るときに合わせる
    apply_text_materials(text, *it, s);  // 一覧の質感を割り当てた枠 (M1-10)
    *it = std::move(text);
    for (Material& m : make_text_materials(look)) s.materials.push_back(std::move(m));
    return s;
}

std::string text_look_key(const TextLook& look) {
    // シーンの JSON の書き方で並べる。id が _text だと形・配置・質感を書かない (項目の場所だけ) ので、別の id で書く
    Scene s;
    Object o = make_text_object(look);
    o.id = "text_look_key";
    s.objects.push_back(std::move(o));
    s.materials = make_text_materials(look);
    // 質感の効果 (グラデーション・発光・文字アニメなど) はシーンの JSON に書かないので、別に足す
    return write_scene_compact(s) + text_effects_key(make_text_effects(look));
}

namespace {
text3d::AnimTransform animator_transform(const TextAnimator& a) {
    text3d::AnimTransform t;
    t.position = a.position;
    t.rotation_deg = a.rotation;
    const float sc = std::max(finite_or(a.scale, 100.0f), 0.0f) / 100.0f;
    t.scale = {sc, sc, sc};
    t.opacity = std::clamp(finite_or(a.opacity, 100.0f), 0.0f, 100.0f) / 100.0f;
    t.pivot = a.pivot;
    return t;
}
}  // namespace

std::vector<text3d::AnimTransform> wiggle_transforms(const TextAnimator& a, std::size_t units, double time, std::size_t first) {
    std::vector<text3d::AnimTransform> out(units);
    const double speed = std::max(finite_or(a.wiggle_speed, 0.0f), 0.0f);
    const float corr = std::clamp(finite_or(a.wiggle_correlation, 0.0f), 0.0f, 100.0f) / 100.0f;
    const auto seed = static_cast<std::uint32_t>(std::max(a.seed, 1));
    const double t = (std::isfinite(time) ? time : 0.0) * speed;
    const Vec3 pos{finite_or(a.position.x, 0.0f), finite_or(a.position.y, 0.0f), finite_or(a.position.z, 0.0f)};
    const Vec3 rot{finite_or(a.rotation.x, 0.0f), finite_or(a.rotation.y, 0.0f), finite_or(a.rotation.z, 0.0f)};
    const float sc = finite_or(a.wiggle_scale, 0.0f) / 100.0f;
    const Vec3 pivot{finite_or(a.pivot.x, 0.0f), finite_or(a.pivot.y, 0.0f), finite_or(a.pivot.z, 0.0f)};
    // 揺れ幅が 0 の欄は計算しない
    const float amp[7] = {pos.x, pos.y, pos.z, rot.x, rot.y, rot.z, sc};
    float shared[7] = {};
    for (std::uint32_t k = 0; k < 7; ++k) {
        if (amp[k] != 0.0f && corr > 0.0f) shared[k] = text3d::wiggle_noise(seed, 0u, k, t);
    }
    for (std::size_t r = 0; r < units; ++r) {
        float v[7] = {};
        for (std::uint32_t k = 0; k < 7; ++k) {
            if (amp[k] == 0.0f) continue;
            const float own = corr < 1.0f ? text3d::wiggle_noise(seed, static_cast<std::uint32_t>(first + r + 1), k, t) : 0.0f;
            v[k] = amp[k] * (own + (shared[k] - own) * corr);
        }
        text3d::AnimTransform& tr = out[r];
        tr.position = {v[0], v[1], v[2]};
        tr.rotation_deg = {v[3], v[4], v[5]};
        const float s = std::max(1.0f + v[6], 0.0f);
        tr.scale = {s, s, s};
        tr.pivot = pivot;
    }
    return out;
}

namespace {
Vec3 finite_vec(Vec3 v) { return {finite_or(v.x, 0.0f), finite_or(v.y, 0.0f), finite_or(v.z, 0.0f)}; }
}  // namespace

std::vector<text3d::AnimTransform> wave_transforms(const TextAnimator& a, std::size_t units, double time, std::size_t first) {
    std::vector<text3d::AnimTransform> out(units);
    const double speed = finite_or(a.wiggle_speed, 0.0f);
    const double length = std::max(finite_or(a.wave_length, 0.0f), 0.0f);
    const double t = std::isfinite(time) ? time : 0.0;
    const Vec3 pos = finite_vec(a.position);
    const Vec3 rot = finite_vec(a.rotation);
    const float sc = finite_or(a.wiggle_scale, 0.0f) / 100.0f;
    const Vec3 pivot = finite_vec(a.pivot);
    constexpr double kTwoPi = 6.283185307179586;
    for (std::size_t r = 0; r < units; ++r) {
        // 時刻の小数部だけ使って sin の引数を小さく保つ (長い時間でも精度が落ちないように)
        double cycles = speed * t - (length > 0.0 ? static_cast<double>(first + r) / length : 0.0);
        cycles -= std::floor(cycles);
        const auto v = static_cast<float>(std::sin(kTwoPi * cycles));
        text3d::AnimTransform& tr = out[r];
        tr.position = pos * v;
        tr.rotation_deg = rot * v;
        const float s = std::max(1.0f + sc * v, 0.0f);
        tr.scale = {s, s, s};
        tr.pivot = pivot;
    }
    return out;
}

std::vector<text3d::AnimTransform> scatter_transforms(const TextAnimator& a, std::size_t units, std::size_t first) {
    std::vector<text3d::AnimTransform> out(units);
    const auto seed = static_cast<std::uint32_t>(std::max(a.seed, 1));
    const Vec3 pos = finite_vec(a.position);
    const Vec3 rot = finite_vec(a.rotation);
    const float sc = finite_or(a.wiggle_scale, 0.0f) / 100.0f;
    const float op = std::clamp(finite_or(a.scatter_opacity, 0.0f), 0.0f, 100.0f) / 100.0f;
    const Vec3 pivot = finite_vec(a.pivot);
    const float amp[8] = {pos.x, pos.y, pos.z, rot.x, rot.y, rot.z, sc, op};
    for (std::size_t r = 0; r < units; ++r) {
        float v[8] = {};
        for (std::uint32_t k = 0; k < 8; ++k) {
            // ゆらぎと同じ乱数の、時刻 0 の値 (-1〜1)。幅が 0 の欄は計算しない
            if (amp[k] != 0.0f) v[k] = amp[k] * text3d::wiggle_noise(seed, static_cast<std::uint32_t>(first + r + 1), k, 0.0);
        }
        text3d::AnimTransform& tr = out[r];
        tr.position = {v[0], v[1], v[2]};
        tr.rotation_deg = {v[3], v[4], v[5]};
        const float s = std::max(1.0f + v[6], 0.0f);
        tr.scale = {s, s, s};
        tr.opacity = 1.0f - (v[7] + op) * 0.5f;  // 100% 〜 (100 - 幅)%
        tr.pivot = pivot;
    }
    return out;
}

std::vector<text3d::AnimTransform> typewriter_transforms(const TextAnimator& a, std::size_t units, double time, std::size_t first) {
    std::vector<text3d::AnimTransform> out(units);
    const double speed = std::max(finite_or(a.type_speed, 0.0f), 0.0f);
    const double fade = std::max(finite_or(a.type_fade, 0.0f), 0.0f);
    const double start = finite_or(a.start, 0.0f);
    const double t = std::isfinite(time) ? time : 0.0;
    const bool out_dir = a.direction == text3d::AnimDirection::Out;
    for (std::size_t r = 0; r < units; ++r) {
        double shown = 0.0;  // 出ている割合
        if (speed > 0.0) {
            const double at = start + static_cast<double>(first + r) / speed;
            shown = fade > 0.0 ? std::clamp((t - at) / fade, 0.0, 1.0) : (time_reached(t, at) ? 1.0 : 0.0);
        }
        out[r].opacity = static_cast<float>(out_dir ? 1.0 - shown : shown);
    }
    return out;
}

namespace {

// ディレイが読むキーの元: 文字アニメの id → 元の値 (キーのあるシーン) と、そのキー。
// 文字もキーも多いシーンで、ディレイ 1 つごとに一覧の全部を調べないように、1 度だけ作る
struct AnimatorTracks {
    const TextAnimator* base = nullptr;
    std::vector<const Track*> tracks;
};
std::unordered_map<std::string_view, AnimatorTracks> animator_tracks(const Scene& base) {
    std::unordered_map<std::string_view, AnimatorTracks> out;
    for (const TextAnimator& a : base.text_animators) out.try_emplace(a.id, AnimatorTracks{&a, {}});
    for (const Track& t : base.animation) {
        const auto it = out.find(std::string_view(t.target).substr(0, t.target.find('.')));
        if (it != out.end()) it->second.tracks.push_back(&t);
    }
    return out;
}

}  // namespace

void apply_text_animators(const Scene& base, double time, Scene& shown, const PieceTables& piece_tables) {
    const auto wants_pieces = [&](const Object& o) { return piece_tables && o.type == ObjectType::Text && o.pieces.enabled; };
    const bool any_pieces = std::any_of(shown.objects.begin(), shown.objects.end(), wants_pieces);
    if (shown.text_animators.empty() && !any_pieces) return;
    const TextAnimatorTable table = text_animator_table(shown);
    std::optional<std::unordered_map<std::string_view, AnimatorTracks>> sources;  // ディレイがあるときだけ作る
    std::optional<SceneIds> ids;
    if (any_pieces) ids.emplace(shown);
    for (Object& o : shown.objects) {
        if (o.type != ObjectType::Text) continue;
        std::vector<TextAnimLayer>& layers = o.effects.anim.layers;
        layers.clear();
        o.effects.anim.pieces.reset();
        const auto own = table.find(o.id);  // この文字に掛けるもの (M2-81)
        // 文字分解 (M2-84): パーツごとに動かす段があるときだけ、分け方の表を引く (無ければ、形も重さも今までのまま)
        const bool usable = wants_pieces(o) && !text_pieces_problem(shown, o, &*ids);
        std::shared_ptr<const text3d::PieceTable>& pieces = o.effects.anim.pieces;
        const auto piece_rule = [&](text3d::AnimUnit unit, bool by_letter, bool out) {
            text3d::PieceRule rule;
            if (!usable || by_letter || !text3d::letter_unit(unit)) return rule;
            if (!pieces) pieces = piece_tables(o);
            if (!pieces) return rule;
            rule.on = true;
            rule.order = o.pieces.order;
            rule.restart = o.pieces.restart;
            rule.letter_pivot = o.pieces.letter_pivot;
            rule.border_last = out;
            return rule;
        };
        if (text3d::TextAnimParams& dialog = o.effects.anim.params; o.effects.anim.enabled) {
            dialog.pieces = piece_rule(dialog.unit, false, dialog.direction == text3d::AnimDirection::Out);
        }
        if (own == table.end()) continue;
        const std::size_t letters = std::max<std::size_t>(display_text(o.text.string).size(), 1);
        const text3d::TextPart* part = whole_part(o);
        int count = 0;
        for (const std::size_t index : own->second) {
            const TextAnimator& a = shown.text_animators[index];
            if (count++ >= kMaxTextAnimators) break;
            if (!a.enabled) continue;
            TextAnimLayer l;
            const auto unit = static_cast<text3d::AnimUnit>(std::clamp(static_cast<int>(a.unit), 0, 4));
            const auto order = static_cast<text3d::AnimOrder>(std::clamp(static_cast<int>(a.order), 0, 4));
            const auto seed = static_cast<std::uint32_t>(std::max(a.seed, 1));
            const bool numbered = a.kind == TextAnimKind::Wiggle || a.kind == TextAnimKind::Scatter;  // 順番ではなく、単位の番号ごと
            text3d::PieceRule rule;
            if (a.kind != TextAnimKind::Arc) rule = piece_rule(unit, a.by_letter, a.direction == text3d::AnimDirection::Out);
            rule.numbered = rule.on && numbered;
            // ディレイなどの by_rank: 順番ごとの変形を求める。of(数, 始めの順番)。文字列から分けた文字 (M2-83) は、元の文字列での
            // 自分の順番だけ (全部の順番を求めると、分けた文字の数の 2 乗の計算になる)
            const auto fill = [&](const auto& of) {
                l.delay = true;
                l.delay_params.unit = unit;
                l.delay_params.order = numbered ? text3d::AnimOrder::Forward : order;
                l.delay_params.seed = seed;
                l.delay_params.pieces = rule;
                if (rule.on) {
                    const text3d::PiecePlace place = part ? text3d::part_pieces(*part, *pieces) : text3d::PiecePlace{};
                    const text3d::PieceRanks ranks =
                        text3d::piece_ranks(*pieces, l.delay_params.order, seed, rule, part ? &place : nullptr, part ? part->letter.index : 0);
                    if (!part) {
                        l.by_rank = of(static_cast<std::size_t>(ranks.count), std::size_t{0});
                        return;
                    }
                    l.only_ranks = ranks.ranks;
                    std::sort(l.only_ranks.begin(), l.only_ranks.end());
                    l.only_ranks.erase(std::unique(l.only_ranks.begin(), l.only_ranks.end()), l.only_ranks.end());
                } else if (const text3d::UnitPlace place = part ? text3d::part_unit(*part, unit) : text3d::UnitPlace{}; place.count > 0) {
                    l.only_ranks = {text3d::anim_unit_ranks(place.count, l.delay_params.order, seed)[static_cast<std::size_t>(place.index)]};
                } else {
                    l.by_rank = of(letters, std::size_t{0});
                    return;
                }
                for (const int rank : l.only_ranks) l.by_rank.push_back(of(std::size_t{1}, static_cast<std::size_t>(rank)).front());
            };
            if (a.kind == TextAnimKind::Arc) {
                l.arc = true;
                text3d::ArcParams& ap = l.arc_params;
                ap.bend_deg = finite_or(a.bend, 0.0f);
                ap.direction_deg = finite_or(a.bend_direction, 0.0f);
                ap.rotate_deg = finite_or(a.arc_rotate, 0.0f);
                ap.align = a.arc_align;
                ap.pivot = {finite_or(a.pivot.x, 0.0f), finite_or(a.pivot.y, 0.0f), finite_or(a.pivot.z, 0.0f)};
            } else if (a.kind == TextAnimKind::Range) {
                l.range = true;
                text3d::RangeSelector& rs = l.range_params;
                rs.unit = unit;
                rs.order = order;
                rs.seed = seed;
                rs.start = finite_or(a.range_start, 0.0f) / 100.0f;
                rs.end = finite_or(a.range_end, 100.0f) / 100.0f;
                rs.offset = finite_or(a.range_offset, 0.0f) / 100.0f;
                rs.shape = static_cast<text3d::RangeShape>(
                    std::clamp(static_cast<int>(a.range_shape), 0, text3d::kRangeShapeCount - 1));
                rs.transform = animator_transform(a);
                rs.pieces = rule;
            } else if (a.kind == TextAnimKind::Wave || a.kind == TextAnimKind::Scatter ||
                       a.kind == TextAnimKind::Typewriter) {
                // ゆらぎと同じ「単位ごとの変形」。ばらつきは単位の番号ごと、波・タイプライターは順番ごと
                fill([&](std::size_t n, std::size_t first) {
                    return a.kind == TextAnimKind::Wave      ? wave_transforms(a, n, time, first)
                           : a.kind == TextAnimKind::Scatter ? scatter_transforms(a, n, first)
                                                             : typewriter_transforms(a, n, time, first);
                });
            } else if (a.kind == TextAnimKind::Wiggle) {
                // ディレイと同じ「単位ごとの変形」の形で渡す (順番は前から = 単位の番号)
                fill([&](std::size_t n, std::size_t first) { return wiggle_transforms(a, n, time, first); });
            } else if (a.kind == TextAnimKind::Entrance) {
                text3d::TextAnimParams& p = l.params;
                p.unit = unit;
                p.order = order;
                p.seed = seed;
                p.direction = a.direction == text3d::AnimDirection::Out ? text3d::AnimDirection::Out : text3d::AnimDirection::In;
                p.overlap = std::clamp(finite_or(a.overlap, 60.0f), 0.0f, 100.0f) / 100.0f;
                p.transform = animator_transform(a);
                p.pieces = rule;
                const double start = finite_or(a.start, 0.0f);
                const double duration = std::max(finite_or(a.duration, 0.0f), 0.0f);
                const double u = duration > 0.0 ? (time - start) / duration : (time_reached(time, start) ? 1.0 : 0.0);
                l.progress = static_cast<float>(std::clamp(std::isfinite(u) ? u : 0.0, 0.0, 1.0));
                // 動き方: キーと同じ曲線を折れ線にして渡す (動いている間だけ。止まっていれば形は使わない)
                p.easing = text3d::Easing::Linear;
                if (a.curve.ease == Ease::Hold) {
                    p.easing = text3d::Easing::Hold;  // 折れ線にすると段が斜めになるので、専用の計算で (M2-57)
                } else if (l.progress > 0.0f && l.progress < 1.0f && (a.curve.ease != Ease::Linear || a.curve.reverse)) {
                    constexpr int kCurveSamples = 257;
                    p.easing = text3d::Easing::Custom;
                    p.custom_curve.resize(kCurveSamples);
                    for (int i = 0; i < kCurveSamples; ++i) {
                        p.custom_curve[static_cast<std::size_t>(i)] =
                            apply_ease_curve(a.curve, static_cast<float>(i) / static_cast<float>(kCurveSamples - 1));
                    }
                }
            } else {
                l.delay_params.delay = finite_or(a.delay, 0.0f);
                // この文字アニメの変形のキー (base のトラック) を、単位ごとに遅れた時刻で読む
                if (!sources) sources = animator_tracks(base);
                Scene mini;
                if (const auto it = sources->find(a.id); it != sources->end()) {
                    mini.text_animators.push_back(*it->second.base);
                    for (const Track* t : it->second.tracks) {
                        if (t->target.compare(a.id.size(), std::string::npos, ".delay") != 0) mini.animation.push_back(*t);
                    }
                }
                const bool keyed = !mini.text_animators.empty() && !mini.animation.empty();
                fill([&](std::size_t n, std::size_t first) {
                    std::vector<text3d::AnimTransform> out(n, animator_transform(a));
                    for (std::size_t r = 0; keyed && r < n; ++r) {
                        const double tr = time - static_cast<double>(first + r) * static_cast<double>(l.delay_params.delay);
                        out[r] = animator_transform(evaluate(mini, tr).text_animators.front());
                    }
                    return out;
                });
            }
            layers.push_back(std::move(l));
        }
    }
}

std::vector<text3d::GlyphPose> text_poses(const text3d::TextMesh& mesh, std::u32string_view text, const TextAnimation& anim, bool& all_whole) {
    std::vector<text3d::GlyphPose> poses(mesh.glyphs.size());
    bool whole = true;   // かかっている文字アニメの単位がすべて「全体」
    bool any = false;
    const auto add = [&](const std::vector<text3d::GlyphPose>& p, text3d::AnimUnit unit) {
        if (p.size() != poses.size()) return;
        for (std::size_t i = 0; i < poses.size(); ++i) poses[i] = text3d::compose_glyph_pose(poses[i], p[i]);
        if (unit != text3d::AnimUnit::Whole) whole = false;
        any = true;
    };
    // 文字分解 (M2-84): パーツごとの動きを先に、文字・単語・弧などの動きを後に掛ける。後から掛けるものは、パーツを付けたまま文字を動かす
    for (const bool pieces : {true, false}) {
        if (pieces && !anim.pieces) continue;
        const auto now = [&](const text3d::PieceRule& rule) { return rule.on == pieces; };
        if (anim.enabled && anim.active && now(anim.params.pieces)) add(text3d::text_glyph_poses(mesh, text, anim.params, anim.progress), anim.params.unit);
        for (const TextAnimLayer& l : anim.layers) {
            if (l.arc) {
                if (!pieces && !text3d::arc_at_rest(l.arc_params)) add(text3d::arc_glyph_poses(mesh, l.arc_params), text3d::AnimUnit::Characters);
            } else if (l.range) {
                if (now(l.range_params.pieces) && !text3d::range_at_rest(l.range_params)) add(text3d::range_glyph_poses(mesh, text, l.range_params), l.range_params.unit);
            } else if (l.delay) {
                const text3d::DelayAnimParams& d = l.delay_params;
                if (!now(d.pieces)) continue;
                const auto of_rank = [&](int rank) {
                    auto r = static_cast<std::size_t>(rank);
                    if (!l.only_ranks.empty()) {
                        const auto it = std::lower_bound(l.only_ranks.begin(), l.only_ranks.end(), rank);
                        if (it == l.only_ranks.end() || *it != rank) return text3d::AnimTransform{};
                        r = static_cast<std::size_t>(it - l.only_ranks.begin());
                    }
                    return r < l.by_rank.size() ? l.by_rank[r] : text3d::AnimTransform{};
                };
                add(text3d::ranked_glyph_poses(mesh, text, d.unit, d.order, d.seed, of_rank, d.pieces), d.unit);
            } else if (now(l.params.pieces)) {
                add(text3d::text_glyph_poses(mesh, text, l.params, l.progress), l.params.unit);
            }
        }
    }
    all_whole = any && whole;
    return poses;
}

text3d::AnimatedTextMesh animate_text(const text3d::TextMesh& mesh, std::u32string_view text, const TextAnimation& anim) {
    bool whole = false;
    const std::vector<text3d::GlyphPose> poses = text_poses(mesh, text, anim, whole);
    return text3d::pose_text_mesh_layered(mesh, poses, whole);
}

}  // namespace scene3d
