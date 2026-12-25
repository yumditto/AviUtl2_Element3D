#pragma once
// 霧と光の筋 (M2-54。docs/m2-volume.md)
//
// 空気中の細かい粒が、ライトと周りの光を散らし (足す光)、奥の物の光を隠す (透過率)。1 つの粒が散らした光が、ほかの粒で
// もう一度散らばる分は数えない。
//   濃さ σ(p) = density × 高さによる割合 × ムラ (1 px 進む間に隠れる割合)
//   透過率 T(d) = exp(-∫σ)、足す光 S(d) = ∫ T σ L。L = 色 × (Σ ライトの光 × 位相 × 影 + 周りの光)
//   見える色 = T × 物の色 + S
// 描くときは、画面を粗い升目に、奥行きを fog_slice_depth で区切った立体の格子に S と T を 1 回だけ書き、どの面も
// 自分の位置で引く (plugin/render/shaders/fog.hlsl・fog_volume.hlsl はここの式を写したもの。変えるときは両方をそろえる)
#include <cstdint>

#include "text3d/math.hpp"

namespace text3d {

struct FogParams {
    Vec3 color{1.0f, 1.0f, 1.0f};  // 散らす光に掛ける色 (リニア)
    float density = 0.0f;          // 濃さ (1 px あたり)。0 なら霧なし
    float start = 0.0f;            // 視点からこの距離までは霧なし (px)
    float range = 5000.0f;         // 霧のある一番遠い距離 (px)。それより奥には霧が無い
    // 高さ: height_base (Y) より上 (-Y) ほど薄くする。height_fade 上がると約 5% になる。0 ならどの高さも同じ
    float height_base = 0.0f;
    float height_fade = 0.0f;
    // ムラ: 0 = 一様、1 = 切れ間のある霧
    float noise = 0.0f;
    float noise_size = 400.0f;   // 模様の大きさ (px)
    Vec3 noise_offset;           // 模様をずらす量 (px)
    float noise_phase = 0.0f;    // 模様の変化 (rad)
    float light = 1.0f;          // ライトの光を散らす強さ
    float anisotropy = 0.0f;     // -0.95〜0.95。大きいほど、光の進む向きへ散らす (光源の方を見ると明るい)
    Vec3 ambient;                // 周りから来る光 (リニア。color を掛ける)

    bool visible() const { return density > 0.0f && range > start; }
};

// 1000 px 先の物が隠れる割合 (0〜1) → 濃さ (1 px あたり)
float fog_density_from_cover(float cover);
inline constexpr float kFogCoverDistance = 1000.0f;
inline constexpr float kFogMaxCover = 0.9999f;

// 点 p の濃さ (1 px あたり。距離の範囲は見ない)
float fog_density(const FogParams& f, Vec3 p);
// ムラの値 (およそ 0〜2、平均はほぼ 1)
float fog_noise(Vec3 q, float phase);
// 散らす向きの偏り (Henyey-Greenstein)。どの向きへも同じに散らすとき 1。cos_angle: 光の進む向きと、散った後の向きの角度の cos
float fog_phase(float cos_angle, float anisotropy);

// ---- 奥行きの区切り ----
// 手前を細かく、奥を粗く区切る。w (0〜1) と奥行き z (視点の正面の向きに測る) の対応
struct FogSlices {
    float first = 0.0f;    // w = 0 の奥行き
    float last = 5000.0f;  // w = 1 の奥行き
};
inline constexpr float kFogSliceScale = 700.0f;  // この奥行きまではほぼ同じ厚さで、そこから先は奥行きに比例して厚くする
float fog_slice_depth(const FogSlices& s, float w);
float fog_slice_coord(const FogSlices& s, float z);  // 範囲の外は 0 か 1

// ---- 格子の大きさ ----
enum class FogQuality { Light, Standard, High };
struct FogGrid {
    int width = 0, height = 0, slices = 0;
    int steps = 1;  // 1 区切りの中で光を調べる数 (4×4 の升目で位置をずらすので、ならした後はこの 16 倍)
};
// 出力 (描く大きさでなく、できあがりの px) から決める
FogGrid fog_grid(FogQuality quality, int width, int height);

// ---- 積分 ----
struct FogSample {
    Vec3 light;            // S
    float through = 1.0f;  // T
};
// 濃さ density の中を length 進む。light = そこで散らす光 (色を掛けた後)
FogSample fog_step(const FogSample& s, float density, Vec3 light, float length);
struct FogPixel {
    Vec3 color;  // 乗算済みα
    float alpha = 0.0f;
};
// ほかの絵に重ねる面に掛ける: 色 × T + S × α。αは変えない (透ける分の霧は、後ろの絵に掛かっている)
FogPixel fog_over(const FogSample& s, const FogPixel& c);
// 後ろの絵ごと置き換える画素に掛ける: 色 × T + S。後ろが透ける分も霧で隠れる (何も無い所に敷く霧と同じ)
FogPixel fog_cover(const FogSample& s, const FogPixel& c);
// fog_cover した絵から、手前 (front) の霧を取り除く (屈折で、後ろの絵の写しを読むとき)
FogPixel fog_remove(const FogSample& front, const FogPixel& c);
inline constexpr float kFogMinThrough = 1.0f / 256.0f;  // これより薄くしか見えない物は、取り除いても元に戻らない

}  // namespace text3d
