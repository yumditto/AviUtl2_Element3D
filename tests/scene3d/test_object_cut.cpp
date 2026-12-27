// M2-5 オブジェクトのカット: 出す範囲 (イン・アウト) と、今の時間で 2 つに分ける
#include <doctest.h>

#include <algorithm>

#include "camera_helpers.hpp"
#include "material_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/camera_object.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/light.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"

using namespace scene3d;

namespace {

bool drawn(const Scene& s, const std::string& id) {
    for (const FrameObject& f : frame_objects(s)) {
        if (f.object->id == id) return true;
    }
    return false;
}

Object& obj(Scene& s, const std::string& id) {
    for (Object& o : s.objects) {
        if (o.id == id) return o;
    }
    FAIL("no object " << id);
    return s.objects.front();
}

const Track* track_of(const Scene& s, const std::string& target) {
    for (const Track& t : s.animation) {
        if (t.target == target) return &t;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("カット: 出す範囲の外は描かない (子も・始めは含み終わりは含まない) (M2-5)") {
    Scene s = test::stage_without_camera();
    const std::string a = test::golden(s, add_shape(s, BasicShapeKind::Box));
    const std::string g = add_group(s);
    const std::string child = test::golden(s, add_shape(s, BasicShapeKind::Sphere));
    obj(s, child).parent = g;
    obj(s, a).time_in = 1.0f;
    obj(s, a).time_out = 2.0f;
    obj(s, g).time_out = 1.5f;
    CHECK_FALSE(drawn(evaluate(s, 0.5), a));
    CHECK(drawn(evaluate(s, 1.0), a));
    CHECK(drawn(evaluate(s, 1.99), a));
    CHECK_FALSE(drawn(evaluate(s, 2.0), a));
    CHECK(drawn(evaluate(s, 1.0), child));
    CHECK_FALSE(drawn(evaluate(s, 1.5), child));  // 親の範囲の外なら子も出ない
    // 終わりなし (既定)
    Object def;
    CHECK(object_in_range(def, 0.0));
    CHECK(object_in_range(def, 1.0e6));
    CHECK_FALSE(object_in_range(def, -1.0));
}

TEST_CASE("カット: 遅い時間でも、端ちょうどのフレームで切り替わる (M2-57b)") {
    // 出す範囲は float。32 秒より後ろでは丸めの誤差が 1 マイクロ秒を超え、端が 1 フレーム遅れることがあった
    for (const double fps : {24.0, 30000.0 / 1001.0, 30.0, 60.0}) {
        CAPTURE(fps);
        int wrong = 0;
        for (int frame = 1; frame < 3600 * 60; frame += frame < 6000 ? 1 : 97) {
            const double edge = frame / fps, before = (frame - 1) / fps;
            Object a, b;  // 同じ時間で分けた前と後ろ
            a.time_out = static_cast<float>(edge);
            b.time_in = static_cast<float>(edge);
            if (!object_in_range(a, before) || object_in_range(a, edge)) ++wrong;
            if (object_in_range(b, before) || !object_in_range(b, edge)) ++wrong;
        }
        CHECK(wrong == 0);
    }
    // 端ちょうどでは分けられない (長さの無い物を作らない)
    Scene s = test::stage_without_camera();
    const std::string a = test::golden(s, add_shape(s, BasicShapeKind::Box));
    int split = 0;
    for (int frame = 964; frame < 1100; ++frame) {
        obj(s, a).time_in = static_cast<float>(frame / 30.0);
        obj(s, a).time_out = static_cast<float>((frame + 1) / 30.0);
        if (!split_object(s, a, frame / 30.0).empty()) ++split;
        if (!split_object(s, a, (frame + 1) / 30.0).empty()) ++split;
    }
    CHECK(split == 0);
}

TEST_CASE("カット: 範囲の外のライトは照らさない・描画カメラが範囲の外なら範囲の中のカメラ (M2-5)") {
    Scene s = test::stage_without_camera();
    const std::string l1 = add_light(s, LightType::Point);
    const std::string l2 = add_light(s, LightType::Point);
    obj(s, l2).time_in = 1.0f;
    CHECK(resolve_lights(evaluate(s, 0.0)).lights.size() == 1u);
    CHECK(resolve_lights(evaluate(s, 1.0)).lights.size() == 2u);
    // カメラを切って切り替える: c1 は 1 秒まで、c2 は 1 秒から (描画カメラは c1)
    const std::string c1 = add_camera(s, Camera{}, true);
    Camera far;
    far.position = {0.0f, 0.0f, -3000.0f};
    const std::string c2 = add_camera(s, far, false);
    obj(s, c1).time_out = 1.0f;
    obj(s, c2).time_in = 1.0f;
    CHECK(active_camera_object(evaluate(s, 0.5))->id == c1);
    CHECK(active_camera_object(evaluate(s, 1.5))->id == c2);
    CHECK(active_camera(evaluate(s, 1.5))->position.z == doctest::Approx(-3000.0f));
    // どれも範囲の外なら描画カメラのまま
    obj(s, c2).time_out = 2.0f;
    CHECK(active_camera_object(evaluate(s, 3.0))->id == c1);
}

TEST_CASE("カット: 範囲はシーンデータに書いて読み戻せる (既定なら書かない)・画面の値を戻しても範囲の判定は残らない (M2-5)") {
    Scene s = test::stage_without_camera();
    const std::string a = test::golden(s, add_shape(s, BasicShapeKind::Box));
    const std::string b = test::golden(s, add_shape(s, BasicShapeKind::Box));
    std::string text = write_scene(s);
    CHECK(text.find("time_in") == std::string::npos);
    CHECK(text.find("time_out") == std::string::npos);
    obj(s, a).time_in = 0.5f;
    obj(s, a).time_out = 2.25f;
    text = write_scene(s);
    Scene back;
    REQUIRE(parse_scene(text, back).ok);
    CHECK(obj(back, a).time_in == 0.5f);
    CHECK(obj(back, a).time_out == 2.25f);
    CHECK(obj(back, b).time_out < 0.0f);
    // エディタ: その時間の値 (範囲の外) を戻しても、元のシーンには範囲の判定を残さない
    const Scene before = evaluate(s, 3.0);
    CHECK_FALSE(obj(const_cast<Scene&>(before), a).in_range);
    Scene after = before;
    obj(after, b).transform.position.x = 10.0f;
    const Scene result = apply_edit(s, before, after, 3.0, 0.01);
    for (const Object& o : result.objects) CHECK(o.in_range);
    CHECK(result.objects[1].transform.position.x == 10.0f);
}

TEST_CASE("カット: 今の時間で 2 つに分ける (前は今まで・後ろのコピーは今から・名前とキーは同じ) (M2-5)") {
    Scene s = test::stage_without_camera();
    const std::string a = test::golden(s, add_shape(s, BasicShapeKind::Box));
    obj(s, a).name = "箱";
    obj(s, a).time_out = 3.0f;
    s.animation.push_back(Track{a + ".position", {Key(0.0, {0.0f, 0.0f, 0.0f}), Key(2.0, {100.0f, 0.0f, 0.0f})}});
    const std::string b = split_object(s, a, 1.0);
    REQUIRE_FALSE(b.empty());
    REQUIRE(s.objects.size() == 2);
    CHECK(s.objects[1].id == b);  // すぐ後ろ
    CHECK(obj(s, a).time_out == 1.0f);
    CHECK(obj(s, b).time_in == 1.0f);
    CHECK(obj(s, b).time_out == 3.0f);
    CHECK(obj(s, b).name == "箱");
    CHECK(find_track(s, b + ".position"));
    // 見え方: 1 秒の前は元、後はコピーだけ。動きはつながる
    const Scene at = evaluate(s, 1.5);
    CHECK_FALSE(drawn(at, a));
    CHECK(drawn(at, b));
    CHECK(obj(const_cast<Scene&>(at), b).transform.position.x == doctest::Approx(75.0f));
    // 範囲の端・外・ダイアログの文字・無いものは分けない
    CHECK(split_object(s, a, 1.0).empty());
    CHECK(split_object(s, a, 0.0).empty());
    CHECK(split_object(s, b, 3.5).empty());
    CHECK(split_object(s, "nothing", 1.0).empty());
    add_dialog_text(s);
    CHECK(split_object(s, kTextObjectId, 1.0).empty());
    CHECK(validate(s).empty());
}

TEST_CASE("端のキー: 端と同じ時間のキーが端についていく・子も・ほかの時間と質感のキーはそのまま (12/22)") {
    Scene s = test::stage_without_camera();
    const std::string g = add_group(s);
    const std::string a = test::golden(s, add_shape(s, BasicShapeKind::Box));
    obj(s, a).parent = g;
    const float p0[3] = {0.0f, 0.0f, 0.0f}, p1[3] = {100.0f, 0.0f, 0.0f};
    set_key(s, a + ".position", 1.0, p0, 1e-6);
    set_key(s, a + ".position", 2.0, p1, 1e-6);
    set_key(s, g + ".rotation", 2.0, p1, 1e-6);
    const std::string m = obj(s, a).materials.front;
    set_key(s, m + ".base_color", 2.0, p0, 1e-6);
    const std::vector<std::string> ids{g};
    CHECK(move_edge_keys(s, ids, 2.0, 2.5, 1e-3) == 2);
    CHECK(track_of(s, a + ".position")->keys[0].t == doctest::Approx(1.0));
    CHECK(track_of(s, a + ".position")->keys[1].t == doctest::Approx(2.5));
    CHECK(track_of(s, g + ".rotation")->keys[0].t == doctest::Approx(2.5));
    CHECK(track_of(s, m + ".base_color")->keys[0].t == doctest::Approx(2.0));
    // 行き先にキーがあるトラックは動かさない
    CHECK(move_edge_keys(s, ids, 2.5, 1.0, 1e-3) == 1);  // rotation だけ (position は 1.0 にキーがある)
    CHECK(track_of(s, a + ".position")->keys[1].t == doctest::Approx(2.5));
    CHECK(track_of(s, g + ".rotation")->keys[0].t == doctest::Approx(1.0));
    // 内側へ縮めてほかのキーを越えたら、並びを直す
    const std::vector<std::string> only_a{a};
    CHECK(move_edge_keys(s, only_a, 2.5, 0.5, 1e-3) == 1);
    CHECK(track_of(s, a + ".position")->keys[0].t == doctest::Approx(0.5));
    CHECK(track_of(s, a + ".position")->keys[0].v[0] == doctest::Approx(100.0f));
    CHECK(track_of(s, a + ".position")->keys[1].t == doctest::Approx(1.0));
}

TEST_CASE("分割の端のキー: 両方の端に今の時間のキー・範囲の外のキーは消す・動きは変わらない (直線・ベジェ・反転・止める) (12/22)") {
    for (const int kind : {0, 1, 2, 3}) {
        CAPTURE(kind);
        Scene s = test::stage_without_camera();
        const std::string a = test::golden(s, add_shape(s, BasicShapeKind::Box));
        obj(s, a).time_out = 4.0f;
        Key k0(0.0, {0.0f, 0.0f, 0.0f});
        if (kind == 3) {
            k0.ease = Ease::Hold;
        } else if (kind >= 1) {
            k0.ease = Ease::Bezier;
            k0.bezier = {0.7f, 0.0f, 0.2f, 1.3f};
            k0.reverse = kind == 2;
        }
        s.animation.push_back(Track{a + ".position", {k0, Key(2.0, {100.0f, -50.0f, 0.0f}), Key(3.0, {40.0f, 0.0f, 0.0f})}});
        const Track before = *track_of(s, a + ".position");
        const std::string b = split_object(s, a, 0.7);
        REQUIRE_FALSE(b.empty());
        const Track& fa = *track_of(s, a + ".position");
        const Track& fb = *track_of(s, b + ".position");
        // 前: 0 と 0.7、後ろ: 0.7・2・3
        REQUIRE(fa.keys.size() == 2);
        CHECK(fa.keys.back().t == doctest::Approx(0.7));
        REQUIRE(fb.keys.size() == 3);
        CHECK(fb.keys.front().t == doctest::Approx(0.7));
        // 動きは分ける前と同じ (前は 0〜0.7、後ろは 0.7〜)
        std::vector<float> want, got;
        for (double t = 0.0; t <= 3.5; t += 0.05) {
            REQUIRE(sample_track(before, t, want));
            REQUIRE(sample_track(t < 0.7 ? fa : fb, t, got));
            for (std::size_t i = 0; i < 3; ++i) CHECK(got[i] == doctest::Approx(want[i]).epsilon(1e-3).scale(100.0));
        }
    }
}

TEST_CASE("分割の端のキー: キーの無い値には足さない・質感のキーは分けない・最後のキーの後でも値が続く (12/22)") {
    Scene s = test::stage_without_camera();
    const std::string a = test::golden(s, add_shape(s, BasicShapeKind::Box));
    const std::string m = obj(s, a).materials.front;
    s.animation.push_back(Track{a + ".rotation", {Key(0.0, {0.0f, 0.0f, 0.0f}), Key(1.0, {0.0f, 90.0f, 0.0f})}});
    s.animation.push_back(Track{m + ".metallic", {Key(0.0, {0.0f}), Key(3.0, {1.0f})}});
    const std::string b = split_object(s, a, 2.0);
    REQUIRE_FALSE(b.empty());
    CHECK_FALSE(find_track(s, a + ".position"));
    CHECK_FALSE(find_track(s, b + ".position"));
    // 前: 0・1・2 (2 は 90 のまま)、後ろ: 2 だけ
    const Track& fa = *track_of(s, a + ".rotation");
    const Track& fb = *track_of(s, b + ".rotation");
    REQUIRE(fa.keys.size() == 3);
    CHECK(fa.keys[2].v[1] == doctest::Approx(90.0f));
    REQUIRE(fb.keys.size() == 1);
    CHECK(fb.keys[0].t == doctest::Approx(2.0));
    CHECK(fb.keys[0].v[1] == doctest::Approx(90.0f));
    CHECK(track_of(s, m + ".metallic")->keys.size() == 2);
}

TEST_CASE("ずらす: 出す範囲とキーをまとめて動かす・子も一緒・質感のキーは動かさない (12/22)") {
    Scene s = test::stage_without_camera();
    const std::string g = add_group(s);
    const std::string a = test::golden(s, add_shape(s, BasicShapeKind::Box));
    obj(s, a).parent = g;
    obj(s, g).time_in = 1.0f;
    obj(s, g).time_out = 3.0f;
    const float p0[3] = {0.0f, 0.0f, 0.0f}, p1[3] = {100.0f, 0.0f, 0.0f};
    set_key(s, g + ".position", 1.0, p0, 1e-6);
    set_key(s, a + ".position", 1.5, p0, 1e-6);
    set_key(s, a + ".position", 2.5, p1, 1e-6);
    const std::string m = obj(s, a).materials.front;
    const float c[3] = {1.0f, 0.0f, 0.0f};
    set_key(s, m + ".base_color", 2.0, c, 1e-6);

    const std::vector<std::string> ids{g};
    CHECK(slide_objects(s, ids, 0.5) == doctest::Approx(0.5));
    CHECK(obj(s, g).time_in == doctest::Approx(1.5f));
    CHECK(obj(s, g).time_out == doctest::Approx(3.5f));
    CHECK(obj(s, a).time_in == doctest::Approx(0.5f));  // 子の始め (0) も同じだけ
    CHECK(obj(s, a).time_out < 0.0f);                   // 終わりなしはそのまま
    CHECK(track_of(s, g + ".position")->keys[0].t == doctest::Approx(1.5));
    CHECK(track_of(s, a + ".position")->keys[0].t == doctest::Approx(2.0));
    CHECK(track_of(s, a + ".position")->keys[1].t == doctest::Approx(3.0));
    CHECK(track_of(s, m + ".base_color")->keys[0].t == doctest::Approx(2.0));  // 質感のキーは動かさない

    // 前へ: 始めが 0 より前にならないよう縮める (子の始め 0.5 が先に 0 になる)
    CHECK(slide_objects(s, ids, -2.0) == doctest::Approx(-0.5));
    CHECK(obj(s, g).time_in == doctest::Approx(1.0f));
    CHECK(obj(s, a).time_in == doctest::Approx(0.0f));
    CHECK(track_of(s, a + ".position")->keys[0].t == doctest::Approx(1.5));
    // もう前へは動かない
    CHECK(slide_objects(s, ids, -1.0) == 0.0);
}

TEST_CASE("ずらす: 3Dテキスト・無い id は動かさない。ほかのオブジェクトのキーはそのまま (12/22)") {
    Scene s = test::stage_without_camera();
    const std::string a = test::golden(s, add_shape(s, BasicShapeKind::Box));
    const std::string b = test::golden(s, add_shape(s, BasicShapeKind::Sphere));
    const float p0[3] = {0.0f, 0.0f, 0.0f};
    set_key(s, b + ".position", 1.0, p0, 1e-6);
    const std::vector<std::string> none{std::string(kTextObjectId), "nothing"};
    CHECK(slide_objects(s, none, 1.0) == 0.0);
    const std::vector<std::string> ids{a};
    CHECK(slide_objects(s, ids, 1.0) == doctest::Approx(1.0));
    CHECK(obj(s, a).time_in == doctest::Approx(1.0f));
    CHECK(obj(s, b).time_in == 0.0f);
    CHECK(track_of(s, b + ".position")->keys[0].t == doctest::Approx(1.0));
}
