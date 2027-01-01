#pragma once
// 3Dテキスト コア: 平面形状の押し出し (前面・背面のキャップ + 側面 + ベベル)
#include <cstddef>
#include <cstdint>
#include <vector>

#include "text3d/bevel.hpp"
#include "text3d/mesh.hpp"
#include "text3d/tessellate.hpp"

namespace text3d {

struct ExtrudeParams {
    // 奥行き (px)。前面は z = -depth/2 (手前)、背面は z = +depth/2 (奥)。0 以下なら側面を作らない
    float depth = 0.0f;
    // 隣り合う面の法線の角度差がこれ以下なら、境目の法線を平均して滑らかに見せる (度)。
    // 側面と、ベベルの輪郭の角の両方に使う
    float smooth_angle_deg = 30.0f;
    // ベベル。奥行き方向の長さは奥行きの中から取る (前後両方なら各 depth/2 まで、前面だけなら depth まで)
    BevelParams bevel;
    // 側面を作るか (3Dシーンで追加: 縁取りの段 (SideStepParams) は側面を帯ごとに分けて自分で作る)
    bool side_walls = true;
};

// 1 文字分の押し出し結果。各頂点の face に面の種類 (前面/ベベル/側面/背面) が入る。
// 色は付けない (白のまま)。描く直前に apply_face_colors() で付ける
inline constexpr std::uint32_t kNoGlyphMaterial = 0xffffffffu;

inline constexpr int kWholeLetter = -1;
inline constexpr int kLetterBorder = -2;

struct ExtrudedGlyph {
    TriangleList walls;  // 側面とベベル (視点によって奥行きの順が変わる面)
    TriangleList caps;   // 前面と背面 (平面)
    Vec3 center;         // 頂点の外接直方体の中心 (並べ替え用)
    // build_text_mesh() が付ける: 入力の文字列での位置 (文字アニメの単位を決めるため)
    std::size_t text_index = 0;
    // 文字分解 (M2-84): 1 文字をパーツごとに分けたときの、まとめた後の番号 (pieces.hpp の LetterPieces)。分けていなければ kWholeLetter。
    // kLetterBorder は、パーツと別に作った「文字ごとの縁取り」。分けたときは、文字の中心を letter_center に持つ
    int piece = kWholeLetter;
    Vec3 letter_center;
    // 頂点を共有する形 (S4-8。読み込んだモデルだけ): 空でなければ walls は共有する頂点の並びで、三角形はこの番号 3 つずつ
    // (caps は空)。大きなモデルで頂点の数とメモリを約 1/3 にする。三角形を順に見るときは triangle_count・append_triangles で
    std::vector<std::uint32_t> indices;
    // この塊の三角形の質感の番号 (3Dシーンの M1-2 で追加。読み込んだモデルのファイルの質感の順)。kNoGlyphMaterial なら
    // 頂点の面の種類 (FaceId) で決める。描くときは質感ごとの範囲 (to_gpu_vertices の MaterialRange) にする
    std::uint32_t material = kNoGlyphMaterial;
    // 裏からも描く (裏面カリングなし。3Dシーンの M1-9 で追加。読み込んだモデルの両面)。質感の両面とは別に、形が決めるもの
    bool double_sided = false;

    bool empty() const { return walls.empty() && caps.empty(); }
};

// 三角形の数 (頂点を共有する形も)
std::size_t triangle_count(const ExtrudedGlyph& g);
// 三角形を 3 頂点ずつの並びで out の後ろに足す (walls → caps の順。頂点を共有する形は番号の順に広げる)
void append_triangles(const ExtrudedGlyph& g, TriangleList& out);

// params.bevel の 2D 部分 (段ごとの輪郭と帯) を作る。文字ごとにキャッシュして extrude() に渡す。
// ベベルなし・幅 0 のときは空を返す
BevelShape prepare_bevel(const FlatShape& shape, const ExtrudeParams& params);

// shape を offset だけ平行移動して押し出す。bevel は prepare_bevel(shape, params) の結果。
// 法線は外向き単位ベクトル、頂点順は SDK の規約 (表面を見て時計回り) にそろえる
ExtrudedGlyph extrude(const FlatShape& shape, const BevelShape& bevel, const ExtrudeParams& params, Vec2 offset = {});

// 押し出しの z の範囲。extrude() と同じ規則で決める
struct ExtrudeZ {
    float front = 0.0f;       // 前面 (キャップ) の z
    float back = 0.0f;        // 背面 (キャップ) の z
    float side_front = 0.0f;  // 側面の手前の端 (前面側のベベルがあれば front + ベベルの深さ)
    float side_back = 0.0f;   // 側面の奥の端
    float bevel_depth = 0.0f; // 実際に使うベベルの奥行き方向の長さ (奥行きの中に収めた値)
    bool front_bevel = false;
    bool back_bevel = false;
};
// has_bevel: ベベルの 2D の形が作れたか (bevel_usable() の結果)
ExtrudeZ extrude_z_range(const ExtrudeParams& params, bool has_bevel);
// prepare_bevel() の結果を extrude() が使うか (段数が合い、空でない)
bool bevel_usable(const BevelShape& bevel, const ExtrudeParams& params);

// 押し出しの頂点の uv は、形全体の大きさが決まるまで途中の値を入れておく (3Dシーンの M1-4。文字ごとの作り置きは
// 並べる位置を知らないため)。text_mesh.hpp の finish_extrude_uvs() が最後の値に直す:
//   前面・背面・ベベル: 平面に開いたときの、頂点の xy からのずれ (px)。前面・背面は 0、ベベルは斜面の長さの分だけ外へ
//   側面 (extrude_side_vertex): x = 輪郭に沿った長さ (外から見て右へ増える)、y = 輪郭の全長 (px)
inline bool extrude_side_vertex(const MeshVertex& v) {
    // 縁取りの段の上下の面 (append_cap で作り、面の種類だけ側面にしたもの) は z を向くので平面の方
    return v.face.group == FaceGroup::Side && v.normal.z > -0.5f && v.normal.z < 0.5f;
}

// 平面のキャップを足す。front = true なら z の位置で -z を向く面、false なら +z を向く面。
// 面の種類は Front / Back、色は白のまま
void append_cap(TriangleList& out, const FlatShape& shape, float z, bool front, Vec2 offset = {});

// 輪郭に沿った側面 (z = zf〜zb) を足す。法線は輪郭の外向き (塗りつぶし領域の反対側)。
// 逆向きの輪郭を渡すと、内側を向いた壁 (溝の壁) になる。面の種類は Side
void append_side_walls(TriangleList& out, const Contour& contour, float smooth_angle_deg, float zf, float zb,
                       Vec2 offset = {});

// prepare_bevel() も中で行う版
ExtrudedGlyph extrude(const FlatShape& shape, const ExtrudeParams& params, Vec2 offset = {});

}  // namespace text3d
