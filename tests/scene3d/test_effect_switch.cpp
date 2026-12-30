// シーンの効果のオンとオフ (M2-67)
#include <string>

#include "doctest.h"
#include "scene3d/animation.hpp"
#include "scene3d/effect_switch.hpp"
#include "scene3d/scene_io.hpp"

using namespace scene3d;

namespace {
constexpr SceneEffect kAll[] = {SceneEffect::Bloom, SceneEffect::Glint, SceneEffect::AmbientOcclusion, SceneEffect::Fog};

Scene read(const std::string& text) {
    Scene s;
    const LoadResult r = parse_scene(text, s);
    CHECK(r.ok);
    CHECK(r.warnings.empty());
    return s;
}
}

TEST_CASE("効果のオンとオフ: 新しいシーンはどれもオフに見える") {
    const Scene s;
    for (const SceneEffect e : kAll) CHECK_FALSE(effect_on(s, e));
    CHECK(s.effects.bloom.enabled);  // 値はオン (強さが 0% なので絵に出ない)
}

TEST_CASE("効果のオンとオフ: 強さが 0% ならオンにしたときに強さを入れる。0% より大きければ変えない") {
    for (const SceneEffect e : kAll) {
        CAPTURE(effect_label(e));
        Scene s;
        set_effect_on(s, e, true);
        CHECK(effect_on(s, e));
        const float first = effect_strength(s, e);
        CHECK(first > 0.0f);
        set_effect_on(s, e, false);
        CHECK_FALSE(effect_on(s, e));
        CHECK(effect_strength(s, e) == first);  // 強さは残る
        set_effect_on(s, e, true);
        CHECK(effect_strength(s, e) == first);
    }
    Scene s;
    s.effects.bloom.intensity = 0.05f;
    s.effects.bloom.enabled = false;
    set_effect_on(s, SceneEffect::Bloom, true);
    CHECK(s.effects.bloom.intensity == 0.05f);
}

TEST_CASE("効果のオンとオフ: 強さにキー・コントロールがあれば、今 0% でもオンに見せ、強さを入れない") {
    for (const SceneEffect e : kAll) {
        CAPTURE(effect_label(e));
        Scene s;
        set_effect_on(s, e, true);
        Track t;
        t.target = effect_strength_target(e);
        t.keys = {Key(0.0, {0.0f}), Key(1.0, {0.5f})};
        s.animation = {t};
        const Scene now = evaluate(s, 0.0);
        CHECK(effect_strength(now, e) == 0.0f);
        CHECK(effect_on(now, e));
        Scene off = now;
        set_effect_on(off, e, false);
        CHECK_FALSE(effect_on(off, e));
        set_effect_on(off, e, true);
        CHECK(effect_strength(off, e) == 0.0f);

        Scene c;
        set_effect_on(c, e, true);
        Control control;
        control.id = "c1";
        control.bindings.push_back({effect_strength_target(e), 0, 1.0f, 0.0f});
        c.controls = {control};
        const Scene zero = evaluate(c, 0.0);  // コントロールの初めの値 0
        CHECK(effect_strength(zero, e) == 0.0f);
        CHECK(effect_on(zero, e));
    }
}

TEST_CASE("効果のオンとオフ: 絵に使う値は、オフの効果の強さだけが 0") {
    Effects fx;
    fx.exposure = 1.5f;
    fx.bloom.intensity = 0.4f;
    fx.glint.intensity = 0.6f;
    fx.ao.strength = 0.8f;
    fx.glint.enabled = false;
    const Effects a = active_effects(fx);
    CHECK(a.exposure == 1.5f);
    CHECK(a.bloom.intensity == 0.4f);
    CHECK(a.glint.intensity == 0.0f);
    CHECK(a.ao.strength == 0.8f);
    fx.glint.enabled = true;
    fx.bloom.enabled = fx.ao.enabled = false;
    const Effects b = active_effects(fx);
    CHECK(b.bloom.intensity == 0.0f);
    CHECK(b.glint.intensity == 0.6f);
    CHECK(b.ao.strength == 0.0f);
}

TEST_CASE("効果のオンとオフ: シーンデータ。オンなら書かない (前と同じ文字列)、無ければオン") {
    Scene s;
    s.effects.bloom.intensity = 0.4f;
    const std::string on = write_scene(s);
    const std::size_t at = on.find("\"effects\"");
    REQUIRE(at != std::string::npos);
    CHECK(on.substr(at, on.find("\"render\"") - at).find("enabled") == std::string::npos);
    CHECK(read(on).effects.bloom.enabled);
    s.effects.bloom.enabled = false;
    s.effects.glint.enabled = false;
    s.effects.ao.enabled = false;
    const Scene back = read(write_scene(s));
    CHECK_FALSE(back.effects.bloom.enabled);
    CHECK_FALSE(back.effects.glint.enabled);
    CHECK_FALSE(back.effects.ao.enabled);
    CHECK(back.effects.bloom.intensity == 0.4f);
}
