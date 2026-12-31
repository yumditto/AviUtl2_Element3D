// 文字の質感の効果 1 組 (M2-79。docs/m3-text.md)
//
// 文字のオブジェクト 1 つに当てる効果 (シャイン・模様・グラデーション・虹色・発光・側面の溝・文字ごとの質感) の全部。
// 描画 (plugin/render) は、描く物 (DrawItem) ごとにこれを受け取る。基本図形やモデルは持たない。
// 位置で決まる値 (帯の中心・グラデーションの範囲・側面の奥行き) は、その文字の形 (TextMesh) から決めて入れる。
#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "text3d/gradient.hpp"
#include "text3d/iridescence.hpp"
#include "text3d/letter_material.hpp"
#include "text3d/math.hpp"
#include "text3d/outline.hpp"
#include "text3d/shine.hpp"
#include "text3d/side_groove.hpp"
#include "text3d/surface_pattern.hpp"
#include "text3d/text_glow.hpp"

namespace text3d {

struct TextEffectParams {
    ShineParams shine;          // シャイン。strength 0 ならなし
    float shine_center = 0.0f;  // 帯の中心 (shine_center(bounds, shine) で求めた値)
    SurfacePatterns patterns{};  // 傷や模様。type None ならなし
    ColorGradient gradient;      // 多色グラデーション。enabled false ならなし
    Vec2 gradient_lo, gradient_hi;  // 「文字列全体」の範囲 (TextMesh::letters_bounds の xy)
    // 縁取りごとのグラデーション ([i] = 縁取り i + 1)。縁取りの面では文字のグラデーションより優先する (GradientSet)。
    // 範囲はその縁取りの外接矩形 (TextMesh::layer_bounds[i + 1] の xy)
    std::array<ColorGradient, kEffectBorderLayers> border_gradients{};
    std::array<Vec2, kEffectBorderLayers> border_gradient_lo{}, border_gradient_hi{};
    // 縁取りの発光の強さ ([i] = 縁取り i + 1)。縁取りのグラデーションを当てた面はグラデーションの色で光る (GradientSet::border_glow)
    std::array<float, kEffectBorderLayers> border_glow{};
    IridescenceParams iridescence;  // 虹色の映り込み。strength 0 ならなし
    TextGlowParams text_glow;       // 文字本体の発光。strength 0 ならなし。点滅 (text_glow_pulse) は掛けてから渡す
    // 側面の溝。[縁の番号 (0 = 文字, 1〜4 = 縁取り。5 本目からは 4 と同じ)]。count 0 ならなし。
    // 底まで切った溝 (cut) の底は groove_inlays の質感。side_z は TextMesh::side_z (縁ごとの側面の奥行きの範囲)
    std::array<SideGrooveParams, kEffectBorderLayers + 1> side_grooves{};
    std::array<SideGrooveInlay, kEffectBorderLayers + 1> groove_inlays{};
    std::array<Vec2, kEffectBorderLayers + 1> side_z{};
    // 文字ごとの質感。letter_ids = letter_material_ids(文字列, letter_materials)。空なら変えない
    LetterMaterials letter_materials{};
    std::vector<std::uint8_t> letter_ids;
};

}  // namespace text3d
