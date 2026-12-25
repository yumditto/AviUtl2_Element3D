#pragma once
// 3Dテキスト コア: 1 つの形を何度も描くときの、写しごとの行列 (インスタンス描画。散布 M2-49)
//
// 行列は、変形した後の形の座標で掛ける (ワールド行列の前)。並びはシェーダの StructuredBuffer (copies.hlsl の CopyMatrix) と同じ。
#include <cstdint>
#include <vector>

#include "text3d/camera.hpp"
#include "text3d/math.hpp"
#include "text3d/mesh.hpp"

namespace text3d {

// 写し 1 つの行列 (上の 3 行。v' = m * v)
struct CopyMatrix {
    float m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
};
static_assert(sizeof(CopyMatrix) == 48);
Mat4 to_mat4(const CopyMatrix& c);
CopyMatrix to_copy(const Mat4& m);
inline Vec3 copy_point(const CopyMatrix& c, const Vec3& p) {
    return {c.m[0][0] * p.x + c.m[0][1] * p.y + c.m[0][2] * p.z + c.m[0][3], c.m[1][0] * p.x + c.m[1][1] * p.y + c.m[1][2] * p.z + c.m[1][3],
            c.m[2][0] * p.x + c.m[2][1] * p.y + c.m[2][2] * p.z + c.m[2][3]};
}
// 面に垂直なまま移した法線 (余因子行列。長さは 1 でない。copies.hlsl の copy_normal と同じ)
Vec3 copy_normal(const CopyMatrix& c, const Vec3& n);

// 写しの並び。serial: 中身が同じなら同じ番号 (GPU のバッファ・影の使い回しの鍵)
struct CopyList {
    std::vector<CopyMatrix> items;
    std::uint64_t serial = 0;
};

// box (形の座標) の写し全部を囲む外接直方体。写しが無ければ box の真ん中の点
Bounds copies_bounds(const CopyList& copies, const Bounds& box);

// 描く順 (視点からの奥行き = box の真ん中のクリップ座標の w)
enum class CopyOrder {
    All,          // 並びのまま、画面の外の写しも省かない (描く番号 = 写しの番号でないと困るとき)
    Listed,       // 並びのまま
    FrontToBack,  // だいたい手前から (後ろに隠れる画素を塗らずに済む)。奥行きの差がごく小さいものどうしは並びのまま
    BackToFront,  // 奥から (透ける物を重ねるため)
};
// 描く写しの番号 (M2-52)。box (変形した後の形の座標) の写しのうち、画面に少しも掛からないものを省く。
// clip: 写しを掛けた後の座標 → クリップ。画面 = クリップ座標で |x| <= (1 + margin.x) w、|y| <= (1 + margin.y) w。
// 手前と奥の端では省かない (奥行きの範囲の決め方は、描く所ごとに違うため)
std::vector<std::uint32_t> copies_to_draw(const CopyList& copies, const Bounds& box, const Mat4& clip, CopyOrder order, const Vec2& margin = {});

}  // namespace text3d
