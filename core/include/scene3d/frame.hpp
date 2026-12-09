#pragma once
// 3Dシーン core: その瞬間のシーン (evaluate の結果) から、描くのに要る値を求める
//
// カメラの行列・オブジェクトの位置 (親をたどる)・面ごとの質感。D3D11 には依存しないので、
// メディアオブジェクトとエディタの両方がこれを使い、同じ写り方にする。
#include <string>
#include <vector>

#include "scene3d/scene.hpp"
#include "text3d/camera.hpp"
#include "text3d/pbr.hpp"

namespace scene3d {

struct FrameCamera {
    text3d::Mat4 view_proj;
    text3d::Vec3 eye;
    text3d::Vec3 target;
    float focal_px = 1024.0f;  // 出力の大きさでの焦点距離 × focal_scale
    float near_z = 1.0f;
    float far_z = 100000.0f;
    float focus_distance = 1000.0f;  // ピントの距離 (被写界深度)
};

// width, height: 描く大きさ (px)。focal_scale: 描く大きさ / 出力の大きさ。
// 縦の画角 (fov) は出力の高さで決まるので、エディタのように出力と違う大きさで描くときも写り方は変わらない
// (焦点距離 = 出力の高さから求めた値 × focal_scale)。
// output_height: 出力 (シーンの設定) の高さ。カメラが null なら正面 1000 の既定のカメラ
FrameCamera make_frame_camera(const Camera* camera, float width, float height, float output_height,
                              float focal_scale = 1.0f);

// 位置・回転 (X → Y → Z)・拡大の行列 (v' = T * R * S * v)
text3d::Mat4 transform_matrix(const Transform& t);
// 親をたどったワールド行列 (親子の輪は validate で弾く前提だが、念のため 64 段で止める)
text3d::Mat4 world_matrix(const Scene& scene, const Object& object);
// 親をたどって見えるか (自分か親のどれかが visible == false なら見えない)
bool is_visible(const Scene& scene, const Object& object);

// オブジェクトの面ごと・縁ごとの質感 (FaceMaterialIds と Border::material から)。
// 空の id は「前面と同じ」、前面も空 / 見つからなければ既定の質感 (金)
text3d::MeshMaterials object_materials(const Scene& scene, const Object& object);

struct FrameObject {
    const Object* object = nullptr;  // scene の中を指す
    text3d::Mat4 world;
    text3d::MeshMaterials materials;
};

// 描く文字オブジェクト (見えるものだけ、シーンの順)
std::vector<FrameObject> frame_objects(const Scene& scene);

}  // namespace scene3d
