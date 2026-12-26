#pragma once
// 空気中の浮遊物のオブジェクト (ObjectType::Motes。M2-56。docs/m2-volume.md)
#include <string>

#include "scene3d/frame.hpp"
#include "scene3d/scene.hpp"
#include "text3d/motes.hpp"
#include "text3d/text_mesh.hpp"

namespace scene3d {

// 追加するときに選ぶ、初めの値の組 (どれも同じ種類のオブジェクトで、値を変えれば行き来できる)
enum class MotesPreset { Dust, Glow, Snow };
inline constexpr int kMotesPresetCount = 3;
const char* motes_preset_label(MotesPreset preset);
MotesProps motes_preset(MotesPreset preset);
std::string add_motes(Scene& scene, MotesPreset preset);

// 描画に渡す値。長さは物の座標
struct MotesLook {
    text3d::MotesParams params;
    Vec3 color{1.0f, 1.0f, 1.0f};  // リニア
    float light = 1.0f;            // 強さ 100% のライトを同じだけ受けた白い面を 1 とした、粒の明るさ
    float anisotropy = 0.0f;
    float soft = 0.0f;             // 粒のぼかし (0〜1)
    Vec3 ambient;                  // 周りの光 (リニア。color を掛ける)
    Vec3 glow;                     // 光る色 (リニア)

    bool visible() const { return params.count > 0 && params.opacity > 0.0f && params.size > 0.0f; }
};
// environment: 環境の平均の色 (リニア。環境の明るさを掛けた後)、ambient: 環境光の合計 (リニア)
MotesLook motes_look(const MotesProps& props, Vec3 environment, Vec3 ambient);

// 範囲を囲む直方体 (物の座標)
text3d::Bounds motes_bounds(const MotesProps& props);
// 視点の点の近くに見えている粒の、浮遊物の id (無ければ空)。scene は evaluate の結果。後ろに面が無い所だけで使う
// (粒は小さいので、少し外れても選べる。面に重なる粒まで拾うと、後ろの物を選べない)
std::string pick_motes(const Scene& scene, const FrameCamera& camera, float width, float height, float x, float y);

}  // namespace scene3d
