#pragma once
// 3Dテキスト コア: 描画APIに依存しない頂点・四角形リスト
#include <cstdint>
#include <vector>

#include "text3d/math.hpp"
#include "text3d/outline.hpp"

namespace text3d {

// 乗算済みαの色 (0.0〜1.0)。SDK の VERTEX_COLOR と同じ意味
struct ColorRGBA {
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;
};

// 面の種類。色・マテリアルを面ごとに変えるために、頂点ごとに持たせる
enum class FaceGroup : std::uint8_t {
    Front = 0,       // 前面 (-z を向くキャップ)
    FrontBevel = 1,  // 前面側のベベル
    Side = 2,        // 側面
    BackBevel = 3,   // 背面側のベベル
    Back = 4,        // 背面 (+z を向くキャップ)
};

// 縁取りの本数の上限 (FaceId::layer は 0〜kMaxBorderLayers)。12/09 ゆむさんの要望で 4 → 8
inline constexpr int kMaxBorderLayers = 8;

// 面を選ぶビット (シャイン・模様・グラデーション・側面の溝などの「当てる所」) と、縁取りごとの効果
// (縁取りごとのグラデーション・溝の奥行きの範囲) は 4 本目まで。ビットを 32 に収めるため、
// 5 本目以降の縁取りは 4 本目のビットと効果を使う (材質は 8 本それぞれに持つ)
inline constexpr int kEffectBorderLayers = 4;
constexpr int effect_layer(int layer) { return layer < kEffectBorderLayers ? layer : kEffectBorderLayers; }
// 材質の番号 (mesh_material_slot = layer * 4 + 面) → 面を選ぶビットの番号
constexpr int effect_slot(int slot) { return effect_layer(slot / 4) * 4 + slot % 4; }
inline constexpr int kEffectSlots = (kEffectBorderLayers + 1) * 4;
static_assert(kEffectSlots <= 32, "面を選ぶビットは 32 ビットに収める");

struct FaceId {
    FaceGroup group = FaceGroup::Front;
    // ベベルの段番号 (0 = 側面に接する外周側)。ベベル以外は 0
    std::uint8_t segment = 0;
    // 0 = 文字そのもの、1 以上 = 外側の縁取りの番号 (内側から 1, 2, ...)
    std::uint8_t layer = 0;
};

struct MeshVertex {
    Vec3 pos;
    Vec3 normal;
    ColorRGBA color;
    FaceId face;
    // 文字アニメで動かす前の位置 (build_text_mesh() が付ける)。模様・グラデーションを文字に貼り付けておくのに使う
    Vec3 rest{};
    // この頂点の文字の外接矩形 (rest の xy。縁取りは文字全体の矩形)。グラデーションの「文字ごと」に使う
    float glyph_lo_x = 0.0f, glyph_lo_y = 0.0f, glyph_hi_x = 0.0f, glyph_hi_y = 0.0f;
    // この頂点の文字の、入力の文字列での位置 (ExtrudedGlyph::text_index)。全文字でつながった縁取りは kNoLetter。
    // 文字ごとの質感 (letter_material.hpp) に使う
    std::uint32_t letter = 0xffffffffu;
    // 画像 (テクスチャ) の座標 (3Dシーンの M1-4)。u 右・v 下、0〜1 が画像 1 枚。どの面も外から見て左右が裏返らない向き
    // (板・背面・開いた面の裏側は、表から透かして見た向き)。押し出しの部品 (append_side_walls・extrude) が作る途中の値は
    // text_mesh.hpp の finish_extrude_uvs() が最後の値に直す
    Vec2 uv{};
};
inline constexpr std::uint32_t kNoLetter = 0xffffffffu;

// 四角形リスト: 4頂点ずつで1枚 (SDK の QUAD_* 頂点リストと同じ並び)
//
// 頂点順の規約: SDK サンプル MediaObject.cpp の球体と同じく、
// 「表面を見たとき画面上で時計回り」(x右/y下 の画面で 右→下 の順) を表とする。
// x右/y下/z奥 の座標では winding_normal() が外向き法線の「逆向き」になる。
using QuadList = std::vector<MeshVertex>;

// 三角形リスト: 3頂点ずつで1枚 (SDK の TRIANGLE_* 頂点リストと同じ並び)。頂点順の規約は QuadList と同じ。
// QuadList と同じ型なので rotate() などの頂点単位の関数はそのまま使える
using TriangleList = std::vector<MeshVertex>;

// 四角形 (q[0..3]) の頂点順から決まる向き。対角線の外積なので極などの縮退辺にも強い
Vec3 winding_normal(const MeshVertex* quad);
// 三角形 (t[0..2]) の頂点順から決まる向き。規約どおりなら外向き法線の逆向きになる
Vec3 triangle_winding_normal(const MeshVertex* tri);

void rotate(QuadList& quads, const Mat3& rot);
void translate(QuadList& quads, Vec3 offset);
void append(QuadList& dst, const QuadList& src);

struct Bounds {
    Vec3 min;
    Vec3 max;
};
// 空のリストでは min = max = 0
Bounds compute_bounds(const QuadList& quads);

// XY 平面上で視点 (-z) を向いた w×h の四角形を orientation で回転し center に置く
QuadList make_quad(Vec3 center, float w, float h, const Mat3& orientation, ColorRGBA color);

// 原点中心の UV 球。SDK サンプルの球体と同じ頂点順 (segments は 3 以上に丸める)
QuadList make_uv_sphere(float radius, int segments, ColorRGBA color);

}  // namespace text3d
