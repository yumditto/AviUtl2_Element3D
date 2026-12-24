#include <doctest.h>

#include <cmath>

#include "text3d/camera.hpp"
#include "text3d/material_draw.hpp"
#include "text3d/refraction.hpp"

using namespace text3d;

namespace {
PbrMaterial thick_glass(float thickness) {
    PbrMaterial m = preset_material(MaterialPreset::Crystal);
    m.thickness = thickness;
    return m;
}
}  // namespace

TEST_CASE("M1-6 屈折: 後ろの物を曲げて見せるのは、厚みのある透けて見える質感だけ") {
    CHECK_FALSE(refracts_scene(thick_glass(0.0f)));  // 今までのクリスタルは前と同じ描き方
    CHECK(refracts_scene(thick_glass(40.0f)));
    PbrMaterial m = thick_glass(40.0f);
    m.see_through = 0.0f;
    CHECK_FALSE(refracts_scene(m));
    m = thick_glass(40.0f);
    m.metallic = 1.0f;
    CHECK_FALSE(refracts_scene(m));
    m = thick_glass(std::nanf(""));
    CHECK_FALSE(refracts_scene(m));
    CHECK_FALSE(refracts_scene(preset_material(MaterialPreset::Gold)));
}

TEST_CASE("屈折: 光が通る質感か (クリスタルの中をたどる物)") {
    // 厚みや、後ろが透けて見える割合によらない
    CHECK(light_passes(thick_glass(0.0f)));
    CHECK(light_passes(thick_glass(40.0f)));
    CHECK(light_passes(preset_material(MaterialPreset::Crystal)));
    CHECK(light_passes(preset_material(MaterialPreset::Diamond)));
    CHECK_FALSE(light_passes(preset_material(MaterialPreset::Gold)));
    PbrMaterial m = thick_glass(40.0f);
    m.metallic = 1.0f;
    CHECK_FALSE(light_passes(m));
}

TEST_CASE("M1-6 屈折: 光が抜ける点は厚みだけ奥で、屈折の強さ 0 ならまっすぐ後ろ") {
    const Vec3 v{0, 0, -1}, p{10, 20, 30};
    const Vec3 tilted = normalize(Vec3{1, 0, -1});
    PbrMaterial m = thick_glass(50.0f);
    // 正面の面は曲がらない
    const Vec3 front = refraction_exit(m, p, {0, 0, -1}, v, m.ior);
    CHECK(front.x == doctest::Approx(10.0f));
    CHECK(front.z == doctest::Approx(80.0f));
    // 斜めの面は法線と反対の側へ曲がる。屈折率が高いほど大きい。進む長さは厚み
    const Vec3 bent = refraction_exit(m, p, tilted, v, 1.5f);
    CHECK(bent.x < 10.0f);
    CHECK(refraction_exit(m, p, tilted, v, 2.0f).x < bent.x);
    CHECK(length(bent - p) == doctest::Approx(50.0f));
    m.refraction = 0.0f;
    const Vec3 straight = refraction_exit(m, p, tilted, v, 1.5f);
    CHECK(straight.x == doctest::Approx(10.0f));
    CHECK(straight.z == doctest::Approx(80.0f));
}

TEST_CASE("M1-6 屈折: 粗いほどぼけ、薄い間は弱い") {
    PbrMaterial m = thick_glass(100.0f);
    m.ior = 1.5f;
    m.roughness = 0.0f;
    CHECK(refraction_level(m, 1024.0f) == 0.0f);
    m.roughness = 0.5f;
    CHECK(refraction_level(m, 1024.0f) == doctest::Approx(5.0f));
    m.thickness = 0.0f;
    CHECK(refraction_level(m, 1024.0f) == 0.0f);
    m.thickness = 100.0f;
    m.ior = 1.0f;  // 境目の無い物はぼけない
    CHECK(refraction_level(m, 1024.0f) == 0.0f);
}

TEST_CASE("M1-6 屈折: シーンの物がある割合で、環境・後ろの映像・物の色を分ける") {
    const Vec3 v{0, 0, -1}, front{0, 0, -1};
    const Vec3 tilted = normalize(Vec3{2, 0, -1});
    PbrMaterial m = thick_glass(100.0f);
    m.base_color = {1.0f, 1.0f, 1.0f};
    // 物が無ければ今までと同じ
    const TransmissionTerms none = transmission_terms(m, front, v, 0.0f);
    const TransmissionTerms before = transmission_terms(m, front, v);
    CHECK(none.coverage == before.coverage);
    CHECK(none.env_weight == before.env_weight);
    // 物がある所は覆い (αを下げず)、その分を物の色で見せる。光の総量は同じ
    const TransmissionTerms full = transmission_terms(m, front, v, 1.0f);
    CHECK(full.coverage == doctest::Approx(1.0f));
    CHECK(full.scene_color.x > 0.7f);
    CHECK(full.env_weight + full.scene_color.x == doctest::Approx(none.env_weight + 1.0f - none.coverage));
    // 大きく曲がる面: 物が無ければ環境だけ、物があれば曲げて見せる
    CHECK(transmission_terms(m, tilted, v, 0.0f).coverage > 0.95f);
    CHECK(transmission_terms(m, tilted, v, 1.0f).scene_color.x > 0.5f);
    // ごく薄いと、まっすぐ透ける今までの割合とつながる
    m.thickness = 0.001f;
    CHECK(transmission_terms(m, tilted, v, 1.0f).scene_color.x ==
          doctest::Approx(1.0f - transmission_terms(m, tilted, v, 0.0f).coverage).epsilon(0.01));
}

TEST_CASE("M1-6 屈折: 写しは重なる物を描いた後だけ取り直す") {
    const ScreenRect left{{-0.9f, -0.5f}, {-0.5f, 0.5f}}, right{{0.5f, -0.5f}, {0.9f, 0.5f}};
    SceneCopyTracker t;
    CHECK(t.needs_copy(left));  // 初めの 1 回 (前のフレームの写しは使わない)
    CHECK_FALSE(t.needs_copy(left));
    t.drawn(left);
    CHECK_FALSE(t.needs_copy(right));  // 離れたガラスは同じ写しでよい
    CHECK(t.needs_copy(left));
    CHECK_FALSE(t.needs_copy(left));
}

TEST_CASE("M1-6 屈折: 写る範囲") {
    const Mat4 vp = perspective_px(1920.0f, 1080.0f, 1000.0f, 1.0f, 10000.0f) * look_at({0, 0, -1000}, {0, 0, 0});
    const ScreenRect a = screen_rect(vp, {{-50, -50, -10}, {50, 50, 10}}, 0.0f);
    CHECK(a.lo.x < a.hi.x);
    CHECK(a.lo.x > -1.0f);
    const ScreenRect wide = screen_rect(vp, {{-50, -50, -10}, {50, 50, 10}}, 100.0f);
    CHECK(wide.lo.x < a.lo.x);
    CHECK(wide.hi.y > a.hi.y);
    // 視点の後ろにかかるものは画面全体
    const ScreenRect behind = screen_rect(vp, {{-50, -50, -100000}, {50, 50, 10}}, 0.0f);
    CHECK(behind.lo.x == -1.0f);
    CHECK(behind.hi.y == 1.0f);
}

TEST_CASE("M1-6 屈折: 屈折の範囲は、同じ物の不透明の後・半透明の前に描く") {
    PbrMaterial gold = preset_material(MaterialPreset::Gold);
    PbrMaterial fade = preset_material(MaterialPreset::WhitePlastic);
    fade.alpha_mode = AlphaMode::Blend;
    fade.opacity = 0.5f;
    const std::vector<DrawSegment> out = order_segments({{0, 3, 0, draw_state(fade), false},
                                                         {3, 3, 0, draw_state(thick_glass(50.0f)), false},
                                                         {6, 3, 0, draw_state(gold), false}});
    REQUIRE(out.size() == 3);
    CHECK(out[0].first == 6);
    CHECK(out[1].first == 3);
    CHECK(out[1].state.refract);
    CHECK(out[2].first == 0);
    CHECK_FALSE(draw_state(thick_glass(0.0f)).refract);
}
