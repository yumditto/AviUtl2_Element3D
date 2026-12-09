#include "text3d/iridescence.hpp"

#include <algorithm>
#include <cmath>

#include "text3d/surface_pattern.hpp"

namespace text3d {

float iridescence_noise(Vec3 rest, float scale) {
    const float s = std::isfinite(scale) ? std::max(scale, 1.0f) : 60.0f;
    const float u = rest.x / s, v = rest.y / s;
    const float n = value_noise(u, v, 21u) * 0.65f + value_noise(u * 2.1f + 3.0f, v * 2.1f + 7.0f, 22u) * 0.35f;
    return n * 2.0f - 1.0f;
}

void apply_iridescence(const IridescenceParams& p, int slot, Vec3 rest, PbrMaterial& m) {
    if (!(p.strength > 0.0f) || slot < 0 || slot >= kMeshMaterialSlots || ((p.slot_mask >> effect_slot(slot)) & 1u) == 0u) return;
    const float var = std::isfinite(p.variation) ? std::clamp(p.variation, 0.0f, 1.0f) : 0.0f;
    const float base = std::isfinite(p.thickness) ? std::max(p.thickness, 0.0f) : 400.0f;
    m.iridescence = std::min(p.strength, 1.0f);
    m.film_thickness = base * (1.0f + var * iridescence_noise(rest, p.scale));
}

}  // namespace text3d
