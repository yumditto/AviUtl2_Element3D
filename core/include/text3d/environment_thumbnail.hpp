#pragma once
// 3Dシーン M1-5b: 環境の画像 (HDRI) を選ぶ格子の小さな絵
//
// HDRI は明るさの幅が広く、そのまま 8 ビットにすると真っ白か真っ黒になる。画像ごとに平均の明るさ (対数) を灰色に合わせ、
// 明るい所をなだらかに抑えてから sRGB にする (絵を見分けるためのもので、描画の明るさとは関係ない)
#include "text3d/environment.hpp"
#include "text3d/image_mips.hpp"

namespace text3d {

// 横 width・縦 width / 2 の絵。空の画像なら空。adjust の コントラスト・彩度・色 を掛ける (保存したプリセットの絵。M2-32)
Rgba8Image environment_thumbnail(const EnvImage& image, int width, const EnvAdjust& adjust = {});

}  // namespace text3d
