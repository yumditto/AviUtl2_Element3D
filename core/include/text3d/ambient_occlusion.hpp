#pragma once
// 3Dテキスト コア: すき間の陰り (スクリーンスペース アンビエントオクルージョン, SSAO)
//
// 描いた後の深度 (クリップの z/w、何もない所は 1) から、画素ごとに「まわりの面にどれだけ囲まれているか」を測り、
// 縁取りの段差・奥ずらしの角・ベベルの谷を暗くする。
//   1. 深度 → 視点座標の位置 (x右・y下・z奥、カメラが原点)。法線は隣の画素との差 (段差の少ない側) から作る
//   2. 法線側の半球に ao_kernel の 16 点を置き (4×4 画素の繰り返しの乱数で回す)、画面に投影して深度と比べる。
//      その点より手前に面があれば遮られている (範囲外の遠い面は数えない)
//   3. 4×4 のぼかし (深度が近い画素だけ) で乱数の模様を消す
//   4. 画像の色 (HDR、乗算済みα) に 1 - 強さ × (1 - AO) を掛ける。αは変えない
// B方式のシェーダ (shaders/ao.hlsl) はここの式を写したもの。乱数は整数ハッシュで CPU と同じ。
#include <cstdint>
#include <vector>

#include "text3d/math.hpp"

namespace text3d {

struct AoParams {
    float strength = 0.0f;  // 0〜1。0 ならなし
    float radius = 24.0f;   // 調べる範囲 (文字の座標の px)
};

// 投影のパラメータ (core の perspective_px と同じ)
struct AoCamera {
    int width = 0;
    int height = 0;
    float focal_px = 1024.0f;
    float near_z = 1.0f;
    float far_z = 100000.0f;
};

inline constexpr int kAoSamples = 16;

// 深度 (z/w) → 視点からの奥行き
float ao_view_z(float depth, const AoCamera& cam);
// 画素の中心 (px, py) と奥行きから視点座標の位置
Vec3 ao_view_position(float px, float py, float view_z, const AoCamera& cam);
// 半球の i 番目の点 (接空間、z = 法線の向き、長さ 0.1〜1)
Vec3 ao_kernel(int i);
// 4×4 の繰り返しの乱数の向き (接空間で回すための、長さ 1 の xy)
Vec3 ao_noise(int x, int y);
// 段差を遮りと見なさないための余裕 (視点座標の px)
float ao_bias(const AoParams& p);

// 1 と 2: 遮られていない割合 (0〜1、1 = 遮りなし)。depth は width × height (行優先)
std::vector<float> compute_ao_raw(const std::vector<float>& depth, const AoCamera& cam, const AoParams& p);
// 3: 4×4 のぼかし (オフセット -2〜+1。奥行きの差が範囲の半分より大きい画素は混ぜない)
std::vector<float> blur_ao(const std::vector<float>& ao, const std::vector<float>& depth, const AoCamera& cam, const AoParams& p);
// 4: 色に掛ける倍率
inline float ao_factor(float ao, const AoParams& p) { return 1.0f - std::min(std::max(p.strength, 0.0f), 1.0f) * (1.0f - ao); }

}  // namespace text3d
