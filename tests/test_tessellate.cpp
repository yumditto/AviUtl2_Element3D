#include <doctest.h>

#include <cmath>
#include <limits>

#include "test_helpers.hpp"
#include "text3d/extrude.hpp"
#include "text3d/tessellate.hpp"

using namespace text3d;
using text3d::test::reversed;
using text3d::test::square;

namespace {

double triangles_area(const FlatShape& s) {
    double a = 0.0;
    for (size_t i = 0; i < s.cap_indices.size(); i += 3) {
        const Vec2 p0 = s.cap_vertices[s.cap_indices[i]];
        const Vec2 p1 = s.cap_vertices[s.cap_indices[i + 1]];
        const Vec2 p2 = s.cap_vertices[s.cap_indices[i + 2]];
        const float c = cross(p1 - p0, p2 - p0);
        CHECK(c > 0.0f);  // 規約: 時計回り
        a += c * 0.5;
    }
    return a;
}

double boundaries_area(const FlatShape& s) {
    double a = 0.0;
    for (const auto& c : s.boundaries) a += signed_area(c);
    return a;
}

}  // namespace

TEST_CASE("tessellate: 空・面積ゼロの入力は空を返す") {
    CHECK(tessellate(Outline{}).empty());
    Outline line;
    line.contours.push_back({{0, 0}, {10, 0}, {20, 0}});
    CHECK(tessellate(line).empty());
    Outline nan;
    nan.contours.push_back({{0, 0}, {std::numeric_limits<float>::quiet_NaN(), 0}, {0, 10}});
    CHECK(tessellate(nan).empty());
}

TEST_CASE("tessellate: 正方形 (入力の向きに関係なく外側は正の向き)") {
    for (bool rev : {false, true}) {
        Outline o;
        o.contours.push_back(rev ? reversed(square(0, 0, 10)) : square(0, 0, 10));
        const FlatShape s = tessellate(o);
        REQUIRE_FALSE(s.empty());
        REQUIRE(s.boundaries.size() == 1);
        CHECK(signed_area(s.boundaries[0]) == doctest::Approx(100.0f));
        CHECK(triangles_area(s) == doctest::Approx(100.0));
    }
}

TEST_CASE("tessellate: 穴あき (「ロ」の形) は外側が正・穴が負の輪郭になる") {
    for (FillRule rule : {FillRule::NonZero, FillRule::EvenOdd}) {
        Outline o;
        o.fill_rule = rule;
        o.contours.push_back(square(0, 0, 30));
        o.contours.push_back(reversed(square(10, 10, 10)));
        const FlatShape s = tessellate(o);
        REQUIRE(s.boundaries.size() == 2);
        int positive = 0, negative = 0;
        for (const auto& c : s.boundaries) (signed_area(c) > 0 ? positive : negative)++;
        CHECK(positive == 1);
        CHECK(negative == 1);
        CHECK(boundaries_area(s) == doctest::Approx(800.0));
        CHECK(triangles_area(s) == doctest::Approx(800.0));
    }
}

TEST_CASE("tessellate: 重なった輪郭 (可変フォント等) は非ゼロ規則で1つに統合される") {
    Outline o;
    o.fill_rule = FillRule::NonZero;
    o.contours.push_back(square(0, 0, 20));
    o.contours.push_back(square(10, 0, 20));  // 半分重なる、同じ向き
    const FlatShape s = tessellate(o);
    REQUIRE(s.boundaries.size() == 1);  // 内側に余計な側面ができない
    CHECK(boundaries_area(s) == doctest::Approx(600.0));
    CHECK(triangles_area(s) == doctest::Approx(600.0));

    // 偶奇規則なら重なり部分は抜ける
    o.fill_rule = FillRule::EvenOdd;
    const FlatShape e = tessellate(o);
    CHECK(triangles_area(e) == doctest::Approx(400.0));
}

TEST_CASE("remove_collinear_points: 直線の途中の点を取り除き、2回かけても同じ") {
    const Contour c{{0, 0}, {5, 0}, {10, 0}, {10, 5}, {10, 10}, {0, 10}, {0, 5}};
    const Contour r = remove_collinear_points(c, 1e-5f);
    CHECK(r.size() == 4);
    CHECK(remove_collinear_points(r, 1e-5f).size() == 4);
    // 折り返し (180度) は残す
    const Contour spike{{0, 0}, {10, 0}, {5, 0}, {5, 5}};
    CHECK(remove_collinear_points(spike, 1e-5f).size() == 4);
}

TEST_CASE("tessellate: 穴の辺と対角線が一直線に並んでも、面積ゼロの三角形を残して T字接合を作らない") {
    // B の字のように、2つの穴の左の辺が同じ x にある (Inter Black の B で T字接合が出ていた形)
    Outline o;
    o.contours = {square(0, 0, 30), reversed(square(10, 3, 10)), reversed(square(10, 17, 10))};
    const FlatShape s = tessellate(o);
    REQUIRE_FALSE(s.empty());
    // 押し出した立体が閉じていれば、キャップに T字接合 (辺の途中に別の三角形の頂点) は無い
    ExtrudeParams p;
    p.depth = 10.0f;
    const ExtrudedGlyph g = extrude(s, p);
    TriangleList t = g.walls;
    t.insert(t.end(), g.caps.begin(), g.caps.end());
    CHECK(text3d::test::is_closed_manifold(t));
}
