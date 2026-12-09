#include "text3d/math.hpp"

#include <cmath>
#include <numbers>

namespace text3d {

float length(Vec3 a) { return std::sqrt(dot(a, a)); }

Vec3 normalize(Vec3 a) {
    const float len = length(a);
    if (len <= 0.0f) return a;
    return a * (1.0f / len);
}

Mat3 operator*(const Mat3& a, const Mat3& b) {
    Mat3 r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
        }
    }
    return r;
}

Mat3 transpose(const Mat3& a) {
    Mat3 r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) r.m[i][j] = a.m[j][i];
    }
    return r;
}

Vec3 operator*(const Mat3& a, Vec3 v) {
    return {a.m[0][0] * v.x + a.m[0][1] * v.y + a.m[0][2] * v.z,
            a.m[1][0] * v.x + a.m[1][1] * v.y + a.m[1][2] * v.z,
            a.m[2][0] * v.x + a.m[2][1] * v.y + a.m[2][2] * v.z};
}

float degrees_to_radians(float deg) { return deg * (std::numbers::pi_v<float> / 180.0f); }

Mat3 rotation_x(float deg) {
    const float r = degrees_to_radians(deg);
    const float c = std::cos(r), s = std::sin(r);
    Mat3 m;
    m.m[1][1] = c;
    m.m[1][2] = -s;
    m.m[2][1] = s;
    m.m[2][2] = c;
    return m;
}

Mat3 rotation_y(float deg) {
    const float r = degrees_to_radians(deg);
    const float c = std::cos(r), s = std::sin(r);
    Mat3 m;
    m.m[0][0] = c;
    m.m[0][2] = s;
    m.m[2][0] = -s;
    m.m[2][2] = c;
    return m;
}

Mat3 rotation_z(float deg) {
    const float r = degrees_to_radians(deg);
    const float c = std::cos(r), s = std::sin(r);
    Mat3 m;
    m.m[0][0] = c;
    m.m[0][1] = -s;
    m.m[1][0] = s;
    m.m[1][1] = c;
    return m;
}

Mat3 rotation_xyz(float rx_deg, float ry_deg, float rz_deg) {
    return rotation_z(rz_deg) * rotation_y(ry_deg) * rotation_x(rx_deg);
}

}  // namespace text3d
