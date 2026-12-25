// シーンの霧 (M2-54): 保存・キー・描画に渡す値
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "scene3d/animation.hpp"
#include "scene3d/fog.hpp"
#include "scene3d/light.hpp"
#include "scene3d/scene.hpp"
#include "scene3d/scene_io.hpp"

using namespace scene3d;

namespace {
Track track(const std::string& target, std::initializer_list<std::pair<float, std::vector<float>>> keys) {
    Track t;
    t.target = target;
    for (const auto& [time, v] : keys) {
        Key k;
        k.t = time;
        k.v = v;
        k.ease = Ease::Linear;
        t.keys.push_back(k);
    }
    return t;
}
}  // namespace

TEST_CASE("霧: 使わないシーンは前と同じ文字のまま、使えば全部の値が戻る") {
    Scene s = make_default_stage({});
    const std::string light = add_light(s, LightType::Spot);
    CHECK(write_scene(s).find("\"fog\"") == std::string::npos);

    Fog& f = s.fog;
    f.enabled = true;
    f.color = {0.2f, 0.4f, 0.6f};
    f.density = 45.0f;
    f.start = 120.0f;
    f.range = 7000.0f;
    f.height_base = 200.0f;
    f.height_fade = 500.0f;
    f.noise = 60.0f;
    f.noise_size = 250.0f;
    f.noise_speed = {10.0f, -5.0f, 3.0f};
    f.noise_change = 12.0f;
    f.light = 150.0f;
    f.anisotropy = 70.0f;
    f.ambient = 40.0f;
    f.glow = 5.0f;
    s.objects.back().light.fog = 220.0f;
    s.render.preview.fog = FogQuality::Light;
    s.render.final.fog = FogQuality::High;
    Scene back;
    REQUIRE(parse_scene(write_scene(s), back).ok);
    CHECK((back.fog == s.fog));
    CHECK(back.objects.back().light.fog == doctest::Approx(220.0f));
    CHECK((back.render.preview.fog == FogQuality::Light));
    CHECK((back.render.final.fog == FogQuality::High));

    // 流れた量は時間で決まるので保存しない。写しには入る
    s.fog.noise_moved = {1.0f, 2.0f, 3.0f};
    CHECK((copy_without_animation(s).fog == s.fog));
    REQUIRE(parse_scene(write_scene(s), back).ok);
    CHECK(back.fog.noise_moved.x == 0.0f);
}

TEST_CASE("霧: 新しいシーンの出力は高品質、前からのシーンは標準") {
    CHECK((make_new_scene({}).render.final.fog == FogQuality::High));
    CHECK((make_new_scene({}).render.preview.fog == FogQuality::Standard));
    Scene old;
    REQUIRE(parse_scene(R"({"format":7,"objects":[],"render":{"final":{"ssaa":2}}})", old).ok);
    CHECK((old.render.final.fog == FogQuality::Standard));
    CHECK_FALSE(old.fog.enabled);
}

TEST_CASE("霧: 値にキーを打てる") {
    Scene s = make_default_stage({});
    const std::string light = add_light(s, LightType::Point);
    const auto listed = [&](const std::string& target) {
        const std::vector<std::string> all = list_properties(s);
        return std::find(all.begin(), all.end(), target) != all.end();
    };
    CHECK_FALSE(listed("fog.density"));
    s.fog.enabled = true;
    int count = 0;
    for (const std::string& target : list_properties(s)) {
        if (target.rfind("fog.", 0) != 0) continue;
        ++count;
        CHECK(property_info(s, target).dims == (target == "fog.color" || target == "fog.noise_speed" ? 3 : 1));
    }
    CHECK(count == 14);
    CHECK(listed(light + ".light.fog"));
    s.animation.push_back(track("fog.density", {{0.0f, {10.0f}}, {2.0f, {50.0f}}}));
    s.animation.push_back(track(light + ".light.fog", {{0.0f, {0.0f}}, {2.0f, {200.0f}}}));
    CHECK(validate(s).empty());
    const Scene shown = evaluate_frame(s, 1.0);
    CHECK(shown.fog.density == doctest::Approx(30.0f));
    const LightRig rig = resolve_lights(shown);
    REQUIRE(rig.lights.size() == 1);
    CHECK(rig.lights[0].fog == doctest::Approx(1.0f));
}

TEST_CASE("霧: 模様は速さ × 時間だけ流れ、速さを変えても飛ばない") {
    Scene s = make_default_stage({});
    s.fog.enabled = true;
    s.fog.noise = 50.0f;
    s.fog.noise_speed = {30.0f, 0.0f, -10.0f};
    s.fog.noise_change = 90.0f;
    Scene shown = evaluate_frame(s, 2.0);
    CHECK(shown.fog.noise_moved.x == doctest::Approx(60.0f));
    CHECK(shown.fog.noise_moved.z == doctest::Approx(-20.0f));
    CHECK(shown.fog.noise_turned == doctest::Approx(180.0f));
    CHECK(evaluate_frame(s, 0.0).fog.noise_moved.x == 0.0f);

    // 1 秒から 3 秒で 0 → 100 px/秒: 3 秒までに 100 px、その後は 100 px/秒
    s.animation.push_back(track("fog.noise_speed", {{1.0f, {0.0f, 0.0f, 0.0f}}, {3.0f, {100.0f, 0.0f, 0.0f}}}));
    CHECK(evaluate_frame(s, 0.5).fog.noise_moved.x == doctest::Approx(0.0f));
    CHECK(evaluate_frame(s, 2.0).fog.noise_moved.x == doctest::Approx(25.0f).epsilon(0.01));
    CHECK(evaluate_frame(s, 3.0).fog.noise_moved.x == doctest::Approx(100.0f).epsilon(0.01));
    CHECK(evaluate_frame(s, 5.0).fog.noise_moved.x == doctest::Approx(300.0f).epsilon(0.01));
    CHECK(evaluate(s, 5.0).fog.noise_moved.x == doctest::Approx(300.0f).epsilon(0.01));
    float before = 0.0f;
    for (int i = 1; i <= 100; ++i) {
        const float x = evaluate_frame(s, i * 0.05).fog.noise_moved.x;
        CHECK(x - before <= 5.01f);  // どのコマの間も、一番速い所より速くは動かない
        CHECK(x >= before - 0.01f);
        before = x;
    }
}

TEST_CASE("霧: 描画に渡す値") {
    Fog f;
    CHECK_FALSE(fog_params(f, {1.0f, 1.0f, 1.0f}, {}).visible());  // 有効でなければ描かない
    f.enabled = true;
    text3d::FogParams p = fog_params(f, {0.2f, 0.4f, 0.6f}, {0.1f, 0.1f, 0.1f});
    CHECK(p.visible());
    CHECK(std::exp(-p.density * 1000.0f) == doctest::Approx(0.7f).epsilon(1e-3));
    CHECK(p.ambient.y == doctest::Approx(0.5f));
    CHECK(p.light == doctest::Approx(kFogLightScale));
    f.ambient = 0.0f;
    f.glow = 200.0f;
    CHECK(fog_params(f, {1.0f, 1.0f, 1.0f}, {}).ambient.x == doctest::Approx(2.0f));
    f.density = 0.0f;
    CHECK_FALSE(fog_params(f, {}, {}).visible());
    f.density = 1000.0f;
    f.anisotropy = 500.0f;
    f.noise_size = 0.0f;
    f.range = NAN;
    p = fog_params(f, {}, {});
    CHECK(std::isfinite(p.density));
    CHECK(p.anisotropy <= 0.95f);
    CHECK(p.noise_size >= 1.0f);
    CHECK(std::isfinite(p.range));
}
