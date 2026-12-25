// 質感の窓 (M1-3): ドラッグ＆ドロップの割り当て・不透明度と透明の扱い・サムネイルのシーン
#include <doctest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "material_helpers.hpp"
#include "scene3d/basic_shape.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/material_preset.hpp"
#include "scene3d/material_preview.hpp"
#include "scene3d/model.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/text_look.hpp"
#include "text3d/extrude.hpp"

using namespace scene3d;

namespace {
Object& object_of(Scene& s, const std::string& id) {
    for (Object& o : s.objects) {
        if (o.id == id) return o;
    }
    FAIL("オブジェクトが無い");
    return s.objects.front();
}

text3d::FaceId face(text3d::FaceGroup g, int layer = 0) {
    text3d::FaceId f;
    f.group = g;
    f.layer = static_cast<std::uint8_t>(layer);
    return f;
}
}  // namespace

TEST_CASE("質感の窓: 当たった面の枠 (押し出し・図形・回転体・スイープ・モデル)") {
    Scene s = make_default_stage(Settings{});
    Object& ex = object_of(s, test::golden(s, add_extrude(s, ProfileKind::Star)));
    ex.borders.resize(2);
    using text3d::FaceGroup;
    constexpr std::uint32_t none = text3d::kNoGlyphMaterial;
    CHECK(material_slot_at(ex, face(FaceGroup::Front), none) == kSlotFront);
    CHECK(material_slot_at(ex, face(FaceGroup::FrontBevel), none) == kSlotBevel);
    CHECK(material_slot_at(ex, face(FaceGroup::BackBevel), none) == kSlotBevel);
    CHECK(material_slot_at(ex, face(FaceGroup::Side), none) == kSlotSide);
    CHECK(material_slot_at(ex, face(FaceGroup::Back), none) == kSlotBack);
    CHECK(material_slot_at(ex, face(FaceGroup::Side, 1), none) == kSlotBorder);
    CHECK(material_slot_at(ex, face(FaceGroup::Front, 2), none) == kSlotBorder + 1);
    CHECK(material_slot_at(ex, face(FaceGroup::Front, 3), none) == -1);  // 無い縁取り
    CHECK(material_slots_of(ex) == std::vector<int>{kSlotFront, kSlotBevel, kSlotSide, kSlotBack, kSlotBorder, kSlotBorder + 1});

    Object& box = object_of(s, test::golden(s, add_shape(s, BasicShapeKind::Box)));
    CHECK(material_slot_at(box, face(FaceGroup::Side), none) == kSlotFront);  // 図形は全部前面
    CHECK(material_slots_of(box) == std::vector<int>{kSlotFront});

    Object& rev = object_of(s, test::golden(s, add_revolve(s)));
    CHECK(material_slot_at(rev, face(FaceGroup::Front), none) == kSlotFront);
    CHECK(material_slot_at(rev, face(FaceGroup::Back), none) == kSlotBack);
    CHECK(material_slot_at(rev, face(FaceGroup::Side), none) == kSlotSide);
    CHECK(material_slots_of(rev) == std::vector<int>{kSlotFront, kSlotBack, kSlotSide});

    Object model;
    model.id = "model";
    model.type = ObjectType::Model;
    model.model.materials = {"a", "b", "c"};
    CHECK(material_slot_at(model, face(FaceGroup::Front), 2) == kSlotModel + 2);         // 塊の質感の番号
    CHECK(material_slot_at(model, model_material_face(1), none) == kSlotModel + 1);     // SVG: 面の枠
    CHECK(material_slot_at(model, face(FaceGroup::Front), 7) == -1);                    // 無い質感
    CHECK(material_slots_of(model) == std::vector<int>{kSlotModel, kSlotModel + 1, kSlotModel + 2});

    // ダイアログの文字は押し出しと同じ枠 (M1-10)。縁取りの枠は reserve_text_borders で増やす
    REQUIRE(add_dialog_text(s));
    Object& text = object_of(s, std::string(kTextObjectId));
    CHECK(accepts_materials(text));
    CHECK(material_slot_at(text, face(FaceGroup::FrontBevel), none) == kSlotBevel);
    CHECK(material_slots_of(text) == std::vector<int>{kSlotFront, kSlotBevel, kSlotSide, kSlotBack});
    reserve_text_borders(text, 2);
    reserve_text_borders(text, 1);  // 減らさない
    CHECK(material_slots_of(text) ==
          std::vector<int>{kSlotFront, kSlotBevel, kSlotSide, kSlotBack, kSlotBorder, kSlotBorder + 1});
    // ライト・グループには割り当てない
    Object light;
    light.type = ObjectType::Light;
    CHECK_FALSE(accepts_materials(light));
}

TEST_CASE("質感の窓: 一覧の質感・プリセットを落として割り当てる") {
    Scene s = make_default_stage(Settings{});
    const std::string ex_id = test::golden(s, add_extrude(s, ProfileKind::Star));
    const std::string front_before = object_of(s, ex_id).materials.front;
    const std::string silver = add_material(s, "銀", text3d::MaterialPreset::Silver);
    const std::size_t count = s.materials.size();

    // 一覧の質感を側面へ
    const int side[] = {kSlotSide};
    CHECK(drop_material(s, object_of(s, ex_id), side, silver) == silver);
    CHECK(object_of(s, ex_id).materials.side == silver);
    CHECK(object_of(s, ex_id).materials.front == front_before);
    CHECK(s.materials.size() == count);  // 新しく作らない

    // プリセットを全部の枠へ (Shift): 新しい質感を 1 つ作って全部に
    const std::vector<int> all = material_slots_of(object_of(s, ex_id));
    const Material chrome_values = make_named_preset(text3d::MaterialPreset::Chrome);
    const Material gold_values = make_named_preset(text3d::MaterialPreset::Gold);
    const std::string made = drop_material(s, object_of(s, ex_id), all, {}, &chrome_values);
    REQUIRE(!made.empty());
    CHECK(s.materials.size() == count + 1);
    const Material* m = find_material(s, made);
    REQUIRE(m);
    CHECK(m->name == "クローム");
    CHECK(m->preset == text3d::MaterialPreset::Chrome);
    const Object& ex = object_of(s, ex_id);
    CHECK(ex.materials.front == made);
    CHECK(ex.materials.bevel == made);
    CHECK(ex.materials.side == made);
    CHECK(ex.materials.back == made);
    // 前の質感は消さない (未使用に残る)
    CHECK(find_material(s, front_before) != nullptr);
    CHECK(find_material(s, silver) != nullptr);

    // 無い質感・割り当てられない物・無い枠では何もしない (プリセットの質感も作らない)
    CHECK(drop_material(s, object_of(s, ex_id), side, "m999").empty());
    Object light;
    light.id = "light";
    light.type = ObjectType::Light;
    CHECK(drop_material(s, light, side, {}, &gold_values).empty());
    const int no_border[] = {kSlotBorder + 3};
    CHECK(drop_material(s, object_of(s, ex_id), no_border, {}, &gold_values).empty());
    CHECK(s.materials.size() == count + 1);
    CHECK(validate(s).empty());
}

TEST_CASE("質感の窓: 不透明度を下げたら半透明にする") {
    Material m;
    CHECK(m.alpha_mode == AlphaMode::Opaque);
    m.opacity = 0.5f;
    CHECK(follow_opacity(m, 1.0f));
    CHECK(m.alpha_mode == AlphaMode::Blend);
    // もう半透明・切り抜きなら変えない
    m.alpha_mode = AlphaMode::Mask;
    CHECK_FALSE(follow_opacity(m, 1.0f));
    CHECK(m.alpha_mode == AlphaMode::Mask);
    // 前から 1 未満 (わざと不透明に戻した) なら変えない
    m.alpha_mode = AlphaMode::Opaque;
    CHECK_FALSE(follow_opacity(m, 0.8f));
    CHECK(m.alpha_mode == AlphaMode::Opaque);
    // 1 のままなら変えない
    m.opacity = 1.0f;
    CHECK_FALSE(follow_opacity(m, 1.0f));
    CHECK(m.alpha_mode == AlphaMode::Opaque);
}

TEST_CASE("質感の窓: 視点で当たった面を返す (pick_surface)") {
    Scene s = make_default_stage(Settings{});
    const std::string id = test::golden(s, add_extrude(s, ProfileKind::Rectangle));
    Object& o = object_of(s, id);
    o.transform.rotation = {0.0f, 0.0f, 0.0f};
    const auto mesh = std::make_shared<text3d::TextMesh>(build_extrude_mesh(make_extrude_shape_request(o, ShapeQuality::Final)));
    const auto mesh_of = [&](const Object& x) -> const text3d::TextMesh* { return x.id == id ? mesh.get() : nullptr; };
    const float w = 960.0f, h = 540.0f;
    const FrameCamera cam = make_frame_camera(active_camera(s), w, h, h);
    // 正面の真ん中は前面
    const std::optional<SurfaceHit> hit = pick_surface(s, cam, w, h, w * 0.5f, h * 0.5f, mesh_of);
    REQUIRE(hit);
    CHECK(hit->id == id);
    CHECK(hit->face.group == text3d::FaceGroup::Front);
    CHECK(hit->face.layer == 0);
    CHECK(hit->material == text3d::kNoGlyphMaterial);
    CHECK(hit->depth > 0.0f);
    CHECK(material_slot_at(o, hit->face, hit->material) == kSlotFront);
    CHECK(pick_object(s, cam, w, h, w * 0.5f, h * 0.5f, mesh_of) == id);
    // 横から見ると側面
    s.objects.back().transform.rotation = {0.0f, 90.0f, 0.0f};
    const std::optional<SurfaceHit> side = pick_surface(s, cam, w, h, w * 0.5f, h * 0.5f, mesh_of);
    REQUIRE(side);
    CHECK(side->face.group == text3d::FaceGroup::Side);
    CHECK_FALSE(pick_surface(s, cam, w, h, 2.0f, 2.0f, mesh_of));
}

TEST_CASE("質感の窓: サムネイル・プレビューのシーン") {
    Scene src = make_default_stage(Settings{});
    src.environment.preset = text3d::EnvPreset::Studio;
    src.environment.intensity = 1.5f;
    src.environment.rotation = 30.0f;
    src.effects.exposure = 1.2f;
    src.effects.bloom.intensity = 2.0f;
    const std::string id = add_material(src, "金", text3d::MaterialPreset::Gold);
    const Material& m = *find_material(src, id);

    const Scene p = make_material_preview_scene(src, m, PreviewShape::Sphere);
    REQUIRE(p.objects.size() == 2);  // プレビューの立体とカメラ (M2-1)
    REQUIRE(p.materials.size() == 1);
    const Object& o = p.objects.front();
    CHECK(p.objects.back().type == ObjectType::Camera);
    CHECK(p.active_camera == p.objects.back().id);
    CHECK(o.type == ObjectType::Shape);
    CHECK(o.shape.kind == BasicShapeKind::Sphere);
    CHECK(o.materials.front == id);
    CHECK(p.materials.front().id == id);
    CHECK(p.settings.width == kPreviewSceneSize);
    CHECK(p.settings.height == kPreviewSceneSize);
    CHECK(p.environment.intensity == 1.5f);
    CHECK(p.environment.rotation == 30.0f);
    CHECK(p.effects.exposure == 1.2f);
    CHECK(p.effects.bloom.intensity == 0.0f);  // 効果は掛けない
    CHECK(validate(p).empty());
    // 形はシーンに収まる (球の外接直方体の角が画面の中)
    const FrameCamera cam = make_frame_camera(active_camera(p), 128.0f, 128.0f, static_cast<float>(kPreviewSceneSize), 0.5f);
    const text3d::TextMesh mesh = build_basic_shape_mesh(o.shape);
    for (const auto& g : mesh.glyphs) {
        for (const auto& v : g.walls) {
            const text3d::ScreenPoint sp = text3d::project_to_screen(cam.view_proj, v.pos, 128.0f, 128.0f);
            REQUIRE(sp.visible);
            CHECK(sp.x > 0.0f);
            CHECK(sp.x < 128.0f);
            CHECK(sp.y > 0.0f);
            CHECK(sp.y < 128.0f);
        }
    }
    // 箱・文字
    const Scene box = make_material_preview_scene(src, m, PreviewShape::Box);
    CHECK(box.objects.front().shape.kind == BasicShapeKind::Box);
    const Scene text = make_material_preview_scene(src, m, PreviewShape::Text, "Arial");
    CHECK(text.objects.front().type == ObjectType::Text);
    CHECK(text.objects.front().text.font == "Arial");
    CHECK(text.objects.front().materials.front == id);

    // 鍵: 質感・環境・形が変われば変わり、同じなら同じ
    const std::string key = material_preview_key(p);
    CHECK(key == material_preview_key(make_material_preview_scene(src, m, PreviewShape::Sphere)));
    CHECK(key != material_preview_key(box));
    Material rough = m;
    rough.roughness = 0.9f;
    CHECK(key != material_preview_key(make_material_preview_scene(src, rough, PreviewShape::Sphere)));
    Scene src2 = src;
    src2.environment.rotation = 90.0f;
    CHECK(key != material_preview_key(make_material_preview_scene(src2, m, PreviewShape::Sphere)));
    // シーンの別の値 (オブジェクト・効果のブルーム) は鍵に入らない (描き直さない)
    src2 = src;
    src2.effects.bloom.intensity = 0.0f;
    test::golden(src2, add_shape(src2, BasicShapeKind::Box));
    CHECK(key == material_preview_key(make_material_preview_scene(src2, *find_material(src2, id), PreviewShape::Sphere)));
}

TEST_CASE("質感の窓: 光が中を通る質感の小さな絵は宝石の形で、品質が標準以上なら中の光もたどる (M2-44)") {
    Scene src = make_default_stage(Settings{});
    src.render.preview.crystal = src.render.final.crystal = CrystalQuality::Light;
    Material gold = make_named_preset(text3d::MaterialPreset::Gold), ruby = make_named_preset(text3d::MaterialPreset::Ruby);
    gold.id = "gold";
    ruby.id = "ruby";
    CHECK((resolve_preview_shape(PreviewShape::Auto, gold) == PreviewShape::Sphere));
    CHECK((resolve_preview_shape(PreviewShape::Auto, ruby) == PreviewShape::Gem));
    CHECK((resolve_preview_shape(PreviewShape::Auto, make_named_preset(text3d::MaterialPreset::Glass)) == PreviewShape::Gem));
    CHECK((resolve_preview_shape(PreviewShape::Box, ruby) == PreviewShape::Box));  // 選んだ形はそのまま
    Material toon = ruby;  // 透過を使わない種類は光が通らない
    toon.shader = text3d::ShaderType::Toon;
    CHECK((resolve_preview_shape(PreviewShape::Auto, toon) == PreviewShape::Sphere));

    const Scene light = make_material_preview_scene(src, ruby, PreviewShape::Auto);
    CHECK((light.objects.front().shape.kind == BasicShapeKind::Gem));
    CHECK(validate(light).empty());
    CHECK((light.render.preview.crystal == CrystalQuality::Light));  // 視点・出力と同じ描き方
    const std::string gold_key = material_preview_key(make_material_preview_scene(src, gold, PreviewShape::Auto));
    src.render.final.crystal = CrystalQuality::High;  // 出力だけでも、たどる
    const Scene traced = make_material_preview_scene(src, ruby, PreviewShape::Auto);
    CHECK((traced.render.preview.crystal == CrystalQuality::Standard));
    CHECK(material_preview_key(traced) != material_preview_key(light));  // 描き直す
    CHECK(material_preview_key(make_material_preview_scene(src, gold, PreviewShape::Auto)) == gold_key);  // 金は絵が同じなので描き直さない

    // 宝石は絵からはみ出さない
    const FrameCamera cam = make_frame_camera(active_camera(traced), 128.0f, 128.0f, static_cast<float>(kPreviewSceneSize), 0.5f);
    const text3d::Mat4 world = world_matrix(traced, traced.objects.front());
    const text3d::TextMesh mesh = build_basic_shape_mesh(traced.objects.front().shape);
    float left = 128.0f, right = 0.0f;
    for (const auto& g : mesh.glyphs) {
        for (const auto& v : g.walls) {
            const text3d::ScreenPoint sp = text3d::project_to_screen(cam.view_proj * world, v.pos, 128.0f, 128.0f);
            REQUIRE(sp.visible);
            left = std::min(left, sp.x);
            right = std::max(right, sp.x);
            CHECK(sp.x > 4.0f);
            CHECK(sp.x < 124.0f);
            CHECK(sp.y > 4.0f);
            CHECK(sp.y < 124.0f);
        }
    }
    CHECK(right - left > 90.0f);  // 小さすぎない
}
