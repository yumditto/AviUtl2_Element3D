#include "text3d/copies.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

#include "text3d/parallel.hpp"

namespace text3d {

Mat4 to_mat4(const CopyMatrix& c) {
    Mat4 m;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j) m.m[i][j] = c.m[i][j];
    }
    return m;
}

CopyMatrix to_copy(const Mat4& m) {
    CopyMatrix c;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j) c.m[i][j] = m.m[i][j];
    }
    return c;
}

Vec3 copy_normal(const CopyMatrix& c, const Vec3& n) {
    const auto row = [&](int i) { return Vec3{c.m[i][0], c.m[i][1], c.m[i][2]}; };
    return {dot(cross(row(1), row(2)), n), dot(cross(row(2), row(0)), n), dot(cross(row(0), row(1)), n)};
}

Bounds copies_bounds(const CopyList& copies, const Bounds& box) {
    const Vec3 mid = (box.min + box.max) * 0.5f, half = (box.max - box.min) * 0.5f;
    if (copies.items.empty()) return {mid, mid};
    constexpr float kInf = 3.0e38f;
    float lo[3] = {kInf, kInf, kInf}, hi[3] = {-kInf, -kInf, -kInf};
    for (const CopyMatrix& c : copies.items) {
        for (int i = 0; i < 3; ++i) {
            const float* m = c.m[i];
            const float at = m[0] * mid.x + m[1] * mid.y + m[2] * mid.z + m[3];
            const float r = std::abs(m[0]) * half.x + std::abs(m[1]) * half.y + std::abs(m[2]) * half.z;
            lo[i] = std::min(lo[i], at - r);
            hi[i] = std::max(hi[i], at + r);
        }
    }
    return {{lo[0], lo[1], lo[2]}, {hi[0], hi[1], hi[2]}};
}

std::vector<std::uint32_t> copies_to_draw(const CopyList& copies, const Bounds& box, const Mat4& clip, CopyOrder order, const Vec2& margin) {
    const std::vector<CopyMatrix>& items = copies.items;
    std::vector<std::uint32_t> out;
    if (order == CopyOrder::All) {
        out.resize(items.size());
        std::iota(out.begin(), out.end(), 0u);
        return out;
    }
    const Vec3 mid = (box.min + box.max) * 0.5f, half = (box.max - box.min) * 0.5f;
    constexpr float kOutside = -std::numeric_limits<float>::infinity();
    std::vector<float> depth(items.size());  // 奥行き。画面の外なら kOutside
    // 丸めの差で縁の 1 画素が欠けないように、少し広く見る
    const float wide = 1.0f + std::max(margin.x, 0.0f) + 1e-3f, high = 1.0f + std::max(margin.y, 0.0f) + 1e-3f;
    const auto look = [&](std::size_t k) {
        const CopyMatrix& c = items[k];
        // クリップ座標の x・y・w の、box の真ん中での値と、box の 3 つの辺の半分で動く量
        float at[3], move[3][3];
        for (int i = 0; i < 3; ++i) {
            const float* r = clip.m[i == 2 ? 3 : i];
            const auto column = [&](int j) { return r[0] * c.m[0][j] + r[1] * c.m[1][j] + r[2] * c.m[2][j]; };
            const Vec3 a{column(0), column(1), column(2)};
            at[i] = dot(a, mid) + column(3) + r[3];
            move[i][0] = a.x * half.x;
            move[i][1] = a.y * half.y;
            move[i][2] = a.z * half.z;
        }
        const auto outside = [&](int axis, float side, float size) {  // side * x + size * w が、box のどこでも負か
            float most = side * at[axis] + size * at[2];
            for (int e = 0; e < 3; ++e) most += std::abs(side * move[axis][e] + size * move[2][e]);
            return most < 0.0f;  // 数でない値なら省かない
        };
        depth[k] = outside(0, 1.0f, wide) || outside(0, -1.0f, wide) || outside(1, 1.0f, high) || outside(1, -1.0f, high) ? kOutside : at[2];
    };
    constexpr std::size_t kPart = 4096;
    const std::size_t parts = (items.size() + kPart - 1) / kPart;
    const auto look_part = [&](std::size_t part) {
        for (std::size_t k = part * kPart; k < std::min(items.size(), (part + 1) * kPart); ++k) look(k);
    };
    if (parts > 1) {
        parallel_for(parts, look_part);
    } else if (parts == 1) {
        look_part(0);
    }
    out.reserve(items.size());
    float lo = std::numeric_limits<float>::infinity(), hi = kOutside;
    bool finite = true;
    for (std::uint32_t k = 0; k < items.size(); ++k) {
        if (depth[k] == kOutside) continue;
        out.push_back(k);
        finite = finite && std::isfinite(depth[k]);
        lo = std::min(lo, depth[k]);
        hi = std::max(hi, depth[k]);
    }
    if (order == CopyOrder::BackToFront && finite) {
        std::stable_sort(out.begin(), out.end(), [&](std::uint32_t a, std::uint32_t b) { return depth[a] > depth[b]; });
    } else if (order == CopyOrder::FrontToBack && finite && out.size() > 1 && hi > lo) {
        // 奥行きを区切って数えて並べる (並べ替えより速く、だいたいの順で足りる)。区切りは奥行きの 1/1000 より細かくしない:
        // 正面を向いた同じ平面に重なる写し (平らな星など) の上下が、丸めの差で入れ替わってちらつかないように
        constexpr std::size_t kSteps = 1024;
        const float scale = std::min(static_cast<float>(kSteps - 1) / (hi - lo), 1000.0f / std::max(std::abs(lo), std::abs(hi)));
        const auto step = [&](std::uint32_t k) { return static_cast<std::size_t>((depth[k] - lo) * scale); };
        std::vector<std::uint32_t> first(kSteps + 1, 0u), sorted(out.size());
        for (const std::uint32_t k : out) ++first[step(k) + 1];
        for (std::size_t i = 1; i <= kSteps; ++i) first[i] += first[i - 1];
        for (const std::uint32_t k : out) sorted[first[step(k)]++] = k;
        out = std::move(sorted);
    }
    return out;
}

}  // namespace text3d
