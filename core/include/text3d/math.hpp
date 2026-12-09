#pragma once
// 3Dテキスト コア: 最小限のベクトル・行列演算
//
// 座標系は AviUtl2 のオブジェクト座標に合わせる前提:
//   x = 右, y = 下, z = 奥 (画面から遠ざかる向き)
// 角度は度数法 (360.0 で 1 回転) で、OBJECT_IMAGE_PARAM::rx/ry/rz と同じ単位。
// ※回転の向き・合成順が本体の標準回転と一致するかはフェーズ0の検証項目 (docs/phase0-spike.md)。

namespace text3d {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

constexpr Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
constexpr Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
constexpr Vec3 operator-(Vec3 a) { return {-a.x, -a.y, -a.z}; }
constexpr Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
constexpr Vec3 operator*(float s, Vec3 a) { return a * s; }

constexpr float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
constexpr Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
float length(Vec3 a);
// 長さ0のベクトルはそのまま返す
Vec3 normalize(Vec3 a);

// 3x3 行列 (行優先)。v' = M * v
struct Mat3 {
    float m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
};

Mat3 operator*(const Mat3& a, const Mat3& b);
// 転置 (回転行列なら逆行列)
Mat3 transpose(const Mat3& a);
Vec3 operator*(const Mat3& a, Vec3 v);

float degrees_to_radians(float deg);
Mat3 rotation_x(float deg);
Mat3 rotation_y(float deg);
Mat3 rotation_z(float deg);
// X → Y → Z の順に回転を適用する行列 (= Rz * Ry * Rx)
Mat3 rotation_xyz(float rx_deg, float ry_deg, float rz_deg);

}  // namespace text3d
