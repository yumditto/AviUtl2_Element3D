#pragma once
// 3Dテキスト コア: 虹色の映り込み (薄膜干渉) を面や縁取りに当てる
//
// 当てた面の材質に iridescence (強さ) と film_thickness (膜の厚さ) を入れる。色は shade_surface() が
// 見る角度と厚さから決める (pbr.hpp の thin_film_reflectance)。厚さを文字の座標 (動かす前の位置) の
// なめらかなノイズでむらにすると、平らな前面にも虹色の帯が流れる。
// B方式のシェーダ (scene.hlsl の apply_iridescence) はここの式を写したもの。
#include <cstdint>

#include "text3d/math.hpp"
#include "text3d/pbr.hpp"

namespace text3d {

struct IridescenceParams {
    float strength = 0.0f;      // 0〜1。0 ならなし
    float thickness = 400.0f;   // 膜の厚さ (nm)。250〜1000 くらいで色が変わる
    float variation = 0.5f;     // 厚さのむら (0〜1、厚さに対する割合)
    float scale = 60.0f;        // むらの大きさ (文字の座標の px)
    std::uint32_t slot_mask = 0x3;  // 当てる面 (mesh_material_slot のビット)。既定は文字の前面とベベル
};

// むらのノイズ (-1〜1)
float iridescence_noise(Vec3 rest, float scale);

// slot の面の、文字の座標 rest の点の材質に虹色の映り込みを入れる
void apply_iridescence(const IridescenceParams& p, int slot, Vec3 rest, PbrMaterial& m);

}  // namespace text3d
