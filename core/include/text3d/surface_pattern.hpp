#pragma once
// 3Dテキスト コア: 面や縁取りごとの傷・模様 (表面の模様)
//
// 模様は文字の座標 (回転前) で作る。前面・背面・ベベルは xy 平面に、側面は法線に近い縦の平面 (zy か xz) に投影し、
// 角度だけ回して「大きさ」で割った模様の座標 (u, v) で式を計算する。
//   凹凸の模様 (ヘアライン・傷・梨地): 高さ h の傾きで法線を傾け、凹んだ所を少し粗くする (色は変えない)
//   柄の模様 (縞・市松・水玉・六角): 覆う割合 m で、材質の色を「色」に近づける
// 当てる所は mesh_material_slot() の番号ごとのビット (シャインと同じ)。模様は kMaxSurfacePatterns 個まで重ねられる。
// B方式のシェーダ (scene.hlsl の apply_patterns) はここの式を写したもの。乱数は整数のハッシュで、CPU と GPU で同じ値になる。
#include <array>
#include <cstdint>

#include "text3d/math.hpp"
#include "text3d/pbr.hpp"

namespace text3d {

enum class PatternType : std::uint8_t {
    None = 0,
    Hairline = 1,  // ヘアライン (金属を一方向に磨いた細い筋)
    Scratch = 2,   // 傷 (ばらばらの向きの細い溝)
    Satin = 3,     // 梨地 (細かいでこぼこ)
    Stripe = 4,    // 縞
    Checker = 5,   // 市松
    Dot = 6,       // 水玉
    Hex = 7,       // 六角 (亀甲の線)
    Count,
};
inline constexpr int kPatternTypeCount = static_cast<int>(PatternType::Count);
inline constexpr int kMaxSurfacePatterns = 4;  // 3Dシーンで 2 → 4 (12/10 ゆむさん: 縁取りと同じく数で増やす)

// 凹凸の模様か (法線を傾ける)。それ以外は柄 (色を変える)
bool pattern_is_relief(PatternType type);

struct SurfacePattern {
    PatternType type = PatternType::None;
    std::uint32_t slot_mask = 0x1;  // 当てる面 (mesh_material_slot のビット)
    float strength = 0.5f;          // 0〜1 (凹凸は傾きの強さ、柄は色を変える割合)
    float scale = 8.0f;             // 模様の大きさ (文字の座標の px。筋の間隔・傷の間隔・柄の 1 周期)
    float angle_deg = 0.0f;         // 模様の向き
    Vec3 color{0.0f, 0.0f, 0.0f};   // 柄の色 (リニア)
};
using SurfacePatterns = std::array<SurfacePattern, kMaxSurfacePatterns>;

// 当てる所の選び方
enum class PatternTarget : std::uint8_t {
    TextFront = 0,
    TextBevel = 1,
    TextSide = 2,
    TextAll = 3,
    Border1 = 4,  // Border1〜Border4 = 縁取り 1〜4 のすべての面
    Border2 = 5,
    Border3 = 6,
    Border4 = 7,
    BordersAll = 8,
    Everything = 9,
    Count,
};
std::uint32_t pattern_slot_mask(PatternTarget target);

// 整数の格子点の乱数 0〜1 (seed ごとに別の値)。GPU の pattern_hash と同じ
float pattern_hash(int x, int y, std::uint32_t seed);
// なめらかな値ノイズ 0〜1
float value_noise(float x, float y, std::uint32_t seed);

// 模様の座標 (u, v) での 高さ (凹凸、0〜1) または 覆う割合 (柄、0〜1)
float pattern_value(PatternType type, float u, float v);

// 文字の座標 p・法線 n (回転前、単位) の点に、slot の面に当たる模様をかける。
// 材質 m の色・粗さと、法線 n (回転前、単位) を書き換える
void apply_surface_patterns(const SurfacePatterns& patterns, int slot, Vec3 p, Vec3& n, PbrMaterial& m);

}  // namespace text3d
