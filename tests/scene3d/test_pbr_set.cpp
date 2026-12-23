// 配布されている PBR テクスチャのセットの振り分け (M1-5b)
#include <doctest.h>

#include <string>
#include <vector>

#include "scene3d/pbr_set.hpp"
#include "scene3d/scene_io.hpp"

using namespace scene3d;

namespace {
PbrName name_of(const std::string& file) {
    PbrName n;
    CHECK_MESSAGE(parse_pbr_name(file, n), file);
    return n;
}
std::vector<std::string> in(const std::string& dir, std::vector<std::string> files) {
    for (std::string& f : files) f = dir + "\\" + f;
    return files;
}
}  // namespace

TEST_CASE("PBR セット: 配布元ごとの名前を読む") {
    struct Case {
        const char* file;
        const char* set;
        PbrMap map;
        int resolution;
    };
    const Case cases[] = {
        // ambientCG (新しい名前・古い名前)
        {"Wood049_1K-JPG_Color.jpg", "Wood049", PbrMap::BaseColor, 1024},
        {"Wood049_1K-JPG_NormalGL.jpg", "Wood049", PbrMap::NormalGl, 1024},
        {"Wood049_1K-JPG_NormalDX.jpg", "Wood049", PbrMap::NormalDx, 1024},
        {"Metal032_4K-PNG_Metalness.png", "Metal032", PbrMap::Metallic, 4096},
        {"PavingStones036_8K_AmbientOcclusion.png", "PavingStones036", PbrMap::Occlusion, 8192},
        {"PavingStones036_8K_Displacement.png", "PavingStones036", PbrMap::Height, 8192},
        // Poly Haven
        {"rusty_metal_02_diff_1k.jpg", "rusty_metal_02", PbrMap::BaseColor, 1024},
        {"rusty_metal_02_nor_gl_1k.exr", "rusty_metal_02", PbrMap::NormalGl, 1024},
        {"rusty_metal_02_nor_dx_2k.png", "rusty_metal_02", PbrMap::NormalDx, 2048},
        {"rusty_metal_02_arm_1k.jpg", "rusty_metal_02", PbrMap::Packed, 1024},
        {"rusty_metal_02_rough_1k.exr", "rusty_metal_02", PbrMap::Roughness, 1024},
        {"rusty_metal_rough_1k.exr", "rusty_metal", PbrMap::Roughness, 1024},
        {"helmet_metalRough.png", "helmet", PbrMap::MetalRough, 0},
        {"rusty_metal_02_spec_ior_1k.exr", "rusty_metal_02", PbrMap::Other, 1024},
        // Quixel・Poliigon・そのほか
        {"vlkhcbxia_2K_Albedo.jpg", "vlkhcbxia", PbrMap::BaseColor, 2048},
        {"vlkhcbxia_2K_Gloss.jpg", "vlkhcbxia", PbrMap::Gloss, 2048},
        {"WoodFlooring044_COL_2K_METALNESS.jpg", "WoodFlooring044", PbrMap::BaseColor, 2048},
        {"WoodFlooring044_COL_VAR1_2K_SPECULAR.jpg", "WoodFlooring044", PbrMap::BaseColor, 2048},
        {"WoodFlooring044_METALNESS_2K_METALNESS.jpg", "WoodFlooring044", PbrMap::Metallic, 2048},
        {"brick wall-base color-2048x2048.png", "brick wall", PbrMap::BaseColor, 2048},
        {"DamagedHelmet_metallicRoughness.jpg", "DamagedHelmet", PbrMap::MetalRough, 0},
        {"Rock_BaseColor.tga", "Rock", PbrMap::BaseColor, 0},
        {"RockNormalMap.tif", "Rock", PbrMap::NormalGl, 0},
        {"C:\\tex\\Leaf (Opacity).png", "Leaf", PbrMap::Opacity, 0},
        {"basecolor.png", "", PbrMap::BaseColor, 0},
    };
    for (const Case& c : cases) {
        CAPTURE(c.file);
        const PbrName n = name_of(c.file);
        CHECK(n.map == c.map);
        CHECK(n.resolution == c.resolution);
        CHECK(n.set == c.set);
    }
    PbrName n;
    CHECK_FALSE(parse_pbr_name("Wood049.png", n));
    CHECK(n.set == "Wood049");
    CHECK_FALSE(parse_pbr_name("rusty_metal_02.png", n));  // 番号の前の metal は種類ではない
    CHECK_FALSE(parse_pbr_name("Color_01.png", n));
    CHECK_FALSE(parse_pbr_name("", n));
}

TEST_CASE("PBR セット: フォルダの中をまとめる (見本・形式違い・法線の向き)") {
    const auto files = in("C:\\tex\\Wood049", {"Wood049_1K-JPG_Color.jpg", "Wood049_1K-JPG_NormalDX.jpg", "Wood049_1K-JPG_NormalGL.jpg",
                                               "Wood049_1K-JPG_Roughness.jpg", "Wood049_1K-JPG_Displacement.jpg",
                                               "Wood049_1K-JPG.usdc", "Wood049.png"});
    const auto sets = find_pbr_sets(files);
    REQUIRE(sets.size() == 1);
    const PbrSet& s = sets[0];
    CHECK(s.name == "Wood049");
    CHECK(s.base_color == files[0]);
    CHECK(s.normal == files[2]);  // OpenGL 式を選ぶ
    CHECK_FALSE(s.normal_directx);
    CHECK(s.roughness == files[3]);
    CHECK(s.height == files[4]);
    CHECK(s.metallic.empty());
    // DirectX 式しか無ければそれを使う
    const auto dx = find_pbr_sets(std::vector<std::string>{files[0], files[1]});
    REQUIRE(dx.size() == 1);
    CHECK(dx[0].normal == files[1]);
    CHECK(dx[0].normal_directx);
}

TEST_CASE("PBR セット: 解像度は大きい方・同じなら PNG。見本の画像は種類とみなさない") {
    const auto files = in("D:/a", {"worn_metal_diff_1k.jpg", "worn_metal_diff_4k.jpg", "worn_metal_diff_2k.png", "worn_metal_rough_1k.exr",
                                   "worn_metal_rough_1k.png", "worn_metal.png"});
    const auto sets = find_pbr_sets(files);
    REQUIRE(sets.size() == 1);
    CHECK(sets[0].name == "worn_metal");
    CHECK(sets[0].base_color == files[1]);
    CHECK(sets[0].roughness == files[4]);
    CHECK(sets[0].metallic.empty());
}

TEST_CASE("PBR セット: 名前・フォルダが違えば別のセット。基本色の無い 1 枚は使わない") {
    std::vector<std::string> files = in("C:\\t", {"A_Color.png", "A_Roughness.png", "B_albedo.png", "C_Roughness.png", "photo.jpg"});
    files.push_back("C:\\t\\Marble\\textures\\basecolor.png");
    files.push_back("C:\\t\\Marble\\textures\\normal.png");
    const auto sets = find_pbr_sets(files);
    REQUIRE(sets.size() == 3);
    CHECK(sets[0].name == "A");
    CHECK(sets[1].name == "B");
    CHECK(sets[2].name == "Marble");  // 名前に種類しか無ければフォルダの名前
    CHECK_FALSE(sets[2].normal.empty());
    // 1 枚から同じセットを探す
    const auto a = find_pbr_set_of(files[1], files);
    REQUIRE(a.size() == 1);
    CHECK(a[0].name == "A");
    CHECK(a[0].base_color == files[0]);
    CHECK(find_pbr_set_of(files[4], files).empty());
    CHECK(find_pbr_sets({}).empty());
}

TEST_CASE("PBR セット: 質感を作る (画像どおりに見える値・相対パス)") {
    Scene scene;
    PbrSet set;
    set.name = "Wood";
    set.base_color = "C:\\p\\tex\\w_Color.png";
    set.gloss = "C:\\p\\tex\\w_Gloss.png";
    set.normal = "C:\\p\\tex\\w_NormalDX.png";
    set.normal_directx = true;
    set.opacity = "C:\\p\\tex\\w_Opacity.png";
    set.height = "C:\\p\\tex\\w_Displacement.png";
    const std::string id = add_pbr_set(scene, set, "C:\\p\\movie.aup2");
    REQUIRE(scene.materials.size() == 1);
    const Material& m = scene.materials[0];
    CHECK(m.id == id);
    CHECK(m.name == "Wood");
    CHECK(m.texture(TextureKind::BaseColor).file.path == "tex\\w_Color.png");
    CHECK(m.base_color.x == 1.0f);
    CHECK(m.metallic == 0.0f);  // 金属感の画像が無い = 金属ではない
    CHECK(m.roughness == 1.0f);
    CHECK(m.texture(TextureKind::Roughness).invert);
    CHECK(m.texture(TextureKind::Normal).invert);
    CHECK(m.alpha_mode == AlphaMode::Mask);
    CHECK(m.texture(TextureKind::Occlusion).file.empty());
    CHECK(m.texture(TextureKind::Height).file.path == "tex\\w_Displacement.png");
    CHECK(m.height_scale == Material{}.height_scale);
    // 保存して読み直しても同じ
    Scene back;
    const LoadResult loaded = parse_scene(write_scene(scene), back);
    REQUIRE_MESSAGE(loaded.ok, loaded.error);
    CHECK(back.materials[0].textures == m.textures);
}

TEST_CASE("PBR セット: まとめ画像 (arm) と別々の画像") {
    Scene scene;
    PbrSet set;
    set.name = "x";
    set.packed = "/t/x_arm.png";
    add_pbr_set(scene, set, "");
    {
        const Material& m = scene.materials[0];
        CHECK(m.texture(TextureKind::MetallicRoughness).active());
        CHECK_FALSE(m.texture(TextureKind::Roughness).active());
        CHECK(m.texture(TextureKind::Occlusion).active());
        CHECK(m.texture(TextureKind::Occlusion).channel == 0);
        CHECK(m.metallic == 1.0f);
        CHECK(m.roughness == 1.0f);
    }
    set.roughness = "/t/x_rough.png";  // 粗さだけ別にある: 金属感はまとめ画像の青
    set.occlusion = "/t/x_ao.png";
    add_pbr_set(scene, set, "");
    {
        const Material& m = scene.materials[1];
        CHECK_FALSE(m.texture(TextureKind::MetallicRoughness).active());
        CHECK(m.texture(TextureKind::Roughness).file.absolute.find("rough") != std::string::npos);
        CHECK(m.texture(TextureKind::Metallic).channel == 2);
        CHECK(m.texture(TextureKind::Occlusion).file.absolute.find("_ao") != std::string::npos);
    }
    // glTF のまとめ画像は赤を AO に使わない
    PbrSet gltf;
    gltf.metal_rough = "/t/h_metallicRoughness.png";
    add_pbr_set(scene, gltf, "");
    CHECK(scene.materials[2].name == "質感");
    CHECK_FALSE(scene.materials[2].texture(TextureKind::Occlusion).active());
}
