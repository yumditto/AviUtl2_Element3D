// M2-50 散布でほかのオブジェクトの表面に置く のテスト
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "../test_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/light.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/preset_library.hpp"
#include "scene3d/scatter_surface.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/shape_worker.hpp"

using namespace scene3d;
using text3d::Mat4;
using text3d::Vec3;

namespace {

constexpr float kPi = 3.14159265358979f;

Object& object_of(Scene& scene, const std::string& id) {
    for (Object& o : scene.objects) {
        if (o.id == id) return o;
    }
    throw std::runtime_error("no object");
}

std::string add(Scene& scene, BasicShapeKind kind, Vec3 size, Vec3 at = {}, const std::string& parent = {}) {
    const std::string id = add_shape(scene, kind);
    Object& o = object_of(scene, id);
    o.shape.size = size;
    o.transform.position = at;
    o.parent = parent;
    return id;
}

// id の写しを on の表面に置く。ランダムな回転・大きさは無し
ScatterSettings& scatter_on(Scene& scene, const std::string& id, const std::string& on, float count = 200.0f) {
    Object& o = object_of(scene, id);
    REQUIRE_FALSE(add_scatter_step(o).empty());
    ScatterSettings& s = o.deforms.back().scatter;
    s.area = ScatterArea::Surface;
    s.surface = on;
    s.count = count;
    s.rotation_random = {};
    s.scale_min = s.scale_max = 100.0f;
    return s;
}

class NoGlyphs : public GlyphSourceFactory {
public:
    std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
};

// 1 フレーム分の形。builder を渡すと、前のフレームの形を使い回す
struct Built {
    std::shared_ptr<ShapeBuilder> builder;
    NoGlyphs glyphs;
    const Scene& scene;
    SceneIds ids;
    SceneShapes shapes;
    explicit Built(const Scene& s, std::shared_ptr<ShapeBuilder> b = std::make_shared<ShapeBuilder>())
        : builder(std::move(b)), scene(s), ids(s), shapes(*builder, s, ShapeQuality::Final, glyphs, &ids) {}
    std::shared_ptr<const CopyList> copies(const std::string& id) {
        const Object& o = *find_object(scene, id);
        const auto shape = shapes.get(o);
        return draw_copies(scene, o, *shape->mesh, [this](const Object& x) { return shapes.get(x); }, &ids);
    }
    // 写しごとの行列 (形の座標 → ワールド)
    std::vector<Mat4> worlds(const std::string& id) {
        const auto list = copies(id);
        REQUIRE(list);
        std::vector<Mat4> out;
        for (const CopyMatrix& c : list->items) out.push_back(world_matrix(scene, *find_object(scene, id)) * text3d::to_mat4(c));
        return out;
    }
};

Vec3 move(const Mat4& m, Vec3 p) {
    const text3d::Vec4 q = m * text3d::Vec4{p.x, p.y, p.z, 1.0f};
    return {q.x, q.y, q.z};
}
Vec3 turn(const Mat4& m, Vec3 v) { return move(m, v) - move(m, {}); }
Vec3 unit_turn(const Mat4& m, Vec3 v) { return text3d::normalize(turn(m, v)); }
bool near_to(Vec3 a, Vec3 b, float eps = 0.01f) { return text3d::length(a - b) <= eps; }
const Vec3 kUp{0.0f, -1.0f, 0.0f};

}  // namespace

TEST_CASE("表面に散布: 箱の上に、底を付けて立つ。数を増やしても前の写しは動かない") {
    Scene s;
    const std::string floor = add(s, BasicShapeKind::Box, {600.0f, 40.0f, 400.0f}, {30.0f, 100.0f, -20.0f});
    const std::string cone = add(s, BasicShapeKind::Cone, {20.0f, 60.0f, 20.0f}, {900.0f, -500.0f, 77.0f});  // 位置は使わない
    ScatterSettings& f = scatter_on(s, cone, floor);
    const std::vector<Mat4> list = Built(s).worlds(cone);
    REQUIRE(list.size() == 200);
    float lo_x = 1e9f, hi_x = -1e9f;
    for (const Mat4& m : list) {
        const Vec3 foot = move(m, {0.0f, 30.0f, 0.0f});  // 円錐の底の真ん中
        CHECK(std::abs(foot.y - 80.0f) < 0.01f);         // 箱の上の面
        CHECK(std::abs(foot.x - 30.0f) <= 300.01f);
        CHECK(std::abs(foot.z + 20.0f) <= 200.01f);
        CHECK(near_to(unit_turn(m, kUp), kUp, 1e-4f));
        CHECK(std::abs(text3d::length(turn(m, {1.0f, 0.0f, 0.0f})) - 1.0f) < 1e-4f);
        lo_x = std::min(lo_x, foot.x);
        hi_x = std::max(hi_x, foot.x);
    }
    CHECK(lo_x < -240.0f);
    CHECK(hi_x > 300.0f);
    f.count = 500.0f;
    const std::vector<Mat4> more = Built(s).worlds(cone);
    REQUIRE(more.size() == 500);
    for (std::size_t i = 0; i < list.size(); ++i) CHECK(near_to(move(list[i], {}), move(more[i], {}), 1e-3f));
    // 面から離す
    f.lift = 12.0f;
    for (const Mat4& m : Built(s).worlds(cone)) CHECK(std::abs(move(m, {0.0f, 30.0f, 0.0f}).y - 68.0f) < 0.01f);
}

TEST_CASE("表面に散布: 球の全部の面に、面に垂直に、かたよらずに立つ") {
    Scene s;
    const Vec3 center{50.0f, -30.0f, 200.0f};
    const std::string ball = add(s, BasicShapeKind::Sphere, {400.0f, 400.0f, 400.0f}, center);
    object_of(s, ball).shape.segments = 64;
    object_of(s, ball).shape.rings = 48;
    const std::string cone = add(s, BasicShapeKind::Cone, {10.0f, 30.0f, 10.0f});
    ScatterSettings& f = scatter_on(s, cone, ball, 4000.0f);
    f.facing = SurfaceFacing::All;
    const auto check = [&](float radius) {
        const std::vector<Mat4> list = Built(s).worlds(cone);
        REQUIRE(list.size() == 4000);
        int octant[8] = {};
        for (const Mat4& m : list) {
            const Vec3 out = move(m, {0.0f, 15.0f, 0.0f}) - center;
            CHECK(std::abs(text3d::length(out) - radius) < radius * 0.006f);
            CHECK(dot(unit_turn(m, kUp), text3d::normalize(out)) > 0.998f);
            ++octant[(out.x > 0.0f ? 1 : 0) + (out.y > 0.0f ? 2 : 0) + (out.z > 0.0f ? 4 : 0)];
        }
        for (const int n : octant) CHECK(std::abs(n - 500) < 90);
    };
    check(200.0f);
    // 上を向いた面だけ: 傾きの上限の中だけに立つ
    f.facing = SurfaceFacing::Up;
    f.slope = 50.0f;
    const std::vector<Mat4> top = Built(s).worlds(cone);
    REQUIRE(top.size() == 4000);
    float widest = 1.0f;
    for (const Mat4& m : top) widest = std::min(widest, dot(unit_turn(m, kUp), kUp));
    CHECK(widest >= std::cos(50.0f * kPi / 180.0f) - 1e-3f);
    CHECK(widest < std::cos(49.0f * kPi / 180.0f));
    // 置くオブジェクトを拡大しても、写しの大きさは変わらない
    f.facing = SurfaceFacing::All;
    object_of(s, ball).transform.scale = {2.0f, 2.0f, 2.0f};
    check(400.0f);
    CHECK(std::abs(text3d::length(turn(Built(s).worlds(cone)[0], {0.0f, 1.0f, 0.0f})) - 1.0f) < 1e-3f);
}

TEST_CASE("表面に散布: 面に沿わせる強さと、傾きの上限 (ワールドの上で測る)") {
    Scene s;
    const std::string plate = add(s, BasicShapeKind::Box, {500.0f, 10.0f, 500.0f});
    object_of(s, plate).transform.rotation = {0.0f, 0.0f, 40.0f};
    const std::string cone = add(s, BasicShapeKind::Cone, {10.0f, 30.0f, 10.0f});
    ScatterSettings& f = scatter_on(s, cone, plate);
    const Vec3 normal = unit_turn(world_matrix(s, object_of(s, plate)), kUp);
    const auto ups = [&] {
        std::vector<Vec3> out;
        for (const Mat4& m : Built(s).worlds(cone)) out.push_back(unit_turn(m, kUp));
        return out;
    };
    f.slope = 45.0f;
    const std::vector<Vec3> along = ups();
    REQUIRE(along.size() == 200);
    for (const Vec3& u : along) CHECK(near_to(u, normal, 1e-3f));
    f.align = 0.0f;
    for (const Vec3& u : ups()) CHECK(near_to(u, kUp, 1e-3f));
    f.align = 50.0f;
    for (const Vec3& u : ups()) {
        CHECK(dot(u, kUp) > dot(normal, kUp));
        CHECK(dot(u, normal) > dot(normal, kUp));
    }
    f.slope = 35.0f;  // 40 度の面には置かない (ほかの面はもっと傾いている)
    CHECK(ups().empty());
}

TEST_CASE("表面に散布: 正面の面に背面を貼る。置くオブジェクトを回しても、文字の前面のように付いていく") {
    Scene s;
    const std::string sign = add(s, BasicShapeKind::Box, {400.0f, 200.0f, 60.0f}, {10.0f, 20.0f, 30.0f});
    const std::string tile = add(s, BasicShapeKind::Box, {30.0f, 16.0f, 8.0f});
    object_of(s, tile).transform.pivot = {5.0f, 3.0f, -1.0f};
    ScatterSettings& f = scatter_on(s, tile, sign, 100.0f);
    f.facing = SurfaceFacing::Front;
    f.slope = 10.0f;
    f.contact = SurfaceContact::Back;
    const std::vector<Mat4> still = Built(s).worlds(tile);
    REQUIRE(still.size() == 100);
    for (const Mat4& m : still) {
        CHECK(near_to(unit_turn(m, {0.0f, 0.0f, -1.0f}), {0.0f, 0.0f, -1.0f}, 1e-4f));  // 正面は手前のまま
        CHECK(near_to(unit_turn(m, kUp), kUp, 1e-4f));                                  // 上も上のまま
        CHECK(std::abs(move(m, {0.0f, 0.0f, 4.0f}).z - 0.0f) < 0.01f);                  // 背面が、箱の前面 (z = 30 - 30) に付く
        CHECK(std::abs(move(m, {5.0f, 3.0f, 0.0f}).x - 10.0f) <= 200.01f);              // ピボットが面の中
    }
    const Mat4 before = world_matrix(s, object_of(s, sign));
    object_of(s, sign).transform.rotation = {25.0f, 130.0f, -40.0f};
    object_of(s, sign).transform.position = {-300.0f, 5.0f, 90.0f};
    const Mat4 carry = world_matrix(s, object_of(s, sign)) * *inverse_transform(before);
    const std::vector<Mat4> moved = Built(s).worlds(tile);
    REQUIRE(moved.size() == 100);
    for (std::size_t i = 0; i < moved.size(); ++i) {
        for (const Vec3 p : {Vec3{}, Vec3{15.0f, 0.0f, 0.0f}, Vec3{0.0f, 8.0f, -4.0f}}) CHECK(near_to(move(moved[i], p), move(carry, move(still[i], p)), 0.02f));
    }
}

TEST_CASE("表面に散布: 散らす物の回転・拡大率・ピボット・変形にかかわらず、一番下が面に付く") {
    Scene s;
    const std::string floor = add(s, BasicShapeKind::Plane, {500.0f, 500.0f, 0.0f});
    object_of(s, floor).transform.rotation = {90.0f, 0.0f, 0.0f};  // 寝かせた平面 (表裏どちらが上でも置ける)
    const std::string box = add(s, BasicShapeKind::Box, {30.0f, 50.0f, 20.0f});
    Object& o = object_of(s, box);
    o.transform.pivot = {4.0f, -9.0f, 2.0f};
    o.transform.rotation = {30.0f, 10.0f, 25.0f};
    o.transform.scale = {1.5f, 0.8f, 2.0f};
    Deformer bend = make_deformer(DeformType::Bend);
    bend.id = "d9";
    bend.axis = DeformAxis::Y;
    o.deforms.push_back(bend);
    ScatterSettings& f = scatter_on(s, box, floor, 20.0f);
    f.rotation = {15.0f, 0.0f, 40.0f};
    f.rotation_random = {0.0f, 180.0f, 0.0f};
    f.scale_min = 50.0f;
    f.scale_max = 200.0f;
    const auto lowest = [&] {  // 写しごとの、面からの一番下の頂点
        Built b(s);
        const auto shape = b.shapes.get(object_of(s, box));
        const DrawDeform d = draw_deform(s, object_of(s, box), *shape->mesh, &b.ids);
        std::vector<float> out;
        for (const Mat4& m : b.worlds(box)) {
            float y = -1e9f;
            for (const text3d::ExtrudedGlyph& g : shape->mesh->glyphs) {
                for (const auto* list : {&g.walls, &g.caps}) {
                    for (const text3d::MeshVertex& v : *list) y = std::max(y, move(m, d.point(v.pos)).y);
                }
            }
            out.push_back(y);
        }
        REQUIRE(out.size() == 20);
        return out;
    };
    for (const float y : lowest()) CHECK(std::abs(y) < 0.02f);
    f.contact = SurfaceContact::Pivot;  // ピボットが面の上
    for (const Mat4& m : Built(s).worlds(box)) CHECK(std::abs(move(m, {4.0f, -9.0f, 2.0f}).y) < 0.02f);
    CHECK(lowest()[0] > 1.0f);
    // 自分の拡大率は、写しにも掛かる (散布の拡大率 100% で、元と同じ大きさ)
    f.scale_min = f.scale_max = 100.0f;
    f.rotation = {};
    CHECK(std::abs(text3d::length(turn(Built(s).worlds(box)[0], {1.0f, 0.0f, 0.0f})) - 1.5f) < 1e-3f);
}

TEST_CASE("表面に散布: 一緒に動く物の上では、動いても並びを作り直さない。曲げても同じ所に付いていく") {
    Scene s;
    const std::string group = add_group(s);
    const std::string floor = add(s, BasicShapeKind::Box, {600.0f, 40.0f, 400.0f}, {30.0f, 100.0f, -20.0f}, group);
    const std::string cone = add(s, BasicShapeKind::Cone, {20.0f, 60.0f, 20.0f}, {}, group);
    const std::string on_floor = add(s, BasicShapeKind::Cone, {20.0f, 60.0f, 20.0f}, {5.0f, 0.0f, 0.0f}, floor);  // 床の子
    scatter_on(s, cone, floor);
    scatter_on(s, on_floor, floor);
    const auto builder = std::make_shared<ShapeBuilder>();
    const auto first = Built(s, builder).copies(cone), child = Built(s, builder).copies(on_floor);
    REQUIRE(first->items.size() == 200);
    for (const float yaw : {17.0f, 33.3f, 121.0f}) {
        object_of(s, group).transform.rotation.y = yaw;
        object_of(s, group).transform.position.x = yaw * 3.0f;
        CHECK(Built(s, builder).copies(cone)->serial == first->serial);
        CHECK(Built(s, builder).copies(on_floor)->serial == child->serial);
    }
    // 床だけを動かす: 選ぶ所は同じ (床の座標で同じ点)
    const auto on_ground = [&] {
        std::vector<Vec3> out;
        const Mat4 from = *inverse_transform(world_matrix(s, object_of(s, floor)));
        for (const Mat4& m : Built(s, builder).worlds(cone)) out.push_back(move(from, move(m, {0.0f, 30.0f, 0.0f})));
        return out;
    };
    const std::vector<Vec3> still = on_ground();
    object_of(s, floor).transform.position = {-44.0f, 12.0f, 9.0f};
    object_of(s, floor).transform.rotation = {5.0f, 60.0f, -12.0f};
    const std::vector<Vec3> moved = on_ground();
    REQUIRE(moved.size() == still.size());
    for (std::size_t i = 0; i < still.size(); ++i) CHECK(near_to(moved[i], still[i], 0.02f));
    // 曲げる: 曲げる前の点が、曲げた面の上へ移る
    Deformer bend = make_deformer(DeformType::Bend);
    bend.id = "d1";
    bend.axis = DeformAxis::X;
    bend.direction = 90.0f;
    bend.amount = 0.0f;
    object_of(s, floor).deforms.push_back(bend);
    object_of(s, cone).deforms[0].scatter.facing = SurfaceFacing::All;  // 曲げて傾いた面が外れないように
    const std::vector<Vec3> flat = on_ground();
    object_of(s, floor).deforms[0].amount = 50.0f;
    const std::vector<Vec3> bent = on_ground();
    REQUIRE(bent.size() == flat.size());
    Built b(s, builder);
    const DrawDeform d = draw_deform(s, object_of(s, floor), *b.shapes.get(object_of(s, floor))->mesh, &b.ids);
    REQUIRE_FALSE(d.empty());
    float most = 0.0f;
    for (std::size_t i = 0; i < flat.size(); ++i) {
        CHECK(near_to(bent[i], d.point(flat[i]), 1.5f));  // 描く三角形の上の点なので、曲げた曲面とは三角形の粗さの分だけ違う
        most = std::max(most, text3d::length(bent[i] - flat[i]));
    }
    CHECK(most > 20.0f);
}

TEST_CASE("表面に散布: 密度は向きの合う面の広さに比例し、間隔を守る") {
    Scene s;
    const std::string floor = add(s, BasicShapeKind::Box, {1000.0f, 500.0f, 800.0f});
    const std::string dot_id = add(s, BasicShapeKind::Box, {4.0f, 4.0f, 4.0f});
    ScatterSettings& f = scatter_on(s, dot_id, floor);
    f.by_density = true;
    f.density = 5.0f;
    const auto count = [&] { return static_cast<double>(Built(s).copies(dot_id)->items.size()); };
    const double top = count();
    CHECK(std::abs(top - 400.0) < 60.0);  // 10 × 8 マス × 5
    f.facing = SurfaceFacing::All;
    CHECK(std::abs(count() - 1700.0) < 2.0);  // 全部の面: (80 + 50 + 40) × 2 マス × 5
    object_of(s, floor).transform.scale = {2.0f, 2.0f, 2.0f};
    CHECK(std::abs(count() - 6800.0) < 2.0);
    f.density = 1000.0f;
    CHECK(count() == static_cast<double>(kMaxCopies));
    object_of(s, floor).transform.scale = {1.0f, 1.0f, 1.0f};
    f.facing = SurfaceFacing::Up;
    f.by_density = false;
    f.count = 5000.0f;
    f.spacing = 60.0f;
    const std::vector<Mat4> spaced = Built(s).worlds(dot_id);
    CHECK(spaced.size() > 120);
    CHECK(spaced.size() < 330);
    for (std::size_t i = 0; i < spaced.size(); ++i) {
        for (std::size_t j = 0; j < i; ++j) CHECK(text3d::length(move(spaced[i], {}) - move(spaced[j], {})) > 59.9f);
    }
    f.spacing = 0.0f;
    f.density = std::nanf("");
    f.slope = std::nanf("");
    f.align = std::nanf("");
    f.lift = std::nanf("");
    for (const Mat4& m : Built(s).worlds(dot_id)) CHECK(std::isfinite(move(m, {}).x + move(m, {}).y));
}

TEST_CASE("表面に散布: グループの中の形全部・くり抜いた形・隠した形の上") {
    Scene s;
    const std::string group = add_group(s);
    const std::string left = add(s, BasicShapeKind::Box, {100.0f, 20.0f, 100.0f}, {-300.0f, 0.0f, 0.0f}, group);
    const std::string right = add(s, BasicShapeKind::Box, {100.0f, 20.0f, 100.0f}, {300.0f, 0.0f, 0.0f}, group);
    const std::string cone = add(s, BasicShapeKind::Cone, {10.0f, 30.0f, 10.0f}, {}, group);  // 自分もグループの中
    scatter_on(s, cone, group, 300.0f);
    const auto sides = [&] {
        int l = 0, r = 0, other = 0;
        for (const Mat4& m : Built(s).worlds(cone)) {
            const float x = move(m, {}).x;
            (std::abs(x + 300.0f) <= 50.1f ? l : std::abs(x - 300.0f) <= 50.1f ? r : other)++;
        }
        CHECK(other == 0);
        return std::pair{l, r};
    };
    auto [l, r] = sides();
    CHECK(l > 110);
    CHECK(r > 110);
    object_of(s, left).visible = false;  // 隠した中の形には置かない
    CHECK(sides() == std::pair{0, 300});
    object_of(s, group).visible = false;  // 指した物そのものは、隠していても使う
    CHECK(sides() == std::pair{0, 300});

    // くり抜いた形: 穴には置かない。穴の道具は面にならない
    Scene t;
    const std::string plate = add(t, BasicShapeKind::Box, {400.0f, 40.0f, 400.0f});
    const std::string hole = add(t, BasicShapeKind::Box, {200.0f, 200.0f, 200.0f}, {}, plate);
    REQUIRE_FALSE(add_boolean_step(t, plate, hole, BooleanOp::Subtract).empty());
    const std::string pin = add(t, BasicShapeKind::Cone, {6.0f, 20.0f, 6.0f});
    scatter_on(t, pin, plate, 400.0f);
    const auto outside = [&](const std::vector<Mat4>& list) {
        REQUIRE(list.size() == 400);
        for (const Mat4& m : list) {
            const Vec3 foot = move(m, {0.0f, 10.0f, 0.0f});
            CHECK(std::abs(foot.y + 20.0f) < 0.02f);
            CHECK(std::max(std::abs(foot.x), std::abs(foot.z)) >= 99.9f);
        }
    };
    outside(Built(t).worlds(pin));
    object_of(t, plate).visible = false;
    outside(Built(t).worlds(pin));
    // エディタの裏のスレッドも、隠したくり抜きを組み合わせる
    NoGlyphs glyphs;
    ShapeWorker worker(glyphs, nullptr, {});
    worker.request(t, false);
    worker.wait_idle();
    CHECK(worker.boolean(plate));
    const Object& p = object_of(t, pin);
    const auto list = draw_copies(t, p, *worker.shape(pin)->mesh, [&](const Object& o) { return worker.shape(o.id); });
    REQUIRE(list);
    std::vector<Mat4> worlds;
    for (const CopyMatrix& c : list->items) worlds.push_back(world_matrix(t, p) * text3d::to_mat4(c));
    outside(worlds);
}

TEST_CASE("表面に散布: 組み合わせたグループを散らすと、中の形がそろったまま、組み合わせた形の底が付く") {
    Scene s;
    const std::string floor = add(s, BasicShapeKind::Box, {600.0f, 40.0f, 600.0f});
    const std::string group = add_boolean_group(s);
    const std::string a = add(s, BasicShapeKind::Box, {30.0f, 30.0f, 30.0f}, {}, group);
    const std::string b = add(s, BasicShapeKind::Box, {10.0f, 60.0f, 10.0f}, {0.0f, 20.0f, 0.0f}, group);  // 下へ出ている足
    object_of(s, b).boolean_op = BooleanOp::Union;
    ScatterSettings& f = scatter_on(s, group, floor, 30.0f);
    f.rotation_random = {0.0f, 180.0f, 0.0f};
    Built built(s);
    const std::vector<Mat4> wa = built.worlds(a), wb = built.worlds(b);
    REQUIRE(wa.size() == 30);
    REQUIRE(wb.size() == 30);
    for (std::size_t i = 0; i < 30; ++i) {
        CHECK(near_to(move(wa[i], {3.0f, 20.0f, 1.0f}), move(wb[i], {3.0f, 0.0f, 1.0f})));
        CHECK(std::abs(move(wb[i], {0.0f, 30.0f, 0.0f}).y + 20.0f) < 0.01f);
    }
}

TEST_CASE("表面に散布: 置けないもの (自分・散布したもの・くり抜きに使う形) と、選ばないときは元の 1 つ") {
    Scene s;
    const std::string floor = add(s, BasicShapeKind::Box, {600.0f, 40.0f, 600.0f});
    const std::string cone = add(s, BasicShapeKind::Cone, {10.0f, 30.0f, 10.0f});
    const std::string tool = add(s, BasicShapeKind::Box, {5.0f, 5.0f, 5.0f}, {}, cone);
    REQUIRE_FALSE(add_boolean_step(s, cone, tool, BooleanOp::Subtract).empty());
    const std::string rock = add(s, BasicShapeKind::Sphere, {20.0f, 20.0f, 20.0f});
    REQUIRE_FALSE(add_scatter_step(object_of(s, rock)).empty());
    const std::string lamp = add_light(s, LightType::Point);
    const std::string group = add_group(s);
    ScatterSettings& f = scatter_on(s, cone, "");
    CHECK(scatter_surface_choices(s, object_of(s, cone)) == std::vector<std::string>{floor, group});
    CHECK_FALSE(Built(s).copies(cone));
    for (const std::string& bad : {cone, tool, rock, lamp, std::string("nothing")}) {
        f.surface = bad;
        CAPTURE(bad);
        CHECK(scatter_surface_object(s, object_of(s, cone), f) == nullptr);
        CHECK_FALSE(Built(s).copies(cone));
    }
    f.surface = group;  // 空のグループ: 置ける面が無い
    REQUIRE(Built(s).copies(cone));
    CHECK(Built(s).copies(cone)->items.empty());
    f.surface = floor;
    CHECK(Built(s).copies(cone)->items.size() == 200);
    object_of(s, rock).deforms[0].enabled = false;  // 散布がオフなら置ける
    CHECK(can_scatter_on(s, object_of(s, cone), object_of(s, rock)));
    // 互いの上には置けない (どちらも元の 1 つ)
    ScatterSettings& back = scatter_on(s, floor, cone);
    CHECK_FALSE(Built(s).copies(cone));
    CHECK_FALSE(Built(s).copies(floor));
    back.area = ScatterArea::Box;
    CHECK(Built(s).copies(floor));
}

TEST_CASE("表面に散布: 後ろの変形は並びに掛かる。クリックで元のオブジェクトを選ぶ") {
    Scene s = make_default_stage(Settings{});
    const std::string wall = add(s, BasicShapeKind::Box, {800.0f, 400.0f, 10.0f});
    const std::string tile = add(s, BasicShapeKind::Box, {30.0f, 30.0f, 10.0f});
    ScatterSettings& f = scatter_on(s, tile, wall, 25.0f);
    f.facing = SurfaceFacing::Front;
    f.contact = SurfaceContact::Back;
    f.spacing = 70.0f;
    object_of(s, wall).visible = false;
    Built b(s);
    const auto look = [&](const Object& o) { return b.shapes.get(o); };
    std::vector<std::shared_ptr<const BuiltShape>> keep;
    const auto mesh_of = [&](const Object& o) -> const text3d::TextMesh* {
        keep.push_back(b.shapes.get(o));
        return keep.back()->mesh.get();
    };
    const float w = 960.0f, h = 540.0f;
    const FrameCamera cam = make_frame_camera(active_camera(s), w, h, h);
    int seen = 0;
    for (const Mat4& m : b.worlds(tile)) {
        const Vec3 at = move(m, {});
        const text3d::Vec4 c = cam.view_proj * text3d::Vec4{at.x, at.y, at.z, 1.0f};
        const float x = (c.x / c.w * 0.5f + 0.5f) * w, y = (0.5f - c.y / c.w * 0.5f) * h;
        if (x < 0.0f || x > w || y < 0.0f || y > h) continue;
        ++seen;
        CHECK(pick_object(s, cam, w, h, x, y, mesh_of, look) == tile);
    }
    CHECK(seen > 10);
    const text3d::Bounds all = drawn_bounds(s, object_of(s, tile), *b.shapes.get(object_of(s, tile))->mesh, look);
    CHECK(all.max.x - all.min.x > 400.0f);
    // 散布より後ろの曲げ: 並びが奥行きのある弧になる
    const auto depth = [&] {
        float lo = 1e9f, hi = -1e9f;
        for (const Mat4& m : Built(s).worlds(tile)) {
            lo = std::min(lo, move(m, {}).z);
            hi = std::max(hi, move(m, {}).z);
        }
        return hi - lo;
    };
    CHECK(depth() < 0.1f);
    Deformer bend = make_deformer(DeformType::Bend);
    bend.id = "d9";
    bend.amount = 120.0f;
    bend.direction = 90.0f;
    object_of(s, tile).deforms.push_back(bend);
    CHECK(depth() > 60.0f);
}

TEST_CASE("表面に散布: 保存・読み込み・キー・複製・削除・プリセット") {
    Scene s;
    const std::string floor = add(s, BasicShapeKind::Box, {600.0f, 40.0f, 600.0f});
    const std::string cone = add(s, BasicShapeKind::Cone, {10.0f, 30.0f, 10.0f});
    const std::string plain = add(s, BasicShapeKind::Cone, {10.0f, 30.0f, 10.0f});
    REQUIRE_FALSE(add_scatter_step(object_of(s, plain)).empty());
    CHECK(write_scene_compact(s).find("facing") == std::string::npos);  // 使っていなければ書かない
    ScatterSettings& f = scatter_on(s, cone, floor);
    f.facing = SurfaceFacing::Front;
    f.slope = 12.0f;
    f.align = 34.0f;
    f.contact = SurfaceContact::Back;
    f.lift = -5.5f;
    Scene back;
    const LoadResult r = parse_scene(write_scene_compact(s), back);
    REQUIRE(r.ok);
    CHECK(r.warnings.empty());
    const ScatterSettings& g = object_of(back, cone).deforms.at(0).scatter;
    CHECK(g.area == ScatterArea::Surface);
    CHECK(g.surface == floor);
    CHECK(g.facing == SurfaceFacing::Front);
    CHECK(g.slope == 12.0f);
    CHECK(g.align == 34.0f);
    CHECK(g.contact == SurfaceContact::Back);
    CHECK(g.lift == -5.5f);
    CHECK(write_scene_compact(back) == write_scene_compact(s));
    // 範囲を戻しても、選んだ値は残る
    f.area = ScatterArea::Box;
    REQUIRE(parse_scene(write_scene_compact(s), back).ok);
    CHECK(object_of(back, cone).deforms.at(0).scatter.surface == floor);
    f.area = ScatterArea::Surface;

    const std::vector<std::string> all = list_properties(s);
    for (const char* n : {"slope", "align", "lift"}) {
        CAPTURE(n);
        const std::string p = cone + ".deform.d1." + n;
        CHECK(std::count(all.begin(), all.end(), p) == 1);
        CHECK(property_info(s, p).dims == 1);
        CHECK_FALSE(property_info(s, p).affects_shape);
    }

    // 1 つだけ複製: 同じ物の上。一緒に写す: 写しの上
    const std::string copy = duplicate_object(s, cone);
    CHECK(object_of(s, copy).deforms.at(0).scatter.surface == floor);
    const std::vector<std::string> both{floor, cone};
    const std::vector<std::string> added = paste_objects(s, copy_objects(s, both));
    REQUIRE(added.size() == 2);
    CHECK(object_of(s, added[1]).deforms.at(0).scatter.surface == added[0]);
    // ほかのシーンへ、置く物なしで: 未選択
    Scene empty;
    const std::vector<std::string> alone{cone};
    const std::vector<std::string> lone = paste_objects(empty, copy_objects(s, alone));
    REQUIRE(lone.size() == 1);
    CHECK(object_of(empty, lone[0]).deforms.at(0).scatter.surface.empty());
    // 置く物を消す: 未選択に戻る
    REQUIRE(remove_object(s, floor));
    CHECK(object_of(s, cone).deforms.at(0).scatter.surface.empty());
    CHECK(object_of(s, added[1]).deforms.at(0).scatter.surface == added[0]);
    CHECK(object_of(s, cone).deforms.at(0).scatter.on_surface());
}
