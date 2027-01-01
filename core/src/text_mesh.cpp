#include "text3d/text_mesh.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

#include "piece_mesh.hpp"
#include "text3d/parallel.hpp"
#include "text3d/tessellate.hpp"

namespace text3d {

namespace {

bool same_outline(const Outline& a, const Outline& b) {
    return a.fill_rule == b.fill_rule && same_contours(a.contours, b.contours);
}

// ベベルの 2D (prepare_bevel の結果) を決める値が同じか。深さは押し出しだけで使うので見ない
bool same_bevel_2d(const BevelParams& a, const BevelParams& b) {
    return a.sides == b.sides && a.profile == b.profile && a.width == b.width && a.segments == b.segments &&
           a.notch == b.notch;
}

// 文字列から分けた 1 文字 (M2-83): 効果・画像の範囲を、元の文字列の範囲まで広げる。形と bounds は変えない
// 縁取りの範囲は、自分の形からではなく、太さの値から決める。角の丸みは折れ線なので、外へ広がる量が字ごとに 0.01 px ほど違い、
// 同じ文字列の効果が 1 組にまとまらなくなる (とがった角の縁取りでは、元の文字列の範囲より、角の先の分だけ狭い)
void widen_to_whole(TextMesh& mesh, const TextPart& part, const TextMeshParams& params) {
    mesh.part = part;
    if (mesh.glyphs.empty()) return;
    mesh.letters_bounds = grown(mesh.letters_bounds, part.lo, part.hi);
    std::array<bool, kMaxBorderLayers + 1> used{}, side{};
    const std::array<float, 4> box{mesh.letters_bounds.min.x, mesh.letters_bounds.min.y, mesh.letters_bounds.max.x, mesh.letters_bounds.max.y};
    for (auto* glyphs : {&mesh.glyphs, &mesh.borders}) {
        for (ExtrudedGlyph& g : *glyphs) {
            for (TriangleList* list : {&g.walls, &g.caps}) {
                for (MeshVertex& v : *list) {
                    if (v.face.layer > kMaxBorderLayers) continue;
                    used[v.face.layer] = true;
                    if (v.face.group == FaceGroup::Side && v.face.segment == kSideSegmentPlain) side[v.face.layer] = true;
                    if (v.face.layer == 0) continue;
                    v.glyph_lo_x = box[0];  // 縁取りの「文字の矩形」は、文字列全体のもの (stamp_rest_positions と同じ)
                    v.glyph_lo_y = box[1];
                    v.glyph_hi_x = box[2];
                    v.glyph_hi_y = box[3];
                }
            }
        }
    }
    mesh.whole_bounds = mesh.letters_bounds;
    float outward = 0.0f;  // 文字から、この縁の外側の端まで
    for (std::size_t i = 0; i < used.size(); ++i) {
        // 1 つおきに下げた分は、範囲に入れない (文字分解では、まだ下げていない)
        const float back = i > 0 && !params.pieces.table ? (params.odd_borders ? kGlyphBorderParityGap : 0.0f) + params.border_shift : 0.0f;
        float step = 0.0f;
        if (i > 0 && i <= params.borders.layers.size()) {
            const BorderLayerParams& layer = params.borders.layers[i - 1];
            outward += std::max(layer.width, 0.0f);
            if (side_steps_active(layer.steps)) step = std::max(layer.steps.height, 0.0f);
        }
        if (used[i]) {
            Bounds b = grown(mesh.layer_bounds[i], part.lo, part.hi);
            b.min = {snapped(mesh.letters_bounds.min.x - outward - step), snapped(mesh.letters_bounds.min.y - outward - step), b.min.z - back};
            b.max = {snapped(mesh.letters_bounds.max.x + outward + step), snapped(mesh.letters_bounds.max.y + outward + step), b.max.z - back};
            mesh.layer_bounds[i] = b;
            Bounds& all = mesh.whole_bounds;
            all.min = {std::min(all.min.x, b.min.x), std::min(all.min.y, b.min.y), std::min(all.min.z, b.min.z)};
            all.max = {std::max(all.max.x, b.max.x), std::max(all.max.y, b.max.y), std::max(all.max.z, b.max.z)};
        }
        if (side[i]) mesh.side_z[i] = {snapped(mesh.side_z[i].x + part.lo.z - back), snapped(mesh.side_z[i].y + part.hi.z - back)};
    }
}

}  // namespace

TextMesh build_text_mesh(std::u32string_view text, GlyphSource& source, const TextMeshParams& params,
                         TextMeshCache* cache, const TextMeshStyles* styles) {
    TextMesh mesh;
    TextMeshCache local;
    TextMeshCache& tc = cache ? *cache : local;
    tc.rebuilt_shapes = 0;
    tc.rebuilt_bevels = 0;
    const FontMetrics metrics = source.metrics();
    // 文字ごとのスタイル (制御文字)。無ければ全部主のフォント
    const auto style_at = [&](std::size_t i) -> std::size_t {
        if (!styles || i >= styles->style_of.size()) return 0;
        const std::size_t s = styles->style_of[i];
        return s < styles->sources.size() ? s : 0;
    };
    const auto source_at = [&](std::size_t i) -> GlyphSource& {
        const std::size_t s = style_at(i);
        GlyphSource* src = styles && s < styles->sources.size() ? styles->sources[s] : nullptr;
        return src ? *src : source;
    };
    const auto key_at = [&](std::size_t i, char32_t c) -> std::uint64_t {
        const std::size_t s = style_at(i);
        const std::uint64_t k = styles && s < styles->keys.size() ? styles->keys[s] : 0u;
        return (k << 32) | static_cast<std::uint64_t>(c);
    };
    const auto offset_at = [&](std::size_t i) -> Offset3 {
        return styles && i < styles->offsets.size() ? styles->offsets[i] : Offset3{};
    };
    if (styles && !styles->sources.empty()) {
        std::vector<FontMetrics> style_metrics(styles->sources.size());
        for (std::size_t s = 0; s < style_metrics.size(); ++s) {
            style_metrics[s] = styles->sources[s] ? styles->sources[s]->metrics() : metrics;
        }
        mesh.layout = layout_text_styled(
            text, metrics, params.layout, [&](std::size_t i, char32_t c) { return source_at(i).glyph(c).advance; },
            [&](std::size_t i) { return style_metrics[style_at(i)]; });
    } else {
        mesh.layout = layout_text(text, metrics, params.layout, [&](char32_t c) { return source.glyph(c).advance; });
    }
    bool z_offsets = false;
    for (auto& placed : mesh.layout.glyphs) {
        const Offset3 o = offset_at(placed.text_index);
        placed.origin.x += o.x;
        placed.origin.y += o.y;
        z_offsets = z_offsets || o.z != 0.0f;
    }

    // 同じ文字の三角形分割・ベベルの輪郭づくりは1回だけ行う (作り置きがあれば前回のものを使う)
    std::unordered_map<std::uint64_t, TextMeshCache::Glyph> used;  // この文字列で使った文字 (最後に作り置きと入れ替える)
    // 奥行きのずれがある文字は縁取りも一緒にずらすので、縁取りは文字ごとに作る
    const bool per_glyph_borders = (params.borders_per_glyph || z_offsets || params.pieces.table) && !params.borders.layers.empty();
    const bool text_bevel = params.extrude.bevel.sides != BevelSides::None && params.extrude.bevel.width > 0.0f;
    const ExtrudeZ text_z = extrude_z_range(params.extrude, text_bevel);
    bool has_bounds = false;
    const auto add_bounds = [&](const ExtrudedGlyph& g) {
        const Bounds gb = compute_bounds(g.caps.empty() ? g.walls : g.caps);
        const Bounds wb = g.walls.empty() ? gb : compute_bounds(g.walls);
        const Vec3 lo{std::min(gb.min.x, wb.min.x), std::min(gb.min.y, wb.min.y), std::min(gb.min.z, wb.min.z)};
        const Vec3 hi{std::max(gb.max.x, wb.max.x), std::max(gb.max.y, wb.max.y), std::max(gb.max.z, wb.max.z)};
        if (!has_bounds) {
            mesh.bounds = {lo, hi};
            has_bounds = true;
        } else {
            mesh.bounds.min = {std::min(mesh.bounds.min.x, lo.x), std::min(mesh.bounds.min.y, lo.y),
                               std::min(mesh.bounds.min.z, lo.z)};
            mesh.bounds.max = {std::max(mesh.bounds.max.x, hi.x), std::max(mesh.bounds.max.y, hi.y),
                               std::max(mesh.bounds.max.z, hi.z)};
        }
    };
    // 文字の 2D (三角形分割とベベル) を用意する。前回と同じアウトライン・ベベルなら作り直さない。
    // 字形は順に読み (GlyphSource はスレッドに対応していない)、作り直しは文字ごとに独立なのでコアに分ける
    std::vector<std::uint64_t> unique_cps;
    for (const auto& placed : mesh.layout.glyphs) {
        const std::uint64_t key = key_at(placed.text_index, placed.code_point);
        if (used.count(key)) continue;
        const GlyphData& data = source_at(placed.text_index).glyph(placed.code_point);
        TextMeshCache::Glyph g;
        const auto old = tc.glyphs.find(key);
        if (old != tc.glyphs.end() && old->second.has_shape && same_outline(old->second.outline, data.outline)) {
            g = std::move(old->second);
            old->second.has_shape = false;  // 中身は移したので、途中で例外になっても使わない
        } else {
            g.outline = data.outline;
        }
        used.emplace(key, std::move(g));
        unique_cps.push_back(key);
    }
    std::vector<TextMeshCache::Glyph*> work(unique_cps.size());
    std::vector<char> new_shape(unique_cps.size(), 0), new_bevel(unique_cps.size(), 0);
    for (size_t i = 0; i < unique_cps.size(); ++i) work[i] = &used.at(unique_cps[i]);
    parallel_for(work.size(), [&](size_t i) {
        TextMeshCache::Glyph& g = *work[i];
        if (!g.has_shape) {
            g.shape = tessellate(g.outline);
            g.has_shape = true;
            g.piece_source.reset();
            new_shape[i] = 1;
        }
        if (!g.has_bevel || !same_bevel_2d(g.bevel_params, params.extrude.bevel) ||
            g.smooth_angle_deg != params.extrude.smooth_angle_deg) {
            g.bevel = prepare_bevel(g.shape, params.extrude);
            g.bevel_params = params.extrude.bevel;
            g.smooth_angle_deg = params.extrude.smooth_angle_deg;
            g.has_bevel = true;
            g.wall_piece.clear();
            g.cap_piece.clear();
            new_bevel[i] = 1;
        }
    });
    for (size_t i = 0; i < work.size(); ++i) {
        tc.rebuilt_shapes += new_shape[i];
        tc.rebuilt_bevels += new_bevel[i];
        if (work[i]->shape.empty() && !work[i]->outline.empty()) ++mesh.failed_glyphs;
    }
    // 縁取りの土台: 並べた位置での全文字の境界輪郭
    const bool want_borders = !params.borders.layers.empty();
    BorderBase border_base;
    std::vector<float> piece_shift;  // 文字分解: mesh.glyphs ごとの、縁取りを奥へずらす量 (最後に掛ける)
    std::size_t letter_count = 0;    // 形のある文字の数
    for (const auto& placed : mesh.layout.glyphs) {
        TextMeshCache::Glyph& prepared = used.at(key_at(placed.text_index, placed.code_point));
        if (prepared.shape.empty()) continue;
        ExtrudedGlyph g = extrude(prepared.shape, prepared.bevel, params.extrude, placed.origin);
        if (g.empty()) continue;
        g.text_index = placed.text_index;
        const bool odd = (letter_count++ % 2 == 1) != params.odd_borders;
        const LetterPieces* pieces = params.pieces.table ? params.pieces.table->find(placed.text_index) : nullptr;
        if (pieces && pieces->glyph && !pieces->groups.empty()) {
            const std::size_t first = mesh.glyphs.size();
            piece_shift.resize(first, 0.0f);
            detail::split_extruded(prepared, {*pieces, params, text_z, placed.origin, odd}, g, mesh.glyphs, piece_shift);
            for (std::size_t i = first; i < mesh.glyphs.size(); ++i) {
                ExtrudedGlyph& part = mesh.glyphs[i];
                if (const float dz = offset_at(placed.text_index).z; dz != 0.0f) {
                    for (TriangleList* list : {&part.walls, &part.caps}) translate(*list, Vec3{0.0f, 0.0f, dz});
                    part.center.z += dz;
                    part.letter_center.z += dz;
                }
                mesh.triangle_count += (part.walls.size() + part.caps.size()) / 3;
                add_bounds(part);
            }
            continue;
        }
        if (per_glyph_borders) {
            BorderBase base;
            base.boundaries = prepared.shape.boundaries;
            base.z = text_z;
            const std::vector<BorderLayerMesh> layers = build_borders(base, params.borders, &prepared.borders);
            const Vec3 shift{placed.origin.x, placed.origin.y, odd ? kGlyphBorderParityGap : 0.0f};
            for (const auto& layer : layers) {
                TriangleList walls = layer.mesh.walls;
                TriangleList caps = layer.mesh.caps;
                translate(walls, shift);
                translate(caps, shift);
                g.walls.insert(g.walls.end(), walls.begin(), walls.end());
                g.caps.insert(g.caps.end(), caps.begin(), caps.end());
            }
        }
        if (const float dz = offset_at(placed.text_index).z; dz != 0.0f) {
            translate(g.walls, Vec3{0.0f, 0.0f, dz});
            translate(g.caps, Vec3{0.0f, 0.0f, dz});
            g.center.z += dz;
        }
        mesh.triangle_count += (g.walls.size() + g.caps.size()) / 3;
        add_bounds(g);
        if (want_borders && !per_glyph_borders) {
            for (const auto& c : prepared.shape.boundaries) {
                Contour moved;
                moved.reserve(c.size());
                for (const auto& p : c) moved.push_back(p + placed.origin);
                border_base.boundaries.push_back(std::move(moved));
            }
        }
        mesh.glyphs.push_back(std::move(g));
    }

    if (want_borders && !per_glyph_borders && !border_base.boundaries.empty()) {
        // 文字の z の範囲は extrude() と同じ規則。ベベルの 2D が作れなかった文字があっても、指定どおりとみなす
        border_base.z = text_z;
        for (auto& layer : build_borders(border_base, params.borders, &tc.borders)) {
            if (layer.mesh.empty()) continue;
            if (const float back = (params.odd_borders ? kGlyphBorderParityGap : 0.0f) + params.border_shift; back != 0.0f) {
                translate(layer.mesh.walls, Vec3{0.0f, 0.0f, back});
                translate(layer.mesh.caps, Vec3{0.0f, 0.0f, back});
            }
            mesh.triangle_count += (layer.mesh.walls.size() + layer.mesh.caps.size()) / 3;
            add_bounds(layer.mesh);
            mesh.borders.push_back(std::move(layer.mesh));
        }
    }
    tc.glyphs = std::move(used);
    stamp_rest_positions(mesh);
    if (params.part) widen_to_whole(mesh, *params.part, params);
    finish_extrude_uvs(mesh);
    if (params.pieces.table) {
        mesh.pieces = params.pieces.table;
        // 縁取りを奥へずらす。効果や画像の範囲は、ずらす前の位置で決めてあるので、分けないときと同じ見た目になる
        for (std::size_t i = 0; i < piece_shift.size(); ++i) {
            if (piece_shift[i] == 0.0f) continue;
            for (TriangleList* list : {&mesh.glyphs[i].walls, &mesh.glyphs[i].caps}) {
                for (MeshVertex& v : *list) {
                    if (v.face.layer == 0) continue;
                    v.pos.z += piece_shift[i];
                    mesh.bounds.max.z = std::max(mesh.bounds.max.z, v.pos.z);
                }
            }
        }
    }
    return mesh;
}

namespace {

// 途中の uv → 最後の値の換算 (範囲ごと)
struct UvFrame {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float inv_w = 1.0f, inv_h = 1.0f;
    float inv_tile = 1.0f;  // 1 / 側面の画像 1 枚の大きさ
};

UvFrame uv_frame(const Bounds& box) {
    constexpr float kMinSpan = 1e-3f;
    const float w = std::max(box.max.x - box.min.x, kMinSpan), h = std::max(box.max.y - box.min.y, kMinSpan);
    return {box.min.x, box.min.y, box.min.z, 1.0f / w, 1.0f / h, 1.0f / std::sqrt(w * h)};
}

void finish_uv(MeshVertex& v, const UvFrame& f) {
    if (extrude_side_vertex(v)) {
        const float total = v.uv.y;
        const float turns = total * f.inv_tile;  // 一周に並ぶ画像の数
        // 四捨五入 (std::round は遅い環境があるので整数で。頂点ごとに通る)
        const auto repeats = static_cast<float>(static_cast<int>(std::min(turns, 1e6f) + 0.5f));
        const float per_px = repeats >= 1.0f && total > 0.0f ? repeats / total : f.inv_tile;
        v.uv = {v.uv.x * per_px, (v.pos.z - f.z) * f.inv_tile};
    } else {
        v.uv = {(v.pos.x + v.uv.x - f.x) * f.inv_w, (v.pos.y + v.uv.y - f.y) * f.inv_h};
    }
}

}  // namespace

void finish_extrude_uvs(TriangleList& tris, const Bounds& box) {
    const UvFrame f = uv_frame(box);
    for (MeshVertex& v : tris) finish_uv(v, f);
}

void finish_extrude_uvs(TextMesh& mesh) {
    std::array<UvFrame, kMaxBorderLayers + 1> frames;
    for (std::size_t i = 0; i < frames.size(); ++i) frames[i] = uv_frame(mesh.layer_bounds[i]);
    std::vector<TriangleList*> lists;
    std::size_t vertices = 0;
    for (auto* glyphs : {&mesh.glyphs, &mesh.borders}) {
        for (ExtrudedGlyph& g : *glyphs) {
            lists.push_back(&g.walls);
            lists.push_back(&g.caps);
            vertices += g.walls.size() + g.caps.size();
        }
    }
    const auto finish = [&](std::size_t i) {
        for (MeshVertex& v : *lists[i]) finish_uv(v, frames[std::min<std::size_t>(v.face.layer, kMaxBorderLayers)]);
    };
    constexpr std::size_t kParallelVertices = std::size_t{1} << 16;  // 小さい形はスレッドに分ける方が遅い
    if (vertices >= kParallelVertices) {
        parallel_for(lists.size(), finish);
    } else {
        for (std::size_t i = 0; i < lists.size(); ++i) finish(i);
    }
}

void stamp_rest_positions(TextMesh& mesh) {
    // 文字ごとの外接矩形 (文字そのもの = layer 0 の頂点。文字ごとの縁取りは含めない)
    bool any = false;
    Vec3 all_lo{}, all_hi{};
    std::vector<std::array<float, 4>> boxes(mesh.glyphs.size());
    std::size_t letter_first = 0;  // 今の文字の始め (文字分解では、パーツがいくつか続く)
    for (std::size_t i = 0; i < mesh.glyphs.size(); ++i) {
        const ExtrudedGlyph& g = mesh.glyphs[i];
        bool found = false;
        std::array<float, 4> b{};
        Vec3 zlo{}, zhi{};
        for (const TriangleList* list : {&g.caps, &g.walls}) {
            for (const MeshVertex& v : *list) {
                if (v.face.layer != 0) continue;
                if (!found) {
                    b = {v.pos.x, v.pos.y, v.pos.x, v.pos.y};
                    zlo = zhi = v.pos;
                    found = true;
                }
                b[0] = std::min(b[0], v.pos.x);
                b[1] = std::min(b[1], v.pos.y);
                b[2] = std::max(b[2], v.pos.x);
                b[3] = std::max(b[3], v.pos.y);
                zlo.z = std::min(zlo.z, v.pos.z);
                zhi.z = std::max(zhi.z, v.pos.z);
            }
        }
        boxes[i] = b;
        if (!found) continue;
        // 文字分解: 矩形は文字のもの (同じ文字のパーツを合わせる)
        if (g.piece == kWholeLetter || mesh.glyphs[letter_first].piece == kWholeLetter || mesh.glyphs[letter_first].text_index != g.text_index) letter_first = i;
        if (letter_first < i) {
            const std::array<float, 4>& f = boxes[letter_first];
            const std::array<float, 4> letter{std::min(f[0], b[0]), std::min(f[1], b[1]), std::max(f[2], b[2]), std::max(f[3], b[3])};
            std::fill(boxes.begin() + static_cast<std::ptrdiff_t>(letter_first), boxes.begin() + static_cast<std::ptrdiff_t>(i) + 1, letter);
        }
        if (!any) {
            all_lo = {b[0], b[1], zlo.z};
            all_hi = {b[2], b[3], zhi.z};
            any = true;
        } else {
            all_lo = {std::min(all_lo.x, b[0]), std::min(all_lo.y, b[1]), std::min(all_lo.z, zlo.z)};
            all_hi = {std::max(all_hi.x, b[2]), std::max(all_hi.y, b[3]), std::max(all_hi.z, zhi.z)};
        }
    }
    mesh.letters_bounds = any ? Bounds{all_lo, all_hi} : Bounds{};
    const std::array<float, 4> whole{all_lo.x, all_lo.y, all_hi.x, all_hi.y};
    const auto stamp = [](TriangleList& list, const std::array<float, 4>& own, const std::array<float, 4>& border_box,
                          std::uint32_t letter) {
        for (MeshVertex& v : list) {
            v.rest = v.pos;
            v.letter = letter;
            const std::array<float, 4>& b = v.face.layer == 0 ? own : border_box;
            v.glyph_lo_x = b[0];
            v.glyph_lo_y = b[1];
            v.glyph_hi_x = b[2];
            v.glyph_hi_y = b[3];
        }
    };
    for (std::size_t i = 0; i < mesh.glyphs.size(); ++i) {
        const auto letter = static_cast<std::uint32_t>(std::min<std::size_t>(mesh.glyphs[i].text_index, kNoLetter - 1));
        stamp(mesh.glyphs[i].caps, boxes[i], whole, letter);
        stamp(mesh.glyphs[i].walls, boxes[i], whole, letter);
    }
    for (ExtrudedGlyph& b : mesh.borders) {
        stamp(b.caps, whole, whole, kNoLetter);
        stamp(b.walls, whole, whole, kNoLetter);
    }
    // 側面の奥行きの範囲 (縁ごと)
    std::array<bool, kMaxBorderLayers + 1> seen{};
    const auto side_range = [&](const TriangleList& list) {
        for (const MeshVertex& v : list) {
            // ふつうの側面だけ (縁取りの溝の壁は内側の縁の高さにあるので数えない。3Dシーンで変更)
            if (v.face.group != FaceGroup::Side || v.face.segment != kSideSegmentPlain || v.face.layer > kMaxBorderLayers) {
                continue;
            }
            Vec2& r = mesh.side_z[v.face.layer];
            if (!seen[v.face.layer]) {
                r = {v.pos.z, v.pos.z};
                seen[v.face.layer] = true;
            } else {
                r = {std::min(r.x, v.pos.z), std::max(r.y, v.pos.z)};
            }
        }
    };
    for (const ExtrudedGlyph& g : mesh.glyphs) side_range(g.walls);
    for (const ExtrudedGlyph& b : mesh.borders) side_range(b.walls);
    // 縁ごとの外接直方体
    std::array<bool, kMaxBorderLayers + 1> seen_layer{};
    const auto layer_range = [&](const TriangleList& list) {
        for (const MeshVertex& v : list) {
            if (v.face.layer > kMaxBorderLayers) continue;
            Bounds& b = mesh.layer_bounds[v.face.layer];
            if (!seen_layer[v.face.layer]) {
                b = {v.pos, v.pos};
                seen_layer[v.face.layer] = true;
            } else {
                b.min = {std::min(b.min.x, v.pos.x), std::min(b.min.y, v.pos.y), std::min(b.min.z, v.pos.z)};
                b.max = {std::max(b.max.x, v.pos.x), std::max(b.max.y, v.pos.y), std::max(b.max.z, v.pos.z)};
            }
        }
    };
    for (const ExtrudedGlyph& g : mesh.glyphs) {
        layer_range(g.caps);
        layer_range(g.walls);
    }
    for (const ExtrudedGlyph& b : mesh.borders) {
        layer_range(b.caps);
        layer_range(b.walls);
    }
}

std::size_t triangle_count(const ExtrudedGlyph& g) {
    if (!g.indices.empty()) return g.indices.size() / 3 + g.caps.size() / 3;
    return (g.walls.size() + g.caps.size()) / 3;
}

void append_triangles(const ExtrudedGlyph& g, TriangleList& out) {
    if (g.indices.empty()) {
        out.insert(out.end(), g.walls.begin(), g.walls.end());
    } else {
        const std::size_t n = g.indices.size() / 3 * 3;
        out.reserve(out.size() + n + g.caps.size());
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint32_t k = g.indices[i];
            out.push_back(k < g.walls.size() ? g.walls[k] : MeshVertex{});
        }
    }
    out.insert(out.end(), g.caps.begin(), g.caps.end());
}

TriangleList concat_triangles(const TextMesh& mesh) {
    std::size_t n = 0;
    for (const auto& g : mesh.glyphs) n += triangle_count(g) * 3;
    for (const auto& g : mesh.borders) n += triangle_count(g) * 3;
    TriangleList out;
    out.reserve(n);
    for (const auto& g : mesh.glyphs) append_triangles(g, out);
    for (const auto& g : mesh.borders) append_triangles(g, out);
    return out;
}

}  // namespace text3d
