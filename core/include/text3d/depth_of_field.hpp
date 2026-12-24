#pragma once
// 3Dテキスト コア: 被写界深度 (ピントの合っていない奥行きをぼかす, DOF)
//
// 描いた後の深度から画素ごとの「ぼけの半径」(錯乱円, CoC) を決め、縮小した画像の上で円盤状に集めてぼかす。
// 奥のぼけと手前のぼけを別の層に分ける (M2-25)。1 枚の絵のまま集めると、手前のぼけた物の輪郭が硬く残り、
// ピントの合った物の色が奥のぼけに混ざるため。
//   1. ぼけの半径: ピントの位置 ± 範囲/2 の中は 0。そこから falloff の奥行きで blur (出力の px) まで直線で増えるか、
//      レンズの式 (lens > 0) で増える
//   2. 縮小して 3 つに分ける: 奥の層・手前の層・ピントの合った所。層は「色 × 重み」と「重み・重み ÷ 半径」で持ち、
//      段々に縮めた絵 (ミップ) を作る。色 × 重み なので、縮めても隣の層と混ざらず、明るさの合計も変わらない。
//      縮めたときの半径は 1 ÷ 半径 の平均 (小さくぼける物の縁が、周りの大きいぼけにつられて広がらない)。
//      何もない所は、一番奥の透明な物として奥の層に入れる。画像の外は端で折り返した絵とみなす
//   3. 奥のぼけ: 自分の半径の円盤の中を集める。自分より手前の物 (半径が小さい) は「その物のぼけがここをどれだけ隠すか」で
//      上に重ね、残りを自分と同じか奥の色の平均で埋める。ピントの合った所の色は入らない
//   4. 手前のぼけ: ここまで届く一番大きい半径 (8 画素四方のタイルごとに広げて求める) の円盤の中を集め、色と「隠す割合」を出す
//   5. 元の大きさで重ねる: 元の画像 → 奥のぼけ (半径 0.5〜1.5 の間で切り替え) → 手前のぼけ。手前のぼけた物の裏に隠れて
//      分からない所は、周りの色 (手前の物を除いた絵を段々に縮めたもの) で埋める
// 円盤の点は輪に並べ、内側ほど細かくする (半径の違う物が混ざっても、小さいぼけの点が足りなくならない)。
// 輪の間隔に合わせたミップを読むので、半径が大きくても点のすき間が見えず、小さな光も均一な円になる。
//
// B方式のシェーダ (plugin/render/shaders/dof.hlsl) はここの式を写したもの。変えるときは両方をそろえる。
#include <vector>

#include "text3d/bloom.hpp"

namespace text3d {

struct DofParams {
    float blur = 0.0f;          // 一番ぼけた所のぼけの半径 (出力の px)。0 ならなし
    float focus_range = 20.0f;  // ピントが合っている奥行きの幅 (px)。この中はぼけない
    float falloff = 200.0f;     // ピントの範囲の端から、ぼけきるまでの奥行き (px)。0 なら範囲の外はすぐ blur
    // 0 より大きければレンズの式 (M2-25b): 半径 = lens × |1 ÷ ピントの範囲の端 − 1 ÷ 奥行き| (上限 blur)。falloff は使わない。
    // lens = レンズの有効な半径 (シーンの px) × 焦点距離 (出力の px)
    float lens = 0.0f;
    float near_scale = 1.0f;       // ピントより手前の半径に掛ける
    float limit = 200.0f;          // 掛けた後の半径の上限 (出力の px)
};
// ぼけるか
inline bool dof_enabled(const DofParams& p) { return p.blur > 0.0f; }

inline constexpr int kDofMaxRings = 12;
inline constexpr float kDofMaxBlur = 200.0f;  // blur の上限 (出力の px)
inline constexpr int kDofTile = 8;            // 手前のぼけの半径を調べるタイル (縮小の画素)
inline constexpr int kDofMips = 7;            // 層の段の数 (縮小した大きさも 1 段に数える)
inline constexpr int kDofPad = 1 << (kDofMips - 1);  // 層の縦横はこの倍数 (どの段も割り切れて、縮めても明るさが失われない)

// 視点からの奥行き view_z のぼけの半径 (出力の px)。focus_z = 視点からピントまでの距離
float dof_coc(float view_z, float focus_z, const DofParams& p);
// 何もない所 (無限に遠い) の半径と、どこよりも大きい半径 (出力の px)
float dof_empty_radius(float focus_z, const DofParams& p);
float dof_max_radius(const DofParams& p);
// ピントが合って見える奥行きの範囲: 半径が tolerance (出力の px) を超えない所。奥の端が無限なら to = 無限大
struct DofSharpRange {
    float from, to;
};
DofSharpRange dof_sharp_range(float focus_z, const DofParams& p, float tolerance);
// 縮小の倍率 (内部の画素 → ぼかす画像の画素)。scale = 高品質の縮小の倍率
int dof_downsample_factor(int scale);
// 縮小した画像の大きさ (切り上げ)
int dof_small_size(int full, int factor);
// 層の大きさ (縮小した大きさを kDofPad の倍数に切り上げ。余りには端で折り返した絵を入れる)
int dof_layer_size(int size);
// 端で折り返した位置 (0〜size の外 → 中)
float dof_mirror(float x, float size);

// 半径 r (縮小の画素) の円盤の輪の数
int dof_ring_count(float r);
// 輪 ring (1〜rings)。半径 1 の円盤の中で、内側・外側の縁は ((ring - 1) / rings)^1.5・(ring / rings)^1.5、点は 4 ring 個
struct DofRing {
    float radius;  // 点を置く半径 (帯の面積を半分に分ける所)
    float inner, outer;
    float area;    // 点 1 つが受け持つ面積 (円盤全体が 1)
    int points;
};
DofRing dof_ring(int ring, int rings);
// 輪の j 番目の点の角度 (ラジアン)
float dof_ring_angle(int ring, int j, int points);

// 重み saturate(x)
inline float dof_saturate(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }

// まとめて: img (内部の大きさ、HDR・乗算済みα) を深度 (z/w、何もない所は 1、img と同じ大きさ) からぼかす。
// near_z / far_z は投影のパラメータ、focus_z は視点からピントまでの距離、
// px_scale は出力の 1px が内部の何画素か (高品質の縮小の倍率など)、factor は dof_downsample_factor
void apply_depth_of_field(HdrImage& img, const std::vector<float>& depth, float near_z, float far_z, float focus_z,
                          const DofParams& p, float px_scale, int factor);

}  // namespace text3d
