#pragma once
// 煙・雲のオブジェクト (ObjectType::Volume。M2-55。docs/m2-volume.md)
#include <limits>
#include <string>

#include "scene3d/frame.hpp"
#include "scene3d/scene.hpp"
#include "text3d/text_mesh.hpp"
#include "text3d/volume.hpp"

namespace scene3d {

// 追加するときに選ぶ、初めの値の組 (どちらも同じ種類のオブジェクトで、値を変えれば行き来できる)
enum class VolumePreset { Smoke, Cloud };
inline constexpr int kVolumePresetCount = 2;
const char* volume_preset_label(VolumePreset preset);
VolumeProps volume_preset(VolumePreset preset);
std::string add_volume(Scene& scene, VolumePreset preset);

const char* volume_shape_label(text3d::VolumeShape shape);

// 強さ 100% のライトが煙・雲を照らす明るさ。光を同じだけ受けた白い面を 1 とした値 (厚い雲の、光が当たる側がほぼ白になる)
inline constexpr float kVolumeLightScale = 0.9f;
inline constexpr float kVolumeAmbientScale = 0.5f;
inline constexpr float kVolumeCoverDistance = 100.0f;  // 「濃さ」は、これだけ進む間に隠れる割合

// 描画に渡す値。長さは物の座標 (拡大率を変えても、見え方の濃さは変わらない)
struct VolumeLook {
    text3d::VolumeParams params;
    Vec3 color{1.0f, 1.0f, 1.0f};  // リニア
    float light = 1.0f;            // kVolumeLightScale を掛けた後
    float anisotropy = 0.0f;
    float shadow = 1.0f;           // 自分の影の濃さ (届く光を計算するときに、濃さに掛ける)
    Vec3 ambient;                  // 周りの光 (color を掛ける。kVolumeAmbientScale を掛けた後)
    Vec3 glow;                     // 光る色 (リニア)

    bool visible() const { return params.density > 0.0f; }
};
// environment: 環境の平均の色 (リニア。環境の明るさを掛けた後)、ambient: 環境光の合計 (リニア)
VolumeLook volume_look(const VolumeProps& props, Vec3 environment, Vec3 ambient);

// 範囲を囲む直方体 (物の座標)
text3d::Bounds volume_bounds(const VolumeProps& props);
// 視点の点に見えている煙・雲の id (無ければ空)。scene は evaluate の結果。behind: その点に写っている面の奥行き
// (SurfaceHit::depth。無ければ無限大)。後ろに面があれば、半分より多く隠しているときだけ (煙ごしに見えている物も選べるように)
std::string pick_volume(const Scene& scene, const FrameCamera& camera, float width, float height, float x, float y,
                        float behind = std::numeric_limits<float>::infinity());

}  // namespace scene3d
