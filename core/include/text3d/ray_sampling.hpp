#pragma once
// 3Dテキスト コア: 光線を飛ばす向きの決め方と、ガラスの境目の式 (レイトレーシング。M2-34。docs/m2-raytracing.md)
//
// 1 枚の絵を何十回か描いて平均する。1 回ごとに、画素の中の位置・はね返る向き・屈折する色 (波長) を少しずつ変える。
// raytrace.hlsl はここの式を写したもの。変えるときは両方をそろえる。
#include <array>
#include <cstdint>
#include <vector>

#include "text3d/math.hpp"
#include "text3d/outline.hpp"

namespace text3d {

// 描いて平均する回数 (= 1 画素あたりの光線の本数) の種類
inline constexpr std::array<int, 5> kRayPassCounts = {16, 32, 64, 128, 256};
inline constexpr int kMaxRayPasses = 1024;

// ---- くじ ----

// 種を混ぜる (画素・はね返りの段・使い道ごとに別の種を作る)
std::uint32_t ray_hash(std::uint32_t x);
std::uint32_t ray_seed(std::uint32_t seed, std::uint32_t v);
// index 番目 (0 から) の 2 つの数 (0 以上 1 未満)。番号を 2 の累乗個集めると平らに散らばるので、ふつうの乱数より早く粒が消える
// (Sobol 列を種ごとにかき混ぜたもの。Burley 2020 "Practical Hash-based Owen Scrambling")。
// mask: 描く回数を 2 の累乗へ切り上げたもの − 1 (ray_index_mask)
std::uint32_t ray_index_mask(int passes);
Vec2 ray_random(std::uint32_t index, std::uint32_t mask, std::uint32_t seed);
// pass 回目の画素の中の位置 (真ん中から −0.5〜0.5 px)。平均すると縁がなめらかになる。1 回だけなら真ん中
Vec2 ray_pixel_offset(int pass, int passes);

// ---- 粒が消えた画素を早く終える (M2-36) ----

// at 回描いた後に、since 回目までの平均と、その後の平均を画素ごとに比べる。差が小さければ、その画素はもう描かない。
// 番号を 2 の累乗個ずつ区切った組はそれぞれ平らに散らばるので、途中でやめても残りの回数に偏りは出ない
struct RayCheck {
    int at = 0;
    int since = 0;
    bool operator==(const RayCheck&) const = default;
};
// passes 回描くときに見る所 (16・24・32・48・64・96… 回の後)。16 回以下なら無い = 全部の画素を同じ回数だけ描く
std::vector<RayCheck> ray_checks(int passes);
// first と rest (それぞれの重みの合計) の平均の差に掛けると、全部の平均のずれの見積もりになる値
float ray_noise_scale(float first, float rest);
// 終えてよい粒の大きさ (表示の色の 0〜255 の段)。なめらかな所は 128 回で 2。選んだ回数が多いほど小さい (回数を 4 倍にすると半分)
float ray_noise_limit(int passes);
// 細かい模様の中の粒は目につかないので、まわり 5 × 5 画素の明るさのばらつき (標準偏差。0〜255 の段) に応じて、上の値を 3 倍まで上げる
float ray_noise_masking(float contrast);

// ---- 向き ----

// 法線 n (長さ 1) に直交する 2 つの向き
void ray_frame(Vec3 n, Vec3& t, Vec3& b);
// 拡散: 法線のまわりに、余弦に比例して散らばる向き。確率の密度は cos ÷ π
Vec3 sample_cosine(Vec3 n, Vec2 u);
// 粗い鏡 (GGX): 視点から見えている小さな面の法線を 1 つ選ぶ (Dupuy・Benyoub 2023)。v は表面から視点へ、alpha = 粗さ²。
// kMirrorAlpha より小さければ、ぴったり鏡 (いつも n)
inline constexpr float kMirrorAlpha = 1e-4f;
Vec3 sample_ggx_normal(Vec3 n, Vec3 v, float alpha, Vec2 u);
// その法線ではね返した向きの確率の密度 (立体角あたり)
float ggx_reflection_density(float n_dot_v, float n_dot_h, float alpha);
// 粗さ → alpha
float ray_alpha(float roughness);

// ---- ガラスの境目 ----

// 誘電体のフレネルの反射 (偏光の平均)。cos_i: 面と光線の角度の cos (0 以上)、eta: 入る前の屈折率 ÷ 入った後の屈折率。
// cos_t: 屈折した先の角度の cos。全反射なら 1 を返し、cos_t は 0
float fresnel_dielectric(float cos_i, float eta, float& cos_t);
// 屈折した向き (長さ 1)。d: 進む向き、n: d と向かい合う法線
Vec3 refract_ray(Vec3 d, Vec3 n, float eta, float cos_i, float cos_t);
// 屈折の強さ (質感の「屈折」。0 = まっすぐ、1 = 屈折率どおり) を掛けた屈折率
float ray_ior(float ior, float refraction);
// ガラスの中を distance (px) 進む間に染まる割合 (Beer-Lambert)。基本色を (進む長さ ÷ kAbsorptionDistance) 乗したもの (pbr.hpp の厚みと同じ)
Vec3 glass_absorption(Vec3 color, float distance);

// ---- 分散 ----

// 分散のあるガラスは、1 回ごとに 1 つの波長で描く。shift: 屈折率のずれ (分散の値に掛ける。−1.5 = 赤の端、1.5 = 紫の端)、
// weight: 赤・緑・青に掛ける重み。全部の回で平均すると weight は (1, 1, 1)、3 色の真ん中は今までの描き方 (赤 −1・緑 0・青 +1) と同じ
struct RaySpectrum {
    float shift = 0.0f;
    Vec3 weight{1.0f, 1.0f, 1.0f};
};
RaySpectrum ray_spectrum(int pass, int passes);

// ---- 環境 ----

// 光線 1 本が受け持つ立体角 (sr) に合う、鏡の環境 (横 width の正距円筒) の縮小の段。
// 環境の小さな明るい光を 1 点で拾うと粒になるので、光線の間隔だけぼかした絵を読む (GPU Gems 3 の 20 章)
float environment_level(float solid_angle, int width);

}  // namespace text3d
