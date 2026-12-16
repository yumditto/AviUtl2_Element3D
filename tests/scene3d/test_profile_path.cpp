// S6-2 パス (エディタで描く 2D の輪郭) のテスト
#include <doctest.h>

#include <algorithm>
#include <cmath>

#include "../test_helpers.hpp"
#include "shape_string_maker.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/profile.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"

using namespace scene3d;
using text3d::Outline;
using text3d::Vec2;

namespace {

constexpr double kPi = 3.14159265358979;
constexpr float kKappa = 0.5522847f;  // 円を 4 つの 3 次ベジェで描くときのハンドルの長さ (半径に対する割合)

double area(const Outline& o) {
    double a = 0.0;
    for (const text3d::Contour& c : o.contours) a += text3d::signed_area(c);
    return a;
}

PathContour square(float x0, float y0, float x1, float y1, bool reverse = false) {
    PathContour c;
    c.points = {{{x0, y0}, {}, {}, false}, {{x1, y0}, {}, {}, false}, {{x1, y1}, {}, {}, false}, {{x0, y1}, {}, {}, false}};
    if (reverse) std::reverse(c.points.begin(), c.points.end());
    return c;
}

// 中心 (cx, cy)・半径 r の円 (なめらかな 4 点)
PathContour circle(float cx, float cy, float r) {
    const float h = r * kKappa;
    PathContour c;
    c.points = {{{cx, cy - r}, {-h, 0.0f}, {h, 0.0f}, true},
                {{cx + r, cy}, {0.0f, -h}, {0.0f, h}, true},
                {{cx, cy + r}, {h, 0.0f}, {-h, 0.0f}, true},
                {{cx - r, cy}, {0.0f, h}, {0.0f, -h}, true}};
    return c;
}

ProfileParams path_params(ProfilePath path) {
    ProfileParams p;
    p.kind = ProfileKind::Path;
    p.path = std::move(path);
    return p;
}

Object path_object(ProfilePath path, float depth = 40.0f) {
    Object o;
    o.id = "o1";
    o.type = ObjectType::Extrude;
    o.extrude = default_extrude(ProfileKind::Path);
    o.extrude.path = std::move(path);
    o.extrude.size.z = depth;
    return o;
}

bool near(Vec2 a, Vec2 b, float eps = 1e-3f) { return std::abs(a.x - b.x) <= eps && std::abs(a.y - b.y) <= eps; }

}  // namespace

TEST_CASE("パス: 直線と曲線を折れ線にし、描いた座標のまま (原点は動かさない)") {
    const Outline sq = build_profile_outline(path_params({square(100.0f, 0.0f, 300.0f, 100.0f)}), 0.1f);
    REQUIRE(sq.contours.size() == 1);
    CHECK(area(sq) == doctest::Approx(200.0 * 100.0).epsilon(1e-5));
    // 反時計回りに描いても、向きをそろえる (外は正の面積)
    const Outline rev = build_profile_outline(path_params({square(100.0f, 0.0f, 300.0f, 100.0f, true)}), 0.1f);
    CHECK(area(rev) == doctest::Approx(200.0 * 100.0).epsilon(1e-5));

    const Outline disc = build_profile_outline(path_params({circle(0.0f, 0.0f, 100.0f)}), 0.05f);
    REQUIRE(disc.contours.size() == 1);
    CHECK(area(disc) == doctest::Approx(kPi * 100.0 * 100.0).epsilon(2e-3));
    // 折れ線は曲線から tolerance 以内
    for (const Vec2& p : disc.contours[0]) CHECK(text3d::length(p) == doctest::Approx(100.0f).epsilon(3e-3));
}

TEST_CASE("パス: 重なった輪郭は穴 (向きに関係なく)、交差した輪郭も塗れる") {
    for (const bool reverse : {false, true}) {
        const Outline o = build_profile_outline(
            path_params({square(-100.0f, -100.0f, 100.0f, 100.0f), square(-50.0f, -50.0f, 50.0f, 50.0f, reverse)}), 0.1f);
        CHECK(o.contours.size() == 2);
        CHECK(area(o) == doctest::Approx(200.0 * 200.0 - 100.0 * 100.0).epsilon(1e-5));
    }
    // 8 の字 (自分と交差する 4 点): 2 つの三角形として塗る
    PathContour eight;
    eight.points = {{{0.0f, 0.0f}, {}, {}, false},
                    {{100.0f, 100.0f}, {}, {}, false},
                    {{100.0f, 0.0f}, {}, {}, false},
                    {{0.0f, 100.0f}, {}, {}, false}};
    const Outline e = build_profile_outline(path_params({eight}), 0.1f);
    CHECK(e.contours.size() == 2);
    CHECK(area(e) == doctest::Approx(2.0 * 0.5 * 100.0 * 50.0).epsilon(1e-4));
}

TEST_CASE("パス: 点が足りない・面積が無いときは空 (押し出しても壊れない)") {
    CHECK(build_profile_outline(path_params({}), 0.1f).contours.empty());
    PathContour two;
    two.points = {{{0.0f, 0.0f}, {}, {}, false}, {{100.0f, 0.0f}, {}, {}, false}};
    CHECK(build_profile_outline(path_params({two}), 0.1f).contours.empty());
    PathContour bad = square(0.0f, 0.0f, 10.0f, 10.0f);
    bad.points[1].out = {NAN, 0.0f};
    CHECK_NOTHROW((void)build_profile_outline(path_params({bad}), 0.1f));

    const text3d::TextMesh m = build_extrude_mesh(make_extrude_shape_request(path_object({}), ShapeQuality::Final));
    CHECK(text3d::concat_triangles(m).empty());
}

TEST_CASE("パス: 角の丸め・枠もかかる") {
    ProfileParams p = path_params({square(-100.0f, -100.0f, 100.0f, 100.0f)});
    p.corner = 20.0f;
    const Outline r = build_profile_outline(p, 0.05f);
    CHECK(area(r) == doctest::Approx(200.0 * 200.0 - (4.0 - kPi) * 20.0 * 20.0).epsilon(1e-3));
    p.corner = 0.0f;
    p.frame = 30.0f;
    const Outline f = build_profile_outline(p, 0.05f);
    CHECK(f.contours.size() == 2);
    CHECK(area(f) == doctest::Approx(200.0 * 200.0 - 140.0 * 140.0).epsilon(1e-4));
    // 角の丸めの上限は、パスの外接矩形の短い方の半分
    ProfileParams big = path_params({square(0.0f, 0.0f, 200.0f, 100.0f)});
    big.corner = 1000.0f;
    const Outline b = build_profile_outline(big, 0.05f);
    CHECK(area(b) == doctest::Approx(100.0 * 100.0 + kPi * 50.0 * 50.0).epsilon(2e-3));
}

TEST_CASE("パス: 押し出すと閉じた立体で、描いた位置のまま") {
    Object o = path_object({square(100.0f, 0.0f, 300.0f, 100.0f)}, 40.0f);
    const text3d::TextMesh m = build_extrude_mesh(make_extrude_shape_request(o, ShapeQuality::Final));
    const text3d::TriangleList t = text3d::concat_triangles(m);
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    CHECK(-text3d::test::signed_volume(t) == doctest::Approx(200.0 * 100.0 * 40.0).epsilon(1e-4));
    CHECK(m.bounds.min.x == doctest::Approx(100.0f).epsilon(1e-4));
    CHECK(m.bounds.max.x == doctest::Approx(300.0f).epsilon(1e-4));
    CHECK(m.bounds.min.y == doctest::Approx(0.0f));
    CHECK(m.bounds.max.y == doctest::Approx(100.0f).epsilon(1e-4));

    // 初めの形 (盾) も閉じた立体
    Object d = path_object(default_profile_path());
    d.bevel.width = 4.0f;
    d.bevel.depth = 4.0f;
    CHECK(text3d::test::is_closed_manifold(
        text3d::concat_triangles(build_extrude_mesh(make_extrude_shape_request(d, ShapeQuality::Final)))));
}

TEST_CASE("パス: 形の鍵は点が変わると変わり、なめらかの印・幅・高さでは変わらない") {
    Object o = path_object(default_profile_path());
    const std::string k = make_extrude_shape_request(o, ShapeQuality::Final).key;
    Object moved = o;
    moved.extrude.path[0].points[2].p.x += 0.5f;
    CHECK(make_extrude_shape_request(moved, ShapeQuality::Final).key != k);
    Object handle = o;
    handle.extrude.path[0].points[3].in.y += 1.0f;
    CHECK(make_extrude_shape_request(handle, ShapeQuality::Final).key != k);
    Object flag = o;
    flag.extrude.path[0].points[3].smooth = !flag.extrude.path[0].points[3].smooth;
    CHECK(make_extrude_shape_request(flag, ShapeQuality::Final).key == k);
    Object sized = o;
    sized.extrude.size.x = 999.0f;
    CHECK(make_extrude_shape_request(sized, ShapeQuality::Final).key == k);
    Object more = o;
    more.extrude.path.push_back(square(-10.0f, -10.0f, 10.0f, 10.0f));
    CHECK(make_extrude_shape_request(more, ShapeQuality::Final).key != k);
    // ほかの形は、パスを持っていても鍵に入れない
    Object star = o;
    star.extrude.kind = ProfileKind::Star;
    Object star2 = star;
    star2.extrude.path.clear();
    CHECK(make_extrude_shape_request(star, ShapeQuality::Final).key == make_extrude_shape_request(star2, ShapeQuality::Final).key);
}

TEST_CASE("パス: 区間を分けて点を足しても形は変わらない") {
    PathContour c = circle(0.0f, 0.0f, 100.0f);
    const PathContour before = c;
    const std::size_t at = insert_path_point(c, 1, 0.3f);
    CHECK(at == 2);
    REQUIRE(c.points.size() == 5);
    CHECK(c.points[2].smooth);
    CHECK(near(c.points[2].p, path_segment_point(before, 1, 0.3f)));
    // 分けた 2 つの区間の上の点は、元の区間の上にある
    for (int k = 0; k <= 10; ++k) {
        const float t = static_cast<float>(k) / 10.0f;
        CHECK(near(path_segment_point(c, 1, t), path_segment_point(before, 1, 0.3f * t), 2e-3f));
        CHECK(near(path_segment_point(c, 2, t), path_segment_point(before, 1, 0.3f + 0.7f * t), 2e-3f));
    }
    // 直線の区間: ハンドルの無い角の点
    PathContour s = square(0.0f, 0.0f, 100.0f, 100.0f);
    const std::size_t i = insert_path_point(s, 3, 0.25f);  // 最後の点 → 最初の点
    CHECK(i == 4);
    REQUIRE(s.points.size() == 5);
    CHECK(near(s.points[4].p, {0.0f, 75.0f}));
    CHECK(near(s.points[4].in, {}));
    CHECK_FALSE(s.points[4].smooth);
    CHECK(area(build_profile_outline(path_params({s}), 0.1f)) == doctest::Approx(100.0 * 100.0).epsilon(1e-5));
}

TEST_CASE("パス: 一番近い区間を探す") {
    const ProfilePath path{square(0.0f, 0.0f, 100.0f, 100.0f), circle(300.0f, 0.0f, 50.0f)};
    PathHit h = nearest_path_segment(path, {30.0f, -4.0f});
    CHECK(h.contour == 0);
    CHECK(h.segment == 0);
    CHECK(h.t == doctest::Approx(0.3f).epsilon(1e-3));
    CHECK(h.distance == doctest::Approx(4.0f).epsilon(1e-3));
    h = nearest_path_segment(path, {360.0f, 0.0f});
    CHECK(h.contour == 1);
    CHECK(h.distance == doctest::Approx(10.0f).epsilon(1e-2));
    CHECK(nearest_path_segment({}, {0.0f, 0.0f}).contour == -1);
}

TEST_CASE("パス: なめらかな点・角の点・ハンドルの連動") {
    PathContour s = square(0.0f, 0.0f, 120.0f, 90.0f);
    set_path_point_smooth(s, 1, true);  // (120, 0): 前 (0, 0)・次 (120, 90)
    PathPoint& p = s.points[1];
    CHECK(p.smooth);
    // ハンドルは一直線 (向きは前の点から次の点へ)、長さは前後の点までの 1/3
    CHECK(text3d::cross(p.in, p.out) == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(text3d::dot(p.out, Vec2{120.0f, 90.0f}) > 0.0f);
    CHECK(text3d::length(p.in) == doctest::Approx(40.0f).epsilon(1e-4));
    CHECK(text3d::length(p.out) == doctest::Approx(30.0f).epsilon(1e-4));
    // 出るハンドルを動かすと、入るハンドルは反対向き・長さはそのまま
    move_path_handle(p, true, {0.0f, 50.0f});
    CHECK(near(p.out, {0.0f, 50.0f}));
    CHECK(near(p.in, {0.0f, -40.0f}));
    // 角の点は反対を動かさない
    set_path_point_smooth(s, 1, false);
    CHECK(near(p.in, {}));
    CHECK(near(p.out, {}));
    move_path_handle(p, false, {-10.0f, 0.0f});
    CHECK(near(p.out, {}));
    CHECK(near(p.in, {-10.0f, 0.0f}));

    Vec2 lo, hi;
    REQUIRE(path_bounds({circle(10.0f, 20.0f, 50.0f)}, lo, hi));
    CHECK(lo.x == doctest::Approx(-40.0f).epsilon(1e-3));
    CHECK(hi.y == doctest::Approx(70.0f).epsilon(1e-3));
    CHECK_FALSE(path_bounds({}, lo, hi));
}

TEST_CASE("パス: シーンデータに書いて読み戻せる (ほかの形はパスを書かない)") {
    Scene scene;
    const std::string id = add_extrude(scene, ProfileKind::Path);
    Object& o = scene.objects.back();
    CHECK(o.name == "パス");
    CHECK(o.extrude.path.size() == 1);
    o.extrude.path.push_back(circle(0.0f, 0.0f, 30.0f));
    const std::string text = write_scene(scene);
    CHECK(text.find("\"path\"") != std::string::npos);
    Scene back;
    REQUIRE(parse_scene(text, back).ok);
    const Object& r = back.objects.at(0);
    CHECK(r.extrude.kind == ProfileKind::Path);
    REQUIRE(r.extrude.path.size() == 2);
    REQUIRE(r.extrude.path[1].points.size() == 4);
    CHECK(r.extrude.path[1].points[0].smooth);
    CHECK_FALSE(r.extrude.path[0].points[0].smooth);
    CHECK(near(r.extrude.path[1].points[1].out, {0.0f, 30.0f * kKappa}));
    CHECK(near(r.extrude.path[0].points[3].in, o.extrude.path[0].points[3].in));
    CHECK(make_extrude_shape_request(r, ShapeQuality::Final).key == make_extrude_shape_request(o, ShapeQuality::Final).key);

    Scene star;
    add_extrude(star, ProfileKind::Star);
    star.objects.back().extrude.path = default_profile_path();
    CHECK(write_scene(star).find("\"path\"") == std::string::npos);

    // 壊れた点は読み飛ばして知らせる
    std::string broken = text;
    const std::size_t at = broken.find("\"points\"");
    REQUIRE(at != std::string::npos);
    broken.insert(broken.find('[', at) + 1, "[1, 2, \"x\"], ");
    Scene b2;
    const LoadResult res = parse_scene(broken, b2);
    REQUIRE(res.ok);
    CHECK_FALSE(res.warnings.empty());
    CHECK(b2.objects.at(0).extrude.path[0].points.size() == o.extrude.path[0].points.size());
    (void)id;
}
