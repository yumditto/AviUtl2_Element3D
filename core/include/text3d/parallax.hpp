#pragma once
// 3Dシーン M1-11: 高さの画像 (docs/m1-material-design.md 5.5・4.21)
//
// 形は変えず、見る向きに合わせて画像の座標をずらして、面がへこんで見えるようにする (視差。Parallax Occlusion Mapping)。
// 質感の「形も凹凸」がオンなら、形そのものを彫り (scene3d/relief.hpp、M2-29)、視差は使わない。
// 画像の一番明るい所を面の高さとし、暗い所ほど奥にする。法線マップの無い質感では、高さの傾きから面の向きも作る。
// 式は plugin/render/shaders/texture_maps.hlsl の parallax_coord・height_normal・carved_side・visible_normal に写してある (変えるときは両方をそろえる)
#include <functional>

#include "text3d/image_mips.hpp"
#include "text3d/math.hpp"

namespace text3d {

// 高さの画像の、使うチャンネルの値の範囲 (反転した後)。hi = 面の高さ
struct HeightRange {
    float lo = 0.0f;
    float hi = 1.0f;
};
HeightRange height_range(const ChannelRanges& ranges, int channel, bool invert);

// 画像の u・v が、面の上を動いたときに変わる速さ (1 px あたり)。面に沿った向き
struct UvGradient {
    Vec3 u, v;
    bool valid = false;  // 画像の座標が変わらない面 (UV なし) なら false
};
// n = 面の法線 (長さ 1)、px・py = 位置の、画面の右・下へ 1 画素の変化、uvx・uvy = 画像の座標の同じ変化
UvGradient uv_gradient(Vec3 n, Vec3 px, Vec3 py, Vec2 uvx, Vec2 uvy);
// 高さ 1 (白と黒の差) の深さ (px)。scale = 質感の「高さの強さ」(画像 1 枚の大きさに対する割合)。
// 画像 1 枚の大きさ = 面の上での画像の面積の平方根
float height_depth(const UvGradient& g, float scale);

inline constexpr int kParallaxMaxSteps = 48;       // 視線をたどる回数の上限
// 面をこれより浅い角度 (約 17 度) で見るときは、浅いほどずれを 0 へ減らす (球の輪郭や寝た面が 1 画素ごとにざらつくのを防ぐ)
inline constexpr float kParallaxFadeCos = 0.3f;
inline constexpr float kParallaxMinPixels = 0.25f; // ずれが画面でこれより小さければ何もしない (遠くの物は重くならない)

// 視線が高さの面に当たる所までの、画像の座標のずれ。v = 面から視点への向き (長さ 1。n と同じ側)、
// depth = height_depth の値、height(uv) = 高さ (0〜1)、uv = 面の上の画像の座標
Vec2 parallax_shift(Vec3 n, Vec3 v, Vec3 px, Vec3 py, const UvGradient& g, float depth, HeightRange range, Vec2 uv,
                    const std::function<float(Vec2)>& height);

// 高さの傾きから作る法線。du・dv = 画像の u・v が 1 増えるときの高さ (0〜1) の変化
Vec3 height_normal(Vec3 n, const UvGradient& g, float depth, float du, float dv);

// ---- 高さの画像で形を彫った面の陰影 (M2-29。scene3d/relief.hpp) ----
// 頂点の法線は彫る前の面のままなので、彫った山は、元の面が向こうを向いた所 (輪郭のすぐ先) でも見える
inline constexpr float kCarvedMinCos = 0.15f;    // 見えている面は、視線に対して少なくともこれだけは手前を向いているとみなす
inline constexpr float kCarvedGrazeCos = 0.02f;  // 彫った形の法線まで向こうを向いているときの下限
// 彫る前の面の法線 n を、見えている側へ向ける。見えている三角形 (px・py) の向きと比べる
// (視線 v と比べると、元の面の輪郭の線を境に陰影が裏返る)
Vec3 carved_side(Vec3 n, Vec3 v, Vec3 px, Vec3 py);
// 見えている点なのに視点と反対を向いた法線 n を、彫った形の法線 h (height_normal) の側へ起こす
Vec3 visible_normal(Vec3 n, Vec3 h, Vec3 v);

}  // namespace text3d
