#pragma once
// 位置だけで決まる立体のノイズ (M2-28。変形の「ノイズ」が使う)
//
// vector_noise は、格子の角ごとに決めた向き (勾配) から作る滑らかな値を、X・Y・Z の 3 つ (互いに関係のない模様) 返す。
// 位置の関数なので、同じ位置の頂点は面が違っても同じだけ動き、角でもすき間ができない。
// シェーダ (plugin/render/shaders/deform.hlsl) の deform_noise は、ここを写したもの。式を変えるときは両方をそろえる
#include "text3d/math.hpp"

namespace text3d {

enum class NoiseKind {
    Smooth,  // なめらか: 丸い盛り上がりとへこみ
    Ridged,  // とがり: 尾根のようにとがった山
};
inline constexpr int kMaxNoiseDetail = 4;  // 細かさの上限 (1 段ごとに、半分の大きさ・半分の強さの模様を足す)

struct NoiseField {
    NoiseKind kind = NoiseKind::Smooth;
    float frequency = 0.01f;  // 1 / 模様の大きさ (px)
    Vec3 offset;              // 模様をずらす量 (大きさを 1 とする)
    int detail = 2;           // 1〜kMaxNoiseDetail
    float phase = 0.0f;       // 変化 (rad)。2π でちょうど元の模様に戻る
};

// 位置 p のノイズ。1 段だけならおよそ -1〜1 (細かさの段を足すとその分広がる)
Vec3 vector_noise(const NoiseField& f, Vec3 p);
// 1 つの成分の大きさの上限 (外接直方体を広げる量に使う。まれな値は含まない)
float noise_limit(const NoiseField& f);

}  // namespace text3d
