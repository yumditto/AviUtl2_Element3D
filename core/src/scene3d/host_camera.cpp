#include "scene3d/host_camera.hpp"

#include <algorithm>
#include <cmath>

#include "text3d/camera.hpp"

namespace scene3d {

namespace {

bool finite(text3d::Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

constexpr float kPi = 3.14159265358979f;

}  // namespace

Camera camera_from_host(const HostCamera& host, float host_height, const Camera& base) {
    Camera c = base;
    if (finite(host.eye) && finite(host.target) && text3d::length(host.target - host.eye) > 1e-3f) {
        c.position = host.eye;
        c.target = host.target;
    }
    if (std::isfinite(host.screen_distance) && host.screen_distance > 0.0f && std::isfinite(host_height) &&
        host_height > 0.0f) {
        c.fov = std::clamp(text3d::fov_y_from_focal_px(host_height, host.screen_distance), 1.0f, 170.0f);
    }

    // 傾き: look_at が決める画面下 (世界の y下 を目安にしたもの) から、本体の上方向の逆 (画面下) まで何度回すか
    float roll = 0.0f;
    const text3d::Vec3 f = text3d::normalize(c.target - c.position);
    if (finite(host.up) && text3d::length(f) > 0.0f) {
        text3d::Vec3 r = text3d::cross(text3d::Vec3{0.0f, 1.0f, 0.0f}, f);
        if (text3d::length(r) < 1e-6f) {
            r = text3d::cross(text3d::Vec3{0.0f, 0.0f, 1.0f}, f);
            if (text3d::length(r) < 1e-6f) r = {1.0f, 0.0f, 0.0f};
        }
        r = text3d::normalize(r);
        const text3d::Vec3 d = text3d::cross(f, r);
        // 上方向を視線に直交する面へ落とし、その逆を「画面下」にする
        const text3d::Vec3 down = -(host.up - f * text3d::dot(host.up, f));
        if (text3d::length(down) > 1e-6f) {
            roll = std::atan2(text3d::dot(down, r), text3d::dot(down, d)) * (180.0f / kPi);
        }
    }
    if (std::isfinite(host.tilt)) roll += host.tilt;
    // -180〜180 に収める
    roll = std::remainder(roll, 360.0f);
    c.roll = roll;
    return c;
}

}  // namespace scene3d
