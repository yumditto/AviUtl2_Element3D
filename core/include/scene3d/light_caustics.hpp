#pragma once
// 3Dシーン core: 集光の絵を作るライトと、写す範囲 (M2-37。docs/m2-crystal.md)
//
// 影を落とすライトのうち、クリスタルを照らすものごとに 1 枚。クリスタルと、曲がった光が届くその周りを写す
// (text3d の caustics.hpp がこの範囲へ光の束を飛ばす)。
#include <vector>

#include "scene3d/light.hpp"
#include "scene3d/shadow.hpp"
#include "text3d/caustics.hpp"

namespace scene3d {

struct CausticPlan {
    std::vector<text3d::CausticFrame> frames;
    std::vector<int> first;  // [ライトの番号] → frames の番号 (-1 なら作らない)
};

// items: 影を落とす・受ける物。glass: 同じ並びで、光が通る質感のある物。shadows: plan_shadows の結果 (影を落とすライトだけに作る)
CausticPlan plan_caustics(const LightRig& rig, const std::vector<ShadowItem>& items, const std::vector<bool>& glass, const ShadowPlan& shadows);

}  // namespace scene3d
