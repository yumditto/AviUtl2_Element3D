#include "scene3d/boolean.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <unordered_map>

#include "manifold/manifold.h"
#include "manifold/polygon.h"

namespace scene3d {

using text3d::MeshVertex;
using text3d::TextMesh;
using text3d::Vec3;

const char* boolean_op_label(BooleanOp op) {
    switch (op) {
        case BooleanOp::Union: return "足す";
        case BooleanOp::Intersect: return "重なり";
        default: return "引く";
    }
}

const char* boolean_op_name(BooleanOp op) {
    switch (op) {
        case BooleanOp::Union: return "union";
        case BooleanOp::Intersect: return "intersect";
        default: return "subtract";
    }
}

bool boolean_op_from_name(std::string_view name, BooleanOp& out) {
    for (int i = 0; i < kBooleanOpCount; ++i) {
        const auto op = static_cast<BooleanOp>(i);
        if (name == boolean_op_name(op)) {
            out = op;
            return true;
        }
    }
    return false;
}

namespace {

// 形の三角形 (3 頂点ずつ) と、閉じた塊 (ExtrudedGlyph 1 つ = 文字 1 つ・縁取り 1 本) ごとの始まり
struct FlatMesh {
    std::vector<MeshVertex> tris;
    std::vector<std::size_t> starts;  // 塊の始めの三角形の番号 (最後に三角形の数)
    std::vector<bool> double_sided;   // 塊ごとの ExtrudedGlyph::double_sided
};

FlatMesh flatten(const TextMesh& mesh) {
    FlatMesh f;
    auto add = [&](const text3d::ExtrudedGlyph& g) {
        if (g.empty()) return;
        f.starts.push_back(f.tris.size() / 3);
        f.double_sided.push_back(g.double_sided);
        text3d::append_triangles(g, f.tris);
    };
    for (const auto& g : mesh.glyphs) add(g);
    for (const auto& g : mesh.borders) add(g);
    f.starts.push_back(f.tris.size() / 3);
    return f;
}

std::uint32_t float_bits(float v) {
    if (v == 0.0f) v = 0.0f;  // -0 と 0 を同じ点にする
    std::uint32_t b = 0;
    std::memcpy(&b, &v, sizeof b);
    return b;
}

manifold::vec3 to_d(const Vec3& v) { return {v.x, v.y, v.z}; }
Vec3 to_f(const manifold::vec3& v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}

struct PosKey {
    std::uint32_t x, y, z;
    bool operator==(const PosKey&) const = default;
};
struct PosHash {
    std::size_t operator()(const PosKey& k) const {
        std::uint64_t h = k.x * 0x9E3779B97F4A7C15ull;
        h ^= (k.y + 0x7F4A7C15ull + (h << 6) + (h >> 2)) * 0xBF58476D1CE4E5B9ull;
        h ^= (k.z + 0x94D049BB1331ull + (h << 6) + (h >> 2)) * 0x94D049BB133111EBull;
        return static_cast<std::size_t>(h ^ (h >> 31));
    }
};

// 2 つの輪が同じ形か (点の数・外接矩形・面積の大きさが同じで、向きが逆)
bool same_outline(const manifold::SimplePolygonIdx& a, const manifold::SimplePolygonIdx& b) {
    if (a.size() != b.size()) return false;
    const auto box = [](const manifold::SimplePolygonIdx& p, manifold::vec2& lo, manifold::vec2& hi, double& area) {
        lo = hi = p[0].pos;
        area = 0.0;
        for (std::size_t i = 0; i < p.size(); ++i) {
            lo = manifold::la::min(lo, p[i].pos);
            hi = manifold::la::max(hi, p[i].pos);
            const manifold::vec2 u = p[i].pos, v = p[(i + 1) % p.size()].pos;
            area += u.x * v.y - v.x * u.y;
        }
    };
    manifold::vec2 la, ha, lb, hb;
    double aa = 0.0, ab = 0.0;
    box(a, la, ha, aa);
    box(b, lb, hb, ab);
    const double tol = 0.05;
    return aa * ab < 0.0 && std::abs(std::abs(aa) - std::abs(ab)) <= 1e-3 * std::abs(aa) &&
           manifold::la::maxelem(manifold::la::abs(la - lb)) < tol && manifold::la::maxelem(manifold::la::abs(ha - hb)) < tol;
}

// 平らな穴をふさぐ。縁取りの形は文字に隠れる内側の壁を作らないので、縁取りだけでは閉じていない (内側の輪郭が開いている)。
// 開いた辺 (対になる辺が無い辺) をつないだ輪が平らなら、同じ平面の輪をまとめて三角形に分けてふたをする。
// ふたは元の形のどの三角形でもないので、f.tris の後ろに作った三角形を足して faceID で指す。ふさげなければ何もしない
void cap_planar_holes(FlatMesh& f, manifold::MeshGL& gl, std::size_t first) {
    const std::size_t tris = gl.triVerts.size() / 3;
    std::unordered_map<std::uint64_t, int> half;  // (始め << 32 | 終わり) → 数
    half.reserve(tris * 3);
    auto edge_key = [](std::uint32_t a, std::uint32_t b) { return (static_cast<std::uint64_t>(a) << 32) | b; };
    for (std::size_t t = 0; t < tris; ++t) {
        for (std::size_t j = 0; j < 3; ++j) ++half[edge_key(gl.triVerts[t * 3 + j], gl.triVerts[t * 3 + (j + 1) % 3])];
    }
    // 開いた辺 a → b。縁取りの内側の輪郭は 1 点で接することがある (その点から開いた辺が 2 本) ので、1 点に何本でも持つ
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> next;
    std::size_t open = 0;
    for (const auto& [k, n] : half) {
        const auto a = static_cast<std::uint32_t>(k >> 32), b = static_cast<std::uint32_t>(k & 0xffffffffu);
        if (n != 1 || half.count(edge_key(b, a))) continue;
        next[a].push_back(b);
        ++open;
    }
    if (open == 0) return;
    auto pos = [&](std::uint32_t v) {
        return manifold::vec3(gl.vertProperties[v * 3], gl.vertProperties[v * 3 + 1], gl.vertProperties[v * 3 + 2]);
    };
    // 開いた辺をたどって輪に分ける。同じ点に戻ったらそこまでを 1 つの輪にする (8 の字は 2 つの輪)
    std::vector<std::vector<std::uint32_t>> cycles;
    while (!next.empty()) {
        std::vector<std::uint32_t> path;
        std::unordered_map<std::uint32_t, std::size_t> at;
        std::uint32_t v = next.begin()->first;
        for (;;) {
            const auto seen = at.find(v);
            if (seen != at.end()) {
                cycles.emplace_back(path.begin() + static_cast<std::ptrdiff_t>(seen->second), path.end());
                for (std::size_t i = seen->second; i < path.size(); ++i) at.erase(path[i]);
                path.resize(seen->second);
            }
            const auto it = next.find(v);
            if (it == next.end()) {
                if (!path.empty()) return;  // 輪にならない (開いた辺が途中で切れている)
                break;
            }
            at[v] = path.size();
            path.push_back(v);
            const std::uint32_t w = it->second.back();
            it->second.pop_back();
            if (it->second.empty()) next.erase(it);
            v = w;
        }
    }
    struct Loop {
        std::vector<std::uint32_t> verts;
        manifold::vec3 n;
        double d = 0.0;
    };
    std::vector<Loop> loops;
    for (auto& verts : cycles) {
        if (verts.size() < 3) return;
        Loop l;
        l.verts = std::move(verts);
        // 平面 (Newell の法線)。向きは大きい成分が正になるようにそろえる (同じ平面の外の輪と穴の輪をまとめるため)
        manifold::vec3 n(0.0);
        for (std::size_t i = 0; i < l.verts.size(); ++i) {
            const manifold::vec3 a = pos(l.verts[i]), b = pos(l.verts[(i + 1) % l.verts.size()]);
            n += manifold::vec3((a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y));
        }
        const double len = manifold::la::length(n);
        if (!(len > 1e-12)) return;
        n /= len;
        const int axis = std::abs(n.x) >= std::abs(n.y) && std::abs(n.x) >= std::abs(n.z) ? 0 : (std::abs(n.y) >= std::abs(n.z) ? 1 : 2);
        if (n[axis] < 0.0) n = -n;
        l.n = n;
        l.d = manifold::la::dot(n, pos(l.verts[0]));
        for (const std::uint32_t w : l.verts) {
            if (std::abs(manifold::la::dot(n, pos(w)) - l.d) > 1e-3) return;  // 平らでない
        }
        loops.push_back(std::move(l));
    }
    std::vector<bool> done(loops.size(), false);
    const MeshVertex model = f.tris[first * 3];
    for (std::size_t i = 0; i < loops.size(); ++i) {
        if (done[i]) continue;
        const manifold::vec3 n = loops[i].n;
        // 2D の向き (u × v = n)
        const manifold::vec3 ref = std::abs(n.x) < 0.9 ? manifold::vec3(1, 0, 0) : manifold::vec3(0, 1, 0);
        manifold::vec3 u = manifold::la::normalize(manifold::la::cross(ref, n));
        manifold::vec3 v = manifold::la::cross(n, u);
        manifold::PolygonsIdx polys;
        double area = 0.0;
        for (std::size_t j = i; j < loops.size(); ++j) {
            if (done[j] || manifold::la::dot(loops[j].n, n) < 0.9999 || std::abs(loops[j].d - loops[i].d) > 1e-3) continue;
            done[j] = true;
            // ふたの辺は開いた辺の逆向き
            manifold::SimplePolygonIdx poly;
            for (auto it = loops[j].verts.rbegin(); it != loops[j].verts.rend(); ++it) {
                const manifold::vec3 p = pos(*it);
                poly.push_back({manifold::vec2(manifold::la::dot(p, u), manifold::la::dot(p, v)), static_cast<int>(*it)});
            }
            for (std::size_t k = 0; k < poly.size(); ++k) {
                const manifold::vec2 a = poly[k].pos, b = poly[(k + 1) % poly.size()].pos;
                area += a.x * b.y - b.x * a.y;
            }
            polys.push_back(std::move(poly));
        }
        // 同じ形で向きが逆の輪が 2 つ = 穴ではなく、つなぎ損ねた継ぎ目 (ふさぐと面が重なって壊れる)。閉じていない形にする
        for (std::size_t a = 0; a < polys.size(); ++a) {
            for (std::size_t b = a + 1; b < polys.size(); ++b) {
                if (same_outline(polys[a], polys[b])) return;
            }
        }
        if (area < 0.0) {  // 裏から見た向き: u を逆にして反時計回りにする
            for (auto& poly : polys) {
                for (auto& pv : poly) pv.pos.x = -pv.pos.x;
            }
        }
        const std::vector<manifold::ivec3> caps = manifold::TriangulateIdx(polys);
        for (const manifold::ivec3& c : caps) {
            const auto a = static_cast<std::uint32_t>(c[0]), b = static_cast<std::uint32_t>(c[1]),
                       d = static_cast<std::uint32_t>(c[2]);
            gl.triVerts.push_back(a);
            gl.triVerts.push_back(b);
            gl.triVerts.push_back(d);
            gl.faceID.push_back(static_cast<std::uint32_t>(f.tris.size() / 3));
            // 元の三角形として足す (この形の頂点順 = Manifold の逆)。値は塊の最初の三角形のもの
            const manifold::vec3 on = manifold::la::normalize(manifold::la::cross(pos(b) - pos(a), pos(d) - pos(a)));
            for (const std::uint32_t w : {a, d, b}) {
                MeshVertex mv = model;
                mv.pos = to_f(pos(w));
                mv.rest = mv.pos;
                mv.normal = to_f(on);
                f.tris.push_back(mv);
            }
        }
    }
}

// 同じ点とみなす距離 (px)。これより短い辺は Manifold がつぶすことがある (見た目には分からない)
constexpr float kMergeTolerance = 0.005f;

// 1 つの立体の中の、持ち主ごとの三角形の範囲 (id = OriginalID)
struct SolidRun {
    std::size_t first = 0, last = 0;  // 三角形の番号
    std::uint32_t id = 0;
};

// 三角形の並び runs (続いた範囲) を 1 つの閉じた立体にする。同じ位置の頂点はつなぎ、平らな穴はふさぐ。閉じていなければ Status がエラー
manifold::Manifold make_solid(FlatMesh& f, std::span<const SolidRun> runs) {
    const std::size_t first = runs.front().first, last = runs.back().last;
    manifold::MeshGL gl;
    gl.numProp = 3;
    std::unordered_map<PosKey, std::uint32_t, PosHash> index;
    index.reserve((last - first) * 2);
    auto vertex = [&](const Vec3& p) {
        const PosKey k{float_bits(p.x), float_bits(p.y), float_bits(p.z)};
        const auto [it, added] = index.try_emplace(k, static_cast<std::uint32_t>(gl.vertProperties.size() / 3));
        if (added) {
            gl.vertProperties.push_back(p.x);
            gl.vertProperties.push_back(p.y);
            gl.vertProperties.push_back(p.z);
        }
        return it->second;
    };
    gl.triVerts.reserve((last - first) * 3);
    gl.faceID.reserve(last - first);
    for (std::size_t t = first; t < last; ++t) {
        const MeshVertex* v = &f.tris[t * 3];
        const std::uint32_t a = vertex(v[0].pos), b = vertex(v[1].pos), c = vertex(v[2].pos);
        if (a == b || b == c || c == a) continue;  // 点になった三角形 (球の極など) は面が無い
        // この形の頂点順 (表を見て時計回り) と Manifold (外から見て反時計回り) は逆
        gl.triVerts.push_back(a);
        gl.triVerts.push_back(c);
        gl.triVerts.push_back(b);
        gl.faceID.push_back(static_cast<std::uint32_t>(t));  // 元の三角形の番号 (結果から元をたどる)
    }
    if (gl.triVerts.empty()) return {};
    // 少しだけずれた同じ点 (縁取りのベベルの継ぎ目。Clipper の整数の座標に丸めた点は 1/1000 px ほどずれる) をつなぐ:
    // 開いた辺の上の点を kMergeTolerance までまとめる
    gl.tolerance = kMergeTolerance;
    if (gl.Merge()) {
        std::vector<std::uint32_t> to(gl.vertProperties.size() / 3);
        for (std::size_t i = 0; i < to.size(); ++i) to[i] = static_cast<std::uint32_t>(i);
        for (std::size_t i = 0; i < gl.mergeFromVert.size(); ++i) to[gl.mergeFromVert[i]] = gl.mergeToVert[i];
        std::size_t kept = 0;
        for (std::size_t t = 0; t < gl.triVerts.size() / 3; ++t) {
            const std::uint32_t a = to[gl.triVerts[t * 3]], b = to[gl.triVerts[t * 3 + 1]], c = to[gl.triVerts[t * 3 + 2]];
            if (a == b || b == c || c == a) continue;
            gl.triVerts[kept * 3] = a;
            gl.triVerts[kept * 3 + 1] = b;
            gl.triVerts[kept * 3 + 2] = c;
            gl.faceID[kept] = gl.faceID[t];
            ++kept;
        }
        gl.triVerts.resize(kept * 3);
        gl.faceID.resize(kept);
        gl.mergeFromVert.clear();
        gl.mergeToVert.clear();
    }
    if (runs.size() == 1) cap_planar_holes(f, gl, first);  // 持ち主が分かれた途中の形は、もう閉じている
    // 結果の三角形がどの塊から来たかを OriginalID でたどる (faceID は元の三角形の番号の順に並んでいる)
    gl.runIndex = {0};
    for (const SolidRun& run : runs) {
        std::size_t end = gl.runIndex.back() / 3;
        if (runs.size() == 1) {
            end = gl.faceID.size();
        } else {
            while (end < gl.faceID.size() && gl.faceID[end] < run.last) ++end;
        }
        if (end * 3 == gl.runIndex.back()) continue;  // 三角形の残っていない持ち主
        gl.runOriginalID.push_back(run.id);
        gl.runIndex.push_back(static_cast<std::uint32_t>(end * 3));
    }
    return manifold::Manifold(gl);
}

}  // namespace

struct BooleanSolid {
    FlatMesh flat;                   // 元の三角形 (ふたの三角形も後ろに足してある)
    manifold::Manifold solid;        // 塊を合わせた立体 (形の座標)
    std::vector<std::pair<std::uint32_t, std::size_t>> ids;  // OriginalID → 持ち主の番号
    std::size_t owners = 1;
    bool parted = false;  // 途中の形 (座標 = 組み合わせる座標)。そうでなければ、形 1 つ (座標 = その形の座標)
    bool closed = false;
};

// 組み合わせた結果。元の三角形・行列をたどれるように、入れた立体も持つ
struct BooleanOutcome {
    manifold::Manifold solid;  // 組み合わせる座標
    std::vector<BooleanOperand> operands;
    std::vector<std::size_t> first_owner;  // operands ごとの、持ち主の通し番号の始まり
    std::size_t owners = 0;
};

namespace {

BooleanSolid make_solid_of(const TextMesh& mesh) {
    BooleanSolid o;
    o.flat = flatten(mesh);
    const std::size_t pieces = o.flat.starts.size() - 1;
    if (pieces == 0) return o;
    std::vector<manifold::Manifold> solids;
    solids.reserve(pieces);
    for (std::size_t i = 0; i < pieces; ++i) {
        const std::uint32_t id = manifold::Manifold::ReserveIDs(1);
        const SolidRun run{o.flat.starts[i], o.flat.starts[i + 1], id};
        manifold::Manifold m = make_solid(o.flat, std::span(&run, 1));
        if (m.Status() != manifold::Manifold::Error::NoError) {
            if (o.flat.double_sided[i]) continue;  // 両面の布・薄い板: 厚みが無いので立体に入れない (ほかの塊は使う)
            return o;                              // 閉じていない
        }
        if (m.IsEmpty()) continue;
        o.ids.emplace_back(id, 0);
        solids.push_back(std::move(m));
    }
    if (solids.empty()) return o;
    o.solid = solids.size() == 1 ? solids.front() : manifold::Manifold::BatchBoolean(solids, manifold::OpType::Add);
    o.closed = o.solid.Status() == manifold::Manifold::Error::NoError;  // ここで合わせ終える (作り置きを何度も使うため)
    return o;
}

// 倍精度のアフィン行列 (v' = m * v)
struct Affine {
    double m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    double det() const {
        return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
               m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    }
    manifold::vec3 apply(const manifold::vec3& p) const {
        return {m[0][0] * p.x + m[0][1] * p.y + m[0][2] * p.z + m[0][3],
                m[1][0] * p.x + m[1][1] * p.y + m[1][2] * p.z + m[1][3],
                m[2][0] * p.x + m[2][1] * p.y + m[2][2] * p.z + m[2][3]};
    }
};

Affine to_affine(const text3d::Mat4& a) {
    Affine r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j) r.m[i][j] = static_cast<double>(a.m[i][j]);
    }
    return r;
}

// 逆が無ければ単位行列
Affine inverse(const Affine& a) {
    const auto& m = a.m;
    const double det = a.det();
    if (!(std::abs(det) > 1e-18)) return Affine{};
    const double k = 1.0 / det;
    Affine r;
    r.m[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) * k;
    r.m[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * k;
    r.m[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * k;
    r.m[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) * k;
    r.m[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * k;
    r.m[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * k;
    r.m[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) * k;
    r.m[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * k;
    r.m[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * k;
    for (int i = 0; i < 3; ++i) r.m[i][3] = -(r.m[i][0] * m[0][3] + r.m[i][1] * m[1][3] + r.m[i][2] * m[2][3]);
    return r;
}

manifold::mat3x4 to_manifold(const Affine& a) {
    manifold::mat3x4 r;  // 列ごと (4 列 × 3 行)
    for (int c = 0; c < 4; ++c) r[c] = manifold::vec3(a.m[0][c], a.m[1][c], a.m[2][c]);
    return r;
}

Affine mul(const Affine& a, const Affine& b) {
    Affine r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j) {
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + (j == 3 ? a.m[i][3] : 0.0);
        }
    }
    return r;
}

// 法線を移す: from = 移した先の座標 → 今の座標 (その逆転置 = from の転置)
Vec3 transpose_direction(const Affine& from, const Vec3& n) {
    const manifold::vec3 v = to_d(n);
    const manifold::vec3 q(from.m[0][0] * v.x + from.m[1][0] * v.y + from.m[2][0] * v.z,
                           from.m[0][1] * v.x + from.m[1][1] * v.y + from.m[2][1] * v.z,
                           from.m[0][2] * v.x + from.m[1][2] * v.y + from.m[2][2] * v.z);
    const double len = manifold::la::length(q);
    return len > 1e-30 ? to_f(q / len) : n;
}

// 元の三角形 s の中の点 p (形の座標) の頂点の値。面の種類・文字の番号などは元の三角形の 1 つめの頂点のもの
MeshVertex interpolate(const MeshVertex* s, const manifold::vec3& p, bool flip) {
    const manifold::vec3 a = to_d(s[0].pos), b = to_d(s[1].pos), c = to_d(s[2].pos);
    const manifold::vec3 v0 = b - a, v1 = c - a, v2 = p - a;
    const double d00 = manifold::la::dot(v0, v0), d01 = manifold::la::dot(v0, v1), d11 = manifold::la::dot(v1, v1);
    const double d20 = manifold::la::dot(v2, v0), d21 = manifold::la::dot(v2, v1);
    const double den = d00 * d11 - d01 * d01;
    double wb = 0.0, wc = 0.0;
    if (std::abs(den) > 1e-30) {
        wb = std::clamp((d11 * d20 - d01 * d21) / den, 0.0, 1.0);
        wc = std::clamp((d00 * d21 - d01 * d20) / den, 0.0, 1.0 - wb);
    }
    const float fb = static_cast<float>(wb), fc = static_cast<float>(wc), fa = 1.0f - fb - fc;
    MeshVertex v = s[0];
    v.pos = to_f(p);
    Vec3 n = s[0].normal * fa + s[1].normal * fb + s[2].normal * fc;
    const float len = text3d::length(n);
    n = len > 1e-12f ? n * (1.0f / len) : s[0].normal;
    v.normal = flip ? -n : n;
    v.rest = s[0].rest * fa + s[1].rest * fb + s[2].rest * fc;
    v.uv = s[0].uv * fa + s[1].uv * fb + s[2].uv * fc;
    v.color.r = s[0].color.r * fa + s[1].color.r * fb + s[2].color.r * fc;
    v.color.g = s[0].color.g * fa + s[1].color.g * fb + s[2].color.g * fc;
    v.color.b = s[0].color.b * fa + s[1].color.b * fb + s[2].color.b * fc;
    v.color.a = s[0].color.a * fa + s[1].color.a * fb + s[2].color.a * fc;
    return v;
}

}  // namespace

// 外接直方体などを元の形から写す
TextMesh make_boolean_part(const TextMesh& source, text3d::TriangleList&& tris) {
    TextMesh m;
    m.letters_bounds = source.letters_bounds;
    m.side_z = source.side_z;
    m.layer_bounds = source.layer_bounds;
    m.part = source.part;
    m.whole_bounds = source.whole_bounds;
    m.triangle_count = tris.size() / 3;
    if (tris.empty()) return m;
    text3d::ExtrudedGlyph g;
    g.walls = std::move(tris);
    m.bounds = text3d::compute_bounds(g.walls);
    g.center = (m.bounds.min + m.bounds.max) * 0.5f;
    m.glyphs.push_back(std::move(g));
    return m;
}

std::shared_ptr<const BooleanSolid> make_boolean_solid(const TextMesh& mesh) {
    return std::make_shared<const BooleanSolid>(make_solid_of(mesh));
}

bool is_closed(const BooleanSolid& solid) { return solid.closed; }

bool is_closed_solid(const TextMesh& mesh) { return make_solid_of(mesh).closed; }

std::shared_ptr<const BooleanSolid> make_boolean_solid(std::span<const text3d::TriangleList> parts) {
    auto o = std::make_shared<BooleanSolid>();
    o->owners = parts.size();
    o->parted = true;
    std::vector<SolidRun> runs;
    std::size_t total = 0;
    for (const text3d::TriangleList& p : parts) total += p.size();
    o->flat.tris.reserve(total);
    for (std::size_t k = 0; k < parts.size(); ++k) {
        const std::size_t first = o->flat.tris.size() / 3;
        o->flat.tris.insert(o->flat.tris.end(), parts[k].begin(), parts[k].end());
        const std::size_t last = o->flat.tris.size() / 3;
        if (last == first) continue;
        runs.push_back({first, last, manifold::Manifold::ReserveIDs(1)});
        o->ids.emplace_back(runs.back().id, k);
    }
    o->flat.starts = {0, o->flat.tris.size() / 3};
    o->flat.double_sided = {false};
    if (runs.empty()) return o;
    o->solid = make_solid(o->flat, runs);
    o->closed = o->solid.Status() == manifold::Manifold::Error::NoError;
    return o;
}

std::size_t owner_count(const BooleanSolid& solid) { return solid.owners; }

std::shared_ptr<const BooleanOutcome> combine_solids(std::span<const BooleanOperand> operands) {
    if (operands.empty() || !operands[0].solid || !operands[0].solid->closed) return nullptr;
    auto out = std::make_shared<BooleanOutcome>();
    out->operands.assign(operands.begin(), operands.end());
    out->first_owner.resize(operands.size());
    manifold::Manifold result;
    for (std::size_t i = 0; i < operands.size(); ++i) {
        const BooleanOperand& in = operands[i];
        out->first_owner[i] = out->owners;
        if (!in.solid) continue;
        out->owners += in.solid->owners;
        if (!in.solid->closed) continue;
        const manifold::Manifold placed = in.solid->solid.Transform(to_manifold(to_affine(in.matrix)));
        if (i == 0) {
            result = placed;
            continue;
        }
        switch (in.op) {
            case BooleanOp::Union: result = result + placed; break;
            case BooleanOp::Intersect: result = result ^ placed; break;
            default: result = result - placed; break;
        }
    }
    if (result.Status() != manifold::Manifold::Error::NoError) return nullptr;
    out->solid = std::move(result);
    return out;
}

std::vector<text3d::TriangleList> boolean_triangles(const BooleanOutcome& outcome, std::span<const text3d::Mat4> owner_to) {
    std::vector<text3d::TriangleList> tris(outcome.owners);
    // 面の持ち主: どの立体の何番目の持ち主か
    struct Owner {
        std::size_t operand = 0, index = 0;
    };
    std::unordered_map<std::uint32_t, Owner> owners;
    for (std::size_t i = 0; i < outcome.operands.size(); ++i) {
        const auto& s = outcome.operands[i].solid;
        if (!s || !s->closed) continue;
        for (const auto& [id, k] : s->ids) owners[id] = {i, k};
    }
    const manifold::MeshGL64 out = outcome.solid.GetMeshGL64();
    const std::size_t runs = out.runOriginalID.size();
    for (std::size_t run = 0; run < runs; ++run) {
        const auto it = owners.find(out.runOriginalID[run]);
        if (it == owners.end()) continue;
        const BooleanOperand& in = outcome.operands[it->second.operand];
        const std::size_t k = outcome.first_owner[it->second.operand] + it->second.index;
        const std::vector<MeshVertex>& src = in.solid->flat.tris;
        const Affine placed = to_affine(in.matrix);
        const Affine to_solid = inverse(placed);  // 組み合わせる座標 → 立体の座標 (元の三角形の座標)
        const bool own = !in.solid->parted && k < owner_to.size();  // 返す座標 = 立体の座標 (持ち主の形の座標)
        const bool mirrored = placed.det() < 0.0;
        Affine move;                    // 組み合わせる座標 → 返す座標 (own なら使わない)
        Affine normal_from = to_solid;  // 返す座標 → 立体の座標 (法線は転置を掛ける)
        if (!own && k < owner_to.size()) {
            const Affine owner = to_affine(owner_to[k]);
            move = inverse(owner);
            normal_from = mul(to_solid, owner);
        }
        const bool turned = !own && mirrored != (move.det() < 0.0);  // 立体の座標 → 返す座標で裏返る
        text3d::TriangleList& list = tris[k];
        list.reserve(list.size() + (out.runIndex[run + 1] - out.runIndex[run]));
        for (std::size_t t = out.runIndex[run] / 3; t < out.runIndex[run + 1] / 3; ++t) {
            const std::size_t s = out.faceID[t];
            if (s * 3 + 2 >= src.size()) continue;
            manifold::vec3 at[3], p[3];
            for (std::size_t j = 0; j < 3; ++j) {
                at[j] = out.GetVertPos(out.triVerts[t * 3 + j]);
                p[j] = to_solid.apply(at[j]);
            }
            // Manifold の順 (外から見て反時計回り) → この形の順。裏返した形は形の座標に戻すと向きが逆になる
            if (!mirrored) {
                std::swap(p[1], p[2]);
                std::swap(at[1], at[2]);
            }
            const MeshVertex* sv = &src[s * 3];
            const manifold::vec3 n_out = manifold::la::cross(p[1] - p[0], p[2] - p[0]);
            const Vec3 n_src = text3d::triangle_winding_normal(sv);
            const bool flip = manifold::la::dot(n_out, to_d(n_src)) < 0.0;  // 裏から見える面 (くり抜いた穴の壁)
            MeshVertex v[3];
            for (int j = 0; j < 3; ++j) v[j] = interpolate(sv, p[j], flip);
            if (!own) {
                for (int j = 0; j < 3; ++j) {
                    v[j].pos = to_f(move.apply(at[j]));
                    v[j].normal = transpose_direction(normal_from, v[j].normal);
                }
                if (turned) std::swap(v[1], v[2]);
            }
            list.insert(list.end(), v, v + 3);
        }
    }
    return tris;
}

BooleanResult boolean_meshes(std::span<const BooleanInput> inputs) {
    BooleanResult r;
    r.parts.resize(inputs.size());
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (inputs[i].mesh) r.parts[i].mesh = *inputs[i].mesh;
    }
    if (inputs.empty() || !inputs[0].mesh) return r;

    std::vector<BooleanOperand> operands(inputs.size());
    std::vector<text3d::Mat4> owner_to;  // 使う形だけ (持ち主の通し番号の順)
    std::vector<std::size_t> owner(inputs.size(), 0);
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        operands[i].matrix = inputs[i].matrix;
        operands[i].op = inputs[i].op;
        if (!inputs[i].mesh || inputs[i].mesh->empty()) continue;
        std::shared_ptr<const BooleanSolid> s = inputs[i].solid;
        for (std::size_t j = 0; s && j < i; ++j) {
            if (operands[j].solid == s) s = nullptr;  // 同じ立体を 2 回使う: 面の持ち主を分けるため作り直す
        }
        operands[i].solid = s ? std::move(s) : make_boolean_solid(*inputs[i].mesh);
        owner[i] = owner_to.size();
        owner_to.push_back(inputs[i].matrix);
        r.parts[i].closed = operands[i].solid->closed;
        r.parts[i].used = r.parts[i].closed;
    }
    if (!r.parts[0].used) return r;
    const std::shared_ptr<const BooleanOutcome> outcome = combine_solids(operands);
    if (!outcome) return r;
    std::vector<text3d::TriangleList> tris = boolean_triangles(*outcome, owner_to);
    r.ok = true;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (!r.parts[i].used) continue;
        r.parts[i].mesh = make_boolean_part(*inputs[i].mesh, std::move(tris[owner[i]]));
        r.triangles += r.parts[i].mesh.triangle_count;
    }
    return r;
}

}  // namespace scene3d
