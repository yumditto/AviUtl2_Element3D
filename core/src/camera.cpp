#include "text3d/camera.hpp"

#include <cmath>

namespace text3d {

Mat4 operator*(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
        }
    }
    return r;
}

Vec4 operator*(const Mat4& a, Vec4 v) {
    float out[4];
    for (int i = 0; i < 4; ++i) out[i] = a.m[i][0] * v.x + a.m[i][1] * v.y + a.m[i][2] * v.z + a.m[i][3] * v.w;
    return {out[0], out[1], out[2], out[3]};
}

Mat4 make_transform(const Mat3& r, Vec3 t) {
    Mat4 m;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) m.m[i][j] = r.m[i][j];
    }
    m.m[0][3] = t.x;
    m.m[1][3] = t.y;
    m.m[2][3] = t.z;
    return m;
}

Mat4 look_at(Vec3 eye, Vec3 target, Vec3 down) {
    Vec3 f = normalize(target - eye);
    if (length(f) <= 0.0f) f = {0.0f, 0.0f, 1.0f};
    Vec3 r = cross(down, f);
    if (length(r) < 1e-6f) {
        // 真上・真下を見ているときは、奥方向を画面下の目安にする
        r = cross(Vec3{0.0f, 0.0f, 1.0f}, f);
        if (length(r) < 1e-6f) r = {1.0f, 0.0f, 0.0f};
    }
    r = normalize(r);
    const Vec3 d = cross(f, r);  // 正規直交化した画面下向き
    Mat4 m;
    const Vec3 rows[3] = {r, d, f};
    for (int i = 0; i < 3; ++i) {
        m.m[i][0] = rows[i].x;
        m.m[i][1] = rows[i].y;
        m.m[i][2] = rows[i].z;
        m.m[i][3] = -dot(rows[i], eye);
    }
    return m;
}

Mat4 perspective_px(float width, float height, float focal_px, float near_z, float far_z) {
    Mat4 m;
    m.m[0][0] = 2.0f * focal_px / width;
    m.m[1][1] = -2.0f * focal_px / height;  // y下 → クリップ座標の y上
    m.m[2][2] = far_z / (far_z - near_z);
    m.m[2][3] = -far_z * near_z / (far_z - near_z);
    m.m[3][2] = 1.0f;
    m.m[3][3] = 0.0f;
    return m;
}

float focal_px_from_fov_y(float height, float fov_y_deg) {
    return 0.5f * height / std::tan(0.5f * degrees_to_radians(fov_y_deg));
}

float fov_y_from_focal_px(float height, float focal_px) {
    return 2.0f * std::atan(0.5f * height / focal_px) * (180.0f / 3.14159265358979f);
}

Mat4 view_matrix(const Camera& camera) {
    const Mat4 v = look_at(camera.eye, camera.target);
    // 傾き: 視点座標で z 軸まわりに回す (x右/y下 の画面では rotation_z の正の角度が時計回り)
    return make_transform(rotation_z(camera.roll_deg), {}) * v;
}

Vec3 orbit_eye(Vec3 target, float yaw_deg, float pitch_deg, float distance) {
    // y下 の座標なので、上へ上げるには x 軸まわりに負の向きへ回す
    return target + rotation_y(yaw_deg) * (rotation_x(-pitch_deg) * Vec3{0.0f, 0.0f, -distance});
}

ScreenPoint project_to_screen(const Mat4& view_proj, Vec3 p, float width, float height) {
    const Vec4 c = view_proj * Vec4{p.x, p.y, p.z, 1.0f};
    ScreenPoint s;
    if (c.w <= 0.0f) return s;
    s.visible = true;
    s.x = (c.x / c.w * 0.5f + 0.5f) * width;
    s.y = (0.5f - c.y / c.w * 0.5f) * height;
    s.depth = c.z / c.w;
    return s;
}

}  // namespace text3d
