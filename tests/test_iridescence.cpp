#include <doctest.h>

#include <algorithm>
#include <cmath>

#include "text3d/iridescence.hpp"

using namespace text3d;

TEST_CASE("虹色: 膜の色は明るさを保ち、厚さと角度で色が変わる") {
    const Vec3 f0{0.6f, 0.6f, 0.6f};
    const Vec3 a = thin_film_reflectance(1.0f, 400.0f, f0);
    const Vec3 b = thin_film_reflectance(1.0f, 550.0f, f0);
    const Vec3 c = thin_film_reflectance(0.4f, 400.0f, f0);
    for (const Vec3& x : {a, b, c}) {
        CHECK(x.x >= 0.0f);
        CHECK(x.x <= 1.0f);
        CHECK(x.z >= 0.0f);
        CHECK(x.z <= 1.0f);
    }
    // 色がついている (灰色ではない)
    auto spread = [](Vec3 x) { return std::max({x.x, x.y, x.z}) - std::min({x.x, x.y, x.z}); };
    CHECK(spread(a) > 0.05f);
    // 厚さ・角度で色が変わる
    CHECK(std::abs(a.x - b.x) + std::abs(a.y - b.y) + std::abs(a.z - b.z) > 0.05f);
    CHECK(std::abs(a.x - c.x) + std::abs(a.y - c.y) + std::abs(a.z - c.z) > 0.05f);
    // 暗い材質は暗いまま (明るさの平均を合わせる。彩度を上げて 1 で切れない範囲)
    const Vec3 dark = thin_film_reflectance(1.0f, 400.0f, {0.04f, 0.04f, 0.04f});
    CHECK((dark.x + dark.y + dark.z) / 3.0f == doctest::Approx(0.04f).epsilon(0.02));
    // 厚さ 0 は干渉しない (灰色)
    const Vec3 zero = thin_film_reflectance(1.0f, 0.0f, f0);
    CHECK(spread(zero) < 1e-4f);
}

TEST_CASE("虹色: 強さ 0 は F0 そのまま、1 で膜の色") {
    PbrMaterial m = preset_material(MaterialPreset::Silver);
    const Vec3 f0 = specular_f0(m);
    Vec3 x = iridescent_f0(m, 0.8f);
    CHECK(x.x == doctest::Approx(f0.x));
    m.iridescence = 1.0f;
    m.film_thickness = 450.0f;
    x = iridescent_f0(m, 0.8f);
    const Vec3 t = thin_film_reflectance(0.8f, 450.0f, f0);
    CHECK(x.x == doctest::Approx(t.x));
    CHECK(x.z == doctest::Approx(t.z));
}

TEST_CASE("虹色: 当てる面だけ材質に入れ、厚さにむらをつける") {
    IridescenceParams p;
    p.strength = 0.7f;
    p.thickness = 400.0f;
    p.variation = 0.5f;
    p.scale = 20.0f;
    p.slot_mask = 0x3u;
    PbrMaterial side = preset_material(MaterialPreset::Gold);
    apply_iridescence(p, 2, {10, 10, 0}, side);
    CHECK(side.iridescence == 0.0f);
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < 40; ++i) {
        PbrMaterial m = preset_material(MaterialPreset::Gold);
        apply_iridescence(p, 0, {static_cast<float>(i) * 7.3f, static_cast<float>(i) * 3.1f, 0}, m);
        CHECK(m.iridescence == doctest::Approx(0.7f));
        CHECK(m.film_thickness >= 200.0f - 1e-3f);
        CHECK(m.film_thickness <= 600.0f + 1e-3f);
        lo = std::min(lo, m.film_thickness);
        hi = std::max(hi, m.film_thickness);
    }
    CHECK(hi - lo > 50.0f);
    // 強さ 0 はなし
    p.strength = 0.0f;
    PbrMaterial m = preset_material(MaterialPreset::Gold);
    apply_iridescence(p, 0, {1, 2, 0}, m);
    CHECK(m.iridescence == 0.0f);
}
