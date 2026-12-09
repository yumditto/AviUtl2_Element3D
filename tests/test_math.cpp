#include <doctest.h>

#include "text3d/math.hpp"

using namespace text3d;

namespace {
void check_vec(Vec3 actual, Vec3 expected) {
    CHECK(actual.x == doctest::Approx(expected.x).epsilon(1e-5));
    CHECK(actual.y == doctest::Approx(expected.y).epsilon(1e-5));
    CHECK(actual.z == doctest::Approx(expected.z).epsilon(1e-5));
}
}  // namespace

TEST_CASE("dot と cross の基本性質") {
    const Vec3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
    CHECK(dot(x, y) == 0.0f);
    CHECK(dot(x, x) == 1.0f);
    check_vec(cross(x, y), z);
    check_vec(cross(y, z), x);
    check_vec(cross(z, x), y);
}

TEST_CASE("normalize は長さ1にし、ゼロベクトルはそのまま返す") {
    CHECK(length(normalize(Vec3{3, 4, 12})) == doctest::Approx(1.0f));
    check_vec(normalize(Vec3{0, 0, 0}), Vec3{0, 0, 0});
}

TEST_CASE("回転行列: 90度で軸が入れ替わる") {
    check_vec(rotation_z(90) * Vec3{1, 0, 0}, Vec3{0, 1, 0});
    check_vec(rotation_x(90) * Vec3{0, 1, 0}, Vec3{0, 0, 1});
    check_vec(rotation_y(90) * Vec3{0, 0, 1}, Vec3{1, 0, 0});
}

TEST_CASE("回転行列: 360度で恒等、長さを保つ") {
    const Vec3 v{1.5f, -2.0f, 0.25f};
    check_vec(rotation_xyz(360, 360, 360) * v, v);
    CHECK(length(rotation_xyz(30, 45, 60) * v) == doctest::Approx(length(v)));
}

TEST_CASE("rotation_xyz は X → Y → Z の順に適用する") {
    const Vec3 v{0, 1, 0};
    const Vec3 expected = rotation_z(30) * (rotation_y(45) * (rotation_x(60) * v));
    check_vec(rotation_xyz(60, 45, 30) * v, expected);
}
