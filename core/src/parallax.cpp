#include "text3d/parallax.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

HeightRange height_range(const ChannelRanges& ranges, int channel, bool invert) {
    const ValueRange r = ranges[static_cast<std::size_t>(std::clamp(channel, 0, 3))];
    return invert ? HeightRange{1.0f - r.hi, 1.0f - r.lo} : HeightRange{r.lo, r.hi};
}

UvGradient uv_gradient(Vec3 n, Vec3 px, Vec3 py, Vec2 uvx, Vec2 uvy) {
    const Vec3 a = cross(py, n), b = cross(n, px);
    const float det = dot(px, a);
    UvGradient g;
    if (!(std::fabs(det) > 1e-12f)) return g;
    g.u = (a * uvx.x + b * uvy.x) * (1.0f / det);
    g.v = (a * uvx.y + b * uvy.y) * (1.0f / det);
    const float area = length(cross(g.u, g.v));
    g.valid = area > 1e-16f && std::isfinite(area);
    return g;
}

float height_depth(const UvGradient& g, float scale) {
    return g.valid ? scale / std::sqrt(length(cross(g.u, g.v))) : 0.0f;
}

Vec2 parallax_shift(Vec3 n, Vec3 v, Vec3 px, Vec3 py, const UvGradient& g, float depth, HeightRange range, Vec2 uv,
                    const std::function<float(Vec2)>& height) {
    const float span = range.hi - range.lo;
    if (!g.valid || !(depth > 0.0f) || !(span > 1e-4f)) return {};
    // 一番深い所 (range.lo) まで進んだときのずれ
    const float nv = dot(n, v);
    if (!(nv > 0.0f)) return {};
    const float reach = depth * span * std::min(1.0f / nv, nv / (kParallaxFadeCos * kParallaxFadeCos));
    const Vec2 full{-dot(g.u, v) * reach, -dot(g.v, v) * reach};
    // 画面での長さ (画素) だけたどる
    const float pixel = std::sqrt(std::fabs(dot(cross(px, py), n)) * nv);
    const float pixels = reach * length(v - n * dot(n, v)) * nv / std::max(pixel, 1e-12f);
    if (!(pixels > kParallaxMinPixels)) return {};
    const int steps = static_cast<int>(std::min(std::ceil(pixels) + 2.0f, static_cast<float>(kParallaxMaxSteps)));
    // t = 進んだ割合 (0 = 面、1 = 一番深い所)。f = 高さの面までの残り (正 = まだ上)
    const auto gap = [&](float t) { return (range.hi - height({uv.x + full.x * t, uv.y + full.y * t})) / span - t; };
    float t0 = 0.0f, f0 = gap(0.0f);
    if (f0 <= 0.0f) return {};
    float t1 = 1.0f, f1 = 0.0f;
    for (int i = 1; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const float f = gap(t);
        if (f <= 0.0f) {
            t1 = t;
            f1 = f;
            break;
        }
        t0 = t;
        f0 = f;
    }
    // 挟んだ所を直線で補う (2 回)
    for (int i = 0; i < 2; ++i) {
        const float t = t0 + (t1 - t0) * (f0 / std::max(f0 - f1, 1e-6f));
        const float f = gap(t);
        if (f > 0.0f) {
            t0 = t;
            f0 = f;
        } else {
            t1 = t;
            f1 = f;
        }
    }
    const float t = t0 + (t1 - t0) * (f0 / std::max(f0 - f1, 1e-6f));
    return {full.x * t, full.y * t};
}

Vec3 height_normal(Vec3 n, const UvGradient& g, float depth, float du, float dv) {
    if (!g.valid) return n;
    const Vec3 out = n - (g.u * du + g.v * dv) * depth;
    const float len = length(out);
    return len > 1e-6f && std::isfinite(len) ? out * (1.0f / len) : n;
}

Vec3 carved_side(Vec3 n, Vec3 v, Vec3 px, Vec3 py) {
    const Vec3 g = cross(px, py);
    const float side = dot(n, g) * (dot(g, v) < 0.0f ? -1.0f : 1.0f);
    return side < -0.5f * length(g) ? -n : n;
}

Vec3 visible_normal(Vec3 n, Vec3 h, Vec3 v) {
    float nv = dot(n, v);
    const float hv = dot(h, v), want = std::min(hv, kCarvedMinCos);
    if (nv < want) {
        n = normalize(n + (h - n) * ((want - nv) / std::max(hv - nv, 1e-4f)));
        nv = dot(n, v);
    }
    return nv < kCarvedGrazeCos ? normalize(n + v * (kCarvedGrazeCos - nv)) : n;
}

}  // namespace text3d
