#pragma once
// 3Dシーン core: シーンの効果のオンとオフ (M2-67。docs/m3-ui.md の「PR 6」)
//
// 効果は、値 enabled がオンで、強さが 0% より大きいときに絵に出る。画面のスイッチは「絵に出るか」を見せる
// (前のデータは enabled がオン・強さ 0% のものが多く、オンのまま見せると、何も起きないのにオンに見えるため)
#include "scene3d/scene.hpp"

namespace scene3d {

enum class SceneEffect { Bloom, Glint, AmbientOcclusion, Fog };
inline constexpr int kSceneEffectCount = 4;

const char* effect_label(SceneEffect effect);
// 強さの値の場所 (キー・コントロールの相手。"effects.bloom.intensity" など。霧は濃さ)
const char* effect_strength_target(SceneEffect effect);
// 強さ (画面と同じ %)
float effect_strength(const Scene& scene, SceneEffect effect);

// スイッチの見せ方。scene は今の時間の値 (キー・コントロールも持っているもの)。
// 強さにキーかコントロールが付いていれば、今の時間が 0% でもオン (時間で 0% を通るたびにスイッチが動くのを避ける)
bool effect_on(const Scene& scene, SceneEffect effect);

// スイッチを変える。オンにしたとき強さが 0% で、キーもコントロールも無ければ、見て分かる強さを入れる
void set_effect_on(Scene& scene, SceneEffect effect, bool on);

// 絵に使う値: オフの効果の強さを 0 にしたもの
Effects active_effects(const Effects& effects);

}  // namespace scene3d
