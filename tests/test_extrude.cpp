#include <doctest.h>

#include <cmath>

#include "test_helpers.hpp"
#include "text3d/extrude.hpp"
#include "text3d/material.hpp"

using namespace text3d;
using namespace text3d::test;

namespace {

constexpr ColorRGBA kFront{1, 0, 0, 1};
constexpr ColorRGBA kSide{0, 1, 0, 1};
constexpr ColorRGBA kBack{0, 0, 1, 1};

constexpr ColorRGBA kBevel{1, 1, 0, 1};
constexpr FaceColors kColors{kFront, kBevel, kSide, kBack};

ExtrudeParams params(float depth) {
    ExtrudeParams p;
    p.depth = depth;
    return p;
}

FlatShape ring_shape() {
    Outline o;
    o.contours.push_back(square(0, 0, 30));
    o.contours.push_back(reversed(square(10, 10, 10)));
    return tessellate(o);
}

TriangleList all(const ExtrudedGlyph& g) {
    TriangleList t = g.walls;
    t.insert(t.end(), g.caps.begin(), g.caps.end());
    return t;
}

}  // namespace

TEST_CASE("extrude: 穴あき形状は閉じた立体になり、頂点順・法線が規約どおり") {
    const ExtrudedGlyph g = extrude(ring_shape(), params(12.0f));
    const TriangleList t = all(g);
    check_triangle_winding(t);
    CHECK(is_closed_manifold(t));
    // 体積 = 面積 × 奥行き (規約上、符号付き体積は負)
    CHECK(signed_volume(t) == doctest::Approx(-800.0 * 12.0).epsilon(1e-4));
    // 前面 z=-6 / 背面 z=+6 の面積
    CHECK(cap_area(g.caps, -6.0f) == doctest::Approx(800.0));
    CHECK(cap_area(g.caps, 6.0f) == doctest::Approx(800.0));
    // 側面は外周 4×30 + 穴 4×10 の帯 (四角形 = 三角形2枚)
    CHECK(g.walls.size() == 8 * 6);
    CHECK(g.center.x == doctest::Approx(15.0f));
    CHECK(g.center.z == doctest::Approx(0.0f));
}

TEST_CASE("extrude: 面ごとの色と法線") {
    ExtrudedGlyph g = extrude(ring_shape(), params(10.0f));
    apply_face_colors(g.walls, kColors);
    apply_face_colors(g.caps, kColors);
    for (const auto& v : g.walls) {
        CHECK(v.face.group == FaceGroup::Side);
        CHECK(v.color.g == 1.0f);
        CHECK(v.normal.z == 0.0f);
        CHECK(length(v.normal) == doctest::Approx(1.0f));
    }
    for (const auto& v : g.caps) {
        if (v.normal.z < 0) {
            CHECK(v.face.group == FaceGroup::Front);
            CHECK(v.pos.z == doctest::Approx(-5.0f));
            CHECK(v.color.r == 1.0f);
        } else {
            CHECK(v.face.group == FaceGroup::Back);
            CHECK(v.pos.z == doctest::Approx(5.0f));
            CHECK(v.color.b == 1.0f);
        }
    }
    // 穴の内壁の法線は穴の中心を向く (= 立体の外向き)
    for (const auto& v : g.walls) {
        const bool on_hole = v.pos.x > 9.0f && v.pos.x < 21.0f && v.pos.y > 9.0f && v.pos.y < 21.0f;
        if (!on_hole) continue;
        const Vec2 to_center{15.0f - v.pos.x, 15.0f - v.pos.y};
        CHECK(v.normal.x * to_center.x + v.normal.y * to_center.y > 0.0f);
    }
}

TEST_CASE("extrude: 奥行き 0 は側面なしの両面1枚") {
    const ExtrudedGlyph g = extrude(ring_shape(), params(0.0f));
    CHECK(g.walls.empty());
    CHECK_FALSE(g.caps.empty());
    check_triangle_winding(g.caps);
    const ExtrudedGlyph n = extrude(ring_shape(), params(-5.0f));  // 負は 0 扱い
    CHECK(n.walls.empty());
}

TEST_CASE("extrude: 滑らかな曲面は法線を共有し、角は分ける") {
    // 正 64 角形 (隣の辺との角度差 5.6度) と正方形 (90度)
    Outline circle;
    Contour c;
    for (int i = 0; i < 64; ++i) {
        const float a = static_cast<float>(i) * 2.0f * 3.14159265f / 64.0f;
        c.push_back({50.0f * std::cos(a), 50.0f * std::sin(a)});  // y下向きで時計回り
    }
    circle.contours.push_back(c);
    const ExtrudedGlyph g = extrude(tessellate(circle), params(10.0f));
    check_triangle_winding(all(g));
    CHECK(is_closed_manifold(all(g)));
    for (const auto& v : g.walls) {
        // 共有法線 = 半径方向
        const Vec3 radial = normalize(Vec3{v.pos.x, v.pos.y, 0.0f});
        CHECK(dot(v.normal, radial) == doctest::Approx(1.0f).epsilon(1e-3));
    }

    Outline sq;
    sq.contours.push_back(square(0, 0, 10));
    const ExtrudedGlyph s = extrude(tessellate(sq), params(10.0f));
    for (const auto& v : s.walls) {
        // 角でも平均せず、どれかの軸方向
        CHECK((std::abs(v.normal.x) == doctest::Approx(1.0f) || std::abs(v.normal.y) == doctest::Approx(1.0f)));
    }
}

TEST_CASE("extrude: offset で平行移動する") {
    const ExtrudedGlyph g = extrude(ring_shape(), params(10.0f), {100.0f, -50.0f});
    const Bounds b = compute_bounds(all(g));
    CHECK(b.min.x == doctest::Approx(100.0f));
    CHECK(b.min.y == doctest::Approx(-50.0f));
    CHECK(b.max.x == doctest::Approx(130.0f));
    CHECK(g.center.x == doctest::Approx(115.0f));
}
