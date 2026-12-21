#pragma once
// テスト: カメラのオブジェクト (M2-1) を一覧の後ろへ寄せる。
// カメラがオブジェクトになって make_default_stage の一覧の先頭にカメラが入ったので、
// 「足した図形が objects[0] から並ぶ」前提のテストはこれで並びをそろえる (順番のほかは変えない)
#include <algorithm>

#include "scene3d/scene.hpp"

namespace scene3d::test {

inline void cameras_last(Scene& s) {
    std::stable_partition(s.objects.begin(), s.objects.end(), [](const Object& o) { return o.type != ObjectType::Camera; });
}

}  // namespace scene3d::test

namespace scene3d::test {

// カメラの無い make_default_stage (版 5 までの「文字を置かないシーン」と同じ一覧の並び)。
// カメラが無いときは正面 1000 の既定のカメラで描くので、既定のカメラの写り方は変わらない
inline Scene stage_without_camera(const Settings& settings = Settings{}) {
    Scene s = make_default_stage(settings);
    std::erase_if(s.objects, [](const Object& o) { return o.type == ObjectType::Camera; });
    s.active_camera.clear();
    return s;
}

}  // namespace scene3d::test
