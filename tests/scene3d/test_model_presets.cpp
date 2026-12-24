// モデルのプリセット (M2-33): 使うファイルごとの保存・シーンへの追加・小さな絵のシーン
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "scene3d/frame.hpp"
#include "scene3d/light.hpp"
#include "scene3d/model.hpp"
#include "scene3d/model_preview.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/preset_library.hpp"
#include "scene3d/scene_io.hpp"
#include "temp_dir.hpp"

using namespace scene3d;
using scene3d::test::TempDir;

namespace {

std::string utf8(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

// 三角形 1 つ (300 x 100 の面)
std::string triangle_bin() {
    const float v[9] = {0, 0, 0, 3, 0, 0, 0, 1, 0};
    std::string s(sizeof(v), '\0');
    std::memcpy(s.data(), v, sizeof(v));
    return s;
}
std::string triangle_gltf(const std::string& bin, const std::string& images) {
    return R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
      "meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0}]}],
      "buffers":[{"uri":")" + bin + R"(","byteLength":36}],"bufferViews":[{"buffer":0,"byteLength":36}],
      "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[3,1,0]}],
      "images":[)" + images + R"(],"textures":[{"source":0},{"source":1}],
      "materials":[{"name":"塗装","pbrMetallicRoughness":{"baseColorTexture":{"index":0}},"normalTexture":{"index":1}}]})";
}
constexpr const char* kPixel =
    R"({"uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg=="})";

StoredPreset only_model(const std::string& folder) {
    std::vector<std::string> bad;
    std::vector<StoredPreset> list = list_stored_presets(folder, PresetKind::Model, bad);
    REQUIRE(bad.empty());
    REQUIRE(list.size() == 1);
    return list[0];
}

const TextureSlot& texture(const Scene& s, TextureKind k) { return s.materials.at(0).texture(k); }

}  // namespace

TEST_CASE("モデルのプリセット: glTF を .bin・画像ごと、場所の関係のまま保存する") {
    const TempDir t;
    const std::string project = t.write("作品/a.aup2", "");
    t.write("素材/車/data/形 a.bin", triangle_bin());
    t.write("素材/車/tex/塗装.png", "paint");
    const std::string gltf = t.write("素材/車/車.gltf", triangle_gltf("data/\\u5f62%20a.bin", std::string("{\"uri\":\"tex/\\u5857\\u88c5.png\"},") + kPixel));
    REQUIRE((model_file_names(gltf) == std::vector<std::string>{"data/形 a.bin", "tex/塗装.png"}));  // JSON のエスケープと URI の %20

    Scene scene;
    const std::string id = add_model(scene, make_asset_path(gltf, project), load_model_file(gltf));
    Object& o = scene.objects.back();
    o.transform.position = {500.0f, 20.0f, 0.0f};
    o.transform.rotation = {0.0f, 45.0f, 0.0f};
    o.model.size = 250.0f;
    o.visible = false;
    o.time_in = 2.0f;
    scene.materials[0].roughness = 0.31f;
    scene.materials.push_back({});  // 使っていない質感は保存しない
    scene.materials.back().id = "m99";
    REQUIRE(texture(scene, TextureKind::Normal).file.image == 1);

    const std::string folder = utf8(t.dir / "Plugin" / "scene3d" / "Model");
    const PresetSaveResult saved = save_stored_preset(folder, PresetKind::Model, "赤い車", model_preset_scene(scene, id), project);
    CHECK(saved.error.empty());
    CHECK(saved.missing.empty());
    CHECK(saved.files == 3);  // モデル・.bin・画像 (質感とモデルの両方が使う画像も 1 枚だけ)

    // 元のファイルを全部消しても、モデルも画像も使える
    std::filesystem::remove_all(t.dir / std::filesystem::path(u8"素材"));
    const StoredPreset p = only_model(folder);
    CHECK((p.name == "赤い車"));
    REQUIRE(p.scene.objects.size() == 1);
    CHECK(p.scene.materials.size() == 1);
    const Object& kept = p.scene.objects[0];
    CHECK(load_model_file(kept.model.file.path).error.empty());
    CHECK(kept.model.file.path.ends_with("files\\車.gltf"));
    CHECK(texture(p.scene, TextureKind::BaseColor).file.path.ends_with("files\\tex\\塗装.png"));
    CHECK(stat_file(texture(p.scene, TextureKind::BaseColor).file.path).has_value());
    // 埋め込みの画像は、写したモデルの中のまま
    CHECK((texture(p.scene, TextureKind::Normal).file.path == kept.model.file.path));
    CHECK(texture(p.scene, TextureKind::Normal).file.image == 1);
    // 値は残し、置き場所・表示・出す範囲は初めに戻す
    CHECK(kept.model.size == 250.0f);
    CHECK(kept.transform.rotation.y == 45.0f);
    CHECK(kept.transform.position.x == 0.0f);
    CHECK(kept.visible);
    CHECK(kept.time_in == 0.0f);
    CHECK(p.scene.materials[0].roughness == doctest::Approx(0.31f));

    // シーンに足す: 新しい id・プリセットの名前・プロジェクトからの相対
    Scene other;
    add_model(other, make_asset_path(gltf, project), {});
    const std::vector<std::string> first = add_preset_objects(other, p, project, {10.0f, 0.0f, 0.0f});
    const std::vector<std::string> second = add_preset_objects(other, p, project);
    REQUIRE(first.size() == 1);
    REQUIRE(second.size() == 1);
    CHECK(first[0] != second[0]);
    const Object* added = find_object(other, first[0]);
    REQUIRE(added);
    CHECK((added->name == "赤い車"));
    CHECK(added->transform.position.x == 10.0f);
    CHECK(added->model.file.path.starts_with("..\\"));
    CHECK(find_asset(added->model.file, project).has_value());
    REQUIRE(added->model.materials.size() == 1);
    const Material* m = find_material(other, added->model.materials[0]);
    REQUIRE(m);
    CHECK(m->roughness == doctest::Approx(0.31f));
    CHECK(added->model.materials[0] != find_object(other, second[0])->model.materials[0]);
    CHECK(scene_uses_directory(other, parent_directory(p.path), project));
}

TEST_CASE("モデルのプリセット: OBJ は .mtl と、隣のフォルダの画像も写す") {
    const TempDir t;
    t.write("椅子/textures/wood.png", "wood");
    t.write("椅子/source/mat/chair.mtl", "newmtl 木\nKd 1 1 1\nmap_Kd ../../textures/wood.png\nnewmtl 布\nmap_Kd none.png\n");
    const std::string obj = t.write("椅子/source/chair.obj",
                                    "mtllib mat/chair.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\nusemtl 木\nf 1/1 2/2 3/3\n");
    Scene scene;
    const std::string id = add_model(scene, make_asset_path(obj, ""), load_model_file(obj));
    REQUIRE(stat_file(texture(scene, TextureKind::BaseColor).file.path).has_value());
    const std::string folder = utf8(t.dir / "Model");
    const PresetSaveResult saved = save_stored_preset(folder, PresetKind::Model, "椅子", model_preset_scene(scene, id), "");
    CHECK(saved.ok());
    CHECK(saved.files == 3);
    REQUIRE(saved.missing.size() == 1);
    CHECK((saved.missing[0] == "none.png"));

    std::filesystem::remove_all(t.dir / std::filesystem::path(u8"椅子"));
    const StoredPreset p = only_model(folder);
    const std::string dir = parent_directory(p.path);
    CHECK((p.scene.objects.at(0).model.file.path == dir + "\\files\\source\\chair.obj"));
    CHECK((texture(p.scene, TextureKind::BaseColor).file.path == dir + "\\files\\textures\\wood.png"));
    const ModelFile again = load_model_file(p.scene.objects[0].model.file.path);  // 「質感を読み直し」でも画像が見つかる
    CHECK(again.mtl.size() == 1);
    REQUIRE(again.materials.size() == 2);
    CHECK(stat_file(sibling_asset(p.scene.objects[0].model.file, again.materials[0].texture(TextureKind::BaseColor).file.path).path).has_value());
}

TEST_CASE("モデルのプリセット: 同じ名前のファイルを使うモデルが 2 つあっても混ざらない") {
    const TempDir t;
    Scene scene;
    for (const char* dir : {"a", "b"}) {
        t.write(std::string(dir) + "/m.mtl", std::string("newmtl x\nKd 1 0 0\n# ") + dir);
        const std::string obj = t.write(std::string(dir) + "/m.obj", "mtllib m.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl x\nf 1 2 3\n");
        add_model(scene, make_asset_path(obj, ""), load_model_file(obj));
    }
    const std::string folder = utf8(t.dir / "Model");
    CHECK(save_stored_preset(folder, PresetKind::Model, "m", scene, "").files == 4);
    const StoredPreset p = only_model(folder);
    REQUIRE(p.scene.objects.size() == 2);
    CHECK(p.scene.objects[0].model.file.path.ends_with("\\files\\m.obj"));
    CHECK(p.scene.objects[1].model.file.path.ends_with("\\files\\2\\m.obj"));
    CHECK(stat_file(parent_directory(p.path) + "\\files\\2\\m.mtl").has_value());
}

TEST_CASE("モデルのプリセット: モデルでないものは空") {
    Scene scene;
    const std::string light = add_light(scene, LightType::Point);
    CHECK(model_preset_scene(scene, light).objects.empty());
    CHECK(model_preset_scene(scene, "none").objects.empty());
}

TEST_CASE("モデルの小さな絵: 大きさ・場所・向きに関係なく、全部がちょうど収まる") {
    for (const float size : {0.5f, 300.0f, 200000.0f}) {
        CAPTURE(size);
        Scene scene;
        ModelFile file;
        const std::string id = add_model(scene, {"a.glb", {}}, file);
        Object& o = scene.objects.back();
        o.transform.position = {size * 3.0f, -size, 0.0f};
        o.transform.rotation = {20.0f, 60.0f, 0.0f};
        o.model.fit = false;
        o.model.units = kModelBaseUnits * size;
        BuiltShape shape;
        auto mesh = std::make_shared<text3d::TextMesh>();
        mesh->glyphs.resize(1);
        mesh->glyphs[0].walls.resize(3);  // 空でなければよい (絵の大きさは bounds で決まる)
        mesh->bounds = {{-1, -2, 0}, {1, 2, 0.5f}};
        shape.mesh = mesh;
        const auto shape_of = [&](const Object& x) { return x.type == ObjectType::Model ? &shape : nullptr; };
        const Scene s = make_model_preview_scene(scene, shape_of);
        REQUIRE(s.objects.size() == 3);
        const FrameCamera cam = make_frame_camera(active_camera(s), 256.0f, 256.0f, 256.0f);
        const text3d::Mat4 world = world_matrix(s, s.objects[1]);
        const text3d::Bounds box = model_draw_bounds(s.objects[1], mesh->bounds);
        float widest = 0.0f;
        for (int c = 0; c < 8; ++c) {
            const text3d::Vec4 p = cam.view_proj * (world * text3d::Vec4{(c & 1) ? box.max.x : box.min.x, (c & 2) ? box.max.y : box.min.y,
                                                                       (c & 4) ? box.max.z : box.min.z, 1.0f});
            REQUIRE(p.w > 0.0f);
            CHECK(p.z / p.w > 0.0f);
            CHECK(p.z / p.w < 1.0f);
            widest = std::max({widest, std::fabs(p.x / p.w), std::fabs(p.y / p.w)});
        }
        CHECK(widest == doctest::Approx(0.92f).epsilon(0.01));
    }
    CHECK(make_model_preview_scene({}, [](const Object&) -> const BuiltShape* { return nullptr; }).objects.empty());
}
