#pragma once
// 大きな HDR の画像を 1/k (k は 2 のべき) に縮めながら読む部品 (parse_radiance_hdr と parse_exr が使う)。
// 結果は、全部読んでから downsample を繰り返したものと同じ (端の余りは捨てる)
#include <algorithm>
#include <cstddef>

#include "text3d/math.hpp"

namespace text3d {

// 横が shrink_width を下回らない一番大きな k (0 以下なら縮めない)
inline int shrink_factor(int width, int height, int shrink_width) {
    int k = 1;
    if (shrink_width <= 0) return k;
    while (width / (k * 2) >= shrink_width && height / (k * 2) >= 1) k *= 2;
    return k;
}

// 元の 1 行を、縮めた 1 行に足す (k 行足すと平均になる)
inline void add_shrunk_row(Vec3* dst, int dst_width, const Vec3* src, int k) {
    const float w = 1.0f / (static_cast<float>(k) * static_cast<float>(k));
    for (int x = 0; x < dst_width; ++x, src += k) {
        Vec3 sum{};
        for (int i = 0; i < k; ++i) sum = sum + src[i];
        dst[x] = dst[x] + sum * w;
    }
}

}  // namespace text3d
