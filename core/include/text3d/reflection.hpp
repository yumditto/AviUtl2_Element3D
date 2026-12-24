#pragma once
// 3Dシーン M2-39: 映り込み (docs/m2-reflection.md)
//
// 金属・つやのある面に、ほかの物を映す。映り込む面の画素ごとに鏡の向きへ光線を出し (木は bvh)、当たった物の色で環境の光を置き換える。
// 光線の向きは決まった並びで選ぶ (くじを使わないので、粒もちらつきも出ない)。粗い面は、隣り合う 4×4 画素で違う向きを調べて、後でならす。
// reflect.hlsl はここの式を写したもの。変えるときは両方をそろえる。
#include "text3d/math.hpp"
#include "text3d/outline.hpp"
#include "text3d/pbr.hpp"

namespace text3d {

// ---- 品質 ----

inline constexpr int kReflectionOff = 0;       // 環境だけが映る (M2-39 より前の描き方)
inline constexpr int kReflectionStandard = 1;
inline constexpr int kReflectionHigh = 2;

struct ReflectionQuality {
    int samples = 1;     // 鏡に近い面の、1 画素で調べる向きの数の上限 (縁をなめらかにする)
    int enough = 1;      // この数まで見て色がそろっていれば終わる (samples 以下)
    int rough = 1;       // 粗い面の、1 画素で調べる向きの数 (4×4 画素で、この 16 倍の向きを分け合う)
    int rays = 4;        // 1 つの向きに飛ばす光線の上限 (ガラス・鏡を通るたびに 1 本)
    float least = 1.0f;  // 映った金属の面が返す割合がこれより大きければ、その先もたどる。小さければ環境が映っているものとする
};
// moving: エディタで動かしている途中 (軽くする)。single: 同じ絵を何十回も描いて平均するので、1 回だけ見ればよい (被写界深度の高品質)
ReflectionQuality reflection_quality(int level, bool moving, bool single);

// ---- どの面に使うか ----

inline constexpr float kReflectionMirror = 0.04f;     // これよりなめらかな面は鏡として調べる (広がりを使わない)
inline constexpr float kReflectionRough = 0.8f;       // これより粗い面には映さない (環境だけ)
inline constexpr float kReflectionRoughFade = 0.55f;  // ここから粗くなるほど、環境だけの絵に戻していく
// この質感に、ほかの物が映ることがあるか
bool reflects_objects(const PbrMaterial& m);
// 面が返す割合 (一番強い色)・拡散の明るさ・粗さから、映り込みをどれだけ使うか (0〜1)。
// 弱い映り込みは、ぼけていたり面が明るかったりすると見えないので 0 にして、光線を使わない
float reflection_share(float reflected, float diffuse, float roughness);

// ---- 調べる向き ----

struct ReflectionSample {
    Vec2 shift;  // 画素の中の位置 (-0.5〜0.5)。どの画素でも同じ
    Vec2 lobe;   // 粗さの広がりの中の位置 (0〜1。sample_ggx_normal の u)。4×4 画素で違う
};
// apart: 下の値
ReflectionSample reflection_sample(int sample, int samples, int x, int y, float apart);
// 粗さの広がりを、隣り合う画素でどれだけ分け合うか (0〜1)。pixel: 奥行き 1 の所の 1 px の幅、turn: 隣の画素との面の向きの差 (rad)。
// 細いベベルのように、1 画素の中で面の向きが粗さの広がりより大きく変わる所は、後で隣とならせないので分け合わない
float reflection_apart(float roughness, float pixel, float turn);
inline constexpr float kReflectionTail = 0.9f;  // 光沢の裾を切る: 鏡の向きから遠くへ外れる 1 割は使わない

// ---- ならす ----

// 映った物のぼけの大きさ (px)。distance: 面から物まで、depth: 視点から面まで、pixel: 奥行き 1 の所の 1 px の幅、
// turn: 隣の画素との、面の向きの差 (rad)
float reflection_blur(float distance, float depth, float roughness, float pixel, float turn);
// ならすときの、隣の画素の重み。1 回目は 4×4 画素、2 回目 (second) は 4 px おきの 4×4 画素。
// turn: 面の向きの差 (rad)、gap: 面の平らな延長からのずれ (px)、away: 画素どうしの離れ (px)、blur: 上の値 (窓の中で一番大きいもの)
float reflection_weight(float turn, float gap, float away, float roughness, float blur, bool second);

}  // namespace text3d
