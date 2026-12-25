#include <doctest.h>

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/asset_path.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/material_preset.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "text3d/builtin_image.hpp"
#include "text3d/refraction.hpp"

using namespace scene3d;
using text3d::MaterialPreset;

namespace {

Material preset(MaterialPreset p) {
    Material m;
    m.id = "m1";
    apply_preset_values(m, p);
    return m;
}

}  // namespace

TEST_CASE("内蔵のプリセット: 一覧に重なりが無く、名前がある。昔の赤・青・緑メタルは出さない") {
    std::set<std::string> labels;
    std::set<int> values;
    for (const MaterialPreset p : listed_presets()) {
        CHECK_FALSE(preset_label(p).empty());
        labels.insert(std::string(preset_label(p)));
        values.insert(static_cast<int>(p));
    }
    CHECK(labels.size() == listed_presets().size());
    CHECK(values.size() == listed_presets().size());
    CHECK(values.size() == static_cast<std::size_t>(text3d::kMaterialPresetCount) - 3);
    CHECK_FALSE(values.count(static_cast<int>(MaterialPreset::RedMetal)));
    CHECK((preset_label(MaterialPreset::RedMetal) == std::string_view("赤メタル")));
}

TEST_CASE("内蔵のプリセット: 全部の値が保存して読み直しても同じ") {
    Scene s;
    for (int i = 0; i < text3d::kMaterialPresetCount; ++i) {
        const auto p = static_cast<MaterialPreset>(i);
        add_material(s, std::string(preset_label(p)), p);
    }
    Scene back;
    const LoadResult r = parse_scene(write_scene_compact(s), back);
    REQUIRE(r.ok);
    CHECK(r.warnings.empty());
    CHECK(write_scene_compact(back) == write_scene_compact(s));
    REQUIRE(back.materials.size() == s.materials.size());
    for (std::size_t i = 0; i < s.materials.size(); ++i) {
        CHECK((back.materials[i].preset == s.materials[i].preset));
        CHECK((back.materials[i].textures == s.materials[i].textures));
    }
}

TEST_CASE("内蔵のプリセット: 光り方・透け方") {
    const Material glow = preset(MaterialPreset::Emissive);
    CHECK(std::max({glow.emission.x, glow.emission.y, glow.emission.z}) <= 1.0f);  // 色は 1 まで。明るさは強さ
    CHECK(glow.emission_strength > 1.0f);
    CHECK(text3d::is_translucent(resolve_material(preset(MaterialPreset::Glass))));
    CHECK(preset(MaterialPreset::Glass).thickness > 0.0f);
    CHECK(preset(MaterialPreset::Aluminum).metallic == 1.0f);
    // 発光から金にすると、強さも発光色も戻る
    Material m = glow;
    apply_preset_values(m, MaterialPreset::Gold);
    CHECK(m.emission_strength == 1.0f);
    CHECK(m.emission.z == 0.0f);
}

TEST_CASE("内蔵のプリセット: 木目・コンクリートは内蔵の画像を入れ、別のプリセットにすると外す") {
    Material m = preset(MaterialPreset::Wood);
    CHECK(m.texture(TextureKind::BaseColor).file.path == "builtin:wood_color");
    CHECK(m.texture(TextureKind::Roughness).file.path == "builtin:wood_roughness");
    CHECK(m.texture(TextureKind::Normal).file.path == "builtin:wood_normal");
    CHECK((m.projection == UvProjection::Box));
    m.texture(TextureKind::BaseColor).scale_x = 3.0f;
    apply_preset_values(m, MaterialPreset::Concrete);
    CHECK(m.texture(TextureKind::BaseColor).file.path == "builtin:concrete_color");
    CHECK(m.texture(TextureKind::BaseColor).scale_x == 1.0f);
    apply_preset_values(m, MaterialPreset::Gold);
    CHECK_FALSE(has_textures(m));
    CHECK((m.projection == UvProjection::Uv));

    // ユーザーの選んだ画像と投影は残す
    m.texture(TextureKind::Emission).file.path = "glow.png";
    m.projection = UvProjection::Planar;
    apply_preset_values(m, MaterialPreset::Silver);
    CHECK(m.texture(TextureKind::Emission).file.path == "glow.png");
    CHECK((m.projection == UvProjection::Planar));
    apply_preset_values(m, MaterialPreset::Wood);
    CHECK(m.texture(TextureKind::Emission).file.path == "glow.png");
    apply_preset_values(m, MaterialPreset::Chrome);
    CHECK(m.texture(TextureKind::Emission).file.path == "glow.png");
    CHECK(m.texture(TextureKind::BaseColor).file.empty());
}

TEST_CASE("内蔵の画像のパス: プロジェクトの場所に関係なく、そのままの名前で探す") {
    AssetPath a;
    a.path = text3d::builtin_image_path(text3d::BuiltinImage::ConcreteNormal);
    const std::vector<std::string> found = asset_candidates(a, "C:\\work\\movie.aup2");
    REQUIRE(found.size() == 1);
    CHECK(found[0] == "builtin:concrete_normal");
    CHECK(asset_candidates(a, "").size() == 1);
    CHECK(asset_file_name(a) == "コンクリートの法線 (内蔵)");
    a.path = "builtin:unknown";  // 新しい版の画像。見つからない理由と一緒にそのまま出す
    CHECK(asset_file_name(a) == "builtin:unknown");
}

TEST_CASE("枠でプリセットを選ぶ: 名前・ユーザーの画像・投影は残り、カラーメタルは色が付く") {
    Scene s;
    const std::string id = add_shape(s, BasicShapeKind::Box);
    Object& o = *std::find_if(s.objects.begin(), s.objects.end(), [&](const Object& x) { return x.id == id; });
    REQUIRE(shape_material(s, o));
    Material& m = *shape_material(s, o);
    m.name = "看板";
    m.texture(TextureKind::Normal).file.path = "bumps.png";
    m.projection = UvProjection::Planar;
    set_slot_material(s, o, kSlotFront, MaterialPreset::ColorMetal, {0.2f, 0.4f, 0.6f});
    REQUIRE(s.materials.size() == 1);
    CHECK(m.name == "看板");
    CHECK((m.preset == MaterialPreset::ColorMetal));
    CHECK(m.base_color.y == doctest::Approx(0.4f));
    CHECK(m.texture(TextureKind::Normal).file.path == "bumps.png");
    CHECK((m.projection == UvProjection::Planar));
}

TEST_CASE("ホログラム: 半透明の走査線と輪郭の発光。別のプリセットにすると全部戻る") {
    Material m = preset(MaterialPreset::Hologram);
    CHECK((m.alpha_mode == AlphaMode::Blend));
    CHECK(m.texture(TextureKind::Opacity).file.path == "builtin:scanlines");
    CHECK((m.projection == UvProjection::Planar));
    CHECK(resolve_material(m).alpha_image);
    CHECK(m.emission_edge > 0.0f);
    apply_preset_values(m, MaterialPreset::Gold);
    CHECK(m.emission_edge == 0.0f);
    CHECK((m.alpha_mode == AlphaMode::Opaque));
    CHECK_FALSE(has_textures(m));
    CHECK((m.projection == UvProjection::Uv));
}

TEST_CASE("宝石のプリセット (M2-44): 中を光が通り、色がどれも違い、通す色がある。版を上げずに名前で保存する") {
    std::vector<Material> gems;
    for (const MaterialPreset p : listed_presets()) {
        if (is_gem_preset(p)) gems.push_back(make_named_preset(p));
    }
    REQUIRE(gems.size() == 15);  // ダイヤ + 14 種
    CHECK((*gems.front().preset == MaterialPreset::Diamond));
    for (std::size_t i = 0; i < gems.size(); ++i) {
        const text3d::PbrMaterial v = resolve_material(gems[i]);
        INFO(gems[i].name);
        CHECK(text3d::light_passes(v));
        CHECK(v.ior >= 1.5f);
        CHECK(v.dispersion > 0.0f);
        CHECK(std::min({v.base_color.x, v.base_color.y, v.base_color.z}) > 0.0f);  // 吸い込みの計算で 0 の色は真っ黒になる
        CHECK(std::max({v.base_color.x, v.base_color.y, v.base_color.z}) <= 1.0f);
        if (i > 0) CHECK(v.thickness > 0.0f);
        for (std::size_t k = 0; k < i; ++k) CHECK(text3d::length(gems[k].base_color - gems[i].base_color) > 0.1f);
    }
    // 宝石のほかは入らない
    CHECK_FALSE(is_gem_preset(MaterialPreset::Crystal));
    CHECK_FALSE(is_gem_preset(MaterialPreset::Glass));
    CHECK_FALSE(is_gem_preset(MaterialPreset::Hologram));
    CHECK_FALSE(is_gem_preset(MaterialPreset::Gold));
    // 一覧で続けて並ぶ (メニューの「宝石」が 1 つにまとまる)
    int groups = 0;
    bool before = false;
    for (const MaterialPreset p : listed_presets()) {
        groups += is_gem_preset(p) && !before;
        before = is_gem_preset(p);
    }
    CHECK(groups == 1);
    // 保存の名前
    Scene s;
    add_material(s, "a", MaterialPreset::Ruby);
    add_material(s, "b", MaterialPreset::SmokyQuartz);
    const std::string json = write_scene_compact(s);
    CHECK(json.find("\"ruby\"") != std::string::npos);
    CHECK(json.find("\"smokyQuartz\"") != std::string::npos);
    // 宝石から金にすると、透過・厚み・屈折率が戻る
    Material m = gems[1];
    apply_preset_values(m, MaterialPreset::Gold);
    CHECK(m.transmission == 0.0f);
    CHECK(m.thickness == 0.0f);
    CHECK(m.ior == Material{}.ior);
}
