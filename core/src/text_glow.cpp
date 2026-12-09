#include "text3d/text_glow.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

float text_glow_pulse(const TextGlowParams& p, double time) {
    if (!(p.pulse_speed > 0.0f) || !std::isfinite(p.pulse_speed) || !std::isfinite(time)) return 1.0f;
    const float depth = std::isfinite(p.pulse_depth) ? std::clamp(p.pulse_depth, 0.0f, 1.0f) : 0.0f;
    // 1 周期の位相だけを float にする (長い時間でも精度が落ちないように)
    const double cycles = time * static_cast<double>(p.pulse_speed);
    const float phase = static_cast<float>(cycles - std::floor(cycles));
    const float dark = 0.5f - 0.5f * std::cos(6.28318530717959f * phase);  // 0 (明るい) 〜 1 (暗い)
    return 1.0f - depth * dark;
}

void apply_text_glow(const TextGlowParams& p, int slot, PbrMaterial& m) {
    if (!(p.strength > 0.0f) || !std::isfinite(p.strength) || slot < 0 || slot >= kMeshMaterialSlots || ((p.slot_mask >> effect_slot(slot)) & 1u) == 0u) {
        return;
    }
    const Vec3 c = p.mode == TextGlowColor::Surface ? m.base_color : p.color;
    m.emission = m.emission + c * p.strength;
}

}  // namespace text3d
