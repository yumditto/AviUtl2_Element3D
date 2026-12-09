#pragma once
// 3Dテキスト コア: 被写界深度 (ピントの合っていない奥行きをぼかす, DOF)
//
// 描いた後の深度から画素ごとの「ぼけの半径」(錯乱円, CoC) を決め、縮小した画像の上で円盤状に集めてぼかす。
//   1. ぼけの半径: ピントの位置 ± 範囲/2 の中は 0、そこから falloff の奥行きで blur (出力の px) まで直線で増える
//   2. 縮小: 内部の画像を dof_downsample_factor 倍 (2 × 高品質の縮小の倍率) で縮める。色は平均 (乗算済みα)、
//      ぼけの半径は文字がある画素の最大、奥行きは一番手前 (何もない所は kDofEmptyZ)
//   3. 広げ: 「その画素まで届くぼけ」の最大を横 → 縦に調べる (集める円盤の半径)
//   4. 集める: 円盤の輪 (間隔 2 画素、1〜kDofMaxRings 本、i 本目に 8i 点、帯の真ん中) の点を読み、重みで平均する。
//        文字の点: 自分より手前 (同じ奥行きも) なら「その点のぼけが届く」= saturate(点の半径 - 距離 + 1)、
//                  奥ならさらに自分のぼけの中だけ = saturate(min(点の半径, 自分の半径) - 距離 + 1)
//        何もない点 (と画像の外): 透明として saturate(自分の半径 - 距離 + 1)。自分が何もない画素なら自分の半径 = 広げた半径
//      → 文字の外にもぼけが広がり (不透明度も下がる)、くっきりした文字に奥のぼけは被らない
//   5. 3×3 のテント (1 2 1) でならす
//   6. 元の大きさで、ぼけの半径 (縮小の画素) が 0.5〜1.5 の間で元の画像からぼかした画像へ切り替える
//      (文字がある画素は自分の半径、何もない画素は広げた半径。ぼかした画像は双線形で読む)
// 仮定: 手前のぼけた文字は、奥のくっきりした文字に被らない (集める半径を自分のぼけに合わせるため)。
// B方式のシェーダ (plugin/bcommon/shaders/dof.hlsl) はここの式を写したもの。変えるときは両方をそろえる。
#include <vector>

#include "text3d/bloom.hpp"

namespace text3d {

struct DofParams {
    float blur = 0.0f;          // 一番ぼけた所のぼけの半径 (出力の px)。0 ならなし
    float focus_offset = 0.0f;  // ピントの位置: 注視点 (文字の中心) からの奥行きのずれ (文字の座標の px、正 = 奥)
    float focus_range = 20.0f;  // ピントが合っている奥行きの幅 (px)。この中はぼけない
    float falloff = 200.0f;     // ピントの範囲の端から、ぼけきるまでの奥行き (px)。0 なら範囲の外はすぐ blur
};

inline constexpr float kDofEmptyZ = 1e30f;  // 何もない画素の奥行き
inline constexpr int kDofMaxRings = 8;
inline constexpr float kDofMaxBlur = 200.0f;  // blur の上限 (出力の px)

// 視点からの奥行き view_z のぼけの半径 (出力の px、0〜blur)。focus_z = 視点からピントまでの距離
float dof_coc(float view_z, float focus_z, const DofParams& p);
// 縮小の倍率 (内部の画素 → ぼかす画像の画素)。scale = 高品質の縮小の倍率
int dof_downsample_factor(int scale);
// 縮小した画像の大きさ (切り上げ)
int dof_small_size(int full, int factor);
// 円盤の輪の数 (半径 r 画素、間隔 2 画素で 1〜kDofMaxRings)
int dof_ring_count(float r);
// 輪 ring (1〜rings) の j 番目 (0〜8 ring - 1) の点。半径 1 の円盤の中 (長さ (ring - 0.5) / rings = 輪の帯の真ん中)
Vec2f dof_kernel_point(int ring, int j, int rings);
// 重み saturate(x)
inline float dof_saturate(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }

// まとめて: img (内部の大きさ、HDR・乗算済みα) を深度 (z/w、何もない所は 1、img と同じ大きさ) からぼかす。
// near_z / far_z は投影のパラメータ、focus_z は視点からピントまでの距離、
// px_scale は出力の 1px が内部の何画素か (高品質の縮小の倍率など)、factor は dof_downsample_factor
void apply_depth_of_field(HdrImage& img, const std::vector<float>& depth, float near_z, float far_z, float focus_z,
                          const DofParams& p, float px_scale, int factor);

}  // namespace text3d
