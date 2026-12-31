#include <doctest.h>

#include <algorithm>
#include <array>
#include <map>
#include <numbers>
#include <cmath>

#include "camera_helpers.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/object_edit.hpp"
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

// ダイアログの文字の項目 (_text) を足したシーン (版 3: 項目が無ければダイアログの文字は描かない)
Scene with_text(Scene s) {
    add_dialog_text(s);
    return s;
}

TEST_CASE("ダイアログの文字: オブジェクトと質感を作る") {
    const TextLook look = sample_look();
    const Object o = make_text_object(look);
    CHECK(o.id == kTextObjectId);
    CHECK(o.type == ObjectType::Text);
    CHECK(o.text.string == "大当り");
    REQUIRE(o.borders.size() == 2);  // 数で切る (3, 4 本目は使わない)
    CHECK(o.borders[0].width == 12.0f);

    Scene stage = test::stage_without_camera();
    CHECK(compose_text_scene(stage, look).objects.empty());  // 項目 (_text) が無ければ描かない (版 3)
    add_dialog_text(stage);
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

TEST_CASE("ダイアログの文字: 項目の場所に入れ、エディタで足した文字・空のオブジェクトは残す") {
    Scene stage = make_default_scene(Settings{});  // 文字 o1 入り (エディタで足した文字の扱い)
    add_dialog_text(stage);
    CHECK_FALSE(add_dialog_text(stage));  // 2 つ目は足さない
    Object empty;
    empty.id = "g1";
    empty.type = ObjectType::Empty;
    stage.objects.push_back(empty);
    TextLook look = sample_look();
    look.border_count = 99;  // 上限で切る
    const Scene s = compose_text_scene(stage, look);
    CHECK(std::count_if(s.objects.begin(), s.objects.end(), [](const Object& o) { return o.type == ObjectType::Text; }) == 2);
    CHECK(s.objects.front().id == kTextObjectId);
    CHECK(find_object(s, "g1") != nullptr);
    CHECK(find_object(s, "o1") != nullptr);
    CHECK(find_object(s, kTextObjectId)->borders.size() == static_cast<std::size_t>(text3d::kMaxBorderLayers));
    CHECK(validate(s).empty());
    // 2 回まとめても質感・文字が増えない
    const Scene again = compose_text_scene(s, look);
    CHECK(again.materials.size() == s.materials.size());
    CHECK(again.objects.size() == s.objects.size());
}

TEST_CASE("ダイアログの文字: シーンデータの項目 (_text) の並び・親・名前・表示を使う") {
    Scene stage = test::stage_without_camera();
    Object group;
    group.id = "g1";
    stage.objects.push_back(group);
    Object slot;  // ダイアログの文字の項目: 文字そのものは持たない
    slot.id = kTextObjectId;
    slot.type = ObjectType::Text;
    slot.name = "タイトル";
    slot.parent = "g1";
    slot.visible = false;
    slot.transform.pivot = {0.0f, 12.0f, 0.0f};
    slot.boolean_op = BooleanOp::Union;  // くり抜き・合体のグループの中での組み合わせ方
    slot.transform.position = {99.0f, 0.0f, 0.0f};  // 位置はダイアログのもの
    slot.shadow.cast = false;  // ライトの影はシーンデータのもの
    stage.objects.push_back(slot);
    const Scene s = compose_text_scene(stage, sample_look());
    REQUIRE(s.objects.size() == 2);
    CHECK(s.objects[0].id == "g1");
    const Object& t = s.objects[1];
    CHECK(t.id == kTextObjectId);
    CHECK(t.name == "タイトル");
    CHECK(t.parent == "g1");
    CHECK_FALSE(t.visible);
    CHECK(t.transform.pivot.y == 12.0f);  // ピボットはシーンデータから
    CHECK((t.boolean_op == BooleanOp::Union));
    CHECK_FALSE(t.shadow.cast);
    CHECK(t.shadow.receive);
    CHECK(t.transform.position.x == sample_look().transform.position.x);
    CHECK(t.text.string == sample_look().text.string);  // 文字はダイアログから
    CHECK(validate(s).empty());
}

TEST_CASE("ダイアログの文字: 一覧の質感を割り当てた枠はダイアログの質感より優先する (M1-10)") {
    const TextLook look = sample_look();
    Scene stage = test::stage_without_camera();
    add_dialog_text(stage);
    const auto add = [&](float red) {
        Material m;
        m.base_color = {red, 0.0f, 0.0f};
        return add_material(stage, std::move(m));
    };
    const std::string a = add(0.1f), b = add(0.2f), c = add(0.3f);
    const auto slot = [&]() -> Object& { return stage.objects.front(); };
    REQUIRE(slot().id == kTextObjectId);
    const auto faces = [&] {
        const Scene s = compose_text_scene(stage, look);
        CHECK(validate(s).empty());
        return object_materials(s, *find_object(s, kTextObjectId));
    };
    const text3d::MeshMaterials dialog = faces();

    // 縁取り 2 だけ: ほかはダイアログのまま
    reserve_text_borders(slot(), look.border_count);
    REQUIRE(assign_slot_material(stage, slot(), kSlotBorder + 1, c));
    text3d::MeshMaterials m = faces();
    CHECK(m.borders[1].side.base_color.x == 0.3f);
    CHECK(m.borders[1].side.emission.x == 0.0f);  // ダイアログの縁取りの発光・色は掛けない
    CHECK(m.borders[0].front.base_color.x == dialog.borders[0].front.base_color.x);
    CHECK(m.text.front.base_color.x == dialog.text.front.base_color.x);
    CHECK(m.text.side.base_color.x == dialog.text.side.base_color.x);

    // 側面だけ: 背面は側面と同じ、前面・ベベルはダイアログのまま
    REQUIRE(assign_slot_material(stage, slot(), kSlotSide, b));
    m = faces();
    CHECK(m.text.side.base_color.x == 0.2f);
    CHECK(m.text.back.base_color.x == 0.2f);
    CHECK(m.text.bevel.base_color.x == dialog.text.bevel.base_color.x);

    // 前面: 割り当てていないベベルも同じになる。側面を空に戻すと側面・背面も前面と同じ
    REQUIRE(assign_slot_material(stage, slot(), kSlotFront, a));
    m = faces();
    CHECK(m.text.front.base_color.x == 0.1f);
    CHECK(m.text.bevel.base_color.x == 0.1f);
    CHECK(m.text.side.base_color.x == 0.2f);
    REQUIRE(assign_slot_material(stage, slot(), kSlotSide, {}));
    m = faces();
    CHECK(m.text.side.base_color.x == 0.1f);
    CHECK(m.text.back.base_color.x == 0.1f);

    // 保存して読み戻せる (割り当てた枠だけ書く)。使用中に数え、キーの一覧に縁取りの太さは出ない
    REQUIRE(assign_slot_material(stage, slot(), kSlotBack, b));
    Scene back;
    const LoadResult r = parse_scene(write_scene(stage), back);
    REQUIRE(r.ok);
    CHECK(r.warnings.empty());
    const Object& loaded = *find_object(back, kTextObjectId);
    CHECK(loaded.materials.front == a);
    CHECK(loaded.materials.bevel.empty());
    CHECK(loaded.materials.back == b);
    REQUIRE(loaded.borders.size() == 2);
    CHECK(loaded.borders[0].material.empty());
    CHECK(loaded.borders[1].material == c);
    CHECK((write_scene(back) == write_scene(stage)));
    CHECK(material_use_counts(back).at(c) == 1);
    CHECK(unused_materials(back).empty());
    for (const std::string& p : list_properties(back)) CHECK(p.find("_text.borders") == std::string::npos);

    // 質感のキーも効く
    Scene keyed = stage;
    Track t;
    t.target = a + ".base_color";
    t.keys = {Key(0.0, {0.0f, 0.0f, 0.0f}), Key(1.0, {1.0f, 0.0f, 0.0f})};
    keyed.animation.push_back(t);
    const Scene half = compose_text_scene(evaluate(keyed, 0.5), look);
    CHECK(object_materials(half, *find_object(half, kTextObjectId)).text.front.base_color.x == doctest::Approx(0.5f));

    // ダイアログの縁取りを減らしても、増やし直せば割り当てが残っている
    TextLook fewer = look;
    fewer.border_count = 1;
    CHECK(find_object(compose_text_scene(stage, fewer), kTextObjectId)->borders.size() == 1);

    // 質感を消すとダイアログの質感に戻る。割り当てが無ければ何も書かない
    CHECK(delete_material(stage, a));
    CHECK(delete_material(stage, b));
    CHECK(delete_material(stage, c));
    m = faces();
    CHECK(m.text.front.base_color.x == dialog.text.front.base_color.x);
    CHECK(m.borders[1].side.emission.x == dialog.borders[1].side.emission.x);
    const std::string text = write_scene_compact(stage);
    CHECK(text.find("\"borders\"") == std::string::npos);
    CHECK(text.find("\"front\"") == std::string::npos);
}

TEST_CASE("ダイアログの文字: ダイアログの質感から一覧の質感を作っても見た目は同じ (M1-10)") {
    const TextLook look = sample_look();
    Scene stage = test::stage_without_camera();
    add_dialog_text(stage);
    const Scene before = compose_text_scene(stage, look);
    reserve_text_borders(stage.objects.front(), look.border_count);
    for (const int slot : material_slots_of(stage.objects.front())) {
        const std::optional<Material> m = text_look_material(look, slot);
        REQUIRE(m);
        CHECK(m->id.empty());
        CHECK(m->name.rfind("3Dテキスト ", 0) == 0);
        const std::vector<int> one{slot};
        REQUIRE_FALSE(drop_material(stage, stage.objects.front(), one, {}, &*m).empty());
    }
    CHECK_FALSE(text_look_material(look, kSlotBorder + look.border_count).has_value());
    const Scene after = compose_text_scene(stage, look);
    const text3d::MeshMaterials x = object_materials(before, *find_object(before, kTextObjectId));
    const text3d::MeshMaterials y = object_materials(after, *find_object(after, kTextObjectId));
    for (int i = 0; i < text3d::kMeshMaterialSlots; ++i) {
        constexpr std::array groups{text3d::FaceGroup::Front, text3d::FaceGroup::FrontBevel, text3d::FaceGroup::Side,
                                    text3d::FaceGroup::Back};
        const text3d::FaceId face{groups[static_cast<std::size_t>(i % 4)], 0, static_cast<std::uint8_t>(i / 4)};
        const text3d::PbrMaterial& p = text3d::mesh_material(x, face);
        const text3d::PbrMaterial& q = text3d::mesh_material(y, face);
        CAPTURE(i);
        CHECK(p.base_color.x == q.base_color.x);
        CHECK(p.roughness == q.roughness);
        CHECK(p.emission.x == q.emission.x);
        CHECK(p.metallic == q.metallic);
    }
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
    for (const auto& g : none.grooves) CHECK(g.count == 0);

    // 色リスト: 位置つき、並びが前後していても位置の順に並べる
    look.gradient.enabled = true;
    look.gradient.count = 3;
    look.gradient.stops[0] = {{1.0f, 0.0f, 0.0f}, 0.8f};
    look.gradient.stops[1] = {{0.0f, 1.0f, 0.0f}, 0.1f};
    look.gradient.stops[2] = {{0.0f, 0.0f, 1.0f}, 0.4f};
    look.gradient.angle = 90.0f;
    look.borders[1].gradient = true;
    look.borders[1].gradient_color = {0.0f, 1.0f, 0.0f};
    look.borders[0].splits = 3;
    look.borders[0].split_width = 5.0f;
    look.borders[0].split_depth = 40.0f;
    look.borders[1].splits = 2;
    look.borders[1].split_depth = 100.0f;
    look.borders[1].split_material = static_cast<int>(text3d::MaterialPreset::Gold);
    look.glow.strength = 1.5f;
    const TextEffects e = make_text_effects(look);
    CHECK(e.gradient.enabled);
    CHECK(e.gradient.count == 3);
    CHECK(e.gradient.stops[0].position == doctest::Approx(0.1f));
    CHECK(e.gradient.stops[0].color.y == doctest::Approx(1.0f));
    CHECK(e.gradient.stops[2].position == doctest::Approx(0.8f));
    CHECK(e.gradient.stops[2].color.x == doctest::Approx(1.0f));
    CHECK(e.gradient.angle_deg == doctest::Approx(90.0f));
    CHECK(e.gradient.blend == text3d::GradientBlend::Replace);
    CHECK_FALSE(e.border_gradients[0].enabled);
    CHECK(e.border_gradients[1].enabled);
    CHECK(e.border_gradients[1].stops[0].color.z == doctest::Approx(0.5f));  // 縁取りの色から
    CHECK(e.border_gradients[1].stops[1].color.y == doctest::Approx(1.0f));  // グラデーションの色へ
    CHECK(e.border_glow[1] == doctest::Approx(2.0f));
    // 厚みの分割は縁取りごと (その縁取りの側面だけ)
    CHECK(e.grooves[0].count == 0);
    CHECK(e.grooves[1].count == 3);
    CHECK(e.grooves[1].width == doctest::Approx(5.0f));
    CHECK(e.grooves[1].depth == doctest::Approx(2.0f));  // 幅 × 40%
    CHECK_FALSE(e.grooves[1].cut);
    CHECK(e.grooves[1].slot_mask == text3d::side_groove_slot_mask(3));
    CHECK(e.inlays[1].from_inner);
    // 深さ 100% は底まで切り、底は指定の質感
    CHECK(e.grooves[2].count == 2);
    CHECK(e.grooves[2].cut);
    CHECK(e.grooves[2].slot_mask == text3d::side_groove_slot_mask(4));
    CHECK_FALSE(e.inlays[2].from_inner);
    CHECK(e.inlays[2].material.base_color.x ==
          doctest::Approx(text3d::preset_material(text3d::MaterialPreset::Gold).base_color.x));
    CHECK(e.glow.strength == doctest::Approx(1.5f));
    // オブジェクトにも入り、効果が違えば鍵も違う
    CHECK(make_text_object(look).effects.gradient.count == 3);
    CHECK(text_effects_key(e) != text_effects_key(none));
    CHECK(text_effects_key(e) == text_effects_key(make_text_effects(look)));
    TextLook other = look;
    other.borders[1].split_material = -1;
    CHECK(text_effects_key(make_text_effects(other)) != text_effects_key(e));

    // 深さ 100% で底の高さが 0 でなければ、縁取りの形に段を作る (形が変わる)
    CHECK_FALSE(text3d::side_steps_active(make_text_object(look).borders[1].steps));
    other = look;
    other.borders[1].split_height = 3.0f;
    const Object stepped = make_text_object(other);
    CHECK(text3d::side_steps_active(stepped.borders[1].steps));
    CHECK(stepped.borders[1].steps.count == 2);
    CHECK(stepped.borders[1].steps.height == doctest::Approx(3.0f));
    CHECK_FALSE(text3d::side_steps_active(stepped.borders[0].steps));  // 深さ 40% には段を作らない

    // グラデーションがオフなら色があってもなし。縁取りが無ければ分割もしない。5 本目以降はグラデーションなし
    other.gradient.enabled = false;
    CHECK_FALSE(make_text_effects(other).gradient.enabled);
    look.border_count = 0;
    CHECK(make_text_effects(look).grooves[1].count == 0);
    CHECK_FALSE(make_text_effects(look).border_gradients[1].enabled);
}

TEST_CASE("文字の効果: 描画に渡す組は、その文字の値と形から作る") {
    TextLook look = sample_look();
    look.gradient.enabled = true;
    look.shine.strength = 1.0f;
    look.shine.position = 0.25f;
    look.glow.strength = 0.5f;
    look.pattern_count = 1;
    look.patterns[0].type = text3d::PatternType::Dot;
    look.borders[1].gradient = true;
    look.borders[0].splits = 3;
    look.borders[0].split_depth = 100.0f;
    look.borders[0].split_material = static_cast<int>(text3d::MaterialPreset::Gold);
    TextEffects e = make_text_effects(look);

    text3d::TextMesh mesh;
    mesh.bounds = {{-120.0f, -60.0f, -10.0f}, {120.0f, 60.0f, 10.0f}};
    mesh.letters_bounds = {{-100.0f, -40.0f, -10.0f}, {90.0f, 30.0f, 10.0f}};
    for (std::size_t i = 0; i < mesh.layer_bounds.size(); ++i) {
        const float f = static_cast<float>(i);
        mesh.layer_bounds[i] = {{-100.0f - f, -40.0f - f, 0.0f}, {90.0f + f, 30.0f + f, 0.0f}};
        mesh.side_z[i] = {-10.0f - f, 10.0f + f};
    }
    const text3d::TextEffectParams p = text_effect_params(e, mesh);
    // 値はそのまま
    CHECK(p.gradient.count == e.gradient.count);
    CHECK(p.border_gradients[1].enabled);
    CHECK(p.border_glow == e.border_glow);
    CHECK(p.text_glow.strength == doctest::Approx(0.5f));
    CHECK(p.patterns[0].type == text3d::PatternType::Dot);
    CHECK(p.side_grooves[1].count == 3);
    CHECK_FALSE(p.groove_inlays[1].from_inner);
    // 位置は形から: 文字のグラデーションは縁取りを除いた範囲、縁取り i + 1 はその縁取りの範囲
    CHECK(p.gradient_lo.x == doctest::Approx(-100.0f));
    CHECK(p.gradient_hi.y == doctest::Approx(30.0f));
    CHECK(p.border_gradient_lo[0].x == doctest::Approx(-101.0f));
    CHECK(p.border_gradient_hi[3].y == doctest::Approx(34.0f));
    CHECK(p.side_z[0].x == doctest::Approx(-10.0f));
    CHECK(p.side_z[4].y == doctest::Approx(14.0f));
    // シャインの帯の中心は、縁取りも入れた全体で決める。シャインが無ければ 0 (形が違っても同じ組になる)
    CHECK(p.shine_center == doctest::Approx(text3d::shine_center(mesh.bounds, e.shine)));
    e.shine.strength = 0.0f;
    CHECK(text_effect_params(e, mesh).shine_center == 0.0f);
}

TEST_CASE("ダイアログの文字: シャインと模様") {
    TextLook look = sample_look();
    const TextEffects none = make_text_effects(look);
    CHECK(none.shine.strength == 0.0f);
    CHECK(none.patterns[0].type == text3d::PatternType::None);

    look.shine.strength = 1.5f;
    look.shine.position = 0.25f;
    look.shine.width = 80.0f;
    look.shine.softness = 2.0f;  // 1 に丸める
    look.shine.target = text3d::ShineTarget::Everything;
    look.pattern_count = 2;
    look.patterns[1].type = text3d::PatternType::Hairline;
    look.patterns[1].target = text3d::PatternTarget::Border2;
    look.patterns[1].strength = 0.7f;
    look.patterns[1].scale = 0.0f;  // 0.1 に丸める
    const TextEffects e = make_text_effects(look);
    CHECK(e.shine.strength == doctest::Approx(1.5f));
    CHECK(e.shine.position == doctest::Approx(0.25f));
    CHECK(e.shine.width == doctest::Approx(80.0f));
    CHECK(e.shine.softness == doctest::Approx(1.0f));
    CHECK(e.shine.slot_mask == text3d::shine_slot_mask(text3d::ShineTarget::Everything));
    CHECK(e.patterns[0].type == text3d::PatternType::None);
    CHECK(e.patterns[1].type == text3d::PatternType::Hairline);
    CHECK(e.patterns[1].slot_mask == text3d::pattern_slot_mask(text3d::PatternTarget::Border2));
    CHECK(e.patterns[1].strength == doctest::Approx(0.7f));
    CHECK(e.patterns[1].scale == doctest::Approx(0.1f));
    CHECK(text_effects_key(e) != text_effects_key(none));
    // 数より後ろの模様は使わない
    TextLook fewer = look;
    fewer.pattern_count = 1;
    CHECK(make_text_effects(fewer).patterns[1].type == text3d::PatternType::None);

    // 流れる時間があれば、位置はオブジェクトの時間で決まる (開始 1 秒、1 秒で流れる → 1.5 秒で真ん中)
    look.shine.duration = 1.0f;
    look.shine.delay = 1.0f;
    resolve_shine_time(look, 1.5);
    CHECK(look.shine.position == doctest::Approx(text3d::shine_auto_position(1.5, 1.0, 0.0, 1.0)));
    CHECK(look.shine.position == doctest::Approx(0.5f).epsilon(0.05));
    // 流れる時間が 0 なら位置はそのまま
    look.shine.duration = 0.0f;
    look.shine.position = 0.3f;
    resolve_shine_time(look, 5.0);
    CHECK(look.shine.position == doctest::Approx(0.3f));
}

TEST_CASE("ダイアログの文字: 文字アニメ") {
    TextLook look;
    look.text.string = "ABC";
    // 使わなければ動かさない・形も同じ
    resolve_text_anim(look, 0.2, 3.0);
    CHECK_FALSE(look.anim.active);
    const TextEffects off = make_text_effects(look);
    CHECK_FALSE(off.anim.enabled);
    CHECK(text_anim_at_rest(off.anim));
    const Object plain = make_text_object(look);

    // 登場 1 秒: 0.5 秒で途中、1 秒を過ぎたら元の形
    look.anim.enabled = true;
    look.anim.duration = 1.0f;
    look.anim.overlap = 2.0f;  // 1 に丸める
    look.anim.transform.opacity = 0.0f;
    resolve_text_anim(look, 0.5, 3.0);
    CHECK(look.anim.active);
    CHECK(look.anim.direction == text3d::AnimDirection::In);
    CHECK(look.anim.progress == doctest::Approx(0.5f));
    const TextEffects mid = make_text_effects(look);
    CHECK(mid.anim.enabled);
    CHECK(mid.anim.active);
    CHECK(mid.anim.params.overlap == doctest::Approx(1.0f));
    CHECK(mid.anim.params.transform.opacity == doctest::Approx(0.0f));
    CHECK(mid.anim.params.transform.position.z == doctest::Approx(-300.0f));
    CHECK_FALSE(text_anim_at_rest(mid.anim));
    CHECK(text_effects_key(mid) != text_effects_key(off));
    resolve_text_anim(look, 1.5, 3.0);
    CHECK(text_anim_at_rest(make_text_effects(look).anim));
    CHECK(text_effects_key(make_text_effects(look)) != text_effects_key(mid));

    // 退場 (時間が負): 終わり 1 秒前から動き始める
    look.anim.duration = -1.0f;
    resolve_text_anim(look, 1.0, 3.0);
    CHECK(text_anim_at_rest(make_text_effects(look).anim));
    resolve_text_anim(look, 2.5, 3.0);
    CHECK(look.anim.direction == text3d::AnimDirection::Out);
    CHECK(look.anim.progress == doctest::Approx(0.5f));
    CHECK_FALSE(text_anim_at_rest(make_text_effects(look).anim));

    // 時間 0 は動かさない
    look.anim.duration = 0.0f;
    resolve_text_anim(look, 0.5, 3.0);
    CHECK_FALSE(look.anim.active);
    CHECK(text_anim_at_rest(make_text_effects(look).anim));

    // 単位が「全体」以外なら縁取りを文字ごとに作る (形の鍵が変わる)。「全体」なら元の形と同じ
    const std::string plain_key = make_text_shape_request(plain, ShapeQuality::Final).key;
    CHECK(make_text_shape_request(make_text_object(look), ShapeQuality::Final).params.borders_per_glyph);
    CHECK(make_text_shape_request(make_text_object(look), ShapeQuality::Final).key != plain_key);
    look.anim.unit = text3d::AnimUnit::Whole;
    CHECK_FALSE(make_text_shape_request(make_text_object(look), ShapeQuality::Final).params.borders_per_glyph);
    CHECK(make_text_shape_request(make_text_object(look), ShapeQuality::Final).key == plain_key);
}

namespace {
// 文字は大きさ 100 の正方形 (空白は形なし)
class SquareSource : public text3d::GlyphSource {
public:
    text3d::FontMetrics metrics() override { return {80.0f, 20.0f, 0.0f}; }
    const text3d::GlyphData& glyph(char32_t c) override {
        auto it = cache_.find(c);
        if (it != cache_.end()) return it->second;
        text3d::GlyphData d;
        d.advance = 100.0f;
        if (c != U' ') d.outline.contours = {{{0.0f, -70.0f}, {60.0f, -70.0f}, {60.0f, -10.0f}, {0.0f, -10.0f}}};
        return cache_.emplace(c, d).first->second;
    }

private:
    std::map<char32_t, text3d::GlyphData> cache_;
};
}  // namespace

TEST_CASE("エディタの文字アニメ: シーンに書いて読み戻せて、値にキーを打てる") {
    Scene s = with_text({});
    s.text_animators.push_back(make_text_animator(TextAnimKind::Entrance, "textanim1"));
    TextAnimator d = make_text_animator(TextAnimKind::Delay, "textanim2");
    d.delay = 0.1f;
    d.order = text3d::AnimOrder::Random;
    d.position = {0.0f, -40.0f, 0.0f};
    s.text_animators.push_back(d);
    Scene back;
    const LoadResult lr = parse_scene(write_scene(s), back);
    REQUIRE(lr.ok);
    CHECK(lr.warnings.empty());
    REQUIRE(back.text_animators.size() == 2);
    CHECK(back.text_animators[0].kind == TextAnimKind::Entrance);
    CHECK(back.text_animators[0].position.z == doctest::Approx(-300.0f));
    CHECK(back.text_animators[0].scale == doctest::Approx(0.0f));
    CHECK(back.text_animators[1].kind == TextAnimKind::Delay);
    CHECK(back.text_animators[1].delay == doctest::Approx(0.1f));
    CHECK(back.text_animators[1].order == text3d::AnimOrder::Random);
    CHECK(back.text_animators[1].position.y == doctest::Approx(-40.0f));
    // 文字アニメが無ければ JSON に書かない
    CHECK(write_scene(Scene{}).find("text_animators") == std::string::npos);
    // キーを打てる値
    const std::vector<std::string> props = list_properties(s);
    CHECK(std::find(props.begin(), props.end(), "textanim1.start") != props.end());
    CHECK(std::find(props.begin(), props.end(), "textanim2.delay") != props.end());
    CHECK(std::find(props.begin(), props.end(), "textanim2.position") != props.end());
    CHECK(property_info(s, "textanim2.scale").dims == 1);
    CHECK(property_info(s, "textanim2.rotation").dims == 3);
}

TEST_CASE("エディタの文字アニメ: 時間で決めて重ねてかける (登場・退場とディレイ)") {
    TextLook look;
    look.text.string = "AB C";
    Scene base;
    TextAnimator in = make_text_animator(TextAnimKind::Entrance, "textanim1");
    in.start = 1.0f;
    in.duration = 2.0f;
    base.text_animators.push_back(in);
    TextAnimator d = make_text_animator(TextAnimKind::Delay, "textanim2");
    d.delay = 0.5f;
    base.text_animators.push_back(d);
    // ディレイの Y: 時刻 0 で 0、1 秒で -100 (直線)
    base.animation.push_back(Track{"textanim2.position", {Key{0.0, {0.0f, 0.0f, 0.0f}, Ease::Linear, {}, {}},
                                                          Key{1.0, {0.0f, -100.0f, 0.0f}, Ease::Linear, {}, {}}}});

    const double t = 2.0;
    Scene shown = compose_text_scene(with_text(evaluate(base, t)), look);
    apply_text_animators(base, t, shown);
    const Object* text = nullptr;
    for (const Object& o : shown.objects) {
        if (o.type == ObjectType::Text) text = &o;
    }
    REQUIRE(text);
    const TextAnimation& a = text->effects.anim;
    REQUIRE(a.layers.size() == 2);
    CHECK_FALSE(a.layers[0].delay);
    CHECK(a.layers[0].progress == doctest::Approx(0.5f));  // (2 - 1) / 2
    CHECK(a.layers[1].delay);
    REQUIRE(a.layers[1].by_rank.size() == 4);
    CHECK(a.layers[1].by_rank[0].position.y == doctest::Approx(-100.0f));  // t = 2 (最後のキーの後)
    CHECK(a.layers[1].by_rank[2].position.y == doctest::Approx(-100.0f));  // t = 1
    CHECK(a.layers[1].by_rank[3].position.y == doctest::Approx(-50.0f));   // t = 0.5
    CHECK_FALSE(text_anim_at_rest(a));
    CHECK(text_anim_per_glyph(a));
    // 形の鍵: 縁取りを文字ごとに
    CHECK(make_text_shape_request(*text, ShapeQuality::Final).params.borders_per_glyph);
    CHECK_FALSE(text_anim_key(a).empty());

    // 重ねて描く: 登場を止めて (始まりを過去に)、ディレイだけを見る
    SquareSource src;
    text3d::TextMeshParams mp;
    mp.extrude.depth = 10.0f;
    const std::u32string u = U"AB C";
    const text3d::TextMesh mesh = text3d::build_text_mesh(u, src, mp);
    REQUIRE(mesh.glyphs.size() == 3);
    TextAnimation only_delay = a;
    only_delay.layers.erase(only_delay.layers.begin());
    const text3d::AnimatedTextMesh moved = animate_text(mesh, u, only_delay);
    const text3d::TriangleList rest = text3d::concat_triangles(mesh);
    REQUIRE(moved.triangles.size() == rest.size());
    // 1 文字目 (順番 0) は -100、3 文字目 (空白の後、順番 2) も -100
    CHECK(moved.triangles[0].pos.y == doctest::Approx(rest[0].pos.y - 100.0f));
    // 登場 (半分) も重ねると、1 文字目はさらに動く
    const text3d::AnimatedTextMesh both = animate_text(mesh, u, a);
    CHECK(both.triangles.size() == rest.size());
    CHECK(both.triangles[0].pos.z != doctest::Approx(moved.triangles[0].pos.z));
    // 文字アニメが無ければ何もしない
    Scene plain = compose_text_scene(with_text(Scene{}), look);
    apply_text_animators(Scene{}, 0.0, plain);
    for (const Object& o : plain.objects) CHECK(o.effects.anim.layers.empty());
}

TEST_CASE("エディタの文字アニメ: 登場・退場の動き方はキーと同じ選び方 (Elastic・Bounce・反転)") {
    Scene s = with_text({});
    TextAnimator a = make_text_animator(TextAnimKind::Entrance, "textanim1");
    a.curve.ease = Ease::Elastic;
    a.curve.reverse = true;
    a.curve.elastic.peak = 0.3f;
    a.curve.elastic.amplitude = 0.8f;
    s.text_animators.push_back(a);
    Track tr{"textanim1.position", {Key{0.0, {0.0f, 0.0f, 0.0f}, Ease::Bounce}, Key{1.0, {0.0f, 10.0f, 0.0f}}}};
    tr.keys[0].bounce.x = 0.4f;
    s.animation.push_back(tr);
    Scene back;
    const LoadResult lr = parse_scene(write_scene(s), back);
    REQUIRE(lr.ok);
    CHECK(lr.warnings.empty());
    REQUIRE(back.text_animators.size() == 1);
    const EaseCurve& c = back.text_animators[0].curve;
    CHECK(c.ease == Ease::Elastic);
    CHECK(c.reverse);
    CHECK(c.elastic.peak == doctest::Approx(0.3f));
    CHECK(c.elastic.amplitude == doctest::Approx(0.8f));
    REQUIRE(back.animation.size() == 1);
    CHECK(back.animation[0].keys[0].ease == Ease::Bounce);
    CHECK(back.animation[0].keys[0].bounce.x == doctest::Approx(0.4f));
    // 前の形式 ("easing") も読める
    Scene old;
    const LoadResult lo = parse_scene(
        R"({"format": 1, "text_animators": [{"id": "textanim1", "kind": "entrance", "easing": "bounceOut"}]})", old);
    REQUIRE(lo.ok);
    REQUIRE(old.text_animators.size() == 1);
    CHECK(old.text_animators[0].curve.ease == Ease::Bounce);

    // 動いている間は曲線を折れ線にして渡す
    TextLook look;
    look.text.string = "AB";
    TextAnimator in = make_text_animator(TextAnimKind::Entrance, "textanim1");
    in.start = 0.0f;
    in.duration = 1.0f;
    in.curve.ease = Ease::Bounce;
    Scene base;
    base.text_animators.push_back(in);
    Scene shown = compose_text_scene(with_text(evaluate(base, 0.5)), look);
    apply_text_animators(base, 0.5, shown);
    const Object* text = nullptr;
    for (const Object& o : shown.objects) {
        if (o.type == ObjectType::Text) text = &o;
    }
    REQUIRE(text);
    REQUIRE(text->effects.anim.layers.size() == 1);
    const text3d::TextAnimParams& p = text->effects.anim.layers[0].params;
    CHECK(p.easing == text3d::Easing::Custom);
    REQUIRE(p.custom_curve.size() > 100);
    CHECK(p.custom_curve.front() == doctest::Approx(0.0f));
    CHECK(p.custom_curve.back() == doctest::Approx(1.0f));
    CHECK(p.custom_curve[128] == doctest::Approx(bounce_ease(BounceShape{}, 0.5f)));
}

TEST_CASE("エディタの文字アニメ: 「止める」 (登場・退場のカーブとディレイのキー) (M2-57)") {
    TextLook look;
    look.text.string = "ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFGHIJKLMN";  // 40 文字
    Scene base = with_text({});
    TextAnimator in = make_text_animator(TextAnimKind::Entrance, "textanim1");
    in.start = 0.0f;
    in.duration = 4.0f;
    in.overlap = 0.0f;
    in.curve.ease = Ease::Hold;
    base.text_animators.push_back(in);
    // ディレイ: 1 秒のキーで切り替わる。0.1 秒ずつ遅れるので、25 番目の文字は 3.5 秒で切り替わる
    TextAnimator d = make_text_animator(TextAnimKind::Delay, "textanim2");
    d.delay = 0.1f;
    base.text_animators.push_back(d);
    base.animation.push_back(Track{"textanim2.position", {Key{0.0, {0.0f, 0.0f, 0.0f}, Ease::Hold}, Key{1.0, {0.0f, -100.0f, 0.0f}}}});
    // 保存して読み直しても同じ
    Scene back;
    const LoadResult lr = parse_scene(write_scene(base), back);
    REQUIRE(lr.ok);
    CHECK(lr.warnings.empty());
    REQUIRE(back.text_animators.size() == 2);
    CHECK(back.text_animators[0].curve.ease == Ease::Hold);
    REQUIRE(back.animation.size() == 1);
    CHECK(back.animation[0].keys[0].ease == Ease::Hold);

    const auto layers_at = [&](double time) {
        Scene shown = compose_text_scene(with_text(evaluate(back, time)), look);
        apply_text_animators(back, time, shown);
        for (const Object& o : shown.objects) {
            if (o.type == ObjectType::Text) return o.effects.anim.layers;
        }
        return std::vector<TextAnimLayer>{};
    };
    // 登場: 0.1 秒に 1 文字ずつ切り替わる。間の値は出ない (折れ線にしない)
    for (int frame = 0; frame <= 120; ++frame) {
        CAPTURE(frame);
        const std::vector<TextAnimLayer> layers = layers_at(frame / 30.0);
        REQUIRE(layers.size() == 2);
        CHECK(layers[0].params.easing == text3d::Easing::Hold);
        CHECK(layers[0].params.custom_curve.empty());
        int shown_letters = 0;
        for (int r = 0; r < 40; ++r) {
            const float w = text3d::anim_unit_weight(r, 40, layers[0].progress, layers[0].params);
            CHECK((w == 0.0f || w == 1.0f));
            if (w == 0.0f) ++shown_letters;
        }
        CHECK(shown_letters == frame / 3);
    }
    // ディレイ: 遅れた文字も、その文字の番の時間ちょうどのフレームで切り替わる
    const std::vector<TextAnimLayer> before = layers_at(104 / 30.0), at = layers_at(105 / 30.0);
    REQUIRE(at[1].by_rank.size() >= 40);
    CHECK(before[1].by_rank[24].position.y == doctest::Approx(-100.0f));
    CHECK(before[1].by_rank[25].position.y == 0.0f);
    CHECK(at[1].by_rank[25].position.y == doctest::Approx(-100.0f));
    CHECK(at[1].by_rank[26].position.y == 0.0f);
}

TEST_CASE("エディタの文字アニメ: 弧に並べる") {
    SquareSource src;
    text3d::TextMeshParams mp;
    mp.extrude.depth = 10.0f;
    const std::u32string u = U"ABCDE";
    const text3d::TextMesh mesh = text3d::build_text_mesh(u, src, mp);
    REQUIRE(mesh.glyphs.size() == 5);
    const text3d::Bounds& lb = mesh.letters_bounds;
    const Vec3 c0 = (lb.min + lb.max) * 0.5f;
    const float width = lb.max.x - lb.min.x;

    text3d::ArcParams p;
    CHECK(text3d::arc_at_rest(p));  // 曲げ 0
    p.bend_deg = 180.0f;            // 半円、両端が奥へ
    const float radius = width / std::numbers::pi_v<float>;
    const Vec3 center = c0 + Vec3{0.0f, 0.0f, radius};
    const std::vector<text3d::GlyphPose> poses = text3d::arc_glyph_poses(mesh, p);
    REQUIRE(poses.size() == 5);
    for (std::size_t i = 0; i < poses.size(); ++i) {
        CAPTURE(i);
        const Vec3 c = mesh.glyphs[i].center;
        const Vec3 moved = c + poses[i].offset;
        const Vec3 r = moved - center;
        // 文字の中心は半径 R の円の上 (奥行きの中心が文字列の中心と同じなので)
        CHECK(std::sqrt(r.x * r.x + r.z * r.z) == doctest::Approx(radius).epsilon(1e-3));
        CHECK(moved.y == doctest::Approx(c.y));
        // 弧の長さ = 元の横の位置 (曲げても文字の間隔は変わらない)
        CHECK(std::atan2(r.x, -r.z) * radius == doctest::Approx(c.x - c0.x).epsilon(1e-3));
    }
    // 真ん中の文字は動かない・回らない
    CHECK(poses[2].offset.x == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(poses[2].linear.m[0][0] == doctest::Approx(1.0f));
    // 右端は奥へ回り込み、向きも弧に沿う (X 軸が奥へ傾く)
    CHECK(poses[4].offset.z > 0.0f);
    CHECK((poses[4].linear * Vec3{1.0f, 0.0f, 0.0f}).z > 0.0f);
    // 向き 90 = 下へ (虹の形): 両端が下 (+Y) へ
    p.direction_deg = 90.0f;
    const std::vector<text3d::GlyphPose> rainbow = text3d::arc_glyph_poses(mesh, p);
    CHECK(rainbow[0].offset.y > 0.0f);
    CHECK(rainbow[4].offset.y > 0.0f);
    CHECK(rainbow[4].offset.z == doctest::Approx(0.0f).epsilon(1e-3));

    // シーン: 保存して読み戻せて、曲げ・向き・送りにキーを打てる
    Scene s = with_text({});
    TextAnimator a = make_text_animator(TextAnimKind::Arc, "textanim1");
    a.bend = 270.0f;
    a.bend_direction = 90.0f;
    a.arc_rotate = 15.0f;
    a.arc_align = false;
    s.text_animators.push_back(a);
    Scene back;
    const LoadResult lr = parse_scene(write_scene(s), back);
    REQUIRE(lr.ok);
    CHECK(lr.warnings.empty());
    REQUIRE(back.text_animators.size() == 1);
    CHECK(back.text_animators[0].kind == TextAnimKind::Arc);
    CHECK(back.text_animators[0].bend == doctest::Approx(270.0f));
    CHECK(back.text_animators[0].bend_direction == doctest::Approx(90.0f));
    CHECK(back.text_animators[0].arc_rotate == doctest::Approx(15.0f));
    CHECK_FALSE(back.text_animators[0].arc_align);
    const std::vector<std::string> props = list_properties(s);
    CHECK(std::find(props.begin(), props.end(), "textanim1.bend") != props.end());
    CHECK(std::find(props.begin(), props.end(), "textanim1.arc_rotate") != props.end());
    CHECK(std::find(props.begin(), props.end(), "textanim1.position") == props.end());

    // 時間で決めると弧の層になり、縁取りは文字ごと
    TextLook look;
    look.text.string = "ABCDE";
    Scene shown = compose_text_scene(with_text(evaluate(s, 0.0)), look);
    apply_text_animators(s, 0.0, shown);
    const Object* text = nullptr;
    for (const Object& o : shown.objects) {
        if (o.type == ObjectType::Text) text = &o;
    }
    REQUIRE(text);
    REQUIRE(text->effects.anim.layers.size() == 1);
    CHECK(text->effects.anim.layers[0].arc);
    CHECK(text_anim_per_glyph(text->effects.anim));
    CHECK_FALSE(text_anim_at_rest(text->effects.anim));
    const text3d::AnimatedTextMesh moved = animate_text(mesh, u, text->effects.anim);
    CHECK(moved.triangles.size() == text3d::concat_triangles(mesh).size());
}

TEST_CASE("エディタの文字アニメ: ゆらぎ") {
    // なめらかな乱数: -1〜1、同じ引数なら同じ値、整数の時刻ごとの値をなめらかにつなぐ
    float lo = 1.0f, hi = -1.0f;
    for (int i = 0; i <= 2000; ++i) {
        const double t = i * 0.01;
        const float v = text3d::wiggle_noise(1u, 3u, 0u, t);
        lo = std::min(lo, v);
        hi = std::max(hi, v);
        // 隣り合う時刻で大きく飛ばない
        CHECK(std::abs(text3d::wiggle_noise(1u, 3u, 0u, t + 0.001) - v) < 0.02f);
    }
    CHECK(lo >= -1.0f);
    CHECK(hi <= 1.0f);
    CHECK(hi - lo > 1.0f);  // ちゃんと揺れる
    CHECK(text3d::wiggle_noise(1u, 3u, 0u, 2.5) == text3d::wiggle_noise(1u, 3u, 0u, 2.5));
    CHECK(text3d::wiggle_noise(1u, 3u, 0u, 2.5) != text3d::wiggle_noise(1u, 4u, 0u, 2.5));
    CHECK(text3d::wiggle_noise(1u, 3u, 0u, 2.5) != text3d::wiggle_noise(2u, 3u, 0u, 2.5));

    TextAnimator a = make_text_animator(TextAnimKind::Wiggle, "textanim1");
    a.position = {10.0f, 0.0f, 0.0f};
    a.rotation = {0.0f, 0.0f, 0.0f};
    a.wiggle_scale = 0.0f;
    // 揺れ幅の中に収まり、文字ごとに違い、0 の欄は揺れない
    std::vector<text3d::AnimTransform> t = wiggle_transforms(a, 5, 1.3);
    REQUIRE(t.size() == 5);
    for (const auto& tr : t) {
        CHECK(std::abs(tr.position.x) <= 10.0f);
        CHECK(tr.position.y == 0.0f);
        CHECK(tr.rotation_deg.z == 0.0f);
        CHECK(tr.scale.x == 1.0f);
    }
    CHECK(t[0].position.x != t[1].position.x);
    // そろい具合 100% なら全部同じ
    a.wiggle_correlation = 100.0f;
    t = wiggle_transforms(a, 5, 1.3);
    for (const auto& tr : t) CHECK(tr.position.x == doctest::Approx(t[0].position.x));
    // 揺れ / 秒 0 なら時間で変わらない
    a.wiggle_correlation = 0.0f;
    a.wiggle_speed = 0.0f;
    CHECK(wiggle_transforms(a, 1, 0.0)[0].position.x == wiggle_transforms(a, 1, 5.0)[0].position.x);
    // 揺れ幅 0 なら動かない (元の形のまま描ける)
    TextAnimator still = make_text_animator(TextAnimKind::Wiggle, "textanim1");
    still.position = {};
    still.rotation = {};

    // シーン: 保存して読み戻せて、揺れ幅などにキーを打てる
    Scene s = with_text({});
    a.wiggle_speed = 3.0f;
    a.wiggle_correlation = 25.0f;
    a.wiggle_scale = 12.0f;
    s.text_animators.push_back(a);
    Scene back;
    const LoadResult lr = parse_scene(write_scene(s), back);
    REQUIRE(lr.ok);
    CHECK(lr.warnings.empty());
    REQUIRE(back.text_animators.size() == 1);
    CHECK(back.text_animators[0].kind == TextAnimKind::Wiggle);
    CHECK(back.text_animators[0].wiggle_speed == doctest::Approx(3.0f));
    CHECK(back.text_animators[0].wiggle_correlation == doctest::Approx(25.0f));
    CHECK(back.text_animators[0].wiggle_scale == doctest::Approx(12.0f));
    const std::vector<std::string> props = list_properties(s);
    CHECK(std::find(props.begin(), props.end(), "textanim1.wiggle_speed") != props.end());
    CHECK(std::find(props.begin(), props.end(), "textanim1.position") != props.end());
    CHECK(std::find(props.begin(), props.end(), "textanim1.opacity") == props.end());

    // 時間で決めると単位ごとの変形の層になり、時間で変わる
    TextLook look;
    look.text.string = "ABCDE";
    const auto layer_at = [&](const Scene& sc, double time) {
        Scene shown = compose_text_scene(with_text(evaluate(sc, time)), look);
        apply_text_animators(sc, time, shown);
        for (const Object& o : shown.objects) {
            if (o.type == ObjectType::Text) return o.effects.anim;
        }
        return TextAnimation{};
    };
    const TextAnimation a0 = layer_at(s, 0.4);
    const TextAnimation a1 = layer_at(s, 0.9);
    REQUIRE(a0.layers.size() == 1);
    CHECK(a0.layers[0].by_rank.size() == 5);
    CHECK_FALSE(text_anim_at_rest(a0));
    CHECK(text_anim_per_glyph(a0));
    CHECK(text_anim_key(a0) != text_anim_key(a1));
    Scene s_still;
    s_still.text_animators.push_back(still);
    CHECK(text_anim_at_rest(layer_at(s_still, 0.4)));
}

namespace {
// 文字アニメ 1 つだけのシーンを、時刻 time で決めた文字の TextAnimation
TextAnimation anim_layer_at(const TextAnimator& a, const char* text, double time) {
    Scene s;
    s.text_animators.push_back(a);
    TextLook look;
    look.text.string = text;
    Scene shown = compose_text_scene(with_text(evaluate(s, time)), look);
    apply_text_animators(s, time, shown);
    for (const Object& o : shown.objects) {
        if (o.type == ObjectType::Text) return o.effects.anim;
    }
    return TextAnimation{};
}
bool has_property(const Scene& s, const std::string& name) {
    const std::vector<std::string> props = list_properties(s);
    return std::find(props.begin(), props.end(), name) != props.end();
}
}  // namespace

TEST_CASE("エディタの文字アニメ: 波") {
    TextAnimator a = make_text_animator(TextAnimKind::Wave, "textanim1");
    a.position = {0.0f, 10.0f, 0.0f};
    a.rotation = {0.0f, 0.0f, 0.0f};
    a.wiggle_speed = 1.0f;
    a.wave_length = 4.0f;
    // 揺れ幅の中に収まり、波長 4 の単位ごとに同じ揺れ (sin)。順番 1 つ分 = 1/4 周期遅れる
    const std::vector<text3d::AnimTransform> t = wave_transforms(a, 6, 0.25);
    REQUIRE(t.size() == 6);
    CHECK(t[0].position.y == doctest::Approx(10.0f));            // sin(π/2)
    CHECK(t[1].position.y == doctest::Approx(0.0f).epsilon(1e-4));  // sin(0)
    CHECK(t[2].position.y == doctest::Approx(-10.0f));
    CHECK(t[4].position.y == doctest::Approx(t[0].position.y));
    for (const auto& tr : t) {
        CHECK(tr.position.x == 0.0f);
        CHECK(tr.scale.x == 1.0f);
    }
    // 時間が 1 周期進むと同じ形
    const std::vector<text3d::AnimTransform> t1 = wave_transforms(a, 6, 1.25);
    for (std::size_t i = 0; i < t.size(); ++i) CHECK(t1[i].position.y == doctest::Approx(t[i].position.y).epsilon(1e-4));
    // 波長 0 なら全部同じ揺れ
    a.wave_length = 0.0f;
    const std::vector<text3d::AnimTransform> same = wave_transforms(a, 3, 0.1);
    CHECK(same[1].position.y == doctest::Approx(same[0].position.y));
    CHECK(same[2].position.y == doctest::Approx(same[0].position.y));
    // 拡大率の揺れ幅
    a.position = {};
    a.wiggle_scale = 20.0f;
    CHECK(wave_transforms(a, 1, 0.25)[0].scale.x == doctest::Approx(1.2f));

    // シーン: 保存して読み戻せて、波長などにキーを打てる。順番が効く層になる
    a = make_text_animator(TextAnimKind::Wave, "textanim1");
    a.wave_length = 5.5f;
    a.order = text3d::AnimOrder::Reverse;
    Scene s = with_text({});
    s.text_animators.push_back(a);
    Scene back;
    const LoadResult lr = parse_scene(write_scene(s), back);
    REQUIRE(lr.ok);
    CHECK(lr.warnings.empty());
    REQUIRE(back.text_animators.size() == 1);
    CHECK(back.text_animators[0].kind == TextAnimKind::Wave);
    CHECK(back.text_animators[0].wave_length == doctest::Approx(5.5f));
    CHECK(back.text_animators[0].order == text3d::AnimOrder::Reverse);
    CHECK(has_property(s, "textanim1.wave_length"));
    CHECK(has_property(s, "textanim1.wiggle_speed"));
    CHECK_FALSE(has_property(s, "textanim1.opacity"));
    const TextAnimation an = anim_layer_at(a, "ABCDE", 0.3);
    REQUIRE(an.layers.size() == 1);
    CHECK(an.layers[0].delay);
    CHECK(an.layers[0].delay_params.order == text3d::AnimOrder::Reverse);
    CHECK_FALSE(text_anim_at_rest(an));
}

TEST_CASE("エディタの文字アニメ: ばらつき") {
    TextAnimator a = make_text_animator(TextAnimKind::Scatter, "textanim1");
    a.position = {50.0f, 0.0f, 0.0f};
    a.rotation = {};
    a.scatter_opacity = 60.0f;
    // 幅の中に収まり、単位ごとに違い、時間で変わらない。不透明度は 40〜100%
    const std::vector<text3d::AnimTransform> t = scatter_transforms(a, 8);
    REQUIRE(t.size() == 8);
    for (const auto& tr : t) {
        CHECK(std::abs(tr.position.x) <= 50.0f);
        CHECK(tr.position.y == 0.0f);
        CHECK(tr.rotation_deg.z == 0.0f);
        CHECK(tr.opacity >= 0.4f - 1e-5f);
        CHECK(tr.opacity <= 1.0f + 1e-5f);
    }
    CHECK(t[0].position.x != t[1].position.x);
    CHECK(scatter_transforms(a, 8)[3].position.x == t[3].position.x);
    a.seed = 7;  // 乱数を変えると変わる
    CHECK(scatter_transforms(a, 8)[3].position.x != t[3].position.x);
    // 幅 0 なら動かない
    TextAnimator still = make_text_animator(TextAnimKind::Scatter, "textanim1");
    still.position = {};
    still.rotation = {};
    CHECK(text_anim_at_rest(anim_layer_at(still, "ABC", 0.0)));
    CHECK_FALSE(text_anim_at_rest(anim_layer_at(a, "ABC", 0.0)));

    Scene s = with_text({});
    a.wiggle_scale = 15.0f;
    s.text_animators.push_back(a);
    Scene back;
    const LoadResult lr = parse_scene(write_scene(s), back);
    REQUIRE(lr.ok);
    CHECK(lr.warnings.empty());
    REQUIRE(back.text_animators.size() == 1);
    CHECK(back.text_animators[0].kind == TextAnimKind::Scatter);
    CHECK(back.text_animators[0].scatter_opacity == doctest::Approx(60.0f));
    CHECK(back.text_animators[0].wiggle_scale == doctest::Approx(15.0f));
    CHECK(has_property(s, "textanim1.scatter_opacity"));
    CHECK(has_property(s, "textanim1.position"));
}

TEST_CASE("エディタの文字アニメ: 範囲") {
    text3d::RangeSelector r;
    r.start = 0.0f;
    r.end = 0.5f;
    // 四角: 範囲の中は 1、外は 0、端の単位は重なっている割合
    CHECK(text3d::range_unit_weight(0, 4, r) == doctest::Approx(1.0f));
    CHECK(text3d::range_unit_weight(1, 4, r) == doctest::Approx(1.0f));
    CHECK(text3d::range_unit_weight(2, 4, r) == doctest::Approx(0.0f));
    r.end = 0.375f;
    CHECK(text3d::range_unit_weight(1, 4, r) == doctest::Approx(0.5f));
    // オフセットで一緒にずれる。外へ出た所は選ばれない
    r.end = 0.25f;
    r.offset = 0.5f;
    CHECK(text3d::range_unit_weight(0, 4, r) == doctest::Approx(0.0f));
    CHECK(text3d::range_unit_weight(2, 4, r) == doctest::Approx(1.0f));
    r.offset = 1.0f;
    r.transform.position = {0.0f, 10.0f, 0.0f};
    CHECK(text3d::range_at_rest(r));
    r.offset = 0.0f;
    CHECK_FALSE(text3d::range_at_rest(r));
    // 上り・下り・三角・なめらか
    r.start = 0.0f;
    r.end = 1.0f;
    r.shape = text3d::RangeShape::RampUp;
    CHECK(text3d::range_unit_weight(0, 4, r) == doctest::Approx(0.125f));
    CHECK(text3d::range_unit_weight(3, 4, r) == doctest::Approx(0.875f));
    r.shape = text3d::RangeShape::RampDown;
    CHECK(text3d::range_unit_weight(0, 4, r) == doctest::Approx(0.875f));
    r.shape = text3d::RangeShape::Triangle;
    CHECK(text3d::range_unit_weight(0, 2, r) == doctest::Approx(0.5f));
    CHECK(text3d::range_unit_weight(1, 2, r) == doctest::Approx(0.5f));
    r.shape = text3d::RangeShape::Smooth;
    CHECK(text3d::range_unit_weight(1, 3, r) == doctest::Approx(1.0f));
    CHECK(text3d::range_unit_weight(0, 3, r) == doctest::Approx(0.25f));
    r.shape = text3d::RangeShape::Round;
    CHECK(text3d::range_unit_weight(1, 3, r) == doctest::Approx(1.0f));
    // 上りは終わりより後ろが 1
    r.shape = text3d::RangeShape::RampUp;
    r.end = 0.5f;
    CHECK(text3d::range_unit_weight(3, 4, r) == doctest::Approx(1.0f));
    // 重みの分だけかけた変形 = make_glyph_pose の重み
    text3d::AnimTransform tr;
    tr.position = {4.0f, 0.0f, 0.0f};
    tr.scale = {3.0f, 3.0f, 3.0f};
    tr.opacity = 0.0f;
    const text3d::AnimTransform half = text3d::weighted_transform(tr, 0.5f);
    CHECK(half.position.x == doctest::Approx(2.0f));
    CHECK(half.scale.x == doctest::Approx(2.0f));
    CHECK(half.opacity == doctest::Approx(0.5f));

    // 文字の形にかける: 先頭の 2 文字だけ上へ
    SquareSource src;
    text3d::TextMeshParams mp;
    mp.extrude.depth = 10.0f;
    const std::u32string u = U"ABCD";
    const text3d::TextMesh mesh = text3d::build_text_mesh(u, src, mp);
    REQUIRE(mesh.glyphs.size() == 4);
    text3d::RangeSelector sel;
    sel.end = 0.5f;
    sel.transform.position = {0.0f, -30.0f, 0.0f};
    const std::vector<text3d::GlyphPose> poses = text3d::range_glyph_poses(mesh, u, sel);
    REQUIRE(poses.size() == 4);
    CHECK(poses[0].offset.y == doctest::Approx(-30.0f));
    CHECK(poses[1].offset.y == doctest::Approx(-30.0f));
    CHECK(poses[2].offset.y == doctest::Approx(0.0f));
    sel.order = text3d::AnimOrder::Reverse;  // 末尾から: 後ろの 2 文字
    const std::vector<text3d::GlyphPose> rev = text3d::range_glyph_poses(mesh, u, sel);
    CHECK(rev[0].offset.y == doctest::Approx(0.0f));
    CHECK(rev[3].offset.y == doctest::Approx(-30.0f));

    // シーン: 保存して読み戻せて、始まり・終わり・オフセットにキーを打てる
    TextAnimator a = make_text_animator(TextAnimKind::Range, "textanim1");
    a.range_start = 10.0f;
    a.range_end = 60.0f;
    a.range_offset = -5.0f;
    a.range_shape = text3d::RangeShape::RampDown;
    Scene s = with_text({});
    s.text_animators.push_back(a);
    Scene back;
    const LoadResult lr = parse_scene(write_scene(s), back);
    REQUIRE(lr.ok);
    CHECK(lr.warnings.empty());
    REQUIRE(back.text_animators.size() == 1);
    const TextAnimator& b = back.text_animators[0];
    CHECK(b.kind == TextAnimKind::Range);
    CHECK(b.range_start == doctest::Approx(10.0f));
    CHECK(b.range_end == doctest::Approx(60.0f));
    CHECK(b.range_offset == doctest::Approx(-5.0f));
    CHECK(b.range_shape == text3d::RangeShape::RampDown);
    CHECK(has_property(s, "textanim1.range_offset"));
    CHECK(has_property(s, "textanim1.opacity"));
    CHECK_FALSE(has_property(s, "textanim1.delay"));
    const TextAnimation an = anim_layer_at(a, "ABCDE", 0.0);
    REQUIRE(an.layers.size() == 1);
    CHECK(an.layers[0].range);
    CHECK(an.layers[0].range_params.start == doctest::Approx(0.1f));
    // オフセット・変形・形を変えると見た目の鍵が変わる (作り置きの動かした形を作り直す)
    TextAnimator moved_a = a;
    moved_a.range_offset = 40.0f;
    CHECK(text_anim_key(anim_layer_at(moved_a, "ABCDE", 0.0)) != text_anim_key(an));
    moved_a = a;
    moved_a.position.y = 99.0f;
    CHECK(text_anim_key(anim_layer_at(moved_a, "ABCDE", 0.0)) != text_anim_key(an));
    moved_a = a;
    moved_a.range_shape = text3d::RangeShape::Triangle;
    CHECK(text_anim_key(anim_layer_at(moved_a, "ABCDE", 0.0)) != text_anim_key(an));
    // キーを打ったオフセットは時間で鍵が変わる
    Scene keyed;
    keyed.text_animators.push_back(a);
    keyed.animation.push_back(Track{"textanim1.range_offset", {Key(0.0, {-30.0f}), Key(1.0, {100.0f})}});
    const auto keyed_at = [&](double time) {
        Scene shown = compose_text_scene(with_text(evaluate(keyed, time)), TextLook{});
        apply_text_animators(keyed, time, shown);
        for (const Object& o : shown.objects) {
            if (o.type == ObjectType::Text) return text_anim_key(o.effects.anim);
        }
        return std::string{};
    };
    CHECK(keyed_at(0.2) != keyed_at(0.6));
    CHECK(text_anim_per_glyph(an));
    CHECK_FALSE(text_anim_at_rest(an));
    const text3d::AnimatedTextMesh moved = animate_text(mesh, u, an);
    CHECK(moved.triangles.size() == text3d::concat_triangles(mesh).size());
}

TEST_CASE("エディタの文字アニメ: 一度に切り替わる時間は、始まりがどのフレームでも遅れない (M2-57b)") {
    // 始まりは float なので、1/30 秒の倍数にぴったりの値にならない。前は、始まりによって 1 フレーム遅れて出ていた
    TextAnimator type = make_text_animator(TextAnimKind::Typewriter, "textanim1");
    type.type_speed = 10.0f;  // 30 fps で 3 フレームに 1 文字
    type.type_fade = 0.0f;
    TextAnimator pop = make_text_animator(TextAnimKind::Entrance, "textanim1");
    pop.duration = 0.0f;  // 長さ 0 の登場 = 始まりで全部の文字が一度に出る
    int late = 0, early = 0, pop_wrong = 0;
    for (int first = 0; first < 3000; first += 7) {
        type.start = static_cast<float>(first / 30.0);
        for (int r = 0; r < 12; ++r) {
            const int frame = first + r * 3;
            if (typewriter_transforms(type, 12, frame / 30.0)[static_cast<std::size_t>(r)].opacity != 1.0f) ++late;
            if (typewriter_transforms(type, 12, (frame - 1) / 30.0)[static_cast<std::size_t>(r)].opacity != 0.0f) ++early;
        }
        if (first % 5 != 0) continue;
        pop.start = type.start;
        if (!text_anim_at_rest(anim_layer_at(pop, "ABC", first / 30.0))) ++pop_wrong;
        if (text_anim_at_rest(anim_layer_at(pop, "ABC", (first - 1) / 30.0))) ++pop_wrong;
    }
    CHECK(late == 0);
    CHECK(early == 0);
    CHECK(pop_wrong == 0);
}

TEST_CASE("エディタの文字アニメ: タイプライター") {
    TextAnimator a = make_text_animator(TextAnimKind::Typewriter, "textanim1");
    a.start = 1.0f;
    a.type_speed = 10.0f;
    // 1 秒から 0.1 秒ごとに 1 つずつ出る
    std::vector<text3d::AnimTransform> t = typewriter_transforms(a, 4, 1.15);
    CHECK(t[0].opacity == 1.0f);
    CHECK(t[1].opacity == 1.0f);
    CHECK(t[2].opacity == 0.0f);
    CHECK(typewriter_transforms(a, 4, 0.9)[0].opacity == 0.0f);
    // フェード: 出るまでに 0.1 秒かける
    a.type_fade = 0.1f;
    t = typewriter_transforms(a, 4, 1.15);
    CHECK(t[1].opacity == doctest::Approx(0.5f));
    // 退場は同じ時刻に消える
    a.type_fade = 0.0f;
    a.direction = text3d::AnimDirection::Out;
    t = typewriter_transforms(a, 4, 1.15);
    CHECK(t[0].opacity == 0.0f);
    CHECK(t[2].opacity == 1.0f);
    // 全部出たら元の形のまま描ける
    a.direction = text3d::AnimDirection::In;
    CHECK_FALSE(text_anim_at_rest(anim_layer_at(a, "ABC", 1.05)));
    CHECK(text_anim_at_rest(anim_layer_at(a, "ABC", 2.0)));

    Scene s = with_text({});
    a.type_speed = 7.5f;
    a.type_fade = 0.2f;
    a.direction = text3d::AnimDirection::Out;
    s.text_animators.push_back(a);
    Scene back;
    const LoadResult lr = parse_scene(write_scene(s), back);
    REQUIRE(lr.ok);
    CHECK(lr.warnings.empty());
    REQUIRE(back.text_animators.size() == 1);
    const TextAnimator& b = back.text_animators[0];
    CHECK(b.kind == TextAnimKind::Typewriter);
    CHECK(b.type_speed == doctest::Approx(7.5f));
    CHECK(b.type_fade == doctest::Approx(0.2f));
    CHECK(b.start == doctest::Approx(1.0f));
    CHECK(b.direction == text3d::AnimDirection::Out);
    CHECK(has_property(s, "textanim1.type_speed"));
    CHECK(has_property(s, "textanim1.start"));
    CHECK_FALSE(has_property(s, "textanim1.position"));
}

TEST_CASE("ダイアログの文字: 見た目の鍵は形・質感・配置・効果の違いで変わる") {
    // 本体が描いたときにエディタへ知らせるかを決める鍵。ダイアログで変えた値はどれでも鍵が変わること
    const TextLook look = sample_look();
    const std::string base = text_look_key(look);
    CHECK(base == text_look_key(sample_look()));
    const auto differs = [&](auto change) {
        TextLook other = look;
        change(other);
        return text_look_key(other) != base;
    };
    CHECK(differs([](TextLook& l) { l.face_material = text3d::MaterialPreset::Chrome; }));
    CHECK(differs([](TextLook& l) { l.bevel.profile = text3d::BevelProfile::Step; }));
    CHECK(differs([](TextLook& l) { l.bevel.notch = text3d::BevelNotch::Sharp; }));
    CHECK(differs([](TextLook& l) { l.text.string = "確変"; }));
    CHECK(differs([](TextLook& l) { l.transform.position.x = 10.0f; }));
    CHECK(differs([](TextLook& l) { l.transform.rotation.y = 30.0f; }));
    CHECK(differs([](TextLook& l) { l.roughness_scale = 2.0f; }));
    CHECK(differs([](TextLook& l) { l.borders[0].material = text3d::MaterialPreset::Gold; }));
    CHECK(differs([](TextLook& l) { l.glow.strength = 1.5f; }));
}
