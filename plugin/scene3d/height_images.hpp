#pragma once
// 高さの画像で形を彫る (M2-29。scene3d/relief.hpp) ための、画像の供給元。
// 画素は描画と同じ作り置き (texture_cache) から取り出すので、同じ画像を 2 回読まない
#include "scene3d/relief.hpp"

namespace scene3d::plugin {

// プロセスで 1 つ (スレッド安全)
HeightImageSource& height_images();

}  // namespace scene3d::plugin
