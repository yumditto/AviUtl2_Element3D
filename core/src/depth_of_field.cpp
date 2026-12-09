#include "text3d/depth_of_field.hpp"

#include <algorithm>
#include <cmath>

#include "text3d/ambient_occlusion.hpp"

namespace text3d {

float dof_coc(float view_z, float focus_z, const DofParams& p) {
    const float blur = std::clamp(p.blur, 0.0f, kDofMaxBlur);
    if (!(blur > 0.0f) || !std::isfinite(view_z)) return 0.0f;
    const float dz = std::abs(view_z - focus_z) - 0.5f * std::max(p.focus_range, 0.0f);
    if (dz <= 0.0f) return 0.0f;
    const float t = p.falloff > 0.0f ? dof_saturate(dz / p.falloff) : 1.0f;
    return blur * t;
}

int dof_downsample_factor(int scale) { return 2 * std::max(scale, 1); }

int dof_small_size(int full, int factor) { return std::max((full + factor - 1) / std::max(factor, 1), 1); }

int dof_ring_count(float r) {
    return std::clamp(static_cast<int>(std::ceil(r * 0.5f)), 1, kDofMaxRings);
}

Vec2f dof_kernel_point(int ring, int j, int rings) {
    const float n = static_cast<float>(8 * ring);
    const float a = 6.28318530717959f * (static_cast<float>(j) + ((ring & 1) ? 0.5f : 0.0f)) / n;
    const float len = (static_cast<float>(ring) - 0.5f) / static_cast<float>(rings);
    return {std::cos(a) * len, std::sin(a) * len};
}

namespace {

Vec4 add4(Vec4 a, Vec4 b) { return {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
Vec4 mul4(Vec4 a, float s) { return {a.x * s, a.y * s, a.z * s, a.w * s}; }

}  // namespace

void apply_depth_of_field(HdrImage& img, const std::vector<float>& depth, float near_z, float far_z, float focus_z,
                          const DofParams& p, float px_scale, int factor) {
    const int W = img.width, H = img.height;
    if (!(p.blur > 0.0f) || W <= 0 || H <= 0 || depth.size() != img.pixels.size()) return;
    const int f = std::max(factor, 1);
    AoCamera cam;
    cam.near_z = near_z;
    cam.far_z = far_z;
    const auto idx = [](int x, int y, int w) { return static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x); };

    // 1. 内部の画素ごとのぼけの半径 (縮小の画素) と奥行き
    std::vector<float> coc_full(img.pixels.size(), 0.0f), z_full(img.pixels.size(), kDofEmptyZ);
    for (std::size_t i = 0; i < img.pixels.size(); ++i) {
        if (depth[i] >= 1.0f) continue;
        z_full[i] = ao_view_z(depth[i], cam);
        coc_full[i] = dof_coc(z_full[i], focus_z, p) * px_scale / static_cast<float>(f);
    }

    // 2. 縮小
    const int sw = dof_small_size(W, f), sh = dof_small_size(H, f);
    HdrImage color(sw, sh);
    std::vector<float> coc(color.pixels.size(), 0.0f), z(color.pixels.size(), kDofEmptyZ);
    for (int y = 0; y < sh; ++y) {
        for (int x = 0; x < sw; ++x) {
            Vec4 sum{};
            int n = 0;
            float c = 0.0f, zz = kDofEmptyZ;
            for (int j = 0; j < f; ++j) {
                for (int i = 0; i < f; ++i) {
                    const int X = x * f + i, Y = y * f + j;
                    if (X >= W || Y >= H) continue;
                    const std::size_t k = idx(X, Y, W);
                    sum = add4(sum, img.pixels[k]);
                    ++n;
                    if (z_full[k] < kDofEmptyZ) {
                        c = std::max(c, coc_full[k]);
                        zz = std::min(zz, z_full[k]);
                    }
                }
            }
            color.at(x, y) = mul4(sum, 1.0f / static_cast<float>(std::max(n, 1)));
            coc[idx(x, y, sw)] = c;
            z[idx(x, y, sw)] = zz;
        }
    }

    // 3. 広げ (横 → 縦)。届く範囲 = 縮小の画素で blur の上限まで
    const int R = static_cast<int>(std::ceil(std::clamp(p.blur, 0.0f, kDofMaxBlur) * px_scale / static_cast<float>(f)));
    std::vector<float> dil_h(coc.size(), 0.0f), dil(coc.size(), 0.0f);
    for (int y = 0; y < sh; ++y) {
        for (int x = 0; x < sw; ++x) {
            float m = 0.0f;
            for (int d = -R; d <= R; ++d) {
                const int xs = x + d;
                if (xs < 0 || xs >= sw) continue;
                const float c = coc[idx(xs, y, sw)];
                if (c >= static_cast<float>(std::abs(d))) m = std::max(m, c);
            }
            dil_h[idx(x, y, sw)] = m;
        }
    }
    for (int y = 0; y < sh; ++y) {
        for (int x = 0; x < sw; ++x) {
            float m = 0.0f;
            for (int d = -R; d <= R; ++d) {
                const int ys = y + d;
                if (ys < 0 || ys >= sh) continue;
                const float c = dil_h[idx(x, ys, sw)];
                if (c >= static_cast<float>(std::abs(d))) m = std::max(m, c);
            }
            dil[idx(x, y, sw)] = m;
        }
    }

    // 4. 集める
    HdrImage gathered(sw, sh);
    for (int y = 0; y < sh; ++y) {
        for (int x = 0; x < sw; ++x) {
            const std::size_t k = idx(x, y, sw);
            const float r = dil[k];
            if (r < 0.5f) {
                gathered.at(x, y) = color.at(x, y);
                continue;
            }
            const bool covered = z[k] < kDofEmptyZ;
            const float rc = covered ? coc[k] : r;
            Vec4 sum = color.at(x, y);
            float wsum = 1.0f;
            const int rings = dof_ring_count(r);
            for (int ring = 1; ring <= rings; ++ring) {
                const float d = r * (static_cast<float>(ring) - 0.5f) / static_cast<float>(rings);
                for (int j = 0; j < 8 * ring; ++j) {
                    const Vec2f o = dof_kernel_point(ring, j, rings);
                    const int xs = static_cast<int>(std::floor(static_cast<float>(x) + 0.5f + o.x * r));
                    const int ys = static_cast<int>(std::floor(static_cast<float>(y) + 0.5f + o.y * r));
                    const bool inside = xs >= 0 && xs < sw && ys >= 0 && ys < sh;
                    const std::size_t ks = inside ? idx(xs, ys, sw) : 0;
                    float w;
                    if (inside && z[ks] < kDofEmptyZ) {
                        const float cs = coc[ks];
                        w = z[ks] <= z[k] ? dof_saturate(cs - d + 1.0f) : dof_saturate(std::min(cs, rc) - d + 1.0f);
                        sum = add4(sum, mul4(color.pixels[ks], w));
                    } else {
                        w = dof_saturate(rc - d + 1.0f);
                    }
                    wsum += w;
                }
            }
            gathered.at(x, y) = mul4(sum, 1.0f / wsum);
        }
    }

    // 5. 3×3 のテント (端は止める)
    HdrImage blurred(sw, sh);
    for (int y = 0; y < sh; ++y) {
        for (int x = 0; x < sw; ++x) {
            Vec4 s{};
            for (int j = -1; j <= 1; ++j) {
                for (int i = -1; i <= 1; ++i) {
                    const float w = static_cast<float>((2 - std::abs(i)) * (2 - std::abs(j))) / 16.0f;
                    s = add4(s, mul4(gathered.at(std::clamp(x + i, 0, sw - 1), std::clamp(y + j, 0, sh - 1)), w));
                }
            }
            blurred.at(x, y) = s;
        }
    }

    // 6. 元の大きさで切り替える
    const float uw = static_cast<float>(sw * f), vh = static_cast<float>(sh * f);
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const std::size_t k = idx(x, y, W);
            const float reach = z_full[k] < kDofEmptyZ ? coc_full[k] : dil[idx(x / f, y / f, sw)];
            const float t = dof_saturate(reach - 0.5f);
            const float s = t * t * (3.0f - 2.0f * t);
            if (s <= 0.0f) continue;
            const Vec4 b = sample_bilinear(blurred, (static_cast<float>(x) + 0.5f) / uw, (static_cast<float>(y) + 0.5f) / vh);
            img.pixels[k] = add4(mul4(img.pixels[k], 1.0f - s), mul4(b, s));
        }
    }
}

}  // namespace text3d
