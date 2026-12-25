#pragma once
// 煙・雲 (範囲のあるボリューム。M2-55。docs/m2-volume.md)
//
// 濃さは、範囲の縁で 0 になる形 (volume_body) を、ムラ (volume_noise) で削って決める。
//   値 v = 形 - 強さ × (1 - ムラ)、割合 = v を伸ばして 0〜1 に切り詰めたもの (volume_cover)
// 切り詰める前の値 v を立体の格子に書き、描く画素は格子を補間してから切り詰める (輪郭が升目の形にならない)。
// 座標は物の座標 (px)。範囲の真ん中が原点
// plugin/render/shaders/volume.hlsl はここの式を写したもの。変えるときは両方をそろえる
#include <array>
#include <cstdint>
#include <vector>

#include "text3d/fog.hpp"
#include "text3d/math.hpp"

namespace text3d {

enum class VolumeShape { Box, Sphere, Cylinder };  // 円柱の軸は Y

inline constexpr int kVolumeMaxDetail = 6;

struct VolumeParams {
    VolumeShape shape = VolumeShape::Sphere;
    Vec3 half{200.0f, 200.0f, 200.0f};  // 範囲の大きさの半分
    float density = 0.0f;               // 一番濃い所の濃さ (1 px あたり)
    float edge = 0.5f;                  // 縁のぼかし (0〜1。1 = 真ん中だけが一番濃い)
    float noise = 0.0f;                 // ムラの強さ (0 = 一様、1 = 輪郭のはっきりした塊)
    float noise_size = 200.0f;          // 一番大きいムラの大きさ (px)
    int detail = 4;                     // ムラを重ねる段の数 (1〜kVolumeMaxDetail)
    float puff = 0.0f;                  // もこもこ (0 = 筋のような煙、1 = 丸い塊の集まり)
    Vec3 noise_offset;                  // 模様をずらす量 (px)
    float noise_phase = 0.0f;           // 模様の変化 (rad)
};

// 範囲の形 (縁と外 = 0。縁のぼかしの分だけ入ると 1)
float volume_body(const VolumeParams& v, Vec3 p);
// 切り詰める前の値。octaves: ムラの段のうち使う数 (detail より小さければ、残りは描くときに足す)
float volume_value(const VolumeParams& v, Vec3 p, int octaves = kVolumeMaxDetail);
// 残りの段 (from 段目から後) が volume_value に足す量
float volume_fine(const VolumeParams& v, Vec3 p, int from);
// 値がどこでも同じか (値の格子を作り直さずに済むか。濃さは値に関係しない)
bool same_volume_value(const VolumeParams& a, const VolumeParams& b);
// 値 → 濃さの割合 (0〜1)。body: その点の volume_body (範囲の外へはみ出さない)
float volume_cover(const VolumeParams& v, float value, float body);
// 切り詰める前の量 (volume_cover の 0〜1 に切り詰める手前) が a から b へ直線で変わる間の、割合の平均。
// 視線を進む区切りが粗くても、輪郭に段が出ない
float volume_cover_mean(float a, float b);
// 点 p の濃さ (1 px あたり)
float volume_density(const VolumeParams& v, Vec3 p);

// 視線 origin + t × dir (t ≧ 0) が範囲の中を通る所。通らなければ false
bool volume_span(const VolumeParams& v, Vec3 origin, Vec3 dir, float& enter, float& leave);

// ---- 格子の大きさと、調べる細かさ ----
struct VolumeGrid {
    std::array<int, 3> cells{};  // 値の格子
    std::array<int, 3> lit{};    // 届く光の格子
    int split = 0;               // ムラの段のうち、格子に入れる数 (升目より細かい段は、描くときに画素ごとに足す)
    int steps = 1;               // 視線が範囲を通る所を、いくつに区切るか
    int shadow_steps = 1;        // 自分の影を調べる区切りの数
};
VolumeGrid volume_grid(FogQuality quality, const VolumeParams& v);

// ---- ムラ ----
// 1 段の模様は、kVolumeNoiseCells 升で繰り返す立体の画像に 1 回だけ作っておく。2 成分の間を回して変化させる
inline constexpr int kVolumeNoiseCells = 16;
inline constexpr int kVolumeNoiseTexels = 128;
// 1 段の値 (およそ -1〜1)。q は升目の単位
float volume_octave(Vec3 q, float phase);
// 画像 (texels³ × 2 成分、-32767〜32767 = -1〜1)。x が一番速く変わる
std::vector<std::int16_t> volume_noise_image(int texels = kVolumeNoiseTexels);

}  // namespace text3d
