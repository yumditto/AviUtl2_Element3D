#include <doctest.h>

#include <algorithm>
#include <string>

#include "camera_helpers.hpp"
#include "material_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/camera_object.hpp"
#include "scene3d/frame.hpp"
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
    REQUIRE(s.objects.size() == 2);  // 文字とカメラ (M2-1)
    CHECK(s.objects[0].type == ObjectType::Text);
    CHECK(s.objects[1].type == ObjectType::Camera);
    CHECK(s.objects[0].text.size == doctest::Approx(180.0f));
    REQUIRE(active_camera(s).has_value());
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
    Object light;
    light.id = "l1";
    light.type = ObjectType::Light;
    light.light.type = LightType::Spot;
    light.light.intensity = 0.7f;
    light.light.feather = 12.5f;
    light.parent = "g1";
    s.objects.push_back(light);
    Object area;
    area.id = "l2";
    area.type = ObjectType::Light;
    area.light.type = LightType::Area;
    area.light.area_shape = AreaShape::Disc;
    area.light.falloff = LightFalloff::Smooth;
    area.light.width = 123.0f;
    s.objects.push_back(area);
    s.next_id = 3;
    s.environment.preset = text3d::EnvPreset::Neon;
    s.environment.rotation = 33.3f;
    s.environment.background = {true, 0.25f, 0.6f, 0.8f};
    s.environment.preset = text3d::EnvPreset::Atmosphere;
    s.environment.atmosphere.sky = {4.5f, 2.0f, 1.5f, 3.0f, 0.5f, {0.25f, 0.5f, 0.75f}};
    s.environment.atmosphere.sun_light = false;
    s.environment.atmosphere.sun_intensity = 1.25f;
    s.environment.atmosphere.sun_shadows = false;
    s.environment.adjust = {12.0f, -7.5f, 0.5f, 1.5f, {1.0f, 0.75f, 0.5f}, 0.25f, 1.75f};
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
    const Object* bl = find_object(back, "l1");
    REQUIRE(bl);
    CHECK(bl->type == ObjectType::Light);
    CHECK(bl->light.type == LightType::Spot);
    CHECK(bl->light.intensity == 0.7f);
    CHECK(bl->light.feather == 12.5f);
    CHECK(bl->parent == "g1");
    const Object* ba = find_object(back, "l2");
    REQUIRE(ba);
    CHECK(ba->light.type == LightType::Area);
    CHECK(ba->light.area_shape == AreaShape::Disc);
    CHECK(ba->light.falloff == LightFalloff::Smooth);
    CHECK(ba->light.width == 123.0f);
    CHECK(back.environment.rotation == 33.3f);
    CHECK(back.environment.background == EnvironmentBackground{true, 0.25f, 0.6f, 0.8f});
    CHECK(back.environment.adjust == s.environment.adjust);
    CHECK(write_scene(Scene{}).find("\"adjust\"") == std::string::npos);
    CHECK(back.environment.preset == text3d::EnvPreset::Atmosphere);
    CHECK(back.environment.atmosphere == s.environment.atmosphere);
    CHECK(write_scene(Scene{}).find("\"atmosphere\"") == std::string::npos);
    CHECK(write_scene(Scene{}).find("\"background\"") == std::string::npos);  // 初めの値なら書かない (前の版と同じ文字のまま)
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
    REQUIRE(s.objects.size() == 1);  // カメラだけ (M2-1)
    CHECK(s.objects[0].type == ObjectType::Camera);
    REQUIRE(active_camera(s).has_value());
    CHECK(validate(s).empty());
}

TEST_CASE("シーン: 新しく作るシーンは、クリスタルの中を通る光と、ほかの物の映り込みを描く") {
    const Scene s = make_new_scene(Settings{});
    CHECK((s.render.preview.crystal == CrystalQuality::Standard));
    CHECK((s.render.final.crystal == CrystalQuality::High));
    CHECK((s.render.preview.reflection == ReflectionQuality::Standard));
    CHECK((s.render.final.reflection == ReflectionQuality::High));
    // 項目の無い古いシーンデータは、今までの描き方のまま
    Scene old;
    REQUIRE(parse_scene(write_scene(make_default_stage(Settings{})), old).ok);
    CHECK((old.render.preview.crystal == CrystalQuality::Light));
    CHECK((old.render.final.crystal == CrystalQuality::Light));
    CHECK((old.render.preview.reflection == ReflectionQuality::Off));
    CHECK((old.render.final.reflection == ReflectionQuality::Off));
}

TEST_CASE("シーン: 設計たたき台の例を読める") {
    const char* text = R"({
  "format": 3,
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
    REQUIRE(s.objects.size() == 2);  // 文字と、版 5 以前の cameras[] から直したカメラ (M2-1)
    CHECK(s.objects[1].type == ObjectType::Camera);
    CHECK(s.objects[1].id == "c1");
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
    r = parse_scene("{\"format\": " + std::to_string(kSceneFormat + 1) + "}", s);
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
    REQUIRE(s.objects.size() == 1);  // 版 2 以前はダイアログの文字を描いていたので、項目を足す
    CHECK(s.objects[0].id == kTextObjectId);
    r = parse_scene(R"({"format": 3})", s);
    CHECK(r.ok);
    CHECK(s.objects.empty());
}

TEST_CASE("シーン: 知らない項目・型の違いは警告して読み進める") {
    Scene s;
    const LoadResult r = parse_scene(R"({
      "format": 3, "future": 1,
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
    active_camera_object(dup)->id = "o1";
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

TEST_CASE("シーン: 新しい id は使い回さない (消しても次の番号)") {
    Scene s = make_default_scene(Settings{});
    CHECK(make_unique_id(s, "o") == "o2");
    CHECK(make_unique_id(s, "c") == "c3");  // 番号は種類をまたいで進む
    const std::string l = make_unique_id(s, "l");
    CHECK(l == "l4");
    // 作って消しても、同じ id は出てこない
    Object light;
    light.id = l;
    light.type = ObjectType::Light;
    s.objects.push_back(light);
    CHECK(remove_object(s, l));
    CHECK(make_unique_id(s, "l") == "l5");
    // 番号は保存して読み戻せる
    Scene back;
    REQUIRE(parse_scene(write_scene(s), back).ok);
    CHECK(back.next_id == s.next_id);
    CHECK(make_unique_id(back, "l") == "l6");
}

TEST_CASE("シーン: オブジェクトを消すと子は親なしになり、キーと結び付けも消える") {
    Scene s = make_default_scene(Settings{});
    Object group;
    group.id = make_unique_id(s, "o");
    group.type = ObjectType::Empty;
    s.objects.push_back(group);
    Object child;
    child.id = make_unique_id(s, "o");
    child.type = ObjectType::Empty;
    child.parent = group.id;
    s.objects.push_back(child);
    Track t;
    t.target = group.id + ".position";
    s.animation.push_back(t);
    Track other;
    other.target = child.id + ".position";
    s.animation.push_back(other);
    Control c;
    c.id = make_unique_id(s, "k");
    c.bindings.push_back(ControlBinding{group.id + ".rotation", 1, 1.0f, 0.0f});
    c.bindings.push_back(ControlBinding{child.id + ".rotation", 1, 1.0f, 0.0f});
    s.controls.push_back(c);

    CHECK(remove_object(s, group.id));
    CHECK_FALSE(remove_object(s, group.id));
    CHECK(find_object(s, group.id) == nullptr);
    REQUIRE(find_object(s, child.id) != nullptr);
    CHECK(find_object(s, child.id)->parent.empty());
    REQUIRE(s.animation.size() == 1);
    CHECK(s.animation[0].target == child.id + ".position");
    REQUIRE(s.controls[0].bindings.size() == 1);
    CHECK(s.controls[0].bindings[0].target == child.id + ".rotation");
    CHECK(validate(s).empty());
    // 消した番号は戻らない
    CHECK(make_unique_id(s, "o") != group.id);
}

TEST_CASE("シーン: 1 行に詰めて書いても読み戻せる") {
    Scene s = make_default_stage(Settings{});
    s.environment.file = make_asset_path("C:\\画像\\studio.hdr", "");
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

TEST_CASE("シーン: 環境の解像度は 1024 でなければ書き、1024・2048・4096 にそろえる") {
    Scene s = make_default_stage(Settings{});
    CHECK(write_scene(s).find("resolution") == std::string::npos);
    for (const auto& [value, expected] : {std::pair{4096, 4096}, {2048, 2048}, {3000, 2048}, {100000, 4096}, {-5, 1024}}) {
        s.environment.resolution = value;
        Scene back;
        REQUIRE(parse_scene(write_scene(s), back).ok);
        CHECK(back.environment.resolution == expected);
    }
}

TEST_CASE("シーン: カメラの傾きは 0 でなければ書き、読み戻せる") {
    Scene s = make_default_scene(Settings{});
    REQUIRE(active_camera_object(s));
    CHECK(write_scene(s).find("\"roll\"") == std::string::npos);
    active_camera_object(s)->camera.roll = 12.5f;
    Scene back;
    REQUIRE(parse_scene(write_scene(s), back).ok);
    REQUIRE(active_camera_object(back));
    CHECK(active_camera_object(back)->camera.roll == doctest::Approx(12.5f));
}

TEST_CASE("シーン: すき間の陰り・被写界深度を書いて読み戻せる (無い古いシーンは既定値)") {
    Scene s = make_default_scene(Settings{});
    s.effects.ao.strength = 0.6f;
    s.effects.ao.radius = 40.0f;
    REQUIRE(active_camera_object(s));
    active_camera_object(s)->camera.aperture = 12.0f;
    active_camera_object(s)->camera.focus = 900.0f;
    active_camera_object(s)->camera.focus_range = 50.0f;
    active_camera_object(s)->camera.focus_falloff = 300.0f;
    Scene back;
    REQUIRE(parse_scene(write_scene(s), back).ok);
    CHECK(back.effects.ao.strength == doctest::Approx(0.6f));
    CHECK(back.effects.ao.radius == doctest::Approx(40.0f));
    CHECK(active_camera_object(back)->camera.aperture == doctest::Approx(12.0f));
    CHECK(active_camera_object(back)->camera.focus == doctest::Approx(900.0f));
    CHECK(active_camera_object(back)->camera.focus_range == doctest::Approx(50.0f));
    CHECK(active_camera_object(back)->camera.focus_falloff == doctest::Approx(300.0f));

    // ao の無い古いシーン
    std::string text = write_scene(make_default_scene(Settings{}));
    const std::size_t at = text.find("\"ao\"");
    REQUIRE(at != std::string::npos);
    const std::size_t close = text.find('}', text.find('{', at));
    std::size_t from = at;
    while (from > 0 && text[from - 1] != ',') --from;
    text.erase(from - 1, close + 1 - (from - 1));
    Scene old;
    REQUIRE(parse_scene(text, old).ok);
    CHECK(old.effects.ao.strength == doctest::Approx(0.0f));
}

TEST_CASE("シーン: 削除した効果の「影」は警告せずに捨てる (キー・結び付けも)") {
    const char* text = R"({
  "format": 2,
  "effects": { "exposure": 1, "shadow": { "opacity": 0.5, "color": [0.1, 0.2, 0.3], "distance": 30, "angle": 120, "blur": 4 } },
  "cameras": [ { "id": "c1", "position": [0, 0, -1000], "target": [0, 0, 0], "fov": 40 } ],
  "animation": [
    { "target": "effects.shadow.opacity", "keys": [ { "t": 0, "v": 0 }, { "t": 1, "v": 1 } ] },
    { "target": "c1.fov", "keys": [ { "t": 0, "v": 30 }, { "t": 1, "v": 50 } ] }
  ],
  "controls": [ { "id": "k2", "name": "濃さ", "bindings": [ { "target": "effects.shadow.blur" }, { "target": "c1.fov" } ] } ]
})";
    Scene s;
    const LoadResult r = parse_scene(text, s);
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(r.warnings.empty());
    REQUIRE(s.animation.size() == 1);
    CHECK(s.animation[0].target == "c1.fov");
    REQUIRE(s.controls.size() == 1);
    REQUIRE(s.controls[0].bindings.size() == 1);
    CHECK(s.controls[0].bindings[0].target == "c1.fov");
    CHECK(write_scene(s).find("\"shadow\"") == std::string::npos);
}

TEST_CASE("アニメ: すき間の陰り・ピントの値もキーを打てる") {
    Scene s = make_default_scene(Settings{});
    s.animation.push_back(Track{"effects.ao.strength", {Key{0.0, {0.0f}, Ease::Linear, {}, {}}, Key{1.0, {1.0f}, Ease::Linear, {}, {}}}});
    s.animation.push_back(Track{active_camera_object(s)->id + ".focus_range", {Key{0.0, {10.0f}, Ease::Linear, {}, {}}, Key{1.0, {30.0f}, Ease::Linear, {}, {}}}});
    CHECK(validate(s).empty());
    const Scene at = evaluate(s, 0.5);
    CHECK(at.effects.ao.strength == doctest::Approx(0.5f));
    CHECK(active_camera_object(at)->camera.focus_range == doctest::Approx(20.0f));
}

TEST_CASE("シーン: 版 1 → 2 の読み替え") {
    // 版 1: 既定のシーンの文字 (o1) が残っていた (描かれていなかった)。版 2 では消し、そのキーと親子も外す
    const char* v1 = R"({
      "format": 1,
      "materials": [ { "id": "m1", "preset": "gold" } ],
      "objects": [
        { "id": "o1", "type": "text", "text": { "string": "3D" }, "materials": { "front": "m1" } },
        { "id": "e7", "type": "empty", "parent": "o1" }
      ],
      "cameras": [ { "id": "c1" } ],
      "animation": [
        { "target": "o1.position", "keys": [ { "t": 0, "v": [0, 0, 0] } ] },
        { "target": "c1.fov", "keys": [ { "t": 0, "v": 40 } ] }
      ],
      "environment": { "preset": "studio", "file": "D:\\素材\\sky.hdr" }
    })";
    Scene s;
    const LoadResult r = parse_scene(v1, s);
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(r.warnings.empty());
    REQUIRE(s.objects.size() == 3);
    CHECK(s.objects[0].id == kTextObjectId);  // 版 3 へ: ダイアログの文字の項目を先頭に足す
    CHECK(s.objects[1].id == "e7");
    CHECK(s.objects[1].parent.empty());
    CHECK(s.objects[2].id == "c1");  // 版 6 へ: カメラはオブジェクト
    REQUIRE(s.animation.size() == 1);
    CHECK(s.animation[0].target == "c1.fov");
    CHECK(s.materials.size() == 1);  // 質感は残す
    // 環境の画像: 文字列 1 つ → 絶対パスとして持つ
    CHECK(s.environment.file.path == "D:\\素材\\sky.hdr");
    CHECK(s.environment.file.absolute == "D:\\素材\\sky.hdr");
    // 次の id は今ある番号より大きい
    CHECK(s.next_id == 8);
    // 書くと今の版
    const std::string out = write_scene(s);
    CHECK(out.find("\"format\": " + std::to_string(kSceneFormat)) != std::string::npos);
    Scene back;
    REQUIRE(parse_scene(out, back).ok);
    CHECK(write_scene(back) == out);
}

TEST_CASE("シーン: 版 2 ではエディタで足した文字とダイアログの文字の項目を残す") {
    Scene s = test::stage_without_camera();
    Object slot;
    slot.id = kTextObjectId;
    slot.type = ObjectType::Text;
    slot.name = "見出し";
    slot.text.string = "ダイアログの文字";  // 文字と位置はダイアログが持つので書かない
    slot.transform.position = {10.0f, 0.0f, 0.0f};
    s.objects.push_back(slot);
    Object added;
    added.id = make_unique_id(s, "o");
    added.type = ObjectType::Text;
    added.text.string = "サブ";
    s.objects.push_back(added);
    Scene back;
    const LoadResult r = parse_scene(write_scene(s), back);
    REQUIRE_MESSAGE(r.ok, r.error);
    REQUIRE(back.objects.size() == 2);
    CHECK(back.objects[0].id == kTextObjectId);
    CHECK(back.objects[0].name == "見出し");
    CHECK(back.objects[0].text.string.empty());
    CHECK(back.objects[0].transform.position.x == 0.0f);
    CHECK(back.objects[0].transform.pivot.y == 0.0f);
    CHECK(write_scene(s).find("ダイアログの文字") == std::string::npos);
    CHECK(back.objects[1].text.string == "サブ");
}

TEST_CASE("シーン: ダイアログの文字の項目はピボットだけ書く (0 なら書かない)") {
    Scene s = test::stage_without_camera();
    Object slot;
    slot.id = kTextObjectId;
    slot.type = ObjectType::Text;
    slot.transform.position = {10.0f, 0.0f, 0.0f};
    slot.transform.pivot = {0.0f, -40.0f, 0.0f};
    s.objects.push_back(slot);
    const std::string out = write_scene(s);
    CHECK(out.find("\"pivot\"") != std::string::npos);
    Scene back;
    REQUIRE(parse_scene(out, back).ok);
    CHECK(back.objects[0].transform.pivot.y == -40.0f);
    CHECK(back.objects[0].transform.position.x == 0.0f);
    CHECK(write_scene(back) == out);
}

TEST_CASE("外部ファイルのパス: プロジェクトからの相対で持ち、絶対パスを予備にする") {
    CHECK(is_absolute_path("C:\\a\\b.hdr"));
    CHECK(is_absolute_path("c:/a/b.hdr"));
    CHECK(is_absolute_path("\\\\server\\share\\x.glb"));
    CHECK_FALSE(is_absolute_path("素材\\x.glb"));
    CHECK(normalize_path("C:/a/./b/../c.hdr") == "C:\\a\\c.hdr");
    CHECK(parent_directory("C:\\作品\\動画.aup2") == "C:\\作品");
    CHECK(relative_path("C:\\作品", "C:\\作品\\素材\\空.hdr") == "素材\\空.hdr");
    CHECK(relative_path("C:\\作品\\今回", "c:\\作品\\共通\\空.hdr") == "..\\共通\\空.hdr");  // ドライブの大小は区別しない
    CHECK(relative_path("C:\\作品", "D:\\素材\\空.hdr").empty());  // ドライブが違えば相対にできない

    const AssetPath a = make_asset_path("C:\\作品\\素材\\空.hdr", "C:\\作品\\動画.aup2");
    CHECK(a.path == "素材\\空.hdr");
    CHECK(a.absolute == "C:\\作品\\素材\\空.hdr");
    // プロジェクトをフォルダごと移すと、相対の方で見つかる。元の場所は予備
    const std::vector<std::string> moved = asset_candidates(a, "E:\\移した\\動画.aup2");
    REQUIRE(moved.size() == 2);
    CHECK(moved[0] == "E:\\移した\\素材\\空.hdr");
    CHECK(moved[1] == "C:\\作品\\素材\\空.hdr");
    // まだ保存していないプロジェクト: 絶対パスのまま
    const AssetPath unsaved = make_asset_path("D:\\素材\\空.hdr", "");
    CHECK(unsaved.path == "D:\\素材\\空.hdr");
    CHECK(asset_candidates(unsaved, "").size() == 1);
    CHECK(asset_file_name(a) == "空.hdr");
    // シーンに書いて読み戻せる
    Scene s = make_default_stage(Settings{});
    s.environment.file = a;
    Scene back;
    REQUIRE(parse_scene(write_scene(s), back).ok);
    CHECK(back.environment.file == a);
}

TEST_CASE("シーン: 版 2 → 3 はダイアログの文字の項目を足す (版 3 は項目が無ければ文字なし)") {
    Scene s;
    REQUIRE(parse_scene(R"({"format": 2, "objects": [ { "id": "o1", "type": "shape" } ]})", s).ok);
    REQUIRE(s.objects.size() == 2);
    CHECK(s.objects[0].id == kTextObjectId);
    // もう項目があれば足さない (場所もそのまま)
    REQUIRE(parse_scene(R"({"format": 2, "objects": [ { "id": "o1", "type": "shape" }, { "id": "_text", "type": "text" } ]})", s).ok);
    REQUIRE(s.objects.size() == 2);
    CHECK(s.objects[1].id == kTextObjectId);
    REQUIRE(parse_scene(R"({"format": 3, "objects": [ { "id": "o1", "type": "shape" } ]})", s).ok);
    CHECK(s.objects.size() == 1);
}

TEST_CASE("シーン: 版 3 以前のライト (lights[]) はオブジェクトにし、キーの名前と向きを直す") {
    Scene s;
    const LoadResult r = parse_scene(R"({
      "format": 3, "next_id": 3,
      "objects": [ { "id": "o1", "type": "shape" } ],
      "lights": [ { "id": "l2", "name": "キーライト", "type": "directional", "color": [1, 0.5, 0.25], "intensity": 1.5,
                    "position": [0, -500, -500], "direction": [0, 0, 1], "cone": 30 } ],
      "animation": [ { "target": "l2.intensity", "keys": [ { "t": 0, "v": [1] }, { "t": 1, "v": [2] } ] },
                     { "target": "l2.direction", "keys": [ { "t": 0, "v": [1, 0, 0] } ] } ],
      "controls": [ { "id": "k1", "name": "明るさ", "bindings": [ { "target": "l2.intensity" }, { "target": "l2.direction", "index": 1 } ] } ]
    })", s);
    REQUIRE_MESSAGE(r.ok, r.error);
    const Object* l = find_object(s, "l2");
    REQUIRE(l);
    CHECK(l->type == ObjectType::Light);
    CHECK(l->name == "キーライト");
    CHECK(l->light.type == LightType::Directional);
    CHECK(l->light.intensity == 1.5f);
    CHECK(l->light.color.y == 0.5f);
    CHECK(l->light.falloff == LightFalloff::None);
    CHECK(l->transform.position.z == -500.0f);
    CHECK(l->transform.rotation.x == doctest::Approx(0.0f));
    CHECK(l->transform.rotation.y == doctest::Approx(0.0f));
    REQUIRE(find_track(s, "l2.light.intensity"));
    const Track* rot = find_track(s, "l2.rotation");
    REQUIRE(rot);
    CHECK(rot->keys[0].v[1] == doctest::Approx(90.0f));  // +X へ進む光 = Y に 90 度
    REQUIRE(s.controls[0].bindings.size() == 1);  // 向きの結び付けは外す
    CHECK(s.controls[0].bindings[0].target == "l2.light.intensity");
    CHECK(has_warning(r, "結び付け"));
    CHECK(validate(s).empty());
    CHECK(s.next_id >= 3);
    // 書いて読み戻すと同じ
    const std::string out = write_scene(s);
    CHECK(out.find("\"lights\"") == std::string::npos);
    Scene back;
    REQUIRE(parse_scene(out, back).ok);
    CHECK(write_scene(back) == out);
}

TEST_CASE("シーン: 版 5 以前の cameras[] はカメラのオブジェクトにする (M2-1。キー・コントロール・描画カメラはそのまま)") {
    const char* v4 = R"({
      "format": 4,
      "objects": [ { "id": "o2", "type": "shape", "shape": { "kind": "box" } } ],
      "cameras": [ { "id": "c1", "name": "正面", "position": [0, 0, -1000], "target": [0, 0, 0], "fov": 40 },
                   { "id": "c5", "name": "寄り", "position": [100, -50, -600], "target": [10, 20, 30], "fov": 25, "roll": 5,
                     "aperture": 12, "focus": 700, "focus_range": 40, "focus_falloff": 150 } ],
      "active_camera": "c5",
      "animation": [ { "target": "c5.fov", "keys": [ { "t": 0, "v": 20 }, { "t": 1, "v": 30 } ] },
                     { "target": "c5.position", "keys": [ { "t": 0, "v": [0, 0, -800] }, { "t": 1, "v": [0, 0, -400] } ] } ],
      "controls": [ { "id": "k9", "name": "寄り", "bindings": [ { "target": "c5.roll" } ] } ]
    })";
    Scene s;
    const LoadResult r = parse_scene(v4, s);
    REQUIRE_MESSAGE(r.ok, r.error);
    CHECK(r.warnings.empty());
    REQUIRE(s.objects.size() == 3);
    const Object* c5 = find_object(s, "c5");
    REQUIRE(c5);
    CHECK(c5->type == ObjectType::Camera);
    CHECK(c5->name == "寄り");
    CHECK(c5->transform.position.x == 100.0f);
    CHECK(c5->camera.target.z == 30.0f);
    CHECK(c5->camera.fov == 25.0f);
    CHECK(c5->camera.roll == 5.0f);
    CHECK(c5->camera.aperture == 12.0f);
    CHECK(c5->camera.focus == 700.0f);
    CHECK(c5->camera.focus_range == 40.0f);
    CHECK(c5->camera.focus_falloff == 150.0f);
    CHECK(active_camera_object(s) == c5);
    // キーとコントロールの行き先は同じ名前のまま
    const Scene at = evaluate(s, 0.5, std::vector<float>{7.0f});
    const std::optional<Camera> cam = active_camera(at);
    REQUIRE(cam);
    CHECK(cam->fov == doctest::Approx(25.0f));
    CHECK(cam->position.z == doctest::Approx(-600.0f));
    CHECK(cam->roll == doctest::Approx(7.0f));
    // 書くと cameras[] は無く、カメラはオブジェクト。読み戻しても同じ
    const std::string out = write_scene(s);
    CHECK(out.find("\"cameras\"") == std::string::npos);
    CHECK(out.find("\"camera\"") != std::string::npos);
    Scene back;
    REQUIRE(parse_scene(out, back).ok);
    CHECK(write_scene(back) == out);
}

TEST_CASE("カメラのオブジェクト: 親をたどったワールドの値・ワールドの値を書く・足す・置き換える (M2-1)") {
    Scene s = make_default_stage(Settings{});
    // 既定のカメラ: 正面 1000 から原点
    std::optional<Camera> c = active_camera(s);
    REQUIRE(c);
    CHECK(c->position.z == -1000.0f);
    CHECK(c->fov == 40.0f);
    // 親を付けると位置・注視点が親と一緒に動く
    const std::string g = add_group(s);
    for (Object& o : s.objects) {
        if (o.id == g) o.transform.position = {100.0f, 0.0f, 0.0f};
        if (o.type == ObjectType::Camera) o.parent = g;
    }
    c = active_camera(s);
    CHECK(c->position.x == doctest::Approx(100.0f));
    CHECK(c->target.x == doctest::Approx(100.0f));
    // ワールドの値を書くと親の座標に直す
    Camera w = *c;
    w.position = {0.0f, -200.0f, -900.0f};
    w.target = {50.0f, 0.0f, 0.0f};
    w.fov = 30.0f;
    set_world_camera(s, *active_camera_object(s), w);
    CHECK(active_camera_object(s)->transform.position.x == doctest::Approx(-100.0f));
    CHECK(active_camera_object(s)->camera.target.x == doctest::Approx(-50.0f));
    c = active_camera(s);
    CHECK(c->position.y == doctest::Approx(-200.0f));
    CHECK(c->target.x == doctest::Approx(50.0f));
    CHECK(c->fov == 30.0f);
    // 足す: 今の見え方のまま、名前に番号、描画カメラにできる
    const std::string id = add_camera(s, w, true);
    CHECK(id[0] == 'c');
    CHECK(find_object(s, id)->name == "カメラ 2");
    CHECK(active_camera_object(s)->id == id);
    CHECK(active_camera(s)->position.y == doctest::Approx(-200.0f));
    CHECK(validate(s).empty());
    // 本体のカメラで置き換える: 描画カメラの親を外して書く
    Camera host;
    host.position = {1.0f, 2.0f, -3.0f};
    override_active_camera(s, host);
    CHECK(active_camera(s)->position.z == doctest::Approx(-3.0f));
    // カメラが無ければ足す
    Scene none = test::stage_without_camera();
    CHECK_FALSE(active_camera(none));
    override_active_camera(none, host);
    REQUIRE(active_camera(none));
    CHECK(active_camera(none)->position.x == doctest::Approx(1.0f));
    // 描画カメラが無いカメラを指していれば先頭のカメラ・カメラでないものを指していれば validate が知らせる
    Scene bad = make_default_stage(Settings{});
    bad.active_camera = "c999";
    CHECK(active_camera_object(bad)->id == "c1");
    CHECK_FALSE(validate(bad).empty());
}

TEST_CASE("カメラのオブジェクト: 描画カメラを消すと残ったカメラの先頭が描画カメラになる (M2-1)") {
    Scene s = make_default_stage(Settings{});
    const std::string second = add_camera(s, Camera{}, true);
    REQUIRE(s.active_camera == second);
    s.animation.push_back(Track{second + ".fov", {}});
    REQUIRE(remove_object(s, second));
    CHECK(s.active_camera == "c1");
    CHECK(s.animation.empty());
    CHECK(validate(s).empty());
    REQUIRE(remove_object(s, "c1"));
    CHECK(s.active_camera.empty());
    CHECK_FALSE(active_camera(s));
    CHECK(validate(s).empty());
}

TEST_CASE("シーン: 版 6 以前の質感を割り当てていない前面は、金の質感を割り当てて見た目を保つ (M2-12)") {
    const std::string objects = R"("materials": [{"id": "m1", "name": "赤", "base_color": [1, 0, 0]}],
        "objects": [
            {"id": "_text", "type": "text"},
            {"id": "o1", "type": "shape", "shape": {"kind": "box"}},
            {"id": "o2", "type": "shape", "shape": {"kind": "box"}, "materials": {"front": "m1"}},
            {"id": "o3", "type": "extrude", "extrude": {"kind": "star"}, "materials": {"side": "m1"}},
            {"id": "o4", "type": "model", "model": {"materials": ["", "m1"]}},
            {"id": "o5", "type": "empty"},
            {"id": "l1", "type": "light"}
        ])";
    Scene old;
    REQUIRE(parse_scene("{\"format\": 6, \"next_id\": 9, " + objects + "}", old).ok);
    REQUIRE(old.materials.size() == 2);  // 金は 1 つを共有する
    const Material gold = old.materials.back();
    CHECK(gold.id == "m9");  // 使ったことのある番号は使わない
    const text3d::PbrMaterial want = text3d::preset_material(text3d::MaterialPreset::Gold);
    CHECK(test::same_look(resolve_material(gold), want));
    CHECK(find_object(old, kTextObjectId)->materials.front.empty());  // ダイアログの質感のまま
    CHECK(find_object(old, "o1")->materials.front == gold.id);
    CHECK(find_object(old, "o2")->materials.front == "m1");
    CHECK(find_object(old, "o3")->materials.front == gold.id);
    CHECK(find_object(old, "o3")->materials.side == "m1");
    CHECK(find_object(old, "o4")->model.materials == std::vector<std::string>{gold.id, "m1"});
    CHECK(test::same_look(object_materials(old, *find_object(old, "o1")).text.front, want));
    CHECK(validate(old).empty());
    // 書いて読み直しても増えない
    Scene again;
    REQUIRE(parse_scene(write_scene(old), again).ok);
    CHECK(again.materials.size() == 2);

    // 版 7: 割り当てなしのまま (白 (非金属))
    Scene now;
    REQUIRE(parse_scene("{\"format\": 7, " + objects + "}", now).ok);
    CHECK(now.materials.size() == 1);
    CHECK(find_object(now, "o1")->materials.front.empty());
    CHECK(test::same_look(object_materials(now, *find_object(now, "o1")).text.front,
                          text3d::preset_material(text3d::MaterialPreset::WhitePlastic)));
}
