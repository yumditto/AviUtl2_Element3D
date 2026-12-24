#include "text3d/refraction.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

bool refracts_scene(const PbrMaterial& m) {
    return std::isfinite(m.thickness) && m.thickness > 0.0f && m.transmission > 0.0f && m.see_through > 0.0f && m.metallic < 1.0f;
}

bool light_passes(const PbrMaterial& m) { return m.transmission > 0.0f && m.metallic < 1.0f; }

Vec3 refraction_exit(const PbrMaterial& m, Vec3 p, Vec3 n, Vec3 v, float channel_ior) {
    const float d = std::isfinite(m.thickness) ? std::max(m.thickness, 0.0f) : 0.0f;
    return p + refracted_direction(m, n, v, channel_ior) * d;
}

float refraction_level(const PbrMaterial& m, float width) {
    const float ior = std::isfinite(m.ior) ? std::clamp(m.ior, 1.0f, 4.0f) : 1.5f;
    const float spread = std::clamp(ior * 2.0f - 2.0f, 0.0f, 1.0f);
    return std::log2(std::max(width, 1.0f)) * std::clamp(m.roughness, 0.0f, 1.0f) * spread * volume_blend(m);
}

ScreenRect screen_rect(const Mat4& view_proj, const Bounds& bounds, float reach) {
    const ScreenRect all{{-1.0f, -1.0f}, {1.0f, 1.0f}};
    ScreenRect out{{1e30f, 1e30f}, {-1e30f, -1e30f}};
    const float r = std::isfinite(reach) ? std::max(reach, 0.0f) : 0.0f;
    for (int i = 0; i < 8; ++i) {
        const Vec4 c = view_proj * Vec4{(i & 1) ? bounds.max.x + r : bounds.min.x - r, (i & 2) ? bounds.max.y + r : bounds.min.y - r,
                                        (i & 4) ? bounds.max.z + r : bounds.min.z - r, 1.0f};
        if (!(c.w > 1e-3f)) return all;
        const float x = c.x / c.w, y = c.y / c.w;
        if (!std::isfinite(x) || !std::isfinite(y)) return all;
        out.lo = {std::min(out.lo.x, x), std::min(out.lo.y, y)};
        out.hi = {std::max(out.hi.x, x), std::max(out.hi.y, y)};
    }
    return out;
}

bool overlaps(const ScreenRect& a, const ScreenRect& b) {
    return a.lo.x <= b.hi.x && b.lo.x <= a.hi.x && a.lo.y <= b.hi.y && b.lo.y <= a.hi.y;
}

bool SceneCopyTracker::needs_copy(const ScreenRect& read) {
    if (copied_ && std::none_of(dirty_.begin(), dirty_.end(), [&](const ScreenRect& r) { return overlaps(r, read); })) return false;
    copied_ = true;
    dirty_.clear();
    return true;
}

}  // namespace text3d
