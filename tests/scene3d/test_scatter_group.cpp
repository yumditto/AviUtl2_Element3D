// M2-51 グループの散布 (中の物を 1 組で並べる・混ぜて並べる・散布の中の散布) のテスト
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <ostream>
#include <string>
#include <vector>

#include "../test_helpers.hpp"
#include "scatter_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/light.hpp"
#include "scene3d/model_preview.hpp"
#include "scene3d/scatter_surface.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape_worker.hpp"

using namespace scatter_test;

namespace {

std::string group_at(Scene& scene, Vec3 at = {}, const std::string& parent = {}) {
    const std::string id = add_group(scene);
    object_of(scene, id).transform.position = at;
    object_of(scene, id).parent = parent;
    return id;
}

// 範囲に散らす。ランダムな回転・大きさは、初めの値 (縦軸 ±180°、80〜120%)
ScatterSettings& scatter_in(Scene& scene, const std::string& id, float count, Vec3 size = {800.0f, 0.0f, 800.0f}) {
    Object& o = object_of(scene, id);
    REQUIRE_FALSE(add_scatter_step(o).empty());
    ScatterSettings& s = o.deforms.back().scatter;
    s.count = count;
    s.size = size;
    return s;
}

float size_of(const Mat4& m) { return text3d::length(turn(m, {1.0f, 0.0f, 0.0f})); }

// 幹 (円柱。底が y = 0) と、斜めの葉 (箱) のグループ
struct Tree {
    Scene scene;
    std::string group, trunk, leaf;
    Tree() {
        group = group_at(scene, {40.0f, 10.0f, -30.0f});
        trunk = add(scene, BasicShapeKind::Cylinder, {10.0f, 100.0f, 10.0f}, {0.0f, -50.0f, 0.0f}, group);
        leaf = add(scene, BasicShapeKind::Box, {60.0f, 40.0f, 60.0f}, {5.0f, -110.0f, 3.0f}, group);
        object_of(scene, leaf).transform.rotation = {10.0f, 30.0f, -20.0f};
        object_of(scene, leaf).transform.scale = {1.5f, 1.0f, 1.0f};
    }
};

}  // namespace

TEST_CASE("グループの散布: 中の形が 1 組のまま、グループのピボットのまわりに並ぶ") {
    Tree t;
    object_of(t.scene, t.group).transform.rotation = {0.0f, 25.0f, 0.0f};
    CHECK_FALSE(Built(t.scene).copies(t.trunk));
    scatter_in(t.scene, t.group, 60.0f);
    Built built(t.scene);
    const std::vector<Mat4> trunks = built.worlds(t.trunk), leaves = built.worlds(t.leaf);
    REQUIRE(trunks.size() == 60);
    REQUIRE(leaves.size() == 60);
    const Mat4 trunk = world_matrix(t.scene, object_of(t.scene, t.trunk)), leaf = world_matrix(t.scene, object_of(t.scene, t.leaf));
    const Mat4 to_trunk = *inverse_transform(trunk);
    float lo = 1e9f, hi = -1e9f;
    for (std::size_t i = 0; i < trunks.size(); ++i) {
        // 元の組み立て (幹から見た葉の場所) のまま
        for (const Vec3 p : {Vec3{}, Vec3{30.0f, 20.0f, -30.0f}, Vec3{-30.0f, 5.0f, 12.0f}}) {
            CHECK(near_to(move(leaves[i], p), move(trunks[i], move(to_trunk, move(leaf, p))), 0.02f));
        }
        CHECK(std::abs(move(trunks[i], {0.0f, 50.0f, 0.0f}).y - 10.0f) < 0.01f);  // 縦 0 の範囲: 根元が、グループのピボットの高さにそろう
        const float size = size_of(trunks[i]);
        lo = std::min(lo, size);
        hi = std::max(hi, size);
    }
    CHECK(lo >= 0.799f);
    CHECK(lo < 0.85f);
    CHECK(hi <= 1.201f);
    CHECK(hi > 1.15f);
    // 中の物を動かしても、ほかの物の並びは変わらない (同じ並びを使い回す)
    const auto before = built.copies(t.trunk);
    object_of(t.scene, t.leaf).transform.position.x = 20.0f;
    CHECK(Built(t.scene).copies(t.trunk) == before);
    // 散布をオフにすると、元の 1 組
    object_of(t.scene, t.group).deforms[0].enabled = false;
    CHECK_FALSE(Built(t.scene).copies(t.trunk));
}

TEST_CASE("グループの散布: 混ぜると、写しごとに中の物を 1 つ選び、その物のピボットを場所へ持っていく") {
    Scene s;
    const std::string group = group_at(s);
    // 中の物は、離して置いてある
    const std::string a = add(s, BasicShapeKind::Box, {10.0f, 10.0f, 10.0f}, {-300.0f, 40.0f, 0.0f}, group);
    const std::string b = add(s, BasicShapeKind::Sphere, {10.0f, 10.0f, 10.0f}, {0.0f, 0.0f, 0.0f}, group);
    const std::string inner = group_at(s, {500.0f, -70.0f, 20.0f}, group);
    const std::string c1 = add(s, BasicShapeKind::Box, {4.0f, 4.0f, 4.0f}, {}, inner);
    const std::string c2 = add(s, BasicShapeKind::Box, {4.0f, 4.0f, 4.0f}, {0.0f, -10.0f, 0.0f}, inner);
    const std::string lamp = add_light(s, LightType::Point);
    object_of(s, lamp).parent = group;
    group_at(s, {}, group);  // 空のグループは選ばれない
    std::vector<std::string> names;
    for (const Object* o : mix_choices(s, object_of(s, group))) names.push_back(o->id);
    CHECK(names == std::vector<std::string>{a, b, inner});

    ScatterSettings& f = scatter_in(s, group, 3000.0f);
    f.mix = true;
    const auto spots = make_spots({f, {}, {}, 1.0f, nullptr});
    REQUIRE(spots->items.size() == 3000);
    // どの所にも、ちょうど 1 つ
    const auto place = [&](const std::string& id, Vec3 pivot) {
        std::vector<Vec3> out;
        for (const Mat4& m : Built(s).worlds(id)) out.push_back(move(m, pivot));
        return out;
    };
    const auto check_all = [&] {
        std::vector<Vec3> all;
        for (const std::string& id : {a, b, c1}) {
            const std::vector<Vec3> p = place(id, {});
            all.insert(all.end(), p.begin(), p.end());
        }
        REQUIRE(all.size() == spots->items.size());
        std::vector<Vec3> want;
        for (const CopySpot& x : spots->items) want.push_back(x.at);
        const auto less = [](const Vec3& p, const Vec3& q) { return p.x < q.x; };
        std::sort(all.begin(), all.end(), less);
        std::sort(want.begin(), want.end(), less);
        bool same = true;
        for (std::size_t i = 0; i < all.size(); ++i) same = same && std::abs(all[i].x - want[i].x) < 0.01f;
        CHECK(same);
    };
    check_all();
    const std::size_t third = place(a, {}).size();
    CHECK(third > 900);
    CHECK(third < 1100);
    // 選ばれたグループの中は 1 組のまま
    const std::vector<Mat4> m1 = Built(s).worlds(c1), m2 = Built(s).worlds(c2);
    REQUIRE(m1.size() == m2.size());
    for (std::size_t i = 0; i < m1.size(); ++i) CHECK(near_to(move(m1[i], {1.0f, -10.0f, 2.0f}), move(m2[i], {1.0f, 0.0f, 2.0f})));
    // 割合
    f.weights = {{a, 6.0f}, {inner, 0.0f}};
    const std::vector<Vec3> many = place(a, {}), few = place(b, {});
    CHECK(many.size() + few.size() == 3000);
    CHECK(static_cast<float>(many.size()) / 3000.0f == doctest::Approx(6.0f / 7.0f).epsilon(0.03));
    CHECK(place(c1, {}).empty());
    f.weights.clear();
    // 隠すと、その所が空くだけ (ほかの物の並びは変わらない)
    const std::vector<Vec3> before = place(b, {});
    object_of(s, a).visible = false;
    const std::vector<Vec3> after = place(b, {});
    CHECK(after.size() == before.size());
    CHECK(near_to(after.back(), before.back(), 0.0f));
    // 割合が全部 0 なら、何も置かない
    f.weights = {{a, 0.0f}, {b, 0.0f}, {inner, -1.0f}};
    CHECK(place(b, {}).empty());
    CHECK(place(c1, {}).empty());
}

TEST_CASE("グループの散布: 表面に、組の一番下・混ぜた物ごとの一番下が付く") {
    Scene s;
    const std::string floor = add(s, BasicShapeKind::Box, {900.0f, 40.0f, 900.0f}, {0.0f, 100.0f, 0.0f});  // 上の面は y = 80
    const std::string group = group_at(s, {900.0f, -900.0f, 0.0f});
    const std::string low = add(s, BasicShapeKind::Box, {20.0f, 60.0f, 20.0f}, {0.0f, 25.0f, 0.0f}, group);    // 底は y = 55
    const std::string high = add(s, BasicShapeKind::Cone, {20.0f, 30.0f, 20.0f}, {40.0f, -70.0f, 0.0f}, group);  // 底は y = -55
    ScatterSettings& f = scatter_on(s, group, floor, 100.0f);
    {
        Built built(s);
        const std::vector<Mat4> a = built.worlds(low), b = built.worlds(high);
        REQUIRE(a.size() == 100);
        REQUIRE(b.size() == 100);
        for (std::size_t i = 0; i < a.size(); ++i) {
            CHECK(std::abs(move(a[i], {0.0f, 30.0f, 0.0f}).y - 80.0f) < 0.01f);
            CHECK(near_to(move(b[i], {}) - move(a[i], {}), {40.0f, -95.0f, 0.0f}));
        }
    }
    f.mix = true;
    {
        Built built(s);
        const std::vector<Mat4> a = built.worlds(low), b = built.worlds(high);
        CHECK(a.size() + b.size() == 100);
        CHECK(a.size() > 30);
        CHECK(b.size() > 30);
        for (const Mat4& m : a) CHECK(std::abs(move(m, {0.0f, 30.0f, 0.0f}).y - 80.0f) < 0.01f);
        for (const Mat4& m : b) CHECK(std::abs(move(m, {0.0f, 15.0f, 0.0f}).y - 80.0f) < 0.01f);
    }
    // 隠した物は数えない。出す範囲の外の物は数える (出入りで、ほかの物の高さが変わらない)
    f.mix = false;
    object_of(s, low).in_range = false;
    CHECK(std::abs(move(Built(s).worlds(high)[0], {0.0f, 15.0f, 0.0f}).y - (80.0f - 110.0f)) < 0.01f);
    object_of(s, low).in_range = true;
    object_of(s, low).visible = false;
    CHECK(std::abs(move(Built(s).worlds(high)[0], {0.0f, 15.0f, 0.0f}).y - 80.0f) < 0.01f);
}

TEST_CASE("散布の中の散布: 葉を散らした木を、さらに散らす") {
    Scene s;
    const std::string floor = add(s, BasicShapeKind::Box, {900.0f, 40.0f, 900.0f}, {0.0f, 20.0f, 0.0f});  // 上の面は y = 0
    const std::string group = group_at(s, {70.0f, 0.0f, 0.0f});
    const std::string trunk = add(s, BasicShapeKind::Box, {20.0f, 200.0f, 20.0f}, {0.0f, -100.0f, 0.0f}, group);
    const std::string leaf = add(s, BasicShapeKind::Cone, {4.0f, 12.0f, 4.0f}, {}, group);
    // 幹 (一緒に散らす物) の表面に、葉を置ける
    CHECK(can_scatter_on(s, object_of(s, leaf), object_of(s, trunk)));
    ScatterSettings& on = scatter_on(s, leaf, trunk, 25.0f);
    on.facing = SurfaceFacing::All;
    const std::vector<Mat4> one = Built(s).worlds(leaf);
    REQUIRE(one.size() == 25);
    ScatterSettings& forest = scatter_on(s, group, floor, 40.0f);
    forest.rotation_random = {0.0f, 180.0f, 0.0f};
    forest.scale_min = 50.0f;
    CHECK(can_scatter_on(s, object_of(s, leaf), object_of(s, trunk)));
    CHECK_FALSE(can_scatter_on(s, object_of(s, floor), object_of(s, trunk)));  // 散らした木の幹の上には、外の物は置けない
    CHECK_FALSE(can_scatter_on(s, object_of(s, group), object_of(s, trunk)));  // 自分の中の物にも
    Built built(s);
    const std::vector<Mat4> trunks = built.worlds(trunk), leaves = built.worlds(leaf);
    REQUIRE(trunks.size() == 40);
    REQUIRE(leaves.size() == 1000);
    const Mat4 to_trunk = *inverse_transform(world_matrix(s, object_of(s, trunk)));
    float worst = 0.0f;
    for (std::size_t i = 0; i < trunks.size(); ++i) {
        // 幹の底から下へ生えた葉 (長さ 12) の先が、床に付く
        CHECK(move(trunks[i], {0.0f, 100.0f, 0.0f}).y == doctest::Approx(-12.0f * size_of(trunks[i])).epsilon(0.01));
        for (std::size_t k = 0; k < 25; ++k) {  // 木ごとに、葉が全部そろう
            const Vec3 want = move(trunks[i], move(to_trunk, move(one[k], {0.0f, 6.0f, 0.0f})));
            worst = std::max(worst, text3d::length(move(leaves[i * 25 + k], {0.0f, 6.0f, 0.0f}) - want));
        }
    }
    CHECK(worst < 0.02f);
    // 掛け合わせた数の上限: 木の順に切る
    object_of(s, leaf).deforms[0].scatter.count = 5000.0f;
    SceneCopies copies(s, [&](const Object& x) { return built.shapes.get(x); });
    CHECK(copies.placed(object_of(s, group)) == 40);
    CHECK_FALSE(copies.cut());
    const auto list = copies.get(object_of(s, leaf), *built.shapes.get(object_of(s, leaf))->mesh);
    CHECK(list->items.size() == kMaxNestedCopies);
    CHECK(copies.cut());
    CHECK(copies.placed(object_of(s, leaf)) == 5000);
    {  // ちょうど上限なら、切っていない
        Scene full = s;
        object_of(full, leaf).deforms[0].scatter.count = static_cast<float>(kMaxNestedCopies / 40);
        Built again(full);
        SceneCopies exact(full, [&](const Object& x) { return again.shapes.get(x); });
        CHECK(exact.get(object_of(full, leaf), *again.shapes.get(object_of(full, leaf))->mesh)->items.size() == kMaxNestedCopies);
        CHECK_FALSE(exact.cut());
    }
    // 内側の散布だけ (グループの元の 1 組)
    const auto inner = copies.get(object_of(s, leaf), *built.shapes.get(object_of(s, leaf))->mesh, &object_of(s, group));
    REQUIRE(inner);
    CHECK(inner->items.size() == 5000);
    CHECK_FALSE(copies.cut());
    CHECK_FALSE(copies.get(object_of(s, trunk), *built.shapes.get(object_of(s, trunk))->mesh, &object_of(s, group)));
    CHECK_FALSE(copies.get(object_of(s, leaf), *built.shapes.get(object_of(s, leaf))->mesh, &object_of(s, leaf)));
}

TEST_CASE("グループの散布: くり抜き・合体のグループを含むグループも、そろったまま並ぶ") {
    Scene s;
    const std::string group = group_at(s, {10.0f, 0.0f, 0.0f});
    const std::string solid = add_boolean_group(s);
    object_of(s, solid).parent = group;
    object_of(s, solid).transform.position = {30.0f, -20.0f, 5.0f};
    object_of(s, solid).transform.rotation = {0.0f, 40.0f, 10.0f};
    const std::string a = add(s, BasicShapeKind::Box, {60.0f, 60.0f, 60.0f}, {}, solid);
    const std::string b = add(s, BasicShapeKind::Box, {20.0f, 20.0f, 90.0f}, {5.0f, 5.0f, 0.0f}, solid);
    const std::string ball = add(s, BasicShapeKind::Sphere, {10.0f, 10.0f, 10.0f}, {0.0f, -80.0f, 0.0f}, group);
    scatter_in(s, solid, 3.0f, {200.0f, 0.0f, 0.0f});
    scatter_in(s, group, 20.0f);
    Built built(s);
    const std::vector<Mat4> wa = built.worlds(a), wb = built.worlds(b), wc = built.worlds(ball);
    REQUIRE(wa.size() == 60);
    REQUIRE(wb.size() == 60);
    REQUIRE(wc.size() == 20);
    for (std::size_t i = 0; i < wa.size(); ++i) CHECK(near_to(move(wa[i], {9.0f, 4.0f, 7.0f}), move(wb[i], {4.0f, -1.0f, 7.0f}), 0.02f));
    // 外接直方体: 内側だけ・全部
    SceneCopies copies(s, [&](const Object& x) { return built.shapes.get(x); });
    const text3d::TextMesh& mesh = *built.shapes.get(object_of(s, ball))->mesh;
    const text3d::Bounds one = copies.drawn_bounds(object_of(s, ball), mesh, &object_of(s, group)), all = copies.drawn_bounds(object_of(s, ball), mesh);
    CHECK(one.max.x - one.min.x == doctest::Approx(10.0f).epsilon(0.01));
    CHECK(all.max.x - all.min.x > 300.0f);
}

TEST_CASE("グループの散布: 段の決まり。散布より後ろの変形は並びだけを曲げる") {
    Tree t;
    Object& g = object_of(t.scene, t.group);
    const auto push = [&](DeformType type, float amount) {
        Deformer d = make_deformer(type);
        d.id = next_deformer_id(g.deforms);
        d.axis = DeformAxis::X;
        d.amount = amount;
        g.deforms.push_back(d);
    };
    push(DeformType::Twist, 90.0f);  // 散布より前: ふつうのグループでは使わない
    ScatterSettings& f = scatter_in(t.scene, t.group, 30.0f, {600.0f, 0.0f, 0.0f});
    f.scale_min = f.scale_max = 100.0f;
    f.rotation_random = {};
    CHECK(add_scatter_step(g).empty());
    const std::vector<Mat4> flat = Built(t.scene).worlds(t.trunk);
    REQUIRE(flat.size() == 30);
    CHECK(near_to(unit_turn(flat[3], kUp), kUp, 1e-3f));
    push(DeformType::Bend, 180.0f);
    push(DeformType::Wave, 0.0f);
    CHECK(can_move_step(g, 0, 1));  // 使っていない変形は、散布の後ろへ出せる
    CHECK(can_move_step(g, 1, -1));
    CHECK_FALSE(can_move_step(g, 1, 1));  // 変形を散布の前へは動かせない
    CHECK_FALSE(can_move_step(g, 2, -1));
    CHECK(can_move_step(g, 2, 1));
    Built built(t.scene);
    const std::vector<Mat4> bent = built.worlds(t.trunk), leaves = built.worlds(t.leaf);
    REQUIRE(bent.size() == 30);
    const float radius = 600.0f / 3.14159265f;
    const Mat4 leaf = world_matrix(t.scene, object_of(t.scene, t.leaf)), to_trunk = *inverse_transform(world_matrix(t.scene, object_of(t.scene, t.trunk)));
    for (std::size_t i = 0; i < bent.size(); ++i) {
        const float angle = (move(flat[i], {0.0f, 50.0f, 0.0f}).x - 40.0f) / radius;
        CHECK(std::abs(move(bent[i], {0.0f, 50.0f, 0.0f}).x - 40.0f - std::sin(angle) * radius) < 0.5f);
        CHECK(near_to(move(leaves[i], {}), move(bent[i], move(to_trunk, move(leaf, {}))), 0.05f));  // 1 組は曲がらない
    }
    // 形の無いものには足せない
    const std::string lamp = add_light(t.scene, LightType::Point);
    CHECK(add_scatter_step(object_of(t.scene, lamp)).empty());
    CHECK_FALSE(can_scatter(object_of(t.scene, lamp)));
}

TEST_CASE("グループの散布: クリックで、写しの中の形を選ぶ") {
    Scene s = make_default_stage(Settings{});
    const std::string group = group_at(s);
    const std::string a = add(s, BasicShapeKind::Box, {40.0f, 40.0f, 40.0f}, {-30.0f, 0.0f, 0.0f}, group);
    const std::string b = add(s, BasicShapeKind::Box, {40.0f, 40.0f, 40.0f}, {30.0f, 0.0f, 0.0f}, group);
    ScatterSettings& f = scatter_in(s, group, 12.0f, {900.0f, 400.0f, 0.0f});
    f.spacing = 150.0f;
    f.rotation_random = {};
    Built built(s);
    const ShapeLookup look = [&](const Object& x) { return built.shapes.get(x); };
    const auto mesh_of = [&](const Object& x) -> const text3d::TextMesh* { return x.id == a || x.id == b ? built.shapes.get(x)->mesh.get() : nullptr; };
    const float w = 960.0f, h = 540.0f;
    const FrameCamera cam = make_frame_camera(active_camera(s), w, h, h);
    int seen = 0;
    for (const std::string& id : {a, b}) {
        for (const Mat4& m : built.worlds(id)) {
            const Vec3 at = move(m, {});
            const text3d::Vec4 c = cam.view_proj * text3d::Vec4{at.x, at.y, at.z, 1.0f};
            const float x = (c.x / c.w * 0.5f + 0.5f) * w, y = (0.5f - c.y / c.w * 0.5f) * h;
            if (x < 0.0f || x > w || y < 0.0f || y > h) continue;
            ++seen;
            CHECK(pick_object(s, cam, w, h, x, y, mesh_of, look) == id);
        }
    }
    CHECK(seen > 10);
}

TEST_CASE("グループの散布: 保存・読み込み・キー・複製・削除") {
    Tree t;
    ScatterSettings& f = scatter_in(t.scene, t.group, 50.0f);
    CHECK(write_scene_compact(t.scene).find("\"mix\"") == std::string::npos);  // 初めの値は書かない
    CHECK(write_scene_compact(t.scene).find("\"weights\"") == std::string::npos);
    f.mix = true;
    f.weights = {{t.leaf, 2.5f}, {t.trunk, 0.5f}};
    Scene back;
    REQUIRE(parse_scene(write_scene_compact(t.scene), back).ok);
    const ScatterSettings& r = object_of(back, t.group).deforms[0].scatter;
    CHECK(r.mix);
    REQUIRE(r.weights.size() == 2);
    CHECK(r.weight(t.leaf) == 2.5f);
    CHECK(r.weight(t.trunk) == 0.5f);
    CHECK(r.weight("other") == 1.0f);
    CHECK(write_scene_compact(back) == write_scene_compact(t.scene));
    // 複製: 割合は、写した中の物を指し直す
    const std::vector<std::string> added = paste_objects(back, copy_objects(back, with_descendants(back, std::vector<std::string>{t.group})));
    REQUIRE_FALSE(added.empty());
    const Object* copy = nullptr;
    for (const Object& o : back.objects) {
        if (is_group(o) && o.id != t.group) copy = &o;
    }
    REQUIRE(copy);
    const ScatterSettings& c = copy->deforms[0].scatter;
    REQUIRE(c.weights.size() == 2);
    const Object* leaf = find_object(back, c.weights[0].object);
    REQUIRE(leaf);
    CHECK(leaf->id != t.leaf);
    CHECK(leaf->parent == copy->id);
    CHECK(leaf->shape.size.x == 60.0f);
    // 削除: 割合も消える
    REQUIRE(remove_object(back, t.leaf));
    CHECK(object_of(back, t.group).deforms[0].scatter.weights.size() == 1);
    // キー: グループの散布の数を動かす
    const std::string key = t.group + ".deform." + object_of(t.scene, t.group).deforms[0].id + ".count";
    const std::vector<std::string> props = list_properties(t.scene);
    CHECK(std::find(props.begin(), props.end(), key) != props.end());
    f.mix = false;
    Track track;
    track.target = key;
    track.keys = {Key(0.0, {10.0f}), Key(1.0, {30.0f})};
    t.scene.animation.push_back(track);
    CHECK(Built(evaluate(t.scene, 0.0)).worlds(t.leaf).size() == 10);
    CHECK(Built(evaluate(t.scene, 1.0)).worlds(t.leaf).size() == 30);
}

TEST_CASE("プレビューの数: 並びはそのまま、先頭から割合の分だけ描く (M2-53)") {
    CHECK(preview_copy_count(100.0f, 7) == 7);
    CHECK(preview_copy_count(50.0f, 7) == 4);
    CHECK(preview_copy_count(10.0f, 1000) == 100);
    CHECK(preview_copy_count(1.0f, 5) == 1);  // 1 個は残す
    CHECK(preview_copy_count(-20.0f, 5) == 1);
    CHECK(preview_copy_count(500.0f, 5) == 5);
    CHECK(preview_copy_count(std::numeric_limits<float>::quiet_NaN(), 5) == 5);
    CHECK(preview_copy_count(25.0f, 0) == 0);

    // full の先頭と同じ行列か
    const auto starts = [](const CopyList& part, const CopyList& full) {
        return part.items.size() <= full.items.size() && std::memcmp(part.items.data(), full.items.data(), part.items.size() * sizeof(CopyMatrix)) == 0;
    };
    Tree t;
    ScatterSettings& f = scatter_in(t.scene, t.group, 60.0f);
    const auto trunks = Built(t.scene).copies(t.trunk), leaves = Built(t.scene).copies(t.leaf);
    f.preview = 25.0f;
    Built built(t.scene);
    const auto some_trunks = built.copies(t.trunk), some_leaves = built.copies(t.leaf);
    CHECK(some_trunks->items.size() == 15);
    CHECK(starts(*some_trunks, *trunks));
    CHECK(some_leaves->items.size() == 15);  // 幹と葉が同じ組だけ残る
    CHECK(starts(*some_leaves, *leaves));
    // 全部の並び・置けた数・枠は変わらない
    const Object& leaf = object_of(t.scene, t.leaf);
    const auto shape = built.shapes.get(leaf);
    SceneCopies copies(t.scene, {}, &built.ids);
    CHECK(copies.get_all(leaf, *shape->mesh)->serial == leaves->serial);
    CHECK(copies.placed(object_of(t.scene, t.group)) == 60);
    const text3d::Bounds box = copies.drawn_bounds(leaf, *shape->mesh);
    f.preview = 100.0f;
    const text3d::Bounds before = SceneCopies(t.scene, {}, &built.ids).drawn_bounds(leaf, *shape->mesh);
    CHECK(std::memcmp(&box, &before, sizeof(box)) == 0);
    // 混ぜるときは、どの種類も同じ割合で減る
    f.mix = true;
    const std::size_t all_trunks = built.copies(t.trunk)->items.size(), all_leaves = built.copies(t.leaf)->items.size();
    CHECK(all_trunks + all_leaves == 60);
    f.preview = 50.0f;
    CHECK(built.copies(t.trunk)->items.size() == (all_trunks + 1) / 2);
    CHECK(built.copies(t.leaf)->items.size() == (all_leaves + 1) / 2);
    // 出力: 全部に戻す
    draw_all_copies(t.scene);
    CHECK(built.copies(t.trunk)->items.size() == all_trunks);
}

TEST_CASE("プレビューの数: 散布の中の散布は段ごとに減り、面に付ける高さは変わらない (M2-53)") {
    Tree t;
    const std::string ground = add(t.scene, BasicShapeKind::Box, {2000.0f, 20.0f, 2000.0f}, {0.0f, 400.0f, 0.0f});
    ScatterSettings& leaves = scatter_in(t.scene, t.leaf, 40.0f, {200.0f, 700.0f, 200.0f});  // 葉が幹より下まで散る
    ScatterSettings& trees = scatter_on(t.scene, t.group, ground, 20.0f);
    const auto trunks = Built(t.scene).copies(t.trunk), all = Built(t.scene).copies(t.leaf);
    REQUIRE(trunks->items.size() == 20);
    REQUIRE(all->items.size() == 800);
    leaves.preview = 10.0f;
    CHECK(Built(t.scene).copies(t.leaf)->items.size() == 80);
    const auto same = Built(t.scene).copies(t.trunk);  // 葉を減らしても、木の高さはそのまま
    REQUIRE(same->items.size() == 20);
    CHECK(std::memcmp(same->items.data(), trunks->items.data(), 20 * sizeof(CopyMatrix)) == 0);
    trees.preview = 50.0f;
    CHECK(Built(t.scene).copies(t.leaf)->items.size() == 40);
    CHECK(Built(t.scene).copies(t.trunk)->items.size() == 10);
    // 1 本目の木の、残った葉は同じ所
    CHECK(std::memcmp(Built(t.scene).copies(t.leaf)->items.data(), all->items.data(), 4 * sizeof(CopyMatrix)) == 0);
}

TEST_CASE("プレビューの数: 描いていない写しはクリックで当たらない。保存・読み込み・プリセットの絵 (M2-53)") {
    Scene s;
    const std::string ball = add(s, BasicShapeKind::Sphere, {20.0f, 20.0f, 20.0f});
    ScatterSettings& f = scatter_in(s, ball, 30.0f, {1000.0f, 600.0f, 0.0f});
    f.spacing = 60.0f;
    const FrameCamera cam = make_frame_camera(active_camera(s), 1920.0f, 1080.0f, 1080.0f);
    const std::vector<Mat4> worlds = Built(s).worlds(ball);
    REQUIRE(worlds.size() == 30);
    const auto hits = [&] {
        Built built(s);
        int n = 0;
        for (const Mat4& m : worlds) {
            const Vec3 at = move(m, {});
            const text3d::Vec4 c = cam.view_proj * text3d::Vec4{at.x, at.y, at.z, 1.0f};
            const float x = (c.x / c.w * 0.5f + 0.5f) * 1920.0f, y = (0.5f - c.y / c.w * 0.5f) * 1080.0f;
            const auto mesh_of = [&](const Object& o) -> const text3d::TextMesh* { return built.shapes.get(o)->mesh.get(); };
            if (pick_object(s, cam, 1920.0f, 1080.0f, x, y, mesh_of, [&](const Object& o) { return built.shapes.get(o); }) == ball) ++n;
        }
        return n;
    };
    CHECK(hits() == 30);
    CHECK(write_scene_compact(s).find("\"preview\":100") == std::string::npos);  // 初めの値は書かない
    f.preview = 20.0f;
    CHECK(hits() == 6);
    Scene back;
    REQUIRE(parse_scene(write_scene_compact(s), back).ok);
    CHECK(object_of(back, ball).deforms[0].scatter.preview == 20.0f);
    CHECK(write_scene_compact(back) == write_scene_compact(s));
    // プリセットの小さな絵は全部描く
    Built built(s);
    const Scene small_scene = make_model_preview_scene(s, [&](const Object& o) { return has_shape(o) ? built.shapes.get(o).get() : nullptr; });
    REQUIRE(find_object(small_scene, ball));
    CHECK(find_object(small_scene, ball)->deforms[0].scatter.preview == 100.0f);
}
