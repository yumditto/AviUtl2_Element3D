#include "text3d/extrude.hpp"

#include <algorithm>
#include <cmath>


namespace text3d {

namespace {

constexpr float kMinEdgeLength = 1e-5f;

Vec3 to_vec3(Vec2 p, float z) { return {p.x, p.y, z}; }

// 辺 a→b の外向き 2D 法線 (規約: 塗りつぶし領域は進行方向の右 → 外側は左)。
// y 下向き画面で 進行方向 d の左は (d.y, -d.x)
Vec2 edge_outward_normal(Vec2 a, Vec2 b) {
    const Vec2 d = b - a;
    const float len = length(d);
    if (len < kMinEdgeLength) return {};
    return Vec2{d.y, -d.x} * (1.0f / len);
}

Vec2 normalize2(Vec2 v) {
    const float len = length(v);
    return len > 0.0f ? v * (1.0f / len) : v;
}

// out に extra 個足す前の領域確保。ちょうどの大きさで reserve すると、輪郭ごとに何度も呼ばれたとき毎回
// 全体を作り直して写す (頂点数の 2 乗の時間になる) ので、足りないときだけ倍々に広げる
void reserve_more(TriangleList& out, size_t extra) {
    const size_t need = out.size() + extra;
    if (need > out.capacity()) out.reserve(std::max(need, out.capacity() * 2));
}

}  // namespace

void append_side_walls(TriangleList& out, const Contour& raw, float smooth_angle_deg, float zf, float zb, Vec2 offset) {
    // 長さゼロの辺を取り除いた輪郭で作る (ベベルの段 0 も同じ処理で、頂点がそろう)
    const Contour c = remove_short_edges(raw, kMinEdgeLength);
    const size_t n = c.size();
    if (n < 3) return;

    std::vector<Vec2> edge_normal(n);  // 辺 i = c[i] → c[i+1]
    for (size_t i = 0; i < n; ++i) edge_normal[i] = edge_outward_normal(c[i], c[(i + 1) % n]);

    // 頂点 i で前後の辺 (i-1, i) を滑らかにつなぐか
    const float cos_limit = std::cos(std::clamp(smooth_angle_deg, 0.0f, 180.0f) * 3.14159265358979f / 180.0f);
    std::vector<Vec2> vertex_normal(n);
    std::vector<bool> smooth(n);
    for (size_t i = 0; i < n; ++i) {
        const Vec2 prev = edge_normal[(i + n - 1) % n];
        const Vec2 next = edge_normal[i];
        smooth[i] = dot(prev, next) >= cos_limit;
        vertex_normal[i] = normalize2(prev + next);
        if (length(vertex_normal[i]) == 0.0f) smooth[i] = false;  // 折り返し (180度) は平均できない
    }

    // uv は途中の値 (extrude.hpp): 輪郭に沿った長さと全長。進む向きは外から見て左なので、全長から引いて右へ増やす
    float total = 0.0f;
    for (size_t i = 0; i < n; ++i) total += length(c[(i + 1) % n] - c[i]);
    float along = 0.0f;

    const FaceId face{FaceGroup::Side, 0};
    const ColorRGBA col{};
    reserve_more(out, n * 6);
    for (size_t i = 0; i < n; ++i) {
        const size_t j = (i + 1) % n;
        const Vec2 en = edge_normal[i];
        const Vec2 n0 = smooth[i] ? vertex_normal[i] : en;
        const Vec2 n1 = smooth[j] ? vertex_normal[j] : en;
        const Vec3 nn0{n0.x, n0.y, 0.0f};
        const Vec3 nn1{n1.x, n1.y, 0.0f};
        const Vec2 p0 = c[i] + offset;
        const Vec2 p1 = c[j] + offset;
        const float next = i + 1 < n ? along + length(c[j] - c[i]) : total;
        MeshVertex v0f{to_vec3(p0, zf), nn0, col, face};
        v0f.uv = {total - along, total};
        MeshVertex v0b = v0f;
        v0b.pos.z = zb;
        MeshVertex v1f{to_vec3(p1, zf), nn1, col, face};
        v1f.uv = {total - next, total};
        MeshVertex v1b = v1f;
        v1b.pos.z = zb;
        along = next;
        // 外から見て時計回り (winding_normal が外向き法線の逆向き) になる順
        out.insert(out.end(), {v0f, v1b, v1f, v0f, v0b, v1b});
    }
}

void append_cap(TriangleList& out, const FlatShape& shape, float z, bool front, Vec2 offset) {
    const Vec3 normal{0.0f, 0.0f, front ? -1.0f : 1.0f};
    const FaceId face{front ? FaceGroup::Front : FaceGroup::Back, 0};
    const size_t tri_count = shape.cap_indices.size() / 3;
    reserve_more(out, tri_count * 3);
    for (size_t t = 0; t < tri_count; ++t) {
        const Vec2 a = shape.cap_vertices[shape.cap_indices[t * 3 + 0]] + offset;
        const Vec2 b = shape.cap_vertices[shape.cap_indices[t * 3 + 1]] + offset;
        const Vec2 c = shape.cap_vertices[shape.cap_indices[t * 3 + 2]] + offset;
        // 前面: tessellate() の三角形は手前から見て時計回りなのでそのまま
        // 背面: 奥から見ると左右が反転するので頂点順を逆にする
        out.push_back({to_vec3(a, z), normal, {}, face});
        if (front) {
            out.push_back({to_vec3(b, z), normal, {}, face});
            out.push_back({to_vec3(c, z), normal, {}, face});
        } else {
            out.push_back({to_vec3(c, z), normal, {}, face});
            out.push_back({to_vec3(b, z), normal, {}, face});
        }
    }
}

namespace {

// ベベルの帯。front = true なら前面側 (段 0 が z_side、最後の段が z_cap = 前面)、false なら背面側
void add_bevel(TriangleList& out, const BevelShape& bevel, const std::vector<BevelProfilePoint>& profile, float z_side,
               bool front, Vec2 offset) {
    const float sign = front ? -1.0f : 1.0f;  // 前面へ向かう z の向き
    const FaceGroup group = front ? FaceGroup::FrontBevel : FaceGroup::BackBevel;
    // uv は途中の値 (extrude.hpp): 断面の点から前面の縁までの斜面の長さを、平面での幅より長い分だけ外へずらす
    // (前面から続けて斜面を平らに開いた位置。急な斜面でも画像が伸びない)
    std::vector<float> unroll(profile.size(), 0.0f);
    for (size_t i = profile.size(); i-- > 1;) {
        const float across = profile[i].inset - profile[i - 1].inset;
        const float up = profile[i].rise - profile[i - 1].rise;
        unroll[i - 1] = unroll[i] + std::sqrt(across * across + up * up) - across;
    }
    const size_t tri_count = bevel.band.size() / 3;
    reserve_more(out, tri_count * 3);
    for (size_t t = 0; t < tri_count; ++t) {
        const FaceId face{group, bevel.band_segment[t]};
        MeshVertex v[3];
        for (size_t k = 0; k < 3; ++k) {
            const BevelCorner& c = bevel.band[t * 3 + k];
            const size_t level = std::min<size_t>(c.level, profile.size() - 1);
            const BevelProfilePoint& pp = profile[level];
            const Vec2 p = c.pos + offset;
            // 外向きが 0 の三角形は、1 つの段の上にある平らな三角形なので前面の向き
            const bool flat = c.outward.x == 0.0f && c.outward.y == 0.0f;
            const Vec3 normal = flat ? Vec3{0.0f, 0.0f, sign}
                                     : Vec3{c.outward.x * pp.normal_out, c.outward.y * pp.normal_out, sign * pp.normal_up};
            v[k] = {to_vec3(p, z_side + sign * pp.rise), normal, {}, face};
            v[k].uv = c.outward * unroll[level];
        }
        // 帯の三角形は前面側から見て時計回り。背面側は左右が反転するので逆にする
        if (front) {
            out.insert(out.end(), {v[0], v[1], v[2]});
        } else {
            out.insert(out.end(), {v[0], v[2], v[1]});
        }
    }
}

int clamped_segments(const BevelParams& b) { return std::clamp(b.segments, 1, kMaxBevelSegments); }

}  // namespace

BevelShape prepare_bevel(const FlatShape& shape, const ExtrudeParams& params) {
    const BevelParams& b = params.bevel;
    if (b.sides == BevelSides::None || shape.empty()) return {};
    // 2D の形は幅と段の割り方だけで決まる (奥行き方向の長さは extrude() で与える)
    const auto profile = sample_bevel_profile(b.profile, clamped_segments(b), b.width, 1.0f);
    std::vector<float> insets;
    insets.reserve(profile.size());
    for (const auto& p : profile) insets.push_back(p.inset);
    return build_bevel_shape(shape, insets, params.smooth_angle_deg, b.notch);
}

ExtrudeZ extrude_z_range(const ExtrudeParams& params, bool has_bevel) {
    ExtrudeZ r;
    const float depth = std::isfinite(params.depth) ? std::max(params.depth, 0.0f) : 0.0f;
    r.front = -depth * 0.5f;
    r.back = depth * 0.5f;
    const BevelParams& bp = params.bevel;
    r.front_bevel = has_bevel && bp.sides != BevelSides::None;
    r.back_bevel = r.front_bevel && bp.sides == BevelSides::Both;
    // ベベルの奥行き方向の長さは、押し出しの奥行きを超えないように抑える
    const float max_bevel_depth = r.back_bevel ? depth * 0.5f : depth;
    r.bevel_depth =
        r.front_bevel ? std::clamp(std::isfinite(bp.depth) ? bp.depth : 0.0f, 0.0f, max_bevel_depth) : 0.0f;
    r.side_front = r.front_bevel ? r.front + r.bevel_depth : r.front;
    r.side_back = r.back_bevel ? r.back - r.bevel_depth : r.back;
    return r;
}

bool bevel_usable(const BevelShape& bevel, const ExtrudeParams& params) {
    return params.bevel.sides != BevelSides::None && !bevel.empty() &&
           bevel.levels == bevel_profile_point_count(params.bevel.profile, clamped_segments(params.bevel));
}

ExtrudedGlyph extrude(const FlatShape& shape, const BevelShape& bevel, const ExtrudeParams& params, Vec2 offset) {
    ExtrudedGlyph g;
    if (shape.empty()) return g;

    const BevelParams& bp = params.bevel;
    const ExtrudeZ z = extrude_z_range(params, bevel_usable(bevel, params));

    append_cap(g.caps, z.front_bevel ? bevel.face : shape, z.front, true, offset);
    append_cap(g.caps, z.back_bevel ? bevel.face : shape, z.back, false, offset);

    if (z.front_bevel) {
        const auto profile = sample_bevel_profile(bp.profile, clamped_segments(bp), bp.width, z.bevel_depth);
        add_bevel(g.walls, bevel, profile, z.side_front, true, offset);
        if (z.back_bevel) add_bevel(g.walls, bevel, profile, z.side_back, false, offset);
    }
    if (params.side_walls && z.side_back > z.side_front) {
        for (const auto& contour : shape.boundaries) {
            append_side_walls(g.walls, contour, params.smooth_angle_deg, z.side_front, z.side_back, offset);
        }
    }

    const Bounds b = compute_bounds(g.caps.empty() ? g.walls : g.caps);
    g.center = (b.min + b.max) * 0.5f;
    return g;
}

ExtrudedGlyph extrude(const FlatShape& shape, const ExtrudeParams& params, Vec2 offset) {
    return extrude(shape, prepare_bevel(shape, params), params, offset);
}

}  // namespace text3d
