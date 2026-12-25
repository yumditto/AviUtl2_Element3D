// プリセットの保存先と、画像ごと保存する形 (M2-31) のテスト
#include <doctest.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include "scene3d/material_edit.hpp"
#include "scene3d/model.hpp"
#include "scene3d/pbr_set.hpp"
#include "scene3d/preset_library.hpp"
#include "scene3d/scene_io.hpp"
#include "temp_dir.hpp"
#include "text3d/builtin_image.hpp"

using namespace scene3d;
using scene3d::test::TempDir;

namespace {

std::string utf8(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

Scene material_scene(Material m) {
    m.id = "m1";
    Scene s;
    s.materials.push_back(std::move(m));
    return s;
}

const TextureSlot& slot(const Scene& s, TextureKind k) { return s.materials.at(0).texture(k); }

// path のファイルがあるか (シーンの \ 区切りのまま)
bool exists(const std::string& path) { return stat_file(path).has_value(); }

struct RootGuard {
    explicit RootGuard(std::string root) { set_preset_root(std::move(root)); }
    RootGuard(const RootGuard&) = delete;
    RootGuard& operator=(const RootGuard&) = delete;
    ~RootGuard() { set_preset_root({}); }
};

}  // namespace

TEST_CASE("プリセットの保存先: 本体のデータのフォルダの Plugin\\scene3d。分からなければプラグインの隣") {
    CHECK((preset_root_from("C:\\ProgramData\\aviutl2", "D:\\x\\scene3d.aux2") == "C:\\ProgramData\\aviutl2\\Plugin\\scene3d"));
    CHECK((preset_root_from("C:\\ProgramData\\aviutl2\\", "") == "C:\\ProgramData\\aviutl2\\Plugin\\scene3d"));
    CHECK((preset_root_from("", "C:\\ProgramData\\aviutl2\\Plugin\\scene3d.aux2") == "C:\\ProgramData\\aviutl2\\Plugin\\scene3d"));
    CHECK((preset_root_from("", "C:\\ProgramData\\aviutl2\\Plugin\\Scene3D\\scene3d.aux2") == "C:\\ProgramData\\aviutl2\\Plugin\\Scene3D"));
    CHECK(preset_root_from("", "").empty());
}

TEST_CASE("プリセット: 画像ごと保存し、フォルダを移しても読める") {
    const TempDir t;
    const std::string wood = t.write("project/tex/木.png", "wood");
    const std::string other = t.write("別/木.png", "other");
    const std::string project = t.write("project/a.aup2", "");
    Material m;
    m.name = "古い木/1";
    m.roughness = 0.37f;
    m.texture(TextureKind::BaseColor).file = make_asset_path(wood, project);
    m.texture(TextureKind::BaseColor).scale_x = 3.0f;
    m.texture(TextureKind::Roughness).file = make_asset_path(wood, project);  // 同じ画像は 1 枚だけ写す
    m.texture(TextureKind::Normal).file = make_asset_path(other, project);    // 同じ名前の別の画像
    m.texture(TextureKind::Height).file = {std::string(text3d::builtin_image_path(text3d::BuiltinImage::WoodColor)), {}};
    REQUIRE((m.texture(TextureKind::BaseColor).file.path == "tex\\木.png"));

    const std::string folder = utf8(t.dir / "Plugin" / "scene3d" / "Material");
    const PresetSaveResult saved = save_stored_preset(folder, PresetKind::Material, m.name, material_scene(m), project);
    CHECK(saved.error.empty());
    CHECK(saved.missing.empty());
    CHECK(saved.files == 2);
    REQUIRE(exists(saved.path));

    // 元の画像を消し、フォルダごと別の場所へ移す
    std::filesystem::remove_all(t.dir / "project");
    std::filesystem::remove_all(t.dir / std::filesystem::path(u8"別"));
    std::filesystem::rename(t.dir / "Plugin", t.dir / "moved");
    const std::string moved = utf8(t.dir / "moved" / "scene3d" / "Material");
    std::vector<std::string> bad;
    const std::vector<StoredPreset> list = list_stored_presets(moved, PresetKind::Material, bad);
    CHECK(bad.empty());
    REQUIRE(list.size() == 1);
    CHECK((list[0].name == "古い木/1"));
    const Scene& s = list[0].scene;
    REQUIRE(s.materials.size() == 1);
    CHECK(s.materials[0].roughness == 0.37f);
    CHECK(slot(s, TextureKind::BaseColor).scale_x == 3.0f);
    CHECK(is_absolute_path(slot(s, TextureKind::BaseColor).file.path));
    CHECK(exists(slot(s, TextureKind::BaseColor).file.path));
    CHECK((slot(s, TextureKind::BaseColor).file == slot(s, TextureKind::Roughness).file));
    CHECK((asset_file_name(slot(s, TextureKind::Normal).file) == "木 (2).png"));
    CHECK(exists(slot(s, TextureKind::Normal).file.path));
    CHECK((slot(s, TextureKind::Height).file == m.texture(TextureKind::Height).file));

    // シーンに入れるとプロジェクトからの相対
    Scene placed = s;
    place_preset_assets(placed, utf8(t.dir / "moved" / "b.aup2"));
    CHECK((slot(placed, TextureKind::BaseColor).file.path.starts_with("scene3d\\Material\\")));
    CHECK((slot(placed, TextureKind::Height).file == m.texture(TextureKind::Height).file));
    const std::string dir = parent_directory(list[0].path);
    CHECK(scene_uses_directory(placed, dir, utf8(t.dir / "moved" / "b.aup2")));
    CHECK_FALSE(scene_uses_directory(placed, dir + "x", utf8(t.dir / "moved" / "b.aup2")));
    CHECK_FALSE(scene_uses_directory(Scene{}, dir, ""));
}

TEST_CASE("プリセット: 同じ名前でも上書きしない。名前を変えてもフォルダと画像の場所は変わらない") {
    const TempDir t;
    const std::string image = t.write("a.png", "a");
    const std::string folder = utf8(t.dir / "Material");
    Material m;
    m.texture(TextureKind::BaseColor).file = make_asset_path(image, "");
    const PresetSaveResult first = save_stored_preset(folder, PresetKind::Material, "金", material_scene(m), "");
    const PresetSaveResult second = save_stored_preset(folder, PresetKind::Material, "金", material_scene(m), "");
    REQUIRE(first.error.empty());
    REQUIRE(second.error.empty());
    CHECK((first.path != second.path));
    std::vector<std::string> bad;
    std::vector<StoredPreset> list = list_stored_presets(folder, PresetKind::Material, bad);
    REQUIRE(list.size() == 2);
    const auto image_of = [](const std::vector<StoredPreset>& presets, const std::string& path) {
        const auto it = std::find_if(presets.begin(), presets.end(), [&](const StoredPreset& p) { return p.path == path; });
        return it == presets.end() ? std::string() : slot(it->scene, TextureKind::BaseColor).file.path;
    };
    const std::string before = image_of(list, first.path);
    CHECK(exists(before));

    REQUIRE(rename_stored_preset(first.path, PresetKind::Material, "赤い\"金\""));
    CHECK_FALSE(rename_stored_preset(first.path, PresetKind::Model, "x"));
    CHECK_FALSE(rename_stored_preset(folder + "\\無い\\preset.json", PresetKind::Material, "x"));
    list = list_stored_presets(folder, PresetKind::Material, bad);
    REQUIRE(list.size() == 2);
    CHECK(std::any_of(list.begin(), list.end(), [](const StoredPreset& p) { return p.name == "赤い\"金\""; }));
    CHECK((image_of(list, first.path) == before));
    CHECK(bad.empty());
}

TEST_CASE("プリセット: 見つからない画像は前の場所を指したままにして知らせる") {
    const TempDir t;
    Material m;
    m.texture(TextureKind::Normal).file = {"tex\\n.png", "C:\\old\\tex\\n.png"};
    const std::string folder = utf8(t.dir / "Material");
    const PresetSaveResult saved = save_stored_preset(folder, PresetKind::Material, "a", material_scene(m), "D:\\new\\a.aup2");
    CHECK(saved.error.empty());
    CHECK(saved.files == 0);
    REQUIRE(saved.missing.size() == 1);
    CHECK((saved.missing[0] == "n.png"));
    std::vector<std::string> bad;
    const std::vector<StoredPreset> list = list_stored_presets(folder, PresetKind::Material, bad);
    REQUIRE(list.size() == 1);
    CHECK((slot(list[0].scene, TextureKind::Normal).file.path == "D:\\new\\tex\\n.png"));
}

TEST_CASE("プリセット: モデルに埋め込まれた画像は取り出す。取り出せなければモデルごと写す") {
    const TempDir t;
    // 1x1 の PNG と、画像でない中身を data URI で持つ glTF
    const std::string gltf = t.write("車.gltf", R"({"asset":{"version":"2.0"},"images":[
      {"uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg=="},
      {"uri":"data:image/png;base64,AAAAAAAA"}]})");
    Material m;
    m.texture(TextureKind::BaseColor).file = make_asset_path(gltf, "");
    m.texture(TextureKind::BaseColor).file.image = 0;
    m.texture(TextureKind::Normal).file = make_asset_path(gltf, "");
    m.texture(TextureKind::Normal).file.image = 1;
    const std::string folder = utf8(t.dir / "Material");
    const PresetSaveResult saved = save_stored_preset(folder, PresetKind::Material, "車", material_scene(m), "");
    CHECK(saved.error.empty());
    CHECK(saved.files == 2);
    std::vector<std::string> bad;
    const std::vector<StoredPreset> list = list_stored_presets(folder, PresetKind::Material, bad);
    REQUIRE(list.size() == 1);
    const AssetPath& color = slot(list[0].scene, TextureKind::BaseColor).file;
    CHECK((asset_file_name(color) == "車_1.png"));
    CHECK(color.image == -1);
    CHECK(exists(color.path));
    const AssetPath& normal = slot(list[0].scene, TextureKind::Normal).file;
    CHECK((asset_file_name(normal) == "車.gltf (画像 2)"));
    CHECK(normal.image == 1);
    CHECK(exists(normal.path));
}

TEST_CASE("プリセット: 読めないもの・種類の違うもの・関係ないフォルダ") {
    const TempDir t;
    t.write("Material/壊れた/preset.json", "{");
    t.write("Material/別/preset.json", write_preset_text(PresetKind::Model, "車", Scene{}));
    t.write("Material/新しい/preset.json", R"({"format":"scene3d-preset","version":99,"kind":"material","scene":{}})");
    t.write("Material/シーン/preset.json", write_scene_compact(Scene{}));
    t.write("Material/画像だけ/a.png", "a");
    t.write("Material/a.png", "a");
    std::vector<std::string> bad;
    CHECK(list_stored_presets(utf8(t.dir / "Material"), PresetKind::Material, bad).empty());
    CHECK(bad.size() == 4);
    bad.clear();
    CHECK(list_stored_presets(utf8(t.dir / "無い"), PresetKind::Material, bad).empty());
    CHECK(list_stored_presets("", PresetKind::Material, bad).empty());
    CHECK(bad.empty());
    CHECK_FALSE(save_stored_preset("", PresetKind::Material, "a", Scene{}, "").error.empty());
    // フォルダの場所にファイルがある (作れない)
    CHECK_FALSE(save_stored_preset(utf8(t.dir / "Material" / "a.png"), PresetKind::Material, "a", Scene{}, "").error.empty());
}

TEST_CASE("プリセット: 前に「\\u8d64」のような名前で保存した質感は、名前を直して読む") {
    const TempDir t;
    Scene s;
    s.materials.push_back({});
    s.materials[0].id = "m1";
    s.materials[0].name = R"(\u8d64 1)";
    t.write("Material/a/preset.json", write_preset_text(PresetKind::Material, s.materials[0].name, s));
    std::vector<std::string> bad;
    const std::vector<StoredPreset> list = list_stored_presets(utf8(t.dir / "Material"), PresetKind::Material, bad);
    REQUIRE(list.size() == 1);
    CHECK(list[0].name == "赤 1");
    CHECK(list[0].scene.materials.at(0).name == "赤 1");
}

TEST_CASE("プリセット: 環境は全部の値と画像を保存する") {
    const TempDir t;
    const std::string image = t.write("空/夕焼け.hdr", "hdr");
    Scene s;
    Environment& e = s.environment;
    e.file = make_asset_path(image, "");
    e.resolution = 2048;
    e.intensity = 1.5f;
    e.rotation = 40.0f;
    e.adjust.tint = {1.0f, 0.5f, 0.25f};
    e.adjust.contrast = 1.2f;
    e.background.show = true;
    e.background.blur = 0.3f;
    e.atmosphere.sky.sun_elevation = 3.0f;
    e.atmosphere.sun_shadows = false;
    const std::string folder = utf8(t.dir / "Environment");
    const PresetSaveResult saved = save_stored_preset(folder, PresetKind::Environment, "夕焼け", s, "");
    REQUIRE(saved.ok());
    CHECK(saved.files == 1);
    std::vector<std::string> bad;
    const std::vector<StoredPreset> list = list_stored_presets(folder, PresetKind::Environment, bad);
    REQUIRE(list.size() == 1);
    Environment back = list[0].scene.environment;
    CHECK((asset_file_name(back.file) == "夕焼け.hdr"));
    CHECK_FALSE((back == e));  // 画像の場所だけが違う
    back.file = e.file;
    CHECK((back == e));
    back.background.opacity = 0.5f;
    CHECK_FALSE((back == e));
}

TEST_CASE("プリセット: フォルダにそのまま置いたファイル") {
    const TempDir t;
    t.write("Environment/b.hdr", "");
    t.write("Environment/a.png", "");
    t.write("Environment/メモ.txt", "");
    t.write("Environment/pack/c.exr", "");
    t.write("Environment/pack/深い/d.exr", "");           // 2 つ下は見ない
    t.write("Environment/夕焼け/preset.json", "{}");        // プリセットの中は除く
    t.write("Environment/夕焼け/files/e.hdr", "");
    t.write("Environment/夕焼け/f.hdr", "");
    const std::vector<std::string> files = list_plain_files(utf8(t.dir / "Environment"), is_image_file_name);
    REQUIRE(files.size() == 3);
    CHECK((asset_file_name({files[0], {}}) == "a.png"));
    CHECK((asset_file_name({files[1], {}}) == "b.hdr"));
    CHECK((asset_file_name({files[2], {}}) == "c.exr"));
    CHECK(list_plain_files(utf8(t.dir / "Environment"), is_image_file_name, 0).size() == 2);
    CHECK(list_plain_files(utf8(t.dir / "Environment"), is_image_file_name, 2).size() == 4);
    CHECK(list_plain_files("", is_image_file_name).empty());
    CHECK(list_plain_files(utf8(t.dir / "無い"), is_image_file_name).empty());
}

TEST_CASE("外部ファイルを探す順: プリセットの保存先の中のファイルは、今の保存先からも探す") {
    const AssetPath a{"..\\..\\ProgramData\\aviutl2\\Plugin\\scene3d\\Material\\木\\files\\a.png",
                      "C:\\ProgramData\\aviutl2\\Plugin\\Scene3D\\Material\\木\\files\\a.png"};
    CHECK(asset_candidates(a, "D:\\p\\q\\a.aup2").size() == 2);  // 保存先を決めていなければ今まで通り
    const RootGuard root("E:\\aviutl2\\data\\Plugin\\scene3d");
    const std::vector<std::string> c = asset_candidates(a, "D:\\p\\q\\a.aup2");
    REQUIRE(c.size() == 3);
    CHECK((c[2] == "E:\\aviutl2\\data\\Plugin\\scene3d\\Material\\木\\files\\a.png"));
    // 保存先の外・今の保存先の中は変わらない
    CHECK(asset_candidates({"C:\\tex\\a.png", {}}, "").size() == 1);
    CHECK(asset_candidates({"E:\\aviutl2\\data\\Plugin\\scene3d\\Model\\a.glb", {}}, "").size() == 1);
    CHECK(asset_candidates({"C:\\Plugin\\scene3d\\", {}}, "").size() == 1);
}
