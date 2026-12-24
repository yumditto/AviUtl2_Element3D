#include "scene3d/camera_object.hpp"

#include <algorithm>
#include <cmath>
#include <set>

#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/light.hpp"
#include "text3d/camera.hpp"

namespace scene3d {

namespace {

text3d::Vec3 apply(const text3d::Mat4& m, text3d::Vec3 p) {
    return {m.m[0][0] * p.x + m.m[0][1] * p.y + m.m[0][2] * p.z + m.m[0][3],
            m.m[1][0] * p.x + m.m[1][1] * p.y + m.m[1][2] * p.z + m.m[1][3],
            m.m[2][0] * p.x + m.m[2][1] * p.y + m.m[2][2] * p.z + m.m[2][3]};
}

}  // namespace

text3d::Vec3 parent_to_world(const Scene& scene, const Object& object, text3d::Vec3 local) {
    if (object.parent.empty()) return local;
    return apply(parent_world(scene, object), local);
}

text3d::Vec3 world_to_parent(const Scene& scene, const Object& object, text3d::Vec3 world) {
    if (object.parent.empty()) return world;
    const text3d::Mat4 pw = parent_world(scene, object);
    // pw の 3x3 (回転・拡大率) で解く
    const double a = pw.m[0][0], b = pw.m[0][1], c = pw.m[0][2];
    const double d = pw.m[1][0], e = pw.m[1][1], f = pw.m[1][2];
    const double h = pw.m[2][0], i = pw.m[2][1], j = pw.m[2][2];
    const double det = a * (e * j - f * i) - b * (d * j - f * h) + c * (d * i - e * h);
    if (!(std::abs(det) > 1e-18)) return world;
    const double x = world.x - pw.m[0][3], y = world.y - pw.m[1][3], z = world.z - pw.m[2][3];
    return {static_cast<float>((x * (e * j - f * i) - b * (y * j - f * z) + c * (y * i - e * z)) / det),
            static_cast<float>((a * (y * j - f * z) - x * (d * j - f * h) + c * (d * z - y * h)) / det),
            static_cast<float>((a * (e * z - y * i) - b * (d * z - y * h) + x * (d * i - e * h)) / det)};
}

text3d::Vec3 camera_look_point(const Object& camera) {
    const CameraProps& p = camera.camera;
    if (p.aim) return p.target;
    // 回転の向きの先、注視点と同じ距離 (距離はピントの距離が 0 のときに使う)
    const text3d::Vec3 pos = camera.transform.position;
    const float d = text3d::length(p.target - pos);
    const float dist = std::isfinite(d) && d > 1e-3f ? d : 1000.0f;
    return pos + light_forward(camera.transform.rotation) * dist;
}

Camera world_camera(const Scene& scene, const Object& camera) {
    Camera c;
    c.id = camera.id;
    c.name = camera.name;
    c.position = parent_to_world(scene, camera, camera.transform.position);
    c.target = parent_to_world(scene, camera, camera_look_point(camera));
    const CameraProps& p = camera.camera;
    c.fov = p.fov;
    c.roll = p.roll;
    static_cast<DofProps&>(c) = p;
    c.focus_depth = camera_focus_depth(scene, c);
    return c;
}

float camera_focus_depth(const Scene& scene, const Camera& camera) {
    const text3d::Vec3 line = camera.target - camera.position;
    const float look = std::max(text3d::length(line), 1.0f);
    const auto depth_of = [&](FocusTarget target, float distance, const std::string& id) {
        if (target == FocusTarget::Distance && std::isfinite(distance) && distance > 0.0f) return distance;
        if (target == FocusTarget::Object) {
            if (const Object* o = find_object(scene, id)) {
                const float z = text3d::dot(parent_to_world(scene, *o, o->transform.position) - camera.position, text3d::normalize(line));
                if (std::isfinite(z) && z >= 1.0f) return z;
            }
        }
        return look;
    };
    float depth = depth_of(camera.focus_target, camera.focus, camera.focus_object);
    if (camera.pull_target != FocusTarget::None && std::isfinite(camera.pull)) {
        const float t = std::clamp(camera.pull * 0.01f, 0.0f, 1.0f);
        depth = 1.0f / ((1.0f - t) / depth + t / depth_of(camera.pull_target, camera.pull_focus, camera.pull_object));
    }
    if (std::isfinite(camera.focus_offset)) depth += camera.focus_offset;
    return std::max(depth, 1.0f);
}

namespace {
constexpr float kFilmWidthMm = 36.0f;
constexpr float kPxPerMm = 72.0f / 25.4f;
float clamp_fov(float fov) { return std::clamp(std::isfinite(fov) ? fov : 40.0f, 1.0f, 170.0f); }
float clamp_aspect(float aspect) { return std::isfinite(aspect) && aspect > 0.0f ? aspect : 1.0f; }
}  // namespace

float focal_length_mm(float fov_y_deg, float aspect) {
    return text3d::focal_px_from_fov_y(kFilmWidthMm / clamp_aspect(aspect), clamp_fov(fov_y_deg));
}

float fov_from_focal_length(float mm, float aspect) {
    return clamp_fov(text3d::fov_y_from_focal_px(kFilmWidthMm / clamp_aspect(aspect), std::max(mm, 0.01f)));
}

text3d::DofParams camera_dof_params(const Camera& c, float width, float height, float view_scale) {
    const auto value = [](float v, float lo, float hi, float fallback) { return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback; };
    text3d::DofParams p;
    p.blur = 0.0f;
    if (!c.dof) return p;
    p.focus_range = value(c.focus_range, 0.0f, 1e6f, 20.0f);
    if (c.aperture_shape == ApertureShape::Polygon) {
        p.shape.blades = std::clamp(c.blades, kMinBlades, kMaxBlades);
        p.shape.rotation_deg = value(c.blade_rotation, -1e6f, 1e6f, 0.0f);
        p.shape.roundness = value(c.blade_round, 0.0f, 100.0f, 0.0f) * 0.01f;
    }
    p.shape.aspect = value(c.bokeh_aspect, 0.1f, 10.0f, 1.0f);
    p.shape.rim = value(c.bokeh_rim, -100.0f, 100.0f, 0.0f) * 0.01f;
    p.near_scale = value(c.blur_near, 0.0f, 1000.0f, 100.0f) * 0.01f;
    if (c.blur_mode == BlurMode::Lens) {
        const float radius = focal_length_mm(c.fov, width / std::max(height, 1.0f)) * kPxPerMm * 0.5f / value(c.f_stop, 0.1f, 1000.0f, 2.8f);
        p.blur = value(c.blur_max, 0.0f, text3d::kDofMaxBlur, 100.0f) * view_scale;
        p.limit = p.blur;
        p.lens = radius * text3d::focal_px_from_fov_y(height, clamp_fov(c.fov)) * view_scale;
    } else {
        p.blur = value(c.aperture, 0.0f, text3d::kDofMaxBlur, 0.0f) * view_scale;
        p.limit = text3d::kDofMaxBlur * view_scale;
        p.falloff = value(c.focus_falloff, 0.0f, 1e6f, 200.0f);
    }
    return p;
}

std::optional<Camera> active_camera(const Scene& scene) {
    const Object* o = active_camera_object(scene);
    if (!o) return std::nullopt;
    return world_camera(scene, *o);
}

void set_world_camera(const Scene& scene, Object& camera, const Camera& world) {
    camera.transform.position = world_to_parent(scene, camera, world.position);
    CameraProps& p = camera.camera;
    p.target = world_to_parent(scene, camera, world.target);
    if (!p.aim) {
        // 注視点を向かないカメラは回転で向ける (注視点は距離のために一緒に置く)
        const text3d::Vec3 dir = p.target - camera.transform.position;
        if (text3d::length(dir) > 1e-3f) camera.transform.rotation = rotation_toward(dir);
    }
    p.fov = world.fov;
    p.roll = world.roll;
    static_cast<DofProps&>(p) = world;
}

void override_active_camera(Scene& scene, const Camera& world) {
    Object* o = active_camera_object(scene);
    if (!o) {
        Object cam = default_camera_object("host");
        cam.name = "本体のカメラ";
        scene.objects.push_back(std::move(cam));
        scene.active_camera = "host";
        o = &scene.objects.back();
    }
    o->parent.clear();
    set_world_camera(scene, *o, world);
}

std::string add_camera(Scene& scene, const Camera& world, bool make_active) {
    int cameras = 0;
    std::set<std::string> names;
    for (const Object& o : scene.objects) {
        if (o.type != ObjectType::Camera) continue;
        ++cameras;
        names.insert(o.name);
    }
    Object cam = default_camera_object(make_unique_id(scene, "c"));
    if (cameras > 0) {
        for (int n = cameras + 1;; ++n) {
            std::string name = "カメラ " + std::to_string(n);
            if (!names.count(name)) {
                cam.name = std::move(name);
                break;
            }
        }
    }
    set_world_camera(scene, cam, world);
    // 今の視点がぼけていないときは、被写界深度を初めの値から始める
    if (!text3d::dof_enabled(camera_dof_params(world, 1920.0f, 1080.0f, 1.0f))) static_cast<DofProps&>(cam.camera) = new_camera_dof();
    const std::string id = cam.id;
    scene.objects.push_back(std::move(cam));
    if (make_active) scene.active_camera = id;
    return id;
}

std::array<text3d::Vec3, 4> camera_frame_corners(const Camera& camera, float aspect) {
    text3d::Camera cam;
    cam.eye = camera.position;
    cam.target = camera.target;
    cam.roll_deg = std::isfinite(camera.roll) ? camera.roll : 0.0f;
    float distance = text3d::length(cam.target - cam.eye);
    // make_frame_camera と同じく、視点と注視点が同じなら少し手前に引く
    if (distance < 1e-3f) {
        cam.eye = cam.target + text3d::Vec3{0.0f, 0.0f, -1.0f};
        distance = 1.0f;
    }
    // view_matrix の行 = 視点の右・下・前 (傾きを含む)
    const text3d::Mat4 v = text3d::view_matrix(cam);
    const text3d::Vec3 right{v.m[0][0], v.m[0][1], v.m[0][2]};
    const text3d::Vec3 down{v.m[1][0], v.m[1][1], v.m[1][2]};
    const text3d::Vec3 forward{v.m[2][0], v.m[2][1], v.m[2][2]};
    const float fov = std::clamp(std::isfinite(camera.fov) ? camera.fov : 40.0f, 1.0f, 170.0f);
    const float half_h = distance * std::tan(fov * 0.5f * 3.14159265358979f / 180.0f);
    const float half_w = half_h * (std::isfinite(aspect) && aspect > 0.0f ? aspect : 1.0f);
    const text3d::Vec3 center = cam.eye + forward * distance;
    const text3d::Vec3 r = right * half_w;
    const text3d::Vec3 d = down * half_h;
    return {center - r - d, center + r - d, center + r + d, center - r + d};
}

}  // namespace scene3d
