#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "../test_helpers.hpp"
#include "camera_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/basic_shape.hpp"
#include "scene3d/boolean.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"

using namespace scene3d;
using text3d::TriangleList;

namespace {

constexpr double kPi = 3.14159265358979;

TriangleList triangles(const BasicShape& s) {
    const text3d::TextMesh m = build_basic_shape_mesh(s);
    REQUIRE(m.glyphs.size() == 1);
    return m.glyphs[0].walls;
}

BasicShape make(BasicShapeKind kind, text3d::Vec3 size, float roundness = 0.0f) {
    BasicShape s;
    s.kind = kind;
    s.size = size;
    s.roundness = roundness;
    s.segments = 96;
    s.rings = 48;
    return s;
}

// 閉じた立体で、頂点の順・法線の向きが文字と同じ規約か。体積を返す (規約上、符号付き体積は負)
double check_solid(const BasicShape& s) {
    const TriangleList t = triangles(s);
    REQUIRE_FALSE(t.empty());
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    for (const text3d::MeshVertex& v : t) {
        CHECK(text3d::length(v.normal) == doctest::Approx(1.0f).epsilon(1e-3));
        // 法線は外向き (中心から頂点への向きと同じ側。円環は輪の芯から)
        if (s.kind != BasicShapeKind::Torus && s.kind != BasicShapeKind::Plane && text3d::length(v.pos) > 1.0f) {
            CHECK(text3d::dot(v.normal, v.pos) > 0.0f);
        }
    }
    return -text3d::test::signed_volume(t);
}

}  // namespace

TEST_CASE("基本図形: 立方体は閉じた立体で、大きさと体積が合う (角の丸みあり・なし)") {
    const BasicShape box = make(BasicShapeKind::Box, {200.0f, 100.0f, 50.0f});
    CHECK(check_solid(box) == doctest::Approx(200.0 * 100.0 * 50.0).epsilon(1e-4));
    const text3d::TextMesh m = build_basic_shape_mesh(box);
    CHECK(m.bounds.min.x == doctest::Approx(-100.0f));
    CHECK(m.bounds.max.y == doctest::Approx(50.0f));
    CHECK(m.bounds.max.z == doctest::Approx(25.0f));
    CHECK(m.triangle_count == 12);

    // 角の丸み r: 体積 = 箱 − 削れた分 (辺の 1/4 円柱 + 角の 1/8 球)
    const float r = 10.0f;
    BasicShape round = make(BasicShapeKind::Box, {200.0f, 100.0f, 50.0f}, r);
    round.round_segments = 16;
    const double a = 200.0 - 2 * r, b = 100.0 - 2 * r, c = 50.0 - 2 * r;
    const double expect = a * b * c + 2 * r * (a * b + b * c + c * a) + kPi * r * r * (a + b + c) + 4.0 / 3.0 * kPi * r * r * r;
    CHECK(check_solid(round) == doctest::Approx(expect).epsilon(2e-3));
    const text3d::TextMesh rm = build_basic_shape_mesh(round);
    CHECK(rm.bounds.max.x == doctest::Approx(100.0f));
    // 丸みは短い辺の半分まで (それより大きい値は縮める)
    CHECK(check_solid(make(BasicShapeKind::Box, {200.0f, 100.0f, 50.0f}, 999.0f)) > 0.0);
}

TEST_CASE("基本図形: 球・円柱・円錐・円環の体積が式に近い") {
    CHECK(check_solid(make(BasicShapeKind::Sphere, {200.0f, 100.0f, 60.0f})) ==
          doctest::Approx(4.0 / 3.0 * kPi * 100.0 * 50.0 * 30.0).epsilon(5e-3));
    CHECK(check_solid(make(BasicShapeKind::Cylinder, {100.0f, 300.0f, 100.0f})) ==
          doctest::Approx(kPi * 50.0 * 50.0 * 300.0).epsilon(2e-3));
    CHECK(check_solid(make(BasicShapeKind::Cylinder, {100.0f, 300.0f, 100.0f}, 20.0f)) <
          kPi * 50.0 * 50.0 * 300.0);
    CHECK(check_solid(make(BasicShapeKind::Cone, {100.0f, 300.0f, 100.0f})) ==
          doctest::Approx(kPi * 50.0 * 50.0 * 300.0 / 3.0).epsilon(2e-3));
    CHECK(check_solid(make(BasicShapeKind::Cone, {100.0f, 300.0f, 100.0f}, 15.0f)) <
          kPi * 50.0 * 50.0 * 300.0 / 3.0);
    // 円環: 外の直径 200、太さ 40 → 芯の半径 80、輪の半径 20
    CHECK(check_solid(make(BasicShapeKind::Torus, {200.0f, 200.0f, 40.0f})) ==
          doctest::Approx(2.0 * kPi * kPi * 80.0 * 20.0 * 20.0).epsilon(5e-3));
}

TEST_CASE("基本図形: 円柱は y が軸、円錐の先は上 (-y)、円環と平面はカメラ (-z) を向く") {
    const text3d::TextMesh cyl = build_basic_shape_mesh(make(BasicShapeKind::Cylinder, {100.0f, 300.0f, 60.0f}));
    CHECK(cyl.bounds.min.y == doctest::Approx(-150.0f));
    CHECK(cyl.bounds.max.x == doctest::Approx(50.0f));
    CHECK(cyl.bounds.max.z == doctest::Approx(30.0f).epsilon(1e-3));
    const TriangleList cone = triangles(make(BasicShapeKind::Cone, {100.0f, 300.0f, 100.0f}));
    float top_width = 0.0f;
    for (const auto& v : cone) {
        if (v.pos.y < -149.0f) top_width = std::max(top_width, std::abs(v.pos.x));
    }
    CHECK(top_width < 1e-3f);  // 上は点
    const text3d::TextMesh torus = build_basic_shape_mesh(make(BasicShapeKind::Torus, {200.0f, 200.0f, 40.0f}));
    CHECK(torus.bounds.max.x == doctest::Approx(100.0f).epsilon(1e-3));
    CHECK(torus.bounds.max.z == doctest::Approx(20.0f).epsilon(1e-3));
    // 平面: 表 (-z を向く) と裏の 2 枚
    const BasicShape plane = make(BasicShapeKind::Plane, {300.0f, 200.0f, 0.0f});
    const TriangleList p = triangles(plane);
    CHECK(p.size() == 12);
    text3d::test::check_triangle_winding(p);
    int front = 0;
    for (std::size_t i = 0; i < p.size(); i += 3) front += p[i].normal.z < 0.0f ? 1 : 0;
    CHECK(front == 2);
    CHECK(p[0].normal.z == doctest::Approx(-1.0f));
}

TEST_CASE("基本図形: 文字の効果を当てない印 (文字ではない) と鍵") {
    const text3d::TextMesh m = build_basic_shape_mesh(make(BasicShapeKind::Sphere, {100.0f, 100.0f, 100.0f}));
    for (const auto& v : m.glyphs[0].walls) CHECK(v.letter == text3d::kNoLetter);
    BasicShape a = make(BasicShapeKind::Box, {100.0f, 100.0f, 100.0f});
    BasicShape b = a;
    CHECK(basic_shape_key(a) == basic_shape_key(b));
    b.roundness = 5.0f;
    CHECK(basic_shape_key(a) != basic_shape_key(b));
    // 壊れた値でも作れる
    BasicShape bad = a;
    bad.size = {std::nanf(""), -50.0f, 0.0f};
    bad.segments = -3;
    CHECK_FALSE(build_basic_shape_mesh(bad).empty());
}

TEST_CASE("基本図形: シーンデータに書いて読み戻せ、形の作り置きで作られる") {
    Scene s = test::stage_without_camera();
    Object o;
    o.id = make_unique_id(s, "o");
    o.name = "球";
    o.type = ObjectType::Shape;
    o.shape = make(BasicShapeKind::Torus, {300.0f, 200.0f, 50.0f}, 0.0f);
    o.shape.round_segments = 3;
    s.objects.push_back(o);
    Scene back;
    const LoadResult r = parse_scene(write_scene(s), back);
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(r.warnings.empty());
    REQUIRE(back.objects.size() == 1);
    const Object& b = back.objects[0];
    CHECK(b.type == ObjectType::Shape);
    CHECK(b.shape.kind == BasicShapeKind::Torus);
    CHECK(b.shape.size.y == doctest::Approx(200.0f));
    CHECK(b.shape.segments == 96);
    CHECK(b.shape.round_segments == 3);
    CHECK_FALSE(b.shape.size_link);
    CHECK(write_scene(back) == write_scene(s));
    CHECK(write_scene(s).find("size_link") == std::string::npos);  // オフなら書かない (前の版と同じ文字)

    // 大きさのリンク (M2-11): オンなら書いて読み戻せる。形の鍵には入らない (作り直さない)
    {
        Scene linked = s;
        linked.objects[0].shape.size_link = true;
        Scene lb;
        REQUIRE(parse_scene(write_scene(linked), lb).ok);
        CHECK(lb.objects[0].shape.size_link);
        CHECK(basic_shape_key(linked.objects[0].shape) == basic_shape_key(s.objects[0].shape));
    }

    // 大きさ・丸みはキーを打てる
    s.animation.push_back(Track{o.id + ".shape.size", {Key{0.0, {100.0f, 100.0f, 100.0f}, Ease::Linear, {}, {}},
                                                       Key{1.0, {300.0f, 100.0f, 100.0f}, Ease::Linear, {}, {}}}});
    CHECK(validate(s).empty());
    CHECK(evaluate(s, 0.5).objects[0].shape.size.x == doctest::Approx(200.0f));

    // 形の作り置き: 同じ値なら作り直さない
    struct NoFonts : GlyphSourceFactory {
        std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
    } fonts;
    ShapeBuilder builder;
    const auto first = builder.get(o, ShapeQuality::Final, fonts);
    REQUIRE(first.get() != nullptr);  // shared_ptr のままでは MSVC で doctest が文字にできない
    CHECK(first->ok);
    CHECK(builder.get(o, ShapeQuality::Draft, fonts)->version == first->version);
    CHECK(builder.built == 1);
    o.shape.size.x = 400.0f;
    CHECK(builder.get(o, ShapeQuality::Final, fonts)->version != first->version);
    CHECK(builder.built == 2);
}

namespace {

BasicShape make_gem(GemCut cut) {
    const GemDefaults d = gem_defaults(cut);
    BasicShape s;
    s.kind = BasicShapeKind::Gem;
    s.size = d.size;
    s.gem = d.shape;
    return s;
}

// 三角形の面と頂点の法線のずれの最大 (0 = 平らな面。ガードルだけは丸く見せるので除く)
float worst_facet_tilt(const TriangleList& t) {
    float worst = 0.0f;
    for (std::size_t i = 0; i < t.size(); i += 3) {
        const text3d::Vec3 w = text3d::triangle_winding_normal(&t[i]);
        if (text3d::length(w) < 0.5f || std::abs(t[i].normal.z) < 1e-4f) continue;
        for (std::size_t k = 0; k < 3; ++k) worst = std::max(worst, 1.0f + text3d::dot(text3d::normalize(w), t[i + k].normal));
    }
    return worst;
}

// 向きの違う平らな面の数 (ガードル = z を向かない面は数えない)
int facet_count(const TriangleList& t) {
    std::vector<text3d::Vec3> seen;
    for (std::size_t i = 0; i < t.size(); i += 3) {
        const text3d::Vec3 n = t[i].normal;
        if (std::abs(n.z) < 1e-4f) continue;
        bool found = false;
        for (const text3d::Vec3& s : seen) found = found || text3d::length(s - n) < 1e-3f;
        if (!found) seen.push_back(n);
    }
    return static_cast<int>(seen.size());
}

void check_solid_triangles(const TriangleList& t) {
    REQUIRE_FALSE(t.empty());
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    for (const text3d::MeshVertex& v : t) {
        CHECK(text3d::length(v.normal) == doctest::Approx(1.0f).epsilon(1e-3));
        CHECK((std::isfinite(v.uv.x) && std::isfinite(v.uv.y)));
    }
}

}  // namespace

TEST_CASE("宝石: どのカットも閉じた立体で、面が平らで、大きさが外接の箱に合う") {
    for (int k = 0; k < kGemCutCount; ++k) {
        CAPTURE(k);
        BasicShape s = make_gem(static_cast<GemCut>(k));
        for (const text3d::Vec3 size : {s.size, text3d::Vec3{317.0f, 90.0f, 55.0f}}) {
            s.size = size;
            const TriangleList t = triangles(s);
            check_solid_triangles(t);
            CHECK(worst_facet_tilt(t) < 1e-4f);
            const text3d::Bounds b = build_basic_shape_mesh(s).bounds;
            CHECK(b.max.x - b.min.x == doctest::Approx(size.x).epsilon(1e-3));
            CHECK(b.max.y - b.min.y == doctest::Approx(size.y).epsilon(1e-3));
            CHECK(b.max.z - b.min.z == doctest::Approx(size.z).epsilon(1e-3));
        }
    }
}

TEST_CASE("宝石: 面の数が実際のカットと同じ (どの面も隣の面に削り取られていない)") {
    // ラウンド: テーブル 1・スター 8・ベゼル 8・アッパー 16・ローワー 16・メイン 8
    CHECK(facet_count(triangles(make_gem(GemCut::Round))) == 57);
    CHECK(facet_count(triangles(make_gem(GemCut::Marquise))) == 57);
    CHECK(facet_count(triangles(make_gem(GemCut::Pear))) == 57);
    CHECK(facet_count(triangles(make_gem(GemCut::Trilliant))) == 43);
    CHECK(facet_count(triangles(make_gem(GemCut::Emerald))) == 1 + 8 * 6);
    CHECK(facet_count(triangles(make_gem(GemCut::Rose))) == 1 + 24);
    CHECK(facet_count(triangles(make_gem(GemCut::Heart))) >= 60);
}

TEST_CASE("宝石: テーブル・クラウン・ガードルが割合どおり、極端な値でも閉じた立体") {
    BasicShape s = make_gem(GemCut::Round);
    s.size = {200.0f, 200.0f, 100.0f};
    s.gem.table = 60.0f;
    s.gem.crown = 30.0f;
    s.gem.girdle = 10.0f;
    float table = 0.0f, top = 100.0f, bottom = -100.0f;
    for (const text3d::MeshVertex& v : triangles(s)) {
        if (v.pos.z < -49.99f) table = std::max(table, std::hypot(v.pos.x, v.pos.y));
        if (std::hypot(v.pos.x, v.pos.y) > 99.9f) {
            top = std::min(top, v.pos.z);
            bottom = std::max(bottom, v.pos.z);
        }
    }
    CHECK(table == doctest::Approx(60.0f).epsilon(1e-3));
    CHECK(top == doctest::Approx(-20.0f).epsilon(1e-3));     // -50 + 30
    CHECK(bottom == doctest::Approx(-10.0f).epsilon(1e-3));  // その 10 下
    for (int k = 0; k < kGemCutCount; ++k) {
        for (const float table_size : {0.0f, 100.0f, std::nanf("")}) {
            for (const float crown : {0.0f, 100.0f}) {
                for (const float girdle : {0.0f, 100.0f}) {
                    CAPTURE(k);
                    CAPTURE(table_size);
                    CAPTURE(crown);
                    CAPTURE(girdle);
                    BasicShape bad = make_gem(static_cast<GemCut>(k));
                    bad.gem.table = table_size;
                    bad.gem.crown = crown;
                    bad.gem.girdle = girdle;
                    bad.segments = 3;
                    check_solid_triangles(triangles(bad));
                }
            }
        }
    }
}

TEST_CASE("宝石: ハートは左右対称で上の真ん中がへこみ、テーブルはカメラ (-z) を向く") {
    const TriangleList t = triangles(make_gem(GemCut::Heart));
    float top = 100.0f, cleft = 100.0f;
    bool table = false;
    for (std::size_t i = 0; i < t.size(); ++i) {
        top = std::min(top, t[i].pos.y);
        if (std::abs(t[i].pos.x) < 1e-3f) cleft = std::min(cleft, t[i].pos.y);
        table = table || t[i].normal.z < -0.999f;
    }
    CHECK(top == doctest::Approx(-90.0f).epsilon(1e-3));
    CHECK(cleft > top + 15.0f);
    CHECK(table);
}

TEST_CASE("水晶: 1 本は閉じた立体で大きさが合い、不揃い 0・角 4・両端で正八面体") {
    BasicShape s;
    s.kind = BasicShapeKind::Quartz;
    s.size = default_shape_size(s.kind);
    for (int seed = 1; seed <= 20; ++seed) {
        for (const bool both : {false, true}) {
            CAPTURE(seed);
            s.quartz.seed = seed;
            s.quartz.double_ended = both;
            s.quartz.irregular = seed % 2 ? 100.0f : 40.0f;
            s.quartz.tip = seed % 3 ? 22.0f : 100.0f;
            check_solid(s);
            const text3d::Bounds b = build_basic_shape_mesh(s).bounds;
            CHECK(b.max.x == doctest::Approx(60.0f).epsilon(1e-3));
            CHECK(b.min.y == doctest::Approx(-130.0f).epsilon(1e-3));
        }
    }
    s.size = {200.0f, 200.0f, 200.0f};
    s.quartz = {4, 50.0f, true, 0.0f, 1, 45.0f, 1};
    CHECK(triangles(s).size() == 8 * 3);
    CHECK(check_solid(s) == doctest::Approx(200.0 * 200.0 * 200.0 / 3.0).epsilon(1e-3));
}

TEST_CASE("水晶: 群晶は重なりの無い 1 つの立体で、底がそろい、同じ値なら同じ形・乱数で変わる") {
    BasicShape s;
    s.kind = BasicShapeKind::Quartz;
    s.size = default_shape_size(s.kind);
    for (const int count : {2, 5, 12, kMaxQuartzCount}) {
        for (const float spread : {0.0f, 45.0f, 85.0f}) {
            for (const bool both : {false, true}) {
                if (both && count == kMaxQuartzCount) continue;
                CAPTURE(count);
                CAPTURE(spread);
                CAPTURE(both);
                s.quartz.count = count;
                s.quartz.spread = spread;
                s.quartz.double_ended = both;
                const text3d::TextMesh m = build_basic_shape_mesh(s);
                const TriangleList& t = m.glyphs[0].walls;
                text3d::test::check_triangle_winding(t);
                CHECK(is_closed_solid(m));
                CHECK(worst_facet_tilt(t) < 1e-3f);
                if (!both) CHECK(m.bounds.max.y == doctest::Approx(130.0f).epsilon(1e-3));
                // 1 本より大きく、1 本ずつの合計より小さい
                CHECK(-text3d::test::signed_volume(t) > 1.0);
            }
        }
    }
    s.quartz = {};
    s.quartz.count = 5;
    const TriangleList a = triangles(s), b = triangles(s);
    REQUIRE(a.size() == b.size());
    bool same = true;
    for (std::size_t i = 0; i < a.size(); ++i) same = same && text3d::length(a[i].pos - b[i].pos) == 0.0f;
    CHECK(same);
    s.quartz.seed = 2;
    const TriangleList c = triangles(s);
    bool differs = c.size() != a.size();
    for (std::size_t i = 0; !differs && i < a.size(); ++i) differs = text3d::length(a[i].pos - c[i].pos) > 1.0f;
    CHECK(differs);
}

TEST_CASE("宝石・水晶: 値を保存して読み戻せ、キーで動き、鍵が変わる。ほかの図形には書かない") {
    Scene s = test::stage_without_camera();
    const std::string gem = add_shape(s, BasicShapeKind::Gem), quartz = add_shape(s, BasicShapeKind::Quartz);
    CHECK(find_object(s, gem)->name == "宝石");
    CHECK(find_object(s, gem)->shape.size.z == doctest::Approx(122.0f));
    REQUIRE(s.objects.size() == 2);
    s.objects[0].shape.gem = {GemCut::Heart, 61.0f, 33.0f, 7.0f};
    s.objects[1].shape.quartz = {5, 31.0f, true, 12.0f, 9, 70.0f, 42};
    Scene back;
    const LoadResult r = parse_scene(write_scene(s), back);
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(r.warnings.empty());
    CHECK((find_object(back, gem)->shape.gem == find_object(s, gem)->shape.gem));
    CHECK((find_object(back, quartz)->shape.quartz == find_object(s, quartz)->shape.quartz));
    CHECK((find_object(back, quartz)->shape.kind == BasicShapeKind::Quartz));

    // どの値も鍵に入っている (入れ忘れると、値を変えても前の形のまま)
    const BasicShape g = find_object(s, gem)->shape, q = find_object(s, quartz)->shape;
    const auto differs = [](const BasicShape& a, auto change) {
        BasicShape b = a;
        change(b);
        return basic_shape_key(a) != basic_shape_key(b) && !same_basic_shape(a, b);
    };
    CHECK(differs(g, [](BasicShape& b) { b.gem.cut = GemCut::Pear; }));
    CHECK(differs(g, [](BasicShape& b) { b.gem.table += 1.0f; }));
    CHECK(differs(g, [](BasicShape& b) { b.gem.crown += 1.0f; }));
    CHECK(differs(g, [](BasicShape& b) { b.gem.girdle += 1.0f; }));
    CHECK(differs(q, [](BasicShape& b) { b.quartz.sides += 1; }));
    CHECK(differs(q, [](BasicShape& b) { b.quartz.tip += 1.0f; }));
    CHECK(differs(q, [](BasicShape& b) { b.quartz.double_ended = false; }));
    CHECK(differs(q, [](BasicShape& b) { b.quartz.irregular += 1.0f; }));
    CHECK(differs(q, [](BasicShape& b) { b.quartz.count += 1; }));
    CHECK(differs(q, [](BasicShape& b) { b.quartz.spread += 1.0f; }));
    CHECK(differs(q, [](BasicShape& b) { b.quartz.seed += 1; }));

    const std::vector<std::string> targets = list_properties(s);
    for (const std::string& name : {gem + ".shape.gem.table", gem + ".shape.gem.crown", gem + ".shape.gem.girdle",
                                    quartz + ".shape.quartz.tip", quartz + ".shape.quartz.irregular", quartz + ".shape.quartz.spread"}) {
        CAPTURE(name);
        CHECK(std::find(targets.begin(), targets.end(), name) != targets.end());
        CHECK(property_info(s, name).dims == 1);
    }

    Scene plain = test::stage_without_camera();
    add_shape(plain, BasicShapeKind::Box);
    const std::string text = write_scene(plain);
    CHECK(text.find("\"gem\"") == std::string::npos);
    CHECK(text.find("\"quartz\"") == std::string::npos);
}
