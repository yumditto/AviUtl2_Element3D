#pragma once
// 3Dシーン core: 視点の右上の「向きの印」と、向きを滑らかに変える動き (M2-66)
#include <array>
#include <optional>

#include "scene3d/frame.hpp"
#include "scene3d/scene.hpp"

namespace scene3d {

// 印の丸 1 つ。axis: 0 X・1 Y・2 Z
struct AxisBall {
    int axis = 0;
    bool negative = false;
    text3d::Vec2 at;     // 真ん中からの場所 (右・下が正。長さ 0〜1)
    float depth = 0.0f;  // 奥ほど大きい (-1〜1)
};
// 視点 camera から見た 6 つの向き (傾きも含む)。奥から手前の順 (そのまま描けば手前が上に重なる)
std::array<AxisBall, 6> axis_balls(const Camera& camera);
// 点 (真ん中から。印の半径を 1 とした長さ) に当たる丸 (radius: 丸の半径)。手前のものから調べる。無ければ nullopt
std::optional<AxisBall> hit_axis_ball(const std::array<AxisBall, 6>& balls, text3d::Vec2 at, float radius);

// 回り込みの上下の角度の限り。ちょうど 90° は、画面の上下が決まらない
inline constexpr float kOrbitPitchMax = 89.9f;

// 注視点のまわりに yaw・pitch (度) だけ回す。距離・注視点・傾き・画角は変えない。視点と注視点が同じなら何もしない
bool orbit_camera(Camera& camera, float yaw_deg, float pitch_deg);

// 軸の向き (＋なら軸の先の側) から注視点を見る向き。もうその向きなら、反対側
struct ViewTurn {
    float yaw_from = 0.0f, yaw_to = 0.0f;
    float pitch_from = 0.0f, pitch_to = 0.0f;
    float roll_from = 0.0f;  // 終わりは 0
};
std::optional<ViewTurn> turn_to_axis(const Camera& camera, int axis, bool negative);
// 途中 t (0〜1) の向きにする。1 でちょうど終わりの向き。注視点と距離は、その時の camera のまま
void apply_turn(Camera& camera, const ViewTurn& turn, float t);

}  // namespace scene3d
