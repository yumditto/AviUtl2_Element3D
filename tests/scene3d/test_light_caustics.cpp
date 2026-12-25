#include <doctest.h>

#include <cmath>
#include <string>
#include <vector>

#include "scene3d/animation.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/light_caustics.hpp"
#include "scene3d/scene_io.hpp"

using namespace scene3d;
using text3d::Bounds;
using text3d::Vec3;
using text3d::Vec4;

namespace {

ShadowItem item(const Bounds& b, bool casts = true, bool receives = true) {
    ShadowItem it = make_shadow_item(b, text3d::Mat4{});
    it.casts = casts;
    it.receives = receives;
    return it;
}

// 一辺 100 のクリスタルが、床 (y = 100。y は下向き) の 50 上に浮いている
const Bounds kGem{{-50.0f, -50.0f, -50.0f}, {50.0f, 50.0f, 50.0f}};
const Bounds kFloor{{-2000.0f, 100.0f, -2000.0f}, {2000.0f, 100.0f, 2000.0f}};

ShadeLight lamp(LightType type) {
    ShadeLight l;
    l.type = type;
    l.shadows = true;
    l.position = {0.0f, -600.0f, 0.0f};
    l.forward = {0.0f, 1.0f, 0.0f};
    return l;
}

CausticPlan plan(const LightRig& rig, const std::vector<ShadowItem>& items, const std::vector<bool>& glass) {
    return plan_caustics(rig, items, glass, plan_shadows(rig, items, 1024));
}

// 絵の点 (−1〜1) と、奥行き (0〜1)
Vec3 project(const text3d::CausticFrame& f, Vec3 p) {
    const Vec4 c = f.view_proj * Vec4{p.x, p.y, p.z, 1.0f};
    return {c.x / c.w, c.y / c.w, c.z / c.w};
}

bool inside(Vec3 c) { return std::abs(c.x) < 1.0f && std::abs(c.y) < 1.0f && c.z > 0.0f && c.z < 1.0f; }

Object& object(Scene& s, const std::string& id) { return const_cast<Object&>(*find_object(s, id)); }

}  // namespace

TEST_CASE("集光の範囲: クリスタルを照らす、影を落とすライトにだけ作る") {
    LightRig rig;
    rig.lights = {lamp(LightType::Directional), lamp(LightType::Point), lamp(LightType::Spot)};
    rig.lights[1].shadows = false;
    const std::vector<ShadowItem> items{item(kGem), item(kFloor)};
    const CausticPlan p = plan(rig, items, {true, false});
    CHECK(p.first == std::vector<int>{0, -1, 1});
    REQUIRE(p.frames.size() == 2);
    CHECK(p.frames[0].ortho);
    CHECK_FALSE(p.frames[1].ortho);
    // クリスタルが無い・影を落とさない・集光模様が 0 なら作らない
    CHECK(plan(rig, items, {false, false}).frames.empty());
    CHECK(plan(rig, {item(kGem, false), item(kFloor)}, {true, false}).frames.empty());
    rig.lights[0].caustics = 0.0f;
    CHECK(plan(rig, items, {true, false}).first == std::vector<int>{-1, -1, 0});
}

TEST_CASE("集光の範囲: クリスタルと床のその下が写り、束はクリスタルだけをねらう") {
    for (const LightType type : {LightType::Directional, LightType::Point, LightType::Spot}) {
        CAPTURE(static_cast<int>(type));
        LightRig rig;
        rig.lights = {lamp(type)};
        const CausticPlan p = plan(rig, {item(kGem), item(kFloor)}, {true, false});
        REQUIRE(p.frames.size() == 1);
        const text3d::CausticFrame& f = p.frames[0];
        for (const float x : {-50.0f, 50.0f})
            for (const float z : {-50.0f, 50.0f}) {
                CHECK(inside(project(f, {x, -50.0f, z})));
                CHECK(inside(project(f, {x, 100.0f, z})));
                // 束を飛ばす範囲 (lo〜hi) に、ライトに近い側の角が入る
                const Vec3 c = project(f, {x, -50.0f, z});
                CHECK(c.x >= f.lo.x - 1e-3f);
                CHECK(c.x <= f.hi.x + 1e-3f);
                CHECK(c.y >= f.lo.y - 1e-3f);
                CHECK(c.y <= f.hi.y + 1e-3f);
            }
        // 大きな床に合わせて広がらない (広がると模様が粗くなる)
        CHECK_FALSE(inside(project(f, {600.0f, 100.0f, 0.0f})));
        // 曲がった光が横へ出る分の余裕がある
        CHECK(inside(project(f, {120.0f, 100.0f, 0.0f})));
        CHECK(f.hi.x - f.lo.x > 0.2f);
    }
}

TEST_CASE("集光の範囲: 物が少し動いても、写す広さは変わらない") {
    LightRig rig;
    rig.lights = {lamp(LightType::Directional)};
    int changes = 0;
    float last = 0.0f;
    for (int i = 0; i < 40; ++i) {
        const float grow = 0.1f * static_cast<float>(i);
        const CausticPlan p = plan(rig, {item({{-50.0f - grow, -50.0f, -50.0f}, {50.0f + grow, 50.0f, 50.0f}}), item(kFloor)}, {true, false});
        REQUIRE(p.frames.size() == 1);
        const float width = text3d::length(p.frames[0].right);
        if (i > 0 && std::abs(width - last) > 1e-3f) ++changes;
        last = width;
    }
    CHECK(changes <= 1);
}

TEST_CASE("集光の範囲: ライトがクリスタルの中や、すぐ横にあっても壊れない") {
    LightRig rig;
    rig.lights = {lamp(LightType::Point)};
    rig.lights[0].position = {10.0f, 0.0f, 0.0f};
    CHECK(plan(rig, {item(kGem), item(kFloor)}, {true, false}).frames.empty());
    for (const Vec3 at : {Vec3{0.0f, -51.0f, 0.0f}, Vec3{49.0f, -60.0f, 49.0f}, Vec3{0.0f, 99.0f, 0.0f}}) {
        rig.lights[0].position = at;
        for (const text3d::CausticFrame& f : plan(rig, {item(kGem), item(kFloor)}, {true, false}).frames) {
            CHECK(std::isfinite(f.view_proj.m[0][0] + f.view_proj.m[1][1] + f.view_proj.m[2][2]));
            CHECK(f.near_z < f.far_z);
            CHECK(f.near_z > 0.0f);
            CHECK(f.lo.x < f.hi.x);
            CHECK(f.lo.y < f.hi.y);
        }
    }
}

TEST_CASE("集光模様: シーンデータに書いて読める。初めの値 (100%) なら書かない") {
    Scene sc;
    const std::string id = add_light(sc, LightType::Spot);
    CHECK(find_object(sc, id)->light.caustics == 100.0f);
    CHECK(write_scene(sc).find("caustics") == std::string::npos);  // 前の版と同じ文字のまま
    object(sc, id).light.caustics = 250.0f;
    Scene back;
    REQUIRE(parse_scene(write_scene(sc), back).ok);
    CHECK(find_object(back, id)->light.caustics == 250.0f);
    // 描く値は割合。壊れた値は初めの値、負の値は 0
    CHECK(resolve_lights(back).lights[0].caustics == 2.5f);
    object(back, id).light.caustics = -20.0f;
    CHECK(resolve_lights(back).lights[0].caustics == 0.0f);
    object(back, id).light.caustics = std::nanf("");
    CHECK(resolve_lights(back).lights[0].caustics == 1.0f);
}

TEST_CASE("集光模様: キーを打って動かせる") {
    Scene sc;
    const std::string id = add_light(sc, LightType::Directional);
    const std::string target = id + ".light.caustics";
    const float from[] = {0.0f}, to[] = {200.0f};
    set_key(sc, target, 0.0, from, 1e-6);
    set_key(sc, target, 2.0, to, 1e-6);
    const Scene shown = evaluate(sc, 1.0);
    CHECK(find_object(shown, id)->light.caustics > 0.0f);
    CHECK(find_object(shown, id)->light.caustics < 200.0f);
    CHECK(find_object(evaluate(sc, 2.0), id)->light.caustics == doctest::Approx(200.0f));
}
