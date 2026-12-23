#include "scene3d/deform.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <unordered_map>

#include "scene3d/shadow.hpp"

namespace scene3d {

using text3d::Bounds;
using text3d::Vec3;

namespace {
constexpr float kPi = 3.14159265358979f;

float axis_of(Vec3 p, int a) { return a == 0 ? p.x : (a == 1 ? p.y : p.z); }

Vec3 axis_vector(int a) { return a == 0 ? Vec3{1, 0, 0} : (a == 1 ? Vec3{0, 1, 0} : Vec3{0, 0, 1}); }

bool finite_all(const Deformer& d) {
    return std::isfinite(d.amount) && std::isfinite(d.direction) && std::isfinite(d.base) && std::isfinite(d.wavelength) &&
           std::isfinite(d.phase);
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
    }
    return "";
}

const char* deform_type_name(DeformType type) {
    switch (type) {
    case DeformType::Bend: return "bend";
    case DeformType::Twist: return "twist";
    case DeformType::Taper: return "taper";
    case DeformType::Wave: return "wave";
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
//	式 (scene.hlsl / shadow.hlsl の deform_point と同じ)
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
    const Vec3 center = (rest.min + rest.max) * 0.5f;
    for (const Deformer& d : list) {
        if (static_cast<int>(ops.size()) >= kMaxDeformers) break;
        if (!d.enabled || !finite_all(d)) continue;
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
        op.lo = axis_of(rest.min, a) - axis_of(center, a);
        op.hi = axis_of(rest.max, a) - axis_of(center, a);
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
        }
        ops.push_back(op);
    }
    return ops;
}

Vec3 deform_point(std::span<const DeformOp> ops, Vec3 p) {
    for (const DeformOp& op : ops) {
        const Vec3 q = p - op.center;
        const float t = dot(q, op.axis);
        switch (static_cast<DeformType>(op.type)) {
        case DeformType::Bend: {
            const float w = dot(q, op.u);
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
            p = p + op.axis * (along - t) + op.u * (w2 - w);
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
        }
    }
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

float deform_epsilon(const Bounds& rest) {
    const Vec3 s = rest.max - rest.min;
    return std::max(std::max(s.x, std::max(s.y, s.z)) * 1e-3f, 1e-3f);
}

Bounds deformed_bounds(std::span<const DeformOp> ops, const Bounds& box) {
    if (ops.empty()) return box;
    constexpr int kN = 16;
    Bounds out{{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()},
               {std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
                std::numeric_limits<float>::lowest()}};
    const auto add = [&](Vec3 p) {
        const Vec3 q = deform_point(ops, p);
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

Bounds DrawDeform::box(const Bounds& shape_box) const {
    if (ops.empty()) return shape_box;
    return deformed_bounds(ops, in_group ? transform_bounds(shape_box, to) : shape_box);
}

Bounds DrawDeform::shape_box(const Bounds& shape_box) const {
    const Bounds b = box(shape_box);
    return in_group && !ops.empty() ? transform_bounds(b, from) : b;
}

//---------------------------------------------------------------------
//	形を切る
//---------------------------------------------------------------------
SlicePlan slice_plan(std::span<const Deformer> list, const Bounds& rest, bool draft) {
    SlicePlan plan;
    plan.bounds = rest;
    int used = 0;
    for (const Deformer& d : list) {
        if (used >= kMaxDeformers) break;
        if (!d.enabled || !finite_all(d)) continue;
        ++used;
        const int a = std::clamp(static_cast<int>(d.axis), 0, 2);
        const float len = axis_of(rest.max, a) - axis_of(rest.min, a);
        if (!(len > 1e-3f)) continue;
        int n = draft ? kDraftSliceCount : kSliceCount;
        if (d.type == DeformType::Wave) {
            // 1 波長を 12 区間 (粗い形は 4 区間)
            const float per = draft ? 4.0f : 12.0f;
            const float need = std::ceil(len / std::max(d.wavelength, 1.0f) * per);
            if (need > static_cast<float>(n)) n = static_cast<int>(std::min(need, static_cast<float>(kMaxSliceCount)));
        }
        n = std::min(round_up_pow2(n), draft ? kMaxSliceCount / 4 : kMaxSliceCount);
        plan.count[static_cast<std::size_t>(a)] = std::max(plan.count[static_cast<std::size_t>(a)], n);
    }
    return plan;
}

void append_slice_key(std::string& key, const SlicePlan& plan) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "|cut:%d,%d,%d", plan.count[0], plan.count[1], plan.count[2]);
    key += buf;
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
    text3d::TextMesh out = mesh;
    const std::vector<DeformOp> ops = resolve_deforms(list, mesh.bounds);
    if (ops.empty()) return out;
    const float eps = deform_epsilon(mesh.bounds);
    bool first = true;
    for (auto* glyphs : {&out.glyphs, &out.borders}) {
        for (text3d::ExtrudedGlyph& g : *glyphs) {
            for (auto* tris : {&g.walls, &g.caps}) {
                for (text3d::MeshVertex& v : *tris) {
                    v.normal = deform_normal(ops, v.pos, v.normal, eps);
                    v.pos = deform_point(ops, v.pos);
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
