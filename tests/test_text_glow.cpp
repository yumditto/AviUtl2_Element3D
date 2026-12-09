#include <doctest.h>

#include "text3d/text_glow.hpp"

using namespace text3d;

TEST_CASE("文字の発光: 当てた面だけに、指定の色か面の色で足す") {
    TextGlowParams p;
    p.strength = 2.0f;
    p.color = {1.0f, 0.5f, 0.25f};
    PbrMaterial m;
    m.base_color = {0.2f, 0.4f, 0.8f};
    m.emission = {0.1f, 0.0f, 0.0f};

    PbrMaterial front = m;
    apply_text_glow(p, 0, front);
    CHECK(front.emission.x == doctest::Approx(2.1f));
    CHECK(front.emission.y == doctest::Approx(1.0f));
    CHECK(front.emission.z == doctest::Approx(0.5f));
    CHECK(front.base_color.x == doctest::Approx(0.2f));  // 色は変えない

    PbrMaterial side = m;
    apply_text_glow(p, 2, side);  // 既定は前面とベベルだけ
    CHECK(side.emission.x == doctest::Approx(0.1f));
    PbrMaterial border = m;
    apply_text_glow(p, 4, border);
    CHECK(border.emission.x == doctest::Approx(0.1f));

    p.mode = TextGlowColor::Surface;
    PbrMaterial bevel = m;
    apply_text_glow(p, 1, bevel);
    CHECK(bevel.emission.x == doctest::Approx(0.5f));
    CHECK(bevel.emission.z == doctest::Approx(1.6f));

    p.strength = 0.0f;
    PbrMaterial off = m;
    apply_text_glow(p, 0, off);
    CHECK(off.emission.x == doctest::Approx(0.1f));
}

TEST_CASE("文字の発光: 点滅") {
    TextGlowParams p;
    CHECK(text_glow_pulse(p, 1.3) == 1.0f);  // 速さ 0 なら点滅しない
    p.pulse_speed = 2.0f;
    p.pulse_depth = 0.6f;
    CHECK(text_glow_pulse(p, 0.0) == doctest::Approx(1.0f));
    CHECK(text_glow_pulse(p, 0.25) == doctest::Approx(0.4f));  // 半周期で一番暗い
    CHECK(text_glow_pulse(p, 0.5) == doctest::Approx(1.0f));
    CHECK(text_glow_pulse(p, 1000.25) == doctest::Approx(0.4f).epsilon(1e-4));
    p.pulse_depth = 1.0f;
    CHECK(text_glow_pulse(p, 0.25) == doctest::Approx(0.0f));
    for (int i = 0; i < 50; ++i) {
        const float v = text_glow_pulse(p, i * 0.037);
        CHECK(v >= 0.0f);
        CHECK(v <= 1.0f);
    }
}
