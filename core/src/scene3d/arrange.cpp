#include "scene3d/arrange.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>

#include "scene3d/gizmo.hpp"

namespace scene3d {

namespace {

using text3d::Bounds;
using text3d::Mat4;
using text3d::Vec2;
using text3d::Vec3;
using text3d::Vec4;

Vec3 point_of(const Mat4& m, Vec3 p) {
    const Vec4 c = m * Vec4{p.x, p.y, p.z, 1.0f};
    return {c.x, c.y, c.z};
}

Vec3 vector_of(const Mat4& m, Vec3 v) {
    const Vec4 c = m * Vec4{v.x, v.y, v.z, 0.0f};
    return {c.x, c.y, c.z};
}

float component(Vec3 v, int k) { return k == 0 ? v.x : k == 1 ? v.y : v.z; }

std::array<Vec3, 8> corners(const Body& b) {
    const Vec3 lo = b.bounds.min, hi = b.bounds.max;
    std::array<Vec3, 8> c;
    for (int i = 0; i < 8; ++i) {
        const Vec3 p{(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z};
        c[static_cast<std::size_t>(i)] = point_of(b.world, p);
    }
    return c;
}

// 直方体の面 (ワールド): 中心 c、中心から 2 本の辺の半分 u・v
struct Face {
    Vec3 c, u, v;
};

std::array<Face, 6> faces(const Body& b) {
    const Vec3 lo = b.bounds.min, hi = b.bounds.max;
    const Vec3 mid = (lo + hi) * 0.5f, half = (hi - lo) * 0.5f;
    const Vec3 ex = vector_of(b.world, {half.x, 0.0f, 0.0f});
    const Vec3 ey = vector_of(b.world, {0.0f, half.y, 0.0f});
    const Vec3 ez = vector_of(b.world, {0.0f, 0.0f, half.z});
    const Vec3 c = point_of(b.world, mid);
    return {Face{c - ex, ey, ez}, Face{c + ex, ey, ez}, Face{c - ey, ex, ez},
            Face{c + ey, ex, ez}, Face{c - ez, ex, ey}, Face{c + ez, ex, ey}};
}

// 視線と面 (平行四辺形) の交点までの距離。当たらなければ負
float hit_face(const Face& f, const ViewRay& ray, Vec3& normal, Vec3& at) {
    Vec3 n = text3d::cross(f.u, f.v);
    const float nl = text3d::length(n);
    if (!(nl > 1e-6f)) return -1.0f;
    n = n * (1.0f / nl);
    const float denom = text3d::dot(ray.dir, n);
    if (std::abs(denom) < 1e-6f) return -1.0f;
    const float t = text3d::dot(f.c - ray.origin, n) / denom;
    if (!(t > 0.0f) || !std::isfinite(t)) return -1.0f;
    const Vec3 h = ray.origin + ray.dir * t;
    // h - c = a u + b v (u・v は直交とは限らない)
    const Vec3 w = h - f.c;
    const float uu = text3d::dot(f.u, f.u), uv = text3d::dot(f.u, f.v), vv = text3d::dot(f.v, f.v);
    const float det = uu * vv - uv * uv;
    if (!(std::abs(det) > 1e-12f)) return -1.0f;
    const float wu = text3d::dot(w, f.u), wv = text3d::dot(w, f.v);
    const float a = (wu * vv - wv * uv) / det, b = (wv * uu - wu * uv) / det;
    constexpr float kEdge = 1.0001f;
    if (std::abs(a) > kEdge || std::abs(b) > kEdge) return -1.0f;
    normal = denom < 0.0f ? n : -n;  // 視点の側
    at = h;
    return t;
}

}  // namespace

Bounds world_bounds(const Body& body) {
    const std::array<Vec3, 8> c = corners(body);
    Bounds b{c[0], c[0]};
    for (const Vec3& p : c) {
        b.min = {std::min(b.min.x, p.x), std::min(b.min.y, p.y), std::min(b.min.z, p.z)};
        b.max = {std::max(b.max.x, p.x), std::max(b.max.y, p.y), std::max(b.max.z, p.z)};
    }
    return b;
}

std::vector<Vec3> snap_points(const Body& body) {
    std::vector<Vec3> pts;
    pts.reserve(15);
    const Vec3 lo = body.bounds.min, hi = body.bounds.max, mid = (lo + hi) * 0.5f;
    pts.push_back(point_of(body.world, mid));
    for (const Vec3& c : corners(body)) pts.push_back(c);
    for (int k = 0; k < 3; ++k) {
        for (int s = 0; s < 2; ++s) {
            Vec3 p = mid;
            const float v = component(s ? hi : lo, k);
            (k == 0 ? p.x : k == 1 ? p.y : p.z) = v;
            pts.push_back(point_of(body.world, p));
        }
    }
    return pts;
}

SnapResult snap_to_bodies(const Body& moved, std::span<const Body> others, const FrameCamera& camera, float width,
                          float height, Vec2 mouse, float radius_px, Vec3 grab, const Vec3* axis) {
    SnapResult r;
    if (others.empty()) return r;
    // 点: マウスに一番近く写る点
    float best = radius_px * radius_px;
    bool found = false;
    Vec3 target{};
    for (const Body& b : others) {
        for (const Vec3& p : snap_points(b)) {
            const text3d::ScreenPoint s = text3d::project_to_screen(camera.view_proj, p, width, height);
            if (!s.visible) continue;
            const float dx = s.x - mouse.x, dy = s.y - mouse.y, d2 = dx * dx + dy * dy;
            if (d2 <= best) {
                best = d2;
                target = p;
                found = true;
            }
        }
    }
    if (found) {
        // 動かしている物の点のうち、合わせるもの (軸があれば、その軸で動かして一番近づくもの)
        float near = std::numeric_limits<float>::infinity();
        Vec3 offset{};
        for (const Vec3& s : snap_points(moved)) {
            Vec3 d = target - s;
            float miss = 0.0f;
            if (axis) {
                const Vec3 along = *axis * text3d::dot(d, *axis);
                miss = text3d::length(d - along);
                d = along;
            } else {
                miss = text3d::length(d);
            }
            if (miss < near) {
                near = miss;
                offset = d;
            }
        }
        r.kind = SnapKind::Point;
        r.at = target;
        r.offset = offset;
        return r;
    }
    // 面: 視線が一番手前で当たる面
    const ViewRay ray = view_ray(camera, width, height, mouse);
    if (!ray.ok) return r;
    float nearest = std::numeric_limits<float>::infinity();
    Vec3 n{}, h{};
    for (const Body& b : others) {
        for (const Face& f : faces(b)) {
            Vec3 fn, fh;
            const float t = hit_face(f, ray, fn, fh);
            if (t > 0.0f && t < nearest) {
                nearest = t;
                n = fn;
                h = fh;
            }
        }
    }
    if (!std::isfinite(nearest)) return r;
    // 動かしている物の、面の向きに一番奥 (面に先に触れる) の角
    const std::array<Vec3, 8> mc = corners(moved);
    Vec3 deep = mc[0];
    for (const Vec3& c : mc) {
        if (text3d::dot(c, n) < text3d::dot(deep, n)) deep = c;
    }
    const float gap = text3d::dot(h - deep, n);  // 面までの距離 (面の向きに)
    if (axis) {
        const float an = text3d::dot(*axis, n);
        if (std::abs(an) < 0.2f) return r;  // 軸が面とほぼ平行: その向きに動かしても面に付かない
        r.offset = *axis * (gap / an);
    } else {
        const Vec3 slide = (h - grab) - n * text3d::dot(h - grab, n);
        r.offset = slide + n * gap;
    }
    r.kind = SnapKind::Face;
    r.at = h;
    r.normal = n;
    return r;
}

std::vector<float> align_offsets(std::span<const Bounds> boxes, int axis, AlignEdge edge,
                                 std::optional<std::size_t> anchor) {
    std::vector<float> out(boxes.size(), 0.0f);
    if (boxes.empty()) return out;
    const auto lo = [&](std::size_t i) { return component(boxes[i].min, axis); };
    const auto hi = [&](std::size_t i) { return component(boxes[i].max, axis); };
    const auto pick = [&](float a, float b) {
        return edge == AlignEdge::Min ? a : edge == AlignEdge::Max ? b : (a + b) * 0.5f;
    };
    float goal = 0.0f;
    if (anchor && *anchor < boxes.size()) {
        goal = pick(lo(*anchor), hi(*anchor));
    } else {
        float a = lo(0), b = hi(0);
        for (std::size_t i = 1; i < boxes.size(); ++i) {
            a = std::min(a, lo(i));
            b = std::max(b, hi(i));
        }
        goal = pick(a, b);
    }
    for (std::size_t i = 0; i < boxes.size(); ++i) out[i] = goal - pick(lo(i), hi(i));
    return out;
}

std::vector<float> distribute_offsets(std::span<const Bounds> boxes, int axis, Spacing mode) {
    const std::size_t n = boxes.size();
    std::vector<float> out(n, 0.0f);
    if (n < 3) return out;
    const auto lo = [&](std::size_t i) { return component(boxes[i].min, axis); };
    const auto hi = [&](std::size_t i) { return component(boxes[i].max, axis); };
    const auto center = [&](std::size_t i) { return (lo(i) + hi(i)) * 0.5f; };
    std::vector<std::size_t> order(n);
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return center(a) < center(b); });
    const std::size_t first = order.front(), last = order.back();
    if (mode == Spacing::Centers) {
        const float c0 = center(first), c1 = center(last);
        for (std::size_t k = 1; k + 1 < n; ++k) {
            const float goal = c0 + (c1 - c0) * static_cast<float>(k) / static_cast<float>(n - 1);
            out[order[k]] = goal - center(order[k]);
        }
        return out;
    }
    // 隙間: 両端の外側の間から、物の大きさの合計を引いて等分する (負なら重なる)
    float sizes = 0.0f;
    for (std::size_t i = 0; i < n; ++i) sizes += hi(i) - lo(i);
    const float gap = ((hi(last) - lo(first)) - sizes) / static_cast<float>(n - 1);
    float at = hi(first) + gap;
    for (std::size_t k = 1; k + 1 < n; ++k) {
        const std::size_t i = order[k];
        out[i] = at - lo(i);
        at += (hi(i) - lo(i)) + gap;
    }
    return out;
}

}  // namespace scene3d
