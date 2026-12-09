#include <doctest.h>

#include <cmath>

#include "text3d/surface_pattern.hpp"

using namespace text3d;

TEST_CASE("模様: 値はどの種類も 0〜1") {
    for (int t = 1; t < kPatternTypeCount; ++t) {
        const auto type = static_cast<PatternType>(t);
        float lo = 1.0f, hi = 0.0f;
        for (int i = 0; i < 400; ++i) {
            const float u = -7.3f + 0.137f * static_cast<float>(i);
            const float v = 3.1f - 0.091f * static_cast<float>(i % 37) * 1.7f;
            const float h = pattern_value(type, u, v);
            CHECK(h >= 0.0f);
            CHECK(h <= 1.0f);
            lo = std::min(lo, h);
            hi = std::max(hi, h);
        }
        // 模様として変化がある
        CHECK(hi - lo > 0.2f);
    }
    CHECK(pattern_value(PatternType::None, 0.3f, 0.7f) == 0.0f);
}

TEST_CASE("模様: 乱数は決まった値で、seed で変わる") {
    CHECK(pattern_hash(3, -5, 1u) == pattern_hash(3, -5, 1u));
    CHECK(pattern_hash(3, -5, 1u) != pattern_hash(3, -5, 2u));
    CHECK(pattern_hash(-1000, 77, 9u) >= 0.0f);
    CHECK(pattern_hash(-1000, 77, 9u) <= 1.0f);
    // 値ノイズは格子点で乱数そのもの
    CHECK(value_noise(4.0f, 2.0f, 5u) == doctest::Approx(pattern_hash(4, 2, 5u)));
}

TEST_CASE("模様: 柄の形") {
    // 縞: 1 周期の前半が 1、後半が 0
    CHECK(pattern_value(PatternType::Stripe, 0.25f, 0.0f) == doctest::Approx(1.0f));
    CHECK(pattern_value(PatternType::Stripe, 0.75f, 0.0f) == doctest::Approx(0.0f));
    // 市松: 隣のマスで逆
    CHECK(pattern_value(PatternType::Checker, 0.5f, 0.5f) == doctest::Approx(1.0f));
    CHECK(pattern_value(PatternType::Checker, 1.5f, 0.5f) == doctest::Approx(0.0f));
    // 水玉: マスの中心が 1、角が 0
    CHECK(pattern_value(PatternType::Dot, 0.5f, 0.5f) == doctest::Approx(1.0f));
    CHECK(pattern_value(PatternType::Dot, 0.02f, 0.02f) == doctest::Approx(0.0f));
    // 六角: 中心 (0,0)・(0.5,√3/2) は線でない、隣の中心との間 (0.5,0) は線
    CHECK(pattern_value(PatternType::Hex, 0.0f, 0.0f) < 0.01f);
    CHECK(pattern_value(PatternType::Hex, 0.5f, 0.8660254f) < 0.01f);
    CHECK(pattern_value(PatternType::Hex, 0.5f, 0.0f) > 0.99f);
}

TEST_CASE("模様: 当てる所のビット") {
    CHECK(pattern_slot_mask(PatternTarget::TextFront) == 0x1u);
    CHECK(pattern_slot_mask(PatternTarget::TextBevel) == 0x2u);
    CHECK(pattern_slot_mask(PatternTarget::TextSide) == 0x4u);
    CHECK(pattern_slot_mask(PatternTarget::TextAll) == 0xfu);
    CHECK(pattern_slot_mask(PatternTarget::Border1) == 0xf0u);
    CHECK(pattern_slot_mask(PatternTarget::Border4) == 0xf0000u);
    CHECK(pattern_slot_mask(PatternTarget::BordersAll) == 0xffff0u);
    CHECK(pattern_slot_mask(PatternTarget::Everything) == 0xfffffu);
    // 縁取り N の前面は mesh_material_slot の番号
    CHECK(((pattern_slot_mask(PatternTarget::Border2) >> mesh_material_slot(FaceId{FaceGroup::Front, 0, 2})) & 1u) == 1u);
}

TEST_CASE("模様: 当てない面は変わらない") {
    SurfacePatterns pats{};
    pats[0].type = PatternType::Satin;
    pats[0].slot_mask = 0x1u;
    pats[0].strength = 1.0f;
    pats[1].type = PatternType::Stripe;
    pats[1].slot_mask = 0x1u;
    pats[1].strength = 1.0f;
    PbrMaterial m = preset_material(MaterialPreset::Gold);
    const PbrMaterial before = m;
    Vec3 n{0, 0, -1};
    apply_surface_patterns(pats, 2, {13.0f, 7.0f, 0.0f}, n, m);  // 側面
    CHECK(n.z == doctest::Approx(-1.0f));
    CHECK(m.roughness == doctest::Approx(before.roughness));
    CHECK(m.base_color.x == doctest::Approx(before.base_color.x));
}

TEST_CASE("模様: 凹凸は法線を傾け (単位のまま)、凹みを粗くする") {
    SurfacePatterns pats{};
    pats[0].type = PatternType::Satin;
    pats[0].slot_mask = 0x1u;
    pats[0].strength = 1.0f;
    pats[0].scale = 4.0f;
    int bent = 0;
    for (int i = 0; i < 50; ++i) {
        PbrMaterial m = preset_material(MaterialPreset::Silver);
        const float rough0 = m.roughness;
        Vec3 n{0, 0, -1};
        apply_surface_patterns(pats, 0, {1.7f * static_cast<float>(i), 0.9f * static_cast<float>(i), 0.0f}, n, m);
        CHECK(length(n) == doctest::Approx(1.0f).epsilon(1e-4));
        CHECK(n.z < -0.5f);  // 向きは大きく変えない
        CHECK(m.roughness >= rough0);
        if (std::abs(n.x) + std::abs(n.y) > 0.01f) ++bent;
    }
    CHECK(bent > 25);
}

TEST_CASE("模様: ヘアラインは角度の向きに筋が伸びる") {
    SurfacePatterns pats{};
    pats[0].type = PatternType::Hairline;
    pats[0].slot_mask = 0x1u;
    pats[0].strength = 1.0f;
    pats[0].scale = 2.0f;
    pats[0].angle_deg = 0.0f;
    // 筋 (u = x) に沿って動いても法線の傾きは筋をまたぐ向き (y) が主
    float sx = 0.0f, sy = 0.0f;
    for (int i = 0; i < 200; ++i) {
        PbrMaterial m = preset_material(MaterialPreset::Silver);
        Vec3 n{0, 0, -1};
        apply_surface_patterns(pats, 0, {0.37f * static_cast<float>(i), 0.53f * static_cast<float>(i), 0.0f}, n, m);
        sx += std::abs(n.x);
        sy += std::abs(n.y);
    }
    CHECK(sy > sx * 4.0f);
}

TEST_CASE("模様: 柄は色を模様の色に近づける (粗さ・法線は変えない)") {
    SurfacePatterns pats{};
    pats[0].type = PatternType::Checker;
    pats[0].slot_mask = 0x2u;
    pats[0].strength = 0.5f;
    pats[0].scale = 10.0f;
    pats[0].color = {1.0f, 0.0f, 0.0f};
    PbrMaterial m = preset_material(MaterialPreset::Silver);
    const PbrMaterial before = m;
    Vec3 n{0.3f, 0.0f, -0.953939f};
    apply_surface_patterns(pats, 1, {5.0f, 5.0f, 0.0f}, n, m);  // 市松の 1 のマス
    CHECK(m.base_color.x == doctest::Approx(before.base_color.x + (1.0f - before.base_color.x) * 0.5f));
    CHECK(m.base_color.y == doctest::Approx(before.base_color.y * 0.5f));
    CHECK(m.roughness == doctest::Approx(before.roughness));
    CHECK(n.x == doctest::Approx(0.3f));
}
