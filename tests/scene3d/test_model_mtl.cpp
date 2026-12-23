// OBJ の質感 (MTL) のテスト (M1-9): 画像・貼り方の指定・PBR 拡張・透明・画像の探し方・MTL の探し方と読み直し
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "scene3d/model.hpp"
#include "text3d/texture_map.hpp"
#include "temp_dir.hpp"

using namespace scene3d;
using scene3d::test::TempDir;

namespace {

ModelProps props_of(AssetPath file) {
    ModelProps p;
    p.file = std::move(file);
    return p;
}

// 質感 name の四角 1 枚の OBJ
std::string quad_obj(const std::string& mtllib = "mtllib m.mtl\n", const std::string& name = "A") {
    return mtllib + "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\nusemtl " + name + "\nf 1/1 2/2 3/3 4/4\n";
}

// MTL の中身 (質感 1 つ) を読んだ質感
ModelMaterial read(const std::string& lines, ModelFile* file = nullptr, const std::string& head = {}) {
    TempDir tmp;
    tmp.write("m.mtl", head + "newmtl A\n" + lines);
    ModelFile f = load_model_file(tmp.write("m.obj", quad_obj()));
    REQUIRE(f.ok());
    REQUIRE(f.materials.size() == 1);
    const ModelMaterial m = f.materials[0];
    if (file) *file = std::move(f);
    return m;
}

bool has_note(const ModelFile& f, std::string_view part) {
    return std::any_of(f.notes.begin(), f.notes.end(), [&](const std::string& n) { return n.find(part) != std::string::npos; });
}

bool is_white(Vec3 c) { return c.x == 1.0f && c.y == 1.0f && c.z == 1.0f; }

// スロットの貼り方で uv を画像の座標に直す (描くときと同じ式)
text3d::Vec2 image_uv(const TextureSlot& s, text3d::Vec2 uv) {
    return text3d::transform_uv(text3d::texture_uv_matrix({{s.scale_x, s.scale_y}, {s.offset_x, s.offset_y}, s.rotation}), uv);
}

}  // namespace

TEST_CASE("MTL: 画像が種類ごとのスロットに入り、画像があるときの値は画像どおり") {
    ModelFile f;
    const ModelMaterial m = read(
        "Kd 0.8 0.8 0.8\nKe 0 0 0\nPr 0.5\nPm 0\nd 1\n"
        "map_Kd wood_color.png\nmap_Ke glow.png\nmap_Pr wood_rough.png\nmap_Pm wood_metal.png\nnorm -bm 0.7 wood.png\nmap_AO wood_ao.png\n",
        &f);
    CHECK((m.texture(TextureKind::BaseColor).file.path == "wood_color.png"));
    CHECK((m.texture(TextureKind::Emission).file.path == "glow.png"));
    CHECK((m.texture(TextureKind::Roughness).file.path == "wood_rough.png"));
    CHECK((m.texture(TextureKind::Metallic).file.path == "wood_metal.png"));
    CHECK((m.texture(TextureKind::Normal).file.path == "wood.png"));
    CHECK((m.texture(TextureKind::Occlusion).file.path == "wood_ao.png"));
    CHECK(m.texture(TextureKind::MetallicRoughness).file.empty());
    CHECK(is_white(m.base_color));  // 灰色の Kd は書き出しの既定の値
    CHECK(is_white(m.emission));    // 0 のままだと画像が見えない
    CHECK(m.roughness == 1.0f);
    CHECK(m.metallic == 1.0f);
    CHECK(m.normal_scale == doctest::Approx(0.7f));
    CHECK((m.alpha_mode == AlphaMode::Opaque));
    CHECK(f.notes.empty());

    // 色の付いた Kd・明るさのある Ke は画像に掛ける。画像が無ければ値のまま
    const ModelMaterial tint = read("Kd 1 0.5 0.2\nKe 4 4 4\nmap_Kd a.png\nmap_Ke b.png\n");
    CHECK(tint.base_color.y == doctest::Approx(0.5f));
    CHECK(tint.emission.x == doctest::Approx(4.0f));
    const ModelMaterial plain = read("Kd 0.3 0.3 0.3\nPr 0.4\nPm 0.6\n");
    CHECK(plain.base_color.x == doctest::Approx(0.3f));
    CHECK(plain.roughness == doctest::Approx(0.4f));
    CHECK(plain.metallic == doctest::Approx(0.6f));
    CHECK(read("").base_color.x == doctest::Approx(0.8f));
}

TEST_CASE("MTL: 画像の指定 (-s -o -clamp -imfchan) と、空白・引用符のある名前") {
    const ModelMaterial m = read(
        "map_Kd -s 2 3 1 -o 0.25 0.5 0 -blendu on -mm 0 1 my wood 01.png\n"
        "map_Pr -clamp on -imfchan g \"1.png\"\n"
        "map_Ke -o 0.1 2.png\n");
    const TextureSlot& c = m.texture(TextureKind::BaseColor);
    CHECK((c.file.path == "my wood 01.png"));
    CHECK((c.wrap == TextureWrap::Repeat));
    // OBJ (左下が原点) の (u, v) で画像の (2u + 0.25, 3v + 0.5) を読む。スロットはどちらも左上が原点。繰り返しなので 1 枚分のずれは同じ
    for (const text3d::Vec2 uv : {text3d::Vec2{0.0f, 0.0f}, text3d::Vec2{0.3f, 0.8f}, text3d::Vec2{1.0f, 0.4f}}) {
        const text3d::Vec2 got = image_uv(c, {uv.x, 1.0f - uv.y});
        const float du = got.x - (2.0f * uv.x + 0.25f), dv = (1.0f - got.y) - (3.0f * uv.y + 0.5f);
        CHECK(std::abs(du - std::round(du)) < 1e-5f);
        CHECK(std::abs(dv - std::round(dv)) < 1e-5f);
    }
    const TextureSlot& r = m.texture(TextureKind::Roughness);
    CHECK((r.file.path == "1.png"));
    CHECK((r.wrap == TextureWrap::Clamp));
    CHECK(r.channel == 1);
    CHECK(r.scale_x == 1.0f);
    CHECK(r.offset_x == doctest::Approx(0.0f));
    CHECK(r.offset_y == doctest::Approx(0.0f));
    CHECK((m.texture(TextureKind::Emission).file.path == "2.png"));  // 数で始まる名前は -o の続きではない
}

TEST_CASE("MTL: まとめ画像・光沢・法線の向き・高さ") {
    // 両方に同じ画像 = 粗さ G・金属感 B
    const ModelMaterial same = read("map_Pr a.png\nmap_Pm a.png\n");
    CHECK((same.texture(TextureKind::MetallicRoughness).file.path == "a.png"));
    CHECK(same.texture(TextureKind::Roughness).file.empty());
    CHECK(same.texture(TextureKind::Occlusion).file.empty());
    // 名前が ORM なら AO も
    const ModelMaterial orm = read("map_Pr wood_orm.png\nmap_Pm wood_orm.png\n");
    CHECK((orm.texture(TextureKind::Occlusion).file.path == "wood_orm.png"));
    const ModelMaterial one = read("map_Pr wood_arm.png\nPm 0.2\n");
    CHECK(one.texture(TextureKind::Roughness).channel == 1);
    CHECK(one.metallic == doctest::Approx(0.2f));
    const ModelMaterial rma = read("map_RMA a.png\n");
    CHECK(rma.texture(TextureKind::Roughness).channel == 0);
    CHECK(rma.texture(TextureKind::Metallic).channel == 1);
    CHECK(rma.texture(TextureKind::Occlusion).channel == 2);

    // map_Ns: 決まりでは明るいほどつるつる。Blender の書き出しは粗さそのまま。名前で分かればそちら
    CHECK(read("map_Ns a.png\n").texture(TextureKind::Roughness).invert);
    CHECK(!read("map_Ns a_roughness.png\n").texture(TextureKind::Roughness).invert);
    CHECK(!read("map_Ns a.png\n", nullptr, "# Blender 4.2.0 MTL File: 'a.blend'\n").texture(TextureKind::Roughness).invert);
    CHECK(read("map_Pr a_gloss.png\n").texture(TextureKind::Roughness).invert);

    // map_Bump: 法線マップなら法線、高さなら「高さ」(M1-11)
    ModelFile f;
    CHECK((read("map_Bump -bm 0.5 a_normal.png\n", &f).texture(TextureKind::Normal).file.path == "a_normal.png"));
    CHECK(f.notes.empty());
    CHECK(read("bump a_NormalDX.png\n").texture(TextureKind::Normal).invert);
    CHECK(!read("map_bump a_n.tga\n").texture(TextureKind::Normal).file.empty());
    CHECK(!read("map_Bump wood.png\n", nullptr, "# Blender 4.2.0 MTL File: 'a.blend'\n").texture(TextureKind::Normal).file.empty());
    CHECK(read("map_Bump -bm 0.02 wood_bump.jpg\nmap_Ks spec.png\n", &f).texture(TextureKind::Normal).file.empty());
    CHECK(f.notes.size() == 1);
    CHECK(has_note(f, "map_Ks"));
    const ModelMaterial bump = read("map_Bump -s 2 2 1 wood_bump.jpg\nnorm wood_n.png\n");
    CHECK((bump.texture(TextureKind::Height).file.path == "wood_bump.jpg"));
    CHECK(bump.texture(TextureKind::Height).scale_x == 2.0f);
    CHECK((bump.texture(TextureKind::Normal).file.path == "wood_n.png"));  // 法線と両方使う
    CHECK(bump.height_scale == doctest::Approx(0.02f));
    CHECK(read("bump -bm 0.02 a_bump.jpg\n").height_scale == doctest::Approx(0.005f));  // -bm は 4 分の 1〜4 倍に収める
    CHECK(read("bump -bm 100 a_bump.jpg\n").height_scale == doctest::Approx(0.08f));
    CHECK(read("bump -bm 0 a_bump.jpg\n").height_scale == 0.0f);
    CHECK(read("bump -bm -1 a_bump.jpg\n").texture(TextureKind::Height).invert);
    // disp があればそちら。法線マップの map_Bump は法線のまま
    const ModelMaterial disp = read("map_Bump a_normal.png\ndisp a_disp.png\n", &f);
    CHECK((disp.texture(TextureKind::Height).file.path == "a_disp.png"));
    CHECK(disp.height_scale == doctest::Approx(0.05f));
    CHECK((disp.texture(TextureKind::Normal).file.path == "a_normal.png"));
    CHECK(f.notes.empty());
}

TEST_CASE("MTL: 不透明度 (d・Tr・map_d)") {
    const ModelMaterial glass = read("d 0.3\n");
    CHECK((glass.alpha_mode == AlphaMode::Blend));
    CHECK(glass.opacity == doctest::Approx(0.3f));
    CHECK(read("Tr 0.7\n").opacity == doctest::Approx(0.3f));
    CHECK(read("d -halo 0.6\n").opacity == doctest::Approx(0.6f));
    CHECK((read("d 1.0\nTr 1.0\n").alpha_mode == AlphaMode::Opaque));  // Tr の向きが逆の道具
    // 0 は見えなくなるので不透明に
    ModelFile f;
    CHECK((read("d 0\n", &f).alpha_mode == AlphaMode::Opaque));
    CHECK(has_note(f, "不透明度 0"));

    const ModelMaterial cut = read("map_Kd leaf.png\nmap_d leaf_alpha.png\n");
    CHECK((cut.alpha_mode == AlphaMode::Mask));
    CHECK((cut.texture(TextureKind::Opacity).file.path == "leaf_alpha.png"));
    // 基本色と同じ画像なら、基本色の画像のαが効く
    const ModelMaterial same = read("map_Kd leaf.png\nmap_d leaf.png\n");
    CHECK((same.alpha_mode == AlphaMode::Mask));
    CHECK(same.texture(TextureKind::Opacity).file.empty());
}

TEST_CASE("MTL: 屈折率 (Ni)・ガラス (Tf・illum)・明るい発光") {
    CHECK(read("Ni 1.45\n").ior == doctest::Approx(1.45f));
    CHECK(read("Ni 1.0\n").ior == doctest::Approx(1.5f));  // 書き出しの既定。そのままだと映り込みが消える
    const ModelMaterial blender = read("Pr 0.1\nPm 0\nd 1\nillum 2\nTf 0.8 0.8 0.8\n");
    CHECK(blender.transmission == doctest::Approx(0.8f));
    CHECK((blender.alpha_mode == AlphaMode::Opaque));
    CHECK(read("Ns 10\nTf 1 1 1\nillum 2\n").transmission == 0.0f);  // 3ds Max は不透明でも Tf 1 1 1
    ModelFile f;
    const ModelMaterial glass = read("d 0\nillum 7\n", &f);
    CHECK(glass.transmission == 1.0f);
    CHECK((glass.alpha_mode == AlphaMode::Opaque));
    CHECK(f.notes.empty());
    CHECK(read("d 0.4\nillum 9\n").transmission == 0.0f);  // 半透明

    // 1 を超える発光は、色と「発光の強さ」に分ける
    (void)read("Ke 8 4 0\n", &f);
    const Material m = model_file_material(f, 0, {});
    CHECK(m.emission.x == doctest::Approx(1.0f));
    CHECK(m.emission.y == doctest::Approx(0.5f));
    CHECK(m.emission_strength == doctest::Approx(8.0f));
}

TEST_CASE("MTL: 画像の場所 (.mtl のフォルダから・ほかの PC の絶対パス・textures フォルダ)") {
    TempDir tmp;
    tmp.write("model/mat/m.mtl",
              "newmtl A\nmap_Kd here.png\nmap_Pr C:\\Users\\someone\\maps\\far.png\nmap_Pm ..\\up.png\nmap_Ke Z:\\old\\lost.png\nnorm lib.png\n");
    for (const char* name : {"model/mat/here.png", "model/far.png", "model/up.png", "textures/lib.png"}) tmp.write(name, "x");
    const std::string inside = tmp.write("model/deep/in.png", "x"), outside = tmp.write("else/木目.png", "x");
    const std::string obj = tmp.write("model/m.obj", quad_obj("mtllib mat/m.mtl\n"));
    const ModelFile f = load_model_file(obj);
    REQUIRE(f.materials.size() == 1);
    const ModelMaterial& m = f.materials[0];
    CHECK((m.texture(TextureKind::BaseColor).file.path == "mat/here.png"));
    CHECK((m.texture(TextureKind::Roughness).file.path == "far.png"));
    CHECK((m.texture(TextureKind::Metallic).file.path == "mat/..\\up.png"));
    CHECK((m.texture(TextureKind::Emission).file.path == "mat/lost.png"));  // 見つからなければ .mtl の横 (置けば出る)
    CHECK((m.texture(TextureKind::Normal).file.path == "../textures/lib.png"));

    // シーンの質感ではモデルのフォルダからの場所になる
    const Material s = model_file_material(f, 0, props_of(make_asset_path("C:\\work\\model\\m.obj", "C:\\work\\a.aup2")));
    CHECK((s.texture(TextureKind::BaseColor).file.path == "model\\mat\\here.png"));
    CHECK((s.texture(TextureKind::Metallic).file.path == "model\\up.png"));
    CHECK((s.texture(TextureKind::Normal).file.absolute == "C:\\work\\textures\\lib.png"));

    // ある絶対パスは、モデルのフォルダの中なら相対、外ならそのまま
    tmp.write("model/mat/m.mtl", "newmtl A\nmap_Kd " + inside + "\nmap_Pr " + outside + "\n");
    const ModelFile g = load_model_file(obj);
    CHECK((g.materials[0].texture(TextureKind::BaseColor).file.path == "deep\\in.png"));
    CHECK((g.materials[0].texture(TextureKind::Roughness).file.path == outside));
}

TEST_CASE("MTL: 場所が違う・書いていないときは同じ名前のファイルを使う") {
    TempDir tmp;
    tmp.write("m.mtl", "\xEF\xBB\xBFnewmtl A\r\nKd 1 0 0\r\n\r\nnewmtl B\r\nKd 0 1 0\r\n");
    for (const char* lib : {"mtllib C:\\old\\m.mtl\n", "mtllib other.mtl\n", "mtllib \"m.mtl\"\n", "mtllib none.mtl m.mtl\n", "\xEF\xBB\xBFmtllib m.mtl\n", ""}) {
        CAPTURE(lib);
        const ModelFile f = load_model_file(tmp.write("m.obj", quad_obj(lib, "B")));
        REQUIRE(f.ok());
        const auto it = std::find_if(f.materials.begin(), f.materials.end(), [](const ModelMaterial& m) { return m.name == "B"; });
        REQUIRE((it != f.materials.end()));
        CHECK(it->base_color.y == 1.0f);
        CHECK(it->base_color.x == 0.0f);
        CHECK(f.notes.empty());
    }
    const ModelFile f = load_model_file(tmp.write("alone.obj", quad_obj("mtllib gone.mtl\n")));
    CHECK(has_note(f, "gone.mtl"));
}

TEST_CASE("MTL: 書き直した MTL は、形を読み直さなくても「質感を読み直し」で入る") {
    TempDir tmp;
    tmp.write("m.mtl", "newmtl A\nKd 1 0 0\n\nnewmtl B\nKd 0 1 0\n");
    const std::string path = tmp.write("m.obj", quad_obj());
    const ModelFile f = load_model_file(path);
    Scene s;
    const std::string id = add_model(s, make_asset_path(path, {}), f);
    Object& o = s.objects.back();
    REQUIRE(o.model.materials.size() == 2);
    // 順を替え、1 つ足して 1 つ消す
    tmp.write("m.mtl", "newmtl New\nKd 0 0 1\n\nnewmtl A\nKd 0.5 0.1 0.1\nmap_Bump x_normal.png\n");
    reload_model_materials(s, o, f);
    REQUIRE(o.model.materials.size() == 2);
    REQUIRE(s.materials.size() == 2);
    CHECK((s.materials[0].name == "A"));
    CHECK(s.materials[0].base_color.x == doctest::Approx(0.5f));
    CHECK(!s.materials[0].texture(TextureKind::Normal).file.empty());
    CHECK((s.materials[1].name == "B"));
    CHECK(s.materials[1].base_color.y == 1.0f);  // 消えたものは前の値のまま
    CHECK(id == o.id);
}
