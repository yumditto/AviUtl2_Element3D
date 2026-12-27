#include <doctest.h>

#include <cmath>
#include <string>
#include <vector>

#include "scene3d/animation.hpp"

using namespace scene3d;

TEST_CASE("アニメ: どのイージングも 0 で始まり 1 で終わる") {
    const std::array<float, 4> bez{0.25f, 0.1f, 0.25f, 1.0f};
    for (int i = 0; i < static_cast<int>(Ease::Count); ++i) {
        const Ease e = static_cast<Ease>(i);
        const std::string name(ease_name(e));  // MSVC の doctest は string_view を表示できない
        CAPTURE(name);
        CHECK(apply_ease(e, 0.0f, bez) == doctest::Approx(0.0f).epsilon(1e-5));
        CHECK(apply_ease(e, 1.0f, bez) == doctest::Approx(1.0f).epsilon(1e-5));
        // 範囲外は収める
        CHECK(apply_ease(e, -1.0f, bez) == doctest::Approx(0.0f).epsilon(1e-5));
        CHECK(apply_ease(e, 2.0f, bez) == doctest::Approx(1.0f).epsilon(1e-5));
        CHECK(ease_from_name(ease_name(e)) == e);
    }
    CHECK_FALSE(ease_from_name("wobble").has_value());
}

TEST_CASE("アニメ: イージングの途中の値") {
    const std::array<float, 4> bez{};
    CHECK(apply_ease(Ease::Linear, 0.3f, bez) == doctest::Approx(0.3f));
    CHECK(apply_ease(Ease::Hold, 0.99f, bez) == 0.0f);
    CHECK(apply_ease(Ease::InQuad, 0.5f, bez) == doctest::Approx(0.25f));
    CHECK(apply_ease(Ease::OutQuad, 0.5f, bez) == doctest::Approx(0.75f));
    CHECK(apply_ease(Ease::InOutCubic, 0.5f, bez) == doctest::Approx(0.5f));
    CHECK(apply_ease(Ease::OutCubic, 0.5f, bez) == doctest::Approx(0.875f));
    CHECK(apply_ease(Ease::InOutSine, 0.25f, bez) == doctest::Approx(0.1464466f));
    CHECK(apply_ease(Ease::InBack, 0.3f, bez) < 0.0f);   // 一度戻ってから進む
    CHECK(apply_ease(Ease::OutBack, 0.7f, bez) > 1.0f);  // 行き過ぎてから戻る
}

TEST_CASE("アニメ: ベジェ曲線") {
    // (0,0,1,1) は直線
    for (float t = 0.0f; t <= 1.0f; t += 0.125f) CHECK(cubic_bezier(0.0f, 0.0f, 1.0f, 1.0f, t) == doctest::Approx(t).epsilon(1e-4));
    // CSS の ease (0.25, 0.1, 0.25, 1) の 0.5 は約 0.8024
    CHECK(cubic_bezier(0.25f, 0.1f, 0.25f, 1.0f, 0.5f) == doctest::Approx(0.8024f).epsilon(1e-3));
    // 急な曲線でも単調に増える
    float prev = -1.0f;
    for (int i = 0; i <= 100; ++i) {
        const float y = cubic_bezier(0.9f, 0.0f, 0.1f, 1.0f, static_cast<float>(i) / 100.0f);
        CHECK(y >= prev - 1e-5f);
        prev = y;
    }
    const std::array<float, 4> b{0.42f, 0.0f, 0.58f, 1.0f};
    CHECK(apply_ease(Ease::Bezier, 0.5f, b) == doctest::Approx(0.5f).epsilon(1e-3));
}

TEST_CASE("アニメ: トラックの値") {
    Track t;
    t.target = "c1.position";
    t.keys.push_back(Key{1.0, {0.0f, 10.0f, -1400.0f}, Ease::Linear, {}, {}});
    t.keys.push_back(Key{2.0, {100.0f, 10.0f, -1000.0f}, Ease::Hold, {}, {}});
    t.keys.push_back(Key{3.0, {200.0f, 20.0f, -500.0f}, Ease::Linear, {}, {}});
    std::vector<float> v;
    REQUIRE(sample_track(t, 0.0, v));  // 最初より前
    CHECK(v == std::vector<float>{0.0f, 10.0f, -1400.0f});
    REQUIRE(sample_track(t, 1.5, v));
    CHECK(v[0] == doctest::Approx(50.0f));
    CHECK(v[2] == doctest::Approx(-1200.0f));
    REQUIRE(sample_track(t, 2.0, v));  // ちょうどキー
    CHECK(v[0] == doctest::Approx(100.0f));
    REQUIRE(sample_track(t, 2.9, v));  // Hold: 次のキーまで変えない
    CHECK(v[0] == doctest::Approx(100.0f));
    REQUIRE(sample_track(t, 9.0, v));  // 最後より後
    CHECK(v[0] == doctest::Approx(200.0f));
    REQUIRE(sample_track(t, std::nan(""), v));
    CHECK(v[0] == 0.0f);
    CHECK_FALSE(sample_track(Track{}, 0.0, v));
}

TEST_CASE("アニメ: 「止める」は次のキーの時間ちょうどで切り替わる (M2-57)") {
    // キーの時間はエディタがフレームに合わせた値 (round(t × fps) / fps)、描く時間はフレーム番号から計算した値。
    // 丸めの誤差で描く時間がわずかに手前になっても、そのフレームで切り替わる
    for (const double fps : {24.0, 30000.0 / 1001.0, 30.0, 60.0}) {
        for (const double offset : {0.0, 0.5, 1.0}) {
            CAPTURE(fps);
            CAPTURE(offset);
            int wrong = 0;
            for (int frame = 2; frame < 1200; ++frame) {
                const auto time_of = [&](int f) { return offset + static_cast<double>(f) / fps * 100.0 / 100.0; };
                const auto key_time = [&](int f) { return std::round(time_of(f) * fps) / fps; };
                if (std::abs(key_time(frame) - time_of(frame)) > 1e-9) continue;  // フレームに乗らないずらし
                Track t;
                t.keys.push_back(Key{key_time(0), {1.0f}, Ease::Hold});
                t.keys.push_back(Key{key_time(frame), {2.0f}, Ease::Hold});
                t.keys.push_back(Key{key_time(frame) + 100.0, {3.0f}});
                std::vector<float> v;
                sample_track(t, time_of(frame - 1), v);
                if (v[0] != 1.0f) ++wrong;  // 1 つ前のフレームはまだ前の値
                sample_track(t, time_of(frame), v);
                if (v[0] != 2.0f) ++wrong;  // ちょうどのフレームで次の値
            }
            CHECK(wrong == 0);
        }
    }
    // 途中の値は出ない。最後のキーが「止める」の区間の終わりでも同じ
    Track t;
    t.keys.push_back(Key{0.0, {10.0f, -5.0f}, Ease::Hold});
    t.keys.push_back(Key{1.0, {20.0f, 5.0f}});
    std::vector<float> v;
    for (const double at : {0.0, 0.25, 0.5, 0.999, 1.0 - 2e-6}) {
        CAPTURE(at);
        REQUIRE(sample_track(t, at, v));
        CHECK(v == std::vector<float>{10.0f, -5.0f});
    }
    for (const double at : {1.0 - 1e-9, 1.0, 1.5}) {
        CAPTURE(at);
        REQUIRE(sample_track(t, at, v));
        CHECK(v == std::vector<float>{20.0f, 5.0f});
    }
    // 反転が付いていても同じ (「止める」に反転は無い)
    t.keys[0].reverse = true;
    REQUIRE(sample_track(t, 0.5, v));
    CHECK(v[0] == 10.0f);
    // 速さの値を足すとき (霧・煙の流れ): 1 秒まで 10、そこから 20
    std::vector<double> sum;
    REQUIRE(integrate_track(t, 3.0, sum));
    CHECK(sum[0] == doctest::Approx(10.0 + 20.0 * 2.0));
}

TEST_CASE("アニメ: 「止める」はどの順番で計算しても同じ (M2-57)") {
    Scene s;
    s.animation.push_back(Track{"environment.rotation", {Key{0.0, {0.0f}, Ease::Hold}, Key{1.0, {100.0f}, Ease::Linear},
                                                         Key{2.0, {200.0f}, Ease::Hold}, Key{3.0, {300.0f}}}});
    const auto value_at = [&](int frame) { return evaluate(s, frame / 30.0).environment.rotation; };
    std::vector<float> forward(120), backward(120), jumps(120);
    for (int f = 0; f < 120; ++f) forward[static_cast<std::size_t>(f)] = value_at(f);
    for (int f = 119; f >= 0; --f) backward[static_cast<std::size_t>(f)] = value_at(f);
    for (int i = 0; i < 120; ++i) jumps[static_cast<std::size_t>(i * 37 % 120)] = value_at(i * 37 % 120);
    CHECK(forward == backward);
    CHECK(forward == jumps);
    CHECK(forward[29] == 0.0f);
    CHECK(forward[30] == 100.0f);
    CHECK(forward[45] == doctest::Approx(150.0f));
    CHECK(forward[89] == 200.0f);
    CHECK(forward[90] == 300.0f);
}

namespace {
Scene animated_scene() {
    Scene s = make_default_scene(Settings{});
    {
        Border b;
        b.width = 10.0f;
        s.objects[0].borders.push_back(b);
    }
    s.animation.push_back(Track{"c1.position", {Key{0.0, {0.0f, 0.0f, -1400.0f}, Ease::Linear, {}, {}},
                                                Key{2.0, {0.0f, 0.0f, -1000.0f}, Ease::Linear, {}, {}}}});
    s.animation.push_back(Track{"o1.rotation", {Key{0.0, {0.0f, 0.0f, 0.0f}, Ease::Linear, {}, {}},
                                                Key{1.0, {0.0f, 90.0f, 0.0f}, Ease::Linear, {}, {}}}});
    Control c;
    c.id = "k1";
    c.default_value = 50.0f;
    c.min = 0.0f;
    c.max = 100.0f;
    c.bindings.push_back(ControlBinding{"o1.rotation", 2, 3.6f, 0.0f});  // 0〜100 → Z 軸 0〜360 度
    c.bindings.push_back(ControlBinding{"environment.intensity", 0, 0.01f, 0.5f});
    s.controls.push_back(c);
    return s;
}
}  // namespace

TEST_CASE("アニメ: その瞬間のシーン") {
    const Scene base = animated_scene();
    REQUIRE(validate(base).empty());
    EvaluateReport rep;
    const float ctl[] = {25.0f};
    const Scene s = evaluate(base, 1.0, ctl, &rep);
    CHECK(rep.unknown_targets == 0);
    CHECK_FALSE(rep.shape_animated);
    CHECK(find_object(s, "c1")->transform.position.z == doctest::Approx(-1200.0f));
    CHECK(s.objects[0].transform.rotation.y == doctest::Approx(90.0f));
    CHECK(s.objects[0].transform.rotation.z == doctest::Approx(90.0f));  // コントロール 25 × 3.6
    CHECK(s.environment.intensity == doctest::Approx(0.75f));
    // 元のシーンは変えない
    CHECK(find_object(base, "c1")->transform.position.z == -1000.0f);

    // コントロールを渡さなければ既定値、範囲外は収める
    CHECK(evaluate(base, 0.0).objects[0].transform.rotation.z == doctest::Approx(180.0f));
    const float over[] = {1000.0f};
    CHECK(evaluate(base, 0.0, over).objects[0].transform.rotation.z == doctest::Approx(360.0f));
    const float nan_ctl[] = {std::nanf("")};
    CHECK(evaluate(base, 0.0, nan_ctl).objects[0].transform.rotation.z == doctest::Approx(180.0f));
}

TEST_CASE("アニメ: 形が変わるプロパティと無い行き先") {
    Scene base = animated_scene();
    base.animation.push_back(Track{"o1.borders.0.width", {Key{0.0, {10.0f}, Ease::Linear, {}, {}},
                                                          Key{1.0, {20.0f}, Ease::Linear, {}, {}}}});
    base.animation.push_back(Track{"o1.nothing", {Key{0.0, {1.0f}, Ease::Linear, {}, {}}}});
    base.animation.push_back(Track{"zz.position", {Key{0.0, {1.0f, 1.0f, 1.0f}, Ease::Linear, {}, {}}}});
    EvaluateReport rep;
    Scene s = evaluate(base, 0.0, {}, &rep);
    CHECK(rep.unknown_targets == 2);
    CHECK_FALSE(rep.shape_animated);  // 0 秒では元の値と同じ
    s = evaluate(base, 0.5, {}, &rep);
    CHECK(rep.shape_animated);
    CHECK(s.objects[0].borders[0].width == doctest::Approx(15.0f));
}

TEST_CASE("アニメ: プロパティの一覧") {
    const Scene s = animated_scene();
    CHECK(property_info(s, "o1.position").dims == 3);
    CHECK_FALSE(property_info(s, "o1.position").affects_shape);
    CHECK(property_info(s, "o1.text.size").affects_shape);
    CHECK(property_info(s, "o1.bevel.width").affects_shape);
    CHECK(property_info(s, "o1.borders.0.width").dims == 1);
    CHECK(property_info(s, "o1.borders.1.width").dims == 0);  // 縁は 1 本だけ
    CHECK(property_info(s, "o1.borders.x.width").dims == 0);
    CHECK(property_info(s, "c1.fov").dims == 1);
    CHECK(property_info(s, "m1.base_color").dims == 3);
    CHECK(property_info(s, "environment.rotation").dims == 1);
    CHECK(property_info(s, "environment.tilt_x").dims == 1);
    CHECK(property_info(s, "environment.color").dims == 3);
    CHECK(property_info(s, "c1").dims == 0);
    CHECK(property_info(s, ".fov").dims == 0);
    CHECK(property_info(s, "").dims == 0);
}

TEST_CASE("アニメ: 本体の時間からシーン時間へ") {
    CHECK(scene_time(TimeMode::Elapsed, 2.0, 0.5, 100.0, 0.0, 5.0) == doctest::Approx(2.5));
    CHECK(scene_time(TimeMode::Elapsed, 2.0, 0.0, 50.0, 0.0, 5.0) == doctest::Approx(1.0));
    CHECK(scene_time(TimeMode::Elapsed, 8.0, 0.0, 100.0, 0.0, 5.0) == doctest::Approx(8.0));  // 止めない
    CHECK(scene_time(TimeMode::Direct, 2.0, 0.5, 100.0, 3.25, 5.0) == doctest::Approx(3.25));
    CHECK(scene_time(TimeMode::Loop, 7.0, 0.0, 100.0, 0.0, 5.0) == doctest::Approx(2.0));
    CHECK(scene_time(TimeMode::Loop, 1.0, 0.0, -100.0, 0.0, 5.0) == doctest::Approx(4.0));  // 逆再生も 0〜長さ
    CHECK(scene_time(TimeMode::Loop, 7.0, 0.0, 100.0, 0.0, 0.0) == doctest::Approx(7.0));
    CHECK(scene_time(TimeMode::Elapsed, std::nan(""), 0.0, 100.0, 0.0, 5.0) == 0.0);
}

TEST_CASE("アニメ: 中継点のあるベジェ曲線") {
    const std::array<float, 4> ends{0.25f, 0.1f, 0.25f, 1.0f};
    // 中継点なしは cubic_bezier と同じ
    for (float t = 0.0f; t <= 1.0f; t += 0.1f) {
        CHECK(bezier_curve(ends, {}, t) == doctest::Approx(cubic_bezier(0.25f, 0.1f, 0.25f, 1.0f, t)));
    }
    // (0.5, 0.8) を通る中継点: 0.5 で 0.8、端は 0 と 1
    std::vector<CurvePoint> mids{CurvePoint{0.5f, 0.8f, 0.4f, 0.8f, 0.6f, 0.8f, false}};
    CHECK(bezier_curve(ends, mids, 0.5f) == doctest::Approx(0.8f).epsilon(1e-4));
    CHECK(bezier_curve(ends, mids, 0.0f) == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(bezier_curve(ends, mids, 1.0f) == doctest::Approx(1.0f).epsilon(1e-5));
    // ハンドルが区間の外に出ていても、時間は戻らない (結果は有限で、x の順に計算できる)
    std::vector<CurvePoint> wild{CurvePoint{0.3f, 1.2f, 0.9f, 1.5f, -0.5f, 0.9f, true}};
    for (int i = 0; i <= 50; ++i) {
        const float y = bezier_curve(ends, wild, static_cast<float>(i) / 50.0f);
        CHECK(std::isfinite(y));
    }
    CHECK(bezier_curve(ends, wild, 0.3f) == doctest::Approx(1.2f).epsilon(1e-3));
    // キーから使う: Bezier のときだけ中継点が効く
    Key k;
    k.ease = Ease::Bezier;
    k.bezier = ends;
    k.curve = mids;
    CHECK(apply_key_ease(k, 0.5f) == doctest::Approx(0.8f).epsilon(1e-4));
    k.ease = Ease::Linear;
    CHECK(apply_key_ease(k, 0.5f) == doctest::Approx(0.5f));
}

TEST_CASE("アニメ: Elastic は最初の山が 1 + 振れ幅で、揺れながら 1 で止まる") {
    ElasticShape e;
    e.peak = 0.2f;
    e.decay = 0.3f;
    e.amplitude = 0.6f;
    CHECK(elastic_ease(e, 0.0f) == doctest::Approx(0.0f));
    CHECK(elastic_ease(e, 1.0f) == doctest::Approx(1.0f));
    CHECK(elastic_ease(e, 0.2f) == doctest::Approx(1.6f).epsilon(1e-4));
    // 山のあとの谷 (半周期後) は 1 より下
    CHECK(elastic_ease(e, 0.4f) < 1.0f);
    // 途切れない (細かく見ても大きく跳ばない)
    float prev = 0.0f, max_jump = 0.0f;
    for (int i = 1; i <= 2000; ++i) {
        const float v = elastic_ease(e, static_cast<float>(i) / 2000.0f);
        max_jump = std::max(max_jump, std::abs(v - prev));
        prev = v;
    }
    CHECK(max_jump < 0.02f);
    // 減り方を強くすると、山の後の揺れが小さい
    ElasticShape strong = e;
    strong.decay = 1.0f;
    CHECK(std::abs(elastic_ease(strong, 0.6f) - 1.0f) < std::abs(elastic_ease(e, 0.6f) - 1.0f));
}

TEST_CASE("アニメ: Bounce は 1 回目の谷が指定した点になり、1 を超えない") {
    BounceShape b;
    b.x = 0.55f;
    b.y = 0.75f;
    CHECK(bounce_ease(b, 0.0f) == doctest::Approx(0.0f));
    CHECK(bounce_ease(b, 1.0f) == doctest::Approx(1.0f));
    CHECK(bounce_ease(b, 0.55f) == doctest::Approx(0.75f).epsilon(1e-3));
    for (int i = 0; i <= 1000; ++i) CHECK(bounce_ease(b, static_cast<float>(i) / 1000.0f) <= 1.0f + 1e-5f);
    // 谷を左へ寄せると跳ねる回数が増える (1 に触れる回数を数える)
    const auto touches = [](const BounceShape& s) {
        int n = 0;
        float a = 0.0f, c = bounce_ease(s, 0.0005f);
        for (int i = 2; i <= 20000; ++i) {
            const float v = bounce_ease(s, static_cast<float>(i) * 0.0005f);
            if (c > a && c >= v && c > 0.999f) ++n;  // 1 に届いた山
            a = c;
            c = v;
        }
        return n;
    };
    BounceShape fast = b;
    fast.x = 0.3f;
    CHECK(touches(fast) > touches(b));
}

TEST_CASE("アニメ: 反転はグラフを 180 度回す") {
    EaseCurve c;
    c.ease = Ease::Elastic;
    EaseCurve r = c;
    r.reverse = true;
    for (float t : {0.0f, 0.1f, 0.33f, 0.7f, 1.0f}) {
        CAPTURE(t);
        CHECK(apply_ease_curve(r, t) == doctest::Approx(1.0f - apply_ease_curve(c, 1.0f - t)));
    }
    // キーでも同じ (キーは EaseCurve を持つ)
    Key k{0.0, {0.0f}, Ease::Bounce};
    k.reverse = true;
    CHECK(apply_key_ease(k, 0.25f) == doctest::Approx(1.0f - bounce_ease(BounceShape{}, 0.75f)));
}
