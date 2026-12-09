#pragma once
// 3Dテキスト コア (内部): Clipper2 に渡す輪郭の x と y を入れ替える
//
// Clipper2 は上から下へ走査し、各走査線で横切る辺をすべて並べ直す。横に長い文字列では 1 本の走査線が
// 全文字の辺を横切るので重い。横長なら x と y を入れ替えて (縦長にして) 渡し、結果を戻す。
// 入れ替えは整数の座標をそのまま写すだけなので、形は同じ (丸めの差 0.002px 未満)。
// 入れ替えると向き (時計回り/反時計回り) が逆になるので、戻すときに点の並びを逆にして向きをそろえる。
// clipper2/clipper.h を include したあとで include すること
#include <algorithm>
#include <limits>
#include <utility>

namespace text3d::detail {

// 外接矩形が横長か
inline bool clipper_wide(const Clipper2Lib::PathsD& paths) {
    double x0 = std::numeric_limits<double>::max(), y0 = x0;
    double x1 = std::numeric_limits<double>::lowest(), y1 = x1;
    for (const auto& p : paths) {
        for (const auto& q : p) {
            x0 = std::min(x0, q.x);
            x1 = std::max(x1, q.x);
            y0 = std::min(y0, q.y);
            y1 = std::max(y1, q.y);
        }
    }
    return x1 - x0 > y1 - y0;
}

// x と y を入れ替える。reverse なら各輪郭の点の並びも逆にする (戻すとき。向きを元にそろえる)
inline void clipper_transpose(Clipper2Lib::PathsD& paths, bool reverse) {
    for (auto& p : paths) {
        for (auto& q : p) std::swap(q.x, q.y);
        if (reverse) std::reverse(p.begin(), p.end());
    }
}

}  // namespace text3d::detail
