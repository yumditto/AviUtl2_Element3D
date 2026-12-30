#include "scene3d/view_pivot.hpp"

#include <algorithm>
#include <cmath>

#include "scene3d/view_axes.hpp"

namespace scene3d {

namespace {

using text3d::Vec3;

constexpr double kDeg = 180.0 / 3.14159265358979323846;

// 何百回も続けて回す・寄るので、途中の計算は倍精度で行う
struct Vec3d {
    double x = 0.0, y = 0.0, z = 0.0;
};
Vec3d wide(Vec3 v) { return {v.x, v.y, v.z}; }
Vec3 narrow(Vec3d v) { return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)}; }
Vec3d operator+(Vec3d a, Vec3d b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3d operator-(Vec3d a, Vec3d b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3d operator*(Vec3d a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(Vec3d a, Vec3d b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double length(Vec3d a) { return std::sqrt(dot(a, a)); }
bool finite(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// 視線と、注視点までの距離。視点と注視点が同じなら奥向き (make_frame_camera と同じ)
struct Sight {
    Vec3d forward{0.0, 0.0, 1.0};
    double distance = 1.0;
};
Sight sight_of(const Camera& c) {
    const Vec3d d = wide(c.target) - wide(c.position);
    const double len = length(d);
    if (!(len >= 1e-3)) return {};
    return {d * (1.0 / len), len};
}

// 画面の右・下・奥の向き (傾きは含まない)。text3d::orbit_eye と同じ角度の決まり
struct ViewAxes {
    Vec3d right, down, forward;
};
ViewAxes axes_at(double yaw_deg, double pitch_deg) {
    const double sy = std::sin(yaw_deg / kDeg), cy = std::cos(yaw_deg / kDeg);
    const double sp = std::sin(pitch_deg / kDeg), cp = std::cos(pitch_deg / kDeg);
    return {{cy, 0.0, -sy}, {-sp * sy, cp, -sp * cy}, {cp * sy, sp, cp * cy}};
}

}  // namespace

bool orbit_camera_around(Camera& camera, const std::optional<Vec3>& center, float yaw_deg, float pitch_deg) {
    if (!center) return orbit_camera(camera, yaw_deg, pitch_deg);
    if (!finite(*center) || !finite(camera.position) || !finite(camera.target) || !std::isfinite(yaw_deg) || !std::isfinite(pitch_deg)) return false;
    const Sight sight = sight_of(camera);
    const Vec3d f = sight.forward;
    // 真上・真下では、text3d::look_at が選ぶ画面の右に合わせる (絵が急に回らないように)
    const bool vertical = std::hypot(f.x, f.z) < 1e-6;
    const double yaw = vertical ? (f.y > 0.0 ? 180.0 : 0.0) : std::atan2(f.x, f.z) * kDeg;
    const double pitch = std::asin(std::clamp(f.y, -1.0, 1.0)) * kDeg;
    const ViewAxes from = axes_at(yaw, pitch);
    const ViewAxes to = axes_at(yaw + yaw_deg, std::clamp(pitch + pitch_deg, -static_cast<double>(kOrbitPitchMax), static_cast<double>(kOrbitPitchMax)));
    // 中心の、画面の右・下・奥への離れ方を変えない所へカメラを置く
    const Vec3d away = wide(*center) - wide(camera.position);
    const Vec3d eye = wide(*center) - (to.right * dot(away, from.right) + to.down * dot(away, from.down) + to.forward * dot(away, from.forward));
    camera.position = narrow(eye);
    camera.target = narrow(eye + to.forward * sight.distance);
    return true;
}

bool dolly_camera(Camera& camera, const std::optional<Vec3>& center, float scale) {
    if (!(scale > 0.0f) || !std::isfinite(scale)) return false;
    if (!center) {
        const Vec3 d = camera.position - camera.target;
        const float now = text3d::length(d);
        if (!(now > 0.0f)) return false;
        camera.position = camera.target + d * (std::clamp(now * scale, kDollyNear, kDollyFar) / now);
        return true;
    }
    if (!finite(*center) || !finite(camera.position) || !finite(camera.target)) return false;
    const Sight sight = sight_of(camera);
    const Vec3d away = wide(*center) - wide(camera.position);
    const double depth = dot(away, sight.forward);
    if (!(depth > 0.0)) return false;
    // もう限りより近ければ、それ以上は寄らない (押し戻しもしない)。限りの手前の丸めの分では動かさない
    const double k = std::clamp(static_cast<double>(scale), std::min(kDollyNear / depth, 1.0), std::max(kDollyFar / depth, 1.0));
    if (scale < 1.0f ? depth <= kDollyNear * 1.001 : depth >= kDollyFar * 0.999) return false;
    const double gap = std::log(sight.distance / depth), step = std::fabs(std::log(k));
    const double distance = depth * k * std::exp(gap - std::clamp(gap, -step, step));
    const Vec3d eye = wide(*center) - away * k;
    camera.position = narrow(eye);
    camera.target = narrow(eye + sight.forward * distance);
    return true;
}

std::optional<Vec3> point_at_depth(const FrameCamera& camera, float width, float height, text3d::Vec2 p, float depth) {
    // 投影の行列の行は、画面の右・上・奥の向き (互いに直角) に倍率を掛けたもの。逆行列から求めると (view_ray)、視点が原点から遠いときに
    // 近くの面と遠くの面の引き算で桁が落ち、画面で 1 px ほどずれる
    const auto row = [&](int i) { return wide({camera.view_proj.m[i][0], camera.view_proj.m[i][1], camera.view_proj.m[i][2]}); };
    const Vec3d x = row(0), y = row(1), forward = row(3);
    const double across = p.x / std::max(width, 1.0f) * 2.0 - 1.0, up = 1.0 - p.y / std::max(height, 1.0f) * 2.0;
    const Vec3 at = narrow(wide(camera.eye) + (forward + x * (across / dot(x, x)) + y * (up / dot(y, y))) * depth);
    return finite(at) ? std::optional(at) : std::nullopt;
}

float view_depth(const FrameCamera& camera, Vec3 p) {
    const auto& f = camera.view_proj.m[3];
    return text3d::dot(p - camera.eye, {f[0], f[1], f[2]});
}

std::optional<text3d::Bounds> merged_bounds(std::span<const text3d::Bounds> boxes) {
    if (boxes.empty()) return std::nullopt;
    text3d::Bounds all = boxes.front();
    for (const text3d::Bounds& b : boxes) {
        all.min = {std::min(all.min.x, b.min.x), std::min(all.min.y, b.min.y), std::min(all.min.z, b.min.z)};
        all.max = {std::max(all.max.x, b.max.x), std::max(all.max.y, b.max.y), std::max(all.max.z, b.max.z)};
    }
    return all;
}

}  // namespace scene3d
