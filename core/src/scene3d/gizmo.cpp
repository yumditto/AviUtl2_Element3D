#include "scene3d/gizmo.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace scene3d {

namespace {

using text3d::Mat3;
using text3d::Mat4;
using text3d::Vec2;
using text3d::Vec3;
using text3d::Vec4;

constexpr float kPi = 3.14159265358979f;
constexpr int kRingPoints = 64;
const float kNaN = std::numeric_limits<float>::quiet_NaN();

struct Projected {
    Vec2 p{};
    float w = 0.0f;
    bool visible = false;
};

Projected project(const Mat4& view_proj, Vec3 p, float width, float height) {
    const Vec4 c = view_proj * Vec4{p.x, p.y, p.z, 1.0f};
    Projected out;
    out.w = c.w;
    if (!(c.w > 1e-4f)) return out;
    out.p = {(c.x / c.w * 0.5f + 0.5f) * width, (0.5f - c.y / c.w * 0.5f) * height};
    out.visible = std::isfinite(out.p.x) && std::isfinite(out.p.y);
    return out;
}

Vec3 point_of(const Mat4& m, Vec3 p) {
    const Vec4 c = m * Vec4{p.x, p.y, p.z, 1.0f};
    return {c.x, c.y, c.z};
}

Mat3 linear_of(const Mat4& m) {
    Mat3 r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) r.m[i][j] = m.m[i][j];
    }
    return r;
}

Vec3 unit(Vec3 v, Vec3 fallback) {
    const float l = text3d::length(v);
    return l > 1e-8f && std::isfinite(l) ? v * (1.0f / l) : fallback;
}

// 4x4 の逆行列 (掃き出し法)。逆が無ければ false
bool invert(const Mat4& in, Mat4& out) {
    double a[4][8];
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            a[i][j] = in.m[i][j];
            a[i][j + 4] = i == j ? 1.0 : 0.0;
        }
    }
    for (int c = 0; c < 4; ++c) {
        int pivot = c;
        for (int r = c + 1; r < 4; ++r) {
            if (std::abs(a[r][c]) > std::abs(a[pivot][c])) pivot = r;
        }
        if (std::abs(a[pivot][c]) < 1e-12) return false;
        if (pivot != c) {
            for (int j = 0; j < 8; ++j) std::swap(a[c][j], a[pivot][j]);
        }
        const double d = a[c][c];
        for (int j = 0; j < 8; ++j) a[c][j] /= d;
        for (int r = 0; r < 4; ++r) {
            if (r == c) continue;
            const double f = a[r][c];
            if (f == 0.0) continue;
            for (int j = 0; j < 8; ++j) a[r][j] -= f * a[c][j];
        }
    }
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) out.m[i][j] = static_cast<float>(a[i][j + 4]);
    }
    return true;
}

// 3x3 の逆行列。逆が無ければ単位行列
Mat3 invert3(const Mat3& m) {
    const auto& a = m.m;
    const float det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                      a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    if (!(std::abs(det) > 1e-12f)) return Mat3{};
    const float k = 1.0f / det;
    Mat3 r;
    r.m[0][0] = (a[1][1] * a[2][2] - a[1][2] * a[2][1]) * k;
    r.m[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) * k;
    r.m[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) * k;
    r.m[1][0] = (a[1][2] * a[2][0] - a[1][0] * a[2][2]) * k;
    r.m[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) * k;
    r.m[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) * k;
    r.m[2][0] = (a[1][0] * a[2][1] - a[1][1] * a[2][0]) * k;
    r.m[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) * k;
    r.m[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) * k;
    return r;
}

using Ray = ViewRay;

Ray screen_ray(const FrameCamera& camera, float width, float height, Vec2 p) {
    Ray ray;
    Mat4 inv;
    if (!invert(camera.view_proj, inv)) return ray;
    const float nx = p.x / std::max(width, 1.0f) * 2.0f - 1.0f;
    const float ny = 1.0f - p.y / std::max(height, 1.0f) * 2.0f;
    const Vec4 a = inv * Vec4{nx, ny, 0.0f, 1.0f};
    const Vec4 b = inv * Vec4{nx, ny, 1.0f, 1.0f};
    if (std::abs(a.w) < 1e-12f || std::abs(b.w) < 1e-12f) return ray;
    const Vec3 pa{a.x / a.w, a.y / a.w, a.z / a.w};
    const Vec3 pb{b.x / b.w, b.y / b.w, b.z / b.w};
    ray.origin = pa;
    ray.dir = unit(pb - pa, {0.0f, 0.0f, 1.0f});
    ray.ok = true;
    return ray;
}

// 軸 (origin + t × axis) のうち、視線に一番近い点の t。軸が視線と平行なら false
bool closest_on_axis(Vec3 origin, Vec3 axis, const Ray& ray, float& t) {
    const Vec3 w0 = origin - ray.origin;
    const float b = text3d::dot(axis, ray.dir);
    const float c = text3d::dot(ray.dir, ray.dir);
    const float d = text3d::dot(axis, w0);
    const float e = text3d::dot(ray.dir, w0);
    const float denom = text3d::dot(axis, axis) * c - b * b;
    if (std::abs(denom) < 1e-6f) return false;
    t = (b * e - c * d) / denom;
    return std::isfinite(t);
}

// 視線と面 (点 p・向き n) の交点
bool hit_plane(Vec3 p, Vec3 n, const Ray& ray, Vec3& out) {
    const float d = text3d::dot(ray.dir, n);
    if (std::abs(d) < 1e-6f) return false;
    const float s = text3d::dot(p - ray.origin, n) / d;
    out = ray.origin + ray.dir * s;
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

float snap_to(float v, float step) { return step > 0.0f ? std::round(v / step) * step : v; }

float dist_to_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a, ap = p - a;
    const float len2 = ab.x * ab.x + ab.y * ab.y;
    float t = len2 > 0.0f ? (ap.x * ab.x + ap.y * ab.y) / len2 : 0.0f;
    t = std::clamp(t, 0.0f, 1.0f);
    const float dx = a.x + ab.x * t - p.x, dy = a.y + ab.y * t - p.y;
    return std::sqrt(dx * dx + dy * dy);
}

// 移動・回転・拡大縮小の持ち手の向き (ワールド)
std::array<Vec3, 3> handle_axes(const Object& o, GizmoMode mode, const Mat3& parent) {
    const Vec3 ex{1.0f, 0.0f, 0.0f}, ey{0.0f, 1.0f, 0.0f}, ez{0.0f, 0.0f, 1.0f};
    std::array<Vec3, 3> a{ex, ey, ez};
    const Vec3 r = o.transform.rotation;
    if (mode == GizmoMode::Rotate) {
        // R = Rz Ry Rx。rx を変える = (Rz Ry) X まわり、ry = Rz Y まわり、rz = Z まわり
        const Mat3 rz = text3d::rotation_z(r.z);
        const Mat3 rzy = rz * text3d::rotation_y(r.y);
        a = {rzy * ex, rz * ey, ez};
    } else if (mode == GizmoMode::Scale) {
        const Mat3 rot = text3d::rotation_xyz(r.x, r.y, r.z);
        a = {rot * ex, rot * ey, rot * ez};
    }
    if (mode != GizmoMode::Move) {
        for (Vec3& v : a) v = parent * v;  // 親の座標 → ワールド
    }
    return {unit(a[0], ex), unit(a[1], ey), unit(a[2], ez)};
}

float component(Vec3 v, int k) { return k == 0 ? v.x : k == 1 ? v.y : v.z; }

int axis_index(GizmoHandle h) {
    switch (h) {
        case GizmoHandle::X: return 0;
        case GizmoHandle::Y: return 1;
        case GizmoHandle::Z: return 2;
        default: return -1;
    }
}

}  // namespace

ViewRay view_ray(const FrameCamera& camera, float width, float height, Vec2 p) { return screen_ray(camera, width, height, p); }

Mat3 parent_linear(const Scene& scene, const Object& object) {
    if (object.parent.empty()) return Mat3{};
    const Object* p = find_object(scene, object.parent);
    if (!p || p == &object) return Mat3{};
    return linear_of(world_matrix(scene, *p));
}

GizmoFrame make_gizmo(const Scene& scene, const Object& object, GizmoMode mode, const FrameCamera& camera, float width,
                      float height, float size_px) {
    GizmoFrame g;
    const Mat4 world = world_matrix(scene, object);
    g.origin_world = point_of(world, object.transform.pivot);
    const Projected o = project(camera.view_proj, g.origin_world, width, height);
    // 視点のすぐ近く (近くの面より手前) も出さない: 描画カメラで見ているときのそのカメラ自身のように、
    // 視点とほぼ同じ所の原点は、少し動くだけで画面のどこにでも写ってしまう (再生中の点滅の元)
    if (!o.visible || o.w < camera.near_z) return g;
    g.visible = true;
    g.origin = o.p;
    // 画面で size_px に見える長さ: 長さ × 焦点距離 / 奥行き = px
    g.length_world = size_px * o.w / std::max(camera.focal_px, 1e-3f);
    g.axes = handle_axes(object, mode, parent_linear(scene, object));
    for (int i = 0; i < 3; ++i) {
        const Projected t = project(camera.view_proj, g.origin_world + g.axes[static_cast<std::size_t>(i)] * g.length_world,
                                    width, height);
        g.tips[static_cast<std::size_t>(i)] = t.p;
        g.tip_visible[static_cast<std::size_t>(i)] = t.visible;
    }
    if (mode == GizmoMode::Rotate) {
        for (int i = 0; i < 3; ++i) {
            const Vec3 a = g.axes[static_cast<std::size_t>(i)];
            // a に垂直な 2 本 (u, v)
            const Vec3 helper = std::abs(a.x) < 0.9f ? Vec3{1.0f, 0.0f, 0.0f} : Vec3{0.0f, 1.0f, 0.0f};
            const Vec3 u = unit(text3d::cross(a, helper), {0.0f, 1.0f, 0.0f});
            const Vec3 v = text3d::cross(a, u);
            std::vector<Vec2>& ring = g.rings[static_cast<std::size_t>(i)];
            ring.reserve(kRingPoints + 1);
            for (int k = 0; k <= kRingPoints; ++k) {
                const float t = 2.0f * kPi * static_cast<float>(k) / static_cast<float>(kRingPoints);
                const Vec3 p = g.origin_world + (u * std::cos(t) + v * std::sin(t)) * g.length_world;
                const Projected s = project(camera.view_proj, p, width, height);
                ring.push_back(s.visible ? s.p : Vec2{kNaN, kNaN});
            }
        }
    }
    return g;
}

GizmoHandle hit_gizmo(const GizmoFrame& g, GizmoMode mode, Vec2 mouse, float tolerance_px, float center_px) {
    if (!g.visible) return GizmoHandle::None;
    const bool has_center = mode != GizmoMode::Rotate;
    if (has_center && std::abs(mouse.x - g.origin.x) <= center_px && std::abs(mouse.y - g.origin.y) <= center_px) {
        return GizmoHandle::All;
    }
    float best = tolerance_px;
    GizmoHandle hit = GizmoHandle::None;
    constexpr GizmoHandle kHandles[3] = {GizmoHandle::X, GizmoHandle::Y, GizmoHandle::Z};
    for (std::size_t i = 0; i < 3; ++i) {
        float d = std::numeric_limits<float>::infinity();
        if (mode == GizmoMode::Rotate) {
            const std::vector<Vec2>& ring = g.rings[i];
            for (std::size_t k = 1; k < ring.size(); ++k) {
                if (std::isnan(ring[k - 1].x) || std::isnan(ring[k].x)) continue;
                d = std::min(d, dist_to_segment(mouse, ring[k - 1], ring[k]));
            }
        } else if (g.tip_visible[i]) {
            d = dist_to_segment(mouse, g.origin, g.tips[i]);
        }
        if (d <= best) {
            best = d;
            hit = kHandles[i];
        }
    }
    return hit;
}

GizmoDrag begin_gizmo_drag(const Scene& scene, const Object& object, GizmoMode mode, GizmoHandle handle,
                           const GizmoFrame& frame, Vec2 mouse) {
    GizmoDrag d;
    d.mode = mode;
    d.handle = handle;
    d.start = object.transform;
    d.frame = frame;
    d.parent = parent_linear(scene, object);
    d.mouse_start = mouse;
    d.last_angle = std::atan2(mouse.y - frame.origin.y, mouse.x - frame.origin.x);
    return d;
}

Transform drag_gizmo(GizmoDrag& d, const FrameCamera& camera, float width, float height, Vec2 mouse,
                     const GizmoSnap& snap) {
    Transform t = d.start;
    const GizmoFrame& g = d.frame;
    const int i = axis_index(d.handle);
    const auto comp = [](Vec3& v, int k) -> float& { return k == 0 ? v.x : k == 1 ? v.y : v.z; };
    switch (d.mode) {
        case GizmoMode::Move: {
            const Ray r0 = screen_ray(camera, width, height, d.mouse_start);
            const Ray r1 = screen_ray(camera, width, height, mouse);
            if (!r0.ok || !r1.ok) return t;
            Vec3 delta{};
            if (i >= 0) {
                const Vec3 axis = g.axes[static_cast<std::size_t>(i)];
                float t0 = 0.0f, t1 = 0.0f;
                if (!closest_on_axis(g.origin_world, axis, r0, t0) || !closest_on_axis(g.origin_world, axis, r1, t1)) return t;
                float amount = t1 - t0;
                if (snap.on) {
                    // ワールドのグリッド: ピボットの置き場所のその軸の値を刻みに合わせる (移動の軸はワールドの軸)
                    const float from = component(g.origin_world, i);
                    amount = snap_to(from + amount, snap.move) - from;
                }
                delta = axis * amount;
            } else {
                // 画面に平行な面で動かす
                const Vec3 n = unit(camera.target - camera.eye, {0.0f, 0.0f, 1.0f});
                Vec3 p0, p1;
                if (!hit_plane(g.origin_world, n, r0, p0) || !hit_plane(g.origin_world, n, r1, p1)) return t;
                delta = p1 - p0;
                if (snap.on) {
                    const Vec3 o = g.origin_world + delta;
                    delta = Vec3{snap_to(o.x, snap.move), snap_to(o.y, snap.move), snap_to(o.z, snap.move)} - g.origin_world;
                }
            }
            // ワールドで動かした量 → 親の座標
            t.position = t.position + invert3(d.parent) * delta;
            return t;
        }
        case GizmoMode::Rotate: {
            if (i < 0) return t;
            const float a = std::atan2(mouse.y - g.origin.y, mouse.x - g.origin.x);
            float step = a - d.last_angle;
            while (step > kPi) step -= 2.0f * kPi;
            while (step < -kPi) step += 2.0f * kPi;
            d.last_angle = a;
            d.turned += step;
            // 画面は y が下。軸の先の側から見ると、正の回転は画面で反時計回り (角度が減る向き) に見える
            const Vec3 axis = g.axes[static_cast<std::size_t>(i)];
            const bool facing = text3d::dot(axis, camera.eye - g.origin_world) > 0.0f;
            float deg = d.turned * (180.0f / kPi) * (facing ? -1.0f : 1.0f);
            if (snap.on) deg = snap_to(deg, snap.angle);
            comp(t.rotation, i) += deg;
            return t;
        }
        case GizmoMode::Scale: {
            const Vec2 o = g.origin;
            const Vec2 m0 = d.mouse_start - o, m1 = mouse - o;
            if (i >= 0) {
                const Vec2 dir = g.tips[static_cast<std::size_t>(i)] - o;
                const float s0 = m0.x * dir.x + m0.y * dir.y;
                if (std::abs(s0) < 1e-3f) return t;
                float ratio = (m1.x * dir.x + m1.y * dir.y) / s0;
                float& s = comp(t.scale, i);
                float v = s * ratio;
                if (snap.on) v = snap_to(v, snap.scale);
                s = std::max(v, 0.001f);
            } else {
                const float l0 = std::sqrt(m0.x * m0.x + m0.y * m0.y);
                if (l0 < 1e-3f) return t;
                const float ratio = std::sqrt(m1.x * m1.x + m1.y * m1.y) / l0;
                for (int k = 0; k < 3; ++k) {
                    float v = comp(t.scale, k) * ratio;
                    if (snap.on) v = snap_to(v, snap.scale);
                    comp(t.scale, k) = std::max(v, 0.001f);
                }
            }
            return t;
        }
    }
    return t;
}

void move_pivot_keep_place(Transform& t, Vec3 new_pivot) {
    // 見た目の場所 = position + RS (v - pivot)。pivot を変えても同じになるよう position をずらす
    const Mat4 m = transform_matrix(t);
    const Mat3 rs = linear_of(m);
    t.position = t.position + rs * (new_pivot - t.pivot);
    t.pivot = new_pivot;
}

std::array<ScreenEdge, 12> bounds_edges(const Mat4& world, const text3d::Bounds& b, const FrameCamera& camera,
                                        float width, float height) {
    std::array<Projected, 8> c;
    std::array<Vec3, 8> wc;
    for (int k = 0; k < 8; ++k) {
        const Vec3 p{(k & 1) ? b.max.x : b.min.x, (k & 2) ? b.max.y : b.min.y, (k & 4) ? b.max.z : b.min.z};
        wc[static_cast<std::size_t>(k)] = point_of(world, p);
        c[static_cast<std::size_t>(k)] = project(camera.view_proj, wc[static_cast<std::size_t>(k)], width, height);
    }
    // 6 面が視点を向いているか。面 = 軸 (0 x・1 y・2 z) と側 (0 小さい側・1 大きい側)、番号 axis * 2 + side。
    // 外向きは行列で写した軸の向きで決める (厚みが 0 の箱でも決まる)。面積が 0 の面は隠さない側に倒す
    const Vec3 origin_w = point_of(world, Vec3{});
    const std::array<Vec3, 3> axis_w = {point_of(world, Vec3{1.0f, 0.0f, 0.0f}) - origin_w,
                                        point_of(world, Vec3{0.0f, 1.0f, 0.0f}) - origin_w,
                                        point_of(world, Vec3{0.0f, 0.0f, 1.0f}) - origin_w};
    std::array<bool, 6> facing{};
    for (int axis = 0; axis < 3; ++axis) {
        const int bit = 1 << axis, u = 1 << ((axis + 1) % 3), v = 1 << ((axis + 2) % 3);
        for (int side = 0; side < 2; ++side) {
            const int base = side ? bit : 0;
            const Vec3 a = wc[static_cast<std::size_t>(base)], pu = wc[static_cast<std::size_t>(base | u)],
                       pv = wc[static_cast<std::size_t>(base | v)], puv = wc[static_cast<std::size_t>(base | u | v)];
            const Vec3 center = (a + pu + pv + puv) * 0.25f;
            Vec3 n = text3d::cross(pu - a, pv - a);
            const float area = text3d::length(n);
            const float scale = text3d::length(pu - a) + text3d::length(pv - a);
            bool face = true;
            if (area > 1e-6f * scale * scale) {
                const Vec3 out_dir = side ? axis_w[static_cast<std::size_t>(axis)] : -axis_w[static_cast<std::size_t>(axis)];
                if (text3d::dot(n, out_dir) < 0.0f) n = -n;  // 外向きに
                face = text3d::dot(n, camera.eye - center) > 0.0f;
            }
            facing[static_cast<std::size_t>(axis * 2 + side)] = face;
        }
    }
    constexpr int kEdges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                                   {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    std::array<ScreenEdge, 12> out;
    for (std::size_t e = 0; e < 12; ++e) {
        const Projected& a = c[static_cast<std::size_t>(kEdges[e][0])];
        const Projected& z = c[static_cast<std::size_t>(kEdges[e][1])];
        // 辺に沿わない 2 軸の面 (どちらかが視点を向いていれば見える辺)
        const int k0 = kEdges[e][0], along = kEdges[e][0] ^ kEdges[e][1];
        bool seen = false;
        for (int axis = 0; axis < 3; ++axis) {
            if ((1 << axis) == along) continue;
            const int side = (k0 >> axis) & 1;
            seen = seen || facing[static_cast<std::size_t>(axis * 2 + side)];
        }
        out[e] = {a.p, z.p, a.visible && z.visible && seen};
    }
    return out;
}

Transform typed_gizmo(const GizmoDrag& d, float amount) {
    Transform t = d.start;
    const int i = axis_index(d.handle);
    const auto comp = [](Vec3& v, int k) -> float& { return k == 0 ? v.x : k == 1 ? v.y : v.z; };
    if (!std::isfinite(amount)) return t;
    switch (d.mode) {
        case GizmoMode::Move:
            if (i >= 0) t.position = t.position + invert3(d.parent) * (d.frame.axes[static_cast<std::size_t>(i)] * amount);
            break;
        case GizmoMode::Rotate:
            if (i >= 0) comp(t.rotation, i) += amount;
            break;
        case GizmoMode::Scale:
            for (int k = 0; k < 3; ++k) {
                if (i >= 0 && k != i) continue;
                comp(t.scale, k) = std::max(comp(t.scale, k) * amount, 0.001f);
            }
            break;
    }
    return t;
}

Vec3 world_to_parent(const Mat3& parent, Vec3 world_delta) { return invert3(parent) * world_delta; }

Transform follow_gizmo(const GizmoDrag& lead, const Transform& lead_now, const Transform& start, const Mat3& parent) {
    Transform t = start;
    switch (lead.mode) {
        case GizmoMode::Move:
            t.position = t.position + world_to_parent(parent, lead.parent * (lead_now.position - lead.start.position));
            break;
        case GizmoMode::Rotate:
            t.rotation = t.rotation + (lead_now.rotation - lead.start.rotation);
            break;
        case GizmoMode::Scale: {
            const auto ratio = [](float now, float from) { return std::abs(from) > 1e-6f ? now / from : 1.0f; };
            t.scale = {std::max(t.scale.x * ratio(lead_now.scale.x, lead.start.scale.x), 0.001f),
                       std::max(t.scale.y * ratio(lead_now.scale.y, lead.start.scale.y), 0.001f),
                       std::max(t.scale.z * ratio(lead_now.scale.z, lead.start.scale.z), 0.001f)};
            break;
        }
    }
    return t;
}

}  // namespace scene3d
