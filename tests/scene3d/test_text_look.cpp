#include <doctest.h>

#include <algorithm>

#include "scene3d/frame.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/text_look.hpp"

using namespace scene3d;

namespace {
TextLook sample_look() {
    TextLook look;
    look.text.string = "大当り";
    look.text.size = 200.0f;
    look.text.depth = 40.0f;
    look.bevel.width = 6.0f;
    look.bevel.depth = 6.0f;
    look.face_material = text3d::MaterialPreset::Gold;
    look.side_material = text3d::MaterialPreset::Silver;
    look.border_count = 2;
    look.borders[0].width = 12.0f;
    look.borders[0].material = text3d::MaterialPreset::BlackPlastic;
    look.borders[1].width = 8.0f;
    look.borders[1].material = text3d::MaterialPreset::Silver;
    look.borders[1].color = {1.0f, 0.0f, 0.5f};
    look.borders[1].glow = 2.0f;
    return look;
}
}  // namespace

TEST_CASE("ダイアログの文字: オブジェクトと質感を作る") {
    const TextLook look = sample_look();
    const Object o = make_text_object(look);
    CHECK(o.id == kTextObjectId);
    CHECK(o.type == ObjectType::Text);
    CHECK(o.text.string == "大当り");
    REQUIRE(o.borders.size() == 2);  // 数で切る (3, 4 本目は使わない)
    CHECK(o.borders[0].width == 12.0f);

    Scene stage = make_default_stage(Settings{});
    const Scene s = compose_text_scene(stage, look);
    CHECK(validate(s).empty());
    REQUIRE(s.objects.size() == 1);
    const text3d::MeshMaterials m = object_materials(s, s.objects[0]);
    const text3d::PbrMaterial silver = text3d::preset_material(text3d::MaterialPreset::Silver);
    CHECK(m.text.side.base_color.x == doctest::Approx(silver.base_color.x));
    CHECK(m.text.back.base_color.x == doctest::Approx(silver.base_color.x));
    // 縁取り 2: 銀に色を掛け、色 × 発光で光る
    CHECK(m.borders[1].front.base_color.y == doctest::Approx(0.0f));
    CHECK(m.borders[1].front.base_color.x == doctest::Approx(silver.base_color.x));
    CHECK(m.borders[1].front.emission.x == doctest::Approx(2.0f));
    CHECK(m.borders[1].front.emission.z == doctest::Approx(1.0f));
}

TEST_CASE("ダイアログの文字: シーンの文字は使わず、空のオブジェクトは残す") {
    Scene stage = make_default_scene(Settings{});  // 文字 o1 入り
    Object empty;
    empty.id = "g1";
    empty.type = ObjectType::Empty;
    stage.objects.push_back(empty);
    TextLook look = sample_look();
    look.border_count = 99;  // 上限で切る
    const Scene s = compose_text_scene(stage, look);
    CHECK(std::count_if(s.objects.begin(), s.objects.end(), [](const Object& o) { return o.type == ObjectType::Text; }) == 1);
    CHECK(find_object(s, "g1") != nullptr);
    CHECK(find_object(s, "o1") == nullptr);
    CHECK(find_object(s, kTextObjectId)->borders.size() == static_cast<std::size_t>(text3d::kMaxBorderLayers));
    CHECK(validate(s).empty());
    // 2 回まとめても質感が増えない
    const Scene again = compose_text_scene(s, look);
    CHECK(again.materials.size() == s.materials.size());
}

TEST_CASE("ダイアログの文字: 質感の値だけ変えても形の鍵は同じ") {
    TextLook a = sample_look();
    TextLook b = a;
    b.face_material = text3d::MaterialPreset::Chrome;
    b.borders[0].color = {0.2f, 0.2f, 0.2f};
    b.roughness_scale = 2.0f;
    CHECK(make_text_shape_request(make_text_object(a), ShapeQuality::Final).key ==
          make_text_shape_request(make_text_object(b), ShapeQuality::Final).key);
    b.bevel.profile = text3d::BevelProfile::Step;
    CHECK(make_text_shape_request(make_text_object(a), ShapeQuality::Final).key !=
          make_text_shape_request(make_text_object(b), ShapeQuality::Final).key);
}

TEST_CASE("ダイアログの文字: 粗さの倍率") {
    const Material m = make_preset_material("x", text3d::MaterialPreset::Gold, 2.0f);
    const text3d::PbrMaterial gold = text3d::preset_material(text3d::MaterialPreset::Gold);
    CHECK(m.roughness == doctest::Approx(std::min(gold.roughness * 2.0f, 1.0f)));
    const Material zero = make_preset_material("y", text3d::MaterialPreset::Gold, -1.0f);
    CHECK(zero.roughness == 0.0f);
}
