#pragma once
// 断面を動かして面を作る形 (回転体 S6-3・スイープ S6-4) で共通の部品 (core の中だけで使う)。
// 断面の折れ線を「行」(位置と断面の中での法線) にし、行を回したり沿わせたりした頂点を四角形でつなぐ
#include <algorithm>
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
    float v = 0.0f;  // 線の始めからの長さ (0〜1。全体の長さ = strip_rows の戻り値。M1-4 の UV)
};

using Segments = std::vector<std::pair<std::uint32_t, std::uint32_t>>;

// 折れ線 → 行と、つなぐ区間 (行の番号の組)。折れる所 (法線の角度が smooth_deg より大きい) は行を分ける。
// skip_axis: 軸 (x = 0) の上を通る区間 (両端の x が axis_epsilon 以下) を足さない (回転体: 回しても面にならない)。
// 閉じた線の始めの点は、一周して戻る区間の終わり (v = 1) の行を別に持つ (UV の継ぎ目。位置と法線は同じ)。
// 戻り値: 面になる区間の長さの合計
inline float strip_rows(const Strip& s, float smooth_deg, bool skip_axis, float axis_epsilon, std::vector<Row>& rows,
                       Segments& segs) {
    const std::size_t n = s.points.size();
    const std::size_t count = s.closed ? n : n - 1;
    if (n < 2 || count == 0) return 0.0f;
    std::vector<text3d::Vec2> normals(count);
    for (std::size_t i = 0; i < count; ++i) normals[i] = segment_normal(s.points[i], s.points[(i + 1) % n]);
    const float cos_limit = std::cos(smooth_deg * 3.14159265358979f / 180.0f);
    const auto skipped = [&](std::size_t i) {
        return skip_axis && s.points[i].x <= axis_epsilon && s.points[(i + 1) % n].x <= axis_epsilon;
    };
    // 点 i までの長さ
    std::vector<float> along(count + 1, 0.0f);
    for (std::size_t i = 0; i < count; ++i) {
        along[i + 1] = along[i] + (skipped(i) ? 0.0f : text3d::length(s.points[(i + 1) % n] - s.points[i]));
    }
    const float total = along[count];
    const float inv = total > 0.0f ? 1.0f / total : 0.0f;
    // 点 i を出る区間の行 (out) と、点 i に入る区間の行 (in)
    std::vector<std::uint32_t> in(n), out(n);
    for (std::size_t i = 0; i < n; ++i) {
        const bool has_prev = s.closed || i > 0;
        const bool has_next = s.closed || i + 1 < n;
        const text3d::Vec2 np = has_prev ? normals[(i + count - 1) % count] : text3d::Vec2{};
        const text3d::Vec2 nn = has_next ? normals[i % count] : text3d::Vec2{};
        const auto add = [&](text3d::Vec2 nrm, float v) {
            rows.push_back({s.points[i], nrm, v});
            return static_cast<std::uint32_t>(rows.size() - 1);
        };
        const bool seam = s.closed && i == 0;
        const float v_out = along[i] * inv, v_in = seam ? 1.0f : v_out;
        if (has_prev && has_next && text3d::dot(np, nn) >= cos_limit) {
            const text3d::Vec2 nrm = normalized(np + nn);
            out[i] = add(nrm, v_out);
            in[i] = seam ? add(nrm, v_in) : out[i];
        } else {
            if (has_prev) in[i] = add(np, v_in);
            if (has_next) out[i] = add(nn, v_out);
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t j = (i + 1) % n;
        if (skipped(i)) continue;
        segs.emplace_back(out[i], in[j]);
    }
    return total;
}

// 切り口のふたの UV: 断面の外接矩形を 0〜1 に。mirror: 外から見て左右が裏返る側の端
struct CapFrame {
    text3d::Vec2 lo{}, inv{1.0f, 1.0f};
    explicit CapFrame(const text3d::Contour& points) {
        if (points.empty()) return;
        text3d::Vec2 hi = lo = points.front();
        for (const text3d::Vec2 p : points) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
        }
        inv = {1.0f / std::max(hi.x - lo.x, 1e-3f), 1.0f / std::max(hi.y - lo.y, 1e-3f)};
    }
    text3d::Vec2 uv(text3d::Vec2 p, bool mirror) const {
        const float u = (p.x - lo.x) * inv.x;
        return {mirror ? 1.0f - u : u, (p.y - lo.y) * inv.y};
    }
};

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
