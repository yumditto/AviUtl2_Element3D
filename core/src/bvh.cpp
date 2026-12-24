#include "text3d/bvh.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "text3d/half.hpp"
#include "text3d/parallel.hpp"

namespace text3d {

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();

Vec3 min3(Vec3 a, Vec3 b) { return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)}; }
Vec3 max3(Vec3 a, Vec3 b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}; }
float axis_of(Vec3 v, int axis) { return axis == 0 ? v.x : (axis == 1 ? v.y : v.z); }
bool finite(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

struct Box {
    Vec3 lo{kInf, kInf, kInf};
    Vec3 hi{-kInf, -kInf, -kInf};
    void grow(Vec3 p) {
        lo = min3(lo, p);
        hi = max3(hi, p);
    }
    void grow(const Box& b) {
        lo = min3(lo, b.lo);
        hi = max3(hi, b.hi);
    }
    // 表面積の半分 (空なら 0)
    float half_area() const {
        const Vec3 d = hi - lo;
        return d.x >= 0.0f ? d.x * d.y + d.y * d.z + d.z * d.x : 0.0f;
    }
};

// 分ける物 1 つ (外接直方体と、元の番号)
struct Ref {
    Vec3 lo;
    std::uint32_t source;
    Vec3 hi;
    float pad;
    Vec3 center() const { return (lo + hi) * 0.5f; }
};

constexpr int kBins = 16;
constexpr float kNodeCost = 1.0f;  // 節 1 つを調べる重さ (三角形 1 つ = 1)
// これより多い三角形は、枝ごとに分けてコアで並べて作る。分け方は数だけで決まる (コアの数では変わらない)
constexpr std::size_t kParallelMin = 8192;
constexpr std::size_t kBranches = 48;

class Builder {
public:
    Builder(std::vector<Ref>& refs, int leaf_size) : refs_(refs), leaf_(std::clamp(leaf_size, 1, kBvhMaxLeaf)) {}

    struct Child {
        std::uint32_t link = 0;
        Box box;
    };

    // refs の [begin, end) の木を nodes に作る (深さ優先の並び)。left: まだ使ってよい深さ。
    // branch: この数以下になった所は作らずに、後で並べて作る枝として pending に入れる (0 なら全部作る)
    struct Branch {
        std::size_t begin, end;
        int left;
        std::uint32_t parent;  // 親の節 (kNoParent なら根)
        int slot;              // 親の子 0 か 1 か
    };
    static constexpr std::uint32_t kNoParent = 0xffffffffu;

    Child build(std::vector<BvhNode>& nodes, std::size_t begin, std::size_t end, int left, int& depth, std::size_t branch,
                std::vector<Branch>* pending, std::uint32_t parent, int slot) {
        Child out;
        Box centers;
        for (std::size_t i = begin; i < end; ++i) {
            out.box.grow(refs_[i].lo);
            out.box.grow(refs_[i].hi);
            centers.grow(refs_[i].center());
        }
        const std::size_t n = end - begin;
        if (pending && n <= branch) {
            pending->push_back({begin, end, left, parent, slot});
            return out;  // link は後で入れる
        }
        const std::size_t mid = n <= 1 ? begin : split(begin, end, out.box, centers, left);
        if (mid == begin) {
            out.link = kBvhLeaf | (static_cast<std::uint32_t>(n - 1) << kBvhCountShift) | static_cast<std::uint32_t>(begin);
            return out;
        }
        const auto index = static_cast<std::uint32_t>(nodes.size());
        out.link = index;
        nodes.emplace_back();
        int d0 = 0, d1 = 0;
        const Child a = build(nodes, begin, mid, left - 1, d0, branch, pending, index, 0);
        const Child b = build(nodes, mid, end, left - 1, d1, branch, pending, index, 1);
        BvhNode& node = nodes[index];
        node.lo0 = a.box.lo;
        node.hi0 = a.box.hi;
        node.link0 = a.link;
        node.lo1 = b.box.lo;
        node.hi1 = b.box.hi;
        node.link1 = b.link;
        depth = 1 + std::max(d0, d1);
        return out;
    }

private:
    // [begin, end) を 2 つに分けて境を返す。分けずに葉にするなら begin
    std::size_t split(std::size_t begin, std::size_t end, const Box& box, const Box& centers, int left) {
        const std::size_t n = end - begin;
        const Vec3 extent = centers.hi - centers.lo;
        const int longest = extent.x >= extent.y && extent.x >= extent.z ? 0 : (extent.y >= extent.z ? 1 : 2);
        if (left <= 0) return begin;  // 上の段で半分に分けているので、葉 1 つに収まっている
        // 子 1 つに入れられる数。これより多ければ、残りの深さに収まるように数で半分に分ける
        std::size_t capacity = static_cast<std::size_t>(leaf_);
        for (int i = 1; i < left && capacity < n; ++i) capacity *= 2;
        const bool tight = capacity < n;

        struct Bin {
            Box box;
            std::size_t count = 0;
        };
        float best = kInf;
        int best_axis = -1, best_bin = 0;
        if (!tight) {
            Bin bins[3][kBins];
            Vec3 scale{};
            const auto to_scale = [](float e) { return e > 0.0f ? static_cast<float>(kBins) * 0.9999f / e : 0.0f; };
            scale = {to_scale(extent.x), to_scale(extent.y), to_scale(extent.z)};
            for (std::size_t i = begin; i < end; ++i) {
                const Vec3 c = refs_[i].center() - centers.lo;
                const Box b{refs_[i].lo, refs_[i].hi};
                const int at[3] = {bin_of(c.x * scale.x), bin_of(c.y * scale.y), bin_of(c.z * scale.z)};
                for (int axis = 0; axis < 3; ++axis) {
                    Bin& bin = bins[axis][at[axis]];
                    bin.box.grow(b);
                    ++bin.count;
                }
            }
            for (int axis = 0; axis < 3; ++axis) {
                if (!(axis_of(extent, axis) > 0.0f)) continue;
                float right_cost[kBins];
                Box acc;
                std::size_t count = 0;
                for (int k = kBins - 1; k > 0; --k) {
                    acc.grow(bins[axis][k].box);
                    count += bins[axis][k].count;
                    right_cost[k] = acc.half_area() * static_cast<float>(count);
                }
                acc = Box{};
                count = 0;
                for (int k = 0; k + 1 < kBins; ++k) {
                    acc.grow(bins[axis][k].box);
                    count += bins[axis][k].count;
                    if (count == 0 || count == n) continue;
                    const float cost = acc.half_area() * static_cast<float>(count) + right_cost[k + 1];
                    if (cost < best) {
                        best = cost;
                        best_axis = axis;
                        best_bin = k;
                    }
                }
            }
            const float area = box.half_area();
            const float split_cost = area > 0.0f ? kNodeCost + best / area : kInf;
            if (n <= static_cast<std::size_t>(leaf_) && !(split_cost < static_cast<float>(n))) return begin;  // 葉の方が軽い
            if (best_axis >= 0) {
                const float lo = axis_of(centers.lo, best_axis), s = axis_of(scale, best_axis);
                const auto it = std::partition(refs_.begin() + static_cast<std::ptrdiff_t>(begin), refs_.begin() + static_cast<std::ptrdiff_t>(end),
                                               [&](const Ref& r) { return bin_of((axis_of(r.center(), best_axis) - lo) * s) <= best_bin; });
                const auto mid = static_cast<std::size_t>(it - refs_.begin());
                if (mid > begin && mid < end) return mid;
            }
        }
        if (n <= static_cast<std::size_t>(leaf_)) return begin;
        // 真ん中の物で半分に (深さがぎりぎり、または中心が全部同じ所にある)
        const std::size_t mid = begin + n / 2;
        std::nth_element(refs_.begin() + static_cast<std::ptrdiff_t>(begin), refs_.begin() + static_cast<std::ptrdiff_t>(mid),
                         refs_.begin() + static_cast<std::ptrdiff_t>(end), [longest](const Ref& a, const Ref& b) {
                             const float ca = axis_of(a.center(), longest), cb = axis_of(b.center(), longest);
                             return ca != cb ? ca < cb : a.source < b.source;
                         });
        return mid;
    }

    static int bin_of(float x) { return std::clamp(static_cast<int>(x), 0, kBins - 1); }

    std::vector<Ref>& refs_;
    int leaf_;
};

BvhNode empty_node() {
    BvhNode n;
    n.lo0 = n.hi0 = n.lo1 = n.hi1 = {1e30f, 1e30f, 1e30f};  // 遠くの 1 点 = どの光線も当たらない
    return n;
}

Bvh build_refs(std::vector<Ref>& refs, int leaf_size, int max_depth) {
    Bvh out;
    if (refs.empty()) {
        out.nodes.push_back(empty_node());
        return out;
    }
    // 深さの上限に収まらない分は除く (物なら 1.6 万個、三角形なら 170 億個で初めて起こる)
    const std::size_t most = static_cast<std::size_t>(std::clamp(leaf_size, 1, kBvhMaxLeaf)) << std::min(max_depth, 40);
    if (refs.size() > most) refs.resize(most);
    Builder builder(refs, leaf_size);
    const bool parallel = refs.size() >= kParallelMin;
    std::vector<Builder::Branch> branches;
    const Builder::Child root = builder.build(out.nodes, 0, refs.size(), max_depth, out.depth, parallel ? refs.size() / kBranches : 0,
                                              parallel ? &branches : nullptr, Builder::kNoParent, 0);
    if (!branches.empty()) {
        std::vector<std::vector<BvhNode>> parts(branches.size());
        std::vector<std::uint32_t> links(branches.size());
        std::vector<int> depths(branches.size(), 0);
        parallel_for(branches.size(), [&](std::size_t i) {
            const Builder::Branch& b = branches[i];
            parts[i].reserve((b.end - b.begin) / 2);
            links[i] = builder.build(parts[i], b.begin, b.end, b.left, depths[i], 0, nullptr, Builder::kNoParent, 0).link;
        });
        for (std::size_t i = 0; i < branches.size(); ++i) {
            const auto base = static_cast<std::uint32_t>(out.nodes.size());
            const auto moved = [base](std::uint32_t link) { return (link & kBvhLeaf) != 0u ? link : link + base; };
            BvhNode& parent = out.nodes[branches[i].parent];
            (branches[i].slot == 0 ? parent.link0 : parent.link1) = moved(links[i]);
            for (BvhNode n : parts[i]) {
                n.link0 = moved(n.link0);
                n.link1 = moved(n.link1);
                out.nodes.push_back(n);
            }
            out.depth = std::max(out.depth, max_depth - branches[i].left + depths[i]);
        }
    }
    if ((root.link & kBvhLeaf) != 0u) {  // 全部が葉 1 つに収まった。根はいつも節にする
        BvhNode n = empty_node();
        n.lo0 = root.box.lo;
        n.hi0 = root.box.hi;
        n.link0 = root.link;
        out.nodes.push_back(n);
        out.depth = 1;
    }
    // 平らな形でも丸めで取りこぼさないように、少しふくらませる
    const Vec3 far = max3({std::abs(root.box.lo.x), std::abs(root.box.lo.y), std::abs(root.box.lo.z)},
                          {std::abs(root.box.hi.x), std::abs(root.box.hi.y), std::abs(root.box.hi.z)});
    const float pad = std::max({far.x, far.y, far.z}) * 1e-6f + 1e-6f;
    const Vec3 margin{pad, pad, pad};
    for (BvhNode& n : out.nodes) {
        n.lo0 = n.lo0 - margin;
        n.hi0 = n.hi0 + margin;
        n.lo1 = n.lo1 - margin;
        n.hi1 = n.hi1 + margin;
    }
    return out;
}

}  // namespace

Bvh build_bvh(std::span<const Bounds> boxes, int leaf_size, int max_depth) {
    std::vector<Ref> refs;
    refs.reserve(boxes.size());
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const Bounds& b = boxes[i];
        if (!finite(b.min) || !finite(b.max) || b.min.x > b.max.x || b.min.y > b.max.y || b.min.z > b.max.z) continue;
        refs.push_back({b.min, static_cast<std::uint32_t>(i), b.max, 0.0f});
    }
    Bvh out = build_refs(refs, leaf_size, max_depth);
    out.order.reserve(refs.size());
    for (const Ref& r : refs) out.order.push_back(r.source);
    return out;
}

RayMesh build_ray_mesh(std::size_t count, const std::function<RaySource(std::size_t)>& source) {
    RayMesh out;
    out.bounds = {{kInf, kInf, kInf}, {-kInf, -kInf, -kInf}};
    count = std::min<std::size_t>(count, kBvhFirstMask);
    constexpr std::size_t kPart = 4096;
    const std::size_t parts = (count + kPart - 1) / kPart;
    // 1. 外接直方体。使えない三角形は source を kSkip にしておき、詰める
    constexpr std::uint32_t kSkip = 0xffffffffu;
    std::vector<Ref> refs(count);
    parallel_for(parts, [&](std::size_t part) {
        for (std::size_t i = part * kPart; i < std::min(count, (part + 1) * kPart); ++i) {
            const RaySource t = source(i);
            Ref& r = refs[i];
            r.lo = min3(min3(t.position[0], t.position[1]), t.position[2]);
            r.hi = max3(max3(t.position[0], t.position[1]), t.position[2]);
            r.pad = 0.0f;
            const Vec3 normal = cross(t.position[1] - t.position[0], t.position[2] - t.position[0]);
            const bool ok = finite(t.position[0]) && finite(t.position[1]) && finite(t.position[2]) && dot(normal, normal) > 0.0f;
            r.source = ok ? static_cast<std::uint32_t>(i) : kSkip;
        }
    });
    std::erase_if(refs, [](const Ref& r) { return r.source == kSkip; });
    // 2. 木
    Bvh bvh = build_refs(refs, 4, kMeshBvhDepth);
    out.nodes = std::move(bvh.nodes);
    for (const Ref& r : refs) out.bounds = {min3(out.bounds.min, r.lo), max3(out.bounds.max, r.hi)};
    // 3. 三角形を葉の順に
    out.triangles.resize(refs.size());
    out.corners.resize(refs.size());
    parallel_for((refs.size() + kPart - 1) / kPart, [&](std::size_t part) {
        for (std::size_t i = part * kPart; i < std::min(refs.size(), (part + 1) * kPart); ++i) {
            const RaySource t = source(refs[i].source);
            RayTriangle& tri = out.triangles[i];
            tri.v0 = t.position[0];
            tri.e1 = t.position[1] - t.position[0];
            tri.e2 = t.position[2] - t.position[0];
            tri.face = t.face;
            tri.letter = t.letter;
            tri.range = t.range;
            RayCorners& c = out.corners[i];
            for (std::size_t k = 0; k < 3; ++k) {
                c.normal[k] = pack_direction(t.normal[k]);
                c.rest[k] = pack_half2(t.rest[k]);
            }
            c.box = {pack_half2(t.box_lo), pack_half2(t.box_hi)};
        }
    });
    return out;
}

bool set_instance_transform(RayInstance& instance, const Mat4& world) {
    const auto& m = world.m;
    // 3×3 の部分の余因子
    const float c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1];
    const float c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2];
    const float c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
    const float det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
    const float inv = 1.0f / det;
    if (!std::isfinite(inv) || !std::isfinite(det) || det == 0.0f) return false;
    auto& r = instance.to_object;
    r[0] = {c00 * inv, (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * inv, (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * inv, 0.0f};
    r[1] = {c01 * inv, (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * inv, (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * inv, 0.0f};
    r[2] = {c02 * inv, (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * inv, (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * inv, 0.0f};
    for (auto& row : r) {
        row[3] = -(row[0] * m[0][3] + row[1] * m[1][3] + row[2] * m[2][3]);
        if (!std::isfinite(row[0]) || !std::isfinite(row[1]) || !std::isfinite(row[2]) || !std::isfinite(row[3])) return false;
    }
    return true;
}

Bounds transform_bounds(const Mat4& world, const Bounds& b) {
    Box out;
    for (int i = 0; i < 8; ++i) {
        const Vec4 p = world * Vec4{(i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z, 1.0f};
        out.grow(Vec3{p.x, p.y, p.z});
    }
    return {out.lo, out.hi};
}

namespace {

Vec3 rows_times(const std::array<std::array<float, 4>, 3>& m, Vec3 v, float w) {
    return {m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z + m[0][3] * w, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z + m[1][3] * w,
            m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z + m[2][3] * w};
}
// 法線は逆行列を転置したもので移る (to_object がもう逆行列なので、転置して掛けるだけ)
Vec3 normal_to_world(const RayInstance& i, Vec3 n) {
    const auto& m = i.to_object;
    return normalize(Vec3{m[0][0] * n.x + m[1][0] * n.y + m[2][0] * n.z, m[0][1] * n.x + m[1][1] * n.y + m[2][1] * n.z,
                          m[0][2] * n.x + m[1][2] * n.y + m[2][2] * n.z});
}
Vec3 inverse_direction(Vec3 d) {
    const auto inv = [](float x) { return 1.0f / (std::abs(x) < 1e-20f ? (x < 0.0f ? -1e-20f : 1e-20f) : x); };
    return {inv(d.x), inv(d.y), inv(d.z)};
}
// 光線が直方体に入る距離。通らなければ false
bool enter(Vec3 lo, Vec3 hi, Vec3 o, Vec3 inv, float t_min, float t_max, float& at) {
    const Vec3 a{(lo.x - o.x) * inv.x, (lo.y - o.y) * inv.y, (lo.z - o.z) * inv.z};
    const Vec3 b{(hi.x - o.x) * inv.x, (hi.y - o.y) * inv.y, (hi.z - o.z) * inv.z};
    const Vec3 n = min3(a, b), f = max3(a, b);
    at = std::max({n.x, n.y, n.z, t_min});
    return at <= std::min({f.x, f.y, f.z, t_max});
}

}  // namespace

// raytrace.hlsl の trace_ray と同じ手順
RayHit trace_ray(const RaySceneView& scene, Vec3 origin, Vec3 direction, float t_min, float t_max, bool shadow, RayStats* stats) {
    // スタックに積む印 (どちらも葉のビットが立っているが、葉の番号としては使わない大きさ)
    constexpr std::uint32_t kLeave = 0xffffffffu;  // 物の形を調べ終わった
    constexpr std::uint32_t kEnd = 0xfffffffeu;    // 全部調べ終わった
    constexpr std::uint32_t kNone = 0xffffffffu;
    std::array<std::uint32_t, kMeshBvhDepth + kSceneBvhDepth + 2> stack;
    stack[0] = kEnd;
    std::size_t sp = 1;
    RayHit best;
    best.t = t_max;
    Vec3 o = origin, d = direction, inv = inverse_direction(direction);
    std::uint32_t inside = kNone, node_base = 0, triangle_base = 0;
    std::uint32_t link = 0;
    for (;;) {
        while ((link & kBvhLeaf) == 0u) {
            if (stats) ++stats->nodes;
            const BvhNode& n = scene.nodes[node_base + link];
            float t0 = 0.0f, t1 = 0.0f;
            const bool h0 = enter(n.lo0, n.hi0, o, inv, t_min, best.t, t0), h1 = enter(n.lo1, n.hi1, o, inv, t_min, best.t, t1);
            if (h0 && h1) {  // 近い方を先に
                link = t0 <= t1 ? n.link0 : n.link1;
                stack[sp++] = t0 <= t1 ? n.link1 : n.link0;
            } else {
                link = h0 ? n.link0 : h1 ? n.link1 : stack[--sp];
            }
        }
        if (link == kEnd) return best;
        if (link == kLeave) {
            inside = kNone;
            node_base = 0;
            o = origin;
            d = direction;
            inv = inverse_direction(d);
            link = stack[--sp];
        } else if (inside == kNone) {
            // 物の木の葉 (物 1 つ): 形の座標へ移って、形の木をたどる
            const RayInstance& i = scene.instances[link & kBvhFirstMask];
            if (shadow && (i.flags & kRayCastsShadow) == 0u) {
                link = stack[--sp];
                continue;
            }
            inside = link & kBvhFirstMask;
            o = rows_times(i.to_object, origin, 1.0f);
            d = rows_times(i.to_object, direction, 0.0f);
            inv = inverse_direction(d);
            node_base = i.node_base;
            triangle_base = i.triangle_base;
            stack[sp++] = kLeave;
            link = 0;
        } else {
            const std::uint32_t first = link & kBvhFirstMask, count = ((link >> kBvhCountShift) & 7u) + 1u;
            for (std::uint32_t k = first; k < first + count; ++k) {
                if (stats) ++stats->triangles;
                const RayTriangle& tri = scene.triangles[triangle_base + k];
                const Vec3 p = cross(d, tri.e2);
                const float det = dot(tri.e1, p);
                if (det == 0.0f) continue;
                const float r = 1.0f / det;
                const Vec3 s = o - tri.v0;
                const float u = dot(s, p) * r;
                const Vec3 q = cross(s, tri.e1);
                const float v = dot(d, q) * r;
                const float t = dot(tri.e2, q) * r;
                if (u >= 0.0f && v >= 0.0f && u + v <= 1.0f && t > t_min && t < best.t) {
                    best = {t, inside, triangle_base + k, u, v};
                    if (shadow) return best;
                }
            }
            link = stack[--sp];
        }
    }
}

Vec3 ray_face_normal(const RayInstance& instance, const RayTriangle& triangle) {
    return normal_to_world(instance, cross(triangle.e2, triangle.e1));  // 頂点は表から見て時計回り (mesh.hpp)
}

Vec3 ray_smooth_normal(const RayInstance& instance, const RayCorners& corners, float u, float v) {
    return normal_to_world(instance, unpack_direction(corners.normal[0]) * (1.0f - u - v) + unpack_direction(corners.normal[1]) * u +
                                         unpack_direction(corners.normal[2]) * v);
}

std::uint32_t pack_direction(Vec3 d) {
    const float sum = std::abs(d.x) + std::abs(d.y) + std::abs(d.z);
    if (!(sum > 0.0f) || !std::isfinite(sum)) d = {0.0f, 0.0f, 1.0f};
    else d = d * (1.0f / sum);
    float x = d.x, y = d.y;
    if (d.z < 0.0f) {
        x = (1.0f - std::abs(d.y)) * (d.x < 0.0f ? -1.0f : 1.0f);
        y = (1.0f - std::abs(d.x)) * (d.y < 0.0f ? -1.0f : 1.0f);
    }
    const auto bits = [](float v) { return static_cast<std::uint32_t>(std::lround((std::clamp(v, -1.0f, 1.0f) * 0.5f + 0.5f) * 65535.0f)); };
    return bits(x) | (bits(y) << 16);
}

Vec3 unpack_direction(std::uint32_t bits) {
    const float x = static_cast<float>(bits & 0xffffu) / 65535.0f * 2.0f - 1.0f;
    const float y = static_cast<float>(bits >> 16) / 65535.0f * 2.0f - 1.0f;
    Vec3 d{x, y, 1.0f - std::abs(x) - std::abs(y)};
    const float t = std::max(-d.z, 0.0f);
    d.x += d.x >= 0.0f ? -t : t;
    d.y += d.y >= 0.0f ? -t : t;
    return normalize(d);
}

std::uint32_t pack_half2(Vec2 v) { return float_to_half(v.x) | (static_cast<std::uint32_t>(float_to_half(v.y)) << 16); }

Vec2 unpack_half2(std::uint32_t bits) {
    return {half_to_float(static_cast<std::uint16_t>(bits & 0xffffu)), half_to_float(static_cast<std::uint16_t>(bits >> 16))};
}

}  // namespace text3d
