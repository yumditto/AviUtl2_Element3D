// 視点の回り込み・ホイールの中心 (M2-74): 選んだ物・カーソルの下・注視点のどれを、いつ決めるか。回している間の点 (docs/code-map.md)
//
// カメラを動かす計算は core の view_pivot (ImGui に頼らない)。中心は、ドラッグの始めとホイールの回し始めに 1 回だけ決める
#include "editor_internal.hpp"

#include <algorithm>
#include <cmath>

namespace scene3d::plugin::editor {

namespace {

// 描画カメラで見ているときは、設定がオンでなければ注視点だけ (構図が意図せず変わらないように)
bool target_only() { return viewing_render_camera() && !g.settings.view.pivot_render_camera; }

// 選んだ物を全部囲む箱の中心。視点に出ている物 (選択の枠が出る物) だけを見る。1 つも無ければ nullopt
std::optional<Vec3> picked_center() {
    const Object* const own = viewing_render_camera() ? active_camera_object(g.shown) : nullptr;  // 視点そのもの
    std::vector<text3d::Bounds> boxes;
    for (const std::string& id : picked_ids()) {
        const Object* o = find_object(g.shown, id);
        if (o && o != own && is_shown(g.shown, *o)) boxes.push_back(world_bounds(body_of(g.shown, *o, true, true)));
    }
    const std::optional<text3d::Bounds> all = merged_bounds(boxes);
    if (!all) return std::nullopt;
    const Vec3 center = (all->min + all->max) * 0.5f;
    // 視点のすぐそば (見ているカメラと同じ所のカメラなど) では、その場で首を振るだけになる
    if (text3d::length(center - view_cam_in(g.shown).position) < kDollyNear) return std::nullopt;
    return center;
}

// カーソルの下の面の場所。何も無い所では、注視点と同じ奥行き。at: 視点の左上から px
std::optional<Vec3> point_under(ImVec2 at, ImVec2 size) {
    const FrameCamera camera = view_camera(size);
    const std::optional<SurfaceHit> hit = surface_at(camera, at.x, at.y, size);
    return point_at_depth(camera, size.x, size.y, {at.x, at.y}, hit ? hit->depth : view_depth(camera, camera.target));
}

}  // namespace

void begin_orbit(const ImVec2* cursor, ImVec2 size) {
    std::optional<Vec3> center;
    if (const OrbitPivot pivot = g.settings.view.orbit_pivot; pivot != OrbitPivot::Target && !target_only()) {
        if (pivot == OrbitPivot::Selection) center = picked_center();
        if (!center && cursor) center = point_under(*cursor, size);
    }
    g.orbit = {center, true};
}

bool orbit_view(Camera& camera, ImVec2 moved) {
    return orbit_camera_around(camera, g.orbit ? g.orbit->center : std::nullopt, moved.x * kOrbitSpeed, moved.y * kOrbitSpeed);
}

std::optional<Vec3> wheel_center(ImVec2 cursor, ImVec2 size) {
    if (g.settings.view.wheel_pivot == WheelPivot::Target || target_only()) return std::nullopt;
    const auto now = std::chrono::steady_clock::now();
    const auto still = [&](Vec3 center) {  // カーソルも視点も、前に決めたときのまま
        const text3d::ScreenPoint p = text3d::project_to_screen(view_camera(size).view_proj, center, size.x, size.y);
        return p.visible && std::hypot(p.x - cursor.x, p.y - cursor.y) <= ui::px(ui::kWheelHold);
    };
    if (!g.wheel_center || now > g.wheel_until || !still(*g.wheel_center)) g.wheel_center = point_under(cursor, size);
    g.wheel_until = now + kWheelGap;
    return g.wheel_center;
}

void draw_orbit_center(ImDrawList* dl, ImVec2 pos, ImVec2 size) {
    if (!g.orbit || !g.orbit->turning) return;
    const FrameCamera camera = view_camera(size);
    const text3d::ScreenPoint p = text3d::project_to_screen(camera.view_proj, g.orbit->center.value_or(camera.target), size.x, size.y);
    if (!p.visible) return;
    const ImVec2 at(pos.x + p.x, pos.y + p.y);
    const float r = ui::px(ui::kOrbitDot), line = ui::px(ui::kLine);
    dl->AddCircleFilled(at, r + line, ui::color::bg);
    dl->AddCircleFilled(at, r, ui::color::accent);
}

}  // namespace scene3d::plugin::editor
