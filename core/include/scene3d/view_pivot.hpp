#pragma once
// 3Dシーン core: 視点の回り込み (右ドラッグ) とホイールの中心 (M2-74。docs/m3-operation.md の「PR 2」)
//
// 中心は、ドラッグの始めとホイールの回し始めに 1 回だけ決めて渡す (ワールドの 1 点)。どちらの動きでも、中心は画面の同じ所に残る。
// 中心を渡さなければ (nullopt)、今までどおり注視点が中心
#include <optional>
#include <span>

#include "scene3d/frame.hpp"
#include "scene3d/scene.hpp"

namespace scene3d {

// 回り込みの中心 (エディタの設定)
enum class OrbitPivot { Selection, Cursor, Target };  // 選んだ物・カーソルの下・注視点
inline constexpr int kOrbitPivots = 3;
// ホイールの中心
enum class WheelPivot { Cursor, Target };  // カーソルの下・注視点
inline constexpr int kWheelPivots = 2;

// ホイールで寄れる限り (中心までの奥行き) と、離れられる限り
inline constexpr float kDollyNear = 10.0f;
inline constexpr float kDollyFar = 1.0e6f;

// 中心 center のまわりに yaw・pitch (度) だけ回す。カメラの位置と注視点を同じだけ回すので、注視点までの距離・傾き・画角は変わらない。
// 上下は ±kOrbitPitchMax まで。動かせなければ false
bool orbit_camera_around(Camera& camera, const std::optional<text3d::Vec3>& center, float yaw_deg, float pitch_deg);

// 中心 center までの距離を scale 倍にする (1 より小さければ寄る)。向きは変えず、カメラを中心への直線の上で動かす。
// 距離の割合で動くので、遠くでは大きく、近くでは細かく進み、中心を越えない。
// 注視点は視線の上のまま、そこまでの距離を中心の奥行きへ少しずつ合わせる (寄った先で平行移動の速さが合い、何も無い所でもまた寄れるように)。
// 限りに達しているか、中心がカメラの後ろなら false
bool dolly_camera(Camera& camera, const std::optional<text3d::Vec3>& center, float scale);

// 画面の点 p (左上から px) に写る、奥行き depth (視線に沿った距離) の場所
std::optional<text3d::Vec3> point_at_depth(const FrameCamera& camera, float width, float height, text3d::Vec2 p, float depth);
// 場所 p の奥行き (カメラの後ろなら負)
float view_depth(const FrameCamera& camera, text3d::Vec3 p);

// 全部を囲む箱。1 つも無ければ nullopt
std::optional<text3d::Bounds> merged_bounds(std::span<const text3d::Bounds> boxes);

}  // namespace scene3d
