#include "scene3d/model_preview.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "scene3d/frame.hpp"
#include "scene3d/material_preview.hpp"
#include "scene3d/model.hpp"
#include "scene3d/scene_copies.hpp"

namespace scene3d {

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kFov = 30.0f;
constexpr float kFill = 0.92f;     // 絵の中で形が占める割合
constexpr float kRadius = 100.0f;  // 形の半径をこの大きさにそろえる (とても大きい・小さいモデルでも同じ絵になる)
constexpr Vec3 kEye{0.45f, -0.35f, -1.0f};  // 見る方向 (少し右の上から)
}  // namespace

Scene make_model_preview_scene(const Scene& scene, const std::function<const BuiltShape*(const Object&)>& shape_of) {
    // 形の外接直方体の角 (ワールド)
    std::vector<Vec3> corners;
    SceneCopies copies(scene, {});
    for (const Object& o : scene.objects) {
        const BuiltShape* shape = shape_of(o);
        if (!shape || !shape->mesh || shape->mesh->empty() || !is_visible(scene, o)) continue;
        const text3d::Bounds box = model_draw_bounds(o, copies.drawn_bounds(o, *shape->mesh));
        const text3d::Mat4 world = world_matrix(scene, o);
        for (int c = 0; c < 8; ++c) {
            const text3d::Vec4 p = world * text3d::Vec4{(c & 1) ? box.max.x : box.min.x, (c & 2) ? box.max.y : box.min.y,
                                                        (c & 4) ? box.max.z : box.min.z, 1.0f};
            corners.push_back({p.x, p.y, p.z});
        }
    }
    if (corners.empty()) return {};
    Vec3 lo = corners.front(), hi = corners.front();
    for (const Vec3& p : corners) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    const Vec3 center{(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
    const float radius = std::hypot(hi.x - lo.x, hi.y - lo.y, hi.z - lo.z) * 0.5f;
    if (!(radius > 0.0f) || !std::isfinite(radius)) return {};
    const float scale = kRadius / radius;

    // 全部の角が画角に入る一番近い距離
    const float tan_half = std::tan(kFov * 0.5f * kPi / 180.0f) * kFill;
    const CameraBasis view = camera_basis(kEye, {});
    const auto dot = [](Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    float distance = 0.0f;
    for (const Vec3& p : corners) {
        const Vec3 q{(p.x - center.x) * scale, (p.y - center.y) * scale, (p.z - center.z) * scale};
        const float side = std::max(std::fabs(dot(q, view.right)), std::fabs(dot(q, view.down)));
        distance = std::max(distance, side / tan_half - dot(q, view.forward));
    }

    Scene s;
    s.settings.width = s.settings.height = kPreviewSceneSize;
    s.settings.duration = 0.0;
    s.materials = scene.materials;
    // 大きさと場所をそろえる親
    Object root;
    root.id = std::string(kPreviewObjectId);
    root.transform.scale = {scale, scale, scale};
    root.transform.position = {-center.x * scale, -center.y * scale, -center.z * scale};
    s.objects.push_back(std::move(root));
    for (const Object& o : scene.objects) {
        if (o.type == ObjectType::Light || o.type == ObjectType::Camera) continue;
        s.objects.push_back(o);
        if (o.parent.empty()) s.objects.back().parent = std::string(kPreviewObjectId);
    }
    draw_all_copies(s);
    Object cam = default_camera_object("_preview_camera");
    cam.camera.fov = kFov;
    cam.camera.target = {};
    const Vec3 back = view.forward;
    cam.transform.position = {-back.x * distance, -back.y * distance, -back.z * distance};
    s.active_camera = cam.id;
    s.objects.push_back(std::move(cam));
    return s;
}

}  // namespace scene3d
