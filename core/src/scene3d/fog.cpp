#include "scene3d/fog.hpp"

#include <algorithm>
#include <cmath>

#include "text3d/pbr.hpp"

namespace scene3d {

namespace {
float finite_or(float v, float fallback) { return std::isfinite(v) ? v : fallback; }
float share(float percent, float fallback) { return std::max(finite_or(percent, fallback), 0.0f) / 100.0f; }
}  // namespace

text3d::FogParams fog_params(const Fog& fog, Vec3 environment, Vec3 ambient) {
    const Fog def;
    text3d::FogParams f;
    if (!fog.enabled) return f;
    const auto unit = [](float v) { return std::clamp(finite_or(v, 1.0f), 0.0f, 1.0f); };
    f.color = text3d::srgb_to_linear({unit(fog.color.x), unit(fog.color.y), unit(fog.color.z)});
    f.density = text3d::fog_density_from_cover(share(fog.density, 0.0f));
    f.start = std::clamp(finite_or(fog.start, 0.0f), 0.0f, 1.0e6f);
    f.range = std::clamp(finite_or(fog.range, def.range), 0.0f, 1.0e6f);
    f.height_base = finite_or(fog.height_base, 0.0f);
    f.height_fade = std::max(finite_or(fog.height_fade, 0.0f), 0.0f);
    f.noise = std::min(share(fog.noise, 0.0f), 1.0f);
    f.noise_size = std::max(finite_or(fog.noise_size, def.noise_size), 10.0f);
    f.noise_offset = fog.noise_moved;
    f.noise_phase = std::remainder(fog.noise_turned, 360.0f) * (3.14159265358979f / 180.0f);
    f.light = share(fog.light, def.light) * kFogLightScale;
    f.anisotropy = std::clamp(finite_or(fog.anisotropy, 0.0f), -95.0f, 95.0f) / 100.0f;
    const float glow = share(fog.glow, 0.0f);
    f.ambient = (environment + ambient) * share(fog.ambient, def.ambient) + Vec3{glow, glow, glow};
    return f;
}

}  // namespace scene3d
