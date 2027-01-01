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

// whole (glyph の形を job.origin に押し出したもの。縁取りは無い) を、まとめた後のパーツごとに分けて out の後ろに足す。
// 三角形は whole のまま。縁取りは、パーツごと (か文字ごと) に作る。
// border_shift: 足したものごとの、縁取りを奥へずらす量 (px)。頂点にはまだ掛けていない (範囲を、ずらす前の位置で決めるため)
void split_extruded(TextMeshCache::Glyph& glyph, const PieceJob& job, const ExtrudedGlyph& whole, std::vector<ExtrudedGlyph>& out,
                    std::vector<float>& border_shift);

}  // namespace text3d::detail
