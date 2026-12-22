#include <doctest.h>

#include <limits>

#include "text3d/text_mesh.hpp"
#include "text3d/uv_projection.hpp"

using namespace text3d;

namespace {
const Bounds kBox{{-100.0f, -50.0f, 0.0f}, {300.0f, 50.0f, 800.0f}};  // 400 x 100 x 800、中心 (100, 0, 400)
}

TEST_CASE("投影: UV は形の値のまま、平面は長い辺が 1 枚で縦横比を保つ") {
    const ProjectionFrame f = projection_frame(kBox);
    const Vec2 same = projected_uv(UvProjection::Uv, {0.3f, 1.7f}, {1, 2, 3}, {0, 0, -1}, f);
    CHECK(same.x == 0.3f);
    CHECK(same.y == 1.7f);
    for (const Vec3 n : {Vec3{0, 0, -1}, Vec3{1, 0, 0}, Vec3{0, 0, 1}}) {  // 面の向きによらない
        const Vec2 a = projected_uv(UvProjection::Planar, {}, {-100.0f, -50.0f, 10.0f}, n, f);
        CHECK(a.x == doctest::Approx(0.5f - 0.5f * kProjectionFill));
        CHECK(a.x > 0.0f);  // 側面はどこでもこの値。ちょうど 0 だと画像の反対の端と混ざる
        CHECK(a.y == doctest::Approx(0.5f - 50.0f / 400.0f * kProjectionFill));
        const Vec2 b = projected_uv(UvProjection::Planar, {}, {300.0f, 50.0f, 700.0f}, n, f);
        CHECK(b.x == doctest::Approx(0.5f + 0.5f * kProjectionFill));
        CHECK(b.x < 1.0f);
    }
}

TEST_CASE("投影: 三面投影は 6 つの向きとも同じ細かさで、外から見て左右が裏返らない") {
    const ProjectionFrame f = projection_frame(kBox);
    for (const Vec3 n : {Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0}, Vec3{0, 0, 1}, Vec3{0, 0, -1},
                         Vec3{0.6f, 0.3f, -0.2f}, Vec3{0.1f, -0.9f, 0.4f}}) {
        // 位置が 1 動いたときの uv の動き (一次式なので差分で求まる)
        const Vec3 at{20.0f, 10.0f, 100.0f};
        const auto uv = [&](Vec3 p) { return projected_uv(UvProjection::Box, {}, p, n, f); };
        const Vec2 o = uv(at);
        const Vec2 dx = uv(at + Vec3{100, 0, 0}) - o, dy = uv(at + Vec3{0, 100, 0}) - o, dz = uv(at + Vec3{0, 0, 100}) - o;
        const Vec3 u{dx.x, dy.x, dz.x}, v{dx.y, dy.y, dz.y};
        CHECK(length(u) == doctest::Approx(100.0f / 800.0f * kProjectionFill));
        CHECK(length(v) == doctest::Approx(100.0f / 800.0f * kProjectionFill));
        CHECK(dot(cross(u, v), n) < 0.0f);  // 右 × 下 = 奥 (法線の逆)
    }
    // 中心は画像の真ん中
    const Vec2 c = projected_uv(UvProjection::Box, {}, {100.0f, 0.0f, 400.0f}, {0, 0, -1}, f);
    CHECK(c.x == doctest::Approx(0.5f));
    CHECK(c.y == doctest::Approx(0.5f));
    // 範囲: 文字があれば縁取りを除いた範囲、文字でない形は全体
    TextMesh mesh;
    mesh.bounds = kBox;
    CHECK(projection_bounds(mesh).max.z == 800.0f);
    mesh.letters_bounds = {{0, 0, 0}, {10, 10, 5}};
    CHECK(projection_bounds(mesh).max.z == 5.0f);
    // つぶれた形でも壊れない
    const ProjectionFrame flat = projection_frame(Bounds{});
    CHECK(flat.inv_box < std::numeric_limits<float>::infinity());
}
