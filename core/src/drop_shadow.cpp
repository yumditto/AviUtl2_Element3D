#include "text3d/drop_shadow.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

Vec2f drop_shadow_offset(const DropShadowParams& p) {
    const float d = std::isfinite(p.distance) ? p.distance : 0.0f;
    const float a = (std::isfinite(p.angle_deg) ? p.angle_deg : 0.0f) * 0.017453292519943f;
    return {std::cos(a) * d, std::sin(a) * d};
}

float drop_shadow_sigma(const DropShadowParams& p) {
    if (!std::isfinite(p.blur) || p.blur < 1.0f) return 0.0f;
    return p.blur * 0.25f;
}

int drop_shadow_taps(float sigma) {
    if (!(sigma > 0.0f)) return 0;
    return std::clamp(static_cast<int>(std::ceil(3.0f * sigma)), 1, kMaxShadowTaps);
}

HdrImage shadow_downsample(const HdrImage& hdr) {
    const int w = bloom_level_size(hdr.width, 0), h = bloom_level_size(hdr.height, 0);
    HdrImage out(w, h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            // 縮めた画素の中心で双線形に読む = 2×2 の平均 (GPU も 1 回の SampleLevel)
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(w);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(h);
            out.at(x, y) = {sample_bilinear(hdr, u, v).w, 0.0f, 0.0f, 0.0f};
        }
    }
    return out;
}

HdrImage shadow_blur(const HdrImage& src, Vec2f dir, float sigma) {
    const int taps = drop_shadow_taps(sigma);
    if (taps == 0) return src;
    HdrImage out(src.width, src.height);
    const float k = -0.5f / (sigma * sigma);
    float total = 1.0f;
    for (int i = 1; i <= taps; ++i) total += 2.0f * std::exp(k * static_cast<float>(i * i));
    const float inv = 1.0f / total;
    for (int y = 0; y < src.height; ++y) {
        for (int x = 0; x < src.width; ++x) {
            float s = src.at(x, y).x;
            for (int i = 1; i <= taps; ++i) {
                const float w = std::exp(k * static_cast<float>(i * i));
                const int dx = static_cast<int>(dir.x) * i, dy = static_cast<int>(dir.y) * i;
                const int xa = std::clamp(x + dx, 0, src.width - 1), ya = std::clamp(y + dy, 0, src.height - 1);
                const int xb = std::clamp(x - dx, 0, src.width - 1), yb = std::clamp(y - dy, 0, src.height - 1);
                s += w * (src.at(xa, ya).x + src.at(xb, yb).x);
            }
            out.at(x, y) = {s * inv, 0.0f, 0.0f, 0.0f};
        }
    }
    return out;
}

HdrImage compute_drop_shadow_mask(const HdrImage& hdr, const DropShadowParams& p) {
    const float sigma = drop_shadow_sigma(p);
    if (!(p.opacity > 0.0f) || sigma <= 0.0f || hdr.width <= 0 || hdr.height <= 0) return {};
    HdrImage m = shadow_downsample(hdr);
    m = shadow_blur(m, {1.0f, 0.0f}, sigma);
    return shadow_blur(m, {0.0f, 1.0f}, sigma);
}

float drop_shadow_alpha(const HdrImage& hdr, const HdrImage& mask, const DropShadowParams& p, int x, int y, float scale) {
    if (!(p.opacity > 0.0f) || hdr.width <= 0 || hdr.height <= 0) return 0.0f;
    const Vec2f off = drop_shadow_offset(p);
    const float u = (static_cast<float>(x) + 0.5f - off.x * scale) / static_cast<float>(hdr.width);
    const float v = (static_cast<float>(y) + 0.5f - off.y * scale) / static_cast<float>(hdr.height);
    const float a = mask.pixels.empty() ? sample_bilinear(hdr, u, v, true).w : sample_bilinear(mask, u, v, true).x;
    return std::clamp(a, 0.0f, 1.0f) * std::min(p.opacity, 1.0f);
}

Vec4 drop_shadow_composite(Vec4 display, Vec3 color, float shadow) {
    const float k = shadow * (1.0f - display.w);
    return {display.x + color.x * k, display.y + color.y * k, display.z + color.z * k, display.w + k};
}

}  // namespace text3d
