#include "scene3d/deform.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <unordered_map>

#include "scene3d/shadow.hpp"
#include "text3d/parallel.hpp"

namespace scene3d {

using text3d::Bounds;
using text3d::Vec3;

namespace {
constexpr float kPi = 3.14159265358979f;

float axis_of(Vec3 p, int a) { return a == 0 ? p.x : (a == 1 ? p.y : p.z); }

Vec3 axis_vector(int a) { return a == 0 ? Vec3{1, 0, 0} : (a == 1 ? Vec3{0, 1, 0} : Vec3{0, 0, 1}); }

bool finite_all(const Deformer& d) {
    return std::isfinite(d.amount) && std::isfinite(d.direction) && std::isfinite(d.base) && std::isfinite(d.wavelength) &&
           std::isfinite(d.phase) && std::isfinite(d.axes.x) && std::isfinite(d.axes.y) && std::isfinite(d.axes.z) &&
           std::isfinite(d.offset.x) && std::isfinite(d.offset.y) && std::isfinite(d.offset.z) &&
           std::isfinite(d.range_lo.x + d.range_lo.y + d.range_lo.z + d.range_hi.x + d.range_hi.y + d.range_hi.z);
}

// 変形 1 つの範囲
Bounds own_range(const Deformer& d, const Bounds& rest) { return d.widened() ? text3d::grown(rest, d.range_lo, d.range_hi) : rest; }

// ノイズの DeformOp ↔ text3d の値 (置き場所は DeformOp の説明)
bool is_noise(const DeformOp& op) { return op.type == static_cast<int>(DeformType::Noise); }
text3d::NoiseField noise_field(const DeformOp& op) {
    text3d::NoiseField f;
    f.kind = op.base > 0.5f ? text3d::NoiseKind::Ridged : text3d::NoiseKind::Smooth;
    f.frequency = op.freq;
    f.offset = op.u;
    f.detail = static_cast<int>(op.hi);
    f.phase = op.phase;
    return f;
}
// 一番細かい段の模様の大きさ (px)
float finest_noise(float size, int detail) { return std::ldexp(size, 1 - std::clamp(detail, 1, text3d::kMaxNoiseDetail)); }

// fn(0) 〜 fn(count - 1) を、まとまりごとに並べて行う (頂点ごとの計算。少なければ 1 スレッドで)
template <class Fn>
void each_block(std::size_t count, Fn&& fn) {
    constexpr std::size_t kBlock = 4096;
    if (count <= kBlock) {
        for (std::size_t i = 0; i < count; ++i) fn(i);
        return;
    }
    text3d::parallel_for((count + kBlock - 1) / kBlock, [&](std::size_t b) {
        const std::size_t end = std::min(count, (b + 1) * kBlock);
        for (std::size_t i = b * kBlock; i < end; ++i) fn(i);
    });
}

int round_up_pow2(int n) {
    int p = 1;
    while (p < n) p <<= 1;
    return p;
}
}  // namespace

//---------------------------------------------------------------------
//	値
//---------------------------------------------------------------------
Deformer make_deformer(DeformType type) {
    Deformer d;
    d.type = type;
    d.axis = DeformAxis::X;
    switch (type) {
    case DeformType::Bend:
        d.amount = 90.0f;
        d.base = 50.0f;
        break;
    case DeformType::Twist:
        d.amount = 90.0f;
        d.base = 50.0f;
        break;
    case DeformType::Taper:
        d.amount = 50.0f;
        d.base = 0.0f;
        break;
    case DeformType::Wave:
        d.amount = 20.0f;
        d.base = 0.0f;
        d.wavelength = 200.0f;
        break;
    case DeformType::Noise:
        d.amount = 20.0f;
        d.base = 0.0f;
        d.wavelength = 150.0f;
        break;
    case DeformType::Boolean:
    case DeformType::Scatter:
        d.amount = 0.0f;
        break;
    }
    return d;
}

std::string next_deformer_id(std::span<const Deformer> list) {
    int n = 0;
    for (const Deformer& d : list) {
        if (d.id.size() < 2 || d.id[0] != 'd') continue;
        int v = 0;
        bool digits = true;
        for (std::size_t i = 1; i < d.id.size(); ++i) {
            const char c = d.id[i];
            if (c < '0' || c > '9' || v > 100000000) {
                digits = false;
                break;
            }
            v = v * 10 + (c - '0');
        }
        if (digits) n = std::max(n, v);
    }
    return "d" + std::to_string(n + 1);
}

const char* deform_type_label(DeformType type) {
    switch (type) {
    case DeformType::Bend: return "曲げ";
    case DeformType::Twist: return "ねじり";
    case DeformType::Taper: return "先細り";
    case DeformType::Wave: return "波打ち";
    case DeformType::Noise: return "ノイズ";
    case DeformType::Boolean: return "くり抜き・合体";
    case DeformType::Scatter: return "散布";
    }
    return "";
}

const char* deform_type_name(DeformType type) {
    switch (type) {
    case DeformType::Bend: return "bend";
    case DeformType::Twist: return "twist";
    case DeformType::Taper: return "taper";
    case DeformType::Wave: return "wave";
    case DeformType::Noise: return "noise";
    case DeformType::Boolean: return "boolean";
    case DeformType::Scatter: return "scatter";
    }
    return "bend";
}

bool deform_type_from_name(std::string_view name, DeformType& out) {
    for (int i = 0; i < kDeformTypeCount; ++i) {
        const auto t = static_cast<DeformType>(i);
        if (name == deform_type_name(t)) {
            out = t;
            return true;
        }
    }
    return false;
}

//---------------------------------------------------------------------
//	式 (deform.hlsl の apply_deform と同じ)
//---------------------------------------------------------------------
void deform_frame(DeformAxis axis, Vec3& u0, Vec3& v0) {
    switch (axis) {
    case DeformAxis::X:
        u0 = {0.0f, -1.0f, 0.0f};  // 上
        v0 = {0.0f, 0.0f, 1.0f};   // 奥
        break;
    case DeformAxis::Y:
        u0 = {1.0f, 0.0f, 0.0f};  // 右
        v0 = {0.0f, 0.0f, 1.0f};  // 奥
        break;
    case DeformAxis::Z:
        u0 = {0.0f, -1.0f, 0.0f};  // 上
        v0 = {1.0f, 0.0f, 0.0f};   // 右
        break;
    }
}

std::vector<DeformOp> resolve_deforms(std::span<const Deformer> list, const Bounds& rest) {
    std::vector<DeformOp> ops;
    for (const Deformer& d : list) {
        if (static_cast<int>(ops.size()) >= kMaxDeformers) break;
        if (!d.deforms() || !d.enabled || !finite_all(d)) continue;
        const Bounds range = own_range(d, rest);
        const Vec3 center = (range.min + range.max) * 0.5f;
        const int a = std::clamp(static_cast<int>(d.axis), 0, 2);
        DeformOp op;
        op.type = static_cast<int>(d.type);
        op.axis = axis_vector(a);
        Vec3 u0, v0;
        deform_frame(static_cast<DeformAxis>(a), u0, v0);
        const float phi = text3d::degrees_to_radians(d.direction);
        op.u = u0 * std::cos(phi) + v0 * std::sin(phi);
        op.v = v0 * std::cos(phi) - u0 * std::sin(phi);
        op.center = center;
        op.lo = axis_of(range.min, a) - axis_of(center, a);
        op.hi = axis_of(range.max, a) - axis_of(center, a);
        op.length = std::max(op.hi - op.lo, 1e-3f);
        op.base = op.lo + op.length * d.base / 100.0f;
        switch (d.type) {
        case DeformType::Bend:
        case DeformType::Twist: op.amount = text3d::degrees_to_radians(d.amount); break;
        case DeformType::Taper: op.amount = d.amount / 100.0f; break;
        case DeformType::Wave:
            op.amount = d.amount;
            op.freq = 2.0f * kPi / std::max(d.wavelength, 1.0f);
            op.phase = text3d::degrees_to_radians(d.phase);
            break;
        case DeformType::Noise: {
            op.axis = d.axes * (d.amount / 100.0f);
            op.freq = 1.0f / std::max(d.wavelength, 1.0f);
            op.u = d.offset * op.freq;
            op.v = {};
            op.lo = 0.0f;
            op.hi = static_cast<float>(std::clamp(d.detail, 1, text3d::kMaxNoiseDetail));
            op.base = d.noise == text3d::NoiseKind::Ridged ? 1.0f : 0.0f;
            op.phase = text3d::degrees_to_radians(std::fmod(d.phase, 360.0f));
            break;
        }
        case DeformType::Boolean:
        case DeformType::Scatter: continue;
        }
        ops.push_back(op);
    }
    return ops;
}

namespace {
// 曲げの内側 (中心の線から w、曲がり k = 1/半径)。1 - k w は軸の向きの縮み方で、弧の中心を越えると負 = 形が裏返る。
// 中心の手前 (kBendInner) からなめらかに縮めて、中心を越えないようにする (厚い形を強く曲げたときだけ効く。M2-42)
constexpr float kBendInner = 0.1f;
float bend_inner(float w, float k) {
    const float s = 1.0f - k * w;
    return s < kBendInner ? (1.0f - kBendInner * kBendInner / (2.0f * kBendInner - s)) / k : w;
}
}  // namespace

Vec3 apply_deform(const DeformOp& op, Vec3 p) {
    const Vec3 q = p - op.center;
    const float t = dot(q, op.axis);
    switch (static_cast<DeformType>(op.type)) {
    case DeformType::Bend: {
        const float w0 = dot(q, op.u);
        const float w = bend_inner(w0, op.amount / op.length);
        const float d = t - op.base;
        const float dc = std::clamp(d, op.lo - op.base, op.hi - op.base);
        const float th = op.amount * dc / op.length;
        const float sn = std::sin(th), cs = std::cos(th);
        // sin(θ)/θ と (1 - cos θ)/θ (θ が小さいときは級数。曲げ 0 度付近でも半径 L/θ を使わない)
        float s = 1.0f, vv = 0.5f * th;
        if (std::abs(th) > 1e-4f) {
            s = sn / th;
            vv = (1.0f - cs) / th;
        }
        const float e = d - dc;  // 範囲の外: 端の向きにまっすぐ
        const float along = op.base + dc * s - w * sn + e * cs;
        const float w2 = dc * vv + w * cs + e * sn;
        p = p + op.axis * (along - t) + op.u * (w2 - w0);
        break;
    }
    case DeformType::Twist: {
        const float th = op.amount * (t - op.base) / op.length;
        const float sn = std::sin(th), cs = std::cos(th);
        const float pu = dot(q, op.u), pv = dot(q, op.v);
        p = p + op.u * (pu * cs - pv * sn - pu) + op.v * (pu * sn + pv * cs - pv);
        break;
    }
    case DeformType::Taper: {
        const float s = std::max(1.0f - op.amount * std::abs(t - op.base) / op.length, 0.0f);
        const float pu = dot(q, op.u), pv = dot(q, op.v);
        p = p + (op.u * pu + op.v * pv) * (s - 1.0f);
        break;
    }
    case DeformType::Wave: {
        p = p + op.u * (op.amount * std::sin(op.freq * (t - op.base) + op.phase));
        break;
    }
    case DeformType::Noise: {
        const Vec3 n = text3d::vector_noise(noise_field(op), p);
        p = p + Vec3{op.axis.x * n.x, op.axis.y * n.y, op.axis.z * n.z};
        break;
    }
    case DeformType::Boolean:
    case DeformType::Scatter: break;
    }
    return p;
}

Vec3 deform_point(std::span<const DeformOp> ops, Vec3 p) {
    for (const DeformOp& op : ops) p = apply_deform(op, p);
    return p;
}

Vec3 deform_normal(std::span<const DeformOp> ops, Vec3 p, Vec3 n, float eps) {
    if (ops.empty()) return n;
    const Vec3 ref = std::abs(n.x) < 0.9f ? Vec3{1.0f, 0.0f, 0.0f} : Vec3{0.0f, 1.0f, 0.0f};
    const Vec3 t1 = text3d::normalize(cross(n, ref));
    const Vec3 t2 = cross(n, t1);  // cross(t1, t2) = n
    const Vec3 p0 = deform_point(ops, p);
    const Vec3 a = deform_point(ops, p + t1 * eps) - p0;
    const Vec3 b = deform_point(ops, p + t2 * eps) - p0;
    const Vec3 c = cross(a, b);
    const float len = text3d::length(c);
    if (!(len > 1e-12f)) return n;
    return c * (1.0f / len);
}

Bounds deform_range(std::span<const Deformer> list, const Bounds& rest) {
    Bounds out = rest;
    for (const Deformer& d : list) {
        if (!d.enabled || !d.widened() || !finite_all(d)) continue;
        const Bounds b = own_range(d, rest);
        out.min = {std::min(out.min.x, b.min.x), std::min(out.min.y, b.min.y), std::min(out.min.z, b.min.z)};
        out.max = {std::max(out.max.x, b.max.x), std::max(out.max.y, b.max.y), std::max(out.max.z, b.max.z)};
    }
    return out;
}

float deform_epsilon(std::span<const DeformOp> ops, const Bounds& rest) {
    const Vec3 s = rest.max - rest.min;
    float eps = std::max(s.x, std::max(s.y, s.z)) * 1e-3f;
    for (const DeformOp& op : ops) {
        if (is_noise(op)) eps = std::min(eps, finest_noise(1.0f / op.freq, static_cast<int>(op.hi)) / 32.0f);
    }
    return std::max(eps, 1e-3f);
}

Bounds deformed_bounds(std::span<const DeformOp> ops, const Bounds& box) {
    if (ops.empty()) return box;
    constexpr int kN = 16;
    Bounds out{{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()},
               {std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
                std::numeric_limits<float>::lowest()}};
    const auto add = [&](Vec3 p) {
        // ノイズは値の上限の分を後で足す (面の上の点を全部計算すると重く、格子の間の山も拾えない)
        Vec3 q = p;
        for (const DeformOp& op : ops) {
            if (!is_noise(op)) q = apply_deform(op, q);
        }
        out.min = {std::min(out.min.x, q.x), std::min(out.min.y, q.y), std::min(out.min.z, q.z)};
        out.max = {std::max(out.max.x, q.x), std::max(out.max.y, q.y), std::max(out.max.z, q.z)};
    };
    const Vec3 lo = box.min, hi = box.max;
    const auto mix = [](float a, float b, int i) { return a + (b - a) * static_cast<float>(i) / kN; };
    // 6 つの面の上の格子
    for (int i = 0; i <= kN; ++i) {
        for (int j = 0; j <= kN; ++j) {
            const float x = mix(lo.x, hi.x, i), y = mix(lo.y, hi.y, j);
            add({x, y, lo.z});
            add({x, y, hi.z});
            const float z = mix(lo.z, hi.z, j);
            add({x, lo.y, z});
            add({x, hi.y, z});
            const float y2 = mix(lo.y, hi.y, i);
            add({lo.x, y2, z});
            add({hi.x, y2, z});
        }
    }
    // 格子の間で出る分 (曲げの弧のふくらみ・短い波の山) を足す
    float pad = 0.0f;
    for (const DeformOp& op : ops) {
        if (op.type == static_cast<int>(DeformType::Wave)) pad += std::abs(op.amount);
        if (is_noise(op)) {
            pad += std::max(std::abs(op.axis.x), std::max(std::abs(op.axis.y), std::abs(op.axis.z))) *
                   text3d::noise_limit(noise_field(op));
        }
    }
    const Vec3 s = out.max - out.min;
    pad += std::max(s.x, std::max(s.y, s.z)) * 0.02f;
    out.min = out.min - Vec3{pad, pad, pad};
    out.max = out.max + Vec3{pad, pad, pad};
    return out;
}

namespace {
Vec3 transformed(const text3d::Mat4& m, Vec3 p) {
    const text3d::Vec4 q = m * text3d::Vec4{p.x, p.y, p.z, 1.0f};
    return {q.x, q.y, q.z};
}
}  // namespace

Vec3 DrawDeform::point(Vec3 p) const {
    if (ops.empty()) return p;
    if (!in_group) return deform_point(ops, p);
    return transformed(from, deform_point(ops, transformed(to, p)));
}

void DrawDeform::vertex(Vec3& p, Vec3& n) const {
    if (ops.empty()) return;
    // 行列 a で移した点の法線は、a の逆行列 (b) を転置したもので移る
    const auto turned = [](const text3d::Mat4& b, Vec3 v) {
        return text3d::normalize(Vec3{b.m[0][0] * v.x + b.m[1][0] * v.y + b.m[2][0] * v.z, b.m[0][1] * v.x + b.m[1][1] * v.y + b.m[2][1] * v.z,
                                      b.m[0][2] * v.x + b.m[1][2] * v.y + b.m[2][2] * v.z});
    };
    const Vec3 at = in_group ? transformed(to, p) : p;
    n = deform_normal(ops, at, in_group ? turned(from, n) : text3d::normalize(n), eps);
    if (in_group) n = turned(to, n);
    p = point(p);
}

void DrawDeform::move(text3d::TriangleList& list) const {
    if (ops.empty()) return;
    each_block(list.size(), [&](std::size_t i) { list[i].pos = point(list[i].pos); });
}

Bounds DrawDeform::box(const Bounds& shape_box) const {
    if (ops.empty()) return shape_box;
    return deformed_bounds(ops, in_group ? transform_bounds(shape_box, to) : shape_box);
}

Bounds DrawDeform::shape_box(const Bounds& shape_box) const {
    const Bounds b = box(shape_box);
    return in_group && !ops.empty() ? transform_bounds(b, from) : b;
}

Bounds DrawDeform::cull_box(const Bounds& rest) const {
    Bounds b = shape_box(rest);
    if (ops.empty()) return b;
    // はみ出す量は、乱数で作った 1 万通りの強い変形で、1 つなら大きさの 1%、2〜8 つ重ねて 57% まで (tests の「省くときの箱」)
    const Vec3 s = b.max - b.min;
    const float pad = std::max(s.x, std::max(s.y, s.z)) * (ops.size() == 1 ? 0.05f : 0.75f);
    b.min = b.min - Vec3{pad, pad, pad};
    b.max = b.max + Vec3{pad, pad, pad};
    return b;
}

//---------------------------------------------------------------------
//	形を切る
//---------------------------------------------------------------------
SlicePlan slice_plan(std::span<const Deformer> list, const Bounds& rest, bool draft) {
    SlicePlan plan;
    plan.bounds = deform_range(list, rest);  // 範囲の違う変形を重ねたら、全部を囲む箱を、一番細かい変形に合わせて切る
    int used = 0;
    for (const Deformer& d : list) {
        if (used >= kMaxDeformers) break;
        if (!d.deforms() || !d.enabled || !finite_all(d)) continue;
        ++used;
        if (d.type == DeformType::Noise) {
            // 一番細かい模様を 3.5 (粗い形は 1.75) 以上に割る長さ。√2 の累乗に丸める
            const float edge = finest_noise(std::max(d.wavelength, 1.0f), d.detail) / (draft ? 1.75f : 3.5f);
            const float rounded = std::exp2(std::floor(std::log2(edge) * 2.0f) / 2.0f);
            plan.max_edge = plan.max_edge > 0.0f ? std::min(plan.max_edge, rounded) : rounded;
            plan.max_triangles = draft ? kDraftNoiseTriangles : kNoiseTriangles;
            continue;
        }
        const int a = std::clamp(static_cast<int>(d.axis), 0, 2);
        const Bounds range = own_range(d, rest);
        const float len = axis_of(range.max, a) - axis_of(range.min, a);
        if (!(len > 1e-3f)) continue;
        int n = draft ? kDraftSliceCount : kSliceCount;
        if (d.type == DeformType::Wave) {
            // 1 波長を 12 区間 (粗い形は 4 区間)
            const float per = draft ? 4.0f : 12.0f;
            const float need = std::ceil(len / std::max(d.wavelength, 1.0f) * per);
            if (need > static_cast<float>(n)) n = static_cast<int>(std::min(need, static_cast<float>(kMaxSliceCount)));
        }
        if (const float all = axis_of(plan.bounds.max, a) - axis_of(plan.bounds.min, a); all > len) {
            n = static_cast<int>(std::min(std::ceil(static_cast<float>(n) * all / len), static_cast<float>(kMaxSliceCount)));
        }
        n = std::min(round_up_pow2(n), draft ? kMaxSliceCount / 4 : kMaxSliceCount);
        plan.count[static_cast<std::size_t>(a)] = std::max(plan.count[static_cast<std::size_t>(a)], n);
    }
    return plan;
}

void append_slice_key(std::string& key, const SlicePlan& plan) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "|cut:%d,%d,%d", plan.count[0], plan.count[1], plan.count[2]);
    key += buf;
    if (plan.max_edge > 0.0f) {
        std::snprintf(buf, sizeof(buf), ",e%g,%d", static_cast<double>(plan.max_edge), plan.max_triangles);
        key += buf;
    }
}

namespace {
using text3d::MeshVertex;
using text3d::TriangleList;

// 軸 a に垂直な面 P_k = lo + step × k (k = 1 … count - 1)
struct Planes {
    int a = 0;
    float lo = 0.0f;
    float step = 1.0f;
    int count = 0;
    float at(int k) const { return lo + step * static_cast<float>(k); }
    // ta < P_k < tb の k の範囲 [k0, k1] (無ければ k0 > k1)
    void between(float ta, float tb, int& k0, int& k1) const {
        if (!(ta < tb)) {
            k0 = 1;
            k1 = 0;
            return;
        }
        int k = static_cast<int>(std::floor((ta - lo) / step)) + 1;
        k = std::clamp(k, 1, count);
        while (k > 1 && at(k - 1) > ta) --k;
        while (k < count && !(at(k) > ta)) ++k;
        int j = static_cast<int>(std::ceil((tb - lo) / step)) - 1;
        j = std::clamp(j, 0, count - 1);
        while (j < count - 1 && at(j + 1) < tb) ++j;
        while (j >= 1 && !(at(j) < tb)) --j;
        k0 = k;
        k1 = std::min(j, count - 1);
        if (k0 > count - 1) k1 = k0 - 1;
    }
};

MeshVertex lerp_vertex(const MeshVertex& a, const MeshVertex& b, float s) {
    MeshVertex v = a;
    v.pos = a.pos + (b.pos - a.pos) * s;
    v.normal = text3d::normalize(a.normal + (b.normal - a.normal) * s);
    v.color.r = a.color.r + (b.color.r - a.color.r) * s;
    v.color.g = a.color.g + (b.color.g - a.color.g) * s;
    v.color.b = a.color.b + (b.color.b - a.color.b) * s;
    v.color.a = a.color.a + (b.color.a - a.color.a) * s;
    v.rest = a.rest + (b.rest - a.rest) * s;
    v.uv = a.uv + (b.uv - a.uv) * s;
    return v;
}

// 辺 (a, b) を面 P で切った点。どちらの三角形から呼んでも同じ値になるよう、t の小さい端から測る
MeshVertex cut_vertex(const MeshVertex& a, const MeshVertex& b, const Planes& pl, int k) {
    const float ta = axis_of(a.pos, pl.a), tb = axis_of(b.pos, pl.a);
    const MeshVertex& lo = ta < tb ? a : b;
    const MeshVertex& hi = ta < tb ? b : a;
    const float tl = std::min(ta, tb), th = std::max(ta, tb);
    const float s = (pl.at(k) - tl) / (th - tl);
    MeshVertex v = lerp_vertex(lo, hi, s);
    // 面の上にそろえる (丸めの誤差で隣の区間へはみ出さない)
    if (pl.a == 0) v.pos.x = pl.at(k);
    if (pl.a == 1) v.pos.y = pl.at(k);
    if (pl.a == 2) v.pos.z = pl.at(k);
    // 面の種類などは呼んだ三角形のもの
    const MeshVertex& own = a;
    v.face = own.face;
    v.glyph_lo_x = own.glyph_lo_x;
    v.glyph_lo_y = own.glyph_lo_y;
    v.glyph_hi_x = own.glyph_hi_x;
    v.glyph_hi_y = own.glyph_hi_y;
    v.letter = own.letter;
    return v;
}

// 多角形の点: 元の頂点 (vertex >= 0) か、辺 (from → to) を面 k で切った点
struct PolyPoint {
    int vertex = -1;
    int from = 0, to = 0, k = 0;
};

// 三角形 t[0..2] を、区間ごとの多角形に分けて fn(poly, n) を呼ぶ (三角形の向きのまま)。切らなくてよければ false
template <class Fn>
bool split_triangle(const float t[3], const Planes& pl, Fn&& fn) {
    const float tmin = std::min(t[0], std::min(t[1], t[2]));
    const float tmax = std::max(t[0], std::max(t[1], t[2]));
    int ka, kb;
    pl.between(tmin, tmax, ka, kb);
    if (ka > kb) return false;
    PolyPoint poly[8];
    for (int j = ka - 1; j <= kb; ++j) {
        const bool has_low = j >= ka, has_high = j + 1 <= kb;
        const float low = has_low ? pl.at(j) : -std::numeric_limits<float>::infinity();
        const float high = has_high ? pl.at(j + 1) : std::numeric_limits<float>::infinity();
        int n = 0;
        for (int i = 0; i < 3; ++i) {
            const int nx = (i + 1) % 3;
            if (t[i] >= low && t[i] <= high) poly[n++] = {i, 0, 0, 0};
            const auto crosses = [&](int k) {
                const float p = pl.at(k);
                return (t[i] < p && p < t[nx]) || (t[nx] < p && p < t[i]);
            };
            const bool c_low = has_low && crosses(j), c_high = has_high && crosses(j + 1);
            if (t[i] < t[nx]) {
                if (c_low) poly[n++] = {-1, i, nx, j};
                if (c_high) poly[n++] = {-1, i, nx, j + 1};
            } else {
                if (c_high) poly[n++] = {-1, i, nx, j + 1};
                if (c_low) poly[n++] = {-1, i, nx, j};
            }
        }
        if (n >= 3) fn(poly, n);
    }
    return true;
}

void slice_list(const TriangleList& in, const Planes& pl, TriangleList& out) {
    out.clear();
    out.reserve(in.size() + in.size() / 2);
    for (std::size_t i = 0; i + 2 < in.size(); i += 3) {
        const MeshVertex* tri = &in[i];
        const float t[3] = {axis_of(tri[0].pos, pl.a), axis_of(tri[1].pos, pl.a), axis_of(tri[2].pos, pl.a)};
        const bool split = split_triangle(t, pl, [&](const PolyPoint* poly, int n) {
            MeshVertex vs[8];
            for (int m = 0; m < n; ++m) {
                const PolyPoint& q = poly[m];
                vs[m] = q.vertex >= 0 ? tri[q.vertex] : cut_vertex(tri[q.from], tri[q.to], pl, q.k);
            }
            for (int m = 1; m + 1 < n; ++m) {
                out.push_back(vs[0]);
                out.push_back(vs[m]);
                out.push_back(vs[m + 1]);
            }
        });
        if (!split) out.insert(out.end(), tri, tri + 3);
    }
}

void slice_indexed(TriangleList& verts, std::vector<std::uint32_t>& indices, const Planes& pl) {
    std::vector<std::uint32_t> out;
    out.reserve(indices.size() + indices.size() / 2);
    // 辺 (小さい番号, 大きい番号) → 切った点の最初の番号 (t の小さい端から面の順)
    std::unordered_map<std::uint64_t, std::uint32_t> cuts;
    const auto cut_index = [&](std::uint32_t ia, std::uint32_t ib, int k) -> std::uint32_t {
        const std::uint32_t lo = std::min(ia, ib), hi = std::max(ia, ib);
        const std::uint64_t key = (static_cast<std::uint64_t>(lo) << 32) | hi;
        const float ta = axis_of(verts[lo].pos, pl.a), tb = axis_of(verts[hi].pos, pl.a);
        const std::uint32_t low_end = ta < tb ? lo : hi, high_end = ta < tb ? hi : lo;
        int k0, k1;
        pl.between(std::min(ta, tb), std::max(ta, tb), k0, k1);
        auto it = cuts.find(key);
        if (it == cuts.end()) {
            const auto first = static_cast<std::uint32_t>(verts.size());
            for (int kk = k0; kk <= k1; ++kk) {
                const MeshVertex v = cut_vertex(verts[low_end], verts[high_end], pl, kk);
                verts.push_back(v);
            }
            it = cuts.emplace(key, first).first;
        }
        return it->second + static_cast<std::uint32_t>(k - k0);
    };
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const std::uint32_t id[3] = {indices[i], indices[i + 1], indices[i + 2]};
        const float t[3] = {axis_of(verts[id[0]].pos, pl.a), axis_of(verts[id[1]].pos, pl.a),
                            axis_of(verts[id[2]].pos, pl.a)};
        const bool split = split_triangle(t, pl, [&](const PolyPoint* poly, int n) {
            std::uint32_t vs[8];
            for (int m = 0; m < n; ++m) {
                const PolyPoint& q = poly[m];
                vs[m] = q.vertex >= 0 ? id[q.vertex] : cut_index(id[q.from], id[q.to], q.k);
            }
            for (int m = 1; m + 1 < n; ++m) {
                out.push_back(vs[0]);
                out.push_back(vs[m]);
                out.push_back(vs[m + 1]);
            }
        });
        if (!split) out.insert(out.end(), id, id + 3);
    }
    indices = std::move(out);
}

// 辺の真ん中の点。隣の三角形からどちら向きに呼んでも同じ位置になる
MeshVertex middle_vertex(const MeshVertex& a, const MeshVertex& b) {
    MeshVertex v = lerp_vertex(a, b, 0.5f);
    v.pos = (a.pos + b.pos) * 0.5f;
    return v;
}

// 長い辺のある三角形を、辺が limit より短くなるまで割る。
// 辺は長さだけで決まる 2 の累乗個に等分する (真ん中で割ることの繰り返しなので、どちらの三角形から割っても同じ点になる) ので、
// 隣の三角形と割れ方がそろい、すき間ができない。細長い三角形は長い向きにだけ並べて割る (三角形の数を増やさない)
class EdgeSplitter {
public:
    // verts: 点を足していく並び。出来た三角形は out へ (点の番号 3 つずつ)
    EdgeSplitter(TriangleList& verts, std::vector<std::uint32_t>& out, float limit) : verts_(verts), out_(out), limit_(limit) {}

    int pieces(Vec3 a, Vec3 b) const {
        const float r = text3d::length(a - b) / limit_;
        int n = 1;
        while (static_cast<float>(n) < r && n < 4096) n *= 2;
        return n;
    }
    // a から b へ n 等分した点の番号を points[0..n] に入れる。両端は a・b
    void divide(std::uint32_t a, std::uint32_t b, int n, std::uint32_t* points) {
        points[0] = a;
        points[n] = b;
        for (int step = n; step > 1; step /= 2) {
            for (int i = 0; i < n; i += step) points[i + step / 2] = middle(points[i], points[i + step]);
        }
    }
    // 三角形の 3 辺 (それぞれ始めの角から次の角へ、divide で割った点の並び) を渡す
    void fill(const std::uint32_t* ab, int n_ab, const std::uint32_t* bc, int n_bc, const std::uint32_t* ca, int n_ca) {
        const Side sides[3] = {{ab, 1, n_ab}, {bc, 1, n_bc}, {ca, 1, n_ca}};
        fill(sides);
    }

private:
    // 辺の点の並び。i 番目 = p[i * step]
    struct Side {
        const std::uint32_t* p = nullptr;
        int step = 1;
        int n = 1;
        std::uint32_t operator[](int i) const { return p[i * step]; }
        Side reversed() const { return {p + n * step, -step, n}; }
        Side half(int k) const { return {p + k * (n / 2) * step, step, n / 2}; }
    };
    std::uint32_t middle(std::uint32_t a, std::uint32_t b) {
        const MeshVertex v = middle_vertex(verts_[a], verts_[b]);
        verts_.push_back(v);
        return static_cast<std::uint32_t>(verts_.size() - 1);
    }
    void emit(std::uint32_t a, std::uint32_t b, std::uint32_t c) { out_.insert(out_.end(), {a, b, c}); }
    float length_of(const Side& s) const { return text3d::length(verts_[s[0]].pos - verts_[s[s.n]].pos); }

    void fill(const Side (&s)[3]) {
        const int most = std::max(s[0].n, std::max(s[1].n, s[2].n));
        if (most == 1) {
            emit(s[0][0], s[1][0], s[2][0]);
            return;
        }
        const int longest = (s[0].n == most ? 1 : 0) + (s[1].n == most ? 1 : 0) + (s[2].n == most ? 1 : 0);
        if (longest == 1) {
            // 1 本だけ細かい辺: 真ん中と向かいの角を結んで 2 つに分ける
            const int e = s[0].n == most ? 0 : (s[1].n == most ? 1 : 2);
            const Side &split = s[e], &next = s[(e + 1) % 3], &last = s[(e + 2) % 3];
            const std::uint32_t mid = split[most / 2], corner = last[0];
            const int n = pieces(verts_[mid].pos, verts_[corner].pos);
            std::vector<std::uint32_t> cut(static_cast<std::size_t>(n) + 1);
            divide(mid, corner, n, cut.data());
            const Side to_corner{cut.data(), 1, n};
            const Side first[3] = {split.half(0), to_corner, last};
            const Side second[3] = {split.half(1), next, to_corner.reversed()};
            fill(first);
            fill(second);
            return;
        }
        // 同じ細かさの 2 辺の間を、底辺 (残りの辺) と平行な段で割る。底辺 = 一番粗い (同じなら短い) 辺
        int base = 0;
        for (int e = 1; e < 3; ++e) {
            if (s[e].n < s[base].n || (s[e].n == s[base].n && length_of(s[e]) < length_of(s[base]))) base = e;
        }
        const Side bottom = s[base], right = s[(base + 1) % 3].reversed(), left = s[(base + 2) % 3];
        // left: 頂点 → 底辺の始め、right: 頂点 → 底辺の終わり
        std::vector<std::uint32_t> upper{left[0]}, lower;
        for (int k = 1; k <= most; ++k) {
            if (k == most) {
                lower.resize(static_cast<std::size_t>(bottom.n) + 1);
                for (int i = 0; i <= bottom.n; ++i) lower[static_cast<std::size_t>(i)] = bottom[i];
            } else {
                const int n = pieces(verts_[left[k]].pos, verts_[right[k]].pos);
                lower.resize(static_cast<std::size_t>(n) + 1);
                divide(left[k], right[k], n, lower.data());
            }
            // 段の間を縫う (端からの割合が小さい方を先に進める)
            const std::size_t nu = upper.size() - 1, nl = lower.size() - 1;
            std::size_t u = 0, l = 0;
            while (u < nu || l < nl) {
                if (l < nl && (u == nu || (l + 1) * nu <= (u + 1) * nl)) {
                    emit(upper[u], lower[l], lower[l + 1]);
                    ++l;
                } else {
                    emit(upper[u], lower[l], upper[u + 1]);
                    ++u;
                }
            }
            std::swap(upper, lower);
        }
    }

    TriangleList& verts_;
    std::vector<std::uint32_t>& out_;
    float limit_;
};

void split_edges_list(TriangleList& list, float limit) {
    TriangleList out;
    out.reserve(list.size() * 2);
    TriangleList verts;
    std::vector<std::uint32_t> tris;
    EdgeSplitter split(verts, tris, limit);
    std::vector<std::uint32_t> sides[3];
    for (std::size_t i = 0; i + 2 < list.size(); i += 3) {
        const MeshVertex* t = &list[i];
        const int n[3] = {split.pieces(t[0].pos, t[1].pos), split.pieces(t[1].pos, t[2].pos), split.pieces(t[2].pos, t[0].pos)};
        if (n[0] == 1 && n[1] == 1 && n[2] == 1) {
            out.insert(out.end(), t, t + 3);
            continue;
        }
        verts.assign(t, t + 3);
        tris.clear();
        for (std::uint32_t k = 0; k < 3; ++k) {
            sides[k].resize(static_cast<std::size_t>(n[k]) + 1);
            split.divide(k, (k + 1) % 3, n[k], sides[k].data());
        }
        split.fill(sides[0].data(), n[0], sides[1].data(), n[1], sides[2].data(), n[2]);
        for (const std::uint32_t v : tris) out.push_back(verts[v]);
    }
    list = std::move(out);
}

void split_edges_indexed(TriangleList& verts, std::vector<std::uint32_t>& indices, float limit) {
    std::vector<std::uint32_t> out;
    out.reserve(indices.size() * 2);
    EdgeSplitter split(verts, out, limit);
    // 辺 (小さい番号, 大きい番号) → 割った点 (小さい番号から大きい番号へ) の、pool での始まり
    std::unordered_map<std::uint64_t, std::size_t> edges;
    std::vector<std::uint32_t> pool, sides[3];
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const std::uint32_t t[3] = {indices[i], indices[i + 1], indices[i + 2]};
        int n[3];
        for (std::size_t k = 0; k < 3; ++k) {
            const std::uint32_t a = t[k], b = t[(k + 1) % 3];
            n[k] = split.pieces(verts[a].pos, verts[b].pos);
            const auto count = static_cast<std::size_t>(n[k]) + 1;
            sides[k].resize(count);
            if (n[k] == 1) {
                sides[k][0] = a;
                sides[k][1] = b;
                continue;
            }
            const std::uint32_t lo = std::min(a, b), hi = std::max(a, b);
            const auto [it, added] = edges.try_emplace((static_cast<std::uint64_t>(lo) << 32) | hi, pool.size());
            if (added) {
                pool.resize(pool.size() + count);
                split.divide(lo, hi, n[k], pool.data() + it->second);
            }
            const std::uint32_t* from = pool.data() + it->second;
            for (std::size_t m = 0; m < count; ++m) sides[k][m] = a == lo ? from[m] : from[count - 1 - m];
        }
        split.fill(sides[0].data(), n[0], sides[1].data(), n[1], sides[2].data(), n[2]);
    }
    indices = std::move(out);
}

void slice_glyph(text3d::ExtrudedGlyph& g, const Planes& pl) {
    if (!g.indices.empty()) {
        slice_indexed(g.walls, g.indices, pl);
    } else {
        TriangleList tmp;
        slice_list(g.walls, pl, tmp);
        g.walls = std::move(tmp);
    }
    if (!g.caps.empty()) {
        TriangleList tmp;
        slice_list(g.caps, pl, tmp);
        g.caps = std::move(tmp);
    }
}
}  // namespace

double mesh_area(const text3d::TextMesh& mesh, const text3d::Mat4* to) {
    double area = 0.0;
    const auto add = [&](const MeshVertex& a, const MeshVertex& b, const MeshVertex& c) {
        Vec3 p = a.pos, q = b.pos, r = c.pos;
        if (to) {
            p = transformed(*to, p);
            q = transformed(*to, q);
            r = transformed(*to, r);
        }
        area += 0.5 * static_cast<double>(text3d::length(cross(q - p, r - p)));
    };
    for (const auto* list : {&mesh.glyphs, &mesh.borders}) {
        for (const text3d::ExtrudedGlyph& g : *list) {
            if (!g.indices.empty()) {
                for (std::size_t i = 0; i + 2 < g.indices.size(); i += 3) {
                    add(g.walls[g.indices[i]], g.walls[g.indices[i + 1]], g.walls[g.indices[i + 2]]);
                }
            } else {
                for (std::size_t i = 0; i + 2 < g.walls.size(); i += 3) add(g.walls[i], g.walls[i + 1], g.walls[i + 2]);
            }
            for (std::size_t i = 0; i + 2 < g.caps.size(); i += 3) add(g.caps[i], g.caps[i + 1], g.caps[i + 2]);
        }
    }
    return area;
}

SlicePlan fit_edge(SlicePlan plan, double area) {
    if (!(plan.max_edge > 0.0f) || plan.max_triangles <= 0 || !std::isfinite(area)) return plan;
    // 割り終わった三角形 1 つの広さは、辺の上限の 2 乗のおよそ 0.2 倍
    plan.max_edge = std::max(plan.max_edge, static_cast<float>(std::sqrt(area / (0.2 * plan.max_triangles))));
    return plan;
}

text3d::TextMesh slice_mesh(const text3d::TextMesh& mesh, const SlicePlan& plan) {
    text3d::TextMesh out = mesh;
    if (plan.empty()) return out;
    for (int a = 0; a < 3; ++a) {
        const int n = plan.count[static_cast<std::size_t>(a)];
        if (n < 2) continue;
        Planes pl;
        pl.a = a;
        pl.lo = axis_of(plan.bounds.min, a);
        const float len = axis_of(plan.bounds.max, a) - pl.lo;
        if (!(len > 1e-3f)) continue;
        pl.step = len / static_cast<float>(n);
        pl.count = n;
        for (auto* list : {&out.glyphs, &out.borders}) {
            for (text3d::ExtrudedGlyph& g : *list) slice_glyph(g, pl);
        }
    }
    if (plan.max_edge > 0.0f) {
        for (auto* list : {&out.glyphs, &out.borders}) {
            for (text3d::ExtrudedGlyph& g : *list) {
                if (g.indices.empty()) split_edges_list(g.walls, plan.max_edge);
                else split_edges_indexed(g.walls, g.indices, plan.max_edge);
                split_edges_list(g.caps, plan.max_edge);
            }
        }
    }
    std::size_t tris = 0;
    for (const auto* list : {&out.glyphs, &out.borders}) {
        for (const text3d::ExtrudedGlyph& g : *list) tris += text3d::triangle_count(g);
    }
    out.triangle_count = tris;
    return out;
}

text3d::TextMesh slice_mesh(const text3d::TextMesh& mesh, const SlicePlan& plan, const text3d::Mat4& to,
                            const text3d::Mat4& from) {
    const auto move = [](text3d::TextMesh& m, const text3d::Mat4& t) {
        for (auto* list : {&m.glyphs, &m.borders}) {
            for (text3d::ExtrudedGlyph& g : *list) {
                for (auto* tris : {&g.walls, &g.caps}) {
                    for (MeshVertex& v : *tris) v.pos = transformed(t, v.pos);
                }
            }
        }
    };
    text3d::TextMesh out = mesh;
    if (plan.empty()) return out;
    move(out, to);
    out = slice_mesh(out, plan);
    move(out, from);
    return out;
}

text3d::TextMesh deform_mesh(const text3d::TextMesh& mesh, std::span<const Deformer> list) {
    return deform_mesh(mesh, list, mesh.bounds);
}

text3d::TextMesh deform_mesh(const text3d::TextMesh& mesh, std::span<const Deformer> list, const Bounds& rest) {
    text3d::TextMesh out = mesh;
    const std::vector<DeformOp> ops = resolve_deforms(list, rest);
    if (ops.empty()) return out;
    const float eps = deform_epsilon(ops, deform_range(list, rest));
    bool first = true;
    for (auto* glyphs : {&out.glyphs, &out.borders}) {
        for (text3d::ExtrudedGlyph& g : *glyphs) {
            for (auto* tris : {&g.walls, &g.caps}) {
                each_block(tris->size(), [&](std::size_t i) {
                    text3d::MeshVertex& v = (*tris)[i];
                    v.normal = deform_normal(ops, v.pos, v.normal, eps);
                    v.pos = deform_point(ops, v.pos);
                });
                for (const text3d::MeshVertex& v : *tris) {
                    if (first) {
                        out.bounds = {v.pos, v.pos};
                        first = false;
                    } else {
                        out.bounds.min = {std::min(out.bounds.min.x, v.pos.x), std::min(out.bounds.min.y, v.pos.y),
                                          std::min(out.bounds.min.z, v.pos.z)};
                        out.bounds.max = {std::max(out.bounds.max.x, v.pos.x), std::max(out.bounds.max.y, v.pos.y),
                                          std::max(out.bounds.max.z, v.pos.z)};
                    }
                }
            }
            if (!first) g.center = deform_point(ops, g.center);
        }
    }
    return out;
}

}  // namespace scene3d
