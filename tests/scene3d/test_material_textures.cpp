#include <doctest.h>

#include <algorithm>

#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/material_preview.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/text_look.hpp"
#include "scene3d/scene_io.hpp"

using namespace scene3d;
using doctest::Approx;

namespace {

Material& material(Scene& s, const std::string& id) {
    const auto it = std::find_if(s.materials.begin(), s.materials.end(), [&](const Material& m) { return m.id == id; });
    REQUIRE(it != s.materials.end());
    return *it;
}

Scene textured_scene(std::string& id) {
    Scene s = make_default_stage(Settings{});
    add_material(s, "前");
    id = add_material(s, "木", text3d::MaterialPreset::WhitePlastic);
    Material& m = material(s, id);
    TextureSlot& base = m.texture(TextureKind::BaseColor);
    base.file = make_asset_path("C:\\p\\tex\\wood.png", "C:\\p\\a.aup2");
    base.scale_x = 2.0f;
    base.offset_y = 0.25f;
    base.rotation = 45.0f;
    base.strength = 0.5f;
    base.wrap = TextureWrap::Mirror;
    TextureSlot& rough = m.texture(TextureKind::Roughness);
    rough.file.path = "tex\\gloss.png";
    rough.channel = 1;
    rough.invert = true;
    rough.enabled = false;
    return s;
}

}  // namespace

TEST_CASE("質感の画像: 書いて読み戻せる。使っていないスロットは書かない") {
    std::string id;
    const Scene s = textured_scene(id);
    const std::string text = write_scene_compact(s);
    CHECK(text.find("\"metallic_roughness\"") == std::string::npos);
    CHECK(text.find("tex\\\\wood.png") != std::string::npos);  // プロジェクトからの相対
    Scene back;
    const auto r = parse_scene(text, back);
    REQUIRE(r.ok);
    CHECK(r.warnings.empty());
    CHECK(material(back, id).textures == material(const_cast<Scene&>(s), id).textures);
    CHECK(back.materials[0].textures == Material{}.textures);
    // 画像の無い質感には textures を書かない (今までのシーンデータと同じ)
    Scene plain = make_default_scene(Settings{});
    CHECK(write_scene_compact(plain).find("textures") == std::string::npos);
}

TEST_CASE("質感の画像: 知らないスロット・型の違う値は警告して読み飛ばす") {
    Scene s;
    const auto r = parse_scene(R"({"format":6,"materials":[{"id":"m1","textures":{"depth":{"file":{"path":"h.png"}},
        "normal":{"file":{"path":"n.png"},"scale":[1],"wrap":"tile"}}}]})", s);
    REQUIRE(r.ok);
    CHECK(r.warnings.size() == 3);
    const TextureSlot& n = s.materials[0].texture(TextureKind::Normal);
    CHECK(n.file.path == "n.png");
    CHECK(n.scale_x == 1.0f);
    CHECK(n.wrap == TextureWrap::Repeat);
}

TEST_CASE("質感の画像: 描く値 (強さ・チャンネル・有効)") {
    std::string id;
    Scene s = textured_scene(id);
    Material& m = material(s, id);
    CHECK(has_textures(m));
    text3d::TextureMaps maps = resolve_texture_maps(m);
    CHECK(maps[0].on);
    CHECK(maps[0].strength == Approx(0.5f));
    CHECK(maps[0].wrap == TextureWrap::Mirror);
    CHECK_FALSE(maps[2].on);  // 無効
    // 法線の強さ・AO の強さは質感の項目 (スロットの強さは見ない)
    m.texture(TextureKind::Normal).file.path = "n.png";
    m.texture(TextureKind::Occlusion).file.path = "ao.png";
    m.normal_scale = 2.0f;
    m.occlusion = 0.3f;
    maps = resolve_texture_maps(m);
    CHECK(maps[4].strength == Approx(2.0f));
    CHECK(maps[5].strength == Approx(0.3f));
    // 高さの強さも質感の項目 (M1-11)。初めの値は 5%
    m.texture(TextureKind::Height).file.path = "h.png";
    m.texture(TextureKind::Height).strength = 0.5f;
    CHECK(resolve_texture_maps(m)[8].strength == Approx(0.05f));
    m.height_scale = 0.2f;
    CHECK(resolve_texture_maps(m)[8].strength == Approx(0.2f));
    // 不透明度が画素ごとに変わるのは、切り抜き・半透明で基本色か不透明度の画像があるとき
    CHECK_FALSE(resolve_material(m).alpha_image);
    m.alpha_mode = AlphaMode::Mask;
    CHECK(resolve_material(m).alpha_image);
    m.texture(TextureKind::BaseColor).enabled = false;
    CHECK_FALSE(resolve_material(m).alpha_image);
    CHECK_FALSE(has_textures(Material{}));
}

TEST_CASE("質感の画像: フレームの質感は画像の組の番号 (質感の並びの番号 + 1) を持つ") {
    std::string id;
    Scene s = textured_scene(id);
    const std::string oid = add_shape(s, BasicShapeKind::Box);
    Object& o = *std::find_if(s.objects.begin(), s.objects.end(), [&](const Object& x) { return x.id == oid; });
    CHECK(object_materials(s, o).text.front.textures == 0);
    REQUIRE(assign_slot_material(s, o, kSlotFront, id));
    const std::uint32_t n = object_materials(s, o).text.front.textures;
    REQUIRE(n > 0);
    CHECK(s.materials[n - 1].id == id);
    const SceneIds ids(s);
    CHECK(object_materials(s, o, &ids).text.side.textures == n);
    CHECK(frame_objects(s).front().materials.text.front.textures == n);
}

TEST_CASE("質感の画像: ずらし・拡大率・回転・強さにキーを打てる") {
    std::string id;
    Scene s = textured_scene(id);
    const std::string p = id + ".tex.base_color.";
    CHECK(property_info(s, p + "offset").dims == 2);
    CHECK(property_info(s, p + "scale").dims == 2);
    CHECK(property_info(s, p + "rotation").dims == 1);
    CHECK(property_info(s, p + "strength").dims == 1);
    CHECK_FALSE(property_info(s, p + "offset").affects_shape);
    CHECK(property_info(s, id + ".tex.depth.offset").dims == 0);
    CHECK(property_info(s, id + ".tex.base_color").dims == 0);
    const auto all = list_properties(s);
    CHECK(std::find(all.begin(), all.end(), p + "offset") != all.end());
    CHECK(std::find(all.begin(), all.end(), id + ".tex.normal.offset") == all.end());  // 画像が無い
    Track t;
    t.target = p + "offset";
    Key a, b;
    a.v = {0.0f, 0.0f};
    b.t = 1.0;
    b.v = {1.0f, 0.0f};
    t.keys = {a, b};
    s.animation.push_back(t);
    const Scene at = evaluate(s, 0.5, std::span<const float>{});
    CHECK(material(const_cast<Scene&>(at), id).texture(TextureKind::BaseColor).offset_x == Approx(0.5f));
}

TEST_CASE("質感の画像: 複製・コピー＆ペースト・プレビューに付いていき、プリセットでは変わらない") {
    std::string id;
    Scene s = textured_scene(id);
    const auto textures = material(s, id).textures;
    CHECK(material(s, duplicate_material(s, id)).textures == textures);
    Scene other;
    const std::vector<std::string> ids{id};
    const auto pasted = paste_materials(other, copy_materials(s, ids));
    REQUIRE(pasted.size() == 1);
    CHECK(material(other, pasted[0]).textures == textures);
    const std::string before = material_preview_key(make_material_preview_scene(s, material(s, id), PreviewShape::Sphere));
    apply_preset_values(material(s, id), text3d::MaterialPreset::Gold);
    CHECK(material(s, id).textures == textures);
    Material back = material(other, pasted[0]);
    back.id = id;  // 先に id を戻す (material() は id で探す)
    material(s, id) = back;
    material(s, id).texture(TextureKind::BaseColor).offset_x = 0.1f;
    CHECK(material_preview_key(make_material_preview_scene(s, material(s, id), PreviewShape::Sphere)) != before);
}

TEST_CASE("質感の画像: 空のスロットに入れると画像どおりに見える値にし、入れ替えでは変えない") {
    Material m = make_preset_material("m1", text3d::MaterialPreset::Gold, 1.0f, {1.0f, 1.0f, 1.0f});
    AssetPath a, b;
    a.path = "a.png";
    b.path = "b.png";
    set_texture_file(m, TextureKind::BaseColor, a);
    CHECK(m.base_color.y == 1.0f);
    m.base_color = {0.5f, 0.5f, 0.5f};
    set_texture_file(m, TextureKind::BaseColor, b);  // 入れ替え
    CHECK(m.texture(TextureKind::BaseColor).file.path == "b.png");
    CHECK(m.base_color.y == 0.5f);
    set_texture_file(m, TextureKind::MetallicRoughness, a);
    CHECK(m.metallic == 1.0f);
    CHECK(m.roughness == 1.0f);
    set_texture_file(m, TextureKind::Emission, a);
    CHECK(m.emission.x == 1.0f);
    CHECK(m.alpha_mode == AlphaMode::Opaque);
    set_texture_file(m, TextureKind::Opacity, a);
    CHECK(m.alpha_mode == AlphaMode::Blend);
    m.texture(TextureKind::Opacity).rotation = 30.0f;
    set_texture_file(m, TextureKind::Opacity, {});  // 外す
    CHECK(m.texture(TextureKind::Opacity) == TextureSlot{});
}

TEST_CASE("質感の画像: UV をほかの画像に写す・シーンの画像の一覧") {
    std::string id;
    Scene s = textured_scene(id);
    Material& m = material(s, id);
    CHECK(copy_texture_uv(m, TextureKind::BaseColor) == 1);
    const TextureSlot& rough = m.texture(TextureKind::Roughness);
    CHECK(rough.scale_x == 2.0f);
    CHECK(rough.offset_y == 0.25f);
    CHECK(rough.rotation == 45.0f);
    CHECK(rough.wrap == TextureWrap::Mirror);
    CHECK(rough.channel == 1);  // 画像ごとの項目は変えない
    CHECK(m.texture(TextureKind::Normal) == TextureSlot{});  // 画像の無いスロットには写さない
    m.texture(TextureKind::Occlusion).file = rough.file;
    const auto files = scene_textures(s);
    REQUIRE(files.size() == 2);
    CHECK(files[1].path == "tex\\gloss.png");
}
