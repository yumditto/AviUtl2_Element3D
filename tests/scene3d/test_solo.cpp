// M2-73 ソロ表示 (選んだ物だけを視点に出す) のテスト
#include <doctest.h>

#include <algorithm>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <vector>

#include "../test_helpers.hpp"
#include "scatter_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/light.hpp"
#include "scene3d/motes.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape_worker.hpp"
#include "scene3d/solo.hpp"
#include "scene3d/volume.hpp"

using namespace scatter_test;

namespace {

using Ids = std::vector<std::string>;

std::string box(Scene& s, Vec3 at = {}, const std::string& parent = {}) { return add(s, BasicShapeKind::Box, {100.0f, 100.0f, 100.0f}, at, parent); }

Solo solo_of(const Scene& s, const Ids& picked) {
    std::optional<Solo> solo = start_solo(s, picked);
    REQUIRE(solo);
    return *solo;
}

// 隠れている物の id
std::set<std::string> hidden_ids(const Solo& solo, const Scene& s) {
    const std::vector<char> hidden = solo_hidden(solo, s);
    REQUIRE(hidden.size() == s.objects.size());
    std::set<std::string> out;
    for (std::size_t i = 0; i < hidden.size(); ++i) {
        if (hidden[i]) out.insert(s.objects[i].id);
    }
    return out;
}

// 描く物の id
Ids drawn(const Scene& s) {
    Ids out;
    for (const FrameObject& f : frame_objects(s)) out.push_back(f.object->id);
    return out;
}

Scene shown_of(const Solo& solo, const Scene& s, double time = 0.0) {
    Scene shown = evaluate_frame(s, time);
    apply_solo(solo, shown);
    return shown;
}

using Set = std::set<std::string>;

}  // namespace

TEST_CASE("ソロ: 選んだ物とその子だけを出し、親の形・ほかの物は隠す。カメラとライトは残す") {
    Scene s = make_default_stage(Settings{});
    const std::size_t stage = s.objects.size();  // 初めからあるカメラ・ライト
    const std::string parent = box(s), picked = box(s, {200.0f, 0.0f, 0.0f}, parent), child = box(s, {0.0f, 100.0f, 0.0f}, picked),
                      brother = box(s, {}, parent), other = box(s);
    const std::string lamp = add_light(s, LightType::Point);
    const std::string smoke = add_volume(s, VolumePreset::Smoke), dust = add_motes(s, MotesPreset::Dust);
    REQUIRE(stage > 0);
    const Solo solo = solo_of(s, {picked});
    CHECK_FALSE(solo.lights);
    CHECK(hidden_ids(solo, s) == Set{parent, brother, other, smoke, dust});
    CHECK(drawn(shown_of(solo, s)) == Ids{picked, child});
    CHECK(solo_tops(solo, s) == Ids{picked});
    // 煙・浮遊物のソロ
    CHECK(hidden_ids(solo_of(s, {smoke}), s) == Set{parent, picked, child, brother, other, dust});
    CHECK(hidden_ids(solo_of(s, {dust}), s) == Set{parent, picked, child, brother, other, smoke});
    // 目を閉じた物は、ソロでも出ない
    object_of(s, child).visible = false;
    CHECK(drawn(shown_of(solo, s)) == Ids{picked});
}

TEST_CASE("ソロ: グループは中身を全部出す。中の 1 つだけを選んだら、グループの行は隠れにしない") {
    Scene s = make_default_stage(Settings{});
    const std::string group = add_group(s), a = box(s, {}, group), b = box(s, {}, group);
    const std::string empty = add_group(s), other = add_group(s), c = box(s, {}, other);
    CHECK(hidden_ids(solo_of(s, {group}), s) == Set{empty, other, c});
    CHECK(hidden_ids(solo_of(s, {a}), s) == Set{b, empty, other, c});
    // 散布のグループの中の 1 つだけでも、写しは同じ場所に出る
    REQUIRE_FALSE(add_scatter_step(object_of(s, group)).empty());
    object_of(s, group).deforms.back().scatter.count = 20.0f;
    const Scene shown = shown_of(solo_of(s, {a}), s);
    const std::vector<Mat4> before = Built(s).worlds(a), after = Built(shown).worlds(a);
    REQUIRE(before.size() == after.size());
    for (std::size_t i = 0; i < before.size(); ++i) CHECK(near_to(move(before[i], {1.0f, 2.0f, 3.0f}), move(after[i], {1.0f, 2.0f, 3.0f}), 0.0f));
}

TEST_CASE("ソロ: くり抜き・合体は、どれを選んでも相手を全部出す") {
    Scene s = make_default_stage(Settings{});
    const std::string a = box(s), b = add(s, BasicShapeKind::Sphere, {80.0f, 80.0f, 80.0f}, {60.0f, 0.0f, 0.0f}),
                      c = add(s, BasicShapeKind::Cylinder, {40.0f, 200.0f, 40.0f}), other = box(s);
    const std::string group = make_boolean_group(s, Ids{a, b, c}, BooleanOp::Subtract, {}, 0.0);
    REQUIRE_FALSE(group.empty());
    for (const std::string& id : {a, b, c, group}) CHECK(hidden_ids(solo_of(s, {id}), s) == Set{other});

    SUBCASE("形のモディファイアの段と、組み合わせの中の組み合わせ") {
        // 箱 host から group (上の組み合わせ) を抜く。host の子の nut はただの子
        const std::string host = add(s, BasicShapeKind::Box, {300.0f, 300.0f, 300.0f}), nut = box(s, {}, host);
        REQUIRE_FALSE(add_boolean_object(s, host, group, BooleanOp::Subtract, 0.0).empty());
        CHECK(hidden_ids(solo_of(s, {b}), s) == Set{other, nut});
        CHECK(hidden_ids(solo_of(s, {host}), s) == Set{other});
        CHECK(hidden_ids(solo_of(s, {nut}), s) == Set{host, group, a, b, c, other});
        // 残った面は、ソロにしても同じ
        const Scene shown = shown_of(solo_of(s, {c}), s);
        Built all(s), solo(shown);
        for (const std::string& id : {host, a, b, c}) {
            const auto x = all.shapes.get(*find_object(s, id)), y = solo.shapes.get(*find_object(shown, id));
            REQUIRE(x);
            REQUIRE(y);
            CHECK(x->mesh->triangle_count == y->mesh->triangle_count);
        }
    }
    SUBCASE("隠した相手・切った段も、組のうち (目を開けたら出る)") {
        object_of(s, b).visible = false;
        const Solo solo = solo_of(s, {a});
        CHECK(hidden_ids(solo, s) == Set{other});
        CHECK(drawn(shown_of(solo, s)) == Ids{a, c});
        object_of(s, b).visible = true;
        CHECK(drawn(shown_of(solo, s)) == Ids{a, b, c});
    }
    SUBCASE("普通のグループの中では、選んだ組だけ") {
        const std::string outside = add_group(s), inside = box(s, {}, outside);
        object_of(s, group).parent = outside;
        CHECK(hidden_ids(solo_of(s, {a}), s) == Set{other, inside});
    }
}

TEST_CASE("ソロ: 隠れた物の上に散らした写し・隠れた親の中の場所は変わらない") {
    Scene s = make_default_stage(Settings{});
    const std::string ground = add(s, BasicShapeKind::Box, {500.0f, 40.0f, 500.0f}, {0.0f, 100.0f, 0.0f});
    const std::string parent = box(s, {30.0f, -20.0f, 10.0f});
    object_of(s, parent).transform.rotation = {10.0f, 40.0f, 5.0f};
    const std::string grass = add(s, BasicShapeKind::Cone, {10.0f, 30.0f, 10.0f}, {}, parent);
    scatter_on(s, grass, ground, 60.0f);
    const Solo solo = solo_of(s, {grass});
    const Scene shown = shown_of(solo, s);
    CHECK(drawn(shown) == Ids{grass});
    const std::vector<Mat4> before = Built(s).worlds(grass), after = Built(shown).worlds(grass);
    REQUIRE(before.size() == 60);
    REQUIRE(after.size() == 60);
    for (std::size_t i = 0; i < before.size(); ++i) {
        CHECK(near_to(move(before[i], {}), move(after[i], {}), 0.0f));
        CHECK(near_to(move(before[i], {5.0f, 7.0f, 9.0f}), move(after[i], {5.0f, 7.0f, 9.0f}), 0.0f));
    }
}

TEST_CASE("ソロ: ライトだけなら、形は全部残して選んだライトだけで照らす") {
    Scene s = make_default_stage(Settings{});
    const std::string a = box(s), b = box(s);
    const std::string key = add_light(s, LightType::Point), fill = add_light(s, LightType::Spot), sky = add_light(s, LightType::Ambient);
    s.environment.preset = text3d::EnvPreset::Atmosphere;
    s.environment.atmosphere.sky.sun_elevation = 30.0f;
    const std::size_t all = resolve_lights(s).lights.size();
    REQUIRE(all >= 3);  // 太陽・キー・スポット
    REQUIRE(resolve_lights(s).sun);
    const std::string cam = active_camera_object(s)->id;
    const Solo solo = solo_of(s, {key, cam});  // カメラを一緒に選んでいてもよい
    CHECK(solo.lights);
    CHECK(solo_tops(solo, s) == Ids{key});
    const Set hidden = hidden_ids(solo, s);
    CHECK(hidden.contains(fill));
    CHECK(hidden.contains(sky));
    CHECK_FALSE(hidden.contains(key));
    const Scene shown = shown_of(solo, s);
    CHECK(drawn(shown) == Ids{a, b});
    const LightRig rig = resolve_lights(shown);
    REQUIRE(rig.lights.size() == 1);
    CHECK(rig.lights[0].type == LightType::Point);
    CHECK_FALSE(rig.sun);
    CHECK_FALSE(rig.fallback);
    CHECK(text3d::length(rig.ambient) == 0.0f);
    // 大気の空そのもの (映り込みと環境の光) は残す
    CHECK(shown.environment.uses_atmosphere());
    CHECK(shown.environment.sky() == s.environment.sky());

    // 選んだライトが消灯 (目を閉じる) でも、既定のキーライトに代わらない
    object_of(s, key).visible = false;
    const LightRig dark = resolve_lights(shown_of(solo, s));
    CHECK(dark.lights.empty());
    CHECK_FALSE(dark.fallback);
    object_of(s, key).visible = true;

    // ライトだけのグループでも同じ。形と一緒なら形のソロ (ライトは全部残す)
    const std::string rack = add_group(s);
    object_of(s, fill).parent = rack;
    const Solo racked = solo_of(s, {rack});
    CHECK(racked.lights);
    CHECK_FALSE(hidden_ids(racked, s).contains(fill));
    CHECK(hidden_ids(racked, s).contains(key));
    const Solo mixed = solo_of(s, {key, a});
    CHECK_FALSE(mixed.lights);
    CHECK(solo_tops(mixed, s) == Ids{a});
    CHECK(hidden_ids(mixed, s) == Set{b});
    CHECK(resolve_lights(shown_of(mixed, s)).lights.size() == all);
}

TEST_CASE("ソロ: 出す物が無ければ始めない") {
    Scene s = make_default_stage(Settings{});
    const std::string empty = add_group(s);
    CHECK_FALSE(start_solo(s, Ids{}));
    CHECK_FALSE(start_solo(s, Ids{"nothing"}));
    CHECK_FALSE(start_solo(s, Ids{empty}));
    CHECK_FALSE(start_solo(s, Ids{active_camera_object(s)->id}));
}

TEST_CASE("ソロ: 後から足した物はソロに加わる") {
    Scene s = make_default_stage(Settings{});
    const std::string a = box(s), b = box(s);
    Solo solo = solo_of(s, {a});
    CHECK(follow_solo(solo, s));
    CHECK(hidden_ids(solo, s) == Set{b});

    // 足す・複製・中に物のあるグループの複製
    const std::string added = box(s);
    CHECK(follow_solo(solo, s));
    CHECK(hidden_ids(solo, s) == Set{b});
    CHECK(solo_tops(solo, s) == Ids{a, added});
    const std::string group = add_group(s), inside = box(s, {}, group);
    CHECK(follow_solo(solo, s));
    const std::string copy = duplicate_object(s, b);
    CHECK(follow_solo(solo, s));
    CHECK(hidden_ids(solo, s) == Set{b});
    CHECK(solo_tops(solo, s) == Ids{a, added, group, copy});  // グループの中は数えない

    // 前からある物をまとめた新しいグループは、中身 (隠れている b) を出さない
    const std::string wrap = group_objects(s, Ids{a, b}, {}, 0.0);
    REQUIRE_FALSE(wrap.empty());
    CHECK(follow_solo(solo, s));
    CHECK(hidden_ids(solo, s) == Set{b});
    // まとめるのをやめても、子を外へ出しても変わらない
    ungroup(s, wrap, 0.0);
    ungroup(s, group, 0.0);
    CHECK(follow_solo(solo, s));
    CHECK(hidden_ids(solo, s) == Set{b});
    CHECK(find_object(s, inside));
    CHECK(find_object(s, added));
    CHECK(find_object(s, copy));

    // 新しいライトはいつもどおり照らす (形のソロ)
    const std::string lamp = add_light(s, LightType::Point);
    CHECK(follow_solo(solo, s));
    CHECK(hidden_ids(solo, s) == Set{b});
    CHECK(solo_tops(solo, s) == Ids{a, added, inside, copy});
    // ライトだけのソロでは、新しいライトも加わる
    Solo light = solo_of(s, {lamp});
    const std::string more = add_light(s, LightType::Spot);
    box(s);
    CHECK(follow_solo(light, s));
    CHECK_FALSE(hidden_ids(light, s).contains(more));
    CHECK(solo_tops(light, s) == Ids{lamp, more});
}

TEST_CASE("ソロ: 消して元に戻した物は、元と同じ。出す物が無くなれば終わる") {
    Scene s = make_default_stage(Settings{});
    const std::string a = box(s), b = box(s), c = box(s);
    const Scene before = s;
    Solo solo = solo_of(s, {a, b});
    REQUIRE(delete_object(s, a));
    REQUIRE(delete_object(s, c));
    CHECK(follow_solo(solo, s));
    CHECK(hidden_ids(solo, s).empty());
    s = before;  // 元に戻す
    CHECK(follow_solo(solo, s));
    CHECK(hidden_ids(solo, s) == Set{c});
    REQUIRE(delete_object(s, a));
    REQUIRE(delete_object(s, b));
    CHECK_FALSE(follow_solo(solo, s));
}

TEST_CASE("ソロ: 印は描く写しにだけ付き、シーンデータは 1 文字も変わらない") {
    Scene s = make_default_stage(Settings{});
    const std::string a = box(s), b = box(s);
    s.animation.push_back(Track{b + ".position", {Key{0.0, {0.0f, 0.0f, 0.0f}}, Key{1.0, {100.0f, 0.0f, 0.0f}}}});
    const std::string before = write_scene_compact(s);
    const Solo solo = solo_of(s, {a});
    Scene shown = shown_of(solo, s, 0.5);
    CHECK(write_scene_compact(s) == before);
    CHECK(drawn(shown) == Ids{a});
    CHECK(drawn(s) == Ids{a, b});
    // 印の付いた写しを書いても、付けない写しと同じ (保存する値ではない)
    CHECK(write_scene_compact(shown) == write_scene_compact(evaluate_frame(s, 0.5)));
    Scene back;
    REQUIRE(parse_scene(write_scene(shown), back).ok);
    CHECK(std::none_of(back.objects.begin(), back.objects.end(), [](const Object& o) { return o.solo_hidden; }));
}

TEST_CASE("ソロ: 視点のクリックでは、隠れた物の入っているグループを選ばない") {
    Scene s = make_default_stage(Settings{});
    const std::string outer = add_group(s), inner = add_group(s), a = box(s), b = box(s), c = box(s);
    object_of(s, inner).parent = object_of(s, c).parent = outer;
    object_of(s, a).parent = object_of(s, b).parent = inner;
    CHECK(click_target(s, a, "", false) == outer);
    CHECK(click_target(shown_of(solo_of(s, {inner}), s), a, "", false) == inner);  // c が隠れている
    CHECK(click_target(shown_of(solo_of(s, {a}), s), a, "", false) == a);
    CHECK(click_target(shown_of(solo_of(s, {outer}), s), a, "", false) == outer);
}

TEST_CASE("ソロ: 隠れた物はクリックに当たらない") {
    Scene s = make_default_stage(Settings{});
    const std::string back = box(s, {0.0f, 0.0f, 300.0f}), front = box(s);
    Built built(s);
    const auto mesh_of = [&](const Object& o) -> const text3d::TextMesh* { return built.shapes.get(*find_object(s, o.id))->mesh.get(); };
    const float w = 960.0f, h = 540.0f;
    const FrameCamera cam = make_frame_camera(active_camera(s), w, h, h);
    const auto at = [&](const Scene& scene) { return pick_object(scene, cam, w, h, w * 0.5f, h * 0.5f, mesh_of); };
    CHECK(at(s) == front);
    CHECK(at(shown_of(solo_of(s, {back}), s)) == back);  // 手前の隠れた箱を通り抜ける
    CHECK(at(shown_of(solo_of(s, {front}), s)) == front);
    object_of(s, back).transform.position.x = 5000.0f;
    CHECK(at(shown_of(solo_of(s, {back}), s)).empty());
}
