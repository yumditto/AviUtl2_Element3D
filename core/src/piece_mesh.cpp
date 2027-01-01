#include "piece_mesh.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "text3d/tessellate.hpp"

namespace text3d::detail {

namespace {

// 字形の形を、表と同じ分け方で分ける。大きさと折れ線の細かさが違うので、字形の枠にそろえた矩形が一番近いものを、同じパーツとみなす
void prepare_split(TextMeshCache::Glyph& g, const std::shared_ptr<const GlyphPieces>& source) {
    if (g.piece_source == source) return;
    g.piece_source = source;
    g.wall_piece.clear();
    g.cap_piece.clear();
    g.piece_borders = {};
    Vec2 lo{1e30f, 1e30f}, hi{-1e30f, -1e30f};
    for (const Contour& c : g.shape.boundaries) {
        for (const Vec2& p : c) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
        }
    }
    const Vec2 from = source->hi - source->lo, to = hi - lo;
    const float size = std::max(to.x, to.y) / std::max(std::max(from.x, from.y), 1e-6f);  // 文字の大きさ (px)
    g.split = find_pieces(g.shape.boundaries, kTinyPiece * size * size);
    g.split_of.assign(g.split.size(), 0);
    const auto unit = [](Vec2 p, Vec2 a, Vec2 d) { return Vec2{d.x > 0.0f ? (p.x - a.x) / d.x : 0.0f, d.y > 0.0f ? (p.y - a.y) / d.y : 0.0f}; };
    for (std::size_t i = 0; i < g.split.size(); ++i) {
        const Vec2 a = unit(g.split[i].lo, lo, to), b = unit(g.split[i].hi, lo, to);
        float near = std::numeric_limits<float>::infinity();
        for (std::size_t k = 0; k < source->pieces.size(); ++k) {
            const Vec2 c = unit(source->pieces[k].lo, source->lo, from), d = unit(source->pieces[k].hi, source->lo, from);
            const float off = std::abs(a.x - c.x) + std::abs(a.y - c.y) + std::abs(b.x - d.x) + std::abs(b.y - d.y);
            if (off < near) {
                near = off;
                g.split_of[i] = static_cast<int>(k);
            }
        }
    }
}

// 三角形の重心のあるパーツ。側面は輪郭の上にあるので、面の向きの逆へ少し入った所で見る
std::vector<std::uint16_t> piece_of_triangles(const TriangleList& list, const std::vector<Piece>& pieces, Vec2 origin, float step) {
    std::vector<std::uint16_t> out(list.size() / 3, 0);
    if (pieces.size() < 2) return out;
    for (std::size_t t = 0; t < out.size(); ++t) {
        const MeshVertex* v = &list[t * 3];
        Vec2 p{(v[0].pos.x + v[1].pos.x + v[2].pos.x) / 3.0f - origin.x, (v[0].pos.y + v[1].pos.y + v[2].pos.y) / 3.0f - origin.y};
        // 角を丸めた法線は 3 頂点で違うので、辺の向きから出した面の法線を使う
        const Vec3 w = triangle_winding_normal(v);
        const float l = std::sqrt(w.x * w.x + w.y * w.y);
        if (l > 0.0f) p = p + Vec2{w.x / l, w.y / l} * step;  // winding_normal は外向きの逆
        out[t] = static_cast<std::uint16_t>(std::max(piece_at(pieces, p), 0));
    }
    return out;
}

Vec3 center_of(const ExtrudedGlyph& g) {
    const Bounds b = compute_bounds(g.caps.empty() ? g.walls : g.caps);
    return (b.min + b.max) * 0.5f;
}

void add_layers(ExtrudedGlyph& g, const std::vector<BorderLayerMesh>& layers, Vec2 origin) {
    for (const BorderLayerMesh& layer : layers) {
        for (const auto& [from, to] : {std::pair(&layer.mesh.walls, &g.walls), std::pair(&layer.mesh.caps, &g.caps)}) {
            const std::size_t first = to->size();
            to->insert(to->end(), from->begin(), from->end());
            for (std::size_t i = first; i < to->size(); ++i) {
                (*to)[i].pos.x += origin.x;
                (*to)[i].pos.y += origin.y;
            }
        }
    }
}

// 文字ごとの縁取りの底。パーツが離れたときに、縁取りの穴から向こうが見えないようにふさぐ (動かないときは文字の中に隠れる)
void add_floor(ExtrudedGlyph& g, const FlatShape& shape, const BorderLayerMesh& first, const ExtrudeZ& z, Vec2 origin) {
    const float front = std::max(z.side_front + kPieceBorderGap, first.z.front), back = z.side_back - kPieceBorderGap;
    if (!(back > front)) return;
    const std::size_t at = g.caps.size();
    append_cap(g.caps, shape, front, true, origin);
    append_cap(g.caps, shape, back, false, origin);
    for (std::size_t i = at; i < g.caps.size(); ++i) g.caps[i].face.layer = static_cast<std::uint8_t>(first.layer);
}

}  // namespace

void split_extruded(TextMeshCache::Glyph& glyph, const PieceJob& job, const ExtrudedGlyph& whole, std::vector<ExtrudedGlyph>& out,
                    std::vector<BorderShift>& border_shift) {
    prepare_split(glyph, job.letter.glyph);
    const std::size_t count = job.letter.groups.size();
    std::vector<std::size_t> group(glyph.split.size());  // split の番号 → まとめた後の番号
    for (std::size_t i = 0; i < group.size(); ++i) group[i] = static_cast<std::size_t>(job.letter.group_of[static_cast<std::size_t>(glyph.split_of[i])]);

    const Bounds box = compute_bounds(whole.caps.empty() ? whole.walls : whole.caps);
    const float step = std::max(box.max.x - box.min.x, box.max.y - box.min.y) * 1e-4f;
    if (glyph.wall_piece.size() * 3 != whole.walls.size()) glyph.wall_piece = piece_of_triangles(whole.walls, glyph.split, job.origin, step);
    if (glyph.cap_piece.size() * 3 != whole.caps.size()) glyph.cap_piece = piece_of_triangles(whole.caps, glyph.split, job.origin, step);

    std::vector<ExtrudedGlyph> made(count);
    const auto deal = [&](const TriangleList& from, const std::vector<std::uint16_t>& piece, TriangleList ExtrudedGlyph::*to) {
        std::vector<std::size_t> size(count, 0);
        for (const std::uint16_t p : piece) size[group[p]] += 3;
        for (std::size_t i = 0; i < count; ++i) (made[i].*to).reserve(size[i]);
        for (std::size_t t = 0; t < piece.size(); ++t) {
            TriangleList& list = made[group[piece[t]]].*to;
            const auto at = from.begin() + static_cast<std::ptrdiff_t>(t * 3);
            list.insert(list.end(), at, at + 3);
        }
    };
    deal(whole.walls, glyph.wall_piece, &ExtrudedGlyph::walls);
    deal(whole.caps, glyph.cap_piece, &ExtrudedGlyph::caps);

    const bool borders = !job.params.borders.layers.empty();
    const float parity = job.odd ? kGlyphBorderParityGap : 0.0f;
    std::vector<BorderShift> shift(count);
    std::vector<Vec3> center(count);
    for (std::size_t i = 0; i < count; ++i) center[i] = center_of(made[i]);  // 中心は縁取りを除いて決める
    if (borders && !job.params.pieces.letter_borders) {
        std::vector<std::vector<Contour>> regions(count);
        for (std::size_t i = 0; i < glyph.split.size(); ++i) {
            regions[group[i]].insert(regions[group[i]].end(), glyph.split[i].contours.begin(), glyph.split[i].contours.end());
        }
        const std::vector<PieceBorderMesh>& made_borders = build_piece_borders(regions, job.z, job.params.borders, glyph.piece_borders);
        for (std::size_t i = 0; i < count; ++i) {
            add_layers(made[i], made_borders[i].layers, job.origin);
            const float front = piece_border_shift(piece_border_step(made_borders[i].step, job.odd));
            shift[i] = {front, made_borders[i].step == 0 ? parity : -front, parity};  // 背面は立体の中の方へ (全体の範囲を変えない)
        }
    }
    const auto add = [&](ExtrudedGlyph& g, int piece, Vec3 at, BorderShift back) {
        if (g.empty()) return;
        g.text_index = whole.text_index;
        g.piece = piece;
        g.center = at;
        g.letter_center = whole.center;
        out.push_back(std::move(g));
        border_shift.push_back(back);
    };
    for (std::size_t i = 0; i < count; ++i) add(made[i], static_cast<int>(i), center[i], shift[i]);
    if (borders && job.params.pieces.letter_borders) {
        BorderBase base;
        base.boundaries = glyph.shape.boundaries;
        base.z = job.z;
        const std::vector<BorderLayerMesh> layers = build_borders(base, job.params.borders, &glyph.borders);
        if (!layers.empty()) {
            ExtrudedGlyph plate;
            add_layers(plate, layers, job.origin);
            add_floor(plate, glyph.shape, layers.front(), job.z, job.origin);
            add(plate, kLetterBorder, whole.center, {parity, parity, parity});
        }
    }
}

void shift_borders(ExtrudedGlyph& g, BorderShift shift) {
    if (shift.front == 0.0f && shift.back == 0.0f && shift.side == 0.0f) return;
    // 縁ごとの、面 (前面・背面・受け皿) の奥行き。側面とベベルの頂点も、面とつながっている所は面と一緒にずらす (すき間を作らない)
    struct Face {
        float z;
        float shift;
    };
    struct Layer {
        std::vector<Face> faces;
        float front = -std::numeric_limits<float>::max(), back = std::numeric_limits<float>::max();  // ずらした後の、一番手前と一番奥の面
        const Face* find(float z) const {
            for (const Face& f : faces) {
                if (std::abs(f.z - z) < 1e-3f) return &f;
            }
            return nullptr;
        }
    };
    std::vector<Layer> layers;
    for (const MeshVertex& v : g.caps) {
        if (v.face.layer == 0) continue;
        if (layers.size() <= v.face.layer) layers.resize(v.face.layer + std::size_t{1});
        Layer& l = layers[v.face.layer];
        if (!l.find(v.pos.z)) l.faces.push_back({v.pos.z, v.face.group == FaceGroup::Front ? shift.front : shift.back});
    }
    for (Layer& l : layers) {
        if (l.faces.empty()) continue;
        const auto [lo, hi] = std::minmax_element(l.faces.begin(), l.faces.end(), [](const Face& a, const Face& b) { return a.z < b.z; });
        l.front = lo->z + lo->shift;
        l.back = hi->z + hi->shift;
    }
    for (TriangleList* list : {&g.walls, &g.caps}) {
        for (MeshVertex& v : *list) {
            if (v.face.layer == 0) continue;
            const Layer* l = v.face.layer < layers.size() ? &layers[v.face.layer] : nullptr;
            if (const Face* f = l ? l->find(v.pos.z) : nullptr) {
                v.pos.z += f->shift;
                continue;
            }
            v.pos.z += shift.side;
            // ベベルの途中の段が、立体の中へ下げた面より外に残らないようにする
            if (l && l->front < l->back) v.pos.z = std::clamp(v.pos.z, l->front, l->back);
        }
    }
}

}  // namespace text3d::detail
