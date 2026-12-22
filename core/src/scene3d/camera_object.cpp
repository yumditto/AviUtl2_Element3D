#include "scene3d/camera_object.hpp"

#include <algorithm>
#include <cmath>
#include <set>

#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/light.hpp"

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
    c.focus = p.focus;
    c.aperture = p.aperture;
    c.focus_range = p.focus_range;
    c.focus_falloff = p.focus_falloff;
    return c;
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
    p.focus = world.focus;
    p.aperture = world.aperture;
    p.focus_range = world.focus_range;
    p.focus_falloff = world.focus_falloff;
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
