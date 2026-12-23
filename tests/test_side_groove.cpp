#include <doctest.h>

#include <cmath>

#include "text3d/gradient.hpp"
#include "text3d/pbr.hpp"
#include "text3d/side_groove.hpp"

using namespace text3d;

TEST_CASE("側面の溝: 当てる所のビットは側面だけ") {
    const std::uint32_t all = side_groove_slot_mask(0);
    for (int slot = 0; slot < kEffectSlots; ++slot) CHECK(((all >> slot) & 1u) == (slot % 4 == 2 ? 1u : 0u));
    CHECK(side_groove_slot_mask(1) == 0x4u);
    CHECK(side_groove_slot_mask(2) == (all & ~0x4u));
    CHECK(side_groove_slot_mask(3) == 0x40u);
    CHECK(side_groove_slot_mask(6) == (0x4u << 16));
}

TEST_CASE("側面の溝: 等間隔に置かれ、手前の壁は奥を、奥の壁は手前を向く") {
    SideGrooveParams p;
    p.count = 2;
    p.width = 6.0f;
    p.depth = 2.0f;
    p.darkness = 0.5f;
    // 範囲 0〜30 → 溝の中心は 10 と 20
    for (const float zc : {10.0f, 20.0f}) {
        const SideGrooveShade c = side_groove_shade(zc, 0.0f, 30.0f, p);
        CHECK(c.tilt == doctest::Approx(0.0f).epsilon(1e-5));
        CHECK(c.occlusion == doctest::Approx(0.5f));
        CHECK(side_groove_shade(zc - 1.5f, 0.0f, 30.0f, p).tilt > 0.0f);  // 手前側の壁 → +z (奥)
        CHECK(side_groove_shade(zc + 1.5f, 0.0f, 30.0f, p).tilt < 0.0f);
        CHECK(side_groove_shade(zc + 3.5f, 0.0f, 30.0f, p).occlusion == 1.0f);  // 溝の外
    }
    CHECK(side_groove_shade(5.0f, 0.0f, 30.0f, p).tilt == 0.0f);
    // 幅は間隔の中に収まる
    p.width = 100.0f;
    CHECK(side_groove_shade(14.9f, 0.0f, 30.0f, p).occlusion < 1.0f);
    CHECK(side_groove_shade(15.1f, 0.0f, 30.0f, p).occlusion < 1.0f);
    CHECK(side_groove_shade(0.0f, 0.0f, 30.0f, p).occlusion == doctest::Approx(1.0f));
    // なし
    p.count = 0;
    CHECK(side_groove_shade(10.0f, 0.0f, 30.0f, p).occlusion == 1.0f);
    p.count = 1;
    CHECK(side_groove_shade(10.0f, 5.0f, 5.0f, p).occlusion == 1.0f);
}

TEST_CASE("側面の溝: 法線を z に傾け、当てない面は変えない") {
    SideGrooveParams p;
    p.count = 1;
    p.width = 8.0f;
    p.depth = 3.0f;
    p.slot_mask = side_groove_slot_mask(1);
    Vec3 n{1.0f, 0.0f, 0.0f};
    const float occ = apply_side_groove(p, 2, 8.0f, Vec2{0.0f, 20.0f}, n);  // 中心 10 の手前側
    CHECK(occ < 1.0f);
    CHECK(n.z > 0.0f);
    CHECK(length(n) == doctest::Approx(1.0f));
    Vec3 m{1.0f, 0.0f, 0.0f};
    CHECK(apply_side_groove(p, 6, 8.0f, Vec2{0.0f, 20.0f}, m) == 1.0f);  // 縁取り 1 の側面には当てない
    CHECK(m.z == 0.0f);
    CHECK(apply_side_groove(p, 0, 8.0f, Vec2{0.0f, 20.0f}, m) == 1.0f);  // 前面には当てない
}

TEST_CASE("側面の溝: 底まで切ると底は平らで別の質感、壁だけ傾く") {
    SideGrooveParams p;
    p.count = 1;
    p.width = 10.0f;  // 中心 10、幅の半分 5 → 底は |z - 10| < 3.5
    p.depth = 10.0f;
    p.darkness = 0.6f;
    p.cut = true;
    const SideGrooveShade floor = side_groove_shade(10.0f, 0.0f, 20.0f, p);
    CHECK(floor.inlay == 1.0f);
    CHECK(floor.tilt == 0.0f);
    CHECK(floor.occlusion == 1.0f);
    CHECK(side_groove_shade(12.9f, 0.0f, 20.0f, p).inlay == 1.0f);
    const SideGrooveShade front_wall = side_groove_shade(6.0f, 0.0f, 20.0f, p);  // 手前の壁
    CHECK(front_wall.inlay == 0.0f);
    CHECK(front_wall.tilt > 0.0f);
    CHECK(front_wall.occlusion < 1.0f);
    CHECK(side_groove_shade(14.0f, 0.0f, 20.0f, p).tilt < 0.0f);  // 奥の壁
    CHECK(side_groove_shade(16.0f, 0.0f, 20.0f, p).inlay == 0.0f);  // 溝の外
    p.slot_mask = side_groove_slot_mask(3);
    Vec3 n{1.0f, 0.0f, 0.0f};
    float inlay = -1.0f;
    apply_side_groove(p, 6, 10.0f, Vec2{0.0f, 20.0f}, n, &inlay);
    CHECK(inlay == 1.0f);
    apply_side_groove(p, 2, 10.0f, Vec2{0.0f, 20.0f}, n, &inlay);  // 当てない面
    CHECK(inlay == 0.0f);
}

TEST_CASE("側面の溝: 底が 1 つ内側と同じなら、内側の縁の側面の質感・グラデーション・発光 (M2-19)") {
    CHECK(groove_inner_slot(2) == -1);   // 文字の側面には内側が無い
    CHECK(groove_inner_slot(6) == 2);    // 縁取り 1 の側面 → 文字の側面
    CHECK(groove_inner_slot(10) == 6);   // 縁取り 2 の側面 → 縁取り 1 の側面
    CHECK(groove_inner_slot(kMeshMaterialSlots) == -1);

    // 縁取り 1 = 赤 → 青のグラデーションで光る。縁取り 2 の溝の底は、縁取り 1 の範囲でその色になる
    GradientSet s;
    ColorGradient& g = s.borders[0];
    g.enabled = true;
    g.count = 2;
    g.stops[0] = {{1.0f, 0.0f, 0.0f}, 0.0f};
    g.stops[1] = {{0.0f, 0.0f, 1.0f}, 1.0f};
    g.blend = GradientBlend::Replace;
    g.slot_mask = border_gradient_slot_mask(1, GradientTarget::TextWithSide);
    s.border_glow[0] = 2.0f;
    PbrMaterial own, bottom;
    const Vec2 lo{0.0f, 0.0f}, hi{100.0f, 100.0f};
    apply_gradients(s, 10, {50.0f, 100.0f, 5.0f}, lo, hi, lo, hi, own);
    CHECK(own.emission.z == 0.0f);  // 縁取り 2 自身は光らない
    apply_gradients(s, groove_inner_slot(10), {50.0f, 100.0f, 5.0f}, lo, hi, lo, hi, bottom);
    CHECK(bottom.base_color.z == doctest::Approx(1.0f));
    CHECK(bottom.base_color.x == doctest::Approx(0.0f));
    CHECK(bottom.emission.z == doctest::Approx(2.0f));
}
