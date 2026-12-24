#pragma once
// 3Dシーン core: カメラのオブジェクト (M2-1)
//
// カメラはライトと同じく一覧のオブジェクト (ObjectType::Camera)。場所はオブジェクトの位置、見る所は注視点
// (CameraProps::target。位置と同じ座標 = 親があれば親の座標)。拡大率は使わない。「注視点を向く」(CameraProps::aim)
// がオンなら注視点を向き、オフなら回転で向く (M2-1c。ライトと同じく回転 0 で奥 +Z)。
// 描画カメラ (本体に出すカメラ) は Scene::active_camera のカメラ (無ければ一覧の先頭のカメラ)。
// 描く・視点に使うときは、親をたどったワールドの値 (Camera) にする。
// エディットカメラ (エディタの作業用の視点) はシーンに入れず、エディタが Camera の形で持つ。
#include <array>
#include <optional>
#include <string>

#include "scene3d/scene.hpp"
#include "text3d/depth_of_field.hpp"

namespace scene3d {

// カメラのオブジェクトをワールドの値にする (位置・注視点は親をたどる。傾き・画角はそのまま。ピントは相手までの奥行きを求める)。
// 親の回転は視線の向きにだけ効く (傾きは足さない)
Camera world_camera(const Scene& scene, const Object& camera);
// カメラが見ている点 (親の座標)。「注視点を向く」がオンなら注視点、オフなら回転の向きの先 (注視点と同じ距離)
text3d::Vec3 camera_look_point(const Object& camera);

// ピントが合う所までの奥行き (視点から、視線に沿って)。camera の位置・注視点はワールドの値。
// ピントの相手 (注視点・距離・オブジェクト) とピント送りから決める。送る途中は 1 ÷ 奥行き で混ぜる (レンズのピントの輪と
// 同じで、手前と奥のどちらへ送っても同じ速さに見える)。オブジェクトが無い・カメラの後ろにあるときは注視点
float camera_focus_depth(const Scene& scene, const Camera& camera);

// 焦点距離 (mm。35 mm 判 = 横 36 mm に換算。After Effects のカメラと同じ) ↔ 縦の画角 (度)。aspect = 幅 / 高さ
float focal_length_mm(float fov_y_deg, float aspect);
float fov_from_focal_length(float mm, float aspect);
// 描くときの被写界深度の値。width・height: シーンの大きさ (px)。view_scale: 描く大きさ / シーンの大きさ (エディタは縮める)。
// レンズの有効な直径は 焦点距離 ÷ F 値。1 mm = 72 / 25.4 px とみなす (After Effects のカメラの絞りと同じ換算)
text3d::DofParams camera_dof_params(const Camera& camera, float width, float height, float view_scale);

// 描画カメラのワールドの値。カメラが 1 台も無ければ nullopt (描くときは正面 1000 の既定のカメラ)
std::optional<Camera> active_camera(const Scene& scene);

// ワールドの値 world をカメラのオブジェクトに書く (位置・注視点は親の座標に直す。名前と id はそのまま)
void set_world_camera(const Scene& scene, Object& camera, const Camera& world);

// 描画カメラをワールドの値 world で置き換える (本体のカメラ制御と連携するとき)。
// 描画カメラの親を外して書く。カメラが無ければ足す (id "host")
void override_active_camera(Scene& scene, const Camera& world);

// カメラを足す (ワールドの値 world の場所・向き・画角。名前は「カメラ」+ 番号)。親なし。
// make_active なら描画カメラにする。足したオブジェクトの id を返す
std::string add_camera(Scene& scene, const Camera& world, bool make_active);

// カメラの枠 (エディタの視点に出す四角すい。12/22): 注視点の面で写る範囲の四角の 4 隅 (ワールド)。
// 並びは画面の 左上・右上・右下・左下。aspect は 幅 / 高さ。傾きも含む。視点と注視点が同じなら 1 手前の面
std::array<text3d::Vec3, 4> camera_frame_corners(const Camera& camera, float aspect);

// 点をワールド ↔ オブジェクトの位置と同じ座標 (親の座標) に直す
text3d::Vec3 world_to_parent(const Scene& scene, const Object& object, text3d::Vec3 world);
text3d::Vec3 parent_to_world(const Scene& scene, const Object& object, text3d::Vec3 local);

}  // namespace scene3d
