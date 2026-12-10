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

TEST_CASE("ダイアログの文字: 色のメタルは質感の色の金属になる (ほかのプリセットは色を掛けない)") {
    TextLook look = sample_look();
    look.face_material = text3d::MaterialPreset::ColorMetal;
    look.color = {0.2f, 0.4f, 0.9f};
    const std::vector<Material> mats = make_text_materials(look);
    const auto find = [&](const std::string& id) {
        return *std::find_if(mats.begin(), mats.end(), [&](const Material& m) { return m.id == id; });
    };
    const Material front = find("_text_front");
    CHECK(front.base_color.x == doctest::Approx(0.2f));
    CHECK(front.base_color.z == doctest::Approx(0.9f));
    CHECK(front.metallic == doctest::Approx(1.0f));
    // 側面は銀のまま (色を掛けない)
    const Material side = find("_text_side");
    CHECK(side.base_color.x == doctest::Approx(text3d::preset_material(text3d::MaterialPreset::Silver).base_color.x));
}

TEST_CASE("ダイアログの文字: グラデーション・縁取りのグラデーション・発光・厚みの分割") {
    TextLook look = sample_look();
    TextEffects none = make_text_effects(look);
    CHECK_FALSE(none.gradient.enabled);
    CHECK(none.groove.count == 0);

    look.gradient.count = 3;
    look.gradient.angle = 90.0f;
    look.borders[1].gradient = true;
    look.borders[1].gradient_color = {0.0f, 1.0f, 0.0f};
    look.border_splits = 3;
    look.border_split_width = 5.0f;
    look.glow.strength = 1.5f;
    const TextEffects e = make_text_effects(look);
    CHECK(e.gradient.enabled);
    CHECK(e.gradient.count == 3);
    CHECK(e.gradient.stops[1].position == doctest::Approx(0.5f));
    CHECK(e.gradient.stops[2].position == doctest::Approx(1.0f));
    CHECK(e.gradient.angle_deg == doctest::Approx(90.0f));
    CHECK(e.gradient.blend == text3d::GradientBlend::Replace);
    CHECK_FALSE(e.border_gradients[0].enabled);
    CHECK(e.border_gradients[1].enabled);
    CHECK(e.border_gradients[1].stops[0].color.z == doctest::Approx(0.5f));  // 縁取りの色から
    CHECK(e.border_gradients[1].stops[1].color.y == doctest::Approx(1.0f));  // グラデーションの色へ
    CHECK(e.border_glow[1] == doctest::Approx(2.0f));
    CHECK(e.groove.count == 3);
    CHECK(e.groove.width == doctest::Approx(5.0f));
    CHECK(e.groove.slot_mask == text3d::side_groove_slot_mask(2));
    CHECK(e.glow.strength == doctest::Approx(1.5f));
    // オブジェクトにも入り、効果が違えば鍵も違う
    CHECK(make_text_object(look).effects.gradient.count == 3);
    CHECK(text_effects_key(e) != text_effects_key(none));
    CHECK(text_effects_key(e) == text_effects_key(make_text_effects(look)));

    // 縁取りが無ければ分割もしない。5 本目以降はグラデーションなし
    look.border_count = 0;
    CHECK(make_text_effects(look).groove.count == 0);
    CHECK_FALSE(make_text_effects(look).border_gradients[1].enabled);
}
