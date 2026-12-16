#pragma once
// 断面を動かして面を作る形 (回転体 S6-3・スイープ S6-4) で共通の部品 (core の中だけで使う)。
// 断面の折れ線を「行」(位置と断面の中での法線) にし、行を回したり沿わせたりした頂点を四角形でつなぐ
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "text3d/math.hpp"
#include "text3d/mesh.hpp"
#include "text3d/outline.hpp"

namespace scene3d::section {

inline text3d::Vec2 normalized(text3d::Vec2 v) {
    const float l = text3d::length(v);
    return l > 1e-12f ? v * (1.0f / l) : text3d::Vec2{0.0f, 0.0f};
}

// 区間 a → b の法線 (塗りが進む向きの右にある輪郭なら外向き。y 下の画面で進む向きの左)
inline text3d::Vec2 segment_normal(text3d::Vec2 a, text3d::Vec2 b) { return normalized(text3d::Vec2{b.y - a.y, -(b.x - a.x)}); }

// 断面の 1 本の線 (折れ線)
struct Strip {
    text3d::Contour points;
    bool closed = false;
    bool two_sided = false;  // 開いた輪郭: 裏の面も作る
};

// 断面の頂点 1 つ (位置と、断面の中での法線)
struct Row {
    text3d::Vec2 p;
    text3d::Vec2 n;
};

using Segments = std::vector<std::pair<std::uint32_t, std::uint32_t>>;

// 折れ線 → 行と、つなぐ区間 (行の番号の組)。折れる所 (法線の角度が smooth_deg より大きい) は行を分ける。
// skip_axis: 軸 (x = 0) の上を通る区間 (両端の x が axis_epsilon 以下) を足さない (回転体: 回しても面にならない)
inline void strip_rows(const Strip& s, float smooth_deg, bool skip_axis, float axis_epsilon, std::vector<Row>& rows,
                       Segments& segs) {
    const std::size_t n = s.points.size();
    const std::size_t count = s.closed ? n : n - 1;
    if (n < 2 || count == 0) return;
    std::vector<text3d::Vec2> normals(count);
    for (std::size_t i = 0; i < count; ++i) normals[i] = segment_normal(s.points[i], s.points[(i + 1) % n]);
    const float cos_limit = std::cos(smooth_deg * 3.14159265358979f / 180.0f);
    // 点 i を出る区間の行 (out) と、点 i に入る区間の行 (in)
    std::vector<std::uint32_t> in(n), out(n);
    for (std::size_t i = 0; i < n; ++i) {
        const bool has_prev = s.closed || i > 0;
        const bool has_next = s.closed || i + 1 < n;
        const text3d::Vec2 np = has_prev ? normals[(i + count - 1) % count] : text3d::Vec2{};
        const text3d::Vec2 nn = has_next ? normals[i % count] : text3d::Vec2{};
        const auto add = [&](text3d::Vec2 nrm) {
            rows.push_back({s.points[i], nrm});
            return static_cast<std::uint32_t>(rows.size() - 1);
        };
        if (has_prev && has_next && text3d::dot(np, nn) >= cos_limit) {
            in[i] = out[i] = add(normalized(np + nn));
        } else {
            if (has_prev) in[i] = add(np);
            if (has_next) out[i] = add(nn);
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t j = (i + 1) % n;
        if (skip_axis && s.points[i].x <= axis_epsilon && s.points[j].x <= axis_epsilon) continue;
        segs.emplace_back(out[i], in[j]);
    }
}

// 三角形を 1 枚足す。頂点の順は法線 (3 頂点の和) から決める (表から見て時計回り = 文字と同じ規約)。面積の無いものは足さない
inline void add_triangle(std::vector<std::uint32_t>& out, const std::vector<text3d::MeshVertex>& v, std::uint32_t a,
                         std::uint32_t b, std::uint32_t c) {
    const text3d::Vec3 w = text3d::cross(v[b].pos - v[a].pos, v[c].pos - v[a].pos);
    const float wl = text3d::length(w);
    if (!(wl > 1e-6f)) return;
    const text3d::Vec3 n = v[a].normal + v[b].normal + v[c].normal;
    if (text3d::dot(w, n) > 0.0f) std::swap(b, c);
    out.insert(out.end(), {a, b, c});
}

}  // namespace scene3d::section
