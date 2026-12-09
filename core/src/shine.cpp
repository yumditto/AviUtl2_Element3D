#include "text3d/shine.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

std::uint32_t shine_slot_mask(ShineTarget target) {
    switch (target) {
        case ShineTarget::TextFrontBevel:
            return 0x3u;
        case ShineTarget::AllFrontBevel: {
            std::uint32_t m = 0;
            for (int layer = 0; layer <= kEffectBorderLayers; ++layer) m |= 0x3u << (layer * 4);
            return m;
        }
        case ShineTarget::Everything:
        default:
            return (1u << ((kEffectBorderLayers + 1) * 4)) - 1u;
    }
}

Vec2 shine_direction(float angle_deg) {
    const float a = angle_deg * 3.14159265358979f / 180.0f;
    return {std::cos(a), std::sin(a)};
}

float shine_center(const Bounds& b, const ShineParams& params) {
    const Vec2 d = shine_direction(params.angle_deg);
    float smin = 0.0f, smax = 0.0f;
    bool first = true;
    for (float x : {b.min.x, b.max.x}) {
        for (float y : {b.min.y, b.max.y}) {
            const float s = x * d.x + y * d.y;
            if (first) {
                smin = smax = s;
                first = false;
            } else {
                smin = std::min(smin, s);
                smax = std::max(smax, s);
            }
        }
    }
    const float half = std::max(params.width, 0.0f) * 0.5f;
    const float t = std::isfinite(params.position) ? params.position : 0.0f;
    return (smin - half) + (smax - smin + 2.0f * half) * t;
}

float shine_profile(Vec3 p, Vec2 dir, float center, float width, float softness) {
    const float half = std::max(width, 0.0f) * 0.5f;
    if (half <= 0.0f) return 0.0f;
    const float d = std::abs(p.x * dir.x + p.y * dir.y - center);
    const float inner = half * (1.0f - std::clamp(softness, 0.0f, 1.0f));
    const float t = std::clamp((d - inner) / std::max(half - inner, 1e-3f), 0.0f, 1.0f);
    return 1.0f - t * t * (3.0f - 2.0f * t);  // 1 - smoothstep
}

float shine_auto_position(double time, double delay, double interval, double duration) {
    double t = time - delay;
    if (!(duration > 0.0)) return 1.0f;
    if (t < 0.0) return 0.0f;
    if (interval > 0.0) t = std::fmod(t, std::max(interval, duration));
    return static_cast<float>(std::clamp(t / duration, 0.0, 1.0));
}

}  // namespace text3d
