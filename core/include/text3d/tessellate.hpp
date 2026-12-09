#pragma once
// 3Dテキスト コア: アウトラインの整理と面 (キャップ) の三角形分割
#include <cstdint>
#include <vector>

#include "text3d/outline.hpp"

namespace text3d {

// 押し出しの元になる平面形状
struct FlatShape {
    // 重なり・自己交差を解消した境界輪郭。
    // 向きの規約: 塗りつぶし領域が常に進行方向の「右」(y 下向き画面で見て) にある。
    // つまり外側の輪郭は signed_area() > 0 (画面上で時計回り)、穴の輪郭は < 0。
    std::vector<Contour> boundaries;

    // 面の三角形 (cap_indices は 3 個ずつで 1 枚、cap_vertices への添字)。
    // 各三角形は y 下向きの画面で時計回り (= SDK の規約で手前 (-z) から見て表)
    std::vector<Vec2> cap_vertices;
    std::vector<std::uint32_t> cap_indices;

    bool empty() const { return cap_indices.empty(); }
};

// アウトラインを塗りつぶし規則に従って整理し、境界輪郭と三角形に分割する。
// 入力が空・すべて面積ゼロ・分割に失敗した場合は空の FlatShape を返す (例外は投げない)
FlatShape tessellate(const Outline& outline);

}  // namespace text3d
