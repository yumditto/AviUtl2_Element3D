// 煙・雲のオブジェクト (M2-55): 保存・キー・描画に渡す値
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

#include "scene3d/animation.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/scene.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/volume.hpp"

using namespace scene3d;

TEST_CASE("煙・雲: 全部の値が保存して戻る") {
    Scene s = make_default_stage({});
    const std::string id = add_volume(s, VolumePreset::Smoke);
    Object& o = s.objects.back();
    CHECK(o.name == "煙");
    CHECK_FALSE(has_shape(o));  // 形 (メッシュ) は無い
    VolumeProps& v = o.volume;
    v.shape = text3d::VolumeShape::Box;
    v.size = {100.0f, 200.0f, 300.0f};
    v.color = {0.1f, 0.2f, 0.3f};
    v.density = 11.0f;
    v.edge = 12.0f;
    v.noise = 13.0f;
    v.noise_size = 140.0f;
    v.detail = 3;
    v.puff = 15.0f;
    v.noise_speed = {1.0f, 2.0f, 3.0f};
    v.noise_change = 16.0f;
    v.light = 17.0f;
    v.anisotropy = -18.0f;
    v.ambient = 19.0f;
    v.shadow = 20.0f;
    v.glow_color = {0.4f, 0.5f, 0.6f};
    v.glow = 21.0f;
    v.noise_moved = {9.0f, 9.0f, 9.0f};
    const std::string text = write_scene(s);
    Scene back;
    REQUIRE(parse_scene(text, back).ok);
    CHECK(write_scene(back) == text);
    const Object* r = find_object(back, id);
    REQUIRE(r);
    CHECK((r->type == ObjectType::Volume));
    CHECK((r->volume.shape == text3d::VolumeShape::Box));
    CHECK(r->volume.size.z == doctest::Approx(300.0f));
    CHECK(r->volume.detail == 3);
    CHECK(r->volume.puff == doctest::Approx(15.0f));
    CHECK(r->volume.anisotropy == doctest::Approx(-18.0f));
    CHECK(r->volume.glow_color.y == doctest::Approx(0.5f));
    CHECK(r->volume.glow == doctest::Approx(21.0f));
    CHECK(r->volume.noise_moved.x == 0.0f);  // 時間で決まる値は書かない
}

TEST_CASE("煙・雲: 値にキーを打てて、模様は速さ × 時間だけ流れる") {
    Scene s = make_default_stage({});
    const std::string id = add_volume(s, VolumePreset::Smoke);
    int count = 0;
    for (const std::string& target : list_properties(s)) {
        if (target.rfind(id + ".volume.", 0) != 0) continue;
        ++count;
        const std::string name = target.substr(id.size() + 8);
        CHECK(property_info(s, target).dims == (name == "size" || name == "color" || name == "glow_color" || name == "noise_speed" ? 3 : 1));
    }
    CHECK(count == 15);
    Track t;
    t.target = id + ".volume.density";
    t.keys = {Key(0.0, {0.0f}), Key(2.0, {80.0f})};
    s.animation.push_back(t);
    CHECK(validate(s).empty());
    const Scene shown = evaluate_frame(s, 1.0);
    const Object* o = find_object(shown, id);
    REQUIRE(o);
    CHECK(o->volume.density == doctest::Approx(40.0f));
    CHECK(o->volume.noise_moved.y == doctest::Approx(-80.0f));  // 上へ 80 px/秒
    CHECK(o->volume.noise_turned == doctest::Approx(20.0f));
}

TEST_CASE("煙・雲: 描画に渡す値") {
    VolumeProps v = volume_preset(VolumePreset::Cloud);
    v.density = 90.0f;
    v.ambient = 50.0f;
    const VolumeLook l = volume_look(v, {0.2f, 0.2f, 0.4f}, {0.1f, 0.0f, 0.0f});
    CHECK(l.visible());
    CHECK(1.0f - std::exp(-l.params.density * kVolumeCoverDistance) == doctest::Approx(0.9f));
    CHECK(l.params.half.x == doctest::Approx(400.0f));
    CHECK(l.ambient.x == doctest::Approx(0.3f * 0.5f * kVolumeAmbientScale));
    CHECK(l.ambient.z == doctest::Approx(0.4f * 0.5f * kVolumeAmbientScale));
    CHECK(l.light == doctest::Approx(kVolumeLightScale));
    CHECK(l.glow.x == 0.0f);
    v.density = 0.0f;
    CHECK_FALSE(volume_look(v, {}, {}).visible());
    // おかしな値でも落ちない・大きくなりすぎない
    v.density = 1e9f;
    v.size = {0.0f, -5.0f, std::nanf("")};
    v.detail = 99;
    v.noise_size = 0.0f;
    const VolumeLook bad = volume_look(v, {}, {});
    CHECK(std::isfinite(bad.params.density));
    CHECK(bad.params.half.x > 0.0f);
    CHECK(bad.params.half.y > 0.0f);
    CHECK(std::isfinite(bad.params.half.z));
    CHECK(bad.params.detail == text3d::kVolumeMaxDetail);
    CHECK(bad.params.noise_size >= 1.0f);
}

TEST_CASE("煙・雲: 視点で見えている所をクリックすると選べる") {
    Scene s;
    const std::string cloud = add_volume(s, VolumePreset::Cloud);
    Object& c = s.objects.back();
    c.volume.noise = 0.0f;
    c.volume.edge = 20.0f;
    const FrameCamera cam = make_frame_camera(static_cast<const Camera*>(nullptr), 1920.0f, 1080.0f, 1080.0f);
    const float inf = std::numeric_limits<float>::infinity();
    const auto pick = [&](float x, float y, float behind) { return pick_volume(s, cam, 1920.0f, 1080.0f, x, y, behind); };
    CHECK(pick(960.0f, 540.0f, inf) == cloud);
    CHECK(pick(960.0f, 540.0f, 1500.0f) == cloud);       // 後ろの壁を隠している
    CHECK(pick(960.0f, 540.0f, 700.0f).empty());         // 手前に物がある
    CHECK(pick(960.0f, 540.0f, 760.0f).empty());         // 物の前は、まだ薄い (カメラは 1000 px 手前、雲の手前の端は 750)
    CHECK(pick(100.0f, 100.0f, inf).empty());            // 範囲の外
    // 薄ければ、後ろの物を選ぶ。後ろに何も無ければ煙を選ぶ
    c.volume.density = 5.0f;
    CHECK(pick(960.0f, 540.0f, 1500.0f).empty());
    CHECK(pick(960.0f, 540.0f, inf) == cloud);
    c.volume.density = 90.0f;
    // 手前の雲から選ぶ。隠したものは選ばない
    const std::string front = add_volume(s, VolumePreset::Smoke);
    s.objects.back().volume.noise = 0.0f;
    s.objects.back().volume.size = {400.0f, 400.0f, 400.0f};
    s.objects.back().transform.position = {0.0f, 0.0f, -600.0f};
    CHECK(pick(960.0f, 540.0f, inf) == front);
    s.objects.back().visible = false;
    CHECK(pick(960.0f, 540.0f, inf) == cloud);
    // 拡大率は濃さの見え方を変えない (大きさだけが変わる)
    s.objects.front().transform.scale = {0.5f, 0.5f, 0.5f};
    CHECK(pick(960.0f + 300.0f, 540.0f, inf).empty());
    CHECK(pick(960.0f + 100.0f, 540.0f, inf) == cloud);
    const text3d::Bounds b = volume_bounds(s.objects.front().volume);
    CHECK(b.min.x == doctest::Approx(-400.0f));
    CHECK(b.max.y == doctest::Approx(200.0f));
}
