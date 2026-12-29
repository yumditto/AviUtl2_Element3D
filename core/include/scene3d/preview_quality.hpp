#pragma once
// 3Dシーン core: プレビューの品質のまとめ (軽い・標準・高品質。M2-64)
#include <optional>

#include "scene3d/scene.hpp"

namespace scene3d {

enum class PreviewPreset { Light, Standard, High };
inline constexpr int kPreviewPresetCount = 3;

// q をまとめの値にする。標準は新しいシーンの初めの値と同じ。
// まとめに入らない値 (レイトレーシングの回数・被写界深度の「高品質」の描く回数) は変えない
void apply_preview_preset(RenderQuality& q, PreviewPreset preset);
// q がどのまとめか。どれとも違えば (カスタム) 空
std::optional<PreviewPreset> preview_preset_of(const RenderQuality& q);

}  // namespace scene3d
