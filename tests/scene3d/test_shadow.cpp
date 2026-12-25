#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "scene3d/light.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shadow.hpp"

using namespace scene3d;
using text3d::Bounds;
using text3d::Vec3;

namespace {

// 外接直方体の 12 枚の三角形
void add_box(std::vector<Vec3>& tris, Vec3 lo, Vec3 hi) {
    const Vec3 c[8] = {{lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {lo.x, hi.y, lo.z},
                       {lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}};
    const int f[6][4] = {{0, 1, 2, 3}, {5, 4, 7, 6}, {4, 0, 3, 7}, {1, 5, 6, 2}, {4, 5, 1, 0}, {3, 2, 6, 7}};
    for (const auto& q : f) {
        tris.insert(tris.end(), {c[q[0]], c[q[1]], c[q[2]], c[q[0]], c[q[2]], c[q[3]]});
    }
}

// 床 (y = y0 の水平な四角形)
void add_floor(std::vector<Vec3>& tris, float y0, float half) {
    tris.insert(tris.end(), {Vec3{-half, y0, -half}, Vec3{half, y0, -half}, Vec3{half, y0, half}, Vec3{-half, y0, -half},
                             Vec3{half, y0, half}, Vec3{-half, y0, half}});
}

struct Setup {
    LightRig rig;
    ShadowPlan plan;
    std::vector<ShadowDepthMap> maps;
};

ShadowItem item(const Bounds& b, bool casts = true, bool receives = true) {
    ShadowItem it = make_shadow_item(b, text3d::Mat4{});
    it.casts = casts;
    it.receives = receives;
    return it;
}

// 箱 1 つが床に影を落とす。箱の底は y = box_bottom、床は y = 100 (y 下向き。上 = -y)
Setup make_setup(const ShadeLight& light, float box_bottom, float box_height = 100.0f, int resolution = 1024) {
    Setup s;
    s.rig.lights.push_back(light);
    std::vector<Vec3> caster;
    const Vec3 lo{-50.0f, box_bottom - box_height, -50.0f}, hi{50.0f, box_bottom, 50.0f};
    add_box(caster, lo, hi);
    std::vector<Vec3> all = caster;
    add_floor(all, 100.0f, 500.0f);
    s.plan = plan_shadows(s.rig, {item({lo, hi}), item({{-500.0f, 100.0f, -500.0f}, {500.0f, 100.0f, 500.0f}}, false)}, resolution);
    for (const ShadowSlice& sl : s.plan.slices) {
        ShadowDepthMap m;
        if (!sl.empty) render_shadow_depth(sl, caster, s.plan.resolution, m);
        s.maps.push_back(std::move(m));
    }
    return s;
}

float vis_on_floor(const Setup& s, float x, float z = 0.0f, float noise = 0.37f) {
    return shadow_visibility(s.plan, s.maps, s.rig.lights[0], 0, {x, 100.0f, z}, {0.0f, -1.0f, 0.0f}, noise);
}

// 何点かの回転で平均 (柔らかい影の縁の値を安定させる)
float vis_avg(const Setup& s, float x) {
    float sum = 0.0f;
    for (int i = 0; i < 8; ++i) sum += vis_on_floor(s, x, 0.0f, (static_cast<float>(i) + 0.5f) / 8.0f);
    return sum / 8.0f;
}

ShadeLight sun(float source_tan = 0.0f) {
    ShadeLight l;
    l.type = LightType::Directional;
    l.forward = {0.0f, 1.0f, 0.0f};  // 真上から下へ
    l.shadows = true;
    l.source_radius = source_tan;
    return l;
}

}  // namespace

TEST_CASE("影: 解像度は 1024・2048・4096 のどれか") {
    CHECK(shadow_resolution(0) == 1024);
    CHECK(shadow_resolution(1024) == 1024);
    CHECK(shadow_resolution(2000) == 2048);
    CHECK(shadow_resolution(4096) == 4096);
    CHECK(shadow_resolution(100000) == 4096);
}

TEST_CASE("影: ポイントライトの面は一番大きい成分の軸") {
    CHECK(point_face({2, 1, 1}) == 0);
    CHECK(point_face({-2, 1, 1}) == 1);
    CHECK(point_face({0.1f, 3, -1}) == 2);
    CHECK(point_face({0.1f, -3, -1}) == 3);
    CHECK(point_face({0, 0, 1}) == 4);
    CHECK(point_face({0, 0.5f, -1}) == 5);
}

TEST_CASE("影: ディレクショナルの真下は影、外は光が届く (くっきり)") {
    const Setup s = make_setup(sun(), 0.0f);
    REQUIRE(s.plan.slices.size() == 1);
    CHECK(s.plan.first[0] == 0);
    CHECK(s.plan.slices[0].ortho);
    // 正射影の範囲は影を落とす箱にぴったり (床の 1000 ではなく 100 ほど)
    CHECK(s.plan.slices[0].scale < 130.0f);
    CHECK(vis_on_floor(s, 0.0f) == doctest::Approx(0.0f));
    CHECK(vis_on_floor(s, 40.0f) == doctest::Approx(0.0f));
    CHECK(vis_on_floor(s, 60.0f) == doctest::Approx(1.0f));
    CHECK(vis_on_floor(s, 300.0f) == doctest::Approx(1.0f));
    // 箱の上の面は自分の影にならない
    CHECK(shadow_visibility(s.plan, s.maps, s.rig.lights[0], 0, {0.0f, -100.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 0.5f) ==
          doctest::Approx(1.0f));
    // 光の方を向いていない面は調べない (光は届かない)
    CHECK(vis_on_floor(s, 0.0f) <= shadow_visibility(s.plan, s.maps, s.rig.lights[0], 0, {0, 100, 0}, {0, 1, 0}, 0.5f));
}

TEST_CASE("影: 斜めの光では影がずれる") {
    ShadeLight l = sun();
    l.forward = text3d::normalize({1.0f, 1.0f, 0.0f});  // 左上から右下へ 45°
    const Setup s = make_setup(l, 0.0f);
    // 箱の底 (y=0) から床 (y=100) まで 100 → 影は +x へ 100 ずれる
    CHECK(vis_on_floor(s, 100.0f) == doctest::Approx(0.0f));
    CHECK(vis_on_floor(s, -40.0f) == doctest::Approx(1.0f));
}

TEST_CASE("影: 拡散を上げると縁がぼけ、物から離れるほど広くぼける") {
    // 薄い板 (厚み 2)。tan 0.2: 床から 100 離れた板の縁で、ぼけの半径 20
    const Setup far_box = make_setup(sun(0.2f), 0.0f, 2.0f);
    const Setup near_box = make_setup(sun(0.2f), 95.0f, 2.0f);  // 床から 5 だけ浮いた板
    // 縁 (x = 50) はおよそ半分
    const float edge = vis_avg(far_box, 50.0f);
    CHECK(edge > 0.25f);
    CHECK(edge < 0.75f);
    // 縁から 10 内側・外側は途中の値 (くっきりなら 0 か 1)
    const float inside = vis_avg(far_box, 40.0f);
    const float outside = vis_avg(far_box, 60.0f);
    CHECK(inside > 0.02f);
    CHECK(inside < edge);
    CHECK(outside > edge);
    CHECK(outside < 0.98f);
    // 中心と遠くは変わらない
    CHECK(vis_avg(far_box, 0.0f) == doctest::Approx(0.0f));
    CHECK(vis_avg(far_box, 200.0f) == doctest::Approx(1.0f));
    // 床に近い板の影は縁がくっきり
    CHECK(vis_avg(near_box, 40.0f) < 0.02f);
    CHECK(vis_avg(near_box, 60.0f) > 0.98f);
}

TEST_CASE("影: 広くぼかしても、画素ごとの回転で値がほとんど変わらない (粒が出ない)") {
    // tan 0.4: 板から 100 離れた床で、ぼけの半径 40
    const Setup s = make_setup(sun(0.4f), 0.0f, 2.0f);
    for (const float x : {25.0f, 50.0f, 75.0f}) {
        float lo = 1.0f, hi = 0.0f;
        for (int i = 0; i < 32; ++i) {
            const float v = vis_on_floor(s, x, 0.0f, (static_cast<float>(i) + 0.5f) / 32.0f);
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        CAPTURE(x);
        CHECK(lo > 0.0f);
        CHECK(hi < 1.0f);
        CHECK(hi - lo < 0.05f);
    }
}

TEST_CASE("影: 広くぼかしても、光が当たる傾いた面は自分の影で黒ずまない") {
    // 60 度傾いた平らな板 1 枚 (ほかに遮る物は無い)。tan 0.4
    const float c = 0.5f, k = std::sqrt(0.75f), h = 400.0f;
    const auto at = [&](float x, float z) { return Vec3{x * c, 100.0f + x * k, z}; };
    const std::vector<Vec3> plate{at(-h, -h), at(h, -h), at(h, h), at(-h, -h), at(h, h), at(-h, h)};
    Setup s;
    s.rig.lights.push_back(sun(0.4f));
    // 箱として渡す (平らな物として渡すと、影の画像に入らない)
    s.plan = plan_shadows(s.rig, {item({{-200.0f, -250.0f, -400.0f}, {200.0f, 450.0f, 400.0f}})}, 1024);
    REQUIRE(s.plan.slices.size() == 1);
    s.maps.resize(1);
    render_shadow_depth(s.plan.slices[0], plate, s.plan.resolution, s.maps[0]);
    for (const float x : {-150.0f, 0.0f, 150.0f}) {
        for (int i = 0; i < 8; ++i) {
            CAPTURE(x);
            CHECK(shadow_visibility(s.plan, s.maps, s.rig.lights[0], 0, at(x, 0.0f), {k, -c, 0.0f},
                                    (static_cast<float>(i) + 0.5f) / 8.0f) == doctest::Approx(1.0f));
        }
    }
}

TEST_CASE("影: 床の平面は、下に受ける物が無ければ影の画像に入れない (上の物の影が粗くならない)") {
    LightRig rig;
    rig.lights.push_back(sun());
    rig.lights[0].forward = text3d::normalize({0.3f, 1.0f, 0.2f});
    const ShadowItem box = item({{-50, 0, -50}, {50, 100, 50}});
    const ShadowItem floor = item({{-2000, 100, -2000}, {2000, 100, 2000}});
    REQUIRE(floor.flat);
    CHECK_FALSE(box.flat);
    CHECK(std::fabs(floor.normal.y) == doctest::Approx(1.0f));
    const ShadowPlan p = plan_shadows(rig, {box, floor}, 2048);
    REQUIRE(p.slices.size() == 1);
    CHECK(p.slices[0].scale < 250.0f);
    CHECK(p.item_slices[0] == 1u);
    CHECK(p.item_slices[1] == 0u);
    // 床の下に物があれば、その影が落ちる範囲だけを入れる
    const ShadowPlan under = plan_shadows(rig, {box, floor, item({{200, 300, 0}, {260, 340, 40}})}, 2048);
    CHECK(under.item_slices[1] == 1u);
    CHECK(under.slices[0].scale < 600.0f);
    // 下から照らせば、床が上の箱を隠す
    rig.lights[0].forward = {0.0f, -1.0f, 0.0f};
    CHECK(plan_shadows(rig, {box, floor}, 2048).item_slices[1] == 1u);
    // 床だけなら影なし
    CHECK(plan_shadows(rig, {floor}, 2048).slices.size() == 0);
    // 場所のあるライトも同じ
    for (const LightType type : {LightType::Point, LightType::Spot}) {
        ShadeLight l;
        l.type = type;
        l.position = {-300.0f, -400.0f, -100.0f};
        l.forward = text3d::normalize({0.6f, 1.0f, 0.2f});
        l.cos_outer = 0.5f;
        l.shadows = true;
        rig.lights[0] = l;
        const ShadowPlan q = plan_shadows(rig, {box, floor}, 2048);
        CHECK(q.item_slices[0] != 0u);
        CHECK(q.item_slices[1] == 0u);
    }
}

TEST_CASE("影: 霧があるときは、受ける物が無くてもスライスを作り、小さい平らな物も入れる (M2-54)") {
    for (const LightType type : {LightType::Directional, LightType::Spot}) {
        ShadeLight l;
        l.type = type;
        l.position = {0.0f, -1000.0f, 0.0f};
        l.forward = {0.0f, 1.0f, 0.0f};
        l.cos_outer = std::cos(0.9f);
        l.cos_inner = std::cos(0.8f);
        l.shadows = true;
        LightRig rig;
        rig.lights.push_back(l);
        const ShadowItem box = item({{-50, -100, -50}, {50, 0, 50}}, true, false);
        const ShadowItem board = item({{60, -20, -40}, {120, -20, 40}}, true, false);
        const ShadowItem floor = item({{-900, 10, -900}, {900, 10, 900}}, true, false);
        CHECK(plan_shadows(rig, {box}, 2048).slices.empty());
        CHECK(plan_shadows(rig, {box}, 2048, true).slices.size() == 1);
        CHECK(plan_shadows(rig, {board}, 2048, true).slices.size() == 1);  // 平らな物だけ
        // 小さい板は全体が入り、大きな床は (上の物の影を粗くするので) 入らない
        const ShadowPlan p = plan_shadows(rig, {box, board, floor}, 2048, true);
        REQUIRE(p.slices.size() == 1);
        CHECK(p.item_slices == std::vector<std::uint64_t>{1, 1, 0});
    }
}

TEST_CASE("影: ライトの斜めにある物も、近い面で切れない") {
    // ポイントの面の角の方向 (軸ごとの差が同じ) にある箱。まっすぐの距離で近い面を決めると切れていた
    ShadeLight l;
    l.shadows = true;
    l.position = {-300.0f, -300.0f, -300.0f};
    LightRig rig;
    const Bounds box{{-20, -20, -20}, {20, 20, 20}};
    std::vector<Vec3> tris;
    add_box(tris, box.min, box.max);
    for (const LightType type : {LightType::Point, LightType::Spot}) {
        l.type = type;
        l.forward = {0.0f, 0.0f, 1.0f};
        l.cos_outer = std::cos(70.0f * 3.14159265f / 180.0f);
        rig.lights.assign(1, l);
        Setup s;
        s.rig = rig;
        s.plan = plan_shadows(rig, {item(box), item({{50, 50, 50}, {150, 150, 150}}, false)}, 1024);
        REQUIRE(s.plan.first[0] == 0);
        for (const ShadowSlice& sl : s.plan.slices) {
            ShadowDepthMap m;
            if (!sl.empty) render_shadow_depth(sl, tris, s.plan.resolution, m);
            s.maps.push_back(std::move(m));
        }
        const Vec3 n = text3d::normalize({-1.0f, -1.0f, -1.0f});
        CHECK(shadow_visibility(s.plan, s.maps, l, 0, {100, 100, 100}, n, 0.3f) == doctest::Approx(0.0f));
        CHECK(shadow_visibility(s.plan, s.maps, l, 0, {150, 60, 100}, n, 0.3f) == doctest::Approx(1.0f));
    }
}

TEST_CASE("影: スポットのスライスは、光の中心から外れた物にも寄せて合わせる") {
    ShadeLight l;
    l.type = LightType::Spot;
    l.position = {0.0f, -600.0f, 0.0f};
    l.forward = {0.0f, 1.0f, 0.0f};
    l.cos_outer = 0.5f;
    l.shadows = true;
    LightRig rig;
    rig.lights.push_back(l);
    // 中心から 400 離れた箱 (tan ≈ 0.7〜0.8)。中心から測ると幅 1.8 になる
    const ShadowPlan p = plan_shadows(rig, {item({{350, -50, -50}, {450, 0, 50}}), item({{-500, 100, -500}, {500, 100, 500}}, false)}, 2048);
    REQUIRE(p.slices.size() == 1);
    CHECK(p.slices[0].scale < 0.35f);
    CHECK_FALSE(outside_clip(p.slices[0].view_proj, {{350, -50, -50}, {450, 0, 50}}));
}

TEST_CASE("影: 新しく足したライトは柔らかい影から始まる。エリアは面の大きさだけ") {
    Scene sc;
    for (const LightType type : {LightType::Directional, LightType::Point, LightType::Spot}) {
        CHECK(find_object(sc, add_light(sc, type))->light.shadow_diffusion == doctest::Approx(30.0f));
    }
    CHECK(find_object(sc, add_light(sc, LightType::Area))->light.shadow_diffusion == doctest::Approx(0.0f));
}

TEST_CASE("影: スポットは影を落とす物が入る角度だけのスライス") {
    ShadeLight l;
    l.type = LightType::Spot;
    l.position = {0.0f, -600.0f, 0.0f};
    l.forward = {0.0f, 1.0f, 0.0f};
    l.cos_outer = std::cos(60.0f * 3.14159265f / 180.0f);  // コーン角 120°
    l.shadows = true;
    const Setup s = make_setup(l, 0.0f);
    REQUIRE(s.plan.slices.size() == 1);
    CHECK_FALSE(s.plan.slices[0].ortho);
    // 箱 (半幅 50、距離 500〜600) が入る角度: tan ≈ 0.1 (コーンの tan 60° = 1.7 よりずっと狭い)
    CHECK(s.plan.slices[0].scale < 0.3f);
    // 箱の真下は影。影は箱より広い (箱の上の縁 = 距離 500 の半幅 50 が、距離 700 の床では 70)
    CHECK(vis_on_floor(s, 0.0f) == doctest::Approx(0.0f));
    CHECK(vis_on_floor(s, 65.0f) == doctest::Approx(0.0f));
    CHECK(vis_on_floor(s, 75.0f) == doctest::Approx(1.0f));
}

TEST_CASE("影: ポイントは 6 面、影を落とす物が無い面は作らない") {
    ShadeLight l;
    l.type = LightType::Point;
    l.position = {0.0f, -600.0f, 0.0f};
    l.shadows = true;
    const Setup s = make_setup(l, 0.0f);
    REQUIRE(s.plan.slices.size() == 6);
    int used = 0;
    for (const ShadowSlice& sl : s.plan.slices) used += sl.empty ? 0 : 1;
    CHECK(used == 1);  // 下 (+Y) の面だけ
    CHECK_FALSE(s.plan.slices[2].empty);
    CHECK(vis_on_floor(s, 0.0f) == doctest::Approx(0.0f));
    CHECK(vis_on_floor(s, 30.0f, 20.0f) == doctest::Approx(0.0f));
    CHECK(vis_on_floor(s, 400.0f) == doctest::Approx(1.0f));
}

TEST_CASE("影: 影を落とす物か受ける物が無ければスライスを作らない") {
    LightRig rig;
    rig.lights.push_back(sun());
    const Bounds b{{-1, -1, -1}, {1, 1, 1}};
    CHECK(plan_shadows(rig, {}, 2048).slices.empty());
    CHECK(plan_shadows(rig, {item(b, false)}, 2048).slices.empty());
    CHECK(plan_shadows(rig, {item(b, true, false)}, 2048).slices.empty());
    CHECK(plan_shadows(rig, {item(b)}, 2048).slices.size() == 1);
    rig.lights[0].shadows = false;
    const ShadowPlan p = plan_shadows(rig, {item(b)}, 2048);
    CHECK(p.slices.empty());
    CHECK(p.first[0] == -1);
}

TEST_CASE("影: 奥行きの保存値 ⇔ ライトからの距離") {
    const Setup s = make_setup(sun(), 0.0f);
    ShadeLight l;
    l.type = LightType::Spot;
    l.position = {0.0f, -600.0f, 0.0f};
    l.forward = {0.0f, 1.0f, 0.0f};
    l.cos_outer = 0.5f;
    l.shadows = true;
    const Setup sp = make_setup(l, 0.0f);
    for (const ShadowSlice* sl : {&s.plan.slices[0], &sp.plan.slices[0]}) {
        for (const float z : {0.0f, 0.3f, 0.9f, 1.0f}) {
            const float lin = shadow_linear_depth(*sl, z);
            CHECK(lin >= sl->near_z - 1e-3f);
            CHECK(lin <= sl->far_z + 1e-2f);
        }
        CHECK(shadow_linear_depth(*sl, 0.0f) == doctest::Approx(sl->near_z));
        CHECK(shadow_linear_depth(*sl, 1.0f) == doctest::Approx(sl->far_z));
    }
}

TEST_CASE("影: 外接直方体とクリップの範囲") {
    const Setup s = make_setup(sun(), 0.0f);
    const text3d::Mat4& vp = s.plan.slices[0].view_proj;
    CHECK_FALSE(outside_clip(vp, {{-10, -10, -10}, {10, 10, 10}}));
    CHECK(outside_clip(vp, {{400, -10, -10}, {450, 10, 10}}));
    const Bounds moved = transform_bounds({{-1, -2, -3}, {1, 2, 3}}, text3d::make_transform(text3d::Mat3{}, {10, 0, 0}));
    CHECK(moved.min.x == doctest::Approx(9.0f));
    CHECK(moved.max.z == doctest::Approx(3.0f));
}

TEST_CASE("影: ライトの影は 8 個まで、多い分は影なしで照らす") {
    Scene sc;
    for (int i = 0; i < kMaxShadowLights + 3; ++i) {
        const std::string id = add_light(sc, LightType::Point);
        CHECK(find_object(sc, id)->light.casts_shadows);
    }
    add_light(sc, LightType::Ambient);
    CHECK_FALSE(sc.objects.back().light.casts_shadows);
    sc.objects[0].light.shadow_darkness = 40.0f;
    sc.objects[0].light.shadow_diffusion = 25.0f;
    const LightRig rig = resolve_lights(sc);
    REQUIRE(static_cast<int>(rig.lights.size()) == kMaxShadowLights + 3);
    int shadows = 0;
    for (const ShadeLight& l : rig.lights) shadows += l.shadows ? 1 : 0;
    CHECK(shadows == kMaxShadowLights);
    CHECK(rig.shadow_dropped == 3);
    CHECK(rig.lights[0].shadow_darkness == doctest::Approx(0.4f));
    CHECK(rig.lights[0].source_radius == doctest::Approx(25.0f));
    CHECK_FALSE(rig.lights.back().shadows);
}

TEST_CASE("影: ディレクショナルの拡散は 1000 離れた所のぼけ、エリアは面の大きさを足す") {
    Scene sc;
    const std::string d = add_light(sc, LightType::Directional);
    const std::string a = add_light(sc, LightType::Area);
    Object* dl = const_cast<Object*>(find_object(sc, d));
    Object* al = const_cast<Object*>(find_object(sc, a));
    dl->light.shadow_diffusion = 50.0f;
    al->light.width = 200.0f;
    al->light.height = 200.0f;
    al->light.shadow_diffusion = 10.0f;
    const LightRig rig = resolve_lights(sc);
    CHECK(rig.lights[0].source_radius == doctest::Approx(0.05f));
    CHECK(rig.lights[1].source_radius == doctest::Approx(std::sqrt(40000.0f / 3.14159265f) + 10.0f).epsilon(1e-3));
}

TEST_CASE("影: シーンデータに書いて読める。書いていない古いライトは影なし") {
    Scene sc;
    const std::string l = add_light(sc, LightType::Spot);
    Object* lo = const_cast<Object*>(find_object(sc, l));
    lo->light.shadow_darkness = 70.0f;
    lo->light.shadow_diffusion = 12.0f;
    Object box;
    box.id = "b1";
    box.type = ObjectType::Shape;
    box.shadow.cast = false;
    box.shadow.only = true;
    sc.objects.push_back(box);
    Object plain;
    plain.id = "b2";
    plain.type = ObjectType::Shape;
    sc.objects.push_back(plain);
    sc.render.final.shadow_map = 4096;
    const std::string text = write_scene(sc);
    CHECK(text.find("\"receive\"") != std::string::npos);
    Scene rs;
    const LoadResult r = parse_scene(text, rs);
    REQUIRE(r.ok);
    const Object* rl = find_object(rs, l);
    REQUIRE(rl);
    CHECK(rl->light.casts_shadows);
    CHECK(rl->light.shadow_darkness == doctest::Approx(70.0f));
    CHECK(rl->light.shadow_diffusion == doctest::Approx(12.0f));
    const Object* rb = find_object(rs, "b1");
    REQUIRE(rb);
    CHECK_FALSE(rb->shadow.cast);
    CHECK(rb->shadow.receive);
    CHECK(rb->shadow.only);
    CHECK(find_object(rs, "b2")->shadow.cast);
    CHECK(rs.render.final.shadow_map == 4096);
    CHECK(rs.render.preview.shadow_map == 2048);
    // 影の項目の無いライト (S4-5 の版 4) は影なし
    const std::string old =
        R"({"format": 4, "objects": [{"id": "l1", "type": "light", "light": {"type": "directional", "intensity": 1}}]})";
    Scene os;
    const LoadResult o = parse_scene(old, os);
    REQUIRE(o.ok);
    REQUIRE(find_object(os, "l1"));
    CHECK_FALSE(find_object(os, "l1")->light.casts_shadows);
}
