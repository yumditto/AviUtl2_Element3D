#include <doctest.h>

#include <cmath>

#include "text3d/mesh.hpp"

using namespace text3d;

namespace {

constexpr ColorRGBA kRed{1, 0, 0, 1};
constexpr ColorRGBA kWhite{1, 1, 1, 1};

// 全四角形が「winding_normal が外向き法線の逆向き」(= SDK サンプルと同じ頂点順) か
void check_winding_convention(const QuadList& q) {
    REQUIRE(q.size() % 4 == 0);
    for (size_t i = 0; i < q.size(); i += 4) {
        const Vec3 w = winding_normal(&q[i]);
        if (length(w) < 1e-6f) continue;  // 完全に縮退した四角形は判定しない
        const Vec3 n = q[i].normal + q[i + 1].normal + q[i + 2].normal + q[i + 3].normal;
        CHECK(dot(w, n) < 0.0f);
    }
}

}  // namespace

TEST_CASE("make_quad: 視点(-z)を向き、SDKサンプルと同じ頂点順") {
    const auto q = make_quad({10, 20, 30}, 100, 50, Mat3{}, kRed);
    REQUIRE(q.size() == 4);
    CHECK(q[0].normal.z == doctest::Approx(-1.0f));
    CHECK(q[0].pos.x == doctest::Approx(-40.0f));
    CHECK(q[0].pos.y == doctest::Approx(-5.0f));
    CHECK(q[2].pos.x == doctest::Approx(60.0f));
    CHECK(q[2].pos.y == doctest::Approx(45.0f));
    check_winding_convention(q);
}

TEST_CASE("make_uv_sphere: SDKサンプルと同じ頂点順で、法線は外向き単位ベクトル") {
    const auto q = make_uv_sphere(50.0f, 12, kWhite);
    CHECK(q.size() == 12 * 12 * 4);
    for (const auto& v : q) {
        CHECK(length(v.pos) == doctest::Approx(50.0f).epsilon(1e-4));
        CHECK(length(v.normal) == doctest::Approx(1.0f).epsilon(1e-4));
    }
    check_winding_convention(q);
    CHECK(make_uv_sphere(1.0f, 0, kWhite).size() == 3 * 3 * 4);
}

TEST_CASE("compute_bounds") {
    CHECK(compute_bounds({}).max.x == 0.0f);
    const auto b = compute_bounds(make_uv_sphere(10.0f, 16, kWhite));
    CHECK(b.min.y == doctest::Approx(-10.0f));
    CHECK(b.max.y == doctest::Approx(10.0f));
}

TEST_CASE("rotate / translate は位置と法線を正しく動かす") {
    auto q = make_quad({0, 0, 0}, 2, 2, Mat3{}, kRed);
    rotate(q, rotation_y(180.0f));
    translate(q, {0, 0, 5});
    CHECK(q[0].normal.z == doctest::Approx(1.0f));
    CHECK(q[0].pos.z == doctest::Approx(5.0f));
    check_winding_convention(q);
}

