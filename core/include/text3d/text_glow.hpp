#pragma once
// 3Dテキスト コア: 文字本体の発光
//
// 当てた面の材質の emission (発光) に、指定の色か、その面の色 (グラデーション・模様を入れた後の base_color) を
// 強さ倍して足す。強さが 1 を超えるとブルームでにじみ、グリントの星も出る。
// 点滅は CPU で強さに掛けてから渡す (text_glow_pulse)。B方式のシェーダ (scene.hlsl の apply_text_glow) は
// apply_text_glow の式を写したもの。
#include <cstdint>

#include "text3d/math.hpp"
#include "text3d/pbr.hpp"

namespace text3d {

enum class TextGlowColor {
    Fixed = 0,    // 指定の色で光る
    Surface = 1,  // 面の色 (質感・グラデーション・模様の色) で光る
};

struct TextGlowParams {
    float strength = 0.0f;                 // 発光の強さ (1 = 色そのままの明るさ)。0 ならなし
    Vec3 color{1.0f, 0.62f, 0.18f};        // 指定の色 (リニア)
    TextGlowColor mode = TextGlowColor::Fixed;
    std::uint32_t slot_mask = 0x3;         // 当てる面 (mesh_material_slot のビット)。既定は文字の前面とベベル
    float pulse_speed = 0.0f;              // 点滅の速さ (回/秒)。0 なら点滅しない
    float pulse_depth = 0.6f;              // 点滅の深さ (0〜1)。1 で一番暗いとき消える
};

// time 秒のときの点滅の倍率 (1 - 深さ 〜 1)。time = 0 で一番明るい
float text_glow_pulse(const TextGlowParams& p, double time);

// slot の面の材質 m に発光を足す (m.base_color はグラデーション・模様を入れた後の色)
void apply_text_glow(const TextGlowParams& p, int slot, PbrMaterial& m);

}  // namespace text3d
