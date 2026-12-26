// 空気中の浮遊物 (M2-56): 粒の場所と、描く順
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "text3d/camera.hpp"
#include "text3d/motes.hpp"

using namespace text3d;

namespace {
MotesParams plain(int count) {
    MotesParams m;
    m.half = {400.0f, 200.0f, 300.0f};
    m.count = count;
    m.edge = 0.0f;
    return m;
}
float gap(Vec3 a, Vec3 b) { return length(a - b); }
}  // namespace

TEST_CASE("浮遊物: 範囲の中に、指定した数だけ散らばる") {
    MotesParams m = plain(4000);
    for (const VolumeShape shape : {VolumeShape::Box, VolumeShape::Sphere, VolumeShape::Cylinder}) {
        m.shape = shape;
        const std::vector<Mote> motes = make_motes(m);
        // 縁の近くの薄い所の分だけ少ない
        CHECK(motes.size() > 3700);
        CHECK(motes.size() < 4150);
        VolumeParams body;
        body.shape = shape;
        body.half = m.half;
        body.edge = 0.001f;
        Vec3 sum;
        for (const Mote& o : motes) {
            CHECK(volume_body(body, o.position) > 0.0f);
            sum = sum + o.position;
        }
        CHECK(std::abs(sum.x) / static_cast<float>(motes.size()) < 20.0f);  // 片寄らない
        CHECK(std::abs(sum.y) / static_cast<float>(motes.size()) < 10.0f);
        CHECK(std::abs(sum.z) / static_cast<float>(motes.size()) < 15.0f);
    }
    // 乱数が同じなら同じ、違えば別の並び
    m.shape = VolumeShape::Box;
    const std::vector<Mote> a = make_motes(m), b = make_motes(m);
    REQUIRE(a.size() == b.size());
    CHECK(a.front().position.x == b.front().position.x);
    m.seed = 2;
    CHECK(make_motes(m).front().position.x != a.front().position.x);
    // 数を増やしても、今までの粒は動かない
    MotesParams few = plain(100), more = plain(200);
    few.edge = more.edge = 0.0f;
    CHECK(gap(make_motes(few).front().position, make_motes(more).front().position) == 0.0f);
    // 上限と 0
    CHECK(make_motes(plain(0)).empty());
    CHECK(make_motes(plain(-5)).empty());
    CHECK(make_motes(plain(kMaxMotes * 10)).size() <= static_cast<std::size_t>(kMaxMotes));
}

TEST_CASE("浮遊物: 流れても急に出たり消えたりしない") {
    MotesParams m = plain(500);
    m.edge = 0.3f;
    m.move_random = 1.0f;
    m.sway = 40.0f;
    m.twinkle = 1.0f;
    // 少し進めたとき、どの粒も、少し動くだけか、消えている間に反対側へ回る
    const auto all = [&](float t) {
        MotesParams now = m;
        now.moved = {30.0f * t, 100.0f * t, 0.0f};
        now.sway_phase = t;
        now.twinkle_phase = 2.0f * t;
        return make_motes(now);
    };
    const std::vector<Mote> before = all(3.0f), after = all(3.01f);
    std::size_t matched = 0;
    for (const Mote& a : before) {
        const auto same = std::min_element(after.begin(), after.end(), [&](const Mote& x, const Mote& y) { return gap(x.position, a.position) < gap(y.position, a.position); });
        if (gap(same->position, a.position) < 4.0f) {
            ++matched;
            CHECK(std::abs(same->alpha - a.alpha) < 0.1f);
        } else {
            CHECK(a.alpha < 0.05f);
        }
    }
    CHECK(matched > before.size() * 9 / 10);
    // 一周すると元の場所 (速さがそろっているとき)
    MotesParams start = plain(50), round = plain(50);
    round.moved = {800.0f, -400.0f, 1200.0f};
    const std::vector<Mote> s = make_motes(start), r = make_motes(round);
    REQUIRE(s.size() == r.size());
    CHECK(gap(s.front().position, r.front().position) < 0.01f);
}

TEST_CASE("浮遊物: 写る粒だけを、奥から順に並べる") {
    MoteView view;
    view.width = 1920.0f;
    view.height = 1080.0f;
    view.view_proj = perspective_px(1920.0f, 1080.0f, 1500.0f, 1.0f, 100000.0f);
    view.focus_z = 1000.0f;
    view.dof.blur = 20.0f;
    view.dof.focus_range = 0.0f;
    view.dof.falloff = 1000.0f;
    const auto at = [](float x, float y, float z) { return Mote{{x, y, z}, 4.0f, 1.0f}; };
    std::vector<MoteDot> dots;
    place_motes({at(0, 0, 500), at(0, 0, 2000), at(0, 0, -100), at(5000, 0, 500), at(0, 0, 1000), at(0, 0, 10)}, Mat4{}, view, 7, dots);
    REQUIRE(dots.size() == 4);  // 視点の後ろと、画面の外は省く
    sort_motes(dots);
    CHECK(dots[0].depth == doctest::Approx(2000.0f));
    CHECK(dots[1].depth == doctest::Approx(1000.0f));
    CHECK(dots[2].depth == doctest::Approx(500.0f));
    CHECK(dots[0].look == 7u);
    CHECK(dots[0].radius == doctest::Approx(2.0f));
    CHECK(dots[0].blur == doctest::Approx(20.0f));  // 奥のぼけは正
    CHECK(dots[1].blur == doctest::Approx(0.0f));
    CHECK(dots[2].blur == doctest::Approx(-10.0f));  // 手前は負
    CHECK(dots[3].alpha < 0.2f);  // 視点のすぐ前の粒は薄くなる
    // 大きさは拡大率に付いてくる
    Mat4 twice;
    twice.m[0][0] = twice.m[1][1] = twice.m[2][2] = 2.0f;
    dots.clear();
    place_motes({at(0, 0, 500)}, twice, view, 0, dots);
    REQUIRE(dots.size() == 1);
    CHECK(dots[0].radius == doctest::Approx(4.0f));
    CHECK(dots[0].depth == doctest::Approx(1000.0f));
}

TEST_CASE("浮遊物: 煙・雲と、後ろが透ける物の間に奥から挟む") {
    std::vector<MoteDot> dots;
    for (const float depth : {900.0f, 800.0f, 700.0f, 600.0f, 500.0f, 400.0f}) dots.push_back({{}, 1.0f, 1.0f, depth, 0.0f, 0});
    // 物は 0・1 が不透明、2 (奥行き 750)・3 (奥行き 450) が透ける
    const std::vector<AirItem> items = {{2, 750.0f}, {3, 450.0f}};
    CHECK(air_before(items, 4, 800.0f) == 2);
    CHECK(air_before(items, 4, 700.0f) == 3);
    CHECK(air_before(items, 4, 100.0f) == 4);
    // 煙・雲だけ (粒が無い) なら、挟む所の順・奥から
    const std::vector<AirVolume> volumes = {{4, 300.0f}, {3, 550.0f}, {3, 650.0f}};
    std::vector<AirPass> p = air_passes(volumes, {}, items, 4);
    REQUIRE(p.size() == 3);
    CHECK(p[0].volume == 2);
    CHECK(p[1].volume == 1);
    CHECK(p[2].volume == 0);
    p = air_passes(volumes, dots, items, 4);
    // 粒 0・1 → 物 2 → 粒 2 → 雲 2 → 粒 3 → 雲 1 → 粒 4 → 物 3 → 粒 5 → 雲 0
    REQUIRE(p.size() == 8);
    const auto is_dots = [&](std::size_t i, std::size_t before, std::uint32_t first, std::uint32_t count) {
        CHECK(p[i].volume < 0);
        CHECK(p[i].before == before);
        CHECK(p[i].first == first);
        CHECK(p[i].count == count);
    };
    is_dots(0, 2, 0, 2);
    is_dots(1, 3, 2, 1);
    CHECK(p[2].volume == 2);
    is_dots(3, 3, 3, 1);
    CHECK(p[4].volume == 1);
    is_dots(5, 3, 4, 1);
    is_dots(6, 4, 5, 1);
    CHECK(p[7].volume == 0);
    CHECK(std::is_sorted(p.begin(), p.end(), [](const AirPass& a, const AirPass& b) { return a.before < b.before; }));
    // 透ける物も煙・雲も無ければ 1 回で描く
    p = air_passes({}, dots, {}, 4);
    REQUIRE(p.size() == 1);
    is_dots(0, 4, 0, 6);
    CHECK(air_passes({}, {}, items, 4).empty());
}
