#pragma once
// 3Dシーン core: 重なった輪郭を、曲線のまま 1 つに合わせる (M2-83)
//
// フォントの字形は「重なった所も塗る」(NonZero) が、パスは「重なった所は穴」(偶奇)。画どうしが重なるフォントや、
// 字間を詰めて重なった文字を、そのままパスにすると穴があく。そこで、重なりがあるときだけ、折れ線で合わせた輪郭の並びから、
// 元のベジェ曲線の部分をつなぎ直す。点とハンドルは元のまま残り、増えるのは輪郭が交わった所の点だけ。
#include "scene3d/profile.hpp"

namespace scene3d {

// path を NonZero で塗った形を、偶奇で塗っても同じになる輪郭にする。重なりが無ければ、そのまま返す
// (閉じた輪郭だけ。開いた輪郭も閉じているとみなす)
ProfilePath merge_path_overlaps(const ProfilePath& path);

}  // namespace scene3d
