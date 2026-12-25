#include "text3d/copies.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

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

std::vector<std::uint32_t> copies_back_to_front(const CopyList& copies, const Mat4& world_view_proj, const Vec3& center) {
    std::vector<float> depth;
    depth.reserve(copies.items.size());
    const float* w = world_view_proj.m[3];
    for (const CopyMatrix& c : copies.items) {
        const Vec3 p = copy_point(c, center);
        depth.push_back(w[0] * p.x + w[1] * p.y + w[2] * p.z + w[3]);
    }
    std::vector<std::uint32_t> order(copies.items.size());
    std::iota(order.begin(), order.end(), 0u);
    std::stable_sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) { return depth[a] > depth[b]; });
    return order;
}

}  // namespace text3d
