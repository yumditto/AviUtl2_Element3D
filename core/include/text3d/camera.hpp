#pragma once
// 3Dテキスト コア: B方式 (自前描画) のカメラと 4x4 行列
//
// 座標系は math.hpp と同じ x右/y下/z奥 (右手系)。行列は行優先で v' = M * v (列ベクトル)。
// HLSL へは `row_major float4x4` として渡し、mul(M, v) で掛ける。
//
// 投影の約束:
//   - 視点座標も x右/y下/z奥 (視線が +z)。
//   - 出力はD3Dのクリップ座標: x右/y上、深度は near→0, far→1。
//   - 「焦点距離 (px)」: 視点からこの距離にある z 一定の面では、1 単位がちょうど 1 画素に写る。
//     既定のカメラは (0,0,-焦点距離) から原点を見るので、z=0 のメッシュが本体のオブジェクトと同じ大きさで写る。
//     ※本体カメラの既定の視点距離・視野角との対応は未確認 (検証 #11 で値を読んでから合わせる)
#include "text3d/math.hpp"

namespace text3d {

struct Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

struct Mat4 {
    float m[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
};

Mat4 operator*(const Mat4& a, const Mat4& b);
Vec4 operator*(const Mat4& a, Vec4 v);

// 回転 r の後に平行移動 t する行列 (v' = r * v + t)
Mat4 make_transform(const Mat3& r, Vec3 t);

// 視点 eye から target を見るビュー行列。down は画面下方向の目安 (視線と平行なら別の軸を使う)
Mat4 look_at(Vec3 eye, Vec3 target, Vec3 down = {0.0f, 1.0f, 0.0f});

// 透視投影。width/height: 出力画素数。focal_px: 焦点距離 (上の説明)。near/far: 視点からの距離 (near > 0)
Mat4 perspective_px(float width, float height, float focal_px, float near_z, float far_z);

// 縦の視野角 (度) ⇔ 焦点距離 (px) の換算
float focal_px_from_fov_y(float height, float fov_y_deg);
float fov_y_from_focal_px(float height, float focal_px);

struct Camera {
    Vec3 eye{0.0f, 0.0f, -1024.0f};
    Vec3 target{0.0f, 0.0f, 0.0f};
    float roll_deg = 0.0f;  // 視線まわりの傾き (正で画面上の像が時計回りに回る。本体カメラの「傾き」と同じ向きかは未確認)
    float focal_px = 1024.0f;
    float near_z = 1.0f;
    float far_z = 100000.0f;
};

Mat4 view_matrix(const Camera& camera);

// 注視点のまわりを回る視点 (3D編集ウィンドウのマウス操作用)。
// yaw: y 軸まわりの回転 (度)、pitch: 正で上から見下ろす。yaw=pitch=0 で (0,0,-distance) から見る
Vec3 orbit_eye(Vec3 target, float yaw_deg, float pitch_deg, float distance);

// 画素座標 (左上原点、x右/y下、画素の中心ではなく境界基準) と深度 (0〜1)。w<=0 (視点の後ろ) なら visible=false
struct ScreenPoint {
    float x = 0.0f;
    float y = 0.0f;
    float depth = 0.0f;
    bool visible = false;
};
ScreenPoint project_to_screen(const Mat4& view_proj, Vec3 p, float width, float height);

}  // namespace text3d
