#include "scene3d/basic_shape.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "text3d/math.hpp"
#include "text3d/mesh.hpp"

namespace scene3d {

using text3d::MeshVertex;
using text3d::TriangleList;
using text3d::Vec3;

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr float kMinSize = 0.01f;

float sane(float v, float fallback) { return std::isfinite(v) ? std::max(std::abs(v), kMinSize) : fallback; }

struct Point {
    Vec3 pos;
    Vec3 normal;
};

// 三角形を 1 枚足す。頂点の順は法線 (3 頂点の平均) から決める (表から見て時計回り = 文字と同じ規約)。
// 大きさの無い三角形 (極・円の中心で点が重なる所) は足さない
void add_triangle(TriangleList& out, const Point& a, const Point& b, const Point& c) {
    const Vec3 w = text3d::cross(b.pos - a.pos, c.pos - a.pos);
    if (text3d::length(w) <= 1e-9f) return;
    const Vec3 n = a.normal + b.normal + c.normal;
    const Point* p[3] = {&a, &b, &c};
    if (text3d::dot(w, n) > 0.0f) std::swap(p[1], p[2]);
    for (const Point* q : p) {
        MeshVertex v;
        v.pos = q->pos;
        v.normal = q->normal;
        v.color = {1.0f, 1.0f, 1.0f, 1.0f};
        out.push_back(v);
    }
}

void add_quad(TriangleList& out, const Point& p00, const Point& p10, const Point& p11, const Point& p01) {
    add_triangle(out, p00, p10, p11);
    add_triangle(out, p00, p11, p01);
}

// 格子 (rows × cols の点、行優先) を四角形でつなぐ。wrap なら列の最後と最初もつなぐ
void add_grid(TriangleList& out, const std::vector<Point>& pts, int rows, int cols, bool wrap) {
    const int cells = wrap ? cols : cols - 1;
    for (int i = 0; i + 1 < rows; ++i) {
        for (int j = 0; j < cells; ++j) {
            const int j1 = (j + 1) % cols;
            add_quad(out, pts[static_cast<std::size_t>(i * cols + j)], pts[static_cast<std::size_t>(i * cols + j1)],
                     pts[static_cast<std::size_t>((i + 1) * cols + j1)], pts[static_cast<std::size_t>((i + 1) * cols + j)]);
        }
    }
}

// 立方体 (角の丸み付き)。面ごとに格子を作り、丸みの所は「内側の箱 + 半径 × 向き」に置く
void build_box(const BasicShape& s, TriangleList& out) {
    const Vec3 h{sane(s.size.x, 200.0f) * 0.5f, sane(s.size.y, 200.0f) * 0.5f, sane(s.size.z, 200.0f) * 0.5f};
    const float r = std::clamp(std::isfinite(s.roundness) ? s.roundness : 0.0f, 0.0f, std::min({h.x, h.y, h.z}));
    const int k = std::clamp(s.round_segments, 1, 32);
    const float hv[3] = {h.x, h.y, h.z};
    // 軸ごとの格子の座標: 丸みが無ければ両端だけ。あれば丸みの所を角度で等分 (面の端 = 45 度で隣の面と同じ点)
    std::vector<float> coords[3];
    for (int a = 0; a < 3; ++a) {
        std::vector<float>& c = coords[a];
        if (r <= 0.0f) {
            c = {-hv[a], hv[a]};
            continue;
        }
        const float inner = hv[a] - r;
        for (int i = 0; i <= k; ++i) c.push_back(-inner - r * std::tan(kPi * 0.25f * (1.0f - static_cast<float>(i) / static_cast<float>(k))));
        for (int i = 0; i <= k; ++i) c.push_back(inner + r * std::tan(kPi * 0.25f * static_cast<float>(i) / static_cast<float>(k)));
        c.front() = -hv[a];
        c.back() = hv[a];
    }
    const auto place = [&](Vec3 q, Vec3 face_normal) {
        if (r <= 0.0f) return Point{q, face_normal};
        const Vec3 inner{std::clamp(q.x, -(h.x - r), h.x - r), std::clamp(q.y, -(h.y - r), h.y - r),
                         std::clamp(q.z, -(h.z - r), h.z - r)};
        const Vec3 n = text3d::normalize(q - inner);
        return Point{inner + n * r, n};
    };
    for (int a = 0; a < 3; ++a) {
        const int ua = (a + 1) % 3;
        const int va = (a + 2) % 3;
        for (const float sign : {-1.0f, 1.0f}) {
            const std::vector<float>& us = coords[ua];
            const std::vector<float>& vs = coords[va];
            std::vector<Point> pts;
            pts.reserve(us.size() * vs.size());
            for (const float v : vs) {
                for (const float u : us) {
                    float q[3];
                    q[a] = sign * hv[a];
                    q[ua] = u;
                    q[va] = v;
                    float fn[3] = {0.0f, 0.0f, 0.0f};
                    fn[a] = sign;
                    pts.push_back(place({q[0], q[1], q[2]}, {fn[0], fn[1], fn[2]}));
                }
            }
            add_grid(out, pts, static_cast<int>(vs.size()), static_cast<int>(us.size()), false);
        }
    }
}

// 楕円体。上 (-y) の極から下の極へ
void build_sphere(const BasicShape& s, TriangleList& out) {
    const float ax = sane(s.size.x, 200.0f) * 0.5f, ay = sane(s.size.y, 200.0f) * 0.5f, az = sane(s.size.z, 200.0f) * 0.5f;
    const int seg = std::clamp(s.segments, kMinShapeSegments, kMaxShapeSegments);
    const int rings = std::clamp(s.rings, 2, kMaxShapeSegments);
    std::vector<Point> pts;
    pts.reserve(static_cast<std::size_t>((rings + 1) * seg));
    for (int i = 0; i <= rings; ++i) {
        const float phi = kPi * static_cast<float>(i) / static_cast<float>(rings);
        const float sp = i == 0 || i == rings ? 0.0f : std::sin(phi);
        const float cp = i == 0 ? 1.0f : (i == rings ? -1.0f : std::cos(phi));
        for (int j = 0; j < seg; ++j) {
            const float th = 2.0f * kPi * static_cast<float>(j) / static_cast<float>(seg);
            const Vec3 p{ax * sp * std::cos(th), -ay * cp, az * sp * std::sin(th)};
            const Vec3 n = text3d::normalize({p.x / (ax * ax), p.y / (ay * ay), p.z / (az * az)});
            pts.push_back({p, n});
        }
    }
    add_grid(out, pts, rings + 1, seg, true);
}

// 回す断面の点 (rho = 軸からの距離 (x の半径の単位)、y、断面での法線)
struct ProfilePoint {
    float rho, y, nr, ny;
};

// 断面 (なめらかにつながる点の列) を y の軸のまわりに回す。z は az / ax 倍 (楕円)
void revolve(const std::vector<ProfilePoint>& profile, float ax, float az, int seg, TriangleList& out) {
    const float kz = az / ax;
    std::vector<Point> pts;
    pts.reserve(profile.size() * static_cast<std::size_t>(seg));
    for (const ProfilePoint& pp : profile) {
        for (int j = 0; j < seg; ++j) {
            const float th = 2.0f * kPi * static_cast<float>(j) / static_cast<float>(seg);
            const float c = std::cos(th), s = std::sin(th);
            const Vec3 p{pp.rho * c, pp.y, pp.rho * kz * s};
            const Vec3 n = text3d::normalize({pp.nr * c, pp.ny, pp.nr * s / kz});
            pts.push_back({p, n});
        }
    }
    add_grid(out, pts, static_cast<int>(profile.size()), seg, true);
}

// 円弧 (中心 (cr, cy)、半径 r、法線の角度 g0 → g1。角度 0 = 上 (-y)、90 度 = 外)
void add_arc(std::vector<ProfilePoint>& p, float cr, float cy, float r, float g0, float g1, int steps) {
    for (int i = 0; i <= steps; ++i) {
        const float g = g0 + (g1 - g0) * static_cast<float>(i) / static_cast<float>(steps);
        const float nr = std::sin(g), ny = -std::cos(g);
        p.push_back({cr + r * nr, cy + r * ny, nr, ny});
    }
}

void build_cylinder(const BasicShape& s, TriangleList& out) {
    const float ax = sane(s.size.x, 200.0f) * 0.5f, hy = sane(s.size.y, 200.0f) * 0.5f, az = sane(s.size.z, 200.0f) * 0.5f;
    const int seg = std::clamp(s.segments, kMinShapeSegments, kMaxShapeSegments);
    const float r = std::clamp(std::isfinite(s.roundness) ? s.roundness : 0.0f, 0.0f, std::min(ax, hy));
    const int k = std::clamp(s.round_segments, 1, 32);
    if (r <= 0.0f) {
        revolve({{0.0f, -hy, 0.0f, -1.0f}, {ax, -hy, 0.0f, -1.0f}}, ax, az, seg, out);  // 上のふた
        revolve({{ax, -hy, 1.0f, 0.0f}, {ax, hy, 1.0f, 0.0f}}, ax, az, seg, out);      // 側面
        revolve({{ax, hy, 0.0f, 1.0f}, {0.0f, hy, 0.0f, 1.0f}}, ax, az, seg, out);     // 下のふた
        return;
    }
    // 丸みがあれば、ふた → 縁の丸み → 側面 → 縁の丸み → ふた が法線のつながった 1 本の断面になる
    std::vector<ProfilePoint> p{{0.0f, -hy, 0.0f, -1.0f}};
    add_arc(p, ax - r, -hy + r, r, 0.0f, kPi * 0.5f, k);
    add_arc(p, ax - r, hy - r, r, kPi * 0.5f, kPi, k);
    p.push_back({0.0f, hy, 0.0f, 1.0f});
    revolve(p, ax, az, seg, out);
}

void build_cone(const BasicShape& s, TriangleList& out) {
    const float ax = sane(s.size.x, 200.0f) * 0.5f, hy = sane(s.size.y, 200.0f) * 0.5f, az = sane(s.size.z, 200.0f) * 0.5f;
    const int seg = std::clamp(s.segments, kMinShapeSegments, kMaxShapeSegments);
    const int k = std::clamp(s.round_segments, 1, 32);
    // 斜面の法線 (外・上向き) と、その角度
    const float len = std::sqrt(ax * ax + 4.0f * hy * hy);
    const float snr = 2.0f * hy / len, sny = -ax / len;
    const float gs = std::atan2(snr, -sny);
    // 底の縁の丸み: 斜面と底の両方に接する円。中心が軸を越えない・先より下にある大きさまで
    const float r_max = std::min(2.0f * hy * ax / (len + ax), hy);
    const float r = std::clamp(std::isfinite(s.roundness) ? s.roundness : 0.0f, 0.0f, r_max);
    if (r <= 0.0f) {
        revolve({{0.0f, -hy, snr, sny}, {ax, hy, snr, sny}}, ax, az, seg, out);     // 斜面
        revolve({{ax, hy, 0.0f, 1.0f}, {0.0f, hy, 0.0f, 1.0f}}, ax, az, seg, out);  // 底
        return;
    }
    const float cr = ax - r * (len + ax) / (2.0f * hy);
    const float cy = hy - r;
    std::vector<ProfilePoint> p{{0.0f, -hy, snr, sny}};
    add_arc(p, cr, cy, r, gs, kPi, k);
    p.push_back({0.0f, hy, 0.0f, 1.0f});
    revolve(p, ax, az, seg, out);
}

void build_plane(const BasicShape& s, TriangleList& out) {
    const float hx = sane(s.size.x, 200.0f) * 0.5f, hy = sane(s.size.y, 200.0f) * 0.5f;
    const Vec3 c[4] = {{-hx, -hy, 0.0f}, {hx, -hy, 0.0f}, {hx, hy, 0.0f}, {-hx, hy, 0.0f}};
    for (const float nz : {-1.0f, 1.0f}) {
        const Vec3 n{0.0f, 0.0f, nz};
        add_quad(out, {c[0], n}, {c[1], n}, {c[2], n}, {c[3], n});
    }
}

void build_torus(const BasicShape& s, TriangleList& out) {
    const float ax = sane(s.size.x, 200.0f) * 0.5f, ay = sane(s.size.y, 200.0f) * 0.5f;
    // 輪の太さの半径。外の大きさに収まるまで (穴が閉じきる手前まで)
    const float t = std::min(sane(s.size.z, 60.0f) * 0.5f, std::min(ax, ay) * 0.999f);
    const float bx = ax - t, by = ay - t;
    const int seg = std::clamp(s.segments, kMinShapeSegments, kMaxShapeSegments);
    const int rings = std::clamp(s.rings, kMinShapeSegments, kMaxShapeSegments);
    std::vector<Point> pts;
    pts.reserve(static_cast<std::size_t>(seg * rings));
    for (int i = 0; i < seg; ++i) {
        const float th = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(seg);
        const float c = std::cos(th), sn = std::sin(th);
        const Vec3 center{bx * c, by * sn, 0.0f};
        const Vec3 out_dir = text3d::normalize({c * by, sn * bx, 0.0f});  // 楕円の外向きの法線
        for (int j = 0; j < rings; ++j) {
            const float ph = 2.0f * kPi * static_cast<float>(j) / static_cast<float>(rings);
            const Vec3 n = out_dir * std::cos(ph) + Vec3{0.0f, 0.0f, std::sin(ph)};
            pts.push_back({center + n * t, n});
        }
    }
    // 行 = まわり、列 = 太さのまわり。行も最後と最初をつなぐ
    add_grid(out, pts, seg, rings, true);
    std::vector<Point> seam;
    seam.reserve(static_cast<std::size_t>(rings * 2));
    for (int j = 0; j < rings; ++j) seam.push_back(pts[static_cast<std::size_t>((seg - 1) * rings + j)]);
    for (int j = 0; j < rings; ++j) seam.push_back(pts[static_cast<std::size_t>(j)]);
    add_grid(out, seam, 2, rings, true);
}

}  // namespace

bool shape_uses_segments(BasicShapeKind kind) {
    return kind == BasicShapeKind::Sphere || kind == BasicShapeKind::Cylinder || kind == BasicShapeKind::Cone ||
           kind == BasicShapeKind::Torus;
}

bool shape_uses_rings(BasicShapeKind kind) { return kind == BasicShapeKind::Sphere || kind == BasicShapeKind::Torus; }

bool shape_uses_roundness(BasicShapeKind kind) {
    return kind == BasicShapeKind::Box || kind == BasicShapeKind::Cylinder || kind == BasicShapeKind::Cone;
}

text3d::TextMesh build_basic_shape_mesh(const BasicShape& shape) {
    TriangleList tris;
    switch (shape.kind) {
        case BasicShapeKind::Box: build_box(shape, tris); break;
        case BasicShapeKind::Sphere: build_sphere(shape, tris); break;
        case BasicShapeKind::Cylinder: build_cylinder(shape, tris); break;
        case BasicShapeKind::Cone: build_cone(shape, tris); break;
        case BasicShapeKind::Plane: build_plane(shape, tris); break;
        case BasicShapeKind::Torus: build_torus(shape, tris); break;
    }
    text3d::TextMesh mesh;
    if (tris.empty()) return mesh;
    Vec3 lo = tris.front().pos, hi = tris.front().pos;
    for (const MeshVertex& v : tris) {
        lo = {std::min(lo.x, v.pos.x), std::min(lo.y, v.pos.y), std::min(lo.z, v.pos.z)};
        hi = {std::max(hi.x, v.pos.x), std::max(hi.y, v.pos.y), std::max(hi.z, v.pos.z)};
    }
    text3d::ExtrudedGlyph g;
    g.center = (lo + hi) * 0.5f;
    mesh.triangle_count = tris.size() / 3;
    g.walls = std::move(tris);
    mesh.glyphs.push_back(std::move(g));
    mesh.bounds = {lo, hi};
    text3d::stamp_rest_positions(mesh);
    for (MeshVertex& v : mesh.glyphs[0].walls) v.letter = text3d::kNoLetter;  // 文字ではない (文字ごとの質感を当てない)
    return mesh;
}

std::string basic_shape_key(const BasicShape& s) {
    char buf[192];
    std::snprintf(buf, sizeof(buf), "shape|%d|%g|%g|%g|%d|%d|%g|%d", static_cast<int>(s.kind), static_cast<double>(s.size.x),
                  static_cast<double>(s.size.y), static_cast<double>(s.size.z), s.segments, s.rings,
                  static_cast<double>(s.roundness), s.round_segments);
    return buf;
}

}  // namespace scene3d
