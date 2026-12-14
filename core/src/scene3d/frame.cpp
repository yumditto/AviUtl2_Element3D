#include "scene3d/frame.hpp"

#include <algorithm>
#include <cmath>

namespace scene3d {

namespace {

constexpr int kMaxParentDepth = 64;

text3d::PbrMaterial material_or(const Scene& scene, const std::string& id, const text3d::PbrMaterial& fallback) {
    if (id.empty()) return fallback;
    const Material* m = find_material(scene, id);
    return m ? resolve_material(*m) : fallback;
}

}  // namespace

FrameCamera make_frame_camera(const Camera* camera, float width, float height, float output_height, float focal_scale) {
    const Camera fallback{};
    const Camera& c = camera ? *camera : fallback;
    FrameCamera out;
    text3d::Camera cam;
    cam.eye = c.position;
    cam.target = c.target;
    cam.roll_deg = std::isfinite(c.roll) ? c.roll : 0.0f;
    // 視点と注視点が同じだと向きが決まらないので、少し手前に引く
    if (text3d::length(cam.target - cam.eye) < 1e-3f) cam.eye = cam.target + text3d::Vec3{0.0f, 0.0f, -1.0f};
    const float fov = std::clamp(std::isfinite(c.fov) ? c.fov : 40.0f, 1.0f, 170.0f);
    const float out_h = output_height > 0.0f ? output_height : height;
    const float scale = std::isfinite(focal_scale) && focal_scale > 0.0f ? focal_scale : 1.0f;
    cam.focal_px = text3d::focal_px_from_fov_y(out_h, fov) * scale;
    const float distance = text3d::length(cam.target - cam.eye);
    cam.near_z = 1.0f;
    cam.far_z = std::max(100000.0f, distance * 4.0f + 20000.0f);
    out.view_proj = text3d::perspective_px(std::max(width, 1.0f), std::max(height, 1.0f), cam.focal_px, cam.near_z,
                                           cam.far_z) *
                    text3d::view_matrix(cam);
    out.eye = cam.eye;
    out.target = cam.target;
    out.focal_px = cam.focal_px;
    out.near_z = cam.near_z;
    out.far_z = cam.far_z;
    out.focus_distance = std::isfinite(c.focus) && c.focus > 0.0f ? c.focus : distance;
    return out;
}

text3d::Vec3 dolly_zoom_eye(text3d::Vec3 eye, text3d::Vec3 target, float fov_from_deg, float fov_to_deg) {
    const auto half_tan = [](float deg) {
        return std::tan(std::clamp(std::isfinite(deg) ? deg : 40.0f, 1.0f, 170.0f) * 0.5f * 3.14159265358979f / 180.0f);
    };
    // 注視点の面の 1 単位の写る大きさ = 焦点距離 / 距離、焦点距離 ∝ 1 / tan(画角 / 2)
    const float ratio = half_tan(fov_from_deg) / half_tan(fov_to_deg);
    return target + (eye - target) * ratio;
}

CameraBasis camera_basis(text3d::Vec3 eye, text3d::Vec3 target) {
    // look_at() の行 (right, down, forward) をそのまま取り出す
    const text3d::Mat4 v = text3d::look_at(eye, target);
    CameraBasis b;
    b.right = {v.m[0][0], v.m[0][1], v.m[0][2]};
    b.down = {v.m[1][0], v.m[1][1], v.m[1][2]};
    b.forward = {v.m[2][0], v.m[2][1], v.m[2][2]};
    return b;
}

OrbitAngles orbit_angles(text3d::Vec3 target, text3d::Vec3 eye) {
    constexpr float kDeg = 180.0f / 3.14159265358979f;
    const text3d::Vec3 d = eye - target;
    OrbitAngles a;
    a.distance = text3d::length(d);
    if (a.distance <= 0.0f) return a;
    a.pitch_deg = std::asin(std::clamp(-d.y / a.distance, -1.0f, 1.0f)) * kDeg;
    a.yaw_deg = std::atan2(-d.x, -d.z) * kDeg;
    return a;
}

text3d::Mat4 transform_matrix(const Transform& t) {
    const text3d::Mat3 r = text3d::rotation_xyz(t.rotation.x, t.rotation.y, t.rotation.z);
    text3d::Mat3 rs = r;
    const float s[3] = {t.scale.x, t.scale.y, t.scale.z};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) rs.m[i][j] = r.m[i][j] * (std::isfinite(s[j]) ? s[j] : 1.0f);
    }
    return text3d::make_transform(rs, t.position);
}

text3d::Mat4 world_matrix(const Scene& scene, const Object& object) {
    text3d::Mat4 m = transform_matrix(object.transform);
    const Object* cur = &object;
    for (int depth = 0; depth < kMaxParentDepth && !cur->parent.empty(); ++depth) {
        const Object* parent = find_object(scene, cur->parent);
        if (!parent || parent == &object) break;
        m = transform_matrix(parent->transform) * m;
        cur = parent;
    }
    return m;
}

bool is_visible(const Scene& scene, const Object& object) {
    const Object* cur = &object;
    for (int depth = 0; depth < kMaxParentDepth && cur; ++depth) {
        if (!cur->visible) return false;
        if (cur->parent.empty()) return true;
        cur = find_object(scene, cur->parent);
    }
    return true;
}

text3d::MeshMaterials object_materials(const Scene& scene, const Object& object) {
    const text3d::PbrMaterial fallback = text3d::preset_material(text3d::MaterialPreset::Gold);
    const FaceMaterialIds& ids = object.materials;
    text3d::MeshMaterials out;
    const text3d::PbrMaterial front = material_or(scene, ids.front, fallback);
    out.text.front = front;
    out.text.bevel = material_or(scene, ids.bevel, front);
    out.text.side = material_or(scene, ids.side, front);
    out.text.back = material_or(scene, ids.back, out.text.side);
    for (std::size_t i = 0; i < out.borders.size(); ++i) {
        const std::string& id = i < object.borders.size() ? object.borders[i].material : std::string();
        out.borders[i] = text3d::uniform_face_materials(material_or(scene, id, front));
    }
    return out;
}

std::vector<FrameObject> frame_objects(const Scene& scene) {
    std::vector<FrameObject> out;
    for (const Object& o : scene.objects) {
        if ((o.type != ObjectType::Text && o.type != ObjectType::Shape) || !is_visible(scene, o)) continue;
        out.push_back({&o, world_matrix(scene, o), object_materials(scene, o)});
    }
    return out;
}

}  // namespace scene3d
