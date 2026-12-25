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

// 透視: 奥行き 1 の面で、中心 (cx, cy)・幅 width の正方形が画像に写る
Mat4 persp_proj(float cx, float cy, float width, float near_z, float far_z) {
    Mat4 m;
    m.m[0][0] = 2.0f / width;
    m.m[0][2] = -2.0f * cx / width;
    m.m[1][1] = -2.0f / width;
    m.m[1][2] = 2.0f * cy / width;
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

// 点 p と外接直方体の、軸ごとの差の一番大きいもの (中なら 0)
float box_axis_distance(const Bounds& b, Vec3 p) {
    return std::max({b.min.x - p.x, p.x - b.max.x, b.min.y - p.y, p.y - b.max.y, b.min.z - p.z, p.z - b.max.z, 0.0f});
}

// 画像の面の範囲
struct Rect {
    float x0 = kInf, y0 = kInf, x1 = -kInf, y1 = -kInf;
    bool empty() const { return !(x0 <= x1 && y0 <= y1); }
    void add(float x, float y) {
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
    }
    void add(const Rect& r) {
        x0 = std::min(x0, r.x0);
        x1 = std::max(x1, r.x1);
        y0 = std::min(y0, r.y0);
        y1 = std::max(y1, r.y1);
    }
    Rect grown(float d) const { return {x0 - d, y0 - d, x1 + d, y1 + d}; }
    Rect within(const Rect& r) const {
        return {std::max(x0, r.x0), std::max(y0, r.y0), std::min(x1, r.x1), std::min(y1, r.y1)};
    }
    float extent() const { return std::max(x1 - x0, y1 - y0); }
};

// 平らな物 item の、ライト l から見て向こう側にある「受ける物」の部分 (外接直方体を面で切った角)。
// 面の上に光る所が掛かるときは片側と決められないので false (全体に影を落とすとみなす)
bool points_behind(const ShadeLight& l, const std::vector<ShadowItem>& items, std::size_t item, std::vector<Vec3>& out) {
    const ShadowItem& it = items[item];
    const float side = l.type == LightType::Directional ? -dot(it.normal, l.forward) : dot(it.normal, l.position - it.point);
    if (std::fabs(side) <= l.source_radius + 1e-3f) return false;
    const Vec3 n = side > 0.0f ? it.normal : -it.normal;
    out.clear();
    for (std::size_t r = 0; r < items.size(); ++r) {
        if (r == item || !items[r].receives) continue;
        const std::array<Vec3, 8> c = corners(items[r].bounds);
        const float slack = 0.05f + 1e-5f * text3d::length(items[r].bounds.max - items[r].bounds.min);
        std::array<float, 8> d{};
        for (std::size_t k = 0; k < 8; ++k) {
            d[k] = dot(n, c[k] - it.point) + slack;
            if (d[k] < 0.0f) out.push_back(c[k]);
        }
        for (std::size_t a = 0; a < 8; ++a) {  // corners の並びは、番号のビットが 1 つ違う角どうしが辺
            for (const std::size_t bit : {std::size_t{1}, std::size_t{2}, std::size_t{4}}) {
                const std::size_t b = a | bit;
                if (b == a || (d[a] < 0.0f) == (d[b] < 0.0f)) continue;
                out.push_back(c[a] + (c[b] - c[a]) * (d[a] / (d[a] - d[b])));
            }
        }
    }
    return true;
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

// 5×5 画素の三角の重み (SampleCmp 9 回にまとめる。Castaño 2013 "Shadow Mapping Summary")
float compare_tent(const ShadowDepthMap& m, float u, float v, float ref) {
    const float size = static_cast<float>(m.size);
    const float x = u * size, y = v * size;
    float bx = std::floor(x + 0.5f), by = std::floor(y + 0.5f);
    const float s = x + 0.5f - bx, t = y + 0.5f - by;
    bx -= 0.5f;
    by -= 0.5f;
    const float wx[3] = {4.0f - 3.0f * s, 7.0f, 1.0f + 3.0f * s}, wy[3] = {4.0f - 3.0f * t, 7.0f, 1.0f + 3.0f * t};
    const float ox[3] = {(3.0f - 2.0f * s) / wx[0] - 2.0f, (3.0f + s) / 7.0f, s / wx[2] + 2.0f};
    const float oy[3] = {(3.0f - 2.0f * t) / wy[0] - 2.0f, (3.0f + t) / 7.0f, t / wy[2] + 2.0f};
    float sum = 0.0f;
    for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 3; ++i) sum += wx[i] * wy[j] * compare_bilinear(m, (bx + ox[i]) / size, (by + oy[j]) / size, ref);
    }
    return sum / 144.0f;
}

int adaptive_taps(float wanted, int least, int most) {
    return static_cast<int>(std::clamp(wanted, static_cast<float>(least), static_cast<float>(most)));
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

ShadowItem make_shadow_item(const Bounds& local, const Mat4& world) {
    ShadowItem it;
    it.bounds = transform_bounds(local, world);
    const Vec3 size = local.max - local.min;
    const Vec3 origin = xform(world, local.min);
    const Vec3 ax = xform(world, {local.max.x, local.min.y, local.min.z}) - origin;
    const Vec3 ay = xform(world, {local.min.x, local.max.y, local.min.z}) - origin;
    const Vec3 az = xform(world, {local.min.x, local.min.y, local.max.z}) - origin;
    const float thin = 1e-5f * std::max({size.x, size.y, size.z});
    Vec3 n;
    if (size.z <= thin) n = cross(ax, ay);
    else if (size.y <= thin) n = cross(az, ax);
    else if (size.x <= thin) n = cross(ay, az);
    const float len = text3d::length(n);
    if (len > 1e-6f) {
        it.flat = true;
        it.point = origin;
        it.normal = n * (1.0f / len);
    }
    return it;
}

ShadowPlan plan_shadows(const LightRig& rig, const std::vector<ShadowItem>& items, int resolution, bool in_air) {
    ShadowPlan plan;
    plan.resolution = shadow_resolution(resolution);
    plan.first.assign(rig.lights.size(), -1);
    plan.item_slices.assign(items.size(), 0);
    if (std::none_of(items.begin(), items.end(), [](const ShadowItem& it) { return it.casts; }) ||
        (!in_air && std::none_of(items.begin(), items.end(), [](const ShadowItem& it) { return it.receives; }))) {
        return plan;
    }
    struct Caster {
        std::size_t item;
        std::vector<Vec3> behind;  // 平らな物: 影が落ちる先の角。空なら全体
        bool flat = false;         // 向こう側だけに影を落とす平らな物 (in_air のときだけ使う)
    };
    std::vector<Caster> casters;
    std::vector<Vec3> behind;
    // in_air: 平らな物の全体を入れるか、影が落ちる先だけ (無ければ入れない) にするかを決める。of: 外接直方体 → スライスの上の範囲
    const auto settle_flat = [&](const auto& of) {
        if (!in_air) return;
        Rect solid;
        for (const Caster& c : casters) {
            if (!c.flat) solid.add(of(items[c.item].bounds));
        }
        std::erase_if(casters, [&](Caster& c) {
            if (!c.flat) return false;
            Rect all = solid;
            all.add(of(items[c.item].bounds));
            if (!solid.empty() && all.extent() > solid.extent() * kShadowAirGrow) return c.behind.empty();
            c.behind.clear();
            return false;
        });
    };
    const auto add_slice = [&](const ShadowSlice& s) {
        const std::size_t si = plan.slices.size();
        plan.slices.push_back(s);
        if (s.empty || si >= 64) return;
        for (const Caster& c : casters) {
            if (!outside_clip(s.view_proj, items[c.item].bounds)) plan.item_slices[c.item] |= std::uint64_t{1} << si;
        }
    };
    for (std::size_t li = 0; li < rig.lights.size(); ++li) {
        const ShadeLight& l = rig.lights[li];
        if (!l.shadows || l.type == LightType::Ambient) continue;
        // このライトで影を落とす物。平らな物は、向こう側に受ける物があるときだけ
        casters.clear();
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (!items[i].casts) continue;
            behind.clear();
            const bool flat = items[i].flat && points_behind(l, items, i, behind);
            if (flat && behind.empty() && !in_air) continue;
            casters.push_back({i, behind, flat});
        }
        if (casters.empty()) continue;
        ShadowSlice s;
        s.light = static_cast<int>(li);
        if (l.type == LightType::Directional) {
            // 正射影: 影を落とす物の範囲 (ライトから見た xy) にぴったり。奥行きは受ける物まで
            s.view = light_view({0.0f, 0.0f, 0.0f}, l.forward);
            settle_flat([&](const Bounds& b) {
                Rect r;
                for (const Vec3& p : corners(b)) {
                    const Vec3 v = xform(s.view, p);
                    r.add(v.x, v.y);
                }
                return r;
            });
            float z0 = kInf, z1 = -kInf;
            for (const Caster& c : casters) {
                for (const Vec3& p : corners(items[c.item].bounds)) {
                    const float z = xform(s.view, p).z;
                    z0 = std::min(z0, z);
                    z1 = std::max(z1, z);
                }
            }
            for (const ShadowItem& it : items) {
                if (!it.receives) continue;
                for (const Vec3& p : corners(it.bounds)) z1 = std::max(z1, xform(s.view, p).z);
            }
            const float reach = l.source_radius * std::max(z1 - z0, 0.0f);  // いちばん遠い所でのぼけの半径
            Rect area;
            for (const Caster& c : casters) {
                Rect r, need;
                for (const Vec3& p : corners(items[c.item].bounds)) {
                    const Vec3 v = xform(s.view, p);
                    r.add(v.x, v.y);
                }
                for (const Vec3& p : c.behind) {
                    const Vec3 v = xform(s.view, p);
                    need.add(v.x, v.y);
                }
                if (!c.behind.empty()) r = r.within(need.grown(reach));
                if (!r.empty()) area.add(r);
            }
            if (area.empty()) continue;
            // 柔らかい影は物の外へ広がるので、その分も入れる
            area = area.grown(std::min(reach, area.extent() * 2.0f));
            // 縁のぼかしが範囲の外へ出ないよう少し広げ、きざみで切り上げる
            const float width = quantize_up(std::max(area.extent() * 1.04f + 2.0f, 1.0f));
            const float step = width / static_cast<float>(plan.resolution);
            const float cx = std::round((area.x0 + area.x1) * 0.5f / step) * step;
            const float cy = std::round((area.y0 + area.y1) * 0.5f / step) * step;
            const float margin = std::max((z1 - z0) * 0.01f, 1.0f);
            s.near_z = z0 - margin;
            s.far_z = z1 + margin;
            s.scale = width;
            s.ortho = true;
            s.view_proj = ortho_proj(cx, cy, width, s.near_z, s.far_z) * s.view;
            plan.first[li] = static_cast<int>(plan.slices.size());
            add_slice(s);
            continue;
        }
        if (l.type != LightType::Point) {
            // スポット・エリア: 奥行き 1 の面での範囲 (光の広がりの中だけ)。横や後ろへ回り込む物は光の広がりの全体
            const float half = l.type == LightType::Spot ? std::acos(std::clamp(l.cos_outer, -1.0f, 1.0f)) * 180.0f / kPi : 90.0f;
            const float t = std::tan(std::min(half + 2.0f, kMaxConeHalfDeg) * kPi / 180.0f);
            const text3d::Mat4 view = light_view(l.position, l.forward);
            settle_flat([&](const Bounds& b) {
                const Rect whole{-t, -t, t, t};
                Rect r;
                for (const Vec3& p : corners(b)) {
                    const Vec3 v = xform(view, p);
                    if (v.z <= 1.0f) return whole;
                    r.add(v.x / v.z, v.y / v.z);
                }
                return r.within(whole);
            });
            if (casters.empty()) continue;
        }
        // 透視: ライトの場所から。奥はいちばん遠い物まで
        float far_z = 1.0f;
        for (const Caster& c : casters) {
            for (const Vec3& p : corners(items[c.item].bounds)) far_z = std::max(far_z, text3d::length(p - l.position));
        }
        for (const ShadowItem& it : items) {
            if (!it.receives) continue;
            for (const Vec3& p : corners(it.bounds)) far_z = std::max(far_z, text3d::length(p - l.position));
        }
        far_z = far_z * 1.02f + 1.0f;
        // 近い面: 影を落とす物の手前 (nearest = 視線方向の奥行きの下限。まっすぐの距離で決めると、画面の端にある物が
        // 近い面で切れて影が消える)。ライトが物の中にあるときは奥行きの精度を保てる範囲で小さく
        const auto near_plane = [far_z](float nearest) {
            return nearest > 1.0f ? std::max(nearest * 0.9f, 0.5f) : std::max(1.0f, far_z * 0.0005f);
        };
        if (l.type == LightType::Point) {
            static const Vec3 kAxes[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
            // 面の奥行きは軸ごとの差の一番大きいもの
            float nearest = kInf;
            for (const Caster& c : casters) nearest = std::min(nearest, box_axis_distance(items[c.item].bounds, l.position));
            const float near_z = near_plane(nearest);
            if (near_z >= far_z) continue;
            plan.first[li] = static_cast<int>(plan.slices.size());
            for (int f = 0; f < 6; ++f) {
                ShadowSlice ps = s;
                ps.face = f;
                ps.view = light_view(l.position, kAxes[f]);
                ps.near_z = near_z;
                ps.far_z = far_z;
                ps.scale = 2.0f * kPointTan;
                ps.view_proj = persp_proj(0.0f, 0.0f, 2.0f * kPointTan, near_z, far_z) * ps.view;
                ps.empty = std::all_of(casters.begin(), casters.end(), [&](const Caster& c) {
                    return outside_clip(ps.view_proj, items[c.item].bounds);
                });
                add_slice(ps);
            }
            continue;
        }
        // スポット・エリア: 照らす向きに 1 枚。画角は光の広がり (エリアは前の半球) と、影を落とす物が入る範囲の狭い方
        s.view = light_view(l.position, l.forward);
        const float cone_half = l.type == LightType::Spot
                                    ? std::acos(std::clamp(l.cos_outer, -1.0f, 1.0f)) * 180.0f / kPi
                                    : 90.0f;
        const float tan_max = std::tan(std::min(cone_half + 2.0f, kMaxConeHalfDeg) * kPi / 180.0f);
        // 奥行きの下限: 角が全部前にあれば一番手前の角。ライトの横や後ろへ回り込む物は、画角の角の向きでの奥行き
        float nearest = kInf;
        for (const Caster& c : casters) {
            const Bounds& b = items[c.item].bounds;
            float z = kInf;
            for (const Vec3& p : corners(b)) z = std::min(z, xform(s.view, p).z);
            nearest = std::min(nearest, std::max(z, box_distance(b, l.position) / std::sqrt(1.0f + 2.0f * tan_max * tan_max)));
        }
        const float near_z = near_plane(nearest);
        if (near_z >= far_z) continue;
        const Rect whole{-tan_max, -tan_max, tan_max, tan_max};
        // 奥行き 1 の面での範囲。ライトの横や後ろへ回り込む点があれば全体
        const auto footprint = [&](const auto& points) {
            Rect r;
            for (const Vec3& p : points) {
                const Vec3 v = xform(s.view, p);
                if (v.z <= near_z * 0.5f) return whole;
                r.add(v.x / v.z, v.y / v.z);
            }
            return r;
        };
        const float reach = l.source_radius / near_z;  // 柔らかい影の広がり (光る所の半径 ÷ 近い面の距離)
        Rect area;
        for (const Caster& c : casters) {
            Rect r = footprint(corners(items[c.item].bounds));
            if (!c.behind.empty()) r = r.within(footprint(c.behind).grown(reach));
            if (!r.empty()) area.add(r);
        }
        if (area.empty()) continue;
        area = area.grown(reach).within(whole);
        if (area.empty()) continue;
        const float width = std::min(quantize_up(area.extent() * 1.04f + 2e-4f), 2.0f * tan_max);
        if (!(width > 0.0f)) continue;
        const float step = width / static_cast<float>(plan.resolution);
        const float room = std::max(tan_max - width * 0.5f, 0.0f);  // 光の広がりの外へはみ出さない
        const float cx = std::round(std::clamp((area.x0 + area.x1) * 0.5f, -room, room) / step) * step;
        const float cy = std::round(std::clamp((area.y0 + area.y1) * 0.5f, -room, room) / step) * step;
        s.near_z = near_z;
        s.far_z = far_z;
        s.scale = width;
        s.view_proj = persp_proj(cx, cy, width, near_z, far_z) * s.view;
        if (std::all_of(casters.begin(), casters.end(),
                        [&](const Caster& c) { return outside_clip(s.view_proj, items[c.item].bounds); })) {
            continue;
        }
        plan.first[li] = static_cast<int>(plan.slices.size());
        add_slice(s);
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
    if (light.source_radius <= 0.0f) return compare_tent(map, q.u, q.v, q.depth);
    // 1. 遮る物を探す (光る所と受ける点を結ぶ円錐が、いちばん近い面で広がる範囲)。点は中心ほど細かく置く (低い遮る物は
    //    中心の近くにしか写らないため)
    const float zr = q.z;
    float search = s.ortho ? light.source_radius * (zr - s.near_z) / s.scale
                           : light.source_radius * (zr - s.near_z) / (zr * s.near_z * s.scale);
    search = std::clamp(search, min_r, max_r);
    // 横に d (画像の幅 = 1) 離れた所で光を遮る物の、保存する値の上限 = 受ける所 − d × cone (円錐の縁。透視でも d に比例する)
    const float opening = std::clamp(light.source_radius / (s.ortho ? 1.0f : zr) * tan_t * kShadowConeSlope, kShadowCone, 1.0f);
    const float cone = opening * s.scale / light.source_radius *
                       (s.ortho ? 1.0f / (s.far_z - s.near_z) : s.far_z * s.near_z / (s.far_z - s.near_z));
    const int search_taps = adaptive_taps(search * res * kShadowSearchTapsPerTexel, kShadowSearchTaps, kShadowSearchTapsMax);
    float sum = 0.0f;
    int count = 0;
    for (int i = 0; i < search_taps; ++i) {
        float ox, oy;
        vogel(i, search_taps, noise, ox, oy);
        const float r = search * std::sqrt(ox * ox + oy * oy);  // 円盤の点 (半径の平方根) をもう一度掛けて中心へ寄せる
        const float limit = q.depth - cone * r * r / search;
        float d[4];
        gather(map, q.u + ox * r, q.v + oy * r, d);
        for (const float di : d) {
            if (di < limit) {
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
    if (pen <= min_r) return compare_tent(map, q.u, q.v, q.depth);
    const float radius = std::min(pen, max_r);
    const int taps = adaptive_taps(radius * res * kShadowSoftTapsPerTexel, kShadowSoftTaps, kShadowSoftTapsMax);
    float lit = 0.0f;
    for (int i = 0; i < taps; ++i) {
        float ox, oy;
        vogel(i, taps, noise, ox, oy);
        lit += compare_bilinear(map, q.u + ox * radius, q.v + oy * radius,
                                q.depth - cone * radius * std::sqrt(ox * ox + oy * oy));
    }
    return lit / static_cast<float>(taps);
}

}  // namespace scene3d
