#include <doctest.h>

#include <algorithm>
#include <string>

#include "scene3d/animation.hpp"
#include "scene3d/scene_io.hpp"

using namespace scene3d;

namespace {
bool has_warning(const LoadResult& r, std::string_view part) {
    return std::any_of(r.warnings.begin(), r.warnings.end(),
                       [&](const std::string& w) { return w.find(part) != std::string::npos; });
}
}  // namespace

TEST_CASE("シーン: 最小構成のシーン") {
    Settings st;
    st.width = 1280;
    st.height = 720;
    const Scene s = make_default_scene(st);
    CHECK(s.settings.width == 1280);
    REQUIRE(s.objects.size() == 1);
    CHECK(s.objects[0].type == ObjectType::Text);
    CHECK(s.objects[0].text.size == doctest::Approx(180.0f));
    REQUIRE(active_camera(s) != nullptr);
    CHECK(active_camera(s)->id == "c1");
    CHECK(validate(s).empty());
    const Material* gold = find_material(s, "m1");
    REQUIRE(gold != nullptr);
    CHECK(resolve_material(*gold).metallic == doctest::Approx(text3d::preset_material(text3d::MaterialPreset::Gold).metallic));
}

TEST_CASE("シーン: 書いて読み戻すと同じ") {
    Scene s = make_default_scene(Settings{});
    {
        Border b;
        b.width = 12.0f;
        b.step_back = 3.5f;
        b.thickness = 20.0f;
        b.bevel = 2.5f;
        b.bevel_profile = text3d::BevelProfile::Step;
        b.material = "m1";
        s.objects[0].borders.push_back(b);
    }
    s.objects[0].border_join = text3d::BorderJoin::Miter;
    s.objects[0].bevel.sides = text3d::BevelSides::Both;
    s.objects[0].bevel.quality = text3d::BevelQuality::Highest;
    s.objects[0].bevel.notch = text3d::BevelNotch::Sharp;
    s.effects.exposure = 1.5f;
    s.effects.bloom.intensity = 0.8f;
    s.effects.glint.rays = 6;
    s.effects.glint.spacing = 0.0f;
    s.objects[0].bevel.profile = text3d::BevelProfile::Ogee;
    s.objects[0].text.align = text3d::Align::Right;
    Object group;
    group.id = "g1";
    group.name = "グループ";
    s.objects.push_back(group);
    s.objects[0].parent = "g1";
    Light light;
    light.id = "l1";
    light.type = LightType::Spot;
    light.intensity = 0.7f;
    s.lights.push_back(light);
    s.environment.preset = text3d::EnvPreset::Neon;
    s.environment.rotation = 33.3f;
    Track track;
    track.target = "c1.position";
    track.keys.push_back(Key{0.0, {0.0f, 0.0f, -1400.0f}, Ease::OutCubic, {}, {}});
    Key bez{1.5, {0.0f, 0.0f, -1000.0f}, Ease::Bezier, {0.1f, 0.2f, 0.3f, 0.9f}, {CurvePoint{0.5f, 0.7f, 0.4f, 0.6f, 0.6f, 0.8f, true}}};
    track.keys.push_back(bez);
    s.animation.push_back(track);
    Control ctl;
    ctl.id = "k1";
    ctl.name = "登場";
    ctl.bindings.push_back(ControlBinding{"o1.rotation", 1, 3.6f, 0.0f});
    s.controls.push_back(ctl);
    REQUIRE(validate(s).empty());

    const std::string text = write_scene(s);
    Scene back;
    const LoadResult r = parse_scene(text, back);
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK_MESSAGE(r.warnings.empty(), (r.warnings.empty() ? std::string() : r.warnings.front()));
    CHECK(write_scene(back) == text);
    CHECK(back.objects[0].bevel.profile == text3d::BevelProfile::Ogee);
    CHECK(back.objects[0].parent == "g1");
    CHECK(back.lights[0].type == LightType::Spot);
    CHECK(back.environment.rotation == 33.3f);
    CHECK(back.animation[0].keys[1].ease == Ease::Bezier);
    CHECK(back.animation[0].keys[1].bezier[3] == 0.9f);
    REQUIRE(back.animation[0].keys[1].curve.size() == 1);
    CHECK(back.animation[0].keys[1].curve[0].y == 0.7f);
    CHECK(back.animation[0].keys[1].curve[0].split);
    CHECK(back.controls[0].bindings[0].scale == 3.6f);
    CHECK(back.objects[0].borders[0].step_back == 3.5f);
    CHECK(back.objects[0].borders[0].bevel_profile == text3d::BevelProfile::Step);
    CHECK(back.objects[0].border_join == text3d::BorderJoin::Miter);
    CHECK(back.objects[0].bevel.sides == text3d::BevelSides::Both);
    CHECK(back.objects[0].bevel.quality == text3d::BevelQuality::Highest);
    CHECK(back.objects[0].bevel.notch == text3d::BevelNotch::Sharp);
    CHECK(back.effects.exposure == 1.5f);
    CHECK(back.effects.bloom.intensity == 0.8f);
    CHECK(back.effects.glint.rays == 6);
    CHECK(back.effects.glint.spacing == 0.0f);
}

TEST_CASE("シーン: 文字を置かないシーン") {
    const Scene s = make_default_stage(Settings{});
    CHECK(s.objects.empty());
    REQUIRE(active_camera(s) != nullptr);
    CHECK(validate(s).empty());
}

TEST_CASE("シーン: 設計たたき台の例を読める") {
    const char* text = R"({
  "format": 1,
  "settings": { "width": 1920, "height": 1080, "fps": 60, "duration": 5.0 },
  "materials": [ { "id": "m_gold", "preset": "gold", "roughness": 0.25 } ],
  "objects": [
    { "id": "o1", "type": "text", "name": "大当り",
      "text": { "string": "大当り", "font": "源ノ角ゴシック Heavy", "size": 200, "depth": 40 },
      "bevel": { "profile": "round", "width": 6 },
      "borders": [ { "width": 12, "material": "m_gold" } ],
      "materials": { "front": "m_gold", "side": "m_gold" },
      "transform": { "position": [0, 0, 0], "rotation": [0, 0, 0], "scale": [1, 1, 1] } }
  ],
  "cameras": [ { "id": "c1", "position": [0, 0, -1000], "target": [0, 0, 0], "fov": 40, "focus": 1000 } ],
  "active_camera": "c1",
  "animation": [
    { "target": "c1.position", "keys": [ { "t": 0, "v": [0, 0, -1400], "ease": "outCubic" }, { "t": 1.5, "v": [0, 0, -1000] } ] }
  ],
  "controls": [ { "id": "k1", "name": "登場", "default": 0 } ]
})";
    Scene s;
    const LoadResult r = parse_scene(text, s);
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(r.warnings.empty());
    REQUIRE(s.objects.size() == 1);
    CHECK(s.objects[0].text.string == "大当り");
    CHECK(s.objects[0].text.font == "源ノ角ゴシック Heavy");
    CHECK(s.objects[0].bevel.width == 6.0f);
    CHECK(s.objects[0].borders.size() == 1);
    CHECK(s.objects[0].materials.side == "m_gold");
    // プリセットの値から始め、書かれた値で上書き
    const text3d::PbrMaterial gold = text3d::preset_material(text3d::MaterialPreset::Gold);
    CHECK(s.materials[0].base_color.x == gold.base_color.x);
    CHECK(s.materials[0].roughness == 0.25f);
    CHECK(s.animation[0].keys[0].ease == Ease::OutCubic);
    CHECK(s.animation[0].keys[1].v[2] == -1000.0f);
}

TEST_CASE("シーン: 版の確認") {
    Scene s;
    LoadResult r = parse_scene(R"({"objects": []})", s);
    CHECK_FALSE(r.ok);
    CHECK(r.error.find("format") != std::string::npos);
    r = parse_scene(R"({"format": 2})", s);
    CHECK_FALSE(r.ok);
    CHECK(r.error.find("新しい版") != std::string::npos);
    r = parse_scene(R"({"format": 0})", s);
    CHECK_FALSE(r.ok);
    r = parse_scene(R"([1])", s);
    CHECK_FALSE(r.ok);
    r = parse_scene("{\"format\": 1,\n\"objects\": [}", s);
    CHECK_FALSE(r.ok);
    CHECK(r.error.find("2 行") != std::string::npos);
    r = parse_scene(R"({"format": 1})", s);
    CHECK(r.ok);
    CHECK(s.objects.empty());
}

TEST_CASE("シーン: 知らない項目・型の違いは警告して読み進める") {
    Scene s;
    const LoadResult r = parse_scene(R"({
      "format": 1, "future": 1,
      "objects": [ { "id": "o1", "type": "text", "glow": 3,
                     "text": { "size": "大きい", "align": "justify" },
                     "transform": { "position": [1, 2] } },
                   { "id": "o2", "type": "sphere" } ],
      "cameras": 5,
      "animation": [ { "target": "o1.position", "keys": [ { "t": 1, "v": [1,2,3], "ease": "wobble" }, { "t": 0 } ] } ]
    })", s);
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(has_warning(r, "future"));
    CHECK(has_warning(r, "objects[0].glow"));
    CHECK(has_warning(r, "objects[0].text.size"));
    CHECK(has_warning(r, "justify"));
    CHECK(has_warning(r, "objects[0].transform.position"));
    CHECK(has_warning(r, "sphere"));
    CHECK(has_warning(r, "cameras"));
    CHECK(has_warning(r, "wobble"));
    CHECK(has_warning(r, "keys[1]"));
    // 既定値のまま
    CHECK(s.objects[0].text.size == TextShape{}.size);
    CHECK(s.objects[1].type == ObjectType::Empty);
    CHECK(s.animation[0].keys.size() == 1);
    CHECK(s.animation[0].keys[0].ease == Ease::Linear);
}

TEST_CASE("シーン: キーは時間の順に並べ直す。1 次元の値は数のままでもよい") {
    Scene s;
    const LoadResult r = parse_scene(R"({"format": 1, "cameras": [{"id": "c1"}],
      "animation": [ { "target": "c1.fov", "keys": [ { "t": 2, "v": 60 }, { "t": 0, "v": [30] }, { "t": 1, "v": 45 } ] } ] })",
                                     s);
    REQUIRE(r.ok);
    CHECK(r.warnings.empty());
    const auto& keys = s.animation[0].keys;
    REQUIRE(keys.size() == 3);
    CHECK(keys[0].t == 0.0);
    CHECK(keys[1].v[0] == 45.0f);
    CHECK(keys[2].t == 2.0);
}

TEST_CASE("シーン: 中身の矛盾を見つける") {
    Scene s = make_default_scene(Settings{});
    CHECK(validate(s).empty());

    Scene dup = s;
    dup.cameras[0].id = "o1";
    CHECK_FALSE(validate(dup).empty());

    Scene reserved = s;
    reserved.objects[0].id = "environment";
    CHECK_FALSE(validate(reserved).empty());

    Scene orphan = s;
    orphan.objects[0].parent = "nobody";
    CHECK_FALSE(validate(orphan).empty());

    Scene cycle = s;
    Object b;
    b.id = "o2";
    b.parent = "o1";
    cycle.objects.push_back(b);
    cycle.objects[0].parent = "o2";
    CHECK_FALSE(validate(cycle).empty());

    Scene missing_mat = s;
    missing_mat.objects[0].materials.side = "m9";
    CHECK_FALSE(validate(missing_mat).empty());

    Scene bad_track = s;
    bad_track.animation.push_back(Track{"o1.wobble", {}});
    CHECK_FALSE(validate(bad_track).empty());

    Scene bad_dims = s;
    bad_dims.animation.push_back(Track{"o1.position", {Key{0.0, {1.0f}, Ease::Linear, {}, {}}}});
    CHECK_FALSE(validate(bad_dims).empty());

    Scene bad_ctl = s;
    Control c;
    c.id = "k1";
    c.bindings.push_back(ControlBinding{"c1.fov", 1, 1.0f, 0.0f});
    bad_ctl.controls.push_back(c);
    CHECK_FALSE(validate(bad_ctl).empty());

    // 矛盾は読み込み時に警告になる
    Scene back;
    const LoadResult r = parse_scene(write_scene(orphan), back);
    CHECK(r.ok);
    CHECK(has_warning(r, "nobody"));
}

TEST_CASE("シーン: 使われていない id を作る") {
    const Scene s = make_default_scene(Settings{});
    CHECK(make_unique_id(s, "o") == "o2");
    CHECK(make_unique_id(s, "c") == "c2");
    CHECK(make_unique_id(s, "l") == "l1");
}

TEST_CASE("シーン: 1 行に詰めて書いても読み戻せる") {
    Scene s = make_default_stage(Settings{});
    s.environment.file = "C:\\画像\\studio.hdr";
    s.effects.bloom.intensity = 0.5f;
    const std::string line = write_scene_compact(s);
    CHECK(line.find('\n') == std::string::npos);
    CHECK(line.find('\r') == std::string::npos);
    Scene back;
    const LoadResult r = parse_scene(line, back);
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(back.environment.file == s.environment.file);
    CHECK(write_scene(back) == write_scene(s));
}

TEST_CASE("シーン: カメラの傾きは 0 でなければ書き、読み戻せる") {
    Scene s = make_default_scene(Settings{});
    REQUIRE_FALSE(s.cameras.empty());
    CHECK(write_scene(s).find("\"roll\"") == std::string::npos);
    s.cameras[0].roll = 12.5f;
    Scene back;
    REQUIRE(parse_scene(write_scene(s), back).ok);
    REQUIRE_FALSE(back.cameras.empty());
    CHECK(back.cameras[0].roll == doctest::Approx(12.5f));
}

TEST_CASE("シーン: すき間の陰り・影・被写界深度を書いて読み戻せる (無い古いシーンは既定値)") {
    Scene s = make_default_scene(Settings{});
    s.effects.ao.strength = 0.6f;
    s.effects.ao.radius = 40.0f;
    s.effects.shadow.opacity = 0.5f;
    s.effects.shadow.color = {0.1f, 0.2f, 0.3f};
    s.effects.shadow.distance = 30.0f;
    s.effects.shadow.angle = 120.0f;
    s.effects.shadow.blur = 4.0f;
    REQUIRE_FALSE(s.cameras.empty());
    s.cameras[0].aperture = 12.0f;
    s.cameras[0].focus = 900.0f;
    s.cameras[0].focus_range = 50.0f;
    s.cameras[0].focus_falloff = 300.0f;
    Scene back;
    REQUIRE(parse_scene(write_scene(s), back).ok);
    CHECK(back.effects.ao.strength == doctest::Approx(0.6f));
    CHECK(back.effects.ao.radius == doctest::Approx(40.0f));
    CHECK(back.effects.shadow.opacity == doctest::Approx(0.5f));
    CHECK(back.effects.shadow.color.z == doctest::Approx(0.3f));
    CHECK(back.effects.shadow.distance == doctest::Approx(30.0f));
    CHECK(back.effects.shadow.angle == doctest::Approx(120.0f));
    CHECK(back.effects.shadow.blur == doctest::Approx(4.0f));
    CHECK(back.cameras[0].aperture == doctest::Approx(12.0f));
    CHECK(back.cameras[0].focus == doctest::Approx(900.0f));
    CHECK(back.cameras[0].focus_range == doctest::Approx(50.0f));
    CHECK(back.cameras[0].focus_falloff == doctest::Approx(300.0f));

    // ao・shadow の無い古いシーン
    std::string text = write_scene(make_default_scene(Settings{}));
    const auto cut = [&](const std::string& key) {
        const std::size_t at = text.find("\"" + key + "\"");
        REQUIRE(at != std::string::npos);
        const std::size_t open = text.find('{', at);
        const std::size_t close = text.find('}', open);
        std::size_t from = at;
        while (from > 0 && text[from - 1] != ',') --from;
        text.erase(from - 1, close + 1 - (from - 1));
    };
    cut("ao");
    cut("shadow");
    REQUIRE(text.find("\"shadow\"") == std::string::npos);
    Scene old;
    REQUIRE(parse_scene(text, old).ok);
    CHECK(old.effects.ao.strength == doctest::Approx(0.0f));
    CHECK(old.effects.shadow.opacity == doctest::Approx(0.0f));
}

TEST_CASE("アニメ: すき間の陰り・影・ピントの値もキーを打てる") {
    Scene s = make_default_scene(Settings{});
    s.animation.push_back(Track{"effects.shadow.opacity", {Key{0.0, {0.0f}, Ease::Linear, {}, {}}, Key{1.0, {1.0f}, Ease::Linear, {}, {}}}});
    s.animation.push_back(Track{"effects.shadow.color", {Key{0.0, {0.0f, 0.0f, 0.0f}, Ease::Linear, {}, {}}, Key{1.0, {1.0f, 0.5f, 0.0f}, Ease::Linear, {}, {}}}});
    s.animation.push_back(Track{s.cameras[0].id + ".focus_range", {Key{0.0, {10.0f}, Ease::Linear, {}, {}}, Key{1.0, {30.0f}, Ease::Linear, {}, {}}}});
    CHECK(validate(s).empty());
    const Scene at = evaluate(s, 0.5);
    CHECK(at.effects.shadow.opacity == doctest::Approx(0.5f));
    CHECK(at.effects.shadow.color.y == doctest::Approx(0.25f));
    CHECK(at.cameras[0].focus_range == doctest::Approx(20.0f));
}
