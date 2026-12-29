#include "scene3d/preview_quality.hpp"

namespace scene3d {

void apply_preview_preset(RenderQuality& q, PreviewPreset preset) {
    RenderQuality v;  // 標準 = 初めの値
    switch (preset) {
        case PreviewPreset::Light:
            v.msaa = 2;
            v.shadow_map = 1024;
            v.dof = DofQuality::Light;
            v.fog = FogQuality::Light;
            break;
        case PreviewPreset::Standard:
            break;
        case PreviewPreset::High:
            // クリスタル・映り込み・被写界深度の「高品質」は出力向きの重さなので、「標準」まで
            v.msaa = 8;
            v.shadow_map = 4096;
            v.crystal = CrystalQuality::Standard;
            v.reflection = ReflectionQuality::Standard;
            v.fog = FogQuality::High;
            break;
    }
    v.ray_passes = q.ray_passes;
    v.dof_views = q.dof_views;
    q = v;
}

std::optional<PreviewPreset> preview_preset_of(const RenderQuality& q) {
    for (int i = 0; i < kPreviewPresetCount; ++i) {
        const auto preset = static_cast<PreviewPreset>(i);
        RenderQuality v = q;
        apply_preview_preset(v, preset);
        if (v == q) return preset;
    }
    return std::nullopt;
}

}  // namespace scene3d
