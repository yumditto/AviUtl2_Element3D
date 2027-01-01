#pragma once
// 3Dテキスト コア: 押し出した 1 文字を、パーツごとの ExtrudedGlyph に分ける (M2-84、文字分解)。build_text_mesh だけが使う
#include <vector>

#include "text3d/text_mesh.hpp"

namespace text3d::detail {

struct PieceJob {
    const LetterPieces& letter;
    const TextMeshParams& params;
    ExtrudeZ z;          // 文字の奥行きの範囲
    Vec2 origin;         // 並べた場所 (字形の原点)
    bool odd = false;    // 奇数番目の文字 (縁取りの奥行きを、隣の文字とずらす)
};

// 縁取りの奥行きをずらす量 (px、奥が正)。front・back: 前面・背面 (重なるパーツの縁どうしが、同じ奥行きにならないように)、
// side: 側面とベベルの裾 (分けないときと同じ量。見えている角の位置を変えない)
struct BorderShift {
    float front = 0.0f;
    float back = 0.0f;
    float side = 0.0f;
};

// whole (glyph の形を job.origin に押し出したもの。縁取りは無い) を、まとめた後のパーツごとに分けて out の後ろに足す。
// 三角形は whole のまま。縁取りは、パーツごと (か文字ごと) に作る。
// border_shift: 足したものごとの、縁取りを奥へずらす量 (px)。頂点にはまだ掛けていない (範囲を、ずらす前の位置で決めるため)
void split_extruded(TextMeshCache::Glyph& glyph, const PieceJob& job, const ExtrudedGlyph& whole, std::vector<ExtrudedGlyph>& out,
                    std::vector<BorderShift>& border_shift);
// 縁取りの頂点に掛ける
void shift_borders(ExtrudedGlyph& g, BorderShift shift);

}  // namespace text3d::detail
