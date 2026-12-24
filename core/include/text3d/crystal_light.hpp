#pragma once
// 3Dシーン M2-35: クリスタルの中を通る光 (docs/m2-crystal.md)
//
// クリスタルの写る所を、画素ごとに面へ入り、中の屈折・反射をたどって出ていく光を集める。くじを使わないので粒は出ない。
// 隣の画素との開きと、波長による開きは、光の束の太さとして一緒に運び、出た先でその分だけぼかして読む。
// crystal.hlsl はここの式を写したもの。変えるときは両方をそろえる。
// 木のたどり方 (trace_ray) は bvh、境目のフレネル・屈折の式は ray_sampling にある。
#include "text3d/camera.hpp"
#include "text3d/math.hpp"
#include "text3d/outline.hpp"

namespace text3d {

// ---- 品質 ----

inline constexpr int kCrystalOff = 0;       // 中をたどらず、表面だけから計算する (M2-35 より前の描き方)
inline constexpr int kCrystalStandard = 1;
inline constexpr int kCrystalHigh = 2;

struct CrystalQuality {
    int samples = 1;     // 1 画素の中を見る回数の上限
    int enough = 1;      // この回数まで見て色がそろっていれば、そこで終わる (samples 以下)
    int rays = 8;        // 1 回に飛ばす光線の上限
    float least = 0.1f;  // これより弱い枝はたどらず、ぼかした環境の光で済ませる
    float same = 0.05f;  // そろっているとみなす色の差 (明るさを 0〜1 に縮めた値)
    bool waves = false;  // 分散のあるガラスを、1 回ごとに違う波長で見る (面の境目にも虹が出る)
};
// moving: エディタで動かしている途中 (軽くする)。single: 同じ絵を何十回も描いて平均するので、1 回だけ見ればよい (被写界深度の高品質)
CrystalQuality crystal_quality(int level, bool moving, bool single);

// ---- 画素の中の位置と波長 ----

// sample 番目 (0 から) の画素の中の位置 (x・y。0〜1) と波長 (z。0 = 赤の端、1 = 紫の端)。
// 初めの数個だけでもばらけて、足していっても偏らない (R2 列と黄金比)。1 回だけなら真ん中
Vec3 crystal_sample(int sample, int samples);
// 波長 t の、赤・緑・青の重み (山形。ray_spectrum と同じ形)
Vec3 crystal_wave(float t);
// 波長 t の屈折率のずれ (分散の値に掛ける。−1.5〜1.5)
float crystal_wave_shift(float t);
// 1 回で赤・緑・青の全部を見るとき、出ていく光をいくつの向きに分けて読むか。重みは crystal_wave ÷ kCrystalTapSum で、足すと 1
inline constexpr int kCrystalTaps = 6;
inline constexpr Vec3 kCrystalTapSum{1.75f, 2.0f, 1.75f};

// ---- 光の束 ----

struct GlassBeam {
    Vec3 d;              // 進む向き (長さ 1)
    Vec3 fan;            // 屈折率のずれ (分散の値) 1 あたりの、向きの変わり方
    float spread = 0.0f; // 進む長さあたりの広がり (rad)
};
// 面 (d と向かい合う法線 n) での反射。tilt: 束の幅の中で法線が傾く量 (rad) = 面の丸み × 束の太さ
GlassBeam reflect_beam(const GlassBeam& in, Vec3 n, float tilt, float roughness);
// 屈折。ior・dispersion: ガラスの屈折率・分散、leaving: ガラスから出る。reflected: はね返る割合 (全反射なら 1)
GlassBeam refract_beam(const GlassBeam& in, Vec3 n, float ior, float dispersion, bool leaving, float tilt, float roughness, float& reflected);

// ---- 出た先 ----

// ライトの光る所の見え方: 向きの差 (長さ) が offset のときの、明るさ ÷ ライトの明るさ。size: 見かけの半径 (rad)。
// 全部の向きで足すと、拡散の面が受ける光と同じになる
inline constexpr float kCrystalLightSize = 0.07f;  // 見かけの半径の下限
float crystal_light_disc(float offset, float size);

// ---- 画面 ----

// 画面の点から光線を作る値: 画面の点 (x, y) (−1〜1、上が +) を通る光線は、origin から dir + right·x + up·y の向き。
// 長さは視点からの奥行き 1 あたり
struct CrystalView {
    Vec3 origin, dir, right, up;
};
// view_proj: 点 (縦ベクトル) をクリップ座標へ。shift・slide: 被写界深度の高品質でレンズの位置をずらした投影
// (画面の位置 = もとの位置 + shift + slide ÷ 奥行き。使わなければ 0)
CrystalView crystal_view(const Mat4& view_proj, Vec3 eye, Vec2 shift = {0.0f, 0.0f}, Vec2 slide = {0.0f, 0.0f});

// 光を追う所 (width × height px) の画素を、8×8 のタイルごとに、近い画素どうしが続くように並べる (M2-38)。
// 番号は 0〜crystal_pixels − 1。端のタイルには、はみ出す画素の番号も入る
int crystal_pixels(int width, int height);
struct CrystalPixel {
    int x = 0, y = 0;
};
CrystalPixel crystal_pixel(int index, int width);

// crystal_pixels 個の画素を、GPU に 1 度に渡す分に分ける数。Windows は長すぎる仕事を止めるので、短く区切る
int crystal_batches(int pixels, int samples);

// 光を追う所 (width × height px) を、GPU に 1 度に渡す横長の帯に分ける数
int crystal_bands(int width, int height, int samples);

}  // namespace text3d
