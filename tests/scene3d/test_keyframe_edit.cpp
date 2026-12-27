#include <doctest.h>

#include <array>
#include <vector>

#include "scene3d/keyframe_edit.hpp"

using namespace scene3d;

namespace {
constexpr double kTol = 1.0 / 120.0;  // 60fps の半フレーム

Scene stage() {
    Scene s = make_default_stage(Settings{});
    return s;
}
}  // namespace

// 最初のカメラのオブジェクト (M2-1)
template <typename S>
auto& camera0(S& s) {
    for (auto& o : s.objects) {
        if (o.type == ObjectType::Camera) return o;
    }
    return s.objects.front();
}
Object camera0(Scene&& s) { return camera0(s); }

TEST_CASE("キー編集: 動かせるプロパティの一覧はどれも find_property で引ける") {
    Scene s = stage();
    Object l;
    l.id = "l1";
    l.type = ObjectType::Light;
    s.objects.push_back(l);
    const std::vector<std::string> all = list_properties(s);
    CHECK(all.size() >= 2 + 9 + 5 + 5);
    for (const std::string& t : all) {
        CAPTURE(t);
        CHECK(property_info(s, t).dims > 0);
    }
    CHECK(property_info(s, "effects.bloom.intensity").dims == 1);
    CHECK(property_info(s, "effects.nothing").dims == 0);
}

TEST_CASE("キー編集: キーを置く・置き換える・消す") {
    Scene s = stage();
    const std::string cam = camera0(s).id + ".fov";
    const float a[] = {40.0f};
    const float b[] = {20.0f};
    CHECK(set_key(s, cam, 1.0, a, kTol) == 0);
    CHECK(set_key(s, cam, 0.0, b, kTol) == 0);  // 前に足すと番号 0
    REQUIRE(find_track(s, cam));
    CHECK(find_track(s, cam)->keys.size() == 2);
    CHECK(find_track(s, cam)->keys[1].t == 1.0);
    // 半フレーム以内なら置き換え
    const float c[] = {30.0f};
    CHECK(set_key(s, cam, 1.0 + kTol * 0.5, c, kTol) == 1);
    CHECK(find_track(s, cam)->keys.size() == 2);
    CHECK(find_track(s, cam)->keys[1].v[0] == 30.0f);
    // 値の数が違えば置かない
    const float v3[] = {1.0f, 2.0f, 3.0f};
    CHECK(set_key(s, cam, 2.0, v3, kTol) == -1);
    // 消す: 最後のキーはその値を元の値にしてトラックごと消える
    CHECK(remove_key(s, cam, 0));
    CHECK(remove_key(s, cam, 0));
    CHECK_FALSE(find_track(s, cam));
    CHECK(camera0(s).camera.fov == 30.0f);
}

TEST_CASE("キー編集: 新しいキーのイージングは前のキーと同じ") {
    Scene s = stage();
    const std::string t = "environment.rotation";
    const float a[] = {0.0f};
    set_key(s, t, 0.0, a, kTol);
    find_track(s, t)->keys[0].ease = Ease::OutCubic;
    set_key(s, t, 2.0, a, kTol);
    CHECK(find_track(s, t)->keys[1].ease == Ease::OutCubic);
    // 反転・Elastic・Bounce・ベジェ曲線の形も全部同じ (M2-57b)
    Key& first = find_track(s, t)->keys[0];
    first.ease = Ease::Elastic;
    first.reverse = true;
    first.elastic = {0.3f, 0.7f, 1.1f};
    first.bounce = {0.4f, 0.6f};
    first.bezier = {0.1f, 0.2f, 0.3f, 0.9f};
    first.curve = {CurvePoint{0.5f, 0.7f, 0.4f, 0.6f, 0.6f, 0.8f, true}};
    const float b[] = {5.0f};
    const int added = set_key(s, t, 0.5, b, kTol);
    REQUIRE(added == 1);
    const Key& k = find_track(s, t)->keys[1];
    CHECK(k.t == 0.5);
    CHECK(k.v == std::vector<float>{5.0f});
    CHECK(k.ease == Ease::Elastic);
    CHECK(k.reverse);
    CHECK(k.elastic.peak == 0.3f);
    CHECK(k.elastic.decay == 0.7f);
    CHECK(k.elastic.amplitude == 1.1f);
    CHECK(k.bounce.x == 0.4f);
    CHECK(k.bounce.y == 0.6f);
    CHECK(k.bezier == std::array<float, 4>{0.1f, 0.2f, 0.3f, 0.9f});
    REQUIRE(k.curve.size() == 1);
    CHECK(k.curve[0].split);
    remove_key(s, t, 1);
    // 「止める」も同じ: 止めている途中にキーを足しても、その後ろが勝手に動き出さない (M2-57)
    find_track(s, t)->keys[0].ease = Ease::Hold;
    set_key(s, t, 1.0, a, kTol);
    CHECK(find_track(s, t)->keys[1].ease == Ease::Hold);
}

TEST_CASE("キー編集: キーを動かすと並び直し、重なったキーは消える") {
    Scene s = stage();
    const std::string t = "effects.exposure";
    for (int i = 0; i < 3; ++i) {
        const float v[] = {static_cast<float>(i)};
        set_key(s, t, static_cast<double>(i), v, kTol);
    }
    CHECK(move_key(s, t, 0, 1.5, kTol) == 1);
    CHECK(find_track(s, t)->keys[1].v[0] == 0.0f);
    CHECK(move_key(s, t, 1, 2.0, kTol) == 1);  // 2 秒のキーに重ねる
    REQUIRE(find_track(s, t)->keys.size() == 2);
    CHECK(find_track(s, t)->keys[1].v[0] == 0.0f);
    CHECK(move_key(s, t, 0, -3.0, kTol) == 0);  // 0 秒より前には行かない
    CHECK(find_track(s, t)->keys[0].t == 0.0);
}

TEST_CASE("キー編集: 前・次のキー") {
    Scene s = stage();
    const float v[] = {1.0f};
    set_key(s, "effects.exposure", 1.0, v, kTol);
    set_key(s, "environment.intensity", 3.0, v, kTol);
    CHECK(next_key_time(s, 1.0, kTol) == 3.0);
    CHECK(previous_key_time(s, 1.0, kTol) == std::nullopt);
    CHECK(previous_key_time(s, 2.0, kTol) == 1.0);
    CHECK(next_key_time(s, 3.0, kTol) == std::nullopt);
}

TEST_CASE("キー編集: 画面の編集を取り込む") {
    Scene base = stage();
    const std::string cam = camera0(base).id;
    // fov は 0 秒 20 → 2 秒 60 で動く
    const float f0[] = {20.0f}, f1[] = {60.0f};
    set_key(base, cam + ".fov", 0.0, f0, kTol);
    set_key(base, cam + ".fov", 2.0, f1, kTol);
    const double time = 1.0;
    const Scene before = evaluate(base, time);
    CHECK(camera0(before).camera.fov == doctest::Approx(40.0f));

    SUBCASE("アニメしている値を変えると、その時間にキーが足される") {
        Scene after = before;
        camera0(after).camera.fov = 50.0f;
        const Scene r = apply_edit(base, before, after, time, kTol);
        REQUIRE(find_track(r, cam + ".fov"));
        CHECK(find_track(r, cam + ".fov")->keys.size() == 3);
        CHECK(camera0(evaluate(r, time)).camera.fov == doctest::Approx(50.0f));
        CHECK(camera0(r).camera.fov == camera0(base).camera.fov);  // 元の値はそのまま
    }
    SUBCASE("アニメしていない値は元の値が変わり、アニメの値は元のまま") {
        Scene after = before;
        camera0(after).transform.position.x = 123.0f;
        camera0(after).name = "新しい名前";
        const Scene r = apply_edit(base, before, after, time, kTol);
        CHECK(camera0(r).transform.position.x == 123.0f);
        CHECK(camera0(r).name == "新しい名前");
        CHECK(find_track(r, cam + ".fov")->keys.size() == 2);
        CHECK(camera0(r).camera.fov == camera0(base).camera.fov);
    }
    SUBCASE("コントロールに結び付いた成分は画面の値を取り込まない") {
        Control c;
        c.id = "k1";
        c.bindings.push_back(ControlBinding{"environment.rotation", 0, 1.0f, 0.0f});
        base.controls.push_back(c);
        const float controls[] = {90.0f};
        const Scene b2 = evaluate(base, time, controls);
        CHECK(b2.environment.rotation == 90.0f);
        Scene after = b2;
        after.environment.intensity = 2.0f;
        const Scene r = apply_edit(base, b2, after, time, kTol);
        CHECK(r.environment.rotation == base.environment.rotation);
        CHECK(r.environment.intensity == 2.0f);
    }
    SUBCASE("カメラを消すと、そのトラックも消える") {
        Scene after = before;
        std::erase_if(after.objects, [](const Object& o) { return o.type == ObjectType::Camera; });
        const Scene r = apply_edit(base, before, after, time, kTol);
        CHECK(r.animation.empty());
    }
}

TEST_CASE("キー編集: シーン時間からオブジェクトの時間へ") {
    // 経過時間: シーン時間 = 1 + ot × 2
    CHECK(*object_time_for_scene_time(TimeMode::Elapsed, 5.0, 1.0, 200.0, 0.0, 0.0) == doctest::Approx(2.0));
    CHECK_FALSE(object_time_for_scene_time(TimeMode::Elapsed, 0.5, 1.0, 100.0, 0.0, 0.0).has_value());
    CHECK_FALSE(object_time_for_scene_time(TimeMode::Direct, 1.0, 0.0, 100.0, 0.0, 0.0).has_value());
    CHECK_FALSE(object_time_for_scene_time(TimeMode::Elapsed, 1.0, 0.0, 0.0, 0.0, 0.0).has_value());
    // 繰り返し (長さ 4 秒): 今 9 秒の所にいれば、シーン時間 2 秒は 10 秒 (3 周目)
    CHECK(*object_time_for_scene_time(TimeMode::Loop, 2.0, 0.0, 100.0, 4.0, 9.0) == doctest::Approx(10.0));
    CHECK(*object_time_for_scene_time(TimeMode::Loop, 2.0, 0.0, 100.0, 4.0, 0.0) == doctest::Approx(2.0));
    // 逆にたどって元に戻る
    for (const TimeMode m : {TimeMode::Elapsed, TimeMode::Loop}) {
        const double ot = *object_time_for_scene_time(m, 3.25, 0.5, 150.0, 4.0, 7.0);
        CHECK(scene_time(m, ot, 0.5, 150.0, 0.0, 4.0) == doctest::Approx(3.25));
    }
}
