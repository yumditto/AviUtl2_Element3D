#pragma once
// 3Dシーン core: モデルの一覧の小さな絵のシーン (M2-33。docs/m2-presets.md)
//
// オブジェクトを、斜め前から見てちょうど収まる大きさの正方形の小さなシーンにする。絵はモデルを見分けるためのものなので、
// 今のシーンの環境・ライトに関係なくいつも同じ (スタジオの環境と既定のキーライト)。
#include <functional>

#include "scene3d/scene.hpp"
#include "scene3d/shape.hpp"

namespace scene3d {

// scene (モデルのプリセットの中身か、モデルのファイルを足しただけのシーン) のオブジェクトを写すシーン。
// shape_of: オブジェクトの形 (無ければ null)。写すものが無ければ空のシーン
Scene make_model_preview_scene(const Scene& scene, const std::function<const BuiltShape*(const Object&)>& shape_of);

}  // namespace scene3d
