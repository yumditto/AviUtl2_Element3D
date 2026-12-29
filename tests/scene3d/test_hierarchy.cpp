#include <doctest.h>

#include <cmath>
#include <map>
#include <random>

#include "camera_helpers.hpp"
#include "material_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/camera_object.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/light.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"

using namespace scene3d;

namespace {

void check_same_matrix(const text3d::Mat4& a, const text3d::Mat4& b, float tol = 1e-3f) {
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j) {
            // 平行移動の列は大きな値になるので、値の大きさに合わせて比べる
            const float scale = j == 3 ? std::max(1.0f, std::abs(a.m[i][j])) : 1.0f;
            CHECK(std::abs(a.m[i][j] - b.m[i][j]) <= tol * scale);
        }
    }
}

Object& obj(Scene& s, std::string_view id) {
    for (Object& o : s.objects) {
        if (o.id == id) return o;
    }
    FAIL("オブジェクトが無い");
    return s.objects.front();
}

text3d::Mat4 world_of(const Scene& s, std::string_view id) {
    const Object* o = find_object(s, id);
    REQUIRE(o);
    return world_matrix(s, *o);
}

// 親 a (回転・拡大・ピボットあり) と、別の親 b、子 c の入ったシーン
Scene three(std::string* a, std::string* b, std::string* c) {
    Scene s = test::stage_without_camera();
    *a = test::golden(s, add_shape(s, BasicShapeKind::Box));
    *b = test::golden(s, add_shape(s, BasicShapeKind::Sphere));
    *c = test::golden(s, add_shape(s, BasicShapeKind::Cone));
    Transform& ta = obj(s, *a).transform;
    ta.position = {100.0f, -50.0f, 20.0f};
    ta.rotation = {10.0f, 30.0f, -20.0f};
    ta.scale = {2.0f, 2.0f, 2.0f};
    ta.pivot = {5.0f, 0.0f, 0.0f};
    Transform& tb = obj(s, *b).transform;
    tb.position = {-200.0f, 80.0f, 0.0f};
    tb.rotation = {0.0f, 0.0f, 45.0f};
    tb.scale = {0.5f, 0.5f, 0.5f};
    Transform& tc = obj(s, *c).transform;
    tc.position = {30.0f, 40.0f, 50.0f};
    tc.rotation = {15.0f, -25.0f, 60.0f};
    tc.scale = {1.5f, 1.0f, 0.75f};
    tc.pivot = {0.0f, 10.0f, 0.0f};
    return s;
}

}  // namespace

TEST_CASE("親子: 行列を位置・回転・拡大率に分けると元に戻る (ピボット・360° を越える角度・負の拡大率も)") {
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> pos(-500.0f, 500.0f), ang(-170.0f, 170.0f), sc(0.2f, 3.0f);
    for (int n = 0; n < 200; ++n) {
        Transform t;
        t.position = {pos(rng), pos(rng), pos(rng)};
        t.rotation = {ang(rng), ang(rng) * 0.5f, ang(rng)};
        t.scale = {sc(rng), sc(rng), sc(rng)};
        t.pivot = {pos(rng) * 0.1f, pos(rng) * 0.1f, 0.0f};
        const Transform d = decompose_transform(transform_matrix(t), t.pivot, t);
        CHECK(d.position.x == doctest::Approx(t.position.x).epsilon(1e-4));
        CHECK(d.rotation.x == doctest::Approx(t.rotation.x).epsilon(1e-3));
        CHECK(d.rotation.y == doctest::Approx(t.rotation.y).epsilon(1e-3));
        CHECK(d.rotation.z == doctest::Approx(t.rotation.z).epsilon(1e-3));
        CHECK(d.scale.y == doctest::Approx(t.scale.y).epsilon(1e-4));
        check_same_matrix(transform_matrix(d), transform_matrix(t));
    }
    // 360° を越えた角度は、近い方 (同じ周) のまま
    Transform t;
    t.rotation = {370.0f, 20.0f, -725.0f};
    Transform d = decompose_transform(transform_matrix(t), t.pivot, t);
    CHECK(d.rotation.x == doctest::Approx(370.0f).epsilon(1e-4));
    CHECK(d.rotation.z == doctest::Approx(-725.0f).epsilon(1e-4));
    // 負の拡大率 (左右反転) は符号を保つ
    t = Transform{};
    t.rotation = {0.0f, 0.0f, 30.0f};
    t.scale = {-1.0f, 2.0f, 1.0f};
    d = decompose_transform(transform_matrix(t), t.pivot, t);
    CHECK(d.scale.x == doctest::Approx(-1.0f));
    CHECK(d.scale.y == doctest::Approx(2.0f));
    CHECK(d.rotation.z == doctest::Approx(30.0f));
    // Y が 90° (X と Z が同じ軸まわり): 向きは同じ
    t = Transform{};
    t.rotation = {20.0f, 90.0f, 10.0f};
    d = decompose_transform(transform_matrix(t), t.pivot, t);
    check_same_matrix(transform_matrix(d), transform_matrix(t));
    CHECK(d.rotation.x == doctest::Approx(20.0f));
}

TEST_CASE("親子: 親を変えても見た目の場所は変わらない (親の回転・拡大・ピボット、親の親も)") {
    std::string a, b, c;
    Scene s = three(&a, &b, &c);
    const text3d::Mat4 before = world_of(s, c);
    REQUIRE(set_parent_keep_world(s, c, a, 0.0));
    CHECK(obj(s, c).parent == a);
    check_same_matrix(world_of(s, c), before);
    // 親の親
    REQUIRE(set_parent_keep_world(s, a, b, 0.0));
    check_same_matrix(world_of(s, c), before);
    // 親を外す
    REQUIRE(set_parent_keep_world(s, c, "", 0.0));
    CHECK(obj(s, c).parent.empty());
    check_same_matrix(world_of(s, c), before);
    // 何もしない操作で値が変わっていかない
    const Transform t = obj(s, c).transform;
    CHECK(t.position.x == doctest::Approx(30.0f).epsilon(1e-4));
    CHECK(t.rotation.z == doctest::Approx(60.0f).epsilon(1e-4));
    CHECK(t.scale.x == doctest::Approx(1.5f).epsilon(1e-4));
    CHECK(t.pivot.y == 10.0f);  // ピボットは変えない
    CHECK(validate(s).empty());
}

TEST_CASE("親子: 輪になる親子・自分・無いものは親にできない") {
    std::string a, b, c;
    Scene s = three(&a, &b, &c);
    REQUIRE(set_parent_keep_world(s, b, a, 0.0));
    REQUIRE(set_parent_keep_world(s, c, b, 0.0));
    CHECK_FALSE(can_set_parent(s, a, c));  // 孫を親に
    CHECK_FALSE(can_set_parent(s, a, a));
    CHECK_FALSE(can_set_parent(s, a, "o999"));
    CHECK(can_set_parent(s, c, a));
    CHECK(can_set_parent(s, c, ""));
    const Scene copy = s;
    CHECK_FALSE(set_parent_keep_world(s, a, c, 0.0));
    CHECK(obj(s, a).parent.empty());
    CHECK(is_ancestor(s, a, c));
    CHECK_FALSE(is_ancestor(s, c, a));
    CHECK_FALSE(is_ancestor(s, c, c));
}

TEST_CASE("親子: アニメしている値も直し、今の時刻の見た目を保つ。その後は新しい親の動きに付いていく") {
    std::string a, b, c;
    Scene s = three(&a, &b, &c);
    // 子 c は位置と回転にキー
    s.animation.push_back({c + ".position", {Key(0.0, {30.0f, 40.0f, 50.0f}), Key(1.0, {-60.0f, 0.0f, 0.0f})}});
    s.animation.push_back({c + ".rotation", {Key(0.5, {0.0f, 0.0f, 0.0f}), Key(1.5, {0.0f, 0.0f, 90.0f})}});
    // ピボットの置き場所 (ワールド)
    const auto pivot_at = [&](const Scene& sc, double t) {
        const Scene e = evaluate(sc, t);
        const Object* o = find_object(e, c);
        const text3d::Vec4 p = world_matrix(e, *o) * text3d::Vec4{o->transform.pivot.x, o->transform.pivot.y, o->transform.pivot.z, 1.0f};
        return text3d::Vec3{p.x, p.y, p.z};
    };
    std::map<double, text3d::Mat4> before;
    std::map<double, text3d::Vec3> pivot_before;
    for (double t : {0.0, 0.25, 0.5, 1.0, 1.5}) {
        before[t] = world_of(evaluate(s, t), c);
        pivot_before[t] = pivot_at(s, t);
    }
    // 親 a は止まっている: 回転のキーの時刻と今の時刻は見た目がそのまま。ピボットの置き場所はどの時刻も同じ
    REQUIRE(set_parent_keep_world(s, c, a, 0.25));
    for (double t : {0.25, 0.5, 1.5}) {
        INFO("時刻 " << t);
        check_same_matrix(world_of(evaluate(s, t), c), before[t], 2e-3f);
    }
    for (const auto& [t, p] : pivot_before) {
        INFO("時刻 " << t);
        const text3d::Vec3 q = pivot_at(s, t);
        CHECK(q.x == doctest::Approx(p.x).epsilon(1e-4));
        CHECK(q.y == doctest::Approx(p.y).epsilon(1e-4));
        CHECK(q.z == doctest::Approx(p.z).epsilon(1e-4));
    }
    CHECK(validate(s).empty());
    // 親 b が動く: 今の時刻 (0.25) では同じ、ほかの時刻は親の動いた分だけずれる
    s.animation.push_back({b + ".position", {Key(0.0, {-200.0f, 80.0f, 0.0f}), Key(2.0, {200.0f, 80.0f, 0.0f})}});
    const text3d::Mat4 at_now = world_of(evaluate(s, 0.25), c);
    const text3d::Vec3 later = pivot_at(s, 1.25);
    REQUIRE(set_parent_keep_world(s, c, b, 0.25));
    check_same_matrix(world_of(evaluate(s, 0.25), c), at_now, 2e-3f);
    CHECK(pivot_at(s, 1.25).x - later.x == doctest::Approx(200.0f).epsilon(1e-3));  // 親が 1 秒で動く量
}

TEST_CASE("グループ: まとめても解除しても見た目は変わらない。グループは共通の親の下") {
    std::string a, b, c;
    Scene s = three(&a, &b, &c);
    REQUIRE(set_parent_keep_world(s, b, a, 0.0));
    REQUIRE(set_parent_keep_world(s, c, a, 0.0));
    const text3d::Mat4 wb = world_of(s, b), wc = world_of(s, c);
    const std::string ids[2] = {c, b};
    const std::string g = group_objects(s, ids, {10.0f, 20.0f, 30.0f}, 0.0);
    REQUIRE_FALSE(g.empty());
    const Object& go = obj(s, g);
    CHECK(is_group(go));
    CHECK(go.name == "グループ");
    CHECK(go.parent == a);  // 中身の共通の親
    // 原点はワールドの center (親 a の座標に直して持つ)
    const text3d::Vec4 origin = world_matrix(s, go) * text3d::Vec4{0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(origin.x == doctest::Approx(10.0f).epsilon(1e-4));
    CHECK(origin.y == doctest::Approx(20.0f).epsilon(1e-4));
    CHECK(origin.z == doctest::Approx(30.0f).epsilon(1e-4));
    CHECK(obj(s, b).parent == g);
    CHECK(obj(s, c).parent == g);
    check_same_matrix(world_of(s, b), wb);
    check_same_matrix(world_of(s, c), wc);
    // グループを動かすと中身が一緒に動く
    obj(s, g).transform.position.x += 100.0f;
    CHECK(world_of(s, b).m[0][3] != doctest::Approx(wb.m[0][3]));
    obj(s, g).transform.position.x -= 100.0f;
    // 解除: 中身はグループの親へ、グループは消える
    const std::vector<std::string> out = ungroup(s, g, 0.0);
    CHECK(out.size() == 2);
    CHECK_FALSE(find_object(s, g));
    CHECK(obj(s, b).parent == a);
    CHECK(obj(s, c).parent == a);
    check_same_matrix(world_of(s, b), wb);
    check_same_matrix(world_of(s, c), wc);
    // 親が違うものをまとめると、グループは一番上
    const std::string ids2[2] = {a, c};
    const std::string g2 = group_objects(s, ids2, {}, 0.0);
    CHECK(obj(s, g2).parent.empty());
    CHECK(obj(s, a).parent == g2);
    CHECK(obj(s, c).parent == a);  // 親の a ごと入るので c はそのまま
    CHECK(validate(s).empty());
}

TEST_CASE("グループ: 消すと中身も消え、消さない子は残った親へ移る (見た目は変わらない)") {
    std::string a, b, c;
    Scene s = three(&a, &b, &c);
    REQUIRE(set_parent_keep_world(s, b, a, 0.0));
    REQUIRE(set_parent_keep_world(s, c, b, 0.0));
    const text3d::Mat4 wc = world_of(s, c);
    const std::string mid[1] = {b};
    CHECK(delete_keep_children(s, mid, 0.0) == 1);
    CHECK_FALSE(find_object(s, b));
    CHECK(obj(s, c).parent == a);
    check_same_matrix(world_of(s, c), wc);
    // グループとその中身を一緒に消す
    const std::string top[1] = {a};
    const std::vector<std::string> all = with_descendants(s, top);
    CHECK(all.size() == 2);
    CHECK(delete_keep_children(s, all, 0.0) == 2);
    CHECK(s.objects.empty());
    // 質感は消さず未使用として残る (M1-1)
    CHECK_FALSE(s.materials.empty());
    CHECK(unused_materials(s).size() == s.materials.size());
}

TEST_CASE("グループ: 複製は中身も一緒に、親は複製の中でつなぎ直す") {
    std::string a, b, c;
    Scene s = three(&a, &b, &c);
    const std::string ids[2] = {b, c};
    const std::string g = group_objects(s, ids, {}, 0.0);
    const std::string d = duplicate_object(s, g);
    REQUIRE_FALSE(d.empty());
    CHECK(obj(s, d).name == "グループ のコピー");
    int children = 0;
    for (const Object& o : s.objects) {
        if (o.parent == d) {
            ++children;
            CHECK(o.id != b);
            CHECK(o.id != c);
        }
    }
    CHECK(children == 2);
    CHECK(s.objects.size() == 7);  // 図形 3 + グループ + 複製 (グループ + 2)
    CHECK(validate(s).empty());
}

TEST_CASE("一覧: 親の下に子を並べ、閉じた親の子は出さない") {
    std::string a, b, c;
    Scene s = three(&a, &b, &c);
    REQUIRE(set_parent_keep_world(s, a, c, 0.0));  // c の下に a
    std::vector<TreeRow> rows = tree_rows(s);
    REQUIRE(rows.size() == 3);
    CHECK(s.objects[rows[0].index].id == b);
    CHECK(s.objects[rows[1].index].id == c);
    CHECK(rows[1].has_children);
    CHECK(s.objects[rows[2].index].id == a);
    CHECK(rows[2].depth == 1);
    rows = tree_rows(s, [&](const std::string& id) { return id == c; });
    CHECK(rows.size() == 2);
    // 輪になった親子も消えずに出る
    obj(s, c).parent = a;
    rows = tree_rows(s);
    CHECK(rows.size() == 3);
}

TEST_CASE("一覧の検索: 合った物と、その親をたどった物だけを残す") {
    std::string a, b, c;
    Scene s = three(&a, &b, &c);
    const std::string d = add_shape(s, BasicShapeKind::Gem), e = add_shape(s, BasicShapeKind::Gem);
    REQUIRE(set_parent_keep_world(s, b, a, 0.0));  // a > b > d、a > e、c
    REQUIRE(set_parent_keep_world(s, d, b, 0.0));
    REQUIRE(set_parent_keep_world(s, e, a, 0.0));
    const auto found = [&](std::vector<std::string> ids) {
        std::string out;
        for (const TreeRow& r : find_tree_rows(s, [&](const Object& o) { return std::find(ids.begin(), ids.end(), o.id) != ids.end(); })) {
            out += (out.empty() ? "" : " ") + s.objects[r.index].id + (r.context ? "*" : "") + std::to_string(r.depth);
        }
        return out;
    };
    CHECK(found({d}) == a + "*0 " + b + "*1 " + d + "2");
    CHECK(found({e}) == a + "*0 " + e + "1");
    CHECK(found({d, e}) == a + "*0 " + b + "*1 " + d + "2 " + e + "1");
    CHECK(found({a}) == a + "0");  // 親だけが合ったとき、中は出さない
    CHECK(found({b, c}) == a + "*0 " + b + "1 " + c + "0");
    CHECK(found({}).empty());
}

TEST_CASE("一覧: 一番上のものだけ・子孫も含めて") {
    std::string a, b, c;
    Scene s = three(&a, &b, &c);
    REQUIRE(set_parent_keep_world(s, b, a, 0.0));
    REQUIRE(set_parent_keep_world(s, c, b, 0.0));
    const std::string picked[3] = {c, a, "o999"};
    const std::vector<std::string> top = topmost(s, picked);
    REQUIRE(top.size() == 1);
    CHECK(top[0] == a);
    const std::string one[1] = {b};
    const std::vector<std::string> all = with_descendants(s, one);
    REQUIRE(all.size() == 2);
    CHECK(all[0] == b);
    CHECK(all[1] == c);
    obj(s, a).locked = true;
    CHECK(is_locked(s, obj(s, c)));
}

TEST_CASE("視点のクリック: グループの中身は一番外のグループを選び、ダブルクリックで中へ") {
    std::string a, b, c;
    Scene s = three(&a, &b, &c);
    const std::string inner_ids[1] = {c};
    const std::string inner = group_objects(s, inner_ids, {}, 0.0);
    const std::string outer_ids[2] = {inner, b};
    const std::string outer = group_objects(s, outer_ids, {}, 0.0);
    // 何も選んでいない → 一番外
    CHECK(click_target(s, c, "", false) == outer);
    // 一番外を選んでいる: クリックはそのまま、ダブルクリックで 1 つ中へ
    CHECK(click_target(s, c, outer, false) == outer);
    CHECK(click_target(s, c, outer, true) == inner);
    CHECK(click_target(s, c, inner, true) == c);
    // グループの中のもの (b) を選んでいる: 同じグループの中のものを選ぶ
    CHECK(click_target(s, c, b, false) == inner);
    // グループに入っていないもの
    CHECK(click_target(s, a, outer, false) == a);
    // 形の親 (グループでない) は子をそのまま選ぶ
    REQUIRE(set_parent_keep_world(s, outer, a, 0.0));
    CHECK(click_target(s, c, "", false) == outer);
}

TEST_CASE("グループの外接直方体: 中身の形を、グループの座標で囲む") {
    std::string a, b, c;
    Scene s = make_default_stage(Settings{});
    a = test::golden(s, add_shape(s, BasicShapeKind::Box));
    b = test::golden(s, add_shape(s, BasicShapeKind::Box));
    obj(s, a).transform.position = {-100.0f, 0.0f, 0.0f};
    obj(s, b).transform.position = {100.0f, 0.0f, 0.0f};
    const std::string ids[2] = {a, b};
    const std::string g = group_objects(s, ids, {0.0f, 0.0f, 0.0f}, 0.0);
    obj(s, g).transform.position = {0.0f, 50.0f, 0.0f};
    const text3d::Bounds unit{{-10.0f, -10.0f, -10.0f}, {10.0f, 10.0f, 10.0f}};
    const auto bounds_of = [&](const Object& o) -> const text3d::Bounds* { return is_group(o) ? nullptr : &unit; };
    const std::optional<text3d::Bounds> bb = subtree_bounds(s, obj(s, g), bounds_of);
    REQUIRE(bb);
    CHECK(bb->min.x == doctest::Approx(-110.0f));
    CHECK(bb->max.x == doctest::Approx(110.0f));
    CHECK(bb->min.y == doctest::Approx(-10.0f));
    // 隠した中身は入れない
    obj(s, b).visible = false;
    CHECK(subtree_bounds(s, obj(s, g), bounds_of)->max.x == doctest::Approx(-90.0f));
    // 空のグループ
    const std::string e = add_group(s);
    CHECK_FALSE(subtree_bounds(s, obj(s, e), bounds_of));
}

TEST_CASE("読み込み: 輪になった親子と無い親は外す (警告は出す)") {
    std::string a, b, c;
    Scene s = three(&a, &b, &c);
    obj(s, a).parent = c;
    obj(s, b).parent = a;
    obj(s, c).parent = b;  // a → c → b → a
    const std::string text = write_scene_compact(s);
    Scene back;
    const LoadResult r = parse_scene(text, back);
    REQUIRE(r.ok);
    CHECK_FALSE(r.warnings.empty());
    CHECK(validate(back).empty());
    CHECK(obj(back, c).parent.empty());  // 輪の中で並びが一番後ろ
    CHECK(obj(back, a).parent == c);
    obj(back, a).parent = "o999";
    CHECK(repair_parents(back).size() == 1);
    CHECK(obj(back, a).parent.empty());
}

TEST_CASE("一覧: オブジェクトの種類 (M2-14)") {
    Scene s;
    CHECK(object_kind(obj(s, add_shape(s, BasicShapeKind::Box))) == ObjectKind::Solid);
    CHECK(object_kind(obj(s, add_extrude(s, ProfileKind::Star))) == ObjectKind::Solid);
    CHECK(object_kind(obj(s, add_light(s, LightType::Spot))) == ObjectKind::Light);
    CHECK(object_kind(obj(s, add_camera(s, Camera{}, true))) == ObjectKind::Camera);
    CHECK(object_kind(obj(s, add_group(s))) == ObjectKind::Group);
    CHECK(object_kind(obj(s, add_boolean_group(s))) == ObjectKind::BooleanGroup);
}

TEST_CASE("一覧: 親子の線 (M2-14)") {
    // 0 グループ / 1 子 / 2 子のグループ / 3 孫 / 4 子 / 5 一番上
    const std::vector<int> depths = {0, 1, 1, 2, 1, 0};
    const std::vector<std::vector<TreeGuide>> g = tree_guides(depths);
    REQUIRE(g.size() == depths.size());
    CHECK(g[0].empty());
    REQUIRE(g[1].size() == 1);
    CHECK((g[1][0].ancestor == 0 && g[1][0].joins && g[1][0].continues));
    REQUIRE(g[2].size() == 1);
    CHECK((g[2][0].ancestor == 0 && g[2][0].joins && g[2][0].continues));
    // 孫: 外のグループの線は通り抜け、内のグループの線はここで終わる
    REQUIRE(g[3].size() == 2);
    CHECK((g[3][0].ancestor == 0 && !g[3][0].joins && g[3][0].continues));
    CHECK((g[3][1].ancestor == 2 && g[3][1].joins && !g[3][1].continues));
    // 最後の子
    REQUIRE(g[4].size() == 1);
    CHECK((g[4][0].ancestor == 0 && g[4][0].joins && !g[4][0].continues));
    CHECK(g[5].empty());
    // 外のグループの子が終わった後の孫には、外の線を出さない
    const std::vector<int> tail = {0, 1, 2, 2};
    const std::vector<std::vector<TreeGuide>> t = tree_guides(tail);
    REQUIRE(t[2].size() == 1);
    CHECK((t[2][0].ancestor == 1 && t[2][0].continues));
    REQUIRE(t[3].size() == 1);
    CHECK_FALSE(t[3][0].continues);
    CHECK(tree_guides({}).empty());
}

TEST_CASE("並べ替え: 前・後ろ・中へ、まとめて動かす (M2-15)") {
    Scene s;
    std::vector<std::string> id;
    for (int i = 0; i < 4; ++i) id.push_back(add_shape(s, BasicShapeKind::Box));
    const std::string group = add_group(s);
    obj(s, group).transform.position = {100.0f, 0.0f, 0.0f};
    const auto rows = [&] {
        std::vector<std::string> out;
        for (const TreeRow& r : tree_rows(s)) out.push_back(s.objects[r.index].id);
        return out;
    };
    using V = std::vector<std::string>;
    // 後ろの物を前へ / 前の物を後ろへ
    CHECK(move_objects(s, V{id[3]}, id[0], DropPlace::Before, 0.0));
    CHECK(rows() == V{id[3], id[0], id[1], id[2], group});
    CHECK(move_objects(s, V{id[3]}, id[1], DropPlace::After, 0.0));
    CHECK(rows() == V{id[0], id[1], id[3], id[2], group});
    // 同じ所へ: 何も変わらない
    CHECK_FALSE(move_objects(s, V{id[3]}, id[1], DropPlace::After, 0.0));
    CHECK_FALSE(move_objects(s, V{id[3]}, id[2], DropPlace::Before, 0.0));
    CHECK_FALSE(move_objects(s, V{id[3]}, id[3], DropPlace::Before, 0.0));
    CHECK_FALSE(move_objects(s, V{id[3]}, "o999", DropPlace::Before, 0.0));
    // グループの中へ 2 つ (渡す順ではなく今の並びの順)。見た目の場所はそのまま
    const text3d::Vec4 zero{0.0f, 0.0f, 0.0f, 1.0f};
    const text3d::Vec4 was = world_matrix(s, obj(s, id[2])) * zero;
    CHECK(move_objects(s, V{id[2], id[0]}, group, DropPlace::Into, 0.0));
    CHECK(rows() == V{id[1], id[3], group, id[0], id[2]});
    CHECK(obj(s, id[2]).parent == group);
    CHECK(obj(s, id[2]).transform.position.x == doctest::Approx(-100.0f));
    CHECK((world_matrix(s, obj(s, id[2])) * zero).x == doctest::Approx(was.x));
    // グループの中の物の前へ: 同じグループに入る
    CHECK(move_objects(s, V{id[1]}, id[0], DropPlace::Before, 0.0));
    CHECK(rows() == V{id[3], group, id[1], id[0], id[2]});
    CHECK(obj(s, id[1]).parent == group);
    // グループの前へ出す
    CHECK(move_objects(s, V{id[0]}, group, DropPlace::Before, 0.0));
    CHECK(rows() == V{id[3], id[0], group, id[1], id[2]});
    CHECK(obj(s, id[0]).parent.empty());
    // グループを自分の中身の前には動かせない。グループごと動かすと中身も付いてくる
    CHECK_FALSE(move_objects(s, V{group}, id[1], DropPlace::Before, 0.0));
    CHECK(move_objects(s, V{group, id[1]}, id[3], DropPlace::Before, 0.0));
    CHECK(rows() == V{group, id[1], id[2], id[3], id[0]});
    CHECK(validate(s).empty());
}

TEST_CASE("元に戻す: 親が変わる前のシーンの見た目を、変わった後のシーンで保つ値 (ダイアログの文字のため)") {
    std::string a, b, c;
    Scene before = three(&a, &b, &c);
    Scene grouped = before;
    const std::string ids[2] = {c, b};
    const std::string g = group_objects(grouped, ids, {40.0f, -30.0f, 10.0f}, 0.0);
    REQUIRE_FALSE(g.empty());
    // グループ化を元に戻す: グループの中の値 → グループの無いシーンの値 (グループ化の前の値に戻る)
    const std::optional<Transform> back = transform_keeping_world(grouped, before, c);
    REQUIRE(back);
    const Transform& orig = obj(before, c).transform;
    CHECK(back->position.x == doctest::Approx(orig.position.x).epsilon(1e-4));
    CHECK(back->position.y == doctest::Approx(orig.position.y).epsilon(1e-4));
    CHECK(back->rotation.z == doctest::Approx(orig.rotation.z).epsilon(1e-4));
    CHECK(back->scale.x == doctest::Approx(orig.scale.x).epsilon(1e-4));
    // やり直す: グループの無いシーンの値 → グループの中の値
    const std::optional<Transform> again = transform_keeping_world(before, grouped, c);
    REQUIRE(again);
    CHECK(again->position.x == doctest::Approx(obj(grouped, c).transform.position.x).epsilon(1e-4));
    CHECK_FALSE(transform_keeping_world(before, grouped, "o999"));
}
