// 回転体 (S6-3)。断面を折れ線にして、Y 軸のまわりに回す。
//   閉じた輪郭: Clipper2 で Union (偶奇) → x >= 0 と Intersect (軸で切る) → 間引き → 三角形分割 (tessellate) で
//               向きのそろった境界 (塗りが進む向きの右) と、切り口のふたの三角形を得る
//   開いた輪郭: 折れ線を x >= 0 で切り (軸をまたぐ所で分ける)、間引く
// 折れ線の点ごとに「行」(位置と断面の法線) を作り、折れる所は行を 2 つに分ける。行 × まわりの角度を頂点にし、
// 区間ごとに四角形 (三角形 2 枚) でつなぐ。頂点は共有する (indices)。
// Clipper2 のヘッダは MSVC の /W4 で C4702 (到達しないコード) を出すので、include の範囲だけ止める (bevel.cpp と同じ)
#ifdef _MSC_VER
#pragma warning(push, 0)
#pragma warning(disable : 4702)
#endif
#include <clipper2/clipper.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include "scene3d/revolve.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "text3d/math.hpp"
#include "text3d/mesh.hpp"
#include "text3d/tessellate.hpp"

namespace scene3d {

namespace {

using text3d::Contour;
using text3d::MeshVertex;
using text3d::Vec2;
using text3d::Vec3;

constexpr float kPi = 3.14159265358979f;
constexpr int kClipperPrecision = 3;  // 0.001px (profile.cpp と同じ)
constexpr double kFar = 1e7;          // 軸の右側の範囲 (読み込みで点の座標は ±1e7 まで)
constexpr float kAxisEpsilon = 1e-4f;  // これより軸に近い点は軸の上 (半径 0)

float sane_tolerance(float t) { return std::isfinite(t) ? std::clamp(t, 0.01f, 10.0f) : 0.1f; }

Vec2 normalized(Vec2 v) {
    const float l = text3d::length(v);
    return l > 1e-12f ? v * (1.0f / l) : Vec2{0.0f, 0.0f};
}

// 区間 a → b の法線 (塗りが進む向きの右にある輪郭なら外向き。y 下の画面で進む向きの左)
Vec2 segment_normal(Vec2 a, Vec2 b) { return normalized(Vec2{b.y - a.y, -(b.x - a.x)}); }

// 断面の 1 本の線 (折れ線と、その区間ごとの外向きの法線)
struct Strip {
    Contour points;
    bool closed = false;
    bool two_sided = false;  // 開いた輪郭: 裏の面も作る
};

// 断面の頂点 1 つ (位置と、断面の中での法線)
struct Row {
    Vec2 p;
    Vec2 n;
};

// 折れ線 → 行と、つなぐ区間 (行の番号の組)。折れる所 (法線の角度が kRevolveSmoothAngle より大きい) は行を分ける。
// 軸の上を通る区間 (両端の半径が 0) は回しても面にならないので足さない
void strip_rows(const Strip& s, std::vector<Row>& rows, std::vector<std::pair<std::uint32_t, std::uint32_t>>& segs) {
    const std::size_t n = s.points.size();
    const std::size_t count = s.closed ? n : n - 1;
    if (n < 2 || count == 0) return;
    std::vector<Vec2> normals(count);
    for (std::size_t i = 0; i < count; ++i) normals[i] = segment_normal(s.points[i], s.points[(i + 1) % n]);
    const float cos_limit = std::cos(kRevolveSmoothAngle * kPi / 180.0f);
    // 点 i を出る区間の行 (out) と、点 i に入る区間の行 (in)
    std::vector<std::uint32_t> in(n), out(n);
    for (std::size_t i = 0; i < n; ++i) {
        const bool has_prev = s.closed || i > 0;
        const bool has_next = s.closed || i + 1 < n;
        const Vec2 np = has_prev ? normals[(i + count - 1) % count] : Vec2{};
        const Vec2 nn = has_next ? normals[i % count] : Vec2{};
        const auto add = [&](Vec2 nrm) {
            rows.push_back({s.points[i], nrm});
            return static_cast<std::uint32_t>(rows.size() - 1);
        };
        if (has_prev && has_next && text3d::dot(np, nn) >= cos_limit) {
            in[i] = out[i] = add(normalized(np + nn));
        } else {
            if (has_prev) in[i] = add(np);
            if (has_next) out[i] = add(nn);
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t j = (i + 1) % n;
        if (s.points[i].x <= kAxisEpsilon && s.points[j].x <= kAxisEpsilon) continue;
        segs.emplace_back(out[i], in[j]);
    }
}

// 開いた折れ線を x >= 0 で切る (軸をまたぐ所で分ける)。軸の左の部分は捨てる
void clip_open(const Contour& c, std::vector<Contour>& out) {
    Contour cur;
    const auto flush = [&] {
        if (cur.size() >= 2) out.push_back(std::move(cur));
        cur.clear();
    };
    const auto push = [&](Vec2 v) {
        if (cur.empty() || cur.back().x != v.x || cur.back().y != v.y) cur.push_back(v);
    };
    for (std::size_t i = 0; i < c.size(); ++i) {
        const Vec2 p = c[i];
        if (i > 0) {
            const Vec2 q = c[i - 1];
            if ((q.x < 0.0f) != (p.x < 0.0f)) {
                // 軸をまたぐ: 軸の上の点を足す
                const float t = q.x / (q.x - p.x);
                const Vec2 m{0.0f, q.y + (p.y - q.y) * t};
                push(m);
                if (p.x < 0.0f) flush();
            }
        }
        if (p.x >= 0.0f) push(p);
    }
    flush();
}

// 開いた線の表の向き: 法線が軸から外を向く方 (長さの重み)。水平に近ければ上 (-y) を向く方
void orient_open(Strip& s) {
    float radial = 0.0f, up = 0.0f, total = 0.0f;
    for (std::size_t i = 0; i + 1 < s.points.size(); ++i) {
        const Vec2 d = s.points[i + 1] - s.points[i];
        const float l = text3d::length(d);
        const Vec2 n = segment_normal(s.points[i], s.points[i + 1]);
        radial += n.x * l;
        up -= n.y * l;
        total += l;
    }
    const float score = std::abs(radial) > total * 0.05f ? radial : up;
    if (score < 0.0f) std::reverse(s.points.begin(), s.points.end());
}

Clipper2Lib::PathD to_path(const Contour& c) {
    Clipper2Lib::PathD p;
    p.reserve(c.size());
    for (const Vec2& v : c) p.emplace_back(v.x, v.y);
    return p;
}

Contour from_path(const Clipper2Lib::PathD& p) {
    Contour c;
    c.reserve(p.size());
    for (const Clipper2Lib::PointD& q : p) c.push_back({static_cast<float>(q.x), static_cast<float>(q.y)});
    return c;
}

// 三角形を 1 枚足す。頂点の順は法線 (3 頂点の和) から決める (表から見て時計回り = 文字と同じ規約)。面積の無いものは足さない
void add_triangle(std::vector<std::uint32_t>& out, const std::vector<MeshVertex>& v, std::uint32_t a, std::uint32_t b,
                  std::uint32_t c) {
    const Vec3 w = text3d::cross(v[b].pos - v[a].pos, v[c].pos - v[a].pos);
    const float wl = text3d::length(w);
    if (!(wl > 1e-6f)) return;
    const Vec3 n = v[a].normal + v[b].normal + v[c].normal;
    if (text3d::dot(w, n) > 0.0f) std::swap(b, c);
    out.insert(out.end(), {a, b, c});
}

Vec3 around(Vec2 p, float cos_t, float sin_t) { return {p.x * cos_t, p.y, -p.x * sin_t}; }

}  // namespace

int revolve_cells(const RevolveParams& params) {
    const float angle = std::isfinite(params.angle) ? std::clamp(params.angle, 0.0f, 360.0f) : 360.0f;
    const int seg = std::clamp(params.segments, kMinRevolveSegments, kMaxRevolveSegments);
    if (angle >= 360.0f) return seg;
    return std::max(1, static_cast<int>(std::ceil(static_cast<float>(seg) * angle / 360.0f - 1e-4f)));
}

text3d::TextMesh build_revolve_mesh(const RevolveParams& params, float tolerance) {
    using namespace Clipper2Lib;
    text3d::TextMesh mesh;
    const float angle_deg = std::isfinite(params.angle) ? std::clamp(params.angle, 0.0f, 360.0f) : 360.0f;
    if (angle_deg <= 0.0f) return mesh;
    const float tol = sane_tolerance(tolerance);
    const bool full = angle_deg >= 360.0f;
    const int cells = revolve_cells(params);
    const float angle = angle_deg * kPi / 180.0f;

    // 断面: 閉じた輪郭 (領域) と開いた輪郭 (線)
    std::vector<Strip> strips;
    PathsD closed_in;
    for (const PathContour& c : params.path) {
        Contour flat = flatten_path_contour(c, tol);
        if (flat.size() < 2) continue;
        if (c.closed) {
            if (flat.size() >= 3) closed_in.push_back(to_path(flat));
            continue;
        }
        // 開いた線: 曲線の分割は多めなので、ずれの許容の半分で間引いてから軸で切る
        const PathD simple = SimplifyPath(to_path(flat), static_cast<double>(tol) * 0.5, false);
        std::vector<Contour> pieces;
        clip_open(simple.size() >= 2 ? from_path(simple) : flat, pieces);
        for (Contour& piece : pieces) {
            Strip s;
            s.points = std::move(piece);
            s.two_sided = true;
            orient_open(s);
            strips.push_back(std::move(s));
        }
    }
    text3d::FlatShape region;
    if (!closed_in.empty()) {
        const PathsD united = Union(closed_in, FillRule::EvenOdd, kClipperPrecision);
        const PathsD half{{PointD(0.0, -kFar), PointD(kFar, -kFar), PointD(kFar, kFar), PointD(0.0, kFar)}};
        const PathsD clipped =
            SimplifyPaths(Intersect(united, half, FillRule::NonZero, kClipperPrecision), static_cast<double>(tol) * 0.5, true);
        text3d::Outline outline;
        outline.fill_rule = text3d::FillRule::NonZero;
        for (const PathD& p : clipped) {
            if (p.size() >= 3) outline.contours.push_back(from_path(p));
        }
        if (!outline.contours.empty()) region = text3d::tessellate(outline);
        for (const Contour& b : region.boundaries) {
            if (b.size() < 3) continue;
            Strip s;
            s.points = b;
            for (Vec2& p : s.points) p.x = std::max(p.x, 0.0f);  // 分割の丸めで軸の左へ少し出た点
            s.closed = true;
            strips.push_back(std::move(s));
        }
    }
    if (strips.empty()) return mesh;

    // まわりの角度
    const int cols = full ? cells : cells + 1;
    std::vector<float> cs(static_cast<std::size_t>(cols)), sn(static_cast<std::size_t>(cols));
    for (int j = 0; j < cols; ++j) {
        const float t = angle * static_cast<float>(j) / static_cast<float>(cells);
        cs[static_cast<std::size_t>(j)] = std::cos(t);
        sn[static_cast<std::size_t>(j)] = std::sin(t);
    }
    const float step = angle / static_cast<float>(cells);
    const bool flat_around = step > kRevolveSmoothAngle * kPi / 180.0f + 1e-5f;

    text3d::ExtrudedGlyph surface;
    std::vector<MeshVertex>& verts = surface.walls;
    std::vector<std::uint32_t>& idx = surface.indices;
    MeshVertex base;
    base.letter = text3d::kNoLetter;  // 文字ではない (文字ごとの質感を当てない)
    for (const Strip& s : strips) {
        std::vector<Row> rows;
        std::vector<std::pair<std::uint32_t, std::uint32_t>> segs;
        strip_rows(s, rows, segs);
        if (segs.empty()) continue;
        for (int side = 0; side < (s.two_sided ? 2 : 1); ++side) {
            const float flip = side == 0 ? 1.0f : -1.0f;
            base.face.group = side == 0 ? text3d::FaceGroup::Front : text3d::FaceGroup::Back;
            const std::size_t first = verts.size();
            if (!flat_around) {
                // なめらか: 行 × 角度の格子。頂点 = first + 行 * cols + 角度
                for (const Row& r : rows) {
                    for (int j = 0; j < cols; ++j) {
                        MeshVertex v = base;
                        v.pos = around(r.p, cs[static_cast<std::size_t>(j)], sn[static_cast<std::size_t>(j)]);
                        v.normal = text3d::normalize(around(r.n, cs[static_cast<std::size_t>(j)], sn[static_cast<std::size_t>(j)])) * flip;
                        verts.push_back(v);
                    }
                }
                const auto at = [&](std::uint32_t row, int j) {
                    return static_cast<std::uint32_t>(first + static_cast<std::size_t>(row) * static_cast<std::size_t>(cols) +
                                                      static_cast<std::size_t>(j % cols));
                };
                for (const auto& [ra, rb] : segs) {
                    for (int j = 0; j < cells; ++j) {
                        add_triangle(idx, verts, at(ra, j), at(ra, j + 1), at(rb, j + 1));
                        add_triangle(idx, verts, at(ra, j), at(rb, j + 1), at(rb, j));
                    }
                }
            } else {
                // 平らな面: 区間ごとに両端の角度の頂点を持ち、法線はその区間の真ん中の向き。
                // 頂点 = first + (区間 * 行の数 + 行) * 2 + (0: 始まりの角度, 1: 終わりの角度)
                const float ch = std::cos(step * 0.5f);
                for (int j = 0; j < cells; ++j) {
                    const float m = step * (static_cast<float>(j) + 0.5f);
                    const float cm = std::cos(m), sm = std::sin(m);
                    for (const Row& r : rows) {
                        const Vec3 nrm = text3d::normalize(Vec3{r.n.x * cm, r.n.y * ch, -r.n.x * sm}) * flip;
                        for (int k = 0; k < 2; ++k) {
                            const std::size_t jj = static_cast<std::size_t>((j + k) % cols);
                            MeshVertex v = base;
                            v.pos = around(r.p, cs[jj], sn[jj]);
                            v.normal = nrm;
                            verts.push_back(v);
                        }
                    }
                }
                const std::size_t nrows = rows.size();
                const auto at = [&](std::uint32_t row, int j, int k) {
                    return static_cast<std::uint32_t>(first + (static_cast<std::size_t>(j) * nrows + row) * 2 +
                                                      static_cast<std::size_t>(k));
                };
                for (const auto& [ra, rb] : segs) {
                    for (int j = 0; j < cells; ++j) {
                        add_triangle(idx, verts, at(ra, j, 0), at(ra, j, 1), at(rb, j, 1));
                        add_triangle(idx, verts, at(ra, j, 0), at(rb, j, 1), at(rb, j, 0));
                    }
                }
            }
        }
    }

    // 切り口のふた (閉じた輪郭で、一周しないとき)
    text3d::ExtrudedGlyph caps;
    if (!full && !region.empty()) {
        MeshVertex cap = base;
        cap.face.group = text3d::FaceGroup::Side;
        for (int end = 0; end < 2; ++end) {
            const std::size_t jj = end == 0 ? 0 : static_cast<std::size_t>(cols - 1);
            // 外向き: 始まりは回す向きの反対、終わりは回す向き (d/dθ (cosθ, 0, -sinθ) = (-sinθ, 0, -cosθ))
            const Vec3 tangent{-sn[jj], 0.0f, -cs[jj]};
            cap.normal = end == 0 ? tangent * -1.0f : tangent;
            for (std::size_t i = 0; i + 2 < region.cap_indices.size(); i += 3) {
                MeshVertex t[3] = {cap, cap, cap};
                for (int k = 0; k < 3; ++k) {
                    t[k].pos = around(region.cap_vertices[region.cap_indices[i + static_cast<std::size_t>(k)]], cs[jj], sn[jj]);
                }
                const Vec3 w = text3d::cross(t[1].pos - t[0].pos, t[2].pos - t[0].pos);
                if (!(text3d::length(w) > 1e-6f)) continue;
                if (text3d::dot(w, cap.normal) > 0.0f) std::swap(t[1], t[2]);
                caps.walls.insert(caps.walls.end(), {t[0], t[1], t[2]});
            }
        }
    }
    if (idx.empty() && caps.walls.empty()) return mesh;

    // 使わなかった頂点 (軸の上の区間の行など) は残っても描かれない。外接直方体は三角形の頂点で
    bool any = false;
    Vec3 lo{}, hi{};
    const auto grow = [&](Vec3 p) {
        if (!any) {
            lo = hi = p;
            any = true;
        }
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    };
    for (const std::uint32_t i : idx) grow(verts[i].pos);
    for (const MeshVertex& v : caps.walls) grow(v.pos);
    surface.center = caps.center = (lo + hi) * 0.5f;
    mesh.bounds = {lo, hi};
    mesh.triangle_count = idx.size() / 3 + caps.walls.size() / 3;
    if (!idx.empty()) mesh.glyphs.push_back(std::move(surface));
    if (!caps.walls.empty()) mesh.glyphs.push_back(std::move(caps));
    text3d::stamp_rest_positions(mesh);
    for (text3d::ExtrudedGlyph& g : mesh.glyphs) {
        for (MeshVertex& v : g.walls) v.letter = text3d::kNoLetter;
    }
    return mesh;
}

void append_revolve_key(std::string& key, const RevolveParams& p) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "R%.9g|%d|", static_cast<double>(p.angle), revolve_cells(p));
    key += buf;
    const auto add = [&key](const void* data, std::size_t size) { key.append(static_cast<const char*>(data), size); };
    for (const PathContour& c : p.path) {
        const std::uint32_t n = static_cast<std::uint32_t>(c.points.size()) * 2u + (c.closed ? 1u : 0u);
        add(&n, sizeof(n));
        for (const PathPoint& q : c.points) {
            const float v[6] = {q.p.x, q.p.y, q.in.x, q.in.y, q.out.x, q.out.y};
            add(v, sizeof(v));
        }
    }
    key += '|';
}

ProfilePath default_revolve_path() {
    // つぼ (右半分の外側の線。軸 x = 0 で回す): 口 → くびれ → ふくらんだ胴 → 底の角 → 底の中心
    PathContour c;
    c.closed = false;
    c.points = {
        {{70.0f, -160.0f}, {0.0f, 0.0f}, {-12.0f, 30.0f}, false},
        {{52.0f, -95.0f}, {-4.0f, -22.0f}, {8.0f, 44.0f}, true},
        {{125.0f, 35.0f}, {0.0f, -62.0f}, {0.0f, 52.0f}, true},
        {{82.0f, 150.0f}, {28.0f, -26.0f}, {0.0f, 0.0f}, false},
        {{0.0f, 150.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}, false},
    };
    return {c};
}

}  // namespace scene3d
