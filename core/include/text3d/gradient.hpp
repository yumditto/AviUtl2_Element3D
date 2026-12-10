#pragma once
// 3Dテキスト コア: 文字の多色グラデーション (前面・ベベル、選べば側面・縁取りにも)
//
// 縁取りには文字とは別に、縁取りごとのグラデーションも付けられる (GradientSet)。
//
// 文字の座標 (文字アニメで動かす前の位置 MeshVertex::rest) の xy を、角度の向きへ投影した位置で色を決める。
// 範囲は「文字列全体」(文字だけの外接矩形) か「文字ごと」(その文字の外接矩形 MeshVertex::glyph_min/max)。
// 色は材質の色に掛ける (白で元のまま) か、材質の色を置き換える。
// 側面も同じ xy の位置で色を決めるので、前面のグラデーションがそのまま奥へ押し出されたように見える。
// B方式のシェーダ (scene.hlsl の gradient_color) はここの式を写したもの。
#include <array>
#include <cstdint>

#include "text3d/math.hpp"
#include "text3d/mesh.hpp"
#include "text3d/outline.hpp"
#include "text3d/pbr.hpp"

namespace text3d {

inline constexpr int kMaxGradientStops = 8;

enum class GradientBlend : std::uint8_t {
    Multiply = 0,  // 材質の色に掛ける
    Replace = 1,   // 材質の色を置き換える (金属らしさ・粗さは材質のまま)
};

enum class GradientRange : std::uint8_t {
    Whole = 0,     // 文字列全体で 1 つのグラデーション
    PerGlyph = 1,  // 文字ごとに同じグラデーション
};

// 当てる所
enum class GradientTarget : std::uint8_t {
    TextFrontBevel = 0,      // 文字の前面とベベル (既定)
    TextWithSide = 1,        // 文字の前面・ベベル・側面
    TextSide = 2,            // 文字の側面だけ
    AllWithSide = 3,         // 文字と縁取りの前面・ベベル・側面
    Count,
};
// 当てる面のビット (mesh_material_slot = 縁の番号 × 4 + 面、面 0 前面 / 1 ベベル / 2 側面 / 3 背面)
std::uint32_t gradient_slot_mask(GradientTarget target);

struct GradientStop {
    Vec3 color{1.0f, 1.0f, 1.0f};  // リニア
    float position = 0.0f;         // 0〜1
};

struct ColorGradient {
    bool enabled = false;
    std::array<GradientStop, kMaxGradientStops> stops{};
    int count = 0;           // 使う色の数 (位置の小さい順に並べておく。sort_gradient_stops)
    float angle_deg = 0.0f;  // 0 = 上 → 下、90 = 左 → 右 (y 下向きの画面)
    GradientBlend blend = GradientBlend::Multiply;
    GradientRange range = GradientRange::Whole;
    std::uint32_t slot_mask = 0x3;  // 当てる面 (mesh_material_slot のビット)。既定は文字の前面とベベル
};

// 色を位置の小さい順に並べ、数を 0〜kMaxGradientStops に丸め、位置を 0〜1 に丸める
void sort_gradient_stops(ColorGradient& g);

// 角度 → 向き (y 下向き)。0 度 = (0, 1)、90 度 = (1, 0)
Vec2 gradient_direction(float angle_deg);

// 矩形 [lo, hi] の 4 隅を向き dir へ投影した最小・最大
void gradient_extent(Vec2 lo, Vec2 hi, Vec2 dir, float& min_out, float& max_out);

// 点 p のグラデーションの位置 (0〜1)
float gradient_param(Vec2 p, Vec2 dir, float min_proj, float max_proj);

// 位置 t (0〜1) の色。色がなければ白、1 つならその色、両端の外は端の色
Vec3 sample_gradient(const ColorGradient& g, float t);

// slot の面の、文字の座標 rest の点にグラデーションをかける (box = 範囲の外接矩形の xy)
void apply_gradient(const ColorGradient& g, int slot, Vec3 rest, Vec2 box_lo, Vec2 box_hi, PbrMaterial& m);

// ---- 縁取りごとのグラデーション ----
// 縁取りの面に、その縁取り自身のグラデーションがあれば、文字のグラデーション (「文字と縁取りの…」で縁取りにも
// 当てている場合) より優先する。縁取りのグラデーションの範囲は、いつもその縁取りの外接矩形
// (TextMesh::layer_bounds の xy) で、range は見ない (縁取りは全文字でつながった 1 つの形のため)
struct GradientSet {
    ColorGradient text;                                   // 文字のグラデーション
    std::array<ColorGradient, kEffectBorderLayers> borders;  // borders[i] = 縁取り i + 1
    // 縁取りの発光の強さ (3Dシーンで追加 12/10)。縁取りのグラデーションを当てた面が光るなら、グラデーションの色で光らせる:
    // 置き換えなら グラデーションの色 × 強さ、掛けるなら 元の発光 × グラデーションの色
    std::array<float, kEffectBorderLayers> border_glow{};
};

// 縁取り layer (1〜kEffectBorderLayers) の当てる所のビット。target は 前面とベベル / 前面・ベベル・側面 / 側面
// (TextFrontBevel / TextWithSide / TextSide。AllWithSide は TextWithSide と同じ)。layer が範囲外なら 0
std::uint32_t border_gradient_slot_mask(int layer, GradientTarget target);

// 文字のグラデーションを実際に当てる面 = text.slot_mask から、自分のグラデーションを当てる縁取りの面を除いたもの
std::uint32_t text_gradient_mask(const GradientSet& s);

// slot の面の rest の点に、当てるグラデーションをかける。
// text_lo/hi = 文字のグラデーションの範囲 (全体なら letters_bounds、文字ごとならその文字の矩形)、
// border_lo/hi = slot の縁取りの外接矩形 (縁取りのグラデーションの範囲。文字の面では使わない)
void apply_gradients(const GradientSet& s, int slot, Vec3 rest, Vec2 text_lo, Vec2 text_hi, Vec2 border_lo,
                     Vec2 border_hi, PbrMaterial& m);

}  // namespace text3d
