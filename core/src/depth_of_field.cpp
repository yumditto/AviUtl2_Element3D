#include "text3d/depth_of_field.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "text3d/ambient_occlusion.hpp"

namespace text3d {

namespace {

constexpr float kTau = 6.28318530717959f;
constexpr float kEpsilon = 1e-4f;
constexpr float kMaxLight = 1024.0f, kSolidLight = 0.1f, kEmptyLight = 0.005f;  // 半径の平均に使う明るさの上限・物がある所と全部の下駄
constexpr float kHiddenSame = 0.05f;  // 隠れた所を埋めるときの、自分と同じ近さの物の重み (奥の物が見えていれば、ほとんど使わない)
constexpr float kPixelRadius = 0.577f;  // 1 画素の四角と同じだけならす円の半径 (px)
constexpr float kFocusFill = 0.25f;  // 手前のぼけた物の裏を埋めるときの、ピントの合った所の重み

Vec4 add4(Vec4 a, Vec4 b) { return {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
Vec4 mul4(Vec4 a, float s) { return {a.x * s, a.y * s, a.z * s, a.w * s}; }
Vec4 mix4(Vec4 a, Vec4 b, float t) { return add4(mul4(a, 1.0f - t), mul4(b, t)); }

// 段々に縮めた絵 (GPU の GenerateMips と同じく、1 段で縦横半分・2×2 の平均)。大きさは kDofPad の倍数
struct Pyramid {
    std::vector<HdrImage> levels;

    Pyramid(int w, int h) { levels.emplace_back(w, h); }
    HdrImage& base() { return levels.front(); }
    const HdrImage& base() const { return levels.front(); }

    void build() {
        levels.reserve(kDofMips);
        while (static_cast<int>(levels.size()) < kDofMips) {
            const HdrImage& s = levels.back();
            HdrImage d(s.width / 2, s.height / 2);
            for (int y = 0; y < d.height; ++y) {
                for (int x = 0; x < d.width; ++x) {
                    d.at(x, y) = mul4(add4(add4(s.at(2 * x, 2 * y), s.at(2 * x + 1, 2 * y)),
                                           add4(s.at(2 * x, 2 * y + 1), s.at(2 * x + 1, 2 * y + 1))), 0.25f);
                }
            }
            levels.push_back(std::move(d));
        }
    }

    // (x, y) は一番細かい段の画素の座標。段の間も直線でつなぐ (D3D の MIN_MAG_MIP_LINEAR、端は止める)
    Vec4 sample(float x, float y, float level) const {
        const float u = x / static_cast<float>(base().width), v = y / static_cast<float>(base().height);
        const float l = std::clamp(level, 0.0f, static_cast<float>(levels.size() - 1));
        const int i = static_cast<int>(l);
        const float t = l - static_cast<float>(i);
        const Vec4 a = sample_bilinear(levels[static_cast<std::size_t>(i)], u, v);
        if (t <= 0.0f) return a;
        return mix4(a, sample_bilinear(levels[static_cast<std::size_t>(i) + 1], u, v), t);
    }
};

// ぼけの層: 色 × 重み と、x = 重み・y = 重み × 明るさ ÷ 半径・z = 重み × 明るさ。
// 半径は明るさ (何もない所はほぼ 0) で重み付けして平均する。同じ重みで平均すると、奥の壁や何もない所の上の小さな光が、
// 縮めた段で周りの半径に引っ張られ、円の縁がにじんで真ん中だけ明るくなる
struct Layer {
    Pyramid color, data;
    Layer(int w, int h) : color(w, h), data(w, h) {}
};

// 層の値からぼけの半径 (この層に無ければ 0)
float layer_radius(const Vec4& data) { return data.x > kEpsilon ? data.z / data.y : 0.0f; }

// ぼけた絵へ切り替わる割合 (半径は縮小の画素)
float blur_weight(float radius, const DofParams& p) {
    const float t = dof_saturate((radius - p.sharp) / p.soft);
    return t * t * (3.0f - 2.0f * t);
}

// 縮小の 1 画素に入る、1 つの層の画素。小さくぼける画素ほど重く数える (ぼけの円盤が狭いほど濃いので、
// 縁で大きくぼける明るい画素と混ざっても、明るい粒にならない)。層の重み (占める割合) は変えない
struct Part {
    Vec4 color{};
    float weight = 0.0f, density = 0.0f, inverse = 0.0f, light = 0.0f;

    void add(const Vec4& c, float t, float radius, bool favor_small) {
        if (t <= 0.0f) return;
        const float d = favor_small ? t / (radius * radius) : t;
        color = add4(color, mul4(c, d));
        weight += t;
        density += d;
        const float l = d * (std::clamp(std::max({c.x, c.y, c.z}), 0.0f, kMaxLight) + kSolidLight * c.w + kEmptyLight);
        inverse += l / radius;
        light += l;
    }
    void store(Layer& layer, int x, int y, float inv) const {
        if (weight <= 0.0f) return;
        const float s = weight * inv / density;
        layer.color.base().at(x, y) = mul4(color, s);
        layer.data.base().at(x, y) = {weight * inv, inverse * s, light * s, 0.0f};
    }
};

// 強い光が広がった所は、不透明度を明るさまで上げる (何もない所の上で光が消えないように。ブルームのにじみと同じ考え方)
Vec4 light_alpha(Vec4 c, float max_alpha) {
    c.w = std::max(c.w, std::min(std::max({c.x, c.y, c.z}), max_alpha));
    return c;
}

struct Gathered {
    Vec4 front{}, own{};
    float front_cover = 0.0f, own_cover = 0.0f;
    Vec4 behind{};              // own のうち、自分より奥の物 (奥の層だけ)
    float behind_cover = 0.0f;
    float blocked = 0.0f;  // 自分のぼけの円盤のうち、自分より手前の物が占める割合 (手前の層だけ)
};

// ぼけの形: 点の表と縁の明るさ・輪の数の上限
struct Kernel {
    std::array<DofPoint, kDofPoints> points;
    float rim;
    int rings;
};

// 点 (x, y) の周り、半径 reach の円盤を集める。own = この画素の半径 (この層に無ければ 0)。w・h = 縮小した大きさ。
// ここへ届く光は、形を点対称に裏返した所にある。ピントより手前のぼけは、レンズを通ると奥のぼけと上下左右が逆になるので、
// 手前の層は表のまま、奥の層は裏返して集める
Gathered gather(const Layer& layer, const Kernel& kernel, float x, float y, float w, float h, float reach, float own, bool near_layer) {
    Gathered g;
    const int rings = dof_ring_count(reach, kernel.rings);
    const float side = near_layer ? reach : -reach;
    for (int ring = 1; ring <= rings; ++ring) {
        const DofRing k = dof_ring(ring, rings);
        const float d = k.radius * side, inner = k.inner * reach, outer = k.outer * reach;
        const float level = std::log2(std::max(outer - inner, 1.0f));
        for (int j = 0; j < k.points; ++j) {
            const DofPoint& point = kernel.points[static_cast<std::size_t>(2 * ring * (ring - 1) + j)];
            const float sx = dof_mirror(x + point.x * d, w), sy = dof_mirror(y + point.y * d, h);
            const Vec4 data = layer.data.sample(sx, sy, level);
            const float c = layer_radius(data);
            if (c <= 0.0f) continue;
            // 自分より手前の物か
            const float margin = 0.2f * std::max(own, 1.0f);
            const float front = near_layer ? (own > 0.0f ? dof_saturate((c - own) / margin - 0.5f) : 1.0f)
                                           : dof_saturate((own - c) / margin - 0.5f);
            // 点の受け持つ所のうち、その点のぼけの円盤 (半径 r) がここへ届く割合 ÷ 円盤の面積 × 縁の明るさ。
            // 一様にぼけた面なら合計がちょうど 1 になる
            const auto weight = [&](float r) {
                const float u0 = inner * inner / (r * r), u1 = std::min(outer * outer / (r * r), 1.0f);
                if (u1 <= u0) return 0.0f;
                return (u1 - u0) * dof_rim_profile(u0, u1, kernel.rim) * point.weight / static_cast<float>(k.points);
            };
            const float wf = front * weight(c);
            // 自分より奥の物は、自分のぼけの円盤を通してだけ見える (奥の層は半径が大きい物、手前の層は半径が小さい物が奥)
            const float wo = (1.0f - front) * weight(near_layer ? std::max(c, own) : std::min(c, own));
            if (near_layer && own > 0.0f) g.blocked += data.x * front * weight(own);
            Vec4 color = layer.color.sample(sx, sy, level);
            // 縁を通して見える奥の物は、その物の半径でぼけた色 (粗い段) で見る。細かい段のままだと、奥の光の点が縁で粒になる
            const float coarse = near_layer ? 0.0f : std::log2(std::max((c - own) * 0.5f, 1.0f));
            if (coarse > level) {
                const Vec4 far = layer.data.sample(sx, sy, coarse);
                // 自分と同じ近さの物の光が粗い段に入っていたら使わない (その光が 2 回数えられて、光の円の真ん中が明るくなる)
                const float behind = dof_saturate((layer_radius(far) - own) / (c - own) * 2.0f - 1.0f);
                if (far.x > kEpsilon) color = mix4(color, mul4(layer.color.sample(sx, sy, coarse), data.x / far.x), behind);
            }
            g.front = add4(g.front, mul4(color, wf));
            g.front_cover += data.x * wf;
            g.own = add4(g.own, mul4(color, wo));
            g.own_cover += data.x * wo;
            if (!near_layer) {
                const float wb = wo * dof_saturate((c - own) / margin - 0.5f);
                g.behind = add4(g.behind, mul4(color, wb));
                g.behind_cover += data.x * wb;
            }
        }
    }
    return g;
}

}  // namespace

namespace {
// ピントが合っている範囲の端
float near_edge(float focus_z, const DofParams& p) { return std::max(focus_z - 0.5f * std::max(p.focus_range, 0.0f), 1e-3f); }
float far_edge(float focus_z, const DofParams& p) { return focus_z + 0.5f * std::max(p.focus_range, 0.0f); }
}  // namespace

float dof_coc(float view_z, float focus_z, const DofParams& p) {
    if (!(p.blur > 0.0f) || !std::isfinite(view_z)) return 0.0f;
    const bool nearer = view_z < focus_z;
    const float dz = std::abs(view_z - focus_z) - 0.5f * std::max(p.focus_range, 0.0f);
    if (dz <= 0.0f) return 0.0f;
    float c;
    if (p.lens > 0.0f) {
        const float edge = nearer ? view_z + dz : view_z - dz;  // ピントの範囲の端
        c = std::min(p.lens * dz / (std::max(view_z, 1e-3f) * edge), p.blur);
    } else {
        c = p.blur * (p.falloff > 0.0f ? dof_saturate(dz / p.falloff) : 1.0f);
    }
    if (nearer) c *= p.near_scale;
    return std::min(c, p.limit);
}

float dof_empty_radius(float focus_z, const DofParams& p) {
    if (!(p.blur > 0.0f)) return 0.0f;
    const float c = p.lens > 0.0f ? std::min(p.lens / far_edge(focus_z, p), p.blur) : p.blur;
    return std::min(c, p.limit);
}

float dof_max_radius(const DofParams& p) {
    return p.blur > 0.0f ? std::min(p.blur * std::max(p.near_scale, 1.0f), p.limit) : 0.0f;
}

DofSharpRange dof_sharp_range(float focus_z, const DofParams& p, float tolerance) {
    constexpr float kFar = std::numeric_limits<float>::infinity();
    if (dof_max_radius(p) <= tolerance) return {0.0f, kFar};
    const float n = near_edge(focus_z, p), f = far_edge(focus_z, p);
    const float near_top = std::min(p.blur * p.near_scale, p.limit);  // 手前の半径の上限
    DofSharpRange r{0.0f, kFar};
    if (p.lens > 0.0f) {
        if (near_top > tolerance) r.from = 1.0f / (1.0f / n + tolerance / (p.lens * p.near_scale));
        const float inv = 1.0f / f - tolerance / p.lens;
        if (std::min(p.blur, p.limit) > tolerance && inv > 0.0f) r.to = 1.0f / inv;
    } else {
        if (near_top > tolerance) r.from = std::max(n - tolerance / (p.blur * p.near_scale) * p.falloff, 0.0f);
        if (std::min(p.blur, p.limit) > tolerance) r.to = f + tolerance / p.blur * p.falloff;
    }
    return r;
}

int dof_downsample_factor(int scale) { return 2 * std::max(scale, 1); }

int dof_small_size(int full, int factor) { return std::max((full + factor - 1) / std::max(factor, 1), 1); }

int dof_layer_size(int size) { return (std::max(size, 1) + kDofPad - 1) / kDofPad * kDofPad; }

float dof_mirror(float x, float size) {
    x = std::abs(x);
    return std::clamp(x > size ? 2.0f * size - x : x, 0.0f, size);
}

int dof_ring_count(float r, int max_rings) { return std::clamp(static_cast<int>(std::ceil(r)), 2, std::clamp(max_rings, 2, kDofMaxRings)); }

DofRing dof_ring(int ring, int rings) {
    const float t0 = static_cast<float>(ring - 1) / static_cast<float>(rings);
    const float t1 = static_cast<float>(ring) / static_cast<float>(rings);
    const float r0 = t0 * std::sqrt(t0), r1 = t1 * std::sqrt(t1);
    DofRing k;
    k.radius = std::sqrt(0.5f * (r0 * r0 + r1 * r1));
    k.inner = r0;
    k.outer = r1;
    k.points = 4 * ring;
    k.area = (r1 * r1 - r0 * r0) / static_cast<float>(k.points);
    return k;
}

float dof_ring_angle(int ring, int j, int points) {
    return kTau * (static_cast<float>(j) + ((ring & 1) ? 0.5f : 0.0f)) / static_cast<float>(points);
}

float dof_shape_edge(const DofShape& shape, float angle) {
    if (shape.blades < 3) return 1.0f;
    // 外接円の半径 1 の正多角形: 辺までの距離 cos(π/n) を、辺の真ん中からの角度で割る
    const float step = kTau / static_cast<float>(shape.blades);
    const float from_corner = angle + 0.25f * kTau - shape.rotation_deg * (kTau / 360.0f);  // 角の 1 つが真上
    const float t = from_corner / step;
    const float edge = std::cos(0.5f * step) / std::cos((t - std::floor(t) - 0.5f) * step);
    return edge + (1.0f - edge) * dof_saturate(shape.roundness);
}

std::array<DofPoint, kDofPoints> dof_shape_points(const DofShape& shape) {
    std::array<DofPoint, kDofPoints> out{};
    const float aspect = std::clamp(shape.aspect, 0.1f, 10.0f);
    const float sx = std::min(aspect, 1.0f), sy = std::min(1.0f / aspect, 1.0f);
    std::size_t i = 0;
    for (int ring = 1; ring <= kDofMaxRings; ++ring) {
        const int points = 4 * ring;
        float total = 0.0f;
        for (int j = 0; j < points; ++j) {
            float a = dof_ring_angle(ring, j, points), weight = 1.0f;
            if (shape.blades >= 3) {
                // 角のとがった所が欠けないように、同じ角度ごとでなく辺に沿って等間隔に置く (受け持つ面積も等しくなる)
                const float side = a / kTau * static_cast<float>(shape.blades), step = kTau / static_cast<float>(shape.blades);
                const float along = (side - std::floor(side) - 0.5f) * 2.0f;  // 辺の真ん中が 0、両端の角が -1・1
                a = (std::floor(side) + 0.5f) * step + std::atan(along * std::tan(0.5f * step)) - 0.25f * kTau + shape.rotation_deg * (kTau / 360.0f);
                DofShape straight = shape;
                straight.roundness = 0.0f;
                const float swell = dof_shape_edge(shape, a) / dof_shape_edge(straight, a);
                weight = swell * swell;
            }
            const float edge = dof_shape_edge(shape, a);
            out[i + static_cast<std::size_t>(j)] = {std::cos(a) * edge * sx, std::sin(a) * edge * sy, weight};
            total += weight;
        }
        for (int j = 0; j < points; ++j, ++i) out[i].weight *= static_cast<float>(points) / total;
    }
    return out;
}

float dof_rim_profile(float u0, float u1, float rim) {
    // 縁: 1 + rim (4 u³ - 1)、中心: 1 + rim (2 u - 1)。u で平均すると 1
    const float sum = u0 + u1;
    return 1.0f + rim * ((rim > 0.0f ? sum * (u0 * u0 + u1 * u1) : sum) - 1.0f);
}

DofLensSlab dof_lens_chord(const std::vector<DofLensSlab>& slabs, float from, float to) {
    // 半径 × 奥行き = offset × 奥行き + slope は、区切りの中で奥行きの 1 次式
    const auto spread = [&](float z) {
        for (const DofLensSlab& s : slabs) {
            if (z < s.to) return s.offset * z + s.slope;
        }
        return slabs.empty() ? 0.0f : slabs.back().offset * z + slabs.back().slope;
    };
    from = std::max(from, 1e-3f);
    to = std::max(to, from * 1.001f);
    const float a = spread(from), offset = (spread(to) - a) / (to - from);
    return {from, to, offset, a - offset * from};
}

std::vector<DofLensSlab> dof_lens_slabs(float focus_z, const DofParams& p) {
    constexpr float kFar = std::numeric_limits<float>::infinity();
    std::vector<DofLensSlab> out;
    const auto add = [&](float from, float to, float offset, float slope) {
        if (!(to > from)) return;
        if (!out.empty() && std::abs(out.back().offset - offset) < 1e-4f && std::abs(out.back().slope - slope) <= 1e-5f * std::abs(slope)) {
            out.back().to = to;  // 同じ式 (範囲 0 のレンズの、ピントの手前と奥)
        } else {
            out.push_back({from, to, offset, slope});
        }
    };
    if (!(p.blur > 0.0f)) {
        add(0.0f, kFar, 0.0f, 0.0f);
        return out;
    }
    const float n = near_edge(focus_z, p), f = far_edge(focus_z, p);
    const float near_top = std::min(p.blur * p.near_scale, p.limit), far_top = std::min(p.blur, p.limit);
    // z0〜z1 で r0 → r1 と奥行きに比例する所: 1 ÷ 奥行き の直線でつなぐ。差は √奥行き を等間隔に分けると一番小さく、
    // 1 区切りの最大の差 = 傾き × (√z1 - √z0)²
    const auto ramp = [&](float z0, float z1, float r0, float r1) {
        if (!(z1 > z0)) return;
        const float s0 = std::sqrt(z0), s1 = std::sqrt(z1), grade = (r1 - r0) / (z1 - z0);
        const int pieces = std::clamp(static_cast<int>(std::ceil(std::sqrt(grade * (s1 - s0) * (s1 - s0) / 0.25f))), 1, 4);
        float a = z0, ra = r0;
        for (int i = 1; i <= pieces; ++i) {
            const float s = s0 + (s1 - s0) * static_cast<float>(i) / static_cast<float>(pieces);
            const float b = i == pieces ? z1 : s * s, rb = i == pieces ? r1 : r0 + grade * (b - z0);
            const float slope = (rb - ra) / (1.0f / b - 1.0f / a);
            add(a, b, ra - slope / a, slope);
            a = b;
            ra = rb;
        }
    };
    if (!(near_top > 0.0f)) {
        add(0.0f, n, 0.0f, 0.0f);
    } else if (p.lens > 0.0f) {
        const float k = p.lens * p.near_scale, z = 1.0f / (1.0f / n + near_top / k);
        add(0.0f, z, -near_top, 0.0f);
        add(z, n, k / n, -k);
    } else {
        const float grade = p.falloff > 0.0f ? p.blur * p.near_scale / p.falloff : 0.0f;
        const float z = grade > 0.0f ? n - near_top / grade : n;
        const float start = std::max(z, std::min(1.0f, 0.5f * n));  // 視点のすぐ前より手前には何も描かれない
        add(0.0f, start, -(grade > 0.0f ? grade * (n - start) : near_top), 0.0f);
        if (grade > 0.0f) ramp(start, n, -grade * (n - start), 0.0f);
    }
    add(n, f, 0.0f, 0.0f);
    if (p.lens > 0.0f) {
        const float inv = 1.0f / f - far_top / p.lens;
        const float z = inv > 0.0f ? 1.0f / inv : kFar;
        add(f, z, p.lens / f, -p.lens);
        add(z, kFar, far_top, 0.0f);
    } else {
        const float z = p.falloff > 0.0f ? f + p.falloff * far_top / p.blur : f;
        ramp(f, z, 0.0f, far_top);
        add(z, kFar, far_top, 0.0f);
    }
    return out;
}

DofEdges dof_edges(const DofShape& shape) {
    const float aspect = std::clamp(shape.aspect, 0.1f, 10.0f);
    const float sx = std::min(aspect, 1.0f), sy = std::min(1.0f / aspect, 1.0f);
    DofEdges out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        const float a = kTau * static_cast<float>(i) / static_cast<float>(kDofEdges), x = std::cos(a) / sx, y = std::sin(a) / sy;
        out[i] = dof_shape_edge(shape, std::atan2(y, x)) / std::hypot(x, y);
    }
    return out;
}

DofEdges dof_edges(const DofLensView& view) {
    // 一番外の輪の点が輪郭に並んでいる。向きごとに、輪郭の辺と交わる所を探す
    constexpr std::size_t kFirst = 2 * kDofMaxRings * (kDofMaxRings - 1), kCount = 4 * kDofMaxRings;
    DofEdges out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        const float angle = kTau * static_cast<float>(i) / static_cast<float>(kDofEdges), x = std::cos(angle), y = std::sin(angle);
        for (std::size_t j = 0; j < kCount; ++j) {
            const DofPoint &a = view.points[kFirst + j], &b = view.points[kFirst + (j + 1) % kCount];
            const float dx = b.x - a.x, dy = b.y - a.y, cross = x * dy - y * dx;
            if (std::abs(cross) < 1e-9f) continue;
            const float along = (a.x * y - a.y * x) / cross, reach = (a.x * dy - a.y * dx) / cross;
            if (along >= -1e-4f && along <= 1.0001f) out[i] = std::max(out[i], reach);
        }
    }
    return out;
}

float dof_edges_radius(const DofEdges& edges) {
    float sum = 0.0f;
    for (const float e : edges) sum += e * e;
    return std::sqrt(sum / static_cast<float>(edges.size()));
}

int dof_ray_lens_count(int passes) {
    int best = 7;
    for (int m = 1;; ++m) {
        const int n = 1 + 3 * m * (m + 1);
        if (n > passes) return best;
        if (n * (passes / n) * 100 >= passes * 85) best = n;
    }
}

std::vector<DofLensView> dof_lens_views(const DofShape& shape, int count) {
    int layers = 1;
    while (1 + 3 * (layers + 1) * (layers + 2) <= count) ++layers;
    const float total = static_cast<float>(1 + 3 * layers * (layers + 1));
    const float aspect = std::clamp(shape.aspect, 0.1f, 10.0f), rim = std::clamp(shape.rim, -1.0f, 1.0f);
    const float sx = std::min(aspect, 1.0f), sy = std::min(1.0f / aspect, 1.0f);
    // 面積の割合 share (0〜1) まで回った角度。角の 1 つ (円なら真上) から始める
    constexpr int kSteps = 720;
    const float start = -0.25f * kTau + (shape.blades >= 3 ? shape.rotation_deg * (kTau / 360.0f) : 0.0f);
    std::array<float, kSteps + 1> swept{};
    for (int i = 0; i < kSteps; ++i) {
        const float e = dof_shape_edge(shape, start + kTau * (static_cast<float>(i) + 0.5f) / static_cast<float>(kSteps));
        swept[static_cast<std::size_t>(i) + 1] = swept[static_cast<std::size_t>(i)] + e * e;
    }
    const auto angle_at = [&](float share) {
        const float turns = std::floor(share), target = (share - turns) * swept.back();
        const auto it = std::upper_bound(swept.begin() + 1, swept.end() - 1, target);
        const float b = *it, a = *(it - 1);
        return start + kTau * (turns + (static_cast<float>(it - swept.begin()) - 1.0f + (target - a) / (b - a)) / static_cast<float>(kSteps));
    };
    const auto place = [&](float t, float angle) {
        const float e = t * dof_shape_edge(shape, angle);
        return Vec2{std::cos(angle) * e * sx, std::sin(angle) * e * sy};
    };

    std::vector<DofLensView> out;
    out.reserve(static_cast<std::size_t>(total));
    float sum = 0.0f;
    std::vector<Vec2> outline;
    std::vector<float> length;
    for (int layer = layers; layer >= 0; --layer) {
        const int cells = std::max(6 * layer, 1);
        // 半径の範囲: 内側から数えた面積が等しくなる所。u = 半径²
        const float u0 = layer == 0 ? 0.0f : static_cast<float>(1 + 3 * layer * (layer - 1)) / total;
        const float u1 = static_cast<float>(1 + 3 * layer * (layer + 1)) / total;
        for (int cell = 0; cell < cells; ++cell) {
            const float turn = 0.5f * static_cast<float>(layer & 1);  // 輪ごとに半分ずらす
            const float a0 = (static_cast<float>(cell) + turn) / static_cast<float>(cells), a1 = a0 + 1.0f / static_cast<float>(cells);
            constexpr int kArc = 48;
            outline.clear();
            for (int i = 0; i <= kArc; ++i) outline.push_back(place(std::sqrt(u1), angle_at(a0 + (a1 - a0) * static_cast<float>(i) / static_cast<float>(kArc))));
            if (layer > 0) {
                for (int i = kArc; i >= 0; --i) outline.push_back(place(std::sqrt(u0), angle_at(a0 + (a1 - a0) * static_cast<float>(i) / static_cast<float>(kArc))));
            }
            // 面積と重心
            DofLensView v{};
            float area = 0.0f;
            for (std::size_t i = 0; i < outline.size(); ++i) {
                const Vec2 a = outline[i], b = outline[(i + 1) % outline.size()];
                const float c = a.x * b.y - a.y * b.x;
                area += c;
                v.at = v.at + Vec2{(a.x + b.x) * c, (a.y + b.y) * c};
            }
            v.at = {v.at.x / (3.0f * area), v.at.y / (3.0f * area)};
            if (layer == 0) v.at = {0.0f, 0.0f};
            v.jitter = {-v.at.y / sy * kPixelRadius, v.at.x / sx * kPixelRadius};
            length.assign(1, 0.0f);
            for (std::size_t i = 0; i < outline.size(); ++i) {
                outline[i] = outline[i] - v.at;
                v.size = std::max(v.size, std::hypot(outline[i].x, outline[i].y));
            }
            for (std::size_t i = 0; i < outline.size(); ++i) {
                const Vec2 d = outline[(i + 1) % outline.size()] - outline[i];
                length.push_back(length.back() + std::hypot(d.x, d.y));
            }
            // 区切りの輪郭に沿って等間隔に点を置く。受け持つ面積は、中心から見た輪郭の三角形の大きさ。縁の明るさは区切りの中でも変える
            const auto density = [&](Vec2 d) {
                const Vec2 q{(v.at.x + 0.7f * d.x) / sx, (v.at.y + 0.7f * d.y) / sy};
                const float r = std::hypot(q.x, q.y);
                const float u = r > 1e-4f ? r / dof_shape_edge(shape, std::atan2(q.y, q.x)) : 0.0f;
                return std::max(dof_rim_profile(u * u, u * u, rim), 0.0f) + 1e-3f;
            };
            std::size_t point = 0;
            for (int ring = 1; ring <= kDofMaxRings; ++ring) {
                const int points = 4 * ring;
                float ring_total = 0.0f;
                std::size_t seg = 0;
                for (int j = 0; j < points; ++j) {
                    const float at = length.back() * (static_cast<float>(j) + ((ring & 1) ? 0.5f : 0.0f)) / static_cast<float>(points);
                    while (seg + 2 < length.size() && length[seg + 1] <= at) ++seg;
                    const Vec2 a = outline[seg], b = outline[(seg + 1) % outline.size()];
                    const float len = std::max(length[seg + 1] - length[seg], 1e-9f), t = (at - length[seg]) / len;
                    const Vec2 d{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
                    const float weight = std::max((a.x * b.y - a.y * b.x) / len, 0.0f) * density(d);
                    v.points[point + static_cast<std::size_t>(j)] = {d.x / v.size, d.y / v.size, weight};
                    ring_total += weight;
                }
                for (int j = 0; j < points; ++j, ++point) v.points[point].weight *= static_cast<float>(points) / ring_total;
            }
            v.weight = area * std::max(dof_rim_profile(u0, u1, rim), 0.0f);
            sum += v.weight;
            out.push_back(v);
        }
    }
    for (DofLensView& v : out) v.weight /= sum;
    return out;
}

DofParams dof_view_params(const DofParams& p, const DofLensView& view) {
    DofParams v = p;
    v.blur *= view.size;
    v.lens *= view.size;
    v.limit *= view.size;
    v.shape = {};
    v.rings = kDofViewRings;
    // 隣の区切りとのすき間 (小さなぼけの半径と同じくらい) が 1 画素を超える前に、小さなぼけへ切り替える
    v.sharp = 0.1f;
    v.soft = 0.4f;
    v.max_alpha = 1e4f;
    v.favor_small = false;
    return v;
}

void apply_depth_of_field(HdrImage& img, const std::vector<float>& depth, float near_z, float far_z, float focus_z,
                          const DofParams& p, float px_scale, int factor, const DofLensView* view) {
    const int W = img.width, H = img.height;
    if (!(p.blur > 0.0f) || W <= 0 || H <= 0 || depth.size() != img.pixels.size()) return;
    const int f = std::max(factor, 1);
    const float to_small = px_scale / static_cast<float>(f);
    const float max_radius = dof_max_radius(p) * to_small, empty_radius = dof_empty_radius(focus_z, p) * to_small;
    AoCamera cam;
    cam.near_z = near_z;
    cam.far_z = far_z;

    const Kernel kernel{view ? view->points : dof_shape_points(p.shape), view ? 0.0f : std::clamp(p.shape.rim, -1.0f, 1.0f), p.rings};

    // 1. 内部の画素ごとのぼけの半径 (縮小の画素)。手前は負
    std::vector<float> radius(img.pixels.size());
    for (std::size_t i = 0; i < img.pixels.size(); ++i) {
        if (depth[i] >= 1.0f) {
            radius[i] = empty_radius;
            continue;
        }
        const float z = ao_view_z(depth[i], cam);
        const float c = dof_coc(z, focus_z, p) * to_small;
        radius[i] = z < focus_z ? -c : c;
    }

    // 2. 縮小して分ける
    const int sw = dof_small_size(W, f), sh = dof_small_size(H, f);
    const int lw = dof_layer_size(sw), lh = dof_layer_size(sh);
    const float fw = static_cast<float>(W) / static_cast<float>(f), fh = static_cast<float>(H) / static_cast<float>(f);
    Layer far_layer(lw, lh), near_layer(lw, lh);
    HdrImage focus(lw, lh);
    const auto fold = [](int v, int size) { return v < size ? v : std::max(2 * size - 1 - v, 0); };
    for (int y = 0; y < lh; ++y) {
        for (int x = 0; x < lw; ++x) {
            Part far_part, near_part;
            Vec4 sharp{};
            for (int j = 0; j < f; ++j) {
                for (int i = 0; i < f; ++i) {
                    const int X = fold(x * f + i, W), Y = fold(y * f + j, H);
                    const float r = radius[static_cast<std::size_t>(Y) * static_cast<std::size_t>(W) + static_cast<std::size_t>(X)];
                    const float t = blur_weight(std::abs(r), p);
                    const Vec4& c = img.at(X, Y);
                    (r < 0.0f ? near_part : far_part).add(c, t, std::abs(r), p.favor_small);
                    sharp = add4(sharp, mul4(c, 1.0f - t));
                }
            }
            const float inv = 1.0f / static_cast<float>(f * f);
            far_part.store(far_layer, x, y, inv);
            near_part.store(near_layer, x, y, inv);
            focus.at(x, y) = mul4(sharp, inv);
        }
    }
    for (Pyramid* q : {&far_layer.color, &far_layer.data, &near_layer.color, &near_layer.data}) q->build();

    // 3. 奥のぼけと、手前の物を除いた絵 (色 × 重み と、x = 重み・y = 手前の物に隠れていない割合)
    HdrImage far_blur(lw, lh);
    Pyramid rest(lw, lh), rest_weight(lw, lh);
    for (int y = 0; y < lh; ++y) {
        for (int x = 0; x < lw; ++x) {
            const float cx = static_cast<float>(x) + 0.5f, cy = static_cast<float>(y) + 0.5f;
            // 自分の半径。奥の層がここに無ければ近くの値 (元の大きさで双線形に読むので、縁の 1 画素外も要る)
            float own = 0.0f;
            for (int l = 0; l < 3 && own <= 0.0f; ++l) own = layer_radius(far_layer.data.sample(cx, cy, static_cast<float>(l)));
            Vec4 out{};
            if (own > 0.0f) {
                // 円盤の中に色が全く無ければ集めない (何もない所は多い)
                const float level = std::log2(std::max(own, 1.0f));
                float any = 0.0f;
                for (int j = -1; j <= 1; ++j) {
                    for (int i = -1; i <= 1; ++i) {
                        any += far_layer.color.sample(dof_mirror(cx + static_cast<float>(i) * own, fw),
                                                      dof_mirror(cy + static_cast<float>(j) * own, fh), level).w;
                    }
                }
                if (any > 0.0f) {
                    const Gathered g = gather(far_layer, kernel, cx, cy, fw, fh, own, own, false);
                    const float fc = std::min(g.front_cover, 1.0f);
                    if (g.own_cover > kEpsilon) {
                        // 隠れていて分からない所 (ピントの合った物の裏など) は、見えている一番奥の物と同じとみなす。
                        // 自分も入れて引き伸ばすと、物の縁に近い小さな光の、元の位置だけが明るくなる
                        const float same = kHiddenSame * (g.own_cover - g.behind_cover);
                        const Vec4 fill = mul4(add4(mul4(g.own, kHiddenSame), mul4(g.behind, 1.0f - kHiddenSame)), 1.0f / (g.behind_cover + same));
                        const float seen = std::min(g.own_cover, 1.0f), scale = seen / g.own_cover;
                        const Vec4 rest_of = add4(mul4(g.own, scale), mul4(fill, 1.0f - seen));
                        out = add4(mul4(g.front, fc / std::max(g.front_cover, kEpsilon)), mul4(rest_of, 1.0f - fc));
                    } else if (g.front_cover > kEpsilon) {
                        out = mul4(g.front, 1.0f / g.front_cover);
                    }
                }
            }
            out = light_alpha(out, p.max_alpha);
            far_blur.at(x, y) = out;
            // 隠れた所を埋める絵: 奥にある物の方がありそうなので、ピントの合った所は軽く数える
            const float far_share = far_layer.data.base().at(x, y).x;
            const float focus_share = 1.0f - far_share - near_layer.data.base().at(x, y).x;
            rest.base().at(x, y) = add4(mul4(focus.at(x, y), kFocusFill), mul4(out, far_share));
            rest_weight.base().at(x, y) = {std::max(focus_share, 0.0f) * kFocusFill + far_share, 1.0f - near_layer.data.base().at(x, y).x, 0.0f, 0.0f};
        }
    }
    rest.build();
    rest_weight.build();

    // 4. 手前のぼけが届く範囲: タイルごとの最大 → 横 → 縦に広げる
    const int tw = (sw + kDofTile - 1) / kDofTile, th = (sh + kDofTile - 1) / kDofTile;
    const auto tile = [tw](int x, int y) { return static_cast<std::size_t>(y) * static_cast<std::size_t>(tw) + static_cast<std::size_t>(x); };
    std::vector<float> tiles(static_cast<std::size_t>(tw) * static_cast<std::size_t>(th), 0.0f), spread(tiles.size());
    for (int y = 0; y < sh; ++y) {
        for (int x = 0; x < sw; ++x) {
            float& t = tiles[tile(x / kDofTile, y / kDofTile)];
            t = std::max(t, layer_radius(near_layer.data.base().at(x, y)));
        }
    }
    const int span = static_cast<int>(std::ceil((max_radius + 1.0f) / static_cast<float>(kDofTile))) + 1;
    for (int pass = 0; pass < 2; ++pass) {
        for (int y = 0; y < th; ++y) {
            for (int x = 0; x < tw; ++x) {
                float m = 0.0f;
                for (int d = -span; d <= span; ++d) {
                    const int xs = pass == 0 ? x + d : x, ys = pass == 0 ? y : y + d;
                    if (xs < 0 || ys < 0 || xs >= tw || ys >= th) continue;
                    const float r = tiles[tile(xs, ys)];
                    if (r > 0.0f && r + 1.0f >= static_cast<float>((std::abs(d) - 1) * kDofTile)) m = std::max(m, r);
                }
                spread[tile(x, y)] = m;
            }
        }
        std::swap(tiles, spread);
    }

    // 元の大きさで双線形に読むので、縮小した大きさの 1 画素外まで作る (作らないと、画像の右端・下端で手前のぼけが薄くなる)
    HdrImage near_blur(lw, lh), near_cover(lw, lh);
    for (int y = 0; y < std::min(sh + 1, lh); ++y) {
        for (int x = 0; x < std::min(sw + 1, lw); ++x) {
            const float reach = tiles[tile(std::min(x, sw - 1) / kDofTile, std::min(y, sh - 1) / kDofTile)];
            if (reach <= 0.0f) continue;
            const Gathered g = gather(near_layer, kernel, static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, fw, fh, reach,
                                      layer_radius(near_layer.data.base().at(x, y)), true);
            // 手前の物に隠れて見えない分は、見えている所と同じとみなす (引き伸ばす)
            const float fs = 1.0f / std::max(g.front_cover, 1.0f);
            const float os = 1.0f / std::max({g.own_cover, 1.0f - g.blocked, kEpsilon});
            const float open = 1.0f - g.front_cover * fs;
            near_blur.at(x, y) = light_alpha(add4(mul4(g.front, fs), mul4(g.own, os * open)), p.max_alpha);
            near_cover.at(x, y).x = g.front_cover * fs + g.own_cover * os * open;
        }
    }

    // 5. 元の大きさで重ねる
    const float uw = static_cast<float>(lw * f), vh = static_cast<float>(lh * f);
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const float r = radius[static_cast<std::size_t>(y) * static_cast<std::size_t>(W) + static_cast<std::size_t>(x)];
            const float u = (static_cast<float>(x) + 0.5f) / uw, v = (static_cast<float>(y) + 0.5f) / vh;
            const float t = blur_weight(std::abs(r), p);
            Vec4 base = img.at(x, y);
            const float cover = sample_bilinear(near_cover, u, v).x;
            // 手前の物が自分の所を覆い切れず、裏が見えている割合。ぼけ始め (t < 1) の物の真ん中では 0 (覆っていない分は自分のくっきりした絵)
            const float bare = r < 0.0f ? dof_saturate((t - cover) / std::max(1.0f - cover, kEpsilon)) : 0.0f;
            if (t > 0.0f && r > 0.0f) {
                base = mix4(base, sample_bilinear(far_blur, u, v), t);
            } else if (bare > 0.0f) {
                // 手前のぼけた物の裏: 細かい段から順に、見つかった分だけ重ねる
                Vec4 fill{};
                float have = 0.0f;
                const float sx = u * static_cast<float>(lw), sy = v * static_cast<float>(lh);
                for (int l = 0; l < kDofMips && have < 0.99f; ++l) {
                    const Vec4 w = rest_weight.sample(sx, sy, static_cast<float>(l));
                    if (w.x <= kEpsilon) continue;
                    const float add = w.y * (1.0f - have);
                    fill = add4(fill, mul4(rest.sample(sx, sy, static_cast<float>(l)), add / w.x));
                    have += add;
                }
                if (have > kEpsilon) fill = mul4(fill, 1.0f / have);
                base = mix4(base, fill, bare);
            }
            const Vec4 n = sample_bilinear(near_blur, u, v);
            Vec4 out = add4(n, mul4(base, 1.0f - cover));
            out.w = std::min(out.w, p.max_alpha);
            img.at(x, y) = out;
        }
    }
}

}  // namespace text3d
