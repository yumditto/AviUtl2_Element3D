#include "text3d/side_groove.hpp"

#include <algorithm>
#include <cmath>

#include "text3d/pbr.hpp"

namespace text3d {

int groove_inner_slot(int slot) { return slot >= 4 && slot < kMeshMaterialSlots ? slot - 4 : -1; }

std::uint32_t side_groove_slot_mask(int target) {
    // 面 2 = 側面 (mesh_material_slot = layer * 4 + 面)
    std::uint32_t m = 0;
    for (int layer = 0; layer <= kEffectBorderLayers; ++layer) {
        bool on = false;
        switch (target) {
            case 0: on = true; break;
            case 1: on = layer == 0; break;
            case 2: on = layer > 0; break;
            default: on = target >= 3 && target <= 6 && layer == target - 2; break;
        }
        if (on) m |= 0x4u << (layer * 4);
    }
    return m;
}

Vec2 side_groove_band(int k, int count, float width, float z0, float z1) {
    const int n = std::clamp(count, 1, kMaxSideGrooves);
    const float spacing = (z1 - z0) / static_cast<float>(n + 1);
    const float zc = z0 + static_cast<float>(std::clamp(k, 1, n)) * spacing;
    const float hw = std::min(std::max(width, 0.0f) * 0.5f, spacing * 0.5f);
    return {zc - hw, zc + hw};
}

bool side_steps_active(const SideStepParams& p) {
    return p.count > 0 && std::isfinite(p.width) && p.width > 0.0f && std::isfinite(p.height) && p.height != 0.0f;
}

SideGrooveShade side_groove_shade(float z, float z0, float z1, const SideGrooveParams& p) {
    SideGrooveShade s;
    const int n = std::min(p.count, kMaxSideGrooves);
    if (n <= 0 || !(z1 > z0) || !(p.width > 0.0f)) return s;
    const float spacing = (z1 - z0) / static_cast<float>(n + 1);
    const float k = std::clamp(std::round((z - z0) / spacing), 1.0f, static_cast<float>(n));
    const float zc = z0 + k * spacing;
    const float hw = std::min(p.width * 0.5f, spacing * 0.5f);
    const float u = (z - zc) / hw;
    if (!(std::abs(u) < 1.0f)) return s;
    constexpr float kPi = 3.14159265358979f;
    if (p.cut) {
        // 底まで切る: |u| < 1 - kGrooveCutWall は平らな底 (別の質感)、その外は壁 (底の側ほど暗い)
        const float edge = 1.0f - kGrooveCutWall;
        const float a = std::abs(u);
        if (a <= edge) {
            s.inlay = 1.0f;
            return s;
        }
        const float t = (a - edge) / kGrooveCutWall;                 // 0 = 底の端、1 = 縁
        const float h = 0.5f + 0.5f * std::cos(kPi * t);
        const float dh_du = -0.5f * kPi * std::sin(kPi * t) * (u < 0.0f ? -1.0f : 1.0f) / kGrooveCutWall;
        s.tilt = std::max(p.depth, 0.0f) * dh_du / hw;
        s.occlusion = 1.0f - std::clamp(p.darkness, 0.0f, 1.0f) * h;
        return s;
    }
    const float h = 0.5f + 0.5f * std::cos(kPi * u);              // cos²(πu/2)
    const float dh_du = -0.5f * kPi * std::sin(kPi * u);
    s.tilt = std::max(p.depth, 0.0f) * dh_du / hw;
    s.occlusion = 1.0f - std::clamp(p.darkness, 0.0f, 1.0f) * h;
    return s;
}

float apply_side_groove(const SideGrooveParams& p, int slot, float z, Vec2 range, Vec3& n, float* inlay) {
    if (inlay) *inlay = 0.0f;
    if (p.count <= 0 || slot < 0 || slot >= kMeshMaterialSlots || ((p.slot_mask >> effect_slot(slot)) & 1u) == 0u) return 1.0f;
    const SideGrooveShade s = side_groove_shade(z, range.x, range.y, p);
    if (s.tilt != 0.0f) n = normalize(Vec3{n.x, n.y, n.z + s.tilt});
    if (inlay) *inlay = s.inlay;
    return s.occlusion;
}

}  // namespace text3d
