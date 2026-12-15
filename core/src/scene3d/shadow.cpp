#include "scene3d/shadow.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace scene3d {

namespace {

using text3d::Bounds;
using text3d::Mat4;
using text3d::Vec4;

constexpr float kPi = 3.14159265f;
constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kMaxConeHalfDeg = 80.0f;  // 透視のスライスの画角の半分の上限 (これより外は影なし)
constexpr float kPointTan = 1.05f;        // ポイントの面の画角 (90° より少し広げ、面の境のぼかしが隣へはみ出さないように)

std::array<Vec3, 8> corners(const Bounds& b) {
    return {Vec3{b.min.x, b.min.y, b.min.z}, Vec3{b.max.x, b.min.y, b.min.z}, Vec3{b.min.x, b.max.y, b.min.z},
            Vec3{b.max.x, b.max.y, b.min.z}, Vec3{b.min.x, b.min.y, b.max.z}, Vec3{b.max.x, b.min.y, b.max.z},
            Vec3{b.min.x, b.max.y, b.max.z}, Vec3{b.max.x, b.max.y, b.max.z}};
}

Vec3 xform(const Mat4& m, Vec3 p) {
    const Vec4 r = m * Vec4{p.x, p.y, p.z, 1.0f};
    return {r.x, r.y, r.z};
}

// 2 の 1/8 乗きざみで切り上げる (動いているときに範囲が少しずつ変わって影の縁がちらつかないように)
float quantize_up(float x) {
    if (!(x > 0.0f)) return x;
    return std::exp2(std::ceil(std::log2(x) * 8.0f) / 8.0f);
}

Mat4 ortho_proj(float cx, float cy, float width, float near_z, float far_z) {
    Mat4 m;
    m.m[0][0] = 2.0f / width;
    m.m[0][3] = -2.0f * cx / width;
    m.m[1][1] = -2.0f / width;  // y下 → クリップの y上
    m.m[1][3] = 2.0f * cy / width;
    m.m[2][2] = 1.0f / (far_z - near_z);
    m.m[2][3] = -near_z / (far_z - near_z);
    return m;
}

Mat4 persp_proj(float tan_half, float near_z, float far_z) {
    Mat4 m;
    m.m[0][0] = 1.0f / tan_half;
    m.m[1][1] = -1.0f / tan_half;
    m.m[2][2] = far_z / (far_z - near_z);
    m.m[2][3] = -far_z * near_z / (far_z - near_z);
    m.m[3][2] = 1.0f;
    m.m[3][3] = 0.0f;
    return m;
}

// 照らす向き forward のライトの視点 (eye から見る。画面の下の目安は +Y)
Mat4 light_view(Vec3 eye, Vec3 forward) { return text3d::look_at(eye, eye + forward, {0.0f, 1.0f, 0.0f}); }

// 点 p と外接直方体の間の距離 (中なら 0)
float box_distance(const Bounds& b, Vec3 p) {
    const float dx = std::max({b.min.x - p.x, 0.0f, p.x - b.max.x});
    const float dy = std::max({b.min.y - p.y, 0.0f, p.y - b.max.y});
    const float dz = std::max({b.min.z - p.z, 0.0f, p.z - b.max.z});
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// ---- 調べ方 ----
struct Projected {
    float u = 0.0f, v = 0.0f;
    float depth = 0.0f;  // 保存する値 (0〜1)
    float z = 0.0f;      // ライトからの奥行き (ワールド)
};

Projected project(const ShadowSlice& s, Vec3 p) {
    const Vec4 c = s.view_proj * Vec4{p.x, p.y, p.z, 1.0f};
    Projected r;
    const float w = s.ortho ? 1.0f : c.w;
    r.z = s.ortho ? xform(s.view, p).z : c.w;
    if (!(w > 1e-6f)) {
        r.depth = 2.0f;  // 後ろ (影なし)
        return r;
    }
    r.u = 0.5f + 0.5f * c.x / w;
    r.v = 0.5f - 0.5f * c.y / w;
    r.depth = c.z / w;
    return r;
}

float texel(const ShadowDepthMap& m, int x, int y) {
    x = std::clamp(x, 0, m.size - 1);
    y = std::clamp(y, 0, m.size - 1);
    return m.depth[static_cast<std::size_t>(y) * static_cast<std::size_t>(m.size) + static_cast<std::size_t>(x)];
}

// GPU の Gather (uv の周りの 2×2 画素) と SampleCmp (2×2 を比べて線形補間。LESS_EQUAL、端で止める)
void gather(const ShadowDepthMap& m, float u, float v, float out[4]) {
    const float tx = u * static_cast<float>(m.size) - 0.5f;
    const float ty = v * static_cast<float>(m.size) - 0.5f;
    const int x0 = static_cast<int>(std::floor(tx));
    const int y0 = static_cast<int>(std::floor(ty));
    out[0] = texel(m, x0, y0);
    out[1] = texel(m, x0 + 1, y0);
    out[2] = texel(m, x0, y0 + 1);
    out[3] = texel(m, x0 + 1, y0 + 1);
}

float compare_bilinear(const ShadowDepthMap& m, float u, float v, float ref) {
    const float tx = u * static_cast<float>(m.size) - 0.5f;
    const float ty = v * static_cast<float>(m.size) - 0.5f;
    const float fx = tx - std::floor(tx);
    const float fy = ty - std::floor(ty);
    float d[4];
    gather(m, u, v, d);
    const auto lit = [ref](float depth) { return ref <= depth ? 1.0f : 0.0f; };
    return (lit(d[0]) * (1.0f - fx) + lit(d[1]) * fx) * (1.0f - fy) + (lit(d[2]) * (1.0f - fx) + lit(d[3]) * fx) * fy;
}

// Vogel の円盤 (黄金角で並べた点)。i 番目 / n、rotation は 0〜1
void vogel(int i, int n, float rotation, float& x, float& y) {
    const float r = std::sqrt((static_cast<float>(i) + 0.5f) / static_cast<float>(n));
    const float a = static_cast<float>(i) * 2.39996323f + rotation * 2.0f * kPi;
    x = r * std::cos(a);
    y = r * std::sin(a);
}

}  // namespace

int shadow_resolution(int requested) {
    if (requested <= 1448) return 1024;
    if (requested <= 2896) return 2048;
    return 4096;
}

text3d::Bounds transform_bounds(const Bounds& b, const Mat4& m) {
    Bounds out{{kInf, kInf, kInf}, {-kInf, -kInf, -kInf}};
    for (const Vec3& c : corners(b)) {
        const Vec3 w = xform(m, c);
        out.min = {std::min(out.min.x, w.x), std::min(out.min.y, w.y), std::min(out.min.z, w.z)};
        out.max = {std::max(out.max.x, w.x), std::max(out.max.y, w.y), std::max(out.max.z, w.z)};
    }
    return out;
}

bool outside_clip(const Mat4& view_proj, const Bounds& b) {
    // 各面 (-w ≤ x ≤ w, -w ≤ y ≤ w, 0 ≤ z ≤ w) について、8 つの角が全部外か
    int out[6] = {0, 0, 0, 0, 0, 0};
    for (const Vec3& c : corners(b)) {
        const Vec4 p = view_proj * Vec4{c.x, c.y, c.z, 1.0f};
        out[0] += p.x > p.w ? 1 : 0;
        out[1] += p.x < -p.w ? 1 : 0;
        out[2] += p.y > p.w ? 1 : 0;
        out[3] += p.y < -p.w ? 1 : 0;
        out[4] += p.z < 0.0f ? 1 : 0;
        out[5] += p.z > p.w ? 1 : 0;
    }
    for (const int n : out) {
        if (n == 8) return true;
    }
    return false;
}

int point_face(Vec3 d) {
    const float ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
    if (ax >= ay && ax >= az) return d.x >= 0.0f ? 0 : 1;
    if (ay >= az) return d.y >= 0.0f ? 2 : 3;
    return d.z >= 0.0f ? 4 : 5;
}

float shadow_linear_depth(const ShadowSlice& s, float stored) {
    if (s.ortho) return s.near_z + stored * (s.far_z - s.near_z);
    return s.far_z * s.near_z / std::max(s.far_z - stored * (s.far_z - s.near_z), 1e-6f);
}

ShadowPlan plan_shadows(const LightRig& rig, const std::vector<Bounds>& casters, const Bounds& receivers, bool has_receivers,
                        int resolution) {
    ShadowPlan plan;
    plan.resolution = shadow_resolution(resolution);
    plan.first.assign(rig.lights.size(), -1);
    if (casters.empty() || !has_receivers) return plan;
    for (std::size_t li = 0; li < rig.lights.size(); ++li) {
        const ShadeLight& l = rig.lights[li];
        if (!l.shadows || l.type == LightType::Ambient) continue;
        ShadowSlice s;
        s.light = static_cast<int>(li);
        if (l.type == LightType::Directional) {
            // 正射影: 影を落とす物の範囲 (ライトから見た xy) にぴったり。奥行きは受ける物まで
            s.view = light_view({0.0f, 0.0f, 0.0f}, l.forward);
            float x0 = kInf, y0 = kInf, x1 = -kInf, y1 = -kInf, z0 = kInf, z1 = -kInf;
            for (const Bounds& b : casters) {
                for (const Vec3& c : corners(b)) {
                    const Vec3 v = xform(s.view, c);
                    x0 = std::min(x0, v.x);
                    x1 = std::max(x1, v.x);
                    y0 = std::min(y0, v.y);
                    y1 = std::max(y1, v.y);
                    z0 = std::min(z0, v.z);
                    z1 = std::max(z1, v.z);
                }
            }
            for (const Vec3& c : corners(receivers)) z1 = std::max(z1, xform(s.view, c).z);
            // 柔らかい影は物の外へ広がる (いちばん遠い受ける所で 光る所の大きさ × 距離) ので、その分も入れる
            const float spread = std::min(l.source_radius * std::max(z1 - z0, 0.0f), std::max(x1 - x0, y1 - y0) * 2.0f);
            x0 -= spread;
            y0 -= spread;
            x1 += spread;
            y1 += spread;
            const float size = std::max(x1 - x0, y1 - y0);
            // 縁のぼかしが範囲の外へ出ないよう少し広げ、きざみで切り上げる
            const float width = quantize_up(std::max(size * 1.04f + 2.0f, 1.0f));
            const float step = width / static_cast<float>(plan.resolution);
            const float cx = std::round((x0 + x1) * 0.5f / step) * step;
            const float cy = std::round((y0 + y1) * 0.5f / step) * step;
            const float margin = std::max((z1 - z0) * 0.01f, 1.0f);
            s.near_z = z0 - margin;
            s.far_z = z1 + margin;
            s.scale = width;
            s.ortho = true;
            s.view_proj = ortho_proj(cx, cy, width, s.near_z, s.far_z) * s.view;
            plan.first[li] = static_cast<int>(plan.slices.size());
            plan.slices.push_back(s);
            continue;
        }
        // 透視: ライトの場所から。奥はいちばん遠い物まで
        float far_z = 1.0f;
        float near_dist = kInf;
        for (const Bounds& b : casters) {
            near_dist = std::min(near_dist, box_distance(b, l.position));
            for (const Vec3& c : corners(b)) far_z = std::max(far_z, text3d::length(c - l.position));
        }
        for (const Vec3& c : corners(receivers)) far_z = std::max(far_z, text3d::length(c - l.position));
        far_z = far_z * 1.02f + 1.0f;
        // 近い面: 影を落とす物の手前。ライトが物の中にあるときは奥行きの精度を保てる範囲で小さく
        const float near_z = near_dist > 1.0f ? std::max(near_dist * 0.9f, 0.5f) : std::max(1.0f, far_z * 0.0005f);
        if (near_z >= far_z) continue;
        if (l.type == LightType::Point) {
            static const Vec3 kAxes[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
            plan.first[li] = static_cast<int>(plan.slices.size());
            for (int f = 0; f < 6; ++f) {
                ShadowSlice ps = s;
                ps.face = f;
                ps.view = light_view(l.position, kAxes[f]);
                ps.near_z = near_z;
                ps.far_z = far_z;
                ps.scale = 2.0f * kPointTan;
                ps.view_proj = persp_proj(kPointTan, near_z, far_z) * ps.view;
                ps.empty = std::all_of(casters.begin(), casters.end(),
                                       [&](const Bounds& b) { return outside_clip(ps.view_proj, b); });
                plan.slices.push_back(ps);
            }
            continue;
        }
        // スポット・エリア: 照らす向きに 1 枚。画角は光の広がり (エリアは前の半球) と、影を落とす物が入る角度の小さい方
        s.view = light_view(l.position, l.forward);
        const float cone_half = l.type == LightType::Spot
                                    ? std::acos(std::clamp(l.cos_outer, -1.0f, 1.0f)) * 180.0f / kPi
                                    : 90.0f;
        const float tan_max = std::tan(std::min(cone_half + 2.0f, kMaxConeHalfDeg) * kPi / 180.0f);
        float tan_need = 0.0f;
        bool behind = false;
        for (const Bounds& b : casters) {
            for (const Vec3& c : corners(b)) {
                const Vec3 v = xform(s.view, c);
                if (v.z <= near_z * 0.5f) {
                    behind = true;
                    continue;
                }
                tan_need = std::max({tan_need, std::fabs(v.x) / v.z, std::fabs(v.y) / v.z});
            }
        }
        // 柔らかい影の広がり (光る所の半径 ÷ 近い面の距離 の角度) も入れる
        tan_need += l.source_radius / near_z;
        float tan_half = behind ? tan_max : std::min(quantize_up(tan_need * 1.04f + 1e-4f), tan_max);
        if (!(tan_half > 0.0f)) continue;
        s.near_z = near_z;
        s.far_z = far_z;
        s.scale = 2.0f * tan_half;
        s.view_proj = persp_proj(tan_half, near_z, far_z) * s.view;
        if (std::all_of(casters.begin(), casters.end(), [&](const Bounds& b) { return outside_clip(s.view_proj, b); })) continue;
        plan.first[li] = static_cast<int>(plan.slices.size());
        plan.slices.push_back(s);
    }
    return plan;
}

void render_shadow_depth(const ShadowSlice& s, const std::vector<Vec3>& tris, int size, ShadowDepthMap& out) {
    out.size = size;
    out.depth.assign(static_cast<std::size_t>(size) * static_cast<std::size_t>(size), 1.0f);
    const float fs = static_cast<float>(size);
    for (std::size_t t = 0; t + 2 < tris.size(); t += 3) {
        float sx[3], sy[3], sz[3];
        bool ok = true;
        for (int k = 0; k < 3; ++k) {
            const Vec3& p = tris[t + static_cast<std::size_t>(k)];
            const Vec4 c = s.view_proj * Vec4{p.x, p.y, p.z, 1.0f};
            const float w = s.ortho ? 1.0f : c.w;
            if (!(w > 1e-6f)) {
                ok = false;
                break;
            }
            sx[k] = (0.5f + 0.5f * c.x / w) * fs;
            sy[k] = (0.5f - 0.5f * c.y / w) * fs;
            sz[k] = c.z / w;
        }
        if (!ok) continue;
        const float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
        if (std::fabs(area) < 1e-12f) continue;
        const int bx0 = std::max(0, static_cast<int>(std::floor(std::min({sx[0], sx[1], sx[2]}))));
        const int bx1 = std::min(size - 1, static_cast<int>(std::ceil(std::max({sx[0], sx[1], sx[2]}))));
        const int by0 = std::max(0, static_cast<int>(std::floor(std::min({sy[0], sy[1], sy[2]}))));
        const int by1 = std::min(size - 1, static_cast<int>(std::ceil(std::max({sy[0], sy[1], sy[2]}))));
        for (int y = by0; y <= by1; ++y) {
            for (int x = bx0; x <= bx1; ++x) {
                const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                const float w0 = ((sx[1] - px) * (sy[2] - py) - (sx[2] - px) * (sy[1] - py)) / area;
                const float w1 = ((sx[2] - px) * (sy[0] - py) - (sx[0] - px) * (sy[2] - py)) / area;
                const float w2 = 1.0f - w0 - w1;
                if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
                const float z = w0 * sz[0] + w1 * sz[1] + w2 * sz[2];
                if (z < 0.0f || z > 1.0f) continue;  // 奥行きで切る (D3D の DepthClip と同じ)
                float& d = out.depth[static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)];
                d = std::min(d, z);
            }
        }
    }
}

float shadow_noise(float px, float py) {
    const float a = 0.06711056f * px + 0.00583715f * py;
    const float b = 52.9829189f * (a - std::floor(a));
    return b - std::floor(b);
}

float shadow_visibility(const ShadowPlan& plan, const std::vector<ShadowDepthMap>& maps, const ShadeLight& light,
                        int light_index, Vec3 p, Vec3 n, float noise) {
    if (light_index < 0 || light_index >= static_cast<int>(plan.first.size())) return 1.0f;
    int si = plan.first[static_cast<std::size_t>(light_index)];
    if (si < 0) return 1.0f;
    Vec3 to_light = light.type == LightType::Directional ? -light.forward : light.position - p;
    if (light.type == LightType::Point) si += point_face(p - light.position);
    const ShadowSlice& s = plan.slices[static_cast<std::size_t>(si)];
    if (s.empty || static_cast<std::size_t>(si) >= maps.size()) return 1.0f;
    const ShadowDepthMap& map = maps[static_cast<std::size_t>(si)];
    const Vec3 L = text3d::normalize(to_light);
    const Vec3 nn = text3d::normalize(n);
    const float cos_t = dot(nn, L);
    if (cos_t <= 0.0f) return 1.0f;  // 光の方を向いていない (光は届かないので、影を調べなくてよい)
    const float tan_t = std::min(std::sqrt(std::max(1.0f - cos_t * cos_t, 0.0f)) / std::max(cos_t, 1e-3f), 10.0f);
    const float res = static_cast<float>(plan.resolution);
    const float z_here = s.ortho ? xform(s.view, p).z : (s.view_proj * Vec4{p.x, p.y, p.z, 1.0f}).w;
    if (!s.ortho && z_here <= 1e-4f) return 1.0f;
    const float px_world = (s.ortho ? s.scale : z_here * s.scale) / res;  // この点での 1 画素の大きさ (ワールド)
    // 自分の影 (ギザギザの縞) を避ける: 法線の向きと光の向きへ少しずらして調べる
    const Vec3 base = p + nn * px_world + L * (px_world * (1.0f + tan_t));
    const Projected q = project(s, base);
    if (q.depth > 1.0f || q.depth < 0.0f || q.u < 0.0f || q.u > 1.0f || q.v < 0.0f || q.v > 1.0f) return 1.0f;
    const float min_r = kShadowMinRadiusTexels / res, max_r = kShadowMaxRadius;
    float radius = min_r;
    int taps = kShadowHardTaps;
    if (light.source_radius > 0.0f) {
        // 1. 遮る物を探す (光る所と受ける点を結ぶ円錐が、いちばん近い面で広がる範囲)
        const float zr = q.z;
        float search = s.ortho ? light.source_radius * (zr - s.near_z) / s.scale
                               : light.source_radius * (zr - s.near_z) / (zr * s.near_z * s.scale);
        search = std::clamp(search, min_r, max_r);
        float sum = 0.0f;
        int count = 0;
        for (int i = 0; i < kShadowSearchTaps; ++i) {
            float ox, oy;
            vogel(i, kShadowSearchTaps, noise, ox, oy);
            float d[4];
            gather(map, q.u + ox * search, q.v + oy * search, d);
            for (const float di : d) {
                if (di < q.depth) {
                    sum += shadow_linear_depth(s, di);
                    ++count;
                }
            }
        }
        if (count == 0) return 1.0f;
        const float zb = sum / static_cast<float>(count);
        // 2. ぼけの幅 = 光る所の大きさ × (受ける所 − 遮る物) ÷ 遮る物
        const float pen = s.ortho ? (zr - zb) * light.source_radius / s.scale
                                  : light.source_radius * (zr - zb) / (std::max(zb, 1e-3f) * zr * s.scale);
        radius = std::clamp(pen, min_r, max_r);
        taps = kShadowSoftTaps;
    }
    // ぼかしが広いほど、傾いた面で自分の影にならないよう、光の方へずらす
    const float radius_world = radius * (s.ortho ? s.scale : q.z * s.scale);
    const Projected qr = project(s, base + L * (radius_world * tan_t * 0.5f));
    float lit = 0.0f;
    for (int i = 0; i < taps; ++i) {
        float ox, oy;
        vogel(i, taps, noise, ox, oy);
        lit += compare_bilinear(map, q.u + ox * radius, q.v + oy * radius, qr.depth);
    }
    return lit / static_cast<float>(taps);
}

}  // namespace scene3d
