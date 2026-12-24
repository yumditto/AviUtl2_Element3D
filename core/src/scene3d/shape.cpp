#include "scene3d/shape.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <unordered_set>

#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/kerning.hpp"

#include "text3d/bevel.hpp"

namespace scene3d {

namespace {

void append_float(std::string& out, float v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.9g|", static_cast<double>(v));
    out += buf;
}

void append_int(std::string& out, int v) {
    out += std::to_string(v);
    out += '|';
}

void append_bevel(std::string& out, const text3d::BevelParams& b) {
    append_int(out, static_cast<int>(b.sides));
    append_int(out, static_cast<int>(b.profile));
    append_float(out, b.width);
    append_float(out, b.depth);
    append_int(out, b.segments);
    append_int(out, static_cast<int>(b.notch));
}

float finite_or(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

text3d::BevelQuality object_bevel_quality(const Object& object, bool draft) {
    if (draft) return text3d::BevelQuality::Standard;
    const int v = std::clamp(static_cast<int>(object.bevel.quality), 0, static_cast<int>(text3d::BevelQuality::Count) - 1);
    return static_cast<text3d::BevelQuality>(v);
}

// 押し出し・ベベル・縁取りの値 (文字と押し出しで同じ)
void fill_extrude_params(const Object& object, float depth, text3d::BevelQuality bevel_quality, bool draft,
                         text3d::TextMeshParams& p) {
    p.extrude.depth = std::max(finite_or(depth, 0.0f), 0.0f);
    const float bw = std::max(finite_or(object.bevel.width, 0.0f), 0.0f);
    const float bd = std::max(finite_or(object.bevel.depth, 0.0f), 0.0f);
    if (bw > 0.0f && bd > 0.0f && object.bevel.sides != text3d::BevelSides::None) {
        text3d::BevelParams& b = p.extrude.bevel;
        b.sides = object.bevel.sides == text3d::BevelSides::Both ? text3d::BevelSides::Both : text3d::BevelSides::Front;
        b.profile = object.bevel.profile;
        b.width = bw;
        b.depth = bd;
        int segments = object.bevel.segments > 0
                           ? object.bevel.segments
                           : text3d::auto_bevel_segments(b.profile, bw, bd, bevel_quality, 4);
        if (draft) segments = std::min(segments, kDraftMaxBevelSegments);
        b.segments = std::clamp(segments, 1, text3d::kMaxBevelSegments);
        b.notch = object.bevel.notch == text3d::BevelNotch::Sharp ? text3d::BevelNotch::Sharp : text3d::BevelNotch::Round;
    }
    for (const Border& border : object.borders) {
        if (static_cast<int>(p.borders.layers.size()) >= text3d::kMaxBorderLayers) break;
        text3d::BorderLayerParams layer;
        layer.width = std::max(finite_or(border.width, 0.0f), 0.0f);  // 0 の縁は core が飛ばす (番号は詰めない)
        layer.step_back = std::max(finite_or(border.step_back, 0.0f), 0.0f);
        layer.thickness = std::max(finite_or(border.thickness, 0.0f), 0.0f);
        layer.join = object.border_join;
        const float bevel = std::max(finite_or(border.bevel, 0.0f), 0.0f);
        if (bevel > 0.0f) {
            // 縁のベベルの段数は精度から自動 (階段は 2 段)。3Dtext と同じ
            int segments = text3d::auto_bevel_segments(border.bevel_profile, bevel, bevel, bevel_quality, 2);
            if (draft) segments = std::min(segments, kDraftMaxBevelSegments);
            // 向きは文字のベベルの向きに合わせる (前後なら縁の背面も削る。M2-8)
            const text3d::BevelSides sides =
                object.bevel.sides == text3d::BevelSides::Both ? text3d::BevelSides::Both : text3d::BevelSides::Front;
            layer.bevel = {sides, border.bevel_profile, bevel, bevel,
                           std::clamp(segments, 1, text3d::kMaxBevelSegments),
                           object.bevel.notch == text3d::BevelNotch::Sharp ? text3d::BevelNotch::Sharp
                                                                           : text3d::BevelNotch::Round};
        }
        if (text3d::side_steps_active(border.steps)) {
            layer.steps = border.steps;
            layer.steps.count = std::clamp(border.steps.count, 0, text3d::kMaxSideGrooves);
        }
        p.borders.layers.push_back(layer);
    }
}

void append_extrude_key(std::string& k, const text3d::TextMeshParams& p) {
    append_float(k, p.extrude.depth);
    append_float(k, p.extrude.smooth_angle_deg);
    append_bevel(k, p.extrude.bevel);
    append_float(k, p.borders.smooth_angle_deg);
    for (const text3d::BorderLayerParams& b : p.borders.layers) {
        k += "B";
        append_float(k, b.width);
        append_float(k, b.thickness);
        append_float(k, b.step_back);
        append_int(k, static_cast<int>(b.join));
        append_bevel(k, b.bevel);
        if (text3d::side_steps_active(b.steps)) {
            k += "S";
            append_int(k, b.steps.count);
            append_float(k, b.steps.width);
            append_float(k, b.steps.height);
        }
    }
}

}  // namespace

std::u32string utf8_to_utf32(std::string_view s) {
    std::u32string out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size()) {
        const auto c0 = static_cast<unsigned char>(s[i]);
        char32_t cp = 0xFFFD;
        std::size_t len = 1;
        if (c0 < 0x80) {
            cp = c0;
        } else if ((c0 & 0xE0) == 0xC0) {
            len = 2;
        } else if ((c0 & 0xF0) == 0xE0) {
            len = 3;
        } else if ((c0 & 0xF8) == 0xF0) {
            len = 4;
        }
        if (len > 1) {
            if (i + len > s.size()) {
                out.push_back(0xFFFD);
                break;
            }
            char32_t v = c0 & (0xFF >> (len + 1));
            bool ok = true;
            for (std::size_t k = 1; k < len; ++k) {
                const auto c = static_cast<unsigned char>(s[i + k]);
                if ((c & 0xC0) != 0x80) {
                    ok = false;
                    break;
                }
                v = (v << 6) | (c & 0x3F);
            }
            if (!ok) {
                len = 1;  // 壊れた並び: 1 バイト進めて置き換え文字
            } else {
                cp = v;
            }
        }
        out.push_back(cp);
        i += len;
    }
    return out;
}

TextShapeRequest make_text_shape_request(const Object& object, ShapeQuality quality) {
    const bool draft = quality == ShapeQuality::Draft;
    const auto clamp_quality = [](text3d::BevelQuality q) {
        const int v = std::clamp(static_cast<int>(q), 0, static_cast<int>(text3d::BevelQuality::Count) - 1);
        return static_cast<text3d::BevelQuality>(v);
    };
    const text3d::BevelQuality bevel_quality =
        draft ? text3d::BevelQuality::Standard : clamp_quality(object.bevel.quality);
    TextShapeRequest r;
    const text3d::RichText rich = text3d::parse_control_tags(utf8_to_utf32(object.text.string));
    r.text = rich.text;
    r.font = object.text.font;
    r.size = std::max(finite_or(object.text.size, 1.0f), 0.1f);
    if (!rich.plain()) {
        r.styles = rich.styles;
        for (text3d::RichStyle& st : r.styles) {
            if (!(st.size > 0.0f) || !std::isfinite(st.size)) st.size = r.size;
            st.size = std::clamp(st.size, 0.1f, 10000.0f);
            if (st.font.empty()) st.font = r.font;
        }
        r.style_of = rich.style_of;
        if (!rich.moves.empty()) r.offsets = text3d::pen_offsets(rich);
    }
    // 文字ごとのカーニング (M2-10): 制御文字 <p> のずれに足す
    const std::vector<text3d::Offset3> kern = kerning_offsets(object.kerning, r.text);
    if (!kern.empty()) {
        if (r.offsets.size() < r.text.size()) r.offsets.resize(r.text.size());
        for (std::size_t i = 0; i < kern.size(); ++i) {
            r.offsets[i].x += kern[i].x;
            r.offsets[i].y += kern[i].y;
        }
    }
    r.curve_tolerance = draft ? kDraftCurveTolerance : text3d::bevel_quality_curve_tolerance(bevel_quality);

    text3d::TextMeshParams& p = r.params;
    p.layout.align = object.text.align;
    p.layout.letter_spacing = finite_or(object.text.letter_spacing, 0.0f);
    p.layout.line_spacing = finite_or(object.text.line_spacing, 0.0f);
    fill_extrude_params(object, object.text.depth, bevel_quality, draft, p);

    // 文字アニメで単位が「全体」以外なら、縁取りも文字と一緒に動くよう文字ごとに作る (3Dtext と同じ)
    p.borders_per_glyph = text_anim_per_glyph(object.effects.anim);

    // 鍵: 形に効く値をすべて並べる
    std::string& k = r.key;
    k.reserve(object.text.string.size() + object.text.font.size() + 256);
    k += draft ? "D|" : "F|";
    append_float(k, r.size);
    append_float(k, r.curve_tolerance);
    append_int(k, static_cast<int>(p.layout.align));
    append_float(k, p.layout.letter_spacing);
    append_float(k, p.layout.line_spacing);
    append_extrude_key(k, p);
    append_int(k, p.borders_per_glyph ? 1 : 0);
    k += object.text.font;
    k += '\x1f';
    k += object.text.string;
    if (!kern.empty()) {
        k += "\x1fK";
        for (const text3d::Offset3& o : kern) {
            append_float(k, o.x);
            append_float(k, o.y);
        }
    }
    return r;
}

ExtrudeShapeRequest make_extrude_shape_request(const Object& object, ShapeQuality quality) {
    const bool draft = quality == ShapeQuality::Draft;
    const text3d::BevelQuality bevel_quality = object_bevel_quality(object, draft);
    ExtrudeShapeRequest r;
    r.profile = profile_params(object.extrude);
    r.curve_tolerance = draft ? kDraftCurveTolerance : text3d::bevel_quality_curve_tolerance(bevel_quality);
    fill_extrude_params(object, object.extrude.size.z, bevel_quality, draft, r.params);
    std::string& k = r.key;
    k.reserve(256);
    k += draft ? "XD|" : "XF|";
    append_profile_key(k, r.profile);
    append_float(k, r.curve_tolerance);
    append_extrude_key(k, r.params);
    return r;
}

namespace {

// 2D の形を 1 文字の字形として渡す (形の中心が原点に来るよう、文字の並べ方の外接矩形を原点で対称にする)
class ProfileGlyphSource final : public text3d::GlyphSource {
public:
    explicit ProfileGlyphSource(text3d::Outline outline) {
        const text3d::Vec2 half = profile_half_extent(outline);
        for (text3d::Contour& c : outline.contours) {
            for (text3d::Vec2& p : c) p.x += half.x;  // 原点 = ベースラインの左端
        }
        data_.outline = std::move(outline);
        data_.advance = half.x * 2.0f;
        metrics_.ascent = half.y;
        metrics_.descent = half.y;
    }
    text3d::FontMetrics metrics() override { return metrics_; }
    const text3d::GlyphData& glyph(char32_t) override { return data_; }

private:
    text3d::GlyphData data_;
    text3d::FontMetrics metrics_;
};

}  // namespace

text3d::TextMesh build_extrude_mesh(const ExtrudeShapeRequest& req, text3d::TextMeshCache* cache) {
    ProfileGlyphSource source(build_profile_outline(req.profile, req.curve_tolerance));
    return text3d::build_text_mesh(U"A", source, req.params, cache);
}

RevolveShapeRequest make_revolve_shape_request(const Object& object, ShapeQuality quality) {
    const bool draft = quality == ShapeQuality::Draft;
    RevolveShapeRequest r;
    r.params.path = object.revolve.path;
    r.params.angle = std::clamp(finite_or(object.revolve.angle, 360.0f), 0.0f, 360.0f);
    r.params.segments = std::clamp(object.revolve.segments, kMinRevolveSegments, kMaxRevolveSegments);
    if (draft) r.params.segments = std::min(r.params.segments, kDraftRevolveSegments);
    // 曲線の細かさは押し出しの本番 (ベベルの精度「高」) と同じ。粗い形は 1px
    r.curve_tolerance = draft ? kDraftCurveTolerance : text3d::bevel_quality_curve_tolerance(text3d::BevelQuality::High);
    std::string& k = r.key;
    k.reserve(64 + r.params.path.size() * 8);
    k += draft ? "RD|" : "RF|";
    append_float(k, r.curve_tolerance);
    append_revolve_key(k, r.params);
    return r;
}

SweepShapeRequest make_sweep_shape_request(const Object& object, ShapeQuality quality) {
    const bool draft = quality == ShapeQuality::Draft;
    SweepShapeRequest r;
    const SweepProps& w = object.sweep;
    r.params.section = w.section;
    r.params.rail = w.rail;
    r.params.start = std::clamp(finite_or(w.start, 0.0f), 0.0f, 100.0f);
    r.params.end = std::clamp(finite_or(w.end, 100.0f), 0.0f, 100.0f);
    r.params.twist = std::clamp(finite_or(w.twist, 0.0f), -36000.0f, 36000.0f);
    r.params.scale = std::clamp(finite_or(w.scale, 100.0f), 0.0f, 10000.0f);
    // 断面の円・端の丸め (M2-7)。円なら描いた断面は使わない (鍵にも入れない)
    r.params.section_kind = w.section_kind;
    r.params.radius = std::clamp(finite_or(w.radius, 24.0f), kMinSweepRadius, 100000.0f);
    r.params.round_ends = w.round_ends;
    r.params.depth = std::clamp(finite_or(w.depth, 0.0f), -1000000.0f, 1000000.0f);
    r.params.turns = std::clamp(finite_or(w.turns, 1.0f), 1.0f, kMaxSweepTurns);
    r.params.coil_start = std::clamp(finite_or(w.coil_start, 100.0f), 0.0f, kMaxSweepCoil);
    r.params.coil_end = std::clamp(finite_or(w.coil_end, 100.0f), 0.0f, kMaxSweepCoil);
    r.params.coil_start_range = std::clamp(finite_or(w.coil_start_range, 50.0f), kMinSweepCoilRange, 100.0f);
    r.params.coil_end_range = std::clamp(finite_or(w.coil_end_range, 50.0f), kMinSweepCoilRange, 100.0f);
    if (w.section_kind == SweepSectionKind::Circle) r.params.section.clear();
    // 曲線の細かさは回転体と同じ (本番 = ベベルの精度「高」、粗い形 = 1px)
    r.curve_tolerance = draft ? kDraftCurveTolerance : text3d::bevel_quality_curve_tolerance(text3d::BevelQuality::High);
    std::string& k = r.key;
    k.reserve(96 + (w.section.size() + w.rail.size()) * 8);
    k += draft ? "WD|" : "WF|";
    append_float(k, r.curve_tolerance);
    append_sweep_key(k, r.params);
    return r;
}

std::string final_shape_key(const Object& object) {
    if (object.type == ObjectType::Text) return make_text_shape_request(object, ShapeQuality::Final).key;
    if (object.type == ObjectType::Extrude) return make_extrude_shape_request(object, ShapeQuality::Final).key;
    if (object.type == ObjectType::Revolve) return make_revolve_shape_request(object, ShapeQuality::Final).key;
    if (object.type == ObjectType::Sweep) return make_sweep_shape_request(object, ShapeQuality::Final).key;
    return {};
}

std::u32string display_text(std::string_view utf8) { return text3d::parse_control_tags(utf8_to_utf32(utf8)).text; }

std::uint64_t next_shape_version() {
    static std::atomic<std::uint64_t> counter{0};
    return ++counter;
}

//---------------------------------------------------------------------
//	SharedShapeCache
//---------------------------------------------------------------------
std::shared_ptr<const BuiltShape> SharedShapeCache::find(const std::string& key) {
    const std::lock_guard lock(mutex_);
    const auto it = index_.find(key);
    if (it == index_.end()) return nullptr;
    lru_.splice(lru_.begin(), lru_, it->second);
    return *it->second;
}

void SharedShapeCache::put(std::shared_ptr<const BuiltShape> shape) {
    if (!shape || capacity_ == 0) return;
    const std::lock_guard lock(mutex_);
    const auto it = index_.find(shape->key);
    if (it != index_.end()) {
        lru_.erase(it->second);
        index_.erase(it);
    }
    lru_.push_front(std::move(shape));
    index_[lru_.front()->key] = lru_.begin();
    while (lru_.size() > capacity_) {
        index_.erase(lru_.back()->key);
        lru_.pop_back();
    }
    std::size_t reliefs = 0;
    for (auto at = lru_.begin(); at != lru_.end();) {
        if ((*at)->relief && ++reliefs > kMaxSharedReliefs) {
            index_.erase((*at)->key);
            at = lru_.erase(at);
        } else {
            ++at;
        }
    }
}

std::size_t SharedShapeCache::size() const {
    const std::lock_guard lock(mutex_);
    return lru_.size();
}

//---------------------------------------------------------------------
//	ShapeBuilder
//---------------------------------------------------------------------
std::shared_ptr<const BuiltShape> ShapeBuilder::get(const Object& object, ShapeQuality quality,
                                                    GlyphSourceFactory& factory, const Scene* scene) {
    std::shared_ptr<const BuiltShape> base = get_base(object, quality, factory);
    if (!base) return nullptr;
    if (scene) base = get_relief(object, *scene, base, base->quality == ShapeQuality::Draft);
    Entry& entry = entries_[object.id];
    const int q = base->quality == ShapeQuality::Draft ? 1 : 0;
    if (object.deforms.empty() || !base->mesh || base->mesh->empty()) {
        entry.last[q] = base;
        return base;
    }
    const SlicePlan plan = slice_plan(object.deforms, base->mesh->bounds, q == 1);
    if (plan.empty()) {
        entry.last[q] = base;
        return base;
    }
    // 元の形の版で鍵を作る (同じ鍵の元の形を作り直したときも切り直す。共有の作り置きは元の鍵 + 切り方)
    std::string key = base->key;
    append_slice_key(key, plan);
    CutSlot& cut = entry.cuts[q];
    const std::string local_key = key + "#" + std::to_string(base->version);
    if (cut.shape && cut.key == local_key) {
        entry.last[q] = cut.shape;
        return cut.shape;
    }
    if (shared_ && q == 0 && base->ok && !base->key.empty()) {
        if (auto hit = shared_->find(key)) {
            ++shared_hits;
            cut.key = local_key;
            cut.shape = hit;
            entry.last[q] = hit;
            return hit;
        }
    }
    const auto t0 = std::chrono::steady_clock::now();
    auto shape = std::make_shared<BuiltShape>(*base);
    shape->key = key;
    shape->uncut_key = base->base_key();
    shape->version = next_shape_version();
    shape->mesh = std::make_shared<text3d::TextMesh>(slice_mesh(*base->mesh, fit_edge(plan, mesh_area(*base->mesh))));
    shape->build_ms = base->build_ms +
                      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    cut.key = local_key;
    cut.shape = std::move(shape);
    if (shared_ && q == 0 && base->ok && !base->key.empty()) shared_->put(cut.shape);
    entry.last[q] = cut.shape;
    return cut.shape;
}

std::shared_ptr<const BuiltShape> ShapeBuilder::get_relief(const Object& object, const Scene& scene,
                                                           std::shared_ptr<const BuiltShape> base, bool draft) {
    if (!heights || !base->ok || !base->mesh || base->mesh->empty() || !has_relief(scene)) return base;
    const ReliefFaces faces = relief_faces(scene, object);
    if (faces.empty()) return base;
    const int q = draft ? 1 : 0;
    ReliefSlot& slot = entries_[object.id].reliefs[q];
    // 大きさを測る (形・面の割り当て・貼り方が変わったとき)
    std::string faces_key;
    append_relief_key(faces_key, faces, {});
    for (const std::size_t i : faces.materials) faces_key += std::to_string(static_cast<int>(scene.materials[i].projection));
    if (slot.base_version != base->version || slot.faces_key != faces_key) {
        slot.measure = measure_relief(*base->mesh, faces, scene);
        slot.base_version = base->version;
        slot.faces_key = std::move(faces_key);
        slot.mesh_key.clear();
        slot.key.clear();
    }
    const int triangles = q == 1 ? kDraftReliefTriangles : faces.keep_open_edges ? kBooleanReliefTriangles : kReliefTriangles;
    const ReliefPlan plan = relief_plan(slot.measure, faces, scene, triangles);
    if (plan.empty()) return base;
    // 画像
    std::vector<ReliefMap> maps(faces.materials.size());
    bool any = false;
    std::string mesh_key;
    append_relief_key(mesh_key, faces, plan);
    std::string key = base->key + mesh_key;
    for (std::size_t i = 0; i < maps.size(); ++i) {
        const Material& m = scene.materials[faces.materials[i]];
        const text3d::TextureMap map = resolve_texture_maps(m)[static_cast<std::size_t>(TextureKind::Height)];
        maps[i].uv = map.uv;
        maps[i].wrap = map.wrap;
        maps[i].scale = map.strength;
        if (plan.image_sizes[i] > 0) {
            maps[i].image = heights->open(m.texture(TextureKind::Height).file, project_file, map.channel, map.invert, plan.image_sizes[i]);
        }
        any = any || maps[i].image;
        append_relief_key(key, maps[i]);
    }
    if (!any) return base;
    if (slot.shape && slot.key == key) return slot.shape;
    if (shared_ && q == 0 && !base->key.empty()) {
        if (auto hit = shared_->find(key)) {
            ++shared_hits;
            slot.key = std::move(key);
            slot.shape = std::move(hit);
            return slot.shape;
        }
    }
    constexpr double kSlowCarveMs = 40.0;
    if (coarse_relief && !draft && slot.carve_ms > kSlowCarveMs) return get_relief(object, scene, std::move(base), true);
    const auto t0 = std::chrono::steady_clock::now();
    if (!slot.mesh || slot.mesh_key != mesh_key) {
        slot.mesh = prepare_relief(*base->mesh, faces, plan);
        slot.mesh_key = std::move(mesh_key);
    }
    const auto t1 = std::chrono::steady_clock::now();
    auto shape = std::make_shared<BuiltShape>(*base);
    shape->mesh = std::make_shared<text3d::TextMesh>(apply_relief(*slot.mesh, maps));
    shape->key = key;
    shape->uncut_key = base->base_key();
    shape->relief = true;
    shape->version = next_shape_version();
    const auto t2 = std::chrono::steady_clock::now();
    shape->build_ms = base->build_ms + std::chrono::duration<double, std::milli>(t2 - t0).count();
    slot.carve_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
    ++built;
    slot.key = std::move(key);
    slot.shape = std::move(shape);
    if (shared_ && q == 0 && !base->key.empty()) shared_->put(slot.shape);
    return slot.shape;
}

std::shared_ptr<const BuiltShape> ShapeBuilder::get_base(const Object& object, ShapeQuality quality,
                                                         GlyphSourceFactory& factory) {
    if (object.type == ObjectType::Shape) {
        // 基本図形: 1ms 未満で作れるので、粗い形は作らず共有の作り置きも使わない
        Slot& slot = entries_[object.id].slots[0];
        const BasicShape& b = object.shape;
        if (slot.shape && slot.basic.kind == b.kind && slot.basic.size.x == b.size.x && slot.basic.size.y == b.size.y &&
            slot.basic.size.z == b.size.z && slot.basic.segments == b.segments && slot.basic.rings == b.rings &&
            slot.basic.roundness == b.roundness && slot.basic.round_segments == b.round_segments) {
            return slot.shape;
        }
        std::string key = basic_shape_key(object.shape);
        slot.basic = object.shape;
        if (slot.shape && slot.key == key) return slot.shape;
        const auto t0 = std::chrono::steady_clock::now();
        auto shape = std::make_shared<BuiltShape>();
        shape->key = key;
        shape->version = next_shape_version();
        shape->mesh = std::make_shared<text3d::TextMesh>(build_basic_shape_mesh(object.shape));
        shape->ok = true;
        shape->build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        ++built;
        slot.key = std::move(key);
        slot.shape = std::move(shape);
        return slot.shape;
    }
    if (object.type == ObjectType::Model) return get_model(object, quality);
    if (object.type == ObjectType::Extrude) return get_extrude(object, quality);
    if (object.type == ObjectType::Revolve) return get_revolve(object, quality);
    if (object.type == ObjectType::Sweep) return get_sweep(object, quality);
    if (object.type != ObjectType::Text) return nullptr;
    Slot& slot = entries_[object.id].slots[quality == ShapeQuality::Draft ? 1 : 0];
    TextShapeRequest req = make_text_shape_request(object, quality);
    if (slot.shape && slot.key == req.key) return slot.shape;

    // 本番の形は、他 (エディタ / 別のインスタンス) が作ったものを使えることがある
    if (shared_ && quality == ShapeQuality::Final) {
        if (auto hit = shared_->find(req.key)) {
            ++shared_hits;
            slot.key = req.key;
            slot.shape = hit;
            return slot.shape;
        }
    }

    const auto t0 = std::chrono::steady_clock::now();
    auto shape = std::make_shared<BuiltShape>();
    shape->key = req.key;
    shape->quality = quality;
    shape->text = req.text;
    shape->version = next_shape_version();
    std::unique_ptr<text3d::GlyphSource> source = factory.open(req.font, req.size, req.curve_tolerance);
    if (source) {
        // 制御文字 <s>: スタイルごとに字形の元を開く (開けなければ主のフォントで)
        text3d::TextMeshStyles styles;
        std::vector<std::unique_ptr<text3d::GlyphSource>> extra;
        const bool styled = req.styles.size() > 1 || !req.offsets.empty();
        if (styled) {
            styles.sources.assign(std::max<std::size_t>(req.styles.size(), 1), nullptr);
            styles.keys.assign(styles.sources.size(), 0u);
            for (std::size_t i = 1; i < req.styles.size(); ++i) {
                const text3d::RichStyle& st = req.styles[i];
                auto s = factory.open_styled(st.font, st.size, req.curve_tolerance, st.bold, st.italic);
                if (!s) continue;
                styles.sources[i] = s.get();
                // 作り置きの鍵: フォント・大きさ・太字・斜体から (0 は主なので避ける)
                std::uint32_t h = 2166136261u;
                const auto mix = [&](unsigned char c) { h = (h ^ c) * 16777619u; };
                for (const char c : st.font) mix(static_cast<unsigned char>(c));
                char buf[48];
                std::snprintf(buf, sizeof(buf), "|%g|%d%d", static_cast<double>(st.size), st.bold ? 1 : 0, st.italic ? 1 : 0);
                for (const char* c = buf; *c; ++c) mix(static_cast<unsigned char>(*c));
                styles.keys[i] = h == 0u ? 1u : h;
                extra.push_back(std::move(s));
            }
            styles.style_of = req.style_of;
            styles.offsets = req.offsets;
        }
        shape->mesh = std::make_shared<text3d::TextMesh>(
            text3d::build_text_mesh(req.text, *source, req.params, &slot.cache, styled ? &styles : nullptr));
        shape->ok = true;
    } else {
        shape->mesh = std::make_shared<text3d::TextMesh>();
    }
    shape->build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ++built;
    slot.key = std::move(req.key);
    slot.shape = std::move(shape);
    if (shared_ && quality == ShapeQuality::Final && slot.shape->ok) shared_->put(slot.shape);
    return slot.shape;
}

std::shared_ptr<const BuiltShape> ShapeBuilder::get_extrude(const Object& object, ShapeQuality quality) {
    Slot& slot = entries_[object.id].slots[quality == ShapeQuality::Draft ? 1 : 0];
    ExtrudeShapeRequest req = make_extrude_shape_request(object, quality);
    if (slot.shape && slot.key == req.key) return slot.shape;
    if (shared_ && quality == ShapeQuality::Final) {
        if (auto hit = shared_->find(req.key)) {
            ++shared_hits;
            slot.key = std::move(req.key);
            slot.shape = hit;
            return slot.shape;
        }
    }
    const auto t0 = std::chrono::steady_clock::now();
    auto shape = std::make_shared<BuiltShape>();
    shape->key = req.key;
    shape->quality = quality;
    shape->version = next_shape_version();
    shape->mesh = std::make_shared<text3d::TextMesh>(build_extrude_mesh(req, &slot.cache));
    shape->ok = !shape->mesh->empty();
    if (!shape->ok) shape->error = "形を作れません";
    shape->build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ++built;
    slot.key = std::move(req.key);
    slot.shape = std::move(shape);
    if (shared_ && quality == ShapeQuality::Final && slot.shape->ok) shared_->put(slot.shape);
    return slot.shape;
}

std::shared_ptr<const BuiltShape> ShapeBuilder::get_revolve(const Object& object, ShapeQuality quality) {
    Slot& slot = entries_[object.id].slots[quality == ShapeQuality::Draft ? 1 : 0];
    RevolveShapeRequest req = make_revolve_shape_request(object, quality);
    if (slot.shape && slot.key == req.key) return slot.shape;
    if (shared_ && quality == ShapeQuality::Final) {
        if (auto hit = shared_->find(req.key)) {
            ++shared_hits;
            slot.key = std::move(req.key);
            slot.shape = hit;
            return slot.shape;
        }
    }
    const auto t0 = std::chrono::steady_clock::now();
    auto shape = std::make_shared<BuiltShape>();
    shape->key = req.key;
    shape->quality = quality;
    shape->version = next_shape_version();
    shape->mesh = std::make_shared<text3d::TextMesh>(build_revolve_mesh(req.params, req.curve_tolerance));
    // 角度 0 で空なのは正しい形 (回し始め)。断面が無くて空のときだけ知らせる
    shape->ok = !shape->mesh->empty() || req.params.angle <= 0.0f;
    if (!shape->ok) shape->error = "断面がありません (軸の右に線か輪郭を描いてください)";
    shape->build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ++built;
    slot.key = std::move(req.key);
    slot.shape = std::move(shape);
    if (shared_ && quality == ShapeQuality::Final && slot.shape->ok) shared_->put(slot.shape);
    return slot.shape;
}

std::shared_ptr<const BuiltShape> ShapeBuilder::get_sweep(const Object& object, ShapeQuality quality) {
    Slot& slot = entries_[object.id].slots[quality == ShapeQuality::Draft ? 1 : 0];
    SweepShapeRequest req = make_sweep_shape_request(object, quality);
    if (slot.shape && slot.key == req.key) return slot.shape;
    if (shared_ && quality == ShapeQuality::Final) {
        if (auto hit = shared_->find(req.key)) {
            ++shared_hits;
            slot.key = std::move(req.key);
            slot.shape = hit;
            return slot.shape;
        }
    }
    const auto t0 = std::chrono::steady_clock::now();
    auto shape = std::make_shared<BuiltShape>();
    shape->key = req.key;
    shape->quality = quality;
    shape->version = next_shape_version();
    shape->mesh = std::make_shared<text3d::TextMesh>(build_sweep_mesh(req.params, req.curve_tolerance));
    // 範囲が空 (始め >= 終わり) で空なのは正しい形 (伸ばし始め)。断面・レールが無くて空のときだけ知らせる
    shape->ok = !shape->mesh->empty() || req.params.end <= req.params.start;
    if (!shape->ok) shape->error = "断面かレールがありません (どちらも線か輪郭を描いてください)";
    shape->build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ++built;
    slot.key = std::move(req.key);
    slot.shape = std::move(shape);
    if (shared_ && quality == ShapeQuality::Final && slot.shape->ok) shared_->put(slot.shape);
    return slot.shape;
}

bool has_draft_shape(const Object& o) {
    return o.type == ObjectType::Text || o.type == ObjectType::Extrude || o.type == ObjectType::Revolve ||
           o.type == ObjectType::Sweep ||
           (o.type == ObjectType::Model && model_format_of(o.model.file.path) == ModelFormat::Svg);
}

std::string ShapeBuilder::model_key(const Object& object, ShapeQuality quality) const {
    const bool draft = quality == ShapeQuality::Draft && has_draft_shape(object);
    return model_shape_key(object, find_asset(object.model.file, project_file), draft);
}

std::shared_ptr<const BuiltShape> ShapeBuilder::get_model(const Object& object, ShapeQuality quality) {
    // glTF・OBJ は粗い形を作らない (読んだ三角形をそのまま使うので、大きさを変えても重くない)
    const bool draft = quality == ShapeQuality::Draft && has_draft_shape(object);
    Slot& slot = entries_[object.id].slots[draft ? 1 : 0];
    const std::optional<FileStamp> stamp = find_asset(object.model.file, project_file);
    std::string key = model_shape_key(object, stamp, draft);
    if (slot.shape && slot.key == key) return slot.shape;
    if (shared_ && !draft) {
        if (auto hit = shared_->find(key)) {
            ++shared_hits;
            slot.key = std::move(key);
            slot.shape = hit;
            return slot.shape;
        }
    }
    const auto t0 = std::chrono::steady_clock::now();
    auto shape = std::make_shared<BuiltShape>();
    shape->key = key;
    shape->quality = draft ? ShapeQuality::Draft : ShapeQuality::Final;
    shape->version = next_shape_version();
    if (stamp) shape->model = models().get(*stamp);
    if (shape->model && shape->model->ok()) {
        shape->mesh = std::make_shared<text3d::TextMesh>(build_model_mesh(*shape->model, object, draft));
        shape->ok = !shape->mesh->empty();
        if (!shape->ok) shape->error = "描ける面がありません";
    } else {
        shape->error = !stamp ? std::string("ファイルが見つかりません") : shape->model->error;
    }
    if (!shape->ok) shape->mesh = std::make_shared<text3d::TextMesh>(build_missing_model_mesh(object));  // 代わりの箱
    shape->build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ++built;
    slot.key = std::move(key);
    slot.shape = std::move(shape);
    if (shared_ && !draft && slot.shape->ok) shared_->put(slot.shape);
    return slot.shape;
}

std::shared_ptr<const BuiltShape> ShapeBuilder::last(const std::string& object_id, ShapeQuality quality) const {
    const auto it = entries_.find(object_id);
    if (it == entries_.end()) return nullptr;
    if (quality == ShapeQuality::Draft && !it->second.last[1]) return it->second.last[0];  // 図形は本番だけ
    return it->second.last[quality == ShapeQuality::Draft ? 1 : 0];
}

void ShapeBuilder::prune(const Scene& scene) {
    // 形のあるオブジェクトの id の表で調べる (作り置きごとに全部を調べると数の 2 乗。S4-8)
    std::unordered_set<std::string_view> alive;
    alive.reserve(scene.objects.size());
    for (const Object& o : scene.objects) {
        if (has_shape(o)) alive.insert(o.id);
    }
    for (auto it = entries_.begin(); it != entries_.end();) {
        it = alive.count(it->first) ? std::next(it) : entries_.erase(it);
    }
    std::unordered_set<std::string_view> groups;
    for (const Object& o : scene.objects) {
        if (is_boolean_group(o)) groups.insert(o.id);
    }
    for (auto it = booleans_.begin(); it != booleans_.end();) {
        it = groups.count(it->first) ? std::next(it) : booleans_.erase(it);
    }
}

//---------------------------------------------------------------------
//	くり抜き・合体 (S6-6)
//---------------------------------------------------------------------
std::vector<const Object*> boolean_operands(std::span<const Object> objects, const Object& group) {
    std::vector<const Object*> out;
    if (!is_boolean_group(group)) return out;
    for (const Object& o : objects) {
        if (o.parent == group.id && o.visible && has_shape(o)) out.push_back(&o);
    }
    return out;
}

bool is_boolean_operand(const Scene& scene, const Object& object, const SceneIds* ids) {
    if (object.parent.empty() || !object.visible || !has_shape(object)) return false;
    const Object* parent = find_object(scene, object.parent, ids);
    return parent && is_boolean_group(*parent);
}

const std::shared_ptr<const BuiltShape>* BooleanShapes::find(std::string_view id) const {
    for (std::size_t i = 0; i < ids.size() && i < parts.size(); ++i) {
        if (ids[i] == id) return &parts[i];
    }
    return nullptr;
}

namespace {

constexpr char kOpenSolidError[] = "閉じた立体ではないので、くり抜き・合体に使えません";

// 子の形の座標 → グループの座標 (子の位置・回転・拡大率。モデルは見た目の大きさも掛ける)
text3d::Mat4 operand_matrix(const Object& o) {
    text3d::Mat4 m = transform_matrix(o.transform);
    if (const float s = model_draw_scale(o); s != 1.0f) {
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 3; ++c) m.m[r][c] *= s;
        }
    }
    return m;
}

void append_g(std::string& k, float v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.9g,", static_cast<double>(v));
    k += buf;
}

// 形に焼き込む変形 (使うものだけ)
void append_deform_key(std::string& k, const Object& o) {
    for (const Deformer& d : o.deforms) {
        if (!d.enabled) continue;
        k += "|d";
        k += std::to_string(static_cast<int>(d.type));
        k += std::to_string(static_cast<int>(d.axis));
        k += ':';
        append_g(k, d.amount);
        append_g(k, d.direction);
        append_g(k, d.base);
        append_g(k, d.wavelength);
        append_g(k, d.phase);
        if (d.type != DeformType::Noise) continue;
        k += std::to_string(static_cast<int>(d.noise));
        k += std::to_string(d.detail);
        k += ':';
        for (const float v : {d.axes.x, d.axes.y, d.axes.z, d.offset.x, d.offset.y, d.offset.z}) append_g(k, v);
    }
}

// 残った面全部の外接直方体 (グループの座標)
std::optional<text3d::Bounds> bounds_in_group(std::span<const text3d::TextMesh* const> meshes,
                                              std::span<const text3d::Mat4> matrices) {
    std::optional<text3d::Bounds> out;
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        if (!meshes[i]) continue;
        for (const auto* list : {&meshes[i]->glyphs, &meshes[i]->borders}) {
            for (const text3d::ExtrudedGlyph& g : *list) {
                for (const auto* tris : {&g.walls, &g.caps}) {
                    for (const text3d::MeshVertex& v : *tris) {
                        const text3d::Vec4 q = matrices[i] * text3d::Vec4{v.pos.x, v.pos.y, v.pos.z, 1.0f};
                        if (!out) out = text3d::Bounds{{q.x, q.y, q.z}, {q.x, q.y, q.z}};
                        out->min = {std::min(out->min.x, q.x), std::min(out->min.y, q.y), std::min(out->min.z, q.z)};
                        out->max = {std::max(out->max.x, q.x), std::max(out->max.y, q.y), std::max(out->max.z, q.z)};
                    }
                }
            }
        }
    }
    return out;
}

}  // namespace

DrawDeform draw_deform(const Scene& scene, const Object& object, const text3d::TextMesh& mesh, const SceneIds* ids) {
    DrawDeform d;
    if (!is_boolean_operand(scene, object, ids)) {
        if (object.deforms.empty()) return d;
        d.ops = resolve_deforms(object.deforms, mesh.bounds);
        d.eps = deform_epsilon(d.ops, mesh.bounds);
        return d;
    }
    const Object* group = find_object(scene, object.parent, ids);
    if (!group || group->deforms.empty() || !mesh.group_bounds) return d;
    d.to = operand_matrix(object);
    const std::optional<text3d::Mat4> from = inverse_transform(d.to);
    if (!from) return d;  // 拡大率 0: 見えない
    d.from = *from;
    d.in_group = true;
    d.ops = resolve_deforms(group->deforms, *mesh.group_bounds);
    d.eps = deform_epsilon(d.ops, *mesh.group_bounds);
    return d;
}

std::optional<text3d::Bounds> deformed_group_bounds(const Object& group, const BooleanShapes* shapes) {
    if (!is_boolean_group(group) || !shapes) return std::nullopt;
    for (const auto& p : shapes->parts) {
        if (!p || !p->mesh || !p->mesh->group_bounds) continue;
        const std::vector<DeformOp> ops = resolve_deforms(group.deforms, *p->mesh->group_bounds);
        if (ops.empty()) return std::nullopt;
        return deformed_bounds(ops, *p->mesh->group_bounds);
    }
    return std::nullopt;
}

std::shared_ptr<const BooleanShapes> ShapeBuilder::combine(const Object& group, std::span<const Object* const> operands,
                                                           std::span<const std::shared_ptr<const BuiltShape>> bases) {
    const std::shared_ptr<const BooleanShapes> base = combine_uncut(group, operands, bases);
    BooleanEntry& entry = booleans_[group.id];
    const text3d::Bounds* box = nullptr;
    bool draft = false, shareable = shared_ != nullptr;
    for (std::size_t i = 0; i < base->parts.size(); ++i) {
        const auto& p = base->parts[i];
        if (!p || !p->mesh) continue;
        if (p->mesh->group_bounds) box = &*p->mesh->group_bounds;
        draft = draft || p->quality == ShapeQuality::Draft;
        shareable = shareable && i < bases.size() && bases[i] && bases[i]->ok && !bases[i]->key.empty();
    }
    const SlicePlan plan = box && !group.deforms.empty() ? slice_plan(group.deforms, *box, draft) : SlicePlan{};
    if (plan.empty()) {
        entry.cut = nullptr;
        return base;
    }
    std::string key = base->key;
    append_slice_key(key, plan);
    // 元の部分の版も見る (同じ鍵でも作り直したら切り直す)
    std::string local_key = key;
    for (const auto& p : base->parts) local_key += "#" + std::to_string(p ? p->version : 0);
    if (entry.cut && entry.cut->key == local_key) return entry.cut;
    shareable = shareable && !draft;

    const auto t0 = std::chrono::steady_clock::now();
    auto out = std::make_shared<BooleanShapes>(*base);
    out->key = local_key;
    out->triangles = 0;
    SlicePlan fitted = plan;
    if (plan.max_edge > 0.0f) {
        double area = 0.0;
        for (std::size_t i = 0; i < base->parts.size() && i < operands.size(); ++i) {
            const text3d::Mat4 to = operand_matrix(*operands[i]);
            if (base->parts[i] && base->parts[i]->mesh) area += mesh_area(*base->parts[i]->mesh, &to);
        }
        fitted = fit_edge(plan, area);
    }
    for (std::size_t i = 0; i < out->parts.size() && i < operands.size(); ++i) {
        const auto& p = base->parts[i];
        if (!p || !p->mesh) continue;
        const std::string part_key = key + "#" + std::to_string(i);
        if (shareable) {
            if (auto hit = shared_->find(part_key)) {
                ++shared_hits;
                out->triangles += hit->mesh->triangle_count;
                out->parts[i] = std::move(hit);
                continue;
            }
        }
        const text3d::Mat4 to = operand_matrix(*operands[i]);
        const std::optional<text3d::Mat4> from = inverse_transform(to);
        if (!from) continue;
        auto part = std::make_shared<BuiltShape>(*p);
        part->mesh = std::make_shared<const text3d::TextMesh>(slice_mesh(*p->mesh, fitted, to, *from));
        part->key = part_key;
        part->version = next_shape_version();
        out->triangles += part->mesh->triangle_count;
        if (shareable) shared_->put(part);
        out->parts[i] = std::move(part);
    }
    out->build_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    entry.cut = out;
    return entry.cut;
}

std::shared_ptr<const BooleanShapes> ShapeBuilder::combine_uncut(const Object& group, std::span<const Object* const> operands,
                                                                 std::span<const std::shared_ptr<const BuiltShape>> bases) {
    BooleanEntry& entry = booleans_[group.id];
    const std::size_t n = std::min(operands.size(), bases.size());
    // 鍵: 子ごとに 形の鍵 + 変形 + 組み合わせ方 + 位置 (行列)
    std::string key = "B|" + group.id;
    std::vector<std::string> solid_keys(n);
    bool shareable = shared_ != nullptr, draft = false;
    for (std::size_t i = 0; i < n; ++i) {
        const Object& o = *operands[i];
        const auto& b = bases[i];
        key += '|';
        key += o.id;
        if (!b || !b->mesh) {
            key += ":-";
            continue;
        }
        std::string sk = b->key.empty() ? "#v" + std::to_string(b->version) : b->key;
        shareable = shareable && !b->key.empty();
        draft = draft || b->quality == ShapeQuality::Draft;
        append_deform_key(sk, o);
        key += ':';
        key += sk;
        key += '|';
        if (i > 0) key += boolean_op_name(o.boolean_op);
        key += '|';
        const text3d::Mat4 m = operand_matrix(o);
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 4; ++c) append_g(key, m.m[r][c]);
        }
        solid_keys[i] = std::move(sk);
    }
    if (entry.result && entry.result->key == key) return entry.result;
    shareable = shareable && !draft;

    auto out = std::make_shared<BooleanShapes>();
    out->key = key;
    out->ids.resize(n);
    out->parts.resize(n);
    out->closed.resize(n, false);
    for (std::size_t i = 0; i < n; ++i) out->ids[i] = operands[i]->id;

    // 共有の作り置き (エディタが作った本番の結果をメディアオブジェクトが使う)
    if (shareable && n > 0) {
        bool all = true;
        for (std::size_t i = 0; i < n && all; ++i) {
            if (!bases[i] || !bases[i]->mesh) continue;
            out->parts[i] = shared_->find(key + "#" + std::to_string(i));
            all = out->parts[i] != nullptr;
        }
        if (all) {
            ++shared_hits;
            for (std::size_t i = 0; i < n; ++i) {
                if (!out->parts[i]) continue;
                out->closed[i] = out->parts[i]->error != kOpenSolidError;
                out->triangles += out->parts[i]->mesh ? out->parts[i]->mesh->triangle_count : 0;
            }
            out->ok = n > 0 && out->closed[0] && out->parts[0];
            entry.result = out;
            return entry.result;
        }
        std::fill(out->parts.begin(), out->parts.end(), nullptr);
    }

    const auto t0 = std::chrono::steady_clock::now();
    std::vector<BooleanInput> inputs(n);
    std::unordered_set<std::string> used;
    for (std::size_t i = 0; i < n; ++i) {
        const Object& o = *operands[i];
        const auto& b = bases[i];
        if (!b || !b->mesh) continue;
        const std::string slot_key = o.id + (b->quality == ShapeQuality::Draft ? "|D" : "|F");
        used.insert(slot_key);
        SolidSlot& ss = entry.solids[slot_key];
        const std::string versioned = solid_keys[i] + "#" + std::to_string(b->version);
        if (!ss.solid || ss.key != versioned) {
            // 変形は CPU で形に掛けてから組み合わせる (曲げた筒で曲がった穴を開ける。描くときは掛けない)
            ss.mesh = o.deforms.empty() ? b->mesh : std::make_shared<const text3d::TextMesh>(deform_mesh(*b->mesh, o.deforms));
            ss.solid = make_boolean_solid(*ss.mesh);
            ss.key = versioned;
        }
        inputs[i].mesh = ss.mesh.get();
        inputs[i].solid = ss.solid;
        inputs[i].matrix = operand_matrix(o);
        inputs[i].op = o.boolean_op;
    }
    for (auto it = entry.solids.begin(); it != entry.solids.end();) {
        it = used.count(it->first) ? std::next(it) : entry.solids.erase(it);
    }
    BooleanResult r = boolean_meshes(inputs);
    std::vector<const text3d::TextMesh*> part_meshes(n, nullptr);
    std::vector<text3d::Mat4> part_matrices(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (!bases[i] || !bases[i]->mesh) continue;
        part_meshes[i] = &r.parts[i].mesh;
        part_matrices[i] = operand_matrix(*operands[i]);
    }
    const std::optional<text3d::Bounds> group_bounds = bounds_in_group(part_meshes, part_matrices);
    for (std::size_t i = 0; i < n; ++i) r.parts[i].mesh.group_bounds = group_bounds;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    out->ok = r.ok;
    out->triangles = r.triangles;
    out->build_ms = ms;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& b = bases[i];
        if (!b || !b->mesh) continue;
        auto part = std::make_shared<BuiltShape>(*b);
        part->mesh = std::make_shared<const text3d::TextMesh>(std::move(r.parts[i].mesh));
        part->key = key + "#" + std::to_string(i);
        part->uncut_key = b->base_key();
        part->version = next_shape_version();
        part->build_ms = ms;
        out->closed[i] = r.parts[i].closed;
        if (!r.parts[i].closed) part->error = kOpenSolidError;
        if (!r.parts[i].used || !r.ok) out->triangles += part->mesh->triangle_count;
        if (shareable && b->ok) shared_->put(part);
        out->parts[i] = std::move(part);
    }
    ++built;
    entry.result = out;
    return entry.result;
}

std::shared_ptr<const BuiltShape> ShapeBuilder::get_in_scene(const Scene& scene, const Object& object, ShapeQuality quality,
                                                             GlyphSourceFactory& factory, const SceneIds* ids) {
    if (!is_boolean_operand(scene, object, ids)) return get(object, quality, factory, &scene);
    const Object* group = find_object(scene, object.parent, ids);
    const std::vector<const Object*> operands = boolean_operands(scene.objects, *group);
    std::vector<std::shared_ptr<const BuiltShape>> bases(operands.size());
    for (std::size_t i = 0; i < operands.size(); ++i) bases[i] = get(*operands[i], quality, factory, &scene);
    const std::shared_ptr<const BooleanShapes> res = combine(*group, operands, bases);
    if (const auto* p = res->find(object.id); p && *p) return *p;
    return get(object, quality, factory, &scene);
}

}  // namespace scene3d
