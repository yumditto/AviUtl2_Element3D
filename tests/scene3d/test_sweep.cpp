// S6-4 スイープ (断面のパスをレールのパスに沿わせる) のテスト
#include <doctest.h>

#include <algorithm>
#include <cmath>

#include "../test_helpers.hpp"
#include "shape_string_maker.hpp"
#include "material_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/sweep.hpp"

using namespace scene3d;
using text3d::MeshVertex;
using text3d::TriangleList;
using text3d::Vec2;
using text3d::Vec3;

namespace {

constexpr double kPi = 3.14159265358979;

PathContour rect(float x0, float y0, float x1, float y1) {
    PathContour c;
    c.points = {{{x0, y0}, {}, {}, false}, {{x1, y0}, {}, {}, false}, {{x1, y1}, {}, {}, false}, {{x0, y1}, {}, {}, false}};
    return c;
}

PathContour line(std::initializer_list<Vec2> pts, bool closed = false) {
    PathContour c;
    c.closed = closed;
    for (const Vec2 p : pts) c.points.push_back({p, {}, {}, false});
    return c;
}

SweepParams params(ProfilePath section, ProfilePath rail) {
    SweepParams p;
    p.section = std::move(section);
    p.rail = std::move(rail);
    return p;
}

TriangleList tris(const text3d::TextMesh& m) { return text3d::concat_triangles(m); }

std::size_t count_group(const TriangleList& t, text3d::FaceGroup g) {
    return static_cast<std::size_t>(std::count_if(t.begin(), t.end(), [g](const MeshVertex& v) { return v.face.group == g; })) / 3;
}

double volume(const TriangleList& t) { return -text3d::test::signed_volume(t); }

}  // namespace

TEST_CASE("スイープ: まっすぐなレールと四角の断面は角柱 (閉じた立体・体積・置く向き)") {
    // レール: (0,0) → (200,0)。断面: 20 × 20 の正方形 (原点が中心)
    const text3d::TextMesh m = build_sweep_mesh(params({rect(-10.0f, -10.0f, 10.0f, 10.0f)}, {line({{0.0f, 0.0f}, {200.0f, 0.0f}})}), 0.1f);
    REQUIRE(m.glyphs.size() == 2);  // まわりの面 + 両端の切り口
    CHECK_FALSE(m.glyphs[0].indices.empty());  // 頂点を共有する形
    const TriangleList t = tris(m);
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    CHECK(volume(t) == doctest::Approx(200.0 * 400.0).epsilon(1e-4));
    CHECK(m.bounds.min.x == doctest::Approx(0.0f));
    CHECK(m.bounds.max.x == doctest::Approx(200.0f));
    CHECK(m.bounds.min.y == doctest::Approx(-10.0f));
    CHECK(m.bounds.max.y == doctest::Approx(10.0f));
    CHECK(m.bounds.min.z == doctest::Approx(-10.0f));
    CHECK(m.bounds.max.z == doctest::Approx(10.0f));
    CHECK(m.triangle_count == t.size() / 3);
    CHECK(count_group(t, text3d::FaceGroup::Side) == 4u);  // 両端のふた (2 枚ずつ)
    for (const MeshVertex& v : t) {
        CHECK(v.letter == text3d::kNoLetter);
        CHECK(text3d::length(v.normal) == doctest::Approx(1.0f));
        if (v.face.group == text3d::FaceGroup::Side) CHECK(std::abs(v.normal.x) == doctest::Approx(1.0f));
    }

    // 断面の x はレールの進む向きの右 (右へ進むなら下 = +Y)、断面の y (下) は奥 (+Z)
    const text3d::TextMesh off =
        build_sweep_mesh(params({rect(20.0f, -40.0f, 30.0f, -30.0f)}, {line({{0.0f, 0.0f}, {100.0f, 0.0f}})}), 0.1f);
    CHECK(off.bounds.min.y == doctest::Approx(20.0f));
    CHECK(off.bounds.max.y == doctest::Approx(30.0f));
    CHECK(off.bounds.min.z == doctest::Approx(-40.0f));
    CHECK(off.bounds.max.z == doctest::Approx(-30.0f));
    // 下へ進むレールでは、断面の x は左 (-X)
    const text3d::TextMesh down =
        build_sweep_mesh(params({rect(20.0f, -5.0f, 30.0f, 5.0f)}, {line({{0.0f, 0.0f}, {0.0f, 100.0f}})}), 0.1f);
    CHECK(down.bounds.min.x == doctest::Approx(-30.0f));
    CHECK(down.bounds.max.x == doctest::Approx(-20.0f));
}

TEST_CASE("スイープ: 閉じたレール (輪) はふた無しでつながる・角は二等分の面で折る") {
    // 200 × 200 の正方形のレール、幅 20・奥行き 20 の断面 → 額縁 (外 220、内 180)
    const PathContour loop = line({{-100.0f, -100.0f}, {100.0f, -100.0f}, {100.0f, 100.0f}, {-100.0f, 100.0f}}, true);
    for (const bool reverse : {false, true}) {
        PathContour r = loop;
        if (reverse) std::reverse(r.points.begin(), r.points.end());
        const text3d::TextMesh m = build_sweep_mesh(params({rect(-10.0f, -10.0f, 10.0f, 10.0f)}, {r}), 0.1f);
        REQUIRE(m.glyphs.size() == 1);  // 切り口なし
        const TriangleList t = tris(m);
        text3d::test::check_triangle_winding(t);
        CHECK(text3d::test::is_closed_manifold(t));
        CHECK(volume(t) == doctest::Approx((220.0 * 220.0 - 180.0 * 180.0) * 20.0).epsilon(1e-4));
        CHECK(m.bounds.min.x == doctest::Approx(-110.0f));
        CHECK(m.bounds.max.y == doctest::Approx(110.0f));
        // 角は 90 度 (30 度より大きい): 法線は軸に沿った向きだけ (なめらかにつながない)
        for (const MeshVertex& v : t) {
            const float m3 = std::max({std::abs(v.normal.x), std::abs(v.normal.y), std::abs(v.normal.z)});
            CHECK(m3 == doctest::Approx(1.0f));
        }
    }
}

TEST_CASE("スイープ: 円の断面と円のレールはトーラス (なめらかな法線)") {
    const auto circle = [](float cx, float cy, float r) {
        const float h = r * 0.5522847f;
        PathContour c;
        c.points = {{{cx, cy - r}, {-h, 0.0f}, {h, 0.0f}, true},
                    {{cx + r, cy}, {0.0f, -h}, {0.0f, h}, true},
                    {{cx, cy + r}, {h, 0.0f}, {-h, 0.0f}, true},
                    {{cx - r, cy}, {0.0f, h}, {0.0f, -h}, true}};
        return c;
    };
    const text3d::TextMesh m = build_sweep_mesh(params({circle(0.0f, 0.0f, 20.0f)}, {circle(0.0f, 0.0f, 100.0f)}), 0.05f);
    REQUIRE(m.glyphs.size() == 1);
    const TriangleList t = tris(m);
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    // パップスの定理: 2π × 100 × π × 20² (ベジェの円は少しだけ大きい)
    CHECK(volume(t) == doctest::Approx(2.0 * kPi * 100.0 * kPi * 400.0).epsilon(5e-3));
    // 法線はレールの円 (z = 0、半径 100) の上の一番近い点から外
    for (const MeshVertex& v : t) {
        const float r = std::hypot(v.pos.x, v.pos.y);
        const Vec3 center{v.pos.x * 100.0f / r, v.pos.y * 100.0f / r, 0.0f};
        CHECK(text3d::dot(text3d::normalize(v.pos - center), v.normal) > 0.99f);
    }
}

TEST_CASE("スイープ: 範囲 (始め・終わり) で一部だけ作る") {
    const ProfilePath sq{rect(-10.0f, -10.0f, 10.0f, 10.0f)};
    SweepParams p = params(sq, {line({{0.0f, 0.0f}, {100.0f, 0.0f}, {100.0f, 100.0f}})});  // 長さ 200 の L 字
    p.end = 25.0f;
    text3d::TextMesh m = build_sweep_mesh(p, 0.1f);
    CHECK(m.bounds.max.x == doctest::Approx(50.0f));
    CHECK(volume(tris(m)) == doctest::Approx(50.0 * 400.0).epsilon(1e-4));
    // 角をまたぐ: 始め 25%・終わり 75% → (50,0) → (100,0) → (100,50)
    p.start = 25.0f;
    p.end = 75.0f;
    m = build_sweep_mesh(p, 0.1f);
    const TriangleList t = tris(m);
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    CHECK(m.bounds.min.x == doctest::Approx(50.0f));
    CHECK(m.bounds.max.x == doctest::Approx(110.0f));
    CHECK(m.bounds.max.y == doctest::Approx(50.0f));
    CHECK(m.bounds.min.y == doctest::Approx(-10.0f));
    // 角の二等分で折った 2 本の角柱: 中心線の長さ × 断面 (角の内と外の差は打ち消す)
    CHECK(volume(t) == doctest::Approx(100.0 * 400.0).epsilon(1e-4));
    // 始めと終わりが同じ・逆なら空
    p.start = p.end = 40.0f;
    CHECK(build_sweep_mesh(p, 0.1f).empty());
    p.start = 60.0f;
    CHECK(build_sweep_mesh(p, 0.1f).empty());
    // 閉じたレールも一部だけなら切り口にふた
    SweepParams loop = params(sq, {line({{-100.0f, -100.0f}, {100.0f, -100.0f}, {100.0f, 100.0f}, {-100.0f, 100.0f}}, true)});
    loop.end = 50.0f;
    const TriangleList lt = tris(build_sweep_mesh(loop, 0.1f));
    CHECK(text3d::test::is_closed_manifold(lt));
    CHECK(count_group(lt, text3d::FaceGroup::Side) == 4u);
}

TEST_CASE("スイープ: ねじり・終わりの大きさ") {
    // 平たい断面 (幅 40・厚み 4) を 90 度ねじる: 始めは y に広がり、終わりは z に広がる
    SweepParams p = params({rect(-20.0f, -2.0f, 20.0f, 2.0f)}, {line({{0.0f, 0.0f}, {200.0f, 0.0f}})});
    p.twist = 90.0f;
    const text3d::TextMesh m = build_sweep_mesh(p, 0.1f);
    const TriangleList t = tris(m);
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    // ねじっても断面の面積は同じ (四角形を三角形 2 枚に分けた分だけ少し小さい)
    CHECK(volume(t) == doctest::Approx(200.0 * 160.0).epsilon(3e-2));
    float y_end = 0.0f, z_end = 0.0f, y_start = 0.0f, z_start = 0.0f;
    for (const MeshVertex& v : t) {
        if (v.pos.x > 199.99f) {
            y_end = std::max(y_end, std::abs(v.pos.y));
            z_end = std::max(z_end, std::abs(v.pos.z));
        }
        if (v.pos.x < 0.01f) {
            y_start = std::max(y_start, std::abs(v.pos.y));
            z_start = std::max(z_start, std::abs(v.pos.z));
        }
        CHECK(text3d::length(v.normal) == doctest::Approx(1.0f));
    }
    CHECK(y_start == doctest::Approx(20.0f));
    CHECK(z_start == doctest::Approx(2.0f));
    CHECK(y_end == doctest::Approx(2.0f).epsilon(1e-3));
    CHECK(z_end == doctest::Approx(20.0f).epsilon(1e-3));
    // ねじると細かく分ける (半径 20 で許容 0.1 → 1 区間 1 度 → 90 区間)
    CHECK(m.triangle_count >= 90u * 8u);

    // 終わりの大きさ 50%: 角すい台 (200/3 × (400 + 100 + 200))
    SweepParams s = params({rect(-10.0f, -10.0f, 10.0f, 10.0f)}, {line({{0.0f, 0.0f}, {200.0f, 0.0f}})});
    s.scale = 50.0f;
    const TriangleList st = tris(build_sweep_mesh(s, 0.1f));
    CHECK(text3d::test::is_closed_manifold(st));
    CHECK(volume(st) == doctest::Approx(200.0 / 3.0 * 700.0).epsilon(1e-4));
    // 細る面の法線は進む向きへ傾く (手前の面 z = -10 + 0.025x の外向きの法線は (0.025, 0, -1) の向き)
    for (const MeshVertex& v : st) {
        if (v.face.group == text3d::FaceGroup::Front && v.normal.z < -0.9f) {
            CHECK(v.normal.x == doctest::Approx(0.025f / std::sqrt(1.0f + 0.025f * 0.025f)).epsilon(1e-3));
        }
    }
    // 閉じたレールで終わりの大きさが違うと、つなぎ目で切ってふたをする
    SweepParams ls = params({rect(-10.0f, -10.0f, 10.0f, 10.0f)},
                            {line({{-100.0f, -100.0f}, {100.0f, -100.0f}, {100.0f, 100.0f}, {-100.0f, 100.0f}}, true)});
    ls.scale = 50.0f;
    CHECK(count_group(tris(build_sweep_mesh(ls, 0.1f)), text3d::FaceGroup::Side) > 0u);
    ls.scale = 100.0f;
    ls.twist = 360.0f;  // 一回りのねじりはつながる
    const text3d::TextMesh lt = build_sweep_mesh(ls, 0.1f);
    CHECK(lt.glyphs.size() == 1u);
    CHECK(text3d::test::is_closed_manifold(tris(lt)));
    // 角のあるレールでねじっても裏返らない (角の近くには分ける点を置かない)
    for (const float tw : {45.0f, 90.0f, 720.0f}) {
        for (const bool closed : {false, true}) {
            SweepParams q = ls;
            q.twist = tw;
            q.rail[0].closed = closed;
            const TriangleList qt = tris(build_sweep_mesh(q, 0.1f));
            text3d::test::check_triangle_winding(qt);
            CHECK(text3d::test::is_closed_manifold(qt));
        }
    }
}

TEST_CASE("スイープ: 開いた断面は表と裏の 2 枚の帯 (表は原点から外・平らなら手前)") {
    // 平らな線 (幅 40): 表は手前 (-Z)
    const TriangleList flat =
        tris(build_sweep_mesh(params({line({{-20.0f, 0.0f}, {20.0f, 0.0f}})}, {line({{0.0f, 0.0f}, {100.0f, 0.0f}})}), 0.1f));
    text3d::test::check_triangle_winding(flat);
    CHECK(count_group(flat, text3d::FaceGroup::Front) == 2u);
    CHECK(count_group(flat, text3d::FaceGroup::Back) == 2u);
    for (const MeshVertex& v : flat) CHECK(v.normal.z == doctest::Approx(v.face.group == text3d::FaceGroup::Front ? -1.0f : 1.0f));
    // 原点のまわりの半円 (右から描いても左から描いても): 表は外
    for (const bool rev : {false, true}) {
        const float h = 30.0f * 0.5522847f;
        PathContour arc;
        arc.closed = false;
        arc.points = {{{30.0f, 0.0f}, {}, {0.0f, -h}, true}, {{0.0f, -30.0f}, {h, 0.0f}, {-h, 0.0f}, true}, {{-30.0f, 0.0f}, {0.0f, -h}, {}, true}};
        if (rev) {
            std::reverse(arc.points.begin(), arc.points.end());
            for (PathPoint& q : arc.points) std::swap(q.in, q.out);
        }
        const TriangleList t = tris(build_sweep_mesh(params({arc}, {line({{0.0f, 0.0f}, {100.0f, 0.0f}})}), 0.1f));
        for (const MeshVertex& v : t) {
            const Vec3 radial = text3d::normalize(Vec3{0.0f, v.pos.y, v.pos.z});
            CHECK(text3d::dot(radial, v.normal) == doctest::Approx(v.face.group == text3d::FaceGroup::Front ? 1.0f : -1.0f).epsilon(2e-2));
        }
    }
    // 開いた断面はふたを作らない
    CHECK(build_sweep_mesh(params({line({{-20.0f, 0.0f}, {20.0f, 0.0f}})}, {line({{0.0f, 0.0f}, {100.0f, 0.0f}})}), 0.1f).glyphs.size() == 1u);
}

TEST_CASE("スイープ: なめらかな曲がりは法線をつなぐ・鋭い角は広げすぎない・空の入力") {
    // ゆるい折れ (20 度) は 1 つの輪 (なめらか)
    const float a = 20.0f * static_cast<float>(kPi) / 180.0f;
    const PathContour bend = line({{0.0f, 0.0f}, {100.0f, 0.0f}, {100.0f + 100.0f * std::cos(a), 100.0f * std::sin(a)}});
    const TriangleList t = tris(build_sweep_mesh(params({rect(-10.0f, -10.0f, 10.0f, 10.0f)}, {bend}), 0.1f));
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    bool bisector = false;
    for (const MeshVertex& v : t) {
        if (std::abs(v.pos.x - (100.0f - 10.0f * std::tan(a * 0.5f))) < 1e-2f && std::abs(v.normal.z) < 1e-3f && v.face.group == text3d::FaceGroup::Front) {
            // 角の頂点の法線は二等分の向き
            CHECK(std::abs(text3d::dot(v.normal, Vec3{std::sin(a * 0.5f), -std::cos(a * 0.5f), 0.0f})) == doctest::Approx(1.0f).epsilon(1e-3));
            bisector = true;
        }
    }
    CHECK(bisector);
    // 折り返す (170 度) 角も、断面は kMaxSweepMiter 倍まで
    const PathContour sharp = line({{0.0f, 0.0f}, {100.0f, 0.0f}, {0.0f, 10.0f}});
    const text3d::TextMesh sm = build_sweep_mesh(params({rect(-10.0f, -10.0f, 10.0f, 10.0f)}, {sharp}), 0.1f);
    REQUIRE_FALSE(sm.empty());
    CHECK(sm.bounds.max.x <= 100.0f + 10.0f * kMaxSweepMiter + 1e-3f);
    // 入力が足りない
    CHECK(build_sweep_mesh(params({}, {bend}), 0.1f).empty());
    CHECK(build_sweep_mesh(params({rect(-10.0f, -10.0f, 10.0f, 10.0f)}, {}), 0.1f).empty());
    CHECK(build_sweep_mesh(params({rect(-10.0f, -10.0f, 10.0f, 10.0f)}, {line({{5.0f, 5.0f}})}), 0.1f).empty());
}

TEST_CASE("スイープ: 初めの断面とレールから形が作れる") {
    const ProfilePath section = default_sweep_section();
    const ProfilePath rail = default_sweep_rail();
    REQUIRE(section.size() == 1);
    REQUIRE(rail.size() == 1);
    CHECK(section[0].closed);
    CHECK_FALSE(rail[0].closed);
    const text3d::TextMesh m = build_sweep_mesh(params(section, rail), 0.1f);
    REQUIRE_FALSE(m.empty());
    const TriangleList t = tris(m);
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    // 端の切り口はレールに垂直 (端の向きは横) なので、横の広がりはレールの端まで
    CHECK(m.bounds.min.x == doctest::Approx(-300.0f).epsilon(3e-3));
    CHECK(m.bounds.max.x == doctest::Approx(300.0f).epsilon(3e-3));
    CHECK(m.bounds.min.z == doctest::Approx(-24.0f).epsilon(1e-3));
    CHECK(m.bounds.max.z == doctest::Approx(24.0f).epsilon(1e-3));
}

TEST_CASE("スイープ: 形の鍵・作り置き・粗い形") {
    Scene scene;
    add_sweep(scene);
    Object& o = scene.objects.back();
    CHECK(o.type == ObjectType::Sweep);
    CHECK(o.name == "スイープ");
    CHECK(o.materials.front.empty());  // 質感は割り当てなしで足す (M2-12)
    CHECK(has_shape(o));
    CHECK(has_draft_shape(o));
    const std::string k0 = final_shape_key(o);
    CHECK_FALSE(k0.empty());
    o.sweep.rail[0].points[1].smooth = !o.sweep.rail[0].points[1].smooth;  // なめらかの印は形に関係ない
    CHECK(final_shape_key(o) == k0);
    o.sweep.rail[0].closed = true;
    CHECK(final_shape_key(o) != k0);
    o.sweep.rail[0].closed = false;
    const std::pair<float SweepProps::*, float> changes[] = {
        {&SweepProps::start, 10.0f}, {&SweepProps::end, 90.0f}, {&SweepProps::twist, 10.0f}, {&SweepProps::scale, 110.0f}};
    for (const auto& [m, value] : changes) {
        const float keep = o.sweep.*m;
        o.sweep.*m = value;
        CHECK(final_shape_key(o) != k0);
        o.sweep.*m = keep;
    }
    // 断面とレールを入れ替えると別の形
    std::swap(o.sweep.section, o.sweep.rail);
    CHECK(final_shape_key(o) != k0);
    std::swap(o.sweep.section, o.sweep.rail);
    CHECK(final_shape_key(o) == k0);

    SharedShapeCache shared;
    ShapeBuilder b(&shared);
    struct NoFonts final : GlyphSourceFactory {
        std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
    } fonts;
    const auto s1 = b.get(o, ShapeQuality::Final, fonts);
    REQUIRE(s1);
    CHECK(s1->ok);
    CHECK(b.get(o, ShapeQuality::Final, fonts) == s1);
    CHECK(shared.find(s1->key) == s1);
    const auto d = b.get(o, ShapeQuality::Draft, fonts);
    REQUIRE(d);
    CHECK(d->mesh->triangle_count < s1->mesh->triangle_count);  // 粗い形は曲線 1px

    // 範囲が空は空でも正しい形 (知らせない)。レールが無いときは知らせる
    o.sweep.end = 0.0f;
    const auto z = b.get(o, ShapeQuality::Final, fonts);
    CHECK(z->ok);
    CHECK(z->mesh->empty());
    o.sweep.end = 100.0f;
    o.sweep.rail.clear();
    const auto e = b.get(o, ShapeQuality::Final, fonts);
    CHECK_FALSE(e->ok);
    CHECK_FALSE(e->error.empty());
}

TEST_CASE("スイープ: シーンデータに書いて読み戻せる・キー・質感の枠・複製") {
    Scene scene;
    const std::string id = test::golden(scene, add_sweep(scene));
    Object& o = scene.objects.back();
    o.sweep.start = 10.0f;
    o.sweep.end = 80.0f;
    o.sweep.twist = 45.0f;
    o.sweep.scale = 60.0f;
    o.sweep.section.push_back(line({{-30.0f, 0.0f}, {30.0f, 0.0f}}));
    o.sweep.rail[0].closed = true;
    set_slot_material(scene, o, kSlotSide, text3d::MaterialPreset::Chrome, {1.0f, 1.0f, 1.0f});
    CHECK(material_slot_label(o, kSlotSide) == std::string("切り口"));
    CHECK(material_slot_label(o, kSlotBack) == std::string("裏"));
    REQUIRE(find_material(scene, o.materials.side));
    CHECK(find_material(scene, o.materials.side)->name == "スイープ 切り口");
    const std::string text = write_scene(scene);
    CHECK(text.find("\"sweep\"") != std::string::npos);
    Scene back;
    REQUIRE(parse_scene(text, back).ok);
    const Object& r = back.objects.at(0);
    CHECK(r.type == ObjectType::Sweep);
    CHECK(r.sweep.start == 10.0f);
    CHECK(r.sweep.end == 80.0f);
    CHECK(r.sweep.twist == 45.0f);
    CHECK(r.sweep.scale == 60.0f);
    REQUIRE(r.sweep.section.size() == 2);
    CHECK(r.sweep.section[0].closed);
    CHECK_FALSE(r.sweep.section[1].closed);
    REQUIRE(r.sweep.rail.size() == 1);
    CHECK(r.sweep.rail[0].closed);
    CHECK(r.materials.side == o.materials.side);
    CHECK(final_shape_key(r) == final_shape_key(o));

    // 範囲・ねじり・大きさにキーを打てる (形を作り直す)
    const std::vector<std::string> props = list_properties(back);
    for (const char* name : {".sweep.start", ".sweep.end", ".sweep.twist", ".sweep.scale"}) {
        const PropertyInfo info = property_info(back, id + name);
        CHECK(info.dims == 1);
        CHECK(info.affects_shape);
        CHECK(std::find(props.begin(), props.end(), id + name) != props.end());
    }

    // 裏は空なら表と同じ
    const text3d::MeshMaterials mm = object_materials(back, back.objects.at(0), nullptr);
    CHECK(mm.text.back.base_color.x == mm.text.front.base_color.x);
    CHECK(mm.text.side.base_color.y != doctest::Approx(mm.text.front.base_color.y));

    // 複製で断面とレールも写る
    const std::string dup = duplicate_object(back, id);
    REQUIRE_FALSE(dup.empty());
    const Object* d = find_object(back, dup);
    REQUIRE(d);
    CHECK(d->sweep.section.size() == 2);
    CHECK(d->sweep.rail.size() == 1);
    CHECK(d->sweep.twist == 45.0f);
}

TEST_CASE("スイープ: 断面「円」は半径の円のパスと同じ形・描いた断面は使わない (M2-7)") {
    const ProfilePath rail = {line({{0.0f, 0.0f}, {120.0f, 40.0f}, {240.0f, 0.0f}})};
    SweepParams circle = params({rect(-5.0f, -5.0f, 5.0f, 5.0f)}, rail);  // 描いた断面 (四角) は使わない
    circle.section_kind = SweepSectionKind::Circle;
    circle.radius = 30.0f;
    const text3d::TextMesh a = build_sweep_mesh(circle, 0.1f);
    const text3d::TextMesh b = build_sweep_mesh(params(sweep_circle_section(30.0f), rail), 0.1f);
    REQUIRE_FALSE(a.empty());
    CHECK(a.triangle_count == b.triangle_count);
    CHECK(a.bounds.max.z == doctest::Approx(30.0f).epsilon(1e-3));
    CHECK(a.bounds.min.z == doctest::Approx(-30.0f).epsilon(1e-3));
    // 初めの断面は半径 24 の円
    const ProfilePath def = default_sweep_section();
    const ProfilePath c24 = sweep_circle_section(24.0f);
    REQUIRE(def.size() == c24.size());
    CHECK(def[0].points.size() == c24[0].points.size());
    CHECK(def[0].points[1].p.x == c24[0].points[1].p.x);
}

TEST_CASE("スイープ: 端を丸めるとカプセル (半球の頭・閉じた立体・切り口なし・外向きの法線) (M2-7)") {
    SweepParams p = params({}, {line({{0.0f, 0.0f}, {200.0f, 0.0f}})});
    p.section_kind = SweepSectionKind::Circle;
    p.radius = 20.0f;
    p.round_ends = true;
    const text3d::TextMesh m = build_sweep_mesh(p, 0.1f);
    const TriangleList t = tris(m);
    REQUIRE_FALSE(t.empty());
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::is_closed_manifold(t));
    CHECK(count_group(t, text3d::FaceGroup::Side) == 0u);  // 平らな切り口は無い
    CHECK(m.bounds.min.x == doctest::Approx(-20.0f).epsilon(1e-3));
    CHECK(m.bounds.max.x == doctest::Approx(220.0f).epsilon(1e-3));
    // 体積: 円柱 + 球 (折れ線にした分だけ少し小さい)
    const double r = 20.0, expect = kPi * r * r * 200.0 + 4.0 / 3.0 * kPi * r * r * r;
    CHECK(volume(t) == doctest::Approx(expect).epsilon(0.01));
    for (const MeshVertex& v : t) {
        CHECK(text3d::length(v.normal) == doctest::Approx(1.0f).epsilon(1e-3));
        // 軸 (x 軸の 0〜200) の一番近い点から外を向く。頭は球の面の上 (半径 20)
        const Vec3 axis{std::clamp(v.pos.x, 0.0f, 200.0f), 0.0f, 0.0f};
        const Vec3 out = v.pos - axis;
        CHECK(text3d::length(out) == doctest::Approx(20.0f).epsilon(0.01));
        CHECK(text3d::dot(text3d::normalize(out), v.normal) > 0.99f);
    }
    // 範囲で切った所も丸める。ねじり・終わりの大きさがあっても閉じた立体
    p.start = 20.0f;
    p.end = 70.0f;
    p.twist = 90.0f;
    p.scale = 50.0f;
    const TriangleList t2 = tris(build_sweep_mesh(p, 0.1f));
    CHECK(text3d::test::is_closed_manifold(t2));
    CHECK(count_group(t2, text3d::FaceGroup::Side) == 0u);
}

TEST_CASE("スイープ: 端を丸めるのは穴の無い閉じた断面だけ (穴・閉じた輪のレール・帯はそのまま) (M2-7)") {
    const ProfilePath rail = {line({{0.0f, 0.0f}, {200.0f, 0.0f}})};
    // 描いた閉じた断面 (四角): 四角を縮めた頭 (閉じた立体)
    SweepParams sq = params({rect(-10.0f, -10.0f, 10.0f, 10.0f)}, rail);
    sq.round_ends = true;
    const TriangleList ts = tris(build_sweep_mesh(sq, 0.1f));
    CHECK(text3d::test::is_closed_manifold(ts));
    CHECK(count_group(ts, text3d::FaceGroup::Side) == 0u);
    // 穴のある断面: 平らな切り口のまま
    SweepParams ring = params({rect(-20.0f, -20.0f, 20.0f, 20.0f), rect(-10.0f, -10.0f, 10.0f, 10.0f)}, rail);
    const text3d::TextMesh flat = build_sweep_mesh(ring, 0.1f);
    ring.round_ends = true;
    const text3d::TextMesh same = build_sweep_mesh(ring, 0.1f);
    CHECK(same.triangle_count == flat.triangle_count);
    CHECK(count_group(tris(same), text3d::FaceGroup::Side) > 0u);
    // 閉じた輪のレールを一周: 端が無いので変わらない
    SweepParams loop = params(sweep_circle_section(10.0f), {rect(-100.0f, -100.0f, 100.0f, 100.0f)});
    const std::size_t n0 = build_sweep_mesh(loop, 0.1f).triangle_count;
    loop.round_ends = true;
    CHECK(build_sweep_mesh(loop, 0.1f).triangle_count == n0);
    // 開いた断面 (帯): 変わらない
    SweepParams band = params({line({{-30.0f, 0.0f}, {30.0f, 0.0f}})}, rail);
    const std::size_t b0 = build_sweep_mesh(band, 0.1f).triangle_count;
    band.round_ends = true;
    CHECK(build_sweep_mesh(band, 0.1f).triangle_count == b0);
}

TEST_CASE("スイープ: 断面「円」・半径・端を丸めるの鍵・シーンデータ・キー (M2-7)") {
    Scene scene;
    const std::string id = test::golden(scene, add_sweep(scene));
    Object& o = scene.objects.back();
    CHECK(o.sweep.section_kind == SweepSectionKind::Path);
    CHECK_FALSE(o.sweep.round_ends);
    const std::string k0 = final_shape_key(o);
    // 使わないときは書かない (前のデータと同じ)
    std::string text = write_scene(scene);
    CHECK(text.find("section_kind") == std::string::npos);
    CHECK(text.find("round_ends") == std::string::npos);
    o.sweep.radius = 50.0f;  // 描いた断面のときは半径は形に関係ない
    CHECK(final_shape_key(o) == k0);
    o.sweep.section_kind = SweepSectionKind::Circle;
    const std::string k1 = final_shape_key(o);
    CHECK(k1 != k0);
    o.sweep.section[0].points[0].p.x += 5.0f;  // 円のときは描いた断面は形に関係ない
    CHECK(final_shape_key(o) == k1);
    o.sweep.radius = 40.0f;
    CHECK(final_shape_key(o) != k1);
    const std::string k2 = final_shape_key(o);
    o.sweep.round_ends = true;
    CHECK(final_shape_key(o) != k2);

    text = write_scene(scene);
    Scene back;
    REQUIRE(parse_scene(text, back).ok);
    const Object& r = back.objects.at(0);
    CHECK(r.sweep.section_kind == SweepSectionKind::Circle);
    CHECK(r.sweep.radius == 40.0f);
    CHECK(r.sweep.round_ends);
    CHECK(final_shape_key(r) == final_shape_key(o));

    // 半径にキーを打てる (形を作り直す)
    const PropertyInfo info = property_info(back, id + ".sweep.radius");
    CHECK(info.dims == 1);
    CHECK(info.affects_shape);
    const std::vector<std::string> props = list_properties(back);
    CHECK(std::find(props.begin(), props.end(), id + ".sweep.radius") != props.end());
}
