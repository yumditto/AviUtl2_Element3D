#include "scene3d/view_axes.hpp"

#include <algorithm>
#include <cmath>

#include "text3d/camera.hpp"

namespace scene3d {

namespace {

constexpr float kDeg = 3.14159265358979f / 180.0f;

float finite_or(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

// -180〜180
float wrap_deg(float v) {
    v = std::fmod(v, 360.0f);
    return v > 180.0f ? v - 360.0f : v < -180.0f ? v + 360.0f : v;
}

}  // namespace

std::array<AxisBall, 6> axis_balls(const Camera& camera) {
    const CameraBasis b = camera_basis(camera.position, camera.target);
    // 傾きは描くときと同じ行列から取る (絵が時計回りに回る向き)
    text3d::Camera c;
    c.eye = camera.position;
    c.target = text3d::length(camera.target - camera.position) < 1e-3f ? camera.position + b.forward : camera.target;
    c.roll_deg = finite_or(camera.roll, 0.0f);
    const text3d::Mat4 v = text3d::view_matrix(c);
    std::array<AxisBall, 6> out;
    for (int i = 0; i < 6; ++i) {
        const int axis = i / 2;
        const float sign = i % 2 == 0 ? 1.0f : -1.0f;
        out[static_cast<std::size_t>(i)] = {axis, i % 2 == 1, {v.m[0][axis] * sign, v.m[1][axis] * sign}, v.m[2][axis] * sign};
    }
    std::stable_sort(out.begin(), out.end(), [](const AxisBall& a, const AxisBall& c2) { return a.depth > c2.depth; });
    return out;
}

std::optional<AxisBall> hit_axis_ball(const std::array<AxisBall, 6>& balls, text3d::Vec2 at, float radius) {
    for (auto it = balls.rbegin(); it != balls.rend(); ++it) {
        const float dx = it->at.x - at.x, dy = it->at.y - at.y;
        if (dx * dx + dy * dy <= radius * radius) return *it;
    }
    return std::nullopt;
}

bool orbit_camera(Camera& camera, float yaw_deg, float pitch_deg) {
    OrbitAngles a = orbit_angles(camera.target, camera.position);
    if (!(a.distance > 0.0f)) return false;
    a.yaw_deg += yaw_deg;
    a.pitch_deg = std::clamp(a.pitch_deg + pitch_deg, -kOrbitPitchMax, kOrbitPitchMax);
    camera.position = text3d::orbit_eye(camera.target, a.yaw_deg, a.pitch_deg, a.distance);
    return true;
}

std::optional<ViewTurn> turn_to_axis(const Camera& camera, int axis, bool negative) {
    const OrbitAngles now = orbit_angles(camera.target, camera.position);
    if (!(now.distance > 0.0f)) return std::nullopt;
    const float roll = wrap_deg(finite_or(camera.roll, 0.0f));
    const auto turn = [&](bool minus) {
        ViewTurn t;
        t.yaw_from = now.yaw_deg;
        t.pitch_from = now.pitch_deg;
        t.roll_from = roll;
        float yaw = 0.0f;  // 正面 (Z の−の側から) は 0
        if (axis == 0) yaw = minus ? 90.0f : -90.0f;
        if (axis == 1) t.pitch_to = minus ? kOrbitPitchMax : -kOrbitPitchMax;  // Y は下が＋
        if (axis == 2) yaw = minus ? 0.0f : 180.0f;
        t.yaw_to = t.yaw_from + wrap_deg(yaw - t.yaw_from);
        return t;
    };
    const ViewTurn t = turn(negative);
    const auto near_to = [](float a, float b) { return std::fabs(a - b) < 0.5f; };
    const bool there = near_to(t.yaw_from, t.yaw_to) && near_to(t.pitch_from, t.pitch_to) && near_to(t.roll_from, 0.0f);
    return there ? turn(!negative) : t;
}

void apply_turn(Camera& camera, const ViewTurn& turn, float t) {
    const float distance = text3d::length(camera.position - camera.target);
    if (!(distance > 0.0f)) return;
    const float x = std::clamp(t, 0.0f, 1.0f);
    const float k = x * x * (3.0f - 2.0f * x);
    const auto mix = [k](float a, float b) { return k >= 1.0f ? b : a + (b - a) * k; };
    camera.position = text3d::orbit_eye(camera.target, mix(turn.yaw_from, turn.yaw_to), mix(turn.pitch_from, turn.pitch_to), distance);
    camera.roll = mix(turn.roll_from, 0.0f);
}

}  // namespace scene3d
