#include <doctest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "material_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/text_look.hpp"

using namespace scene3d;

namespace {

void check_same(const text3d::PbrMaterial& a, const text3d::PbrMaterial& b) {
    CHECK(a.base_color.x == b.base_color.x);
    CHECK(a.base_color.y == b.base_color.y);
    CHECK(a.base_color.z == b.base_color.z);
    CHECK(a.metallic == b.metallic);
    CHECK(a.roughness == b.roughness);
    CHECK(a.emission.x == b.emission.x);
    CHECK(a.emission.y == b.emission.y);
    CHECK(a.emission.z == b.emission.z);
    CHECK(a.transmission == b.transmission);
    CHECK(a.ior == b.ior);
    CHECK(a.dispersion == b.dispersion);
    CHECK(a.see_through == b.see_through);
    CHECK(a.iridescence == b.iridescence);
    CHECK(a.film_thickness == b.film_thickness);
}

// 版 4 の resolve_material (preset の値から始めて基本の 4 つで上書き)
text3d::PbrMaterial resolve_v4(std::optional<text3d::MaterialPreset> preset, Vec3 base, float metallic, float roughness, Vec3 emission) {
    text3d::PbrMaterial p = preset ? text3d::preset_material(*preset) : text3d::PbrMaterial{};
    p.base_color = base;
    p.metallic = metallic;
    p.roughness = roughness;
    p.emission = emission;
    return p;
}

Track keys(const std::string& target, float a, float b) {
    return Track{target, {Key{0.0, {a}, Ease::Linear, {}, {}}, Key{1.0, {b}, Ease::Linear, {}, {}}}};
}

}  // namespace

TEST_CASE("質感 (版 5): 版 4 以前はプリセットの全部の値から始めて読み替え、描く値は前と同じ") {
    // クリスタル・ダイヤは透過・屈折率・分散・透けて見える割合がプリセットの中にだけあった
    const char* v4 = R"({"format": 4,
      "materials": [
        {"id": "m1", "name": "結晶", "preset": "crystal", "base_color": [0.5, 0.6, 0.7], "roughness": 0.1},
        {"id": "m2", "name": "ダイヤ", "preset": "diamond"},
        {"id": "m3", "name": "金", "preset": "gold", "metallic": 0.5, "emission": [1, 0, 0]},
        {"id": "m4", "name": "独自", "base_color": [0.2, 0.3, 0.4], "metallic": 0, "roughness": 0.6}
      ]})";
    Scene s;
    const LoadResult r = parse_scene(v4, s);
    REQUIRE(r.ok);
    CHECK(r.warnings.empty());
    REQUIRE(s.materials.size() == 4);
    using text3d::MaterialPreset;
    const text3d::PbrMaterial crystal = text3d::preset_material(MaterialPreset::Crystal);
    check_same(resolve_material(s.materials[0]),
               resolve_v4(MaterialPreset::Crystal, {0.5f, 0.6f, 0.7f}, crystal.metallic, 0.1f, crystal.emission));
    const text3d::PbrMaterial diamond = text3d::preset_material(MaterialPreset::Diamond);
    check_same(resolve_material(s.materials[1]), diamond);
    const text3d::PbrMaterial gold = text3d::preset_material(MaterialPreset::Gold);
    check_same(resolve_material(s.materials[2]), resolve_v4(MaterialPreset::Gold, gold.base_color, 0.5f, gold.roughness, {1, 0, 0}));
    check_same(resolve_material(s.materials[3]), resolve_v4(std::nullopt, {0.2f, 0.3f, 0.4f}, 0.0f, 0.6f, {}));
    // 値は質感に入る (プリセットは表示用に残る)
    CHECK(s.materials[0].preset == MaterialPreset::Crystal);
    CHECK(s.materials[0].transmission == crystal.transmission);
    CHECK(s.materials[0].ior == crystal.ior);
    CHECK(s.materials[0].see_through == crystal.see_through);

    // 今の版 (版 5 以降) で書き、読み戻しても同じ値
    const std::string text = write_scene_compact(s);
    CHECK(text.find("\"format\":" + std::to_string(kSceneFormat)) != std::string::npos);
    CHECK(text.find("\"transmission\"") != std::string::npos);
    Scene back;
    const LoadResult r2 = parse_scene(text, back);
    REQUIRE(r2.ok);
    CHECK(r2.warnings.empty());
    REQUIRE(back.materials.size() == 4);
    for (std::size_t i = 0; i < 4; ++i) check_same(resolve_material(back.materials[i]), resolve_material(s.materials[i]));
    CHECK(back.materials[1].preset == MaterialPreset::Diamond);
}

TEST_CASE("質感 (版 5): preset は表示用で、値はプリセットから取らない") {
    Scene s;
    REQUIRE(parse_scene(R"({"format": 5, "materials": [{"id": "m1", "preset": "crystal", "roughness": 0.4}]})", s).ok);
    REQUIRE(s.materials.size() == 1);
    CHECK(s.materials[0].preset == text3d::MaterialPreset::Crystal);
    CHECK(s.materials[0].transmission == 0.0f);  // 書いていないので既定値
    CHECK(resolve_material(s.materials[0]).transmission == 0.0f);
    CHECK(s.materials[0].roughness == doctest::Approx(0.4f));
}

TEST_CASE("質感 (版 5): 全部の項目を書いて読み戻せる。既定値の項目は書かない") {
    Scene s;
    Material m;
    m.id = "m1";
    m.name = "全部";
    s.materials.push_back(m);
    std::string text = write_scene_compact(s);
    for (const char* key : {"opacity", "specular", "ior", "occlusion", "normal_scale", "transmission", "refraction", "dispersion",
                            "thickness", "see_through", "iridescence", "film_thickness", "emission_strength", "emission_edge", "alpha_mode",
                            "alpha_cutoff", "double_sided", "projection"}) {
        CHECK_MESSAGE(text.find(std::string("\"") + key + "\"") == std::string::npos, key);
    }
    Material& w = s.materials[0];
    w.base_color = {0.1f, 0.2f, 0.3f};
    w.opacity = 0.5f;
    w.metallic = 0.25f;
    w.roughness = 0.75f;
    w.specular = 0.8f;
    w.ior = 1.33f;
    w.occlusion = 0.6f;
    w.normal_scale = 2.0f;
    w.transmission = 0.9f;
    w.refraction = 0.5f;
    w.dispersion = 0.03f;
    w.thickness = 12.0f;
    w.see_through = 0.4f;
    w.iridescence = 0.7f;
    w.film_thickness = 550.0f;
    w.emission = {1.0f, 0.5f, 0.0f};
    w.emission_strength = 3.0f;
    w.emission_edge = 0.6f;
    w.alpha_mode = AlphaMode::Mask;
    w.alpha_cutoff = 0.3f;
    w.double_sided = true;
    w.projection = UvProjection::Box;
    text = write_scene_compact(s);
    Scene back;
    const LoadResult r = parse_scene(text, back);
    REQUIRE(r.ok);
    CHECK(r.warnings.empty());
    REQUIRE(back.materials.size() == 1);
    const Material& b = back.materials[0];
    CHECK(b.base_color.z == doctest::Approx(0.3f));
    CHECK(b.opacity == doctest::Approx(0.5f));
    CHECK(b.metallic == doctest::Approx(0.25f));
    CHECK(b.roughness == doctest::Approx(0.75f));
    CHECK(b.specular == doctest::Approx(0.8f));
    CHECK(b.ior == doctest::Approx(1.33f));
    CHECK(b.occlusion == doctest::Approx(0.6f));
    CHECK(b.normal_scale == doctest::Approx(2.0f));
    CHECK(b.transmission == doctest::Approx(0.9f));
    CHECK(b.refraction == doctest::Approx(0.5f));
    CHECK(b.dispersion == doctest::Approx(0.03f));
    CHECK(b.thickness == doctest::Approx(12.0f));
    CHECK(b.emission_edge == doctest::Approx(0.6f));
    CHECK(resolve_material(b).emission_edge == doctest::Approx(0.6f));
    CHECK(b.see_through == doctest::Approx(0.4f));
    CHECK(b.iridescence == doctest::Approx(0.7f));
    CHECK(b.film_thickness == doctest::Approx(550.0f));
    CHECK(b.emission.y == doctest::Approx(0.5f));
    CHECK(b.emission_strength == doctest::Approx(3.0f));
    CHECK(b.alpha_mode == AlphaMode::Mask);
    CHECK(b.alpha_cutoff == doctest::Approx(0.3f));
    CHECK(b.double_sided);
    CHECK(b.projection == UvProjection::Box);
    CHECK(resolve_material(b).projection == UvProjection::Box);
    CHECK_FALSE(b.preset.has_value());
    // 発光の強さは描く値の発光に掛ける
    CHECK(resolve_material(b).emission.x == doctest::Approx(3.0f));
    // 知らない透明の扱いは警告して既定のまま
    Scene bad;
    const LoadResult rb = parse_scene(R"({"format": 5, "materials": [{"id": "m1", "alpha_mode": "glass"}]})", bad);
    REQUIRE(rb.ok);
    CHECK(rb.warnings.size() == 1);
    CHECK(bad.materials[0].alpha_mode == AlphaMode::Opaque);
}

TEST_CASE("質感 (版 5): 版 4 では新しい項目を読まない (知らない項目として警告)") {
    Scene s;
    const LoadResult r = parse_scene(R"({"format": 4, "materials": [{"id": "m1", "opacity": 0.5}]})", s);
    REQUIRE(r.ok);
    CHECK(r.warnings.size() == 1);
    CHECK(s.materials[0].opacity == 1.0f);
}

TEST_CASE("質感 (版 5): プリセットの質感は全部の値を持ち、描く値はプリセットと同じ") {
    for (int i = 0; i < text3d::kMaterialPresetCount; ++i) {
        const auto p = static_cast<text3d::MaterialPreset>(i);
        const Material m = make_preset_material("m", p, 1.0f);
        check_same(resolve_material(m), text3d::preset_material(p));
        Material a;
        a.opacity = 0.1f;
        a.double_sided = true;
        a.projection = UvProjection::Planar;
        apply_preset_values(a, p);
        CHECK(a.preset == p);
        CHECK(a.opacity == text3d::preset_material(p).opacity);  // プリセットに無い項目は既定値に戻す
        CHECK_FALSE(a.double_sided);
        // 投影は形に合わせて選ぶものなので残す (画像のあるプリセットは三面投影にする。M1-8)
        CHECK(a.projection == (has_textures(a) ? (p == text3d::MaterialPreset::Hologram ? UvProjection::Planar : UvProjection::Box) : UvProjection::Planar));
        check_same(resolve_material(a), text3d::preset_material(p));
    }
}

TEST_CASE("質感 (版 5): 新しい項目にキーを打てる") {
    Scene s;
    const std::string id = add_material(s, "ガラス");
    const std::vector<std::string> props = list_properties(s);
    for (const char* name : {"base_color", "opacity", "metallic", "roughness", "specular", "ior", "transmission", "refraction",
                             "dispersion", "thickness", "see_through", "emission", "emission_strength", "emission_edge", "normal_scale", "height_scale", "occlusion"}) {
        const std::string target = id + "." + name;
        CHECK_MESSAGE(std::find(props.begin(), props.end(), target) != props.end(), target);
        CHECK_MESSAGE(property_info(s, target).dims == (std::string(name) == "base_color" || std::string(name) == "emission" ? 3 : 1),
                      target);
        CHECK_FALSE(property_info(s, target).affects_shape);
    }
    s.animation.push_back(keys(id + ".opacity", 1.0f, 0.0f));
    s.animation.push_back(keys(id + ".emission_strength", 0.0f, 4.0f));
    s.animation.push_back(keys(id + ".ior", 1.0f, 2.0f));
    const Scene at = evaluate(s, 0.5);
    CHECK(at.materials[0].opacity == doctest::Approx(0.5f));
    CHECK(at.materials[0].emission_strength == doctest::Approx(2.0f));
    CHECK(at.materials[0].ior == doctest::Approx(1.5f));
    CHECK(validate(s).empty());
}

TEST_CASE("質感の一覧: 作成・複製・名前・並び替え") {
    Scene s;
    const std::string a = add_material(s, "", text3d::MaterialPreset::Chrome);
    const std::string b = add_material(s, "白", text3d::MaterialPreset::WhitePlastic);
    REQUIRE(s.materials.size() == 2);
    CHECK(s.materials[0].name == "質感");
    CHECK(s.materials[0].preset == text3d::MaterialPreset::Chrome);
    CHECK(s.materials[1].metallic == 0.0f);
    s.animation.push_back(keys(a + ".roughness", 0.1f, 0.9f));
    s.controls.push_back(Control{"k1", "つや", 0.0f, 0.0f, 1.0f, {ControlBinding{a + ".metallic", 0, 1.0f, 0.0f}}});

    const std::string c = duplicate_material(s, a);
    REQUIRE_FALSE(c.empty());
    CHECK(c != a);
    REQUIRE(s.materials.size() == 3);
    CHECK(s.materials[1].id == c);  // 元のすぐ後ろ
    CHECK(s.materials[1].name == "質感 のコピー");
    CHECK(s.materials[1].preset == text3d::MaterialPreset::Chrome);
    CHECK(find_track(s, c + ".roughness") != nullptr);
    CHECK(find_track(s, a + ".roughness") != nullptr);
    CHECK(s.controls[0].bindings.size() == 1);  // コントロールの結び付けは写さない
    CHECK(duplicate_material(s, "nothing").empty());

    CHECK(rename_material(s, b, "白いプラスチック"));
    CHECK(find_material(s, b)->name == "白いプラスチック");
    CHECK_FALSE(rename_material(s, "nothing", "x"));

    CHECK(move_material(s, b, 0));
    CHECK(s.materials[0].id == b);
    CHECK(move_material(s, b, 99));  // 範囲外は端へ
    CHECK(s.materials.back().id == b);
    CHECK(move_material(s, b, -1));
    CHECK(s.materials.front().id == b);
    CHECK_FALSE(move_material(s, "nothing", 0));
    CHECK(validate(s).empty());
}

TEST_CASE("質感の一覧: 消すと枠は既定に戻り、キー・結び付けも消える。id は使い回さない") {
    Scene s;
    const std::string o = test::golden(s, add_extrude(s, ProfileKind::Star));
    Object& obj = s.objects.back();
    const std::string front = obj.materials.front;
    set_slot_material(s, obj, kSlotSide, text3d::MaterialPreset::Silver, {});
    const std::string side = obj.materials.side;
    REQUIRE(assign_slot_material(s, obj, kSlotBevel, side));
    CHECK(obj.materials.bevel == side);
    CHECK_FALSE(assign_slot_material(s, obj, kSlotBevel, "nothing"));
    CHECK_FALSE(assign_slot_material(s, obj, kSlotBorder, side));  // 縁取りが無い
    CHECK(material_use_counts(s).at(side) == 2);
    s.animation.push_back(keys(side + ".roughness", 0.1f, 0.9f));
    s.animation.push_back(keys(o + ".extrude.corner", 0.0f, 1.0f));
    s.controls.push_back(Control{"k1", "つや", 0.0f, 0.0f, 1.0f, {ControlBinding{side + ".metallic", 0, 1.0f, 0.0f}}});

    CHECK(delete_material(s, side));
    CHECK_FALSE(find_material(s, side));
    CHECK(s.objects.back().materials.side.empty());
    CHECK(s.objects.back().materials.bevel.empty());
    CHECK(s.objects.back().materials.front == front);
    CHECK(s.animation.size() == 1);
    CHECK(s.controls[0].bindings.empty());
    CHECK_FALSE(delete_material(s, side));
    CHECK(validate(s).empty());
    // 新しく作っても消した id は使わない
    CHECK(add_material(s, "新") != side);
    // ダイアログの文字の質感は消さない・未使用に数えない
    s.materials.push_back(make_preset_material("_text_front", text3d::MaterialPreset::Gold, 1.0f));
    CHECK_FALSE(delete_material(s, "_text_front"));
    const std::vector<std::string> unused = unused_materials(s);
    CHECK(std::find(unused.begin(), unused.end(), "_text_front") == unused.end());
    remove_unused_materials(s);
    CHECK(find_material(s, "_text_front"));
    CHECK(find_material(s, front));
    CHECK(s.materials.size() == 2);
}

TEST_CASE("質感の一覧: コピー＆ペーストは新しい id で足す (キーも。別のシーンへも)") {
    Scene src;
    const std::string a = add_material(src, "金", text3d::MaterialPreset::Gold);
    const std::string b = add_material(src, "銀", text3d::MaterialPreset::Silver);
    src.materials[0].opacity = 0.5f;
    src.animation.push_back(keys(a + ".roughness", 0.1f, 0.9f));
    const std::string ids[1] = {a};
    const std::string clip = copy_materials(src, ids);
    CHECK(clip.find("銀") == std::string::npos);

    // 同じシーンに貼る
    const std::vector<std::string> added = paste_materials(src, clip);
    REQUIRE(added.size() == 1);
    CHECK(added[0] != a);
    CHECK(added[0] != b);
    CHECK(find_material(src, added[0])->name == "金");
    CHECK(find_material(src, added[0])->opacity == doctest::Approx(0.5f));
    CHECK(find_track(src, added[0] + ".roughness") != nullptr);
    CHECK(validate(src).empty());

    // 別のシーンに貼る (オブジェクトの入ったシーンデータでも質感だけ)
    Scene dst = make_default_stage(Settings{});
    test::golden(dst, add_shape(dst, BasicShapeKind::Box));
    const std::size_t objects = dst.objects.size();
    const std::size_t materials = dst.materials.size();
    const std::vector<std::string> pasted = paste_materials(dst, write_scene_compact(src));
    CHECK(pasted.size() == src.materials.size());
    CHECK(dst.materials.size() == materials + src.materials.size());
    CHECK(dst.objects.size() == objects);
    CHECK(validate(dst).empty());
    CHECK(paste_materials(dst, "ただの文字").empty());
}
