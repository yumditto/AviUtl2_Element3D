#include <doctest.h>

#include "text3d/gradient.hpp"

using namespace text3d;

namespace {
ColorGradient three_colors() {
    ColorGradient g;
    g.enabled = true;
    g.count = 3;
    g.stops[0] = {{1, 0, 0}, 1.0f};  // わざと逆順 (並べ替える)
    g.stops[1] = {{0, 1, 0}, 0.5f};
    g.stops[2] = {{0, 0, 1}, 0.0f};
    sort_gradient_stops(g);
    return g;
}
}  // namespace

TEST_CASE("グラデーション: 位置の順に並べ、間を補間する") {
    const ColorGradient g = three_colors();
    CHECK(g.stops[0].color.z == 1.0f);
    CHECK(g.stops[2].color.x == 1.0f);
    CHECK(sample_gradient(g, 0.0f).z == doctest::Approx(1.0f));
    CHECK(sample_gradient(g, 0.25f).z == doctest::Approx(0.5f));
    CHECK(sample_gradient(g, 0.25f).y == doctest::Approx(0.5f));
    CHECK(sample_gradient(g, 0.5f).y == doctest::Approx(1.0f));
    CHECK(sample_gradient(g, 1.0f).x == doctest::Approx(1.0f));
    // 色なしは白、1 つならその色
    ColorGradient none;
    CHECK(sample_gradient(none, 0.3f).x == 1.0f);
    ColorGradient one;
    one.count = 1;
    one.stops[0] = {{0.2f, 0.3f, 0.4f}, 0.7f};
    CHECK(sample_gradient(one, 0.1f).y == doctest::Approx(0.3f));
    CHECK(sample_gradient(one, 0.9f).y == doctest::Approx(0.3f));
}

TEST_CASE("グラデーション: 角度 0 は上から下、90 は左から右") {
    float lo = 0.0f, hi = 0.0f;
    Vec2 d = gradient_direction(0.0f);
    gradient_extent({-10, -20}, {10, 20}, d, lo, hi);
    CHECK(lo == doctest::Approx(-20.0f));
    CHECK(hi == doctest::Approx(20.0f));
    CHECK(gradient_param({0, -20}, d, lo, hi) == doctest::Approx(0.0f));  // 上 (y 小)
    CHECK(gradient_param({0, 20}, d, lo, hi) == doctest::Approx(1.0f));
    d = gradient_direction(90.0f);
    gradient_extent({-10, -20}, {10, 20}, d, lo, hi);
    CHECK(gradient_param({-10, 0}, d, lo, hi) == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(gradient_param({10, 0}, d, lo, hi) == doctest::Approx(1.0f).epsilon(1e-4));
    // 範囲が 0 なら真ん中
    CHECK(gradient_param({3, 3}, d, 1.0f, 1.0f) == doctest::Approx(0.5f));
}

TEST_CASE("グラデーション: 掛ける・置き換える、当てない面は変えない") {
    ColorGradient g = three_colors();
    PbrMaterial m;
    m.base_color = {0.5f, 0.5f, 0.5f};
    PbrMaterial a = m;
    apply_gradient(g, 0, {0, -20, 0}, {-10, -20}, {10, 20}, a);  // 上端 = 青
    CHECK(a.base_color.x == doctest::Approx(0.0f));
    CHECK(a.base_color.z == doctest::Approx(0.5f));
    g.blend = GradientBlend::Replace;
    PbrMaterial r = m;
    apply_gradient(g, 1, {0, 20, 0}, {-10, -20}, {10, 20}, r);  // ベベル・下端 = 赤
    CHECK(r.base_color.x == doctest::Approx(1.0f));
    PbrMaterial side = m;
    apply_gradient(g, 2, {0, 20, 0}, {-10, -20}, {10, 20}, side);  // 側面は当てない
    CHECK(side.base_color.x == doctest::Approx(0.5f));
    g.enabled = false;
    PbrMaterial off = m;
    apply_gradient(g, 0, {0, 20, 0}, {-10, -20}, {10, 20}, off);
    CHECK(off.base_color.x == doctest::Approx(0.5f));
}

TEST_CASE("グラデーション: 当てる所のビット (側面も選べる)") {
    CHECK(gradient_slot_mask(GradientTarget::TextFrontBevel) == 0x3u);
    CHECK(gradient_slot_mask(GradientTarget::TextWithSide) == 0x7u);
    CHECK(gradient_slot_mask(GradientTarget::TextSide) == 0x4u);
    const std::uint32_t all = gradient_slot_mask(GradientTarget::AllWithSide);
    for (int slot = 0; slot < kEffectSlots; ++slot) CHECK(((all >> slot) & 1u) == (slot % 4 != 3 ? 1u : 0u));
    // 側面 (面 2) にも同じ xy の位置の色が掛かる
    ColorGradient g;
    g.enabled = true;
    g.count = 2;
    g.stops[0] = {{1.0f, 0.0f, 0.0f}, 0.0f};
    g.stops[1] = {{0.0f, 0.0f, 1.0f}, 1.0f};
    g.slot_mask = gradient_slot_mask(GradientTarget::TextWithSide);
    PbrMaterial side;
    side.base_color = {1.0f, 1.0f, 1.0f};
    apply_gradient(g, 2, Vec3{5.0f, 0.0f, 30.0f}, Vec2{0.0f, 0.0f}, Vec2{10.0f, 10.0f}, side);  // 上端 → 赤
    CHECK(side.base_color.x == doctest::Approx(1.0f));
    CHECK(side.base_color.z == doctest::Approx(0.0f));
}

TEST_CASE("グラデーション: 縁取りごとのグラデーションは縁取りの面で文字のものより優先する") {
    CHECK(border_gradient_slot_mask(1, GradientTarget::TextFrontBevel) == 0x30u);
    CHECK(border_gradient_slot_mask(2, GradientTarget::TextWithSide) == 0x700u);
    CHECK(border_gradient_slot_mask(4, GradientTarget::TextSide) == 0x40000u);
    CHECK(border_gradient_slot_mask(0, GradientTarget::TextWithSide) == 0u);
    CHECK(border_gradient_slot_mask(5, GradientTarget::TextWithSide) == 0u);

    GradientSet s;
    s.text.enabled = true;
    s.text.count = 1;
    s.text.stops[0] = {{1.0f, 0.0f, 0.0f}, 0.0f};  // 文字は赤一色
    s.text.slot_mask = gradient_slot_mask(GradientTarget::AllWithSide);
    ColorGradient& b1 = s.borders[0];
    b1.enabled = true;
    b1.count = 2;
    b1.stops[0] = {{0.0f, 1.0f, 0.0f}, 0.0f};  // 縁取り1 は 上 緑 → 下 青
    b1.stops[1] = {{0.0f, 0.0f, 1.0f}, 1.0f};
    b1.slot_mask = border_gradient_slot_mask(1, GradientTarget::TextFrontBevel);
    // 縁取り1 の前面・ベベルは自分のもの、側面は文字のもの (縁取りのグラデーションが側面に当てていない)
    CHECK(text_gradient_mask(s) == (s.text.slot_mask & ~0x30u));
    const auto shade = [&](int slot, Vec3 rest) {
        PbrMaterial m;
        m.base_color = {1.0f, 1.0f, 1.0f};
        // 文字の範囲は 0〜10、縁取りの範囲は -10〜20 (縁取りのほうが広い)
        apply_gradients(s, slot, rest, {0.0f, 0.0f}, {10.0f, 10.0f}, {-10.0f, -10.0f}, {20.0f, 20.0f}, m);
        return m.base_color;
    };
    const Vec3 top_front = shade(4, {5.0f, -10.0f, 0.0f});  // 縁取り1 の前面・縁取りの上端 → 緑
    CHECK(top_front.y == doctest::Approx(1.0f));
    CHECK(top_front.z == doctest::Approx(0.0f));
    const Vec3 mid_bevel = shade(5, {5.0f, 5.0f, 0.0f});  // 縁取り1 のベベル・縁取りの真ん中 → 緑と青の半分
    CHECK(mid_bevel.y == doctest::Approx(0.5f));
    CHECK(mid_bevel.z == doctest::Approx(0.5f));
    const Vec3 side = shade(6, {5.0f, 5.0f, 0.0f});  // 縁取り1 の側面 → 文字の赤
    CHECK(side.x == doctest::Approx(1.0f));
    CHECK(side.y == doctest::Approx(0.0f));
    const Vec3 text = shade(0, {5.0f, 5.0f, 0.0f});  // 文字 → 赤
    CHECK(text.x == doctest::Approx(1.0f));
    const Vec3 border2 = shade(8, {5.0f, 5.0f, 0.0f});  // 縁取り2 は自分のものが無いので文字の赤
    CHECK(border2.x == doctest::Approx(1.0f));
    CHECK(border2.y == doctest::Approx(0.0f));
    // 文字のグラデーションが縁取りに当てていなくても、縁取りのものは当たる
    s.text.slot_mask = gradient_slot_mask(GradientTarget::TextFrontBevel);
    CHECK(shade(4, {5.0f, 20.0f, 0.0f}).z == doctest::Approx(1.0f));
    CHECK(shade(8, {5.0f, 20.0f, 0.0f}).x == doctest::Approx(1.0f));  // 縁取り2 には何も当たらない (白のまま)
    CHECK(shade(8, {5.0f, 20.0f, 0.0f}).y == doctest::Approx(1.0f));
    // 縁取りのグラデーションを切れば文字のものに戻る
    b1.enabled = false;
    s.text.slot_mask = gradient_slot_mask(GradientTarget::AllWithSide);
    CHECK(text_gradient_mask(s) == s.text.slot_mask);
    CHECK(shade(4, {5.0f, -10.0f, 0.0f}).y == doctest::Approx(0.0f));
}

TEST_CASE("グラデーション: 縁取りの発光はグラデーションの色で光る") {
    GradientSet s;
    ColorGradient& b = s.borders[0];
    b.enabled = true;
    b.count = 2;
    b.stops[0] = {{1, 0, 0}, 0.0f};
    b.stops[1] = {{0, 0, 1}, 1.0f};
    b.angle_deg = 0.0f;  // 上 → 下
    b.blend = GradientBlend::Replace;
    b.slot_mask = border_gradient_slot_mask(1, GradientTarget::TextWithSide);
    s.border_glow[0] = 2.0f;
    const int slot = 4;  // 縁取り 1 の前面
    PbrMaterial m;
    m.emission = {1.0f, 1.0f, 1.0f};  // 縁取りの色 (白) × 発光
    // 下端 (y = 100) は青で光る
    apply_gradients(s, slot, {0.0f, 100.0f, 0.0f}, {}, {}, {-50.0f, -100.0f}, {50.0f, 100.0f}, m);
    CHECK(m.base_color.z == doctest::Approx(1.0f));
    CHECK(m.emission.x == doctest::Approx(0.0f));
    CHECK(m.emission.z == doctest::Approx(2.0f));

    // 発光なしなら発光は変えない
    s.border_glow[0] = 0.0f;
    PbrMaterial n;
    n.emission = {0.0f, 0.0f, 0.0f};
    apply_gradients(s, slot, {0.0f, -100.0f, 0.0f}, {}, {}, {-50.0f, -100.0f}, {50.0f, 100.0f}, n);
    CHECK(n.base_color.x == doctest::Approx(1.0f));
    CHECK(n.emission.x == doctest::Approx(0.0f));

    // 掛けるなら 元の発光 × グラデーションの色
    s.border_glow[0] = 3.0f;
    b.blend = GradientBlend::Multiply;
    PbrMaterial k;
    k.emission = {0.5f, 0.5f, 0.5f};
    apply_gradients(s, slot, {0.0f, -100.0f, 0.0f}, {}, {}, {-50.0f, -100.0f}, {50.0f, 100.0f}, k);
    CHECK(k.emission.x == doctest::Approx(0.5f));
    CHECK(k.emission.z == doctest::Approx(0.0f));
}
