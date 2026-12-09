#include "text3d/mesh.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace text3d {

Vec3 winding_normal(const MeshVertex* quad) {
    return cross(quad[2].pos - quad[0].pos, quad[3].pos - quad[1].pos);
}

Vec3 triangle_winding_normal(const MeshVertex* tri) {
    return cross(tri[1].pos - tri[0].pos, tri[2].pos - tri[0].pos);
}

void rotate(QuadList& quads, const Mat3& rot) {
    for (auto& v : quads) {
        v.pos = rot * v.pos;
        v.normal = rot * v.normal;
    }
}

void translate(QuadList& quads, Vec3 offset) {
    for (auto& v : quads) v.pos = v.pos + offset;
}

void append(QuadList& dst, const QuadList& src) { dst.insert(dst.end(), src.begin(), src.end()); }

Bounds compute_bounds(const QuadList& quads) {
    if (quads.empty()) return {};
    Bounds b{quads.front().pos, quads.front().pos};
    for (const auto& v : quads) {
        b.min = {std::min(b.min.x, v.pos.x), std::min(b.min.y, v.pos.y), std::min(b.min.z, v.pos.z)};
        b.max = {std::max(b.max.x, v.pos.x), std::max(b.max.y, v.pos.y), std::max(b.max.z, v.pos.z)};
    }
    return b;
}

QuadList make_quad(Vec3 center, float w, float h, const Mat3& orientation, ColorRGBA color) {
    const float hw = w * 0.5f, hh = h * 0.5f;
    const Vec3 normal = orientation * Vec3{0, 0, -1};
    // 画面上で 左上→右上→右下→左下 (時計回り)
    const Vec3 corners[4] = {{-hw, -hh, 0}, {hw, -hh, 0}, {hw, hh, 0}, {-hw, hh, 0}};
    QuadList q;
    q.reserve(4);
    for (const auto& c : corners) q.push_back({orientation * c + center, normal, color, {}});
    return q;
}

QuadList make_uv_sphere(float radius, int segments, ColorRGBA color) {
    const int n = std::max(segments, 3);
    const float pi = std::numbers::pi_v<float>;
    auto point = [&](int ring, int seg) {
        const float theta = pi * static_cast<float>(ring) / static_cast<float>(n);
        const float phi = 2.0f * pi * static_cast<float>(seg) / static_cast<float>(n);
        const float r = radius * std::sin(theta);
        return Vec3{r * std::sin(phi), -radius * std::cos(theta), -r * std::cos(phi)};
    };
    QuadList q;
    q.reserve(static_cast<size_t>(n) * static_cast<size_t>(n) * 4);
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            const Vec3 p[4] = {point(y, x), point(y, x + 1), point(y + 1, x + 1), point(y + 1, x)};
            for (const auto& pos : p) q.push_back({pos, normalize(pos), color, {}});
        }
    }
    return q;
}

}  // namespace text3d
