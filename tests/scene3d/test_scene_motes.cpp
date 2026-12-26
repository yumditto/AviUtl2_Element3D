// 空気中の浮遊物のオブジェクト (M2-56): 保存・キー・描画に渡す値・選択
#include <doctest.h>

#include <cmath>
#include <string>

#include "scene3d/animation.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/motes.hpp"
#include "scene3d/scene.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"

using namespace scene3d;

TEST_CASE("浮遊物: 全部の値が保存して戻る") {
    Scene s = make_default_stage({});
    const std::string id = add_motes(s, MotesPreset::Snow);
    Object& o = s.objects.back();
    CHECK(o.name == "雪");
    CHECK_FALSE(has_shape(o));  // 形 (メッシュ) は無い
    MotesProps& m = o.motes;
    m.shape = text3d::VolumeShape::Cylinder;
    m.size = {100.0f, 200.0f, 300.0f};
    m.edge = 11.0f;
    m.count = 1234.0f;
    m.seed = 56;
    m.mote_size = 7.5f;
    m.size_random = 12.0f;
    m.color = {0.1f, 0.2f, 0.3f};
    m.opacity = 13.0f;
    m.soft = 14.0f;
    m.flow = {1.0f, 2.0f, 3.0f};
    m.flow_random = 15.0f;
    m.sway = 16.0f;
    m.sway_speed = 17.0f;
    m.twinkle = 18.0f;
    m.twinkle_speed = 19.0f;
    m.light = 20.0f;
    m.anisotropy = -21.0f;
    m.ambient = 22.0f;
    m.glow_color = {0.4f, 0.5f, 0.6f};
    m.glow = 23.0f;
    m.flow_moved = {9.0f, 9.0f, 9.0f};
    const std::string text = write_scene(s);
    Scene back;
    REQUIRE(parse_scene(text, back).ok);
    CHECK(write_scene(back) == text);
    const Object* r = find_object(back, id);
    REQUIRE(r);
    CHECK((r->type == ObjectType::Motes));
    CHECK((r->motes.shape == text3d::VolumeShape::Cylinder));
    CHECK(r->motes.size.z == doctest::Approx(300.0f));
    CHECK(r->motes.edge == doctest::Approx(11.0f));
    CHECK(r->motes.count == doctest::Approx(1234.0f));
    CHECK(r->motes.seed == 56);
    CHECK(r->motes.mote_size == doctest::Approx(7.5f));
    CHECK(r->motes.size_random == doctest::Approx(12.0f));
    CHECK(r->motes.color.y == doctest::Approx(0.2f));
    CHECK(r->motes.opacity == doctest::Approx(13.0f));
    CHECK(r->motes.soft == doctest::Approx(14.0f));
    CHECK(r->motes.flow.y == doctest::Approx(2.0f));
    CHECK(r->motes.flow_random == doctest::Approx(15.0f));
    CHECK(r->motes.sway == doctest::Approx(16.0f));
    CHECK(r->motes.sway_speed == doctest::Approx(17.0f));
    CHECK(r->motes.twinkle == doctest::Approx(18.0f));
    CHECK(r->motes.twinkle_speed == doctest::Approx(19.0f));
    CHECK(r->motes.light == doctest::Approx(20.0f));
    CHECK(r->motes.anisotropy == doctest::Approx(-21.0f));
    CHECK(r->motes.ambient == doctest::Approx(22.0f));
    CHECK(r->motes.glow_color.y == doctest::Approx(0.5f));
    CHECK(r->motes.glow == doctest::Approx(23.0f));
    CHECK(r->motes.flow_moved.x == 0.0f);  // 時間で決まる値は書かない
}

TEST_CASE("浮遊物: 値にキーを打てて、速さのキーは足した量だけ進む") {
    Scene s = make_default_stage({});
    const std::string id = add_motes(s, MotesPreset::Snow);
    int count = 0;
    for (const std::string& target : list_properties(s)) {
        if (target.rfind(id + ".motes.", 0) != 0) continue;
        ++count;
        const std::string name = target.substr(id.size() + 7);
        CHECK(property_info(s, target).dims == (name == "size" || name == "color" || name == "glow_color" || name == "flow" ? 3 : 1));
    }
    CHECK(count == 19);
    Scene shown = evaluate_frame(s, 2.0);
    const Object* o = find_object(shown, id);
    REQUIRE(o);
    CHECK(o->motes.flow_moved.y == doctest::Approx(320.0f));  // 下へ 160 px/秒
    CHECK(o->motes.sway_turned == doctest::Approx(180.0f));
    // 速さを 0 から 100 に変えると、2 秒で 100 px (今の速さ × 時間なら 200)
    Track t;
    t.target = id + ".motes.flow";
    t.keys = {Key(0.0, {0.0f, 0.0f, 0.0f}), Key(2.0, {0.0f, 100.0f, 0.0f})};
    s.animation.push_back(t);
    CHECK(validate(s).empty());
    shown = evaluate_frame(s, 2.0);
    o = find_object(shown, id);
    REQUIRE(o);
    CHECK(o->motes.flow.y == doctest::Approx(100.0f));
    CHECK(o->motes.flow_moved.y == doctest::Approx(100.0f).epsilon(0.02));
}

TEST_CASE("浮遊物: 描画に渡す値") {
    MotesProps m = motes_preset(MotesPreset::Dust);
    m.count = 100.4f;
    m.light = 150.0f;
    m.ambient = 50.0f;
    const MotesLook l = motes_look(m, {0.2f, 0.2f, 0.4f}, {0.1f, 0.0f, 0.0f});
    CHECK(l.visible());
    CHECK(l.params.count == 100);
    CHECK(l.params.half.x == doctest::Approx(800.0f));
    CHECK(l.light == doctest::Approx(1.5f));
    CHECK(l.ambient.x == doctest::Approx(0.15f));
    CHECK(l.ambient.z == doctest::Approx(0.2f));
    CHECK(l.glow.x == 0.0f);
    m.opacity = 0.0f;
    CHECK_FALSE(motes_look(m, {}, {}).visible());
    // おかしな値でも落ちない・大きくなりすぎない
    m.opacity = 1e9f;
    m.size = {0.0f, -5.0f, std::nanf("")};
    m.count = 1e12f;
    m.mote_size = std::nanf("");
    m.flow_moved.x = std::nanf("");
    const MotesLook bad = motes_look(m, {}, {});
    CHECK(bad.params.count == text3d::kMaxMotes);
    CHECK(bad.params.half.x > 0.0f);
    CHECK(std::isfinite(bad.params.half.z));
    CHECK(std::isfinite(bad.params.size));
    CHECK(bad.params.opacity == doctest::Approx(1.0f));
    for (const text3d::Mote& o : text3d::make_motes(bad.params)) {
        if (!std::isfinite(o.position.x + o.position.y + o.position.z + o.alpha + o.size)) FAIL("粒の値がおかしい");
    }
}

TEST_CASE("浮遊物: 視点で粒の近くをクリックすると選べる") {
    Scene s;
    const std::string id = add_motes(s, MotesPreset::Glow);
    Object& o = s.objects.back();
    o.motes.count = 1.0f;
    o.motes.edge = 0.0f;
    o.motes.twinkle = 0.0f;
    o.motes.size = {200.0f, 200.0f, 200.0f};
    const FrameCamera cam = make_frame_camera(static_cast<const Camera*>(nullptr), 1920.0f, 1080.0f, 1080.0f);
    const std::vector<text3d::Mote> motes = text3d::make_motes(motes_look(o.motes, {}, {}).params);
    REQUIRE(motes.size() == 1);
    const Vec3 p = motes.front().position;
    const text3d::Vec4 c = cam.view_proj * text3d::Vec4{p.x, p.y, p.z, 1.0f};
    const float x = (0.5f + 0.5f * c.x / c.w) * 1920.0f, y = (0.5f - 0.5f * c.y / c.w) * 1080.0f;
    CHECK(pick_motes(s, cam, 1920.0f, 1080.0f, x, y) == id);
    CHECK(pick_motes(s, cam, 1920.0f, 1080.0f, x + 6.0f, y) == id);
    CHECK(pick_motes(s, cam, 1920.0f, 1080.0f, x + 60.0f, y).empty());
    s.objects.back().visible = false;
    CHECK(pick_motes(s, cam, 1920.0f, 1080.0f, x, y).empty());
}
