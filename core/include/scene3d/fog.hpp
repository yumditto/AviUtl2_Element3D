#pragma once
// シーンの霧 (Fog) → 描画に渡す値 (M2-54。docs/m2-volume.md)
#include "scene3d/scene.hpp"
#include "text3d/fog.hpp"

namespace scene3d {

// 強さ 100% のライトが霧を照らす明るさ。光を同じだけ受けた白い面を 1 とした値
// (粒はどの向きへも散らすので、面より暗い。本物は 1/4 だが、光の筋が見えにくいので持ち上げてある)
inline constexpr float kFogLightScale = 0.5f;

// environment: 環境の平均の色 (リニア。環境の明るさを掛けた後)、ambient: 環境光の合計 (リニア)
text3d::FogParams fog_params(const Fog& fog, Vec3 environment, Vec3 ambient);

}  // namespace scene3d
