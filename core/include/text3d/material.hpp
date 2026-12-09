#pragma once
// 3Dテキスト コア: 面の種類ごとの色
//
// 形 (メッシュ) と色を分けておき、描く直前に色を付ける。色を変えたり動かしたりしても
// メッシュを作り直さずに済む。B方式では FaceId からマテリアルを引く形に置き換える。
#include "text3d/mesh.hpp"

namespace text3d {

struct FaceColors {
    ColorRGBA front;
    ColorRGBA bevel;  // 前面側・背面側のベベル共通
    ColorRGBA side;
    ColorRGBA back;
};

ColorRGBA face_color(const FaceColors& colors, FaceId face);

// 各頂点の色を face に応じて上書きする
void apply_face_colors(TriangleList& tris, const FaceColors& colors);

}  // namespace text3d
