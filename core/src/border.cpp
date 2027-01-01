#include "text3d/border.hpp"

// Clipper2 のヘッダは MSVC の /W4 で C4702 (到達しないコード) を出す (bevel.cpp と同じ対処)
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4702)
#endif
#include <clipper2/clipper.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include "clipper_transpose.hpp"

#include <algorithm>
#include <cmath>

#include "text3d/parallel.hpp"
#include "text3d/tessellate.hpp"

namespace text3d {

namespace {

// Clipper2 の座標の精度 (小数点以下の桁数)。bevel.cpp と同じ 0.001px 単位
constexpr int kClipperPrecision = 3;
// 丸い角を折れ線にするときの最大のずれ (px)。字形の曲線の許容誤差 (0.25px) より細かくする
constexpr double kArcTolerance = 0.05;
// 丸い角の縁を文字の外形から一度に広げるとき、内側の外形と合わせなくてもはみ出さない太さ (px)。
// 円弧の折れ線は本当の円より最大 kArcTolerance だけ内側にあるので、その 2 倍を取る
constexpr float kRoundNestGap = static_cast<float>(kArcTolerance) * 2.0f;
// とがった角を伸ばす上限 (広げる量の何倍まで)。これより鋭い角は平らに切る
constexpr double kMiterLimit = 3.0;

Clipper2Lib::PathsD to_paths(const std::vector<Contour>& region) {
    Clipper2Lib::PathsD paths;
    paths.reserve(region.size());
    for (const auto& c : region) {
        if (c.size() < 3) continue;
        Clipper2Lib::PathD p;
        p.reserve(c.size());
        bool ok = true;
        for (const auto& v : c) {
            ok = ok && std::isfinite(v.x) && std::isfinite(v.y);
            p.emplace_back(v.x, v.y);
        }
        if (ok) paths.push_back(std::move(p));
    }
    return paths;
}

std::vector<Contour> to_contours(const Clipper2Lib::PathsD& paths) {
    std::vector<Contour> out;
    out.reserve(paths.size());
    for (const auto& p : paths) {
        if (p.size() < 3) continue;
        Contour c;
        c.reserve(p.size());
        for (const auto& v : p) c.push_back({static_cast<float>(v.x), static_cast<float>(v.y)});
        out.push_back(std::move(c));
    }
    return out;
}

Clipper2Lib::JoinType to_join(BorderJoin join) {
    switch (join) {
        case BorderJoin::Miter: return Clipper2Lib::JoinType::Miter;
        case BorderJoin::Square: return Clipper2Lib::JoinType::Square;
        case BorderJoin::Round: break;
    }
    return Clipper2Lib::JoinType::Round;
}

void shift_z(ExtrudeZ& z, float dz) {
    z.front += dz;
    z.back += dz;
    z.side_front += dz;
    z.side_back += dz;
}

void shift_z(TriangleList& tris, float dz) {
    for (auto& v : tris) v.pos.z += dz;
}

// ベベルの断面で、輪郭から inset だけ内側の点の rise (側面の端から前面へ向かう高さ)
float rise_at(const std::vector<BevelProfilePoint>& profile, float inset) {
    if (profile.empty()) return 0.0f;
    if (inset <= profile.front().inset) return profile.front().rise;
    for (size_t i = 1; i < profile.size(); ++i) {
        const BevelProfilePoint& a = profile[i - 1];
        const BevelProfilePoint& b = profile[i];
        if (inset <= b.inset) {
            const float span = b.inset - a.inset;
            const float t = span > 0.0f ? (inset - a.inset) / span : 1.0f;
            return a.rise + (b.rise - a.rise) * t;
        }
    }
    return profile.back().rise;
}

// 平面の輪 (face - inner) の三角形分割 (z によらないので、縁の 2D と一緒に覚えておく)
FlatShape ring_shape(const std::vector<Contour>& face, const std::vector<Contour>& inner) {
    const std::vector<Contour> ring = subtract_region(face, inner);
    if (ring.empty()) return {};
    Outline o;
    o.contours = ring;
    o.fill_rule = FillRule::NonZero;
    return tessellate(o);
}

// 内側の外形に沿って、内側を向いた壁 (溝の壁) を足す
void append_groove_walls(TriangleList& out, const std::vector<Contour>& inner, float smooth_angle_deg, float zf,
                         float zb) {
    if (!(zb > zf)) return;
    const std::size_t start = out.size();
    for (const auto& c : inner) {
        Contour reversed(c.rbegin(), c.rend());
        append_side_walls(out, reversed, smooth_angle_deg, zf, zb);
    }
    // 溝の陰影・側面の範囲 (TextMesh::side_z) には数えない印 (3Dシーンで追加)
    for (std::size_t i = start; i < out.size(); ++i) out[i].face.segment = kSideSegmentInnerWall;
}

void finish_glyph(ExtrudedGlyph& g, int layer) {
    const auto tag = [layer](TriangleList& tris) {
        for (auto& v : tris) v.face.layer = static_cast<std::uint8_t>(layer);
    };
    tag(g.walls);
    tag(g.caps);
    if (g.empty()) {
        g.center = {};
        return;
    }
    const Bounds b = compute_bounds(g.caps.empty() ? g.walls : g.caps);
    g.center = (b.min + b.max) * 0.5f;
}

// transposed: x と y を入れ替えて処理する。丸い角を分ける点の位置 (一番細かい線がどちらの端に来るか) が変わる
std::vector<Contour> offset_paths(Clipper2Lib::PathsD paths, bool transposed, float distance, BorderJoin join) {
    if (transposed) detail::clipper_transpose(paths, false);
    // 重なりを合わせて向きをそろえてから広げる (InflatePaths は向きのそろった入力を前提とする)
    Clipper2Lib::PathsD merged = Clipper2Lib::Union(paths, Clipper2Lib::FillRule::NonZero, kClipperPrecision);
    if (std::isfinite(distance) && distance != 0.0f && !merged.empty()) {
        merged = Clipper2Lib::InflatePaths(merged, distance, to_join(join), Clipper2Lib::EndType::Polygon, kMiterLimit,
                                           kClipperPrecision, kArcTolerance);
        // 結果の向きを規約 (外周が正) にそろえる
        merged = Clipper2Lib::Union(merged, Clipper2Lib::FillRule::NonZero, kClipperPrecision);
    }
    if (transposed) detail::clipper_transpose(merged, true);
    return to_contours(merged);
}

}  // namespace

std::vector<Contour> offset_region(const std::vector<Contour>& region, float distance, BorderJoin join) {
    Clipper2Lib::PathsD paths = to_paths(region);
    if (paths.empty()) return {};
    // 横長なら x と y を入れ替えて処理する (速い。形は同じ。clipper_transpose.hpp)
    const bool wide = detail::clipper_wide(paths);
    return offset_paths(std::move(paths), wide, distance, join);
}

std::vector<Contour> subtract_region(const std::vector<Contour>& a, const std::vector<Contour>& b) {
    Clipper2Lib::PathsD pa = to_paths(a);
    if (pa.empty()) return {};
    Clipper2Lib::PathsD pb = to_paths(b);
    const bool transposed = detail::clipper_wide(pa);
    if (transposed) {
        detail::clipper_transpose(pa, false);
        detail::clipper_transpose(pb, false);
    }
    Clipper2Lib::PathsD result = pb.empty() ? Clipper2Lib::Union(pa, Clipper2Lib::FillRule::NonZero, kClipperPrecision)
                                            : Clipper2Lib::Difference(pa, pb, Clipper2Lib::FillRule::NonZero,
                                                                      kClipperPrecision);
    if (transposed) detail::clipper_transpose(result, true);
    return to_contours(result);
}

bool same_contours(const std::vector<Contour>& a, const std::vector<Contour>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const Contour& ca = a[i];
        const Contour& cb = b[i];
        if (ca.size() != cb.size()) return false;
        for (size_t k = 0; k < ca.size(); ++k) {
            if (ca[k].x != cb[k].x || ca[k].y != cb[k].y) return false;
        }
    }
    return true;
}

namespace {

// 縁の 2D (外形・三角形分割・ベベルの 2D) を決める値が同じか (ベベルの深さ・厚み・奥ずらしは 3D 側)
bool same_layer_2d(const BorderLayerParams& a, const BorderLayerParams& b) {
    return a.width == b.width && a.join == b.join && a.bevel.sides == b.bevel.sides &&
           a.bevel.profile == b.bevel.profile && a.bevel.width == b.bevel.width && a.bevel.segments == b.bevel.segments;
}

bool same_steps(const SideStepParams& a, const SideStepParams& b) {
    const bool on = side_steps_active(a);
    if (on != side_steps_active(b)) return false;
    return !on || (a.count == b.count && a.width == b.width && a.height == b.height);
}

bool same_layer_3d(const BorderLayerParams& a, const BorderLayerParams& b) {
    return same_layer_2d(a, b) && a.thickness == b.thickness && a.step_back == b.step_back &&
           a.bevel.depth == b.bevel.depth && same_steps(a.steps, b.steps);
}

// 側面の段: 側面 (z0〜z1) のうち帯の所を、外形を高さだけ広げた (縮めた) 輪郭の側面に置き換え、
// 帯の上下を外形との間の輪でふさぐ。帯の外の側面はそのまま (溝の陰影を当てる)
void apply_side_steps(TriangleList& walls, BorderBuildCache::Layer& e, const SideStepParams& st, BorderJoin join,
                      float z0, float z1, float smooth_angle_deg) {
    if (!side_steps_active(st) || !(z1 > z0)) return;
    const int n = std::min(st.count, kMaxSideGrooves);
    std::vector<Vec2> bands;
    for (int k = 1; k <= n; ++k) {
        const Vec2 b = side_groove_band(k, n, st.width, z0, z1);
        if (b.y > b.x) bands.push_back(b);
    }
    if (bands.empty()) {
        for (const auto& c : e.shape.boundaries) append_side_walls(walls, c, smooth_angle_deg, z0, z1);
        return;
    }
    if (!e.has_step || e.step_height != st.height) {
        e.step_contours = offset_region(e.shape.boundaries, st.height, join);
        Outline o;
        o.contours = st.height > 0.0f ? subtract_region(e.step_contours, e.shape.boundaries)
                                      : subtract_region(e.shape.boundaries, e.step_contours);
        o.fill_rule = FillRule::NonZero;
        e.step_ring = o.contours.empty() ? FlatShape{} : tessellate(o);
        e.step_height = st.height;
        e.has_step = true;
    }
    // ふつうの側面は帯の外の範囲だけ (押し出しでは側面を作っていない)
    float from = z0;
    for (const Vec2& b : bands) {
        if (b.x > from) {
            for (const auto& c : e.shape.boundaries) append_side_walls(walls, c, smooth_angle_deg, from, b.x);
        }
        from = b.y;
    }
    if (z1 > from) {
        for (const auto& c : e.shape.boundaries) append_side_walls(walls, c, smooth_angle_deg, from, z1);
    }
    // 帯の面と上下の面。出した帯: 上下の面は帯の一部 (底の質感)。下げた帯: 上下の面は縁の壁 (縁の質感)
    const bool out = st.height > 0.0f;
    TriangleList parts;
    for (const Vec2& b : bands) {
        const std::size_t band_start = parts.size();
        for (const auto& c : e.step_contours) append_side_walls(parts, c, smooth_angle_deg, b.x, b.y);
        for (std::size_t i = band_start; i < parts.size(); ++i) parts[i].face.segment = kSideSegmentStepBand;
        // 手前の面: 出した帯なら手前 (-z) を向き、下げた帯なら奥 (+z、へこみの中) を向く。奥の面はその逆
        const std::size_t cap_start = parts.size();
        append_cap(parts, e.step_ring, b.x, out);
        append_cap(parts, e.step_ring, b.y, !out);
        for (std::size_t i = cap_start; i < parts.size(); ++i) {
            parts[i].face.group = FaceGroup::Side;
            parts[i].face.segment = out ? kSideSegmentStepBand : kSideSegmentStepWall;
        }
    }
    walls.insert(walls.end(), parts.begin(), parts.end());
}

bool same_z(const ExtrudeZ& a, const ExtrudeZ& b) {
    return a.front == b.front && a.back == b.back && a.side_front == b.side_front && a.side_back == b.side_back &&
           a.bevel_depth == b.bevel_depth && a.front_bevel == b.front_bevel && a.back_bevel == b.back_bevel;
}

ExtrudeParams layer_extrude_params(const BorderLayerParams& lp, float base_depth, float smooth_angle_deg) {
    ExtrudeParams ep;
    ep.depth = (std::isfinite(lp.thickness) && lp.thickness > 0.0f) ? lp.thickness : base_depth;
    ep.smooth_angle_deg = smooth_angle_deg;
    ep.bevel = lp.bevel;
    return ep;
}

// 縁の z の範囲: 前面を内側の前面から「奥ずらし」だけ奥へ置いたもの
ExtrudeZ placed_layer_z(const BorderLayerParams& lp, const ExtrudeParams& ep, const BevelShape& bevel,
                        const ExtrudeZ& inner_z) {
    ExtrudeZ z = extrude_z_range(ep, bevel_usable(bevel, ep));
    const float step = std::isfinite(lp.step_back) ? std::max(lp.step_back, 0.0f) : 0.0f;
    shift_z(z, inner_z.front + step - z.front);
    return z;
}

// 縁の 3D: 押し出して奥ずらしの位置へ置き、内側に隠れる前面・背面を見える輪にする
BorderLayerMesh build_layer_3d(int layer_number, const BorderLayerParams& lp, const ExtrudeParams& ep,
                               BorderBuildCache::Layer& e, const ExtrudeZ& inner_z, float smooth_angle_deg) {
    BorderLayerMesh layer;
    layer.layer = layer_number;
    layer.footprint = e.footprint;
    const bool steps = side_steps_active(lp.steps);
    if (steps) {
        ExtrudeParams no_side = ep;
        no_side.side_walls = false;  // 側面は apply_side_steps が帯ごとに分けて作る
        layer.mesh = extrude(e.shape, e.bevel, no_side);
    } else {
        layer.mesh = extrude(e.shape, e.bevel, ep);
    }
    layer.z = extrude_z_range(ep, bevel_usable(e.bevel, ep));
    // 見える輪 (外形 - 内側の外形) の三角形分割。0 = 外形そのまま、1 = ベベルの内側の面。z によらないので覚えておく
    const auto ring_of = [&e](bool bevel_face) -> const FlatShape& {
        const int k = bevel_face ? 1 : 0;
        if (!e.has_ring[k]) {
            e.ring[k] = ring_shape(bevel_face ? e.bevel.face.boundaries : e.shape.boundaries, e.inner);
            e.has_ring[k] = true;
        }
        return e.ring[k];
    };

    // 前面を内側の前面から「奥ずらし」だけ奥へ置く
    const float step = std::isfinite(lp.step_back) ? std::max(lp.step_back, 0.0f) : 0.0f;
    const float dz = inner_z.front + step - layer.z.front;
    shift_z(layer.z, dz);
    shift_z(layer.mesh.walls, dz);
    shift_z(layer.mesh.caps, dz);
    const ExtrudeZ& z = layer.z;
    if (steps) {
        apply_side_steps(layer.mesh.walls, e, lp.steps, lp.join, z.side_front, z.side_back, smooth_angle_deg);
    }

    // 前面・背面が内側の立体の中にあるなら、内側に隠れる部分を除いた輪だけにする
    const bool front_ring = z.front >= inner_z.front && z.front <= inner_z.back;
    const bool back_ring = z.back >= inner_z.front && z.back <= inner_z.back;
    if (front_ring || back_ring) {
        TriangleList caps;
        caps.reserve(layer.mesh.caps.size());
        for (const auto& v : layer.mesh.caps) {
            const bool is_front = v.face.group == FaceGroup::Front;
            if ((is_front && !front_ring) || (!is_front && !back_ring)) caps.push_back(v);
        }
        const auto profile =
            z.front_bevel ? sample_bevel_profile(lp.bevel.profile, std::clamp(lp.bevel.segments, 1, kMaxBevelSegments),
                                                 lp.bevel.width, z.bevel_depth)
                          : std::vector<BevelProfilePoint>{};
        // 内側の外形の位置でのこの縁の表面の z (ベベルが縁の太さより広いと、前面より奥になる)
        const float z_top = z.front_bevel ? z.side_front - rise_at(profile, lp.width) : z.front;
        const float z_bottom = z.back_bevel ? z.side_back + rise_at(profile, lp.width) : z.back;
        if (front_ring) {
            append_cap(caps, ring_of(z.front_bevel), z.front, true);
            // 内側のベベルで削れたところを、内側を向いた壁でふさぐ
            append_groove_walls(layer.mesh.walls, e.inner, smooth_angle_deg, z_top, std::min(inner_z.side_front, z_bottom));
        }
        if (back_ring) {
            append_cap(caps, ring_of(z.back_bevel), z.back, false);
            append_groove_walls(layer.mesh.walls, e.inner, smooth_angle_deg, std::max(inner_z.side_back, z_top), z_bottom);
        }
        layer.mesh.caps = std::move(caps);
    }
    finish_glyph(layer.mesh, layer.layer);
    return layer;
}

}  // namespace

std::vector<BorderLayerMesh> build_borders(const BorderBase& base, const BorderParams& params, BorderBuildCache* cache) {
    std::vector<BorderLayerMesh> out;
    BorderBuildCache local;
    BorderBuildCache& c = cache ? *cache : local;
    c.rebuilt_2d = 0;
    c.rebuilt_3d = 0;
    if (params.layers.empty()) return out;

    // 文字の外形を合わせたもの (土台が同じなら前回のもの)
    const bool base_same = c.has_base && same_contours(c.base_boundaries, base.boundaries);
    if (!base_same) {
        c.base_boundaries = base.boundaries;
        c.merged = offset_region(base.boundaries, 0.0f, BorderJoin::Round);
        c.has_base = true;
    }
    if (c.merged.empty()) return out;
    const std::vector<Contour>* inner = &c.merged;
    ExtrudeZ inner_z = base.z;
    const float base_depth = std::max(base.z.back - base.z.front, 0.0f);

    const int count = std::min<int>(static_cast<int>(params.layers.size()), kMaxBorderLayers);
    if (c.layers.size() < static_cast<size_t>(kMaxBorderLayers)) c.layers.resize(kMaxBorderLayers);

    // 丸い角の縁が続く間は、文字の外形から太さの合計だけ一度に広げる (round_total = それまでの太さの合計)。
    // 円で広げるのは足し算できるので形は同じだが、広げ直すと丸い角の点が縁ごとに倍近く増えて、後ろの縁ほど重くなる。
    // 折れ線にした円弧は本当の円より最大 kArcTolerance だけ内側なので、太さがそれより十分あれば内側の外形は
    // はみ出さない。細い縁だけ内側の外形と合わせる
    const auto needs_union = [](const BorderLayerParams& lp) { return !(lp.width >= kRoundNestGap); };
    // 文字の外形から広げる縁の 2D が前回のまま使えるか。in (内側の外形) が分かっていれば、それも比べる
    // (1a で先に作るかを決めるときは分からないので比べない。外れても 1b で作り直す)
    const auto round_hit = [&](const BorderBuildCache::Layer& e, const BorderLayerParams& lp, float offset,
                               const std::vector<Contour>* in) {
        return base_same && e.has_2d && same_layer_2d(e.params, lp) && e.smooth_angle_deg == params.smooth_angle_deg &&
               e.from_base == offset && (!in || same_contours(e.inner, *in));
    };

    // 1a. 全部の縁が作れたとしたときの「文字の外形から広げる量」を決め、作り直す縁の外形と三角形分割を
    //     コアに分けて先に作る (丸い角の縁どうしは互いに独立)
    std::vector<float> planned(static_cast<size_t>(count), -1.0f);
    {
        bool all_round = true;
        double total = 0.0;
        for (int i = 0; i < count; ++i) {
            const BorderLayerParams& lp = params.layers[static_cast<size_t>(i)];
            if (!(lp.width >= kMinBorderWidth)) continue;
            if (!all_round || lp.join != BorderJoin::Round) {
                all_round = false;
                continue;
            }
            total += static_cast<double>(lp.width);
            planned[static_cast<size_t>(i)] = static_cast<float>(total);
        }
    }
    std::vector<int> pre;  // 先に作る縁
    for (int i = 0; i < count; ++i) {
        const auto k = static_cast<size_t>(i);
        if (planned[k] < 0.0f || needs_union(params.layers[k])) continue;
        if (!round_hit(c.layers[k], params.layers[k], planned[k], nullptr)) pre.push_back(i);
    }
    std::vector<std::vector<Contour>> pre_footprint(static_cast<size_t>(count));
    std::vector<FlatShape> pre_shape(static_cast<size_t>(count));
    parallel_for(pre.size(), [&](size_t n) {
        const auto k = static_cast<size_t>(pre[n]);
        pre_footprint[k] = offset_region(c.merged, planned[k], BorderJoin::Round);
        if (!pre_footprint[k].empty()) {
            Outline outline;
            outline.contours = pre_footprint[k];
            outline.fill_rule = FillRule::NonZero;
            pre_shape[k] = tessellate(outline);
        }
    });

    // 1b. 外形は内側から順に決める。変わった縁は 2D を作り直す印を付ける
    std::vector<int> active;       // 使う縁 (太さのある縁) の番号 - 1
    std::vector<int> needs_2d;     // 2D (三角形分割・ベベル) を作り直す縁
    std::vector<char> hit(static_cast<size_t>(kMaxBorderLayers), 0);
    bool all_round = true;
    double round_total = 0.0;
    for (int i = 0; i < count; ++i) {
        const auto k = static_cast<size_t>(i);
        const BorderLayerParams& lp = params.layers[k];
        BorderBuildCache::Layer& e = c.layers[k];
        if (!(lp.width >= kMinBorderWidth)) continue;  // NaN もここで飛ばす
        const bool from_base = all_round && lp.join == BorderJoin::Round;
        const float base_offset = from_base ? static_cast<float>(round_total + static_cast<double>(lp.width)) : -1.0f;

        // 内側の外形・太さ・角・ベベルの 2D (と、文字の外形から広げる量) が同じなら前回のもの
        const bool hit_2d = from_base ? round_hit(e, lp, base_offset, inner)
                                      : e.has_2d && same_layer_2d(e.params, lp) &&
                                            e.smooth_angle_deg == params.smooth_angle_deg && e.from_base == base_offset &&
                                            same_contours(e.inner, *inner);
        hit[k] = static_cast<char>(hit_2d);
        if (!hit_2d) {
            ++c.rebuilt_2d;
            e = {};
            e.has_2d = true;
            e.from_base = base_offset;
            e.params = lp;
            e.smooth_angle_deg = params.smooth_angle_deg;
            bool shaped = false;
            if (from_base) {
                if (planned[k] == base_offset && !pre_footprint[k].empty()) {
                    // 1a で作ったもの (内側の縁がすべて作れたとき)
                    e.footprint = std::move(pre_footprint[k]);
                    e.shape = std::move(pre_shape[k]);
                    shaped = true;
                } else {
                    e.footprint = offset_region(c.merged, base_offset, BorderJoin::Round);
                }
                if (needs_union(lp)) {
                    // 細い縁: 内側の外形と合わせる (折れ線の誤差で内側がはみ出さないように)
                    e.footprint.insert(e.footprint.end(), inner->begin(), inner->end());
                    e.footprint = offset_region(e.footprint, 0.0f, BorderJoin::Round);
                    shaped = false;
                }
            } else {
                e.footprint = offset_region(*inner, lp.width, lp.join);
            }
            if (!shaped && !e.footprint.empty()) {
                Outline outline;
                outline.contours = e.footprint;
                outline.fill_rule = FillRule::NonZero;
                e.shape = tessellate(outline);
            }
            if (!e.footprint.empty() && !e.shape.empty()) needs_2d.push_back(i);
        }
        if (!same_contours(e.inner, *inner)) {
            e.inner = *inner;  // 3D (見える輪・溝の壁) で使う
            e.has_ring[0] = e.has_ring[1] = false;
        }
        // 縁が作れない・三角形分割できない縁は飛ばす (次の縁の土台は内側の外形のまま)
        if (e.footprint.empty() || e.shape.empty()) continue;
        active.push_back(i);
        inner = &e.footprint;
        if (from_base) {
            round_total += static_cast<double>(lp.width);
        } else {
            all_round = false;
        }
    }

    // 2. 縁ごとのベベルの 2D は互いに独立 (重い)。コアに分けて作る
    parallel_for(needs_2d.size(), [&](size_t k) {
        const int i = needs_2d[k];
        BorderBuildCache::Layer& e = c.layers[static_cast<size_t>(i)];
        e.bevel = prepare_bevel(e.shape, layer_extrude_params(params.layers[static_cast<size_t>(i)], base_depth,
                                                              params.smooth_angle_deg));
    });

    // 3. 3D: 縁の z は内側の z から順に決まる (軽い)。2D に加えて厚み・奥ずらし・ベベルの深さ・土台の奥行き・
    //    内側の z が同じなら前回のもの。作り直す縁 (押し出し・見える輪・溝の壁) は互いに独立なのでコアに分ける
    std::vector<int> needs_3d;
    for (const int i : active) {
        const BorderLayerParams& lp = params.layers[static_cast<size_t>(i)];
        BorderBuildCache::Layer& e = c.layers[static_cast<size_t>(i)];
        const bool hit_3d = hit[static_cast<size_t>(i)] && e.has_3d && same_layer_3d(e.params, lp) &&
                            e.base_depth == base_depth && same_z(e.inner_z, inner_z);
        const ExtrudeParams ep = layer_extrude_params(lp, base_depth, params.smooth_angle_deg);
        if (!hit_3d) {
            e.params = lp;
            e.base_depth = base_depth;
            e.inner_z = inner_z;
            e.has_3d = false;
            needs_3d.push_back(i);
        }
        inner_z = placed_layer_z(lp, ep, e.bevel, inner_z);
    }
    c.rebuilt_3d = static_cast<int>(needs_3d.size());
    parallel_for(needs_3d.size(), [&](size_t k) {
        const int i = needs_3d[k];
        const BorderLayerParams& lp = params.layers[static_cast<size_t>(i)];
        BorderBuildCache::Layer& e = c.layers[static_cast<size_t>(i)];
        e.result = build_layer_3d(i + 1, lp, layer_extrude_params(lp, base_depth, params.smooth_angle_deg), e, e.inner_z,
                                  params.smooth_angle_deg);
        e.has_3d = true;
    });
    out.reserve(active.size());
    for (const int i : active) out.push_back(c.layers[static_cast<size_t>(i)].result);
    return out;
}

//---------------------------------------------------------------------
//	パーツごとの縁取り (M2-84)
//---------------------------------------------------------------------
namespace {

std::vector<Contour> shared_region(const std::vector<Contour>& a, const std::vector<Contour>& b) {
    return to_contours(Clipper2Lib::Intersect(to_paths(a), to_paths(b), Clipper2Lib::FillRule::NonZero, kClipperPrecision));
}

FlatShape flat(std::vector<Contour> contours) {
    if (contours.empty()) return {};
    Outline o;
    o.contours = std::move(contours);
    o.fill_rule = FillRule::NonZero;
    return tessellate(o);
}

constexpr float kMinBevelFill = 0.02f;  // これより細い板は作らない (px の半分の幅)

struct Box {
    Vec2 lo, hi;
    bool overlaps(const Box& o) const { return lo.x < o.hi.x && o.lo.x < hi.x && lo.y < o.hi.y && o.lo.y < hi.y; }
};
Box box_of(const std::vector<Contour>& region) {
    Box b{{1e30f, 1e30f}, {-1e30f, -1e30f}};
    for (const Contour& c : region) {
        for (const Vec2& p : c) {
            b.lo = {std::min(b.lo.x, p.x), std::min(b.lo.y, p.y)};
            b.hi = {std::max(b.hi.x, p.x), std::max(b.hi.y, p.y)};
        }
    }
    return b;
}

// 1 つのパーツの縁の外形。[0] = パーツそのもの、[i + 1] = 縁 i (作れない縁は空)。build_borders と同じ広げ方
struct PieceRegions {
    std::vector<std::vector<Contour>> at;
    std::vector<Box> box;
    std::vector<int> inner;  // 縁 i の 1 つ内側 (at の番号)
};
// wide: 文字全体が横長か。角の丸みを分ける点を、文字全体を一度に広げたときとそろえる (ずれると、側面の明るさが少し変わる)
PieceRegions piece_regions(const std::vector<Contour>& piece, const std::vector<BorderLayerParams>& layers, bool wide) {
    const auto offset_region = [wide](const std::vector<Contour>& region, float distance, BorderJoin join) {
        Clipper2Lib::PathsD paths = to_paths(region);
        return paths.empty() ? std::vector<Contour>{} : offset_paths(std::move(paths), wide, distance, join);
    };
    PieceRegions r;
    r.at.resize(layers.size() + 1);
    r.inner.assign(layers.size(), 0);
    r.at[0] = offset_region(piece, 0.0f, BorderJoin::Round);
    int inner = 0;
    bool all_round = true;
    double total = 0.0;
    for (std::size_t i = 0; i < layers.size() && !r.at[0].empty(); ++i) {
        const BorderLayerParams& lp = layers[i];
        r.inner[i] = inner;
        if (!(lp.width >= kMinBorderWidth)) continue;
        std::vector<Contour>& out = r.at[i + 1];
        const std::vector<Contour>& in = r.at[static_cast<std::size_t>(inner)];
        const bool from_base = all_round && lp.join == BorderJoin::Round;
        if (from_base) {
            out = offset_region(r.at[0], static_cast<float>(total + static_cast<double>(lp.width)), BorderJoin::Round);
            if (!(lp.width >= kRoundNestGap)) {
                out.insert(out.end(), in.begin(), in.end());
                out = offset_region(out, 0.0f, BorderJoin::Round);
            }
        } else {
            out = offset_region(in, lp.width, lp.join);
        }
        if (out.empty()) continue;
        if (from_base) total += static_cast<double>(lp.width);
        else all_round = false;
        inner = static_cast<int>(i) + 1;
    }
    for (const std::vector<Contour>& region : r.at) r.box.push_back(box_of(region));
    return r;
}

// 全部のパーツの縁の外形
std::vector<PieceRegions> all_regions(const std::vector<std::vector<Contour>>& pieces, const std::vector<BorderLayerParams>& layers) {
    Box all{{1e30f, 1e30f}, {-1e30f, -1e30f}};
    for (const std::vector<Contour>& p : pieces) {
        const Box b = box_of(p);
        all.lo = {std::min(all.lo.x, b.lo.x), std::min(all.lo.y, b.lo.y)};
        all.hi = {std::max(all.hi.x, b.hi.x), std::max(all.hi.y, b.hi.y)};
    }
    const bool wide = all.hi.x - all.lo.x > all.hi.y - all.lo.y;
    std::vector<PieceRegions> regions(pieces.size());
    parallel_for(pieces.size(), [&](std::size_t i) { regions[i] = piece_regions(pieces[i], layers, wide); });
    return regions;
}

bool same_params(const BorderParams& a, const BorderParams& b) {
    if (a.smooth_angle_deg != b.smooth_angle_deg || a.layers.size() != b.layers.size()) return false;
    for (std::size_t i = 0; i < a.layers.size(); ++i) {
        if (!same_layer_3d(a.layers[i], b.layers[i]) || a.layers[i].bevel.notch != b.layers[i].bevel.notch) return false;
    }
    return true;
}

// 重なる相手どうしが違う段になるように、段を決める (順に、空いている一番小さい段)
std::vector<int> piece_steps(const std::vector<std::vector<Contour>>& pieces, const std::vector<PieceRegions>& regions) {
    std::vector<int> step(pieces.size(), 0);
    std::vector<char> used(pieces.size());
    for (std::size_t i = 1; i < pieces.size(); ++i) {
        std::fill(used.begin(), used.end(), 0);
        for (std::size_t k = 0; k < i; ++k) {
            const bool touch = regions[i].box.back().overlaps(regions[k].box.back()) &&
                               !shared_region(regions[i].at.back(), regions[k].at.back()).empty();
            if (touch) used[static_cast<std::size_t>(step[k])] = 1;
        }
        while (used[static_cast<std::size_t>(step[i])]) ++step[i];
    }
    return step;
}

// 縁ごとの、1 文字の全部のパーツを合わせた外形のベベルの内側の面 (分けないときの縁の前面)。ベベルの無い縁は空
std::vector<std::vector<Contour>> whole_faces(const std::vector<PieceRegions>& all, const BorderParams& params, float base_depth) {
    std::vector<std::vector<Contour>> faces(params.layers.size());
    parallel_for(faces.size(), [&](std::size_t i) {
        const ExtrudeParams ep = layer_extrude_params(params.layers[i], base_depth, params.smooth_angle_deg);
        if (ep.bevel.sides == BevelSides::None || !(ep.bevel.width > 0.0f)) return;
        std::vector<Contour> whole;
        for (const PieceRegions& p : all) whole.insert(whole.end(), p.at[i + 1].begin(), p.at[i + 1].end());
        if (!whole.empty()) faces[i] = prepare_bevel(flat(offset_region(whole, 0.0f, BorderJoin::Round)), ep).face.boundaries;
    });
    return faces;
}

// 隣のパーツの縁の中を通る輪郭にはベベルを付けない (分けないときは、そこに角が無い): ベベルの上を前面と同じ高さの板でふさぐ。
// 戻り値は板の輪郭 (前面の輪郭も、板を足したものに替える)
std::vector<Contour> fill_hidden_bevel(BevelShape& bevel, const std::vector<Contour>& shape, const std::vector<Contour>& whole_face) {
    const std::vector<Contour> face = shared_region(whole_face, shape);
    std::vector<Contour> added = subtract_region(face, bevel.face.boundaries);
    // 丸めの誤差でできる細い切れ端は捨てる
    added = offset_region(offset_region(added, -kMinBevelFill, BorderJoin::Miter), kMinBevelFill, BorderJoin::Miter);
    if (added.empty()) return added;
    added = shared_region(added, shape);
    std::vector<Contour> both = bevel.face.boundaries;
    both.insert(both.end(), added.begin(), added.end());
    bevel.face = flat(std::move(both));
    return added;
}

std::vector<BorderLayerMesh> one_piece_borders(std::size_t self, const std::vector<PieceRegions>& all,
                                               const std::vector<std::vector<Contour>>& faces, const ExtrudeZ& z0, const BorderParams& params,
                                               int most_steps) {
    std::vector<BorderLayerMesh> out;
    const PieceRegions& own = all[self];
    const float base_depth = std::max(z0.back - z0.front, 0.0f);
    const float sink = kPieceBorderGap * static_cast<float>(most_steps + 1);  // 段のずれを足しても、隣のベベルの裾より奥になる量
    ExtrudeZ inner_z = z0;
    for (std::size_t i = 0; i < params.layers.size(); ++i) {
        const BorderLayerParams& lp = params.layers[i];
        const std::vector<Contour>& full = own.at[i + 1];
        if (full.empty()) continue;
        const ExtrudeParams ep = layer_extrude_params(lp, base_depth, params.smooth_angle_deg);
        const auto in = static_cast<std::size_t>(own.inner[i]);
        BorderBuildCache::Layer e;
        e.footprint = full;
        e.inner = own.at[in];
        // 縁の前面・背面が 1 つ内側の立体の中にあって、そのベベルの裾より手前なら、隣の 1 つ内側の所を下げる
        ExtrudeZ z = extrude_z_range(ep, ep.bevel.sides != BevelSides::None && ep.bevel.width > 0.0f);
        shift_z(z, inner_z.front + (std::isfinite(lp.step_back) ? std::max(lp.step_back, 0.0f) : 0.0f) - z.front);
        const bool low_front = z.front <= inner_z.back && inner_z.side_front + sink > z.front && inner_z.front_bevel;
        const bool low_back = z.back <= inner_z.back && inner_z.side_back - sink < z.back && inner_z.back_bevel;
        std::vector<Contour> others;
        if (low_front || low_back) {
            for (std::size_t k = 0; k < all.size(); ++k) {
                if (k == self || !all[k].box[in].overlaps(own.box[i + 1])) continue;
                others.insert(others.end(), all[k].at[in].begin(), all[k].at[in].end());
            }
        }
        std::vector<Contour> low;  // 下げる所
        if (!others.empty()) low = shared_region(full, others);
        if (low.empty()) {
            e.shape = flat(full);
        } else {
            e.shape = flat(subtract_region(full, others));
            e.inner = subtract_region(e.inner, others);
            low = subtract_region(low, own.at[in]);
        }
        BorderLayerMesh layer;
        if (!e.shape.empty()) {
            e.bevel = prepare_bevel(e.shape, ep);
            std::vector<Contour> added;
            if (bevel_usable(e.bevel, ep) && all.size() > 1) added = fill_hidden_bevel(e.bevel, e.shape.boundaries, faces[i]);
            layer = build_layer_3d(static_cast<int>(i) + 1, lp, ep, e, inner_z, params.smooth_angle_deg);
            z = layer.z;
            const std::size_t first = layer.mesh.walls.size();
            for (const Contour& c : added) {  // 板の縁 (パーツが離れたときに見える)
                if (z.front_bevel) append_side_walls(layer.mesh.walls, c, params.smooth_angle_deg, z.front, z.side_front);
                if (z.back_bevel) append_side_walls(layer.mesh.walls, c, params.smooth_angle_deg, z.side_back, z.back);
            }
            for (std::size_t v = first; v < layer.mesh.walls.size(); ++v) layer.mesh.walls[v].face.segment = kSideSegmentInnerWall;
            finish_glyph(layer.mesh, layer.layer);
        } else {
            layer.layer = static_cast<int>(i) + 1;
            layer.footprint = full;
            layer.z = z;
        }
        if (!low.empty()) {
            ExtrudeZ dish = z;
            if (low_front) dish.front = std::max(z.front, inner_z.side_front + sink);
            if (low_back) dish.back = std::min(z.back, inner_z.side_back - sink);
            if (dish.back > dish.front) {
                ExtrudeParams flat_params;
                flat_params.depth = dish.back - dish.front;
                flat_params.smooth_angle_deg = params.smooth_angle_deg;
                ExtrudedGlyph g = extrude(flat(std::move(low)), flat_params);
                const float dz = (dish.front + dish.back) * 0.5f;
                shift_z(g.walls, dz);
                shift_z(g.caps, dz);
                // 溝の陰影・側面の範囲には数えない
                for (MeshVertex& v : g.walls) v.face.segment = kSideSegmentInnerWall;
                layer.mesh.walls.insert(layer.mesh.walls.end(), g.walls.begin(), g.walls.end());
                layer.mesh.caps.insert(layer.mesh.caps.end(), g.caps.begin(), g.caps.end());
                finish_glyph(layer.mesh, layer.layer);
            }
        }
        inner_z = z;
        out.push_back(std::move(layer));
    }
    return out;
}

}  // namespace

std::vector<int> piece_border_steps(const std::vector<std::vector<Contour>>& pieces, const std::vector<BorderLayerParams>& layers) {
    return piece_steps(pieces, all_regions(pieces, layers));
}

const std::vector<PieceBorderMesh>& build_piece_borders(const std::vector<std::vector<Contour>>& pieces, const ExtrudeZ& z,
                                                        const BorderParams& raw, PieceBorderCache& cache) {
    BorderParams params = raw;
    if (params.layers.size() > static_cast<std::size_t>(kMaxBorderLayers)) params.layers.resize(static_cast<std::size_t>(kMaxBorderLayers));
    if (cache.ready && same_z(cache.z, z) && same_params(cache.params, params) &&
        std::equal(cache.pieces.begin(), cache.pieces.end(), pieces.begin(), pieces.end(), same_contours)) {
        return cache.result;
    }
    cache = {};
    cache.pieces = pieces;
    cache.z = z;
    cache.params = params;
    const std::vector<PieceRegions> regions = all_regions(pieces, params.layers);
    const std::vector<int> steps = piece_steps(pieces, regions);
    const int most = steps.empty() ? 0 : *std::max_element(steps.begin(), steps.end());
    const std::vector<std::vector<Contour>> faces = pieces.size() > 1 ? whole_faces(regions, params, std::max(z.back - z.front, 0.0f))
                                                                      : std::vector<std::vector<Contour>>(params.layers.size());
    cache.result.resize(pieces.size());
    parallel_for(pieces.size(), [&](std::size_t i) {
        cache.result[i].layers = one_piece_borders(i, regions, faces, z, params, most);
        cache.result[i].step = steps[i];
    });
    cache.ready = true;
    return cache.result;
}

}  // namespace text3d
