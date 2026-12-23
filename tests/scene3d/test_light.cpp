#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "scene3d/animation.hpp"
#include "scene3d/light.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "text3d/environment.hpp"
#include "text3d/lighting.hpp"

using namespace scene3d;
using text3d::Vec3;

namespace {

void check_vec(Vec3 a, Vec3 b, float eps = 1e-4f) {
    CHECK(a.x == doctest::Approx(b.x).epsilon(eps).scale(1.0));
    CHECK(a.y == doctest::Approx(b.y).epsilon(eps).scale(1.0));
    CHECK(a.z == doctest::Approx(b.z).epsilon(eps).scale(1.0));
}

Object light_object(const std::string& id, LightType type) {
    Object o;
    o.id = id;
    o.type = ObjectType::Light;
    o.light.type = type;
    return o;
}

ShadeLight point_at(Vec3 pos, LightFalloff falloff) {
    ShadeLight l;
    l.type = LightType::Point;
    l.position = pos;
    l.falloff = falloff;
    l.radius = 100.0f;
    l.falloff_distance = 200.0f;
    return l;
}

}  // namespace

TEST_CASE("ライト: 回転と照らす向きは行き来できる") {
    check_vec(light_forward({0, 0, 0}), {0, 0, 1});
    for (const Vec3 d : {Vec3{0.45f, 0.8f, 0.55f}, Vec3{-1, 0, 0}, Vec3{0, -1, 0.001f}, Vec3{0.2f, 0.3f, -1}, Vec3{0, 0, -1}}) {
        CAPTURE(d.x);
        CAPTURE(d.z);
        check_vec(light_forward(rotation_toward(d)), text3d::normalize(d), 1e-3f);
    }
}

TEST_CASE("ライト: ライトが無ければ既定のキーライト、置くと消える") {
    Scene s;
    LightRig rig = resolve_lights(s);
    CHECK(rig.fallback);
    REQUIRE(rig.lights.size() == 1);
    CHECK(rig.lights[0].type == LightType::Directional);
    check_vec(rig.lights[0].forward, text3d::normalize(kDefaultKeyDirection));
    // 非表示のライトだけでも、既定のキーライトは出さない
    Object hidden = light_object("l1", LightType::Point);
    hidden.visible = false;
    s.objects.push_back(hidden);
    rig = resolve_lights(s);
    CHECK_FALSE(rig.fallback);
    CHECK(rig.lights.empty());
}

TEST_CASE("ライト: 親をたどった場所・向き、環境光は足し合わせ、上限を超えた分は使わない") {
    Scene s;
    Object group;
    group.id = "g1";
    group.transform.position = {100, 0, 0};
    group.transform.rotation = {0, 90, 0};
    s.objects.push_back(group);
    Object spot = light_object("l2", LightType::Spot);
    spot.parent = "g1";
    spot.transform.position = {0, 0, 50};
    spot.light.color = {1, 0, 0};
    spot.light.intensity = 2.0f;
    s.objects.push_back(spot);
    Object amb = light_object("l3", LightType::Ambient);
    amb.light.intensity = 0.25f;
    s.objects.push_back(amb);
    s.objects.push_back(amb);
    s.objects.back().id = "l4";
    LightRig rig = resolve_lights(s);
    REQUIRE(rig.lights.size() == 1);
    check_vec(rig.lights[0].position, {150, 0, 0}, 1e-3f);  // Y に 90 度: +Z → +X
    check_vec(rig.lights[0].forward, {1, 0, 0}, 1e-3f);
    check_vec(rig.lights[0].radiance, {2, 0, 0});
    check_vec(rig.ambient, {0.5f, 0.5f, 0.5f});
    // 上限
    for (int i = 0; i < kMaxLights + 2; ++i) s.objects.push_back(light_object("p" + std::to_string(i), LightType::Point));
    rig = resolve_lights(s);
    CHECK(static_cast<int>(rig.lights.size()) == kMaxLights);
    CHECK(rig.dropped == 3);
}

TEST_CASE("ライト: 距離による減衰") {
    ShadeLight l = point_at({}, LightFalloff::None);
    CHECK(light_falloff(l, 10000.0f) == 1.0f);
    l.falloff = LightFalloff::InverseSquare;
    CHECK(light_falloff(l, 50.0f) == 1.0f);
    CHECK(light_falloff(l, 200.0f) == doctest::Approx(0.25f));
    l.falloff = LightFalloff::Smooth;
    CHECK(light_falloff(l, 100.0f) == 1.0f);
    CHECK(light_falloff(l, 200.0f) == doctest::Approx(0.5f));
    CHECK(light_falloff(l, 300.0f) == 0.0f);
    l.falloff_distance = 0.0f;
    CHECK(light_falloff(l, 101.0f) == 0.0f);
}

TEST_CASE("ライト: ポイント・スポットの届く光") {
    const Vec3 n{0, 0, -1}, v{0, 0, -1};
    ShadeLight l = point_at({0, 0, -400}, LightFalloff::InverseSquare);
    l.radiance = {1, 1, 1};
    text3d::DirectLight d = sample_light(l, {}, n, v, 0.3f);
    check_vec(d.diffuse_dir, {0, 0, -1});
    CHECK(d.radiance.x == doctest::Approx(1.0f / 16.0f));
    // スポット: 開き 60 度・フェザー 50% → 15 度までは 100%、30 度から外は 0
    l.type = LightType::Spot;
    l.falloff = LightFalloff::None;
    l.forward = {0, 0, 1};
    l.cos_outer = std::cos(30.0f * 3.14159265f / 180.0f);
    l.cos_inner = std::cos(15.0f * 3.14159265f / 180.0f);
    const auto at_angle = [&](float deg) {
        const float r = deg * 3.14159265f / 180.0f;
        return sample_light(l, Vec3{std::sin(r), 0, -400 + std::cos(r)} , n, v, 0.3f).radiance.x;
    };
    CHECK(at_angle(5.0f) == doctest::Approx(1.0f));
    CHECK(at_angle(40.0f) == 0.0f);
    const float mid = at_angle(22.5f);
    CHECK(mid > 0.1f);
    CHECK(mid < 0.9f);
}

TEST_CASE("ライト: エリアは前だけを照らし、なめらかな面ではハイライトを広げた分を割る") {
    ShadeLight l;
    l.type = LightType::Area;
    l.position = {0, 0, -300};
    l.forward = {0, 0, 1};
    l.half_right = {100, 0, 0};
    l.half_up = {0, -50, 0};
    l.falloff = LightFalloff::None;
    const Vec3 n{0, 0, -1}, v{0, 0, -1};
    // 正面 (面の範囲の中): 100%
    text3d::DirectLight d = sample_light(l, {50, 0, 0}, n, v, 0.1f);
    CHECK(d.radiance.x == doctest::Approx(1.0f));
    CHECK(d.diffuse_dir.z < -0.9f);
    CHECK(d.specular_scale < 1.0f);
    CHECK(d.specular_scale > 0.0f);
    // 映り込みの向き (真後ろへ反射) は面の中 → 真上の点
    check_vec(d.specular_dir, {0, 0, -1}, 1e-3f);
    // 粗い面ほど補正は小さい (1 に近い)
    CHECK(sample_light(l, {50, 0, 0}, n, v, 0.9f).specular_scale > d.specular_scale);
    // 面の後ろは照らさない
    CHECK(sample_light(l, {0, 0, -400}, n, v, 0.3f).radiance.x == 0.0f);
    // 横へ外れると弱くなる
    const float side = sample_light(l, {600, 0, -250}, n, v, 0.3f).radiance.x;
    CHECK(side < 0.5f);
    // 円: 角の外の点は円の縁に寄せる
    l.disc = true;
    l.half_up = {0, -100, 0};
    d = sample_light(l, {0, 0, 0}, Vec3{0, 0, -1}, text3d::normalize(Vec3{1, 0, -1}), 0.1f);
    CHECK(d.radiance.x > 0.0f);
}

TEST_CASE("ライト: 既定のキーライトは、前の key_light と同じ明るさに写る") {
    const text3d::EnvMips env = text3d::prefilter_environment(text3d::make_studio_environment(32), 4, 16);
    text3d::PbrMaterial m = text3d::preset_material(text3d::MaterialPreset::WhitePlastic);
    const Vec3 n = text3d::normalize(Vec3{-0.3f, -0.5f, -1.0f});
    const Vec3 v{0, 0, -1};
    text3d::LightingParams before;  // key_light = 1、既定の向き
    const Vec3 a = text3d::shade_surface(m, n, v, env, before);
    const LightRig rig = resolve_lights(Scene{});
    text3d::LightingParams after;
    after.key_light = 0.0f;
    for (const ShadeLight& l : rig.lights) after.lights.push_back(sample_light(l, {}, n, v, m.roughness));
    const Vec3 b = text3d::shade_surface(m, n, v, env, after);
    check_vec(a, b, 1e-3f);
    // 環境光は拡散に足す
    after.ambient = {0.5f, 0.5f, 0.5f};
    CHECK(text3d::shade_surface(m, n, v, env, after).x > b.x);
}

TEST_CASE("ライト: 追加すると種類ごとの既定の場所・向き、プロパティにキーを打てる") {
    Scene s;
    for (int t = 0; t < kLightTypeCount; ++t) {
        const auto type = static_cast<LightType>(t);
        const std::string id = add_light(s, type);
        const Object* o = find_object(s, id);
        REQUIRE(o);
        CHECK(o->type == ObjectType::Light);
        CHECK(o->light.type == type);
        CHECK(o->name == light_type_label(type));
        if (type == LightType::Spot || type == LightType::Area) {
            // 原点へ向ける
            check_vec(light_forward(o->transform.rotation), text3d::normalize(-o->transform.position), 1e-3f);
        }
    }
    CHECK(validate(s).empty());
    const std::vector<std::string> all = list_properties(s);
    CHECK(std::find(all.begin(), all.end(), "l1.light.intensity") != all.end());
    CHECK(std::find(all.begin(), all.end(), "l1.rotation") != all.end());
    CHECK(property_info(s, "l1.light.color").dims == 3);
    CHECK(property_info(s, "l1.light.falloff_distance").dims == 1);
    CHECK(property_info(s, "l1.shape.size").dims == 0);
}

TEST_CASE("ライト: 複製すると値もそのまま (id は l の通し番号)") {
    Scene s;
    const std::string id = add_light(s, LightType::Spot);
    Object* o = nullptr;
    for (Object& x : s.objects) {
        if (x.id == id) o = &x;
    }
    REQUIRE(o);
    o->light.cone = 33.0f;
    o->light.color = {0.2f, 0.4f, 0.6f};
    const std::string copy = duplicate_object(s, id);
    REQUIRE_FALSE(copy.empty());
    CHECK(copy[0] == 'l');
    const Object* c = find_object(s, copy);
    REQUIRE(c);
    CHECK(c->type == ObjectType::Light);
    CHECK(c->light.type == LightType::Spot);
    CHECK(c->light.cone == 33.0f);
    CHECK(c->light.color.y == doctest::Approx(0.4f));
    CHECK(resolve_lights(s).lights.size() == 2);
}

TEST_CASE("ライト: 注視点を向けるとき、キーで動かしても常に注視点へ照らす (M2-3)") {
    Scene s;
    const std::string id = add_light(s, LightType::Spot);
    Object* o = nullptr;
    for (Object& x : s.objects) {
        if (x.id == id) o = &x;
    }
    REQUIRE(o);
    o->transform.position = {0.0f, -500.0f, -600.0f};
    o->transform.rotation = {10.0f, 20.0f, 0.0f};  // オンなら使わない
    o->light.target = {300.0f, 0.0f, 0.0f};
    // オフ: 回転のまま
    CHECK(evaluate(s, 0.0).objects[0].transform.rotation.y == doctest::Approx(20.0f));
    o->light.aim = true;
    // 位置にキー: どの時間も位置から注視点へ照らす
    s.animation.push_back(Track{id + ".position", {Key{0.0, {0.0f, -500.0f, -600.0f}, Ease::Linear, {}, {}},
                                                   Key{1.0, {-400.0f, -200.0f, -300.0f}, Ease::Linear, {}, {}}}});
    for (const double t : {0.0, 0.5, 1.0}) {
        const Scene e = evaluate(s, t);
        const Object& l = e.objects[0];
        check_vec(light_forward(l.transform.rotation), text3d::normalize(l.light.target - l.transform.position), 1e-3f);
    }
    // 注視点にもキーを打てる
    CHECK(property_info(s, id + ".light.target").dims == 3);
    s.animation.push_back(Track{id + ".light.target", {Key{0.0, {300.0f, 0.0f, 0.0f}, Ease::Linear, {}, {}},
                                                       Key{1.0, {-300.0f, 0.0f, 0.0f}, Ease::Linear, {}, {}}}});
    const Scene e = evaluate_frame(s, 1.0);
    check_vec(light_forward(e.objects[0].transform.rotation),
              text3d::normalize(Vec3{-300.0f, 0.0f, 0.0f} - Vec3{-400.0f, -200.0f, -300.0f}), 1e-3f);
    // ポイントライトは向きが無いので回転を変えない
    o->light.type = LightType::Point;
    CHECK(evaluate(s, 0.0).objects[0].transform.rotation.y == doctest::Approx(20.0f));
}

TEST_CASE("ライト: 注視点はオンか値があるときだけ書き、読み戻せる (M2-3)") {
    Scene s;
    const std::string id = add_light(s, LightType::Spot);
    const std::string plain = write_scene(s);
    CHECK(plain.find("\"aim\"") == std::string::npos);
    CHECK(plain.find("\"target\"") == std::string::npos);
    s.objects[0].light.aim = true;
    s.objects[0].light.target = {1.0f, 2.0f, 3.0f};
    Scene back;
    REQUIRE(parse_scene(write_scene(s), back).ok);
    CHECK(back.objects[0].light.aim);
    check_vec(back.objects[0].light.target, {1.0f, 2.0f, 3.0f});
    CHECK(write_scene(back) == write_scene(s));
}

TEST_CASE("ライト: 大気の太陽 (M2-22) は空の太陽と同じ向きから照らし、既定のキーライトは消える") {
    Scene s;
    s.environment.preset = text3d::EnvPreset::Atmosphere;
    s.environment.rotation = 70.0f;
    s.environment.adjust.tilt_x = 15.0f;
    s.environment.adjust.tilt_z = -25.0f;
    s.environment.atmosphere.sky.sun_elevation = 25.0f;
    LightRig rig = resolve_lights(s);
    REQUIRE(rig.lights.size() == 1);
    CHECK(rig.sun);
    CHECK_FALSE(rig.fallback);
    CHECK(rig.lights[0].type == LightType::Directional);
    CHECK(rig.lights[0].shadows);
    CHECK(rig.lights[0].source_radius == doctest::Approx(std::tan(0.5f * 3.14159265f / 180.0f)));
    // 照らしてくる向きを環境で読むと、太陽の向きになる
    check_vec(text3d::environment_direction(-rig.lights[0].forward, 70.0f, s.environment.adjust),
              text3d::atmosphere_sun_direction(s.environment.sky()), 1e-4f);
    const Vec3 plain = rig.lights[0].radiance;
    check_vec(plain, text3d::atmosphere_sun_light(s.environment.sky()));
    // 環境の明るさ・色・太陽の光の強さが掛かる
    s.environment.intensity = 2.0f;
    s.environment.atmosphere.sun_intensity = 0.25f;
    s.environment.adjust.tint = {1.0f, 0.0f, 1.0f};
    rig = resolve_lights(s);
    check_vec(rig.lights[0].radiance, {plain.x * 0.5f, 0.0f, plain.z * 0.5f});

    // ほかのライトの前に入る
    add_light(s, LightType::Point);
    rig = resolve_lights(s);
    REQUIRE(rig.lights.size() == 2);
    CHECK(rig.lights[0].type == LightType::Directional);
    // 沈めば照らさない (既定のキーライトも出ない)
    s.objects.clear();
    s.environment.atmosphere.sky.sun_elevation = -10.0f;
    rig = resolve_lights(s);
    CHECK(rig.lights.empty());
    CHECK_FALSE(rig.sun);
    CHECK_FALSE(rig.fallback);
    // 「太陽で照らす」がオフ・画像の環境・ほかの景色なら今までどおり
    s.environment.atmosphere.sun_light = false;
    CHECK(resolve_lights(s).fallback);
    s.environment.atmosphere.sun_light = true;
    s.environment.file.path = "a.hdr";
    CHECK(resolve_lights(s).fallback);
    s.environment.file = {};
    s.environment.preset = text3d::EnvPreset::Sky;
    CHECK(resolve_lights(s).fallback);
}

TEST_CASE("アニメ: 大気の値にキーを打てる。一覧には大気を選んでいるときだけ出る (M2-22)") {
    Scene s;
    const auto listed = [&s] {
        const std::vector<std::string> all = list_properties(s);
        return std::count_if(all.begin(), all.end(), [](const std::string& t) { return t.rfind("environment.atmosphere.", 0) == 0; });
    };
    CHECK(listed() == 0);
    s.environment.preset = text3d::EnvPreset::Atmosphere;
    CHECK(listed() == 7);
    CHECK(property_info(s, "environment.atmosphere.ground").dims == 3);
    s.animation.push_back(Track{"environment.atmosphere.sun_elevation", {Key{0.0, {0.0f}, Ease::Linear, {}, {}}, Key{1.0, {60.0f}, Ease::Linear, {}, {}}}});
    CHECK(evaluate(s, 0.5).environment.atmosphere.sky.sun_elevation == doctest::Approx(30.0f));
}
