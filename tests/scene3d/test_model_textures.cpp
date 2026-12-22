// モデルの画像 (M1-9) のテスト: glTF の質感 → スロット・埋め込みの画像の取り出し・画像の場所
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "scene3d/boolean.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/model.hpp"
#include "scene3d/model_image.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/user_preset.hpp"
#include "text3d/material_draw.hpp"
#include "text3d/pbr.hpp"
#include "temp_dir.hpp"

using namespace scene3d;
using scene3d::test::TempDir;

namespace {

ModelProps props_of(AssetPath file) {
    ModelProps p;
    p.file = std::move(file);
    return p;
}

// 三角形 1 枚 (位置 36 バイト・UV 0 = 全部 0・UV 1 = (0,0) (1,0) (0,1)、各 24 バイト)
std::string triangle_bin() {
    const float v[] = {0, 0, 0, 1, 0, 0, 0, 1, 0, /* uv0 */ 0, 0, 0, 0, 0, 0, /* uv1 */ 0, 0, 1, 0, 0, 1};
    return {reinterpret_cast<const char*>(v), sizeof(v)};
}

struct Doc {
    std::string materials = "{}";
    std::string textures;    // textures 配列の中身
    std::string images;      // images 配列の中身
    std::string samplers;
    std::string views;       // 追加の bufferView (前に , を付ける)
    std::string primitives;  // 空なら質感 0 の三角形 1 枚
    std::string buffer_uri = "tri.bin";
    std::size_t buffer_size = 84;
};

std::string gltf(const Doc& d) {
    const std::string tri = R"({"attributes":{"POSITION":0,"TEXCOORD_0":1,"TEXCOORD_1":2},"material":0})";
    return R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"meshes":[{"primitives":[)" +
           (d.primitives.empty() ? tri : d.primitives) + R"(]}],"materials":[)" + d.materials + R"(],"textures":[)" + d.textures +
           R"(],"images":[)" + d.images + R"(],"samplers":[)" + d.samplers + R"(],"buffers":[{"byteLength":)" +
           std::to_string(d.buffer_size) + (d.buffer_uri.empty() ? std::string() : R"(,"uri":")" + d.buffer_uri + "\"") +
           R"(}],"bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":24},{"buffer":0,"byteOffset":60,"byteLength":24})" +
           d.views + R"(],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},)"
           R"({"bufferView":1,"componentType":5126,"count":3,"type":"VEC2"},{"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"}]})";
}

std::string glb(std::string json, std::string bin) {
    while (json.size() % 4) json += ' ';
    while (bin.size() % 4) bin += '\0';
    std::string out = "glTF";
    const auto u32 = [&](std::size_t n) {
        const auto v = static_cast<std::uint32_t>(n);
        out.append(reinterpret_cast<const char*>(&v), 4);
    };
    u32(2);
    u32(28 + json.size() + bin.size());
    u32(json.size());
    out += "JSON" + json;
    u32(bin.size());
    out += std::string("BIN\0", 4) + bin;
    return out;
}

ModelFile load(const TempDir& tmp, const Doc& d) {
    tmp.write("tri.bin", triangle_bin());
    ModelFile f = load_model_file(tmp.write("m.gltf", gltf(d)));
    REQUIRE(f.ok());
    return f;
}

bool has_note(const ModelFile& f, std::string_view part) {
    for (const std::string& n : f.notes) {
        if (n.find(part) != std::string::npos) return true;
    }
    return false;
}

float max_u(const ModelPart& p, std::size_t first, std::size_t count) {
    float u = 0.0f;
    for (std::size_t i = first; i < first + count; ++i) u = std::max(u, p.uvs[i].x);
    return u;
}

}  // namespace

TEST_CASE("glTF の画像: 全部の種類がスロットに入り、値は掛ける数のまま") {
    TempDir tmp;
    Doc d;
    d.materials = R"({"name":"m","pbrMetallicRoughness":{"baseColorFactor":[0.5,1,1,0.25],"baseColorTexture":{"index":0},"metallicFactor":0.9,
"roughnessFactor":0.8,"metallicRoughnessTexture":{"index":1}},"normalTexture":{"index":2,"scale":0.6},"occlusionTexture":{"index":1,"strength":0.4},
"emissiveFactor":[1,0.5,0],"emissiveTexture":{"index":3},"alphaMode":"MASK","alphaCutoff":0.3})";
    d.textures = R"({"source":0,"sampler":0},{"source":1},{"source":2,"sampler":1},{"source":3})";
    d.images = R"({"uri":"tex/base%20color.png"},{"uri":"orm.png"},{"uri":"data:image/png;base64,iVBO"},{"bufferView":3,"mimeType":"image/png"})";
    d.samplers = R"({"wrapS":33071,"wrapT":33071},{"wrapS":33648,"wrapT":10497})";
    d.views = R"(,{"buffer":0,"byteLength":4})";
    const ModelFile f = load(tmp, d);
    REQUIRE(f.materials.size() == 1);
    const ModelMaterial& m = f.materials[0];
    CHECK((m.texture(TextureKind::BaseColor).file.path == "tex/base color.png"));
    CHECK((m.texture(TextureKind::BaseColor).wrap == TextureWrap::Clamp));
    CHECK((m.texture(TextureKind::MetallicRoughness).file.path == "orm.png"));
    CHECK((m.texture(TextureKind::Occlusion).file.path == "orm.png"));
    CHECK(m.texture(TextureKind::Normal).file.image == 2);
    CHECK((m.texture(TextureKind::Normal).wrap == TextureWrap::Mirror));
    CHECK(m.texture(TextureKind::Emission).file.image == 3);
    CHECK(has_note(f, "横と縦で違う貼り方"));

    // シーンの質感: 画像の場所はモデルのファイルと同じフォルダから、埋め込みはモデルのファイル + 番号
    Scene s;
    const AssetPath file = make_asset_path("C:\\work\\models\\m.gltf", "C:\\work\\a.aup2");
    add_model(s, file, f);
    const Material& r = s.materials.back();
    CHECK((r.texture(TextureKind::BaseColor).file.path == "models\\tex\\base color.png"));
    CHECK((r.texture(TextureKind::BaseColor).file.absolute == "C:\\work\\models\\tex\\base color.png"));
    CHECK((r.texture(TextureKind::Normal).file.path == "models\\m.gltf"));
    CHECK(r.texture(TextureKind::Normal).file.image == 2);
    CHECK(r.base_color.x == doctest::Approx(0.5f));
    CHECK(r.metallic == doctest::Approx(0.9f));
    CHECK(r.roughness == doctest::Approx(0.8f));
    CHECK(r.normal_scale == doctest::Approx(0.6f));
    CHECK(r.occlusion == doctest::Approx(0.4f));
    CHECK(r.emission.x == doctest::Approx(1.0f));
    CHECK((r.alpha_mode == AlphaMode::Mask));
    CHECK(r.alpha_cutoff == doctest::Approx(0.3f));
    CHECK(r.opacity == doctest::Approx(0.25f));
    CHECK((r.projection == UvProjection::Uv));

    // 保存して読むと同じ (埋め込みの番号も)
    Scene back;
    const auto parsed = parse_scene(write_scene_compact(s), back);
    REQUIRE(parsed.ok);
    CHECK(parsed.warnings.empty());
    CHECK((back.materials.back().textures == r.textures));
    CHECK(scene_textures(back).size() == 4);

    // 自作のプリセットにしても、番号は残る
    const auto preset = read_user_preset(write_user_preset(r, "C:\\work\\a.aup2", [](const std::string&) { return true; }), "");
    REQUIRE(preset);
    CHECK(preset->texture(TextureKind::Normal).file.image == 2);
    CHECK((place_user_preset(*preset, "C:\\work\\a.aup2").texture(TextureKind::Normal) == r.texture(TextureKind::Normal)));

    // 変えたものを読み直しで戻す
    Object& o = s.objects.back();
    s.materials.back().textures = {};
    reload_model_materials(s, o, f);
    CHECK((s.materials.back().textures == back.materials.back().textures));
}

TEST_CASE("glTF の画像: 不透明なら基本色のαは使わない、古い光沢の拡張は粗さに直す") {
    TempDir tmp;
    Doc d;
    d.materials = R"({"pbrMetallicRoughness":{"baseColorFactor":[1,1,1,0.25]}},{"extensions":{"KHR_materials_pbrSpecularGlossiness":
{"diffuseFactor":[0.2,0.3,0.4,1],"glossinessFactor":0.75,"diffuseTexture":{"index":0},"specularGlossinessTexture":{"index":0}}}})";
    d.textures = R"({"source":0})";
    d.images = R"({"uri":"sg.png"})";
    const ModelFile f = load(tmp, d);
    REQUIRE(f.materials.size() == 2);
    const Material opaque = model_file_material(f, 0, {});
    CHECK((opaque.alpha_mode == AlphaMode::Opaque));
    CHECK(opaque.opacity == 1.0f);
    const Material gloss = model_file_material(f, 1, props_of({"a.gltf", {}}));
    CHECK(gloss.metallic == 0.0f);
    CHECK((gloss.texture(TextureKind::BaseColor).file.path == "sg.png"));
    // 粗さ = 1 - つや (画像のα 0.6 × 0.75)
    const text3d::TextureMap map = resolve_texture_maps(gloss)[static_cast<std::size_t>(TextureKind::Roughness)];
    CHECK(gloss.roughness * text3d::texture_scalar(map, {0.0f, 0.0f, 0.0f, 0.6f}) == doctest::Approx(1.0f - 0.6f * 0.75f));
}

TEST_CASE("glTF の画像: KHR_texture_transform は同じ座標になるスロットの値に直す") {
    TempDir tmp;
    Doc d;
    d.materials = R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":0,"extensions":{"KHR_texture_transform":
{"offset":[0.3,2.7],"rotation":0.6,"scale":[2,0.5]}}}}},{"pbrMetallicRoughness":{"baseColorTexture":{"index":1,"extensions":{"KHR_texture_transform":
{"offset":[-0.5,-0.5],"scale":[2,2]}}}}})";
    d.textures = R"({"source":0},{"source":0,"sampler":0})";
    d.images = R"({"uri":"a.png"})";
    d.samplers = R"({"wrapS":33071,"wrapT":33071})";
    const ModelFile f = load(tmp, d);
    const auto uv_of = [&](std::size_t i, text3d::Vec2 uv) {
        return text3d::transform_uv(resolve_texture_maps(model_file_material(f, i, props_of({"a.gltf", {}})))[0].uv, uv);
    };
    const float c = std::cos(0.6f), s = std::sin(0.6f);
    for (const text3d::Vec2 uv : {text3d::Vec2{0, 0}, {1, 0}, {0.2f, 0.9f}}) {
        // glTF Sample Renderer と同じ: u' = c·(su) + s·(sv) + ox、v' = -s·(su) + c·(sv) + oy。繰り返しなので 1 枚分のずれは同じ
        const text3d::Vec2 got = uv_of(0, uv);
        const float u = c * uv.x * 2.0f + s * uv.y * 0.5f + 0.3f, v = -s * uv.x * 2.0f + c * uv.y * 0.5f + 2.7f;
        CHECK(std::remainder(got.x - u, 1.0f) == doctest::Approx(0.0f).epsilon(1e-4));
        CHECK(std::remainder(got.y - v, 1.0f) == doctest::Approx(0.0f).epsilon(1e-4));
        // 端で止める画像は、ずれも含めてそのまま
        const text3d::Vec2 clamp = uv_of(1, uv);
        CHECK(clamp.x == doctest::Approx(uv.x * 2.0f - 0.5f));
        CHECK(clamp.y == doctest::Approx(uv.y * 2.0f - 0.5f));
    }
}

TEST_CASE("glTF の画像: 基本色の画像が使う UV の組を読み、違う組の画像は知らせて外す") {
    TempDir tmp;
    Doc d;
    d.materials = R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":0,"texCoord":1}},"normalTexture":{"index":0,"texCoord":0,
"extensions":{"KHR_texture_transform":{"texCoord":1}}},"occlusionTexture":{"index":0}})";
    d.textures = R"({"source":0})";
    d.images = R"({"uri":"a.png"})";
    const ModelFile f = load(tmp, d);
    REQUIRE(f.parts.size() == 1);
    REQUIRE(f.parts[0].uvs.size() == 3);
    CHECK(max_u(f.parts[0], 0, 3) == doctest::Approx(1.0f));  // 2 組目
    CHECK((f.materials[0].texture(TextureKind::Normal).file.path == "a.png"));
    CHECK(f.materials[0].texture(TextureKind::Occlusion) == TextureSlot{});
    CHECK(has_note(f, "2 組目の UV"));
}

TEST_CASE("glTF の画像: UV の無いメッシュと質感を共有しても、ほかのメッシュの UV は残る") {
    const std::string with = R"({"attributes":{"POSITION":0,"TEXCOORD_0":2},"material":0})";
    const std::string without = R"({"attributes":{"POSITION":0},"material":0})";
    for (const bool first : {true, false}) {
        CAPTURE(first);
        TempDir tmp;
        Doc d;
        d.primitives = first ? with + "," + without : without + "," + with;
        const ModelFile f = load(tmp, d);
        REQUIRE(f.parts.size() == 1);
        REQUIRE(f.parts[0].uvs.size() == 6);
        CHECK(max_u(f.parts[0], first ? 0 : 3, 3) == doctest::Approx(1.0f));
        CHECK(max_u(f.parts[0], first ? 3 : 0, 3) == doctest::Approx(0.0f));
    }
    TempDir tmp;
    Doc d;
    d.primitives = without + "," + without;
    CHECK(load(tmp, d).parts[0].uvs.empty());
}

TEST_CASE("glTF の画像: 読めない形式は知らせる") {
    TempDir tmp;
    Doc d;
    d.materials = R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":0}},"normalTexture":{"index":1}})";
    d.textures = R"({"extensions":{"KHR_texture_basisu":{"source":0}}},{"source":1,"extensions":{"KHR_texture_basisu":{"source":0}}})";
    d.images = R"({"uri":"a.ktx2"},{"uri":"a.png"})";
    const ModelFile f = load(tmp, d);
    CHECK(f.materials[0].texture(TextureKind::BaseColor) == TextureSlot{});
    CHECK((f.materials[0].texture(TextureKind::Normal).file.path == "a.png"));  // 予備の PNG があれば使う
    CHECK(has_note(f, "KTX2"));
}

TEST_CASE("glTF の拡張: 発光の強さ・屈折率・スペキュラー・透過・分散・虹色") {
    TempDir tmp;
    Doc d;
    d.materials = R"({"name":"a","emissiveFactor":[1,0.5,0],"extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":4},
"KHR_materials_ior":{"ior":1.8},"KHR_materials_specular":{"specularFactor":0.5,"specularColorFactor":[1,0.5,0.6]},
"KHR_materials_transmission":{"transmissionFactor":0.7},"KHR_materials_dispersion":{"dispersion":2},
"KHR_materials_iridescence":{"iridescenceFactor":0.8,"iridescenceIor":1.44,"iridescenceThicknessMaximum":550}}},
{"name":"b","extensions":{"KHR_materials_transmission":{"transmissionFactor":1,"transmissionTexture":{"index":0}},
"KHR_materials_ior":{"ior":0},"KHR_materials_clearcoat":{"clearcoatFactor":1}}},{"name":"c"})";
    d.textures = R"({"source":0})";
    d.images = R"({"uri":"a.png"})";
    const ModelFile f = load(tmp, d);
    REQUIRE(f.materials.size() == 3);
    const Material a = model_file_material(f, 0, {});
    CHECK(a.emission.y == doctest::Approx(0.5f));
    CHECK(a.emission_strength == doctest::Approx(4.0f));
    CHECK(a.ior == doctest::Approx(1.8f));
    CHECK(a.specular == doctest::Approx(0.35f));
    CHECK(a.transmission == doctest::Approx(0.7f));
    CHECK(a.see_through > 0.9f);
    CHECK(a.thickness == 0.0f);  // KHR_materials_volume が無ければ薄い板
    CHECK(a.dispersion == doctest::Approx(0.8f * 0.025f * 2.0f));
    CHECK(a.iridescence == doctest::Approx(0.8f));
    CHECK(a.film_thickness == doctest::Approx(440.0f));  // 550 × 1.44 / 1.8
    // 透過の画像 (一部だけガラス) は透かさない。屈折率 0 は既定に
    const Material b = model_file_material(f, 1, {});
    CHECK(b.transmission == 0.0f);
    CHECK(b.see_through == 0.0f);
    CHECK(b.ior == 1.5f);
    CHECK(has_note(f, "透過の画像"));
    CHECK(has_note(f, "クリアコート"));
    // 何も書いていなければ今までと同じ
    const Material c = model_file_material(f, 2, {});
    const Material def;
    CHECK(c.emission_strength == 1.0f);
    CHECK(c.ior == def.ior);
    CHECK(c.specular == def.specular);
    CHECK(c.film_thickness == def.film_thickness);
}

TEST_CASE("glTF の拡張: 厚みはモデルの大きさで px に直し、厚みいっぱいに進んだ光の色が同じ") {
    TempDir tmp;
    Doc d;
    // 三角形は 1 単位、ノードで 2 倍。厚み 0.25 → 0.5 単位、距離 0.5 → 1 単位
    d.materials = R"({"pbrMetallicRoughness":{"baseColorFactor":[1,0.9,1,1]},"extensions":{"KHR_materials_transmission":{"transmissionFactor":1},
"KHR_materials_volume":{"thicknessFactor":0.25,"attenuationColor":[0.2,0.5,1],"attenuationDistance":0.5}}},
{"extensions":{"KHR_materials_transmission":{"transmissionFactor":1},"KHR_materials_volume":{"thicknessFactor":0.25}}})";
    std::string json = gltf(d);
    json.replace(json.find("{\"mesh\":0}"), 10, "{\"mesh\":0,\"scale\":[2,2,2]}");
    tmp.write("tri.bin", triangle_bin());
    const ModelFile f = load_model_file(tmp.write("m.gltf", json));
    REQUIRE(f.ok());
    ModelProps p;
    p.file.path = "m.gltf";
    p.size = 400.0f;  // 2 単位 = 400px → 0.5 単位 = 100px
    const Material m = model_file_material(f, 0, p);
    CHECK(m.thickness == doctest::Approx(100.0f));
    text3d::PbrMaterial pbr;
    pbr.base_color = m.base_color;
    pbr.ior = m.ior;
    pbr.thickness = m.thickness;
    const Vec3 through = text3d::volume_absorption(pbr, {0, 0, -1}, {0, 0, -1});
    CHECK(through.x == doctest::Approx(std::pow(0.2f, 0.5f)));
    CHECK(through.y == doctest::Approx(0.9f * std::pow(0.5f, 0.5f)));
    CHECK(through.z == doctest::Approx(1.0f));
    // 大きく読み込めば厚みも大きく、色は同じ
    p.size = 800.0f;
    const Material big = model_file_material(f, 0, p);
    CHECK(big.thickness == doctest::Approx(200.0f));
    pbr.base_color = big.base_color;
    pbr.thickness = big.thickness;
    CHECK(text3d::volume_absorption(pbr, {0, 0, -1}, {0, 0, -1}).x == doctest::Approx(std::pow(0.2f, 0.5f)));
    p.fit = false;
    p.units = 10.0f;
    CHECK(model_file_material(f, 0, p).thickness == doctest::Approx(5.0f));
}

TEST_CASE("glTF の拡張: 照らさない質感 (unlit) は基本色で光る黒い面") {
    TempDir tmp;
    Doc d;
    d.materials = R"({"pbrMetallicRoughness":{"baseColorFactor":[0.5,1,1,1],"baseColorTexture":{"index":0}},"alphaMode":"MASK",
"normalTexture":{"index":0},"extensions":{"KHR_materials_unlit":{}}})";
    d.textures = R"({"source":0})";
    d.images = R"({"uri":"a.png"})";
    const Material m = model_file_material(load(tmp, d), 0, props_of({"m.gltf", {}}));
    CHECK(m.emission.x == doctest::Approx(0.5f));
    CHECK((m.texture(TextureKind::Emission).file.path == "a.png"));
    CHECK((m.texture(TextureKind::BaseColor).file.path == "a.png"));  // 切り抜きのα
    CHECK(m.texture(TextureKind::Normal).file.empty());
    CHECK(m.base_color.x == 0.0f);
    CHECK(m.specular == 0.0f);
    CHECK((m.alpha_mode == AlphaMode::Mask));
}

TEST_CASE("glTF の両面: 三角形を足さずに裏からも描く範囲にし、くり抜き・合体では閉じた立体になる") {
    TempDir tmp;
    // 四面体 (外から見て反時計回り)。同じ形を片面の質感と両面の質感で
    const float v[] = {0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1};
    const std::uint16_t idx[] = {0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3};
    tmp.write("t.bin", std::string(reinterpret_cast<const char*>(v), sizeof(v)) + std::string(reinterpret_cast<const char*>(idx), sizeof(idx)));
    const std::string json = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],"nodes":[{"mesh":0},{"mesh":1,"translation":[3,0,0]}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]},{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":1}]}],
"materials":[{"name":"one"},{"name":"two","doubleSided":true}],"buffers":[{"byteLength":72,"uri":"t.bin"}],
"bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":24}],
"accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[0,0,0],"max":[1,1,1]},{"bufferView":1,"componentType":5123,"count":12,"type":"SCALAR"}]})";
    const ModelFile f = load_model_file(tmp.write("t.gltf", json));
    REQUIRE(f.ok());
    Object o;
    o.type = ObjectType::Model;
    const text3d::TextMesh m = build_model_mesh(f, o);
    CHECK(m.triangle_count == 8);
    const auto ranges = text3d::material_ranges(m, false);
    REQUIRE(ranges.size() == 2);
    CHECK_FALSE(ranges[0].double_sided);
    CHECK(ranges[1].double_sided);
    // 質感は両面でなくても、両面の範囲は裏面カリングなし (プリセットに替えても裏が消えない)
    const std::vector<text3d::PbrMaterial> mats(2);
    const auto segments = text3d::plan_range_segments(ranges, mats, text3d::kMeshMaterialSlots, 24, {});
    REQUIRE(segments.size() == 2);
    CHECK(segments[0].state.cull);
    CHECK_FALSE(segments[1].state.cull);
    // 半透明で混ぜるときは表 → 裏の 2 回。質感が両面なら、今までどおり 1 回
    CHECK_FALSE(segments[0].state.front_first);
    CHECK(segments[1].state.front_first);
    std::vector<text3d::PbrMaterial> both(2);
    both[1].double_sided = true;
    const auto same = text3d::plan_range_segments(ranges, both, text3d::kMeshMaterialSlots, 24, {});
    REQUIRE(same.size() == 2);
    CHECK_FALSE(same[1].state.cull);
    CHECK_FALSE(same[1].state.front_first);
    // 隣り合う両面の範囲: 不透明なら 1 回にまとめ、混ぜて描くなら範囲ごとに分ける
    auto pair = ranges;
    pair[0].double_sided = true;
    const auto plan = [&](const std::vector<text3d::PbrMaterial>& materials) {
        return text3d::plan_range_segments(pair, materials, text3d::kMeshMaterialSlots, 24, {});
    };
    CHECK(text3d::order_segments(plan(mats)).size() == 1);
    CHECK(text3d::order_segments(plan(mats), true).size() == 2);
    std::vector<text3d::PbrMaterial> clear(2);
    for (text3d::PbrMaterial& c : clear) {
        c.alpha_mode = text3d::AlphaMode::Blend;
        c.opacity = 0.5f;
    }
    CHECK(text3d::order_segments(plan(clear)).size() == 2);
    // くり抜き・合体: 閉じた形はどちらも立体になり、開いた両面の面 (四面体の 1 面を抜いたもの) はそこだけ使わない
    CHECK(is_closed_solid(m));
    for (const std::size_t open : {std::size_t{0}, std::size_t{1}}) {
        CAPTURE(open);
        text3d::TextMesh cut = m;
        cut.glyphs[open].indices.clear();
        cut.glyphs[open].caps.clear();
        cut.glyphs[open].walls.resize(3);
        CHECK(is_closed_solid(cut) == (open == 1));
    }
}

TEST_CASE("埋め込みの画像: GLB・.bin・データ URI から中身を取り出す") {
    TempDir tmp;
    const std::string pixels = "\x89PNG-pixels";  // 11 バイト
    Doc d;
    d.images = R"({"bufferView":3,"mimeType":"image/png"},{"uri":"data:image/png;base64,iVBORy1waXhlbHM="},{"uri":"other.png"},{"bufferView":4})";
    d.views = R"(,{"buffer":0,"byteOffset":84,"byteLength":11},{"buffer":0,"byteOffset":90,"byteLength":1000})";
    d.buffer_size = 95;
    const std::string bin = triangle_bin() + pixels;
    tmp.write("data file.bin", bin);
    d.buffer_uri.clear();
    const std::string in_glb = tmp.write("モデル.glb", glb(gltf(d), bin));
    d.buffer_uri = "data%20file.bin";
    const std::string in_bin = tmp.write("m.gltf", gltf(d));
    for (const std::string& path : {in_glb, in_bin}) {
        CAPTURE(path);
        for (const int i : {0, 1}) {
            CAPTURE(i);
            std::vector<std::uint8_t> out;
            std::string error;
            REQUIRE(read_gltf_image(path, i, out, error));
            CHECK((std::string(out.begin(), out.end()) == pixels));
        }
        for (const int i : {-1, 2, 3, 4}) {  // 番号が違う・別のファイル・範囲の外
            CAPTURE(i);
            std::vector<std::uint8_t> out;
            std::string error;
            CHECK_FALSE(read_gltf_image(path, i, out, error));
            CHECK_FALSE(error.empty());
        }
    }
    std::vector<std::uint8_t> out;
    std::string error;
    CHECK_FALSE(read_gltf_image(tmp.write("none.glb", "") + "x", 0, out, error));
    CHECK_FALSE(read_gltf_image(tmp.write("broken.glb", glb("{", "")), 0, out, error));
}

TEST_CASE("画像の場所: モデルと同じフォルダから見た名前") {
    const AssetPath file{"models\\a.glb", "C:\\work\\models\\a.glb"};
    CHECK((sibling_asset(file, "../tex/b.png") == AssetPath{"tex\\b.png", "C:\\work\\tex\\b.png"}));
    CHECK((sibling_asset(file, "D:/tex/b.png") == AssetPath{"D:\\tex\\b.png", "D:\\tex\\b.png"}));
    CHECK((sibling_asset({"a.glb", {}}, "b.png") == AssetPath{"b.png", {}}));
    CHECK(sibling_asset(file, "").empty());
    AssetPath inside = file;
    inside.image = 2;
    CHECK((asset_file_name(inside) == "a.glb (画像 3)"));
    CHECK((asset_shown_path(inside) == "models\\a.glb (画像 3)"));
}
