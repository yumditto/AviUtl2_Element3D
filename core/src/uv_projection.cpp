#include "text3d/uv_projection.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

ProjectionFrame projection_frame(const Bounds& b) {
    constexpr float kMinSpan = 1e-3f;
    const Vec3 size = b.max - b.min;
    ProjectionFrame f;
    f.center = (b.min + b.max) * 0.5f;
    f.inv_planar = kProjectionFill / std::max({size.x, size.y, kMinSpan});
    f.inv_box = kProjectionFill / std::max({size.x, size.y, size.z, kMinSpan});
    return f;
}

Vec2 projected_uv(UvProjection projection, Vec2 uv, Vec3 rest, Vec3 n, const ProjectionFrame& f) {
    if (projection == UvProjection::Uv) return uv;
    const Vec3 q = rest - f.center;
    if (projection == UvProjection::Planar) return {0.5f + q.x * f.inv_planar, 0.5f + q.y * f.inv_planar};
    const Vec3 p = q * f.inv_box;
    const float ax = std::abs(n.x), ay = std::abs(n.y), az = std::abs(n.z);
    if (ax > ay && ax > az) return {0.5f + (n.x < 0.0f ? -p.z : p.z), 0.5f + p.y};
    if (ay > az) return {0.5f + p.x, 0.5f + (n.y < 0.0f ? -p.z : p.z)};
    return {0.5f + (n.z < 0.0f ? p.x : -p.x), 0.5f + p.y};
}

}  // namespace text3d
