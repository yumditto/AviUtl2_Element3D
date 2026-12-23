#include <doctest.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <set>

#include "../test_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/boolean.hpp"
#include "scene3d/model.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/shape_worker.hpp"
#include "text3d/material_draw.hpp"

using namespace scene3d;
using text3d::TriangleList;

namespace {

namespace fs = std::filesystem;

// テストごとの作業フォルダ (終わったら消す)
struct TempDir {
    fs::path dir;
    TempDir() {
        std::random_device rd;
        dir = fs::temp_directory_path() / ("scene3d_model_" + std::to_string(rd()) + std::to_string(rd()));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    std::string write(const std::string& name, std::string_view data) const {
        const fs::path p = dir / name;
        std::ofstream out(p, std::ios::binary);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        return p.string();
    }
};

// y 上・手前 +z の立方体 (-1〜1)。表から見て反時計回り (glTF・OBJ の決まり)
constexpr float kCubeV[8][3] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
                                {-1, -1, 1},  {1, -1, 1},  {1, 1, 1},  {-1, 1, 1}};
constexpr int kCubeF[12][3] = {{0, 2, 1}, {0, 3, 2}, {4, 5, 6}, {4, 6, 7}, {0, 4, 7}, {0, 7, 3},
                               {1, 2, 6}, {1, 6, 5}, {0, 1, 5}, {0, 5, 4}, {3, 7, 6}, {3, 6, 2}};

std::string cube_obj(bool with_mtl) {
    std::string s = "# cube\n";
    if (with_mtl) s += "mtllib cube.mtl\n";
    for (const auto& v : kCubeV) s += "v " + std::to_string(v[0]) + " " + std::to_string(v[1]) + " " + std::to_string(v[2]) + "\n";
    for (int f = 0; f < 12; ++f) {
        if (with_mtl && f == 0) s += "usemtl Red\n";
        if (with_mtl && f == 6) s += "usemtl Shiny Metal\n";
        s += "f " + std::to_string(kCubeF[f][0] + 1) + " " + std::to_string(kCubeF[f][1] + 1) + " " +
             std::to_string(kCubeF[f][2] + 1) + "\n";
    }
    return s;
}

constexpr char kCubeMtl[] =
    "newmtl Red\nKd 0.8 0.1 0.1\nNs 250\n\n"
    "newmtl Shiny Metal\nKd 0.9 0.9 0.9\nPm 1\nPr 0.2\nKe 0.5 0 0\nmap_Kd -bm 1 textures/metal.png\n";

TriangleList all_triangles(const text3d::TextMesh& m) {
    TriangleList t;
    for (const auto& g : m.glyphs) text3d::append_triangles(g, t);  // 頂点を共有する形も広げる (S4-8)
    return t;
}

// 閉じた立体で、外向き (規約上、符号付き体積は負)
void check_solid(const TriangleList& t) {
    REQUIRE_FALSE(t.empty());
    text3d::test::check_triangle_winding(t);
    CHECK(text3d::test::signed_volume(t) < 0.0);
}

std::string base64(const std::string& in) {
    static const char* k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    std::size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const auto n = (static_cast<unsigned char>(in[i]) << 16) | (static_cast<unsigned char>(in[i + 1]) << 8) |
                       static_cast<unsigned char>(in[i + 2]);
        out += k[(n >> 18) & 63];
        out += k[(n >> 12) & 63];
        out += k[(n >> 6) & 63];
        out += k[n & 63];
    }
    if (i + 1 == in.size()) {
        const auto n = static_cast<unsigned char>(in[i]) << 16;
        out += k[(n >> 18) & 63];
        out += k[(n >> 12) & 63];
        out += "==";
    } else if (i + 2 == in.size()) {
        const auto n = (static_cast<unsigned char>(in[i]) << 16) | (static_cast<unsigned char>(in[i + 1]) << 8);
        out += k[(n >> 18) & 63];
        out += k[(n >> 12) & 63];
        out += k[(n >> 6) & 63];
        out += '=';
    }
    return out;
}

// 立方体の頂点 (float × 24) と添字 (uint16 × 36) のバイト列
std::string cube_bin() {
    std::string bin;
    for (const auto& v : kCubeV) bin.append(reinterpret_cast<const char*>(v), sizeof(float) * 3);
    for (const auto& f : kCubeF) {
        for (const int i : f) {
            const auto u = static_cast<std::uint16_t>(i);
            bin.append(reinterpret_cast<const char*>(&u), 2);
        }
    }
    return bin;  // 96 + 72 = 168 バイト
}

std::string cube_gltf_json(const std::string& buffer_uri, const std::string& node_extra) {
    return R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
"nodes":[{"mesh":0)" + node_extra + R"(}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]}],
"materials":[{"name":"Paint","pbrMetallicRoughness":{"baseColorFactor":[0.2,0.4,0.6,1],"metallicFactor":0.3,"roughnessFactor":0.7},
 "emissiveFactor":[1,0.5,0],"extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":2}}}],
"extensionsUsed":["KHR_materials_emissive_strength"],
"buffers":[{"byteLength":168)" + (buffer_uri.empty() ? std::string() : R"(,"uri":")" + buffer_uri + "\"") + R"(}],
"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":96},{"buffer":0,"byteOffset":96,"byteLength":72}],
"accessors":[{"bufferView":0,"componentType":5126,"count":8,"type":"VEC3","min":[-1,-1,-1],"max":[1,1,1]},
 {"bufferView":1,"componentType":5123,"count":36,"type":"SCALAR"}]})";
}

std::string make_glb(std::string json, std::string bin) {
    while (json.size() % 4) json += ' ';
    while (bin.size() % 4) bin += '\0';
    std::string out;
    const auto u32 = [&](std::uint32_t v) { out.append(reinterpret_cast<const char*>(&v), 4); };
    u32(0x46546C67u);  // "glTF"
    u32(2);
    u32(static_cast<std::uint32_t>(12 + 8 + json.size() + 8 + bin.size()));
    u32(static_cast<std::uint32_t>(json.size()));
    u32(0x4E4F534Au);  // "JSON"
    out += json;
    u32(static_cast<std::uint32_t>(bin.size()));
    u32(0x004E4942u);  // "BIN"
    out += bin;
    return out;
}

class NoGlyphs : public GlyphSourceFactory {
public:
    std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
};

// 前面 (z = -depth/2 で手前を向く面) の、質感ごとの面積
std::map<int, double> front_area(const text3d::TextMesh& m, float z) {
    std::map<int, double> out;
    for (const auto& g : m.glyphs) {
        for (std::size_t i = 0; i + 2 < g.caps.size(); i += 3) {
            const text3d::MeshVertex* t = &g.caps[i];
            if (std::abs(t[0].pos.z - z) > 1e-3f || t[0].normal.z > -0.5f) continue;
            out[model_material_index(t[0].face)] += static_cast<double>(text3d::length(text3d::triangle_winding_normal(t))) * 0.5;
        }
    }
    return out;
}

}  // namespace

TEST_CASE("モデル: 拡張子で種類を決める") {
    CHECK(model_format_of("a/b/Model.GLB") == ModelFormat::Gltf);
    CHECK(model_format_of("C:\\x\\y.gltf") == ModelFormat::Gltf);
    CHECK(model_format_of("x.obj") == ModelFormat::Obj);
    CHECK(model_format_of("logo.Svg") == ModelFormat::Svg);
    CHECK(model_format_of("a.fbx") == ModelFormat::Unknown);
    CHECK(model_format_of("dir.v2/noext") == ModelFormat::Unknown);
}

TEST_CASE("モデル: 質感の番号と面の番号は 36 個まで行き来できる") {
    for (int i = 0; i < kMaxModelMaterials; ++i) CHECK(model_material_index(model_material_face(i)) == i);
    CHECK(model_material_index(model_material_face(100)) == kMaxModelMaterials - 1);
}

TEST_CASE("OBJ: 立方体 (質感 2 つ・法線なし) を読み、シーンの向き・規約にそろえる") {
    TempDir tmp;
    tmp.write("cube.mtl", kCubeMtl);
    const std::string path = tmp.write("cube.obj", cube_obj(true));
    const ModelFile f = load_model_file(path);
    REQUIRE(f.ok());
    CHECK(f.format == ModelFormat::Obj);
    CHECK(f.triangle_count == 12);
    REQUIRE(f.materials.size() == 2);
    CHECK(f.materials[0].name == "Red");
    CHECK(f.materials[0].base_color.x == doctest::Approx(0.8f));
    CHECK(f.materials[0].roughness == doctest::Approx(1.0f - std::sqrt(0.25f)));  // Ns 250
    CHECK(f.materials[1].name == "Shiny Metal");  // 名前の空白
    CHECK(f.materials[1].metallic == doctest::Approx(1.0f));
    CHECK(f.materials[1].roughness == doctest::Approx(0.2f));
    CHECK(f.materials[1].emission.x == doctest::Approx(0.5f));
    CHECK(f.materials[1].texture(TextureKind::BaseColor).file.path == "textures/metal.png");
    CHECK(f.parts.size() == 2);
    CHECK(f.bounds.min.x == doctest::Approx(-1.0f));
    CHECK(f.bounds.max.z == doctest::Approx(1.0f));

    Object o;
    o.type = ObjectType::Model;
    o.model.fit = false;
    o.model.units = 100.0f;
    const text3d::TextMesh m = build_model_mesh(f, o);
    const TriangleList t = all_triangles(m);
    CHECK(t.size() == 36);
    check_solid(t);
    CHECK(text3d::test::is_closed_manifold(t));
    CHECK(m.bounds.min.x == doctest::Approx(-100.0f));
    CHECK(m.bounds.max.y == doctest::Approx(100.0f));
    // 法線は外向き (面ごと。30 度以上違う面とはつながない)
    for (const auto& v : t) {
        CHECK(text3d::length(v.normal) == doctest::Approx(1.0f));
        CHECK(text3d::dot(v.normal, v.pos) > 0.0f);
        CHECK(std::abs(v.normal.x) + std::abs(v.normal.y) + std::abs(v.normal.z) == doctest::Approx(1.0f));
    }
    // 元の +y (上) の面はシーンでは -y (画面の上) にある
    int top = 0;
    for (std::size_t i = 0; i < t.size(); i += 3) {
        if (t[i].normal.y < -0.9f) {
            ++top;
            CHECK(t[i].pos.y == doctest::Approx(-100.0f));
        }
    }
    CHECK(top == 2);
    // 質感の番号は頂点の面に入る
    std::map<int, int> per;
    for (const auto& v : t) ++per[model_material_index(v.face)];
    CHECK(per[0] == 18);
    CHECK(per[1] == 18);
}

TEST_CASE("OBJ: 多角形・負の添字・法線・UV、質感のファイルが無いときは知らせる") {
    const std::string obj =
        "mtllib missing.mtl\r\n"
        "v 0 0 0\r\nv 1 0 0\r\nv 1 1 0\r\nv 0 1 0\r\n"
        "vt 0 0\r\nvt 1 0\r\nvt 1 1\r\nvt 0 1\r\n"
        "vn 0 0 1\r\n"
        "usemtl Plate\r\n"
        "f -4/-4/-1 -3/-3/-1 -2/-2/-1 -1/-1/-1\r\n"
        "l 1 2\r\n";
    const ModelFile f = parse_obj(obj, "/nowhere/plate.obj");
    REQUIRE(f.ok());
    CHECK(f.triangle_count == 2);
    REQUIRE(f.parts.size() == 1);
    const ModelPart& p = f.parts[0];
    CHECK(p.positions.size() == 4);
    REQUIRE(p.uvs.size() == 4);
    CHECK(p.uvs[0].y == doctest::Approx(1.0f));  // 左上が原点に
    CHECK(p.normals[0].z == doctest::Approx(-1.0f));  // 手前 (+z) → シーンの手前 (-z)
    CHECK(f.notes.size() == 2);  // 質感のファイル・線
    Object o;
    o.type = ObjectType::Model;
    const TriangleList t = all_triangles(build_model_mesh(f, o));
    REQUIRE(t.size() == 6);
    text3d::test::check_triangle_winding(t);
}

TEST_CASE("OBJ: 大きなファイルは塊に分けて読む (負の添字・質感の切り替えが塊をまたいでも同じ結果)") {
    // 4MB を超える格子 (塊が複数になる)。同じ形を「正の添字」と「負の添字」で書き、同じ結果になることを確かめる
    constexpr int kN = 400;  // (kN+1)^2 頂点・kN^2 四角形 (約 13MB = 塊 3 つ)
    const auto make = [&](bool relative) {
        std::string s;
        s.reserve(16u << 20);
        s += "# grid\n";
        long written = 0;
        for (int j = 0; j <= kN; ++j) {
            for (int i = 0; i <= kN; ++i) {
                s += "v " + std::to_string(i) + ".125 " + std::to_string(j) + ".5 " + std::to_string((i * 7 + j * 3) % 11) + "\n";
                s += "vn 0 0 1\n";
                ++written;
                // 1 行ごとに四角形を書く (負の添字は、直前に書いた頂点からの距離)
                if (i > 0 && j > 0) {
                    if (i == 1) s += (j % 2) ? "usemtl A\n" : "usemtl B\n";
                    const long a = (j - 1) * (kN + 1) + (i - 1) + 1, b = a + 1, c = a + kN + 1, d = c + 1;
                    const auto ref = [&](long k) { return relative ? std::to_string(k - written - 1) : std::to_string(k); };
                    s += "f " + ref(a) + "//" + ref(a) + " " + ref(b) + "//" + ref(b) + " " + ref(d) + "//" + ref(d) + " " +
                         ref(c) + "//" + ref(c) + "\n";
                }
            }
        }
        return s;
    };
    const std::string abs_text = make(false);
    const std::string rel_text = make(true);
    REQUIRE(abs_text.size() > (8u << 20));
    const ModelFile a = parse_obj(abs_text, "grid.obj");
    const ModelFile r = parse_obj(rel_text, "grid.obj");
    REQUIRE(a.ok());
    REQUIRE(r.ok());
    CHECK(a.notes.empty());
    CHECK(a.triangle_count == static_cast<std::size_t>(kN * kN * 2));
    REQUIRE(a.materials.size() == 2);
    CHECK(a.materials[0].name == "A");
    CHECK(a.materials[1].name == "B");
    REQUIRE(a.parts.size() == 2);
    REQUIRE(r.parts.size() == 2);
    for (std::size_t p = 0; p < 2; ++p) {
        CHECK(a.parts[p].material == r.parts[p].material);
        CHECK(a.parts[p].indices == r.parts[p].indices);
        REQUIRE(a.parts[p].positions.size() == r.parts[p].positions.size());
        bool same = true;
        for (std::size_t i = 0; i < a.parts[p].positions.size(); ++i) {
            same = same && a.parts[p].positions[i].x == r.parts[p].positions[i].x &&
                   a.parts[p].positions[i].y == r.parts[p].positions[i].y && a.parts[p].positions[i].z == r.parts[p].positions[i].z;
        }
        CHECK(same);
    }
    // 頂点は質感ごとに 1 回だけ (行の境目の頂点は A と B の両方にある)
    CHECK(a.parts[0].positions.size() + a.parts[1].positions.size() == static_cast<std::size_t>((kN + 1) * (kN + 1) + (kN - 1) * (kN + 1)));
    CHECK(a.bounds.max.x == doctest::Approx(kN + 0.125f));
    CHECK(a.bounds.min.y == doctest::Approx(-(kN + 0.5f)));
}

TEST_CASE("OBJ: 同じ頂点を違う法線で使う・\\r だけの改行") {
    // 立方体の角のように、同じ v を面ごとに違う vn で使う → 別の頂点にする
    const std::string text =
        "v 0 0 0\rv 1 0 0\rv 0 1 0\rv 0 0 1\r"
        "vn 0 0 -1\rvn 0 -1 0\r"
        "f 1//1 2//1 3//1\r"
        "f 1//2 2//2 4//2\r"
        "f 1//1 3//1 2//1\r";
    const ModelFile f = parse_obj(text, "corner.obj");
    REQUIRE(f.ok());
    REQUIRE(f.parts.size() == 1);
    CHECK(f.triangle_count == 3);
    // 1//1・2//1・3//1・1//2・2//2・4//2 の 6 個 (3 枚目は 1 枚目と同じ角)
    CHECK(f.parts[0].positions.size() == 6);
    CHECK(f.parts[0].indices[6] == f.parts[0].indices[0]);
}

TEST_CASE("glTF: .gltf + .bin とデータ URI と GLB の 3 通りで同じ形・質感を読む") {
    TempDir tmp;
    const std::string bin = cube_bin();
    tmp.write("cube.bin", bin);
    const std::string a = tmp.write("cube.gltf", cube_gltf_json("cube.bin", ""));
    const std::string b = tmp.write("embedded.gltf",
                                    cube_gltf_json("data:application/octet-stream;base64," + base64(bin), ""));
    const std::string c = tmp.write("cube.glb", make_glb(cube_gltf_json("", ""), bin));
    for (const std::string& path : {a, b, c}) {
        CAPTURE(path);
        const ModelFile f = load_model_file(path);
        REQUIRE(f.ok());
        CHECK(f.triangle_count == 12);
        REQUIRE(f.materials.size() == 1);
        CHECK(f.materials[0].name == "Paint");
        CHECK(f.materials[0].base_color.y == doctest::Approx(0.4f));
        CHECK(f.materials[0].metallic == doctest::Approx(0.3f));
        CHECK(f.materials[0].roughness == doctest::Approx(0.7f));
        CHECK(f.materials[0].emission.x == doctest::Approx(1.0f));
        CHECK(f.materials[0].emission_strength == doctest::Approx(2.0f));  // emissiveStrength
        Object o;
        o.type = ObjectType::Model;
        const text3d::TextMesh m = build_model_mesh(f, o);
        const TriangleList t = all_triangles(m);
        check_solid(t);
        for (const auto& v : t) CHECK(text3d::dot(v.normal, v.pos) > 0.0f);  // 法線が無いので面ごと
        // 大きさを合わせる: 一番長い辺 = 400、中心が原点
        CHECK(m.bounds.min.x == doctest::Approx(-200.0f));
        CHECK(m.bounds.max.z == doctest::Approx(200.0f));
    }
}

TEST_CASE("glTF: ノードの変形を焼き込む (鏡写しでも外向きのまま)") {
    TempDir tmp;
    tmp.write("cube.bin", cube_bin());
    const std::string moved = tmp.write("moved.gltf", cube_gltf_json("cube.bin", R"(,"translation":[10,5,0],"scale":[2,1,1])"));
    const ModelFile f = load_model_file(moved);
    REQUIRE(f.ok());
    CHECK(f.bounds.min.x == doctest::Approx(8.0f));
    CHECK(f.bounds.max.x == doctest::Approx(12.0f));
    CHECK(f.bounds.min.y == doctest::Approx(-6.0f));  // y は反転 (5 ± 1 → -6〜-4)
    CHECK(f.bounds.max.y == doctest::Approx(-4.0f));
    const std::string mirror = tmp.write("mirror.gltf", cube_gltf_json("cube.bin", R"(,"scale":[-1,1,1])"));
    const ModelFile g = load_model_file(mirror);
    REQUIRE(g.ok());
    Object o;
    o.type = ObjectType::Model;
    check_solid(all_triangles(build_model_mesh(g, o)));
}

TEST_CASE("glTF: 読めないファイルは理由を返す") {
    TempDir tmp;
    CHECK_FALSE(load_model_file(tmp.write("broken.gltf", "{\"asset\":")).ok());
    CHECK(load_model_file(tmp.write("nobin.gltf", cube_gltf_json("missing.bin", ""))).error.find(".bin") != std::string::npos);
    CHECK_FALSE(load_model_file((tmp.dir / "none.glb").string()).ok());
    CHECK_FALSE(load_model_file(tmp.write("a.fbx", "x")).ok());
}

TEST_CASE("SVG: 色ごとの質感・重なりは後の図形が上・線は幅のある形") {
    const std::string svg = R"(<svg xmlns="http://www.w3.org/2000/svg" width="100" height="100" viewBox="0 0 100 100">
<rect x="0" y="0" width="60" height="60" fill="#ff0000"/>
<rect x="40" y="40" width="60" height="60" fill="#0000ff"/>
<line x1="0" y1="90" x2="30" y2="90" stroke="#00ff00" stroke-width="4"/>
<rect x="70" y="0" width="10" height="10" fill="#FF0000"/>
</svg>)";
    const ModelFile f = parse_svg(svg);
    REQUIRE(f.ok());
    REQUIRE(f.materials.size() == 3);  // 同じ色は 1 つ
    CHECK(f.materials[0].name == "#FF0000");
    CHECK(f.materials[1].name == "#0000FF");
    CHECK(f.materials[0].base_color.x == doctest::Approx(1.0f));
    CHECK(f.materials[0].metallic == doctest::Approx(0.0f));
    CHECK(f.svg.size() == 4);
    CHECK(f.bounds.min.x == doctest::Approx(-2.0f));  // 線は太さの半分を足した範囲 (端の形は見ない)
    CHECK(f.bounds.max.x == doctest::Approx(100.0f));
    CHECK(f.bounds.min.y == doctest::Approx(0.0f));

    Object o;
    o.type = ObjectType::Model;
    o.model.fit = false;
    o.model.units = 1.0f;
    o.model.depth = 10.0f;
    const text3d::TextMesh m = build_model_mesh(f, o);
    REQUIRE_FALSE(m.empty());
    const std::map<int, double> area = front_area(m, -5.0f);
    CHECK(area.at(0) == doctest::Approx(3600.0 - 400.0 + 100.0).epsilon(1e-3));  // 赤は青と重なる所を除く
    CHECK(area.at(1) == doctest::Approx(3600.0).epsilon(1e-3));
    CHECK(area.at(2) == doctest::Approx(30.0 * 4.0).epsilon(1e-3));  // 線: 長さ × 幅 (端は平ら)
    check_solid(all_triangles(m));
    CHECK(m.bounds.min.z == doctest::Approx(-5.0f));
    CHECK(m.bounds.max.z == doctest::Approx(5.0f));

    // ベベル付き・粗い形も作れる
    o.bevel.width = 3.0f;
    o.bevel.depth = 3.0f;
    o.bevel.sides = text3d::BevelSides::Front;
    CHECK_FALSE(build_model_mesh(f, o, true).empty());
    CHECK(build_model_mesh(f, o).triangle_count > m.triangle_count);
}

TEST_CASE("SVG: 文字・グラデーションは知らせる、図形が無ければ読めない") {
    const ModelFile f = parse_svg(R"svg(<svg xmlns="http://www.w3.org/2000/svg">
<defs><linearGradient id="g"><stop offset="0" stop-color="#000"/><stop offset="1" stop-color="#fff"/></linearGradient></defs>
<circle cx="50" cy="50" r="40" fill="url(#g)"/><text x="0" y="0">A</text></svg>)svg");
    REQUIRE(f.ok());
    CHECK(f.notes.size() == 2);
    REQUIRE(f.materials.size() == 1);
    CHECK(f.materials[0].name == "#808080");
    CHECK_FALSE(parse_svg("<svg xmlns=\"http://www.w3.org/2000/svg\"></svg>").ok());
}

TEST_CASE("モデル: 読んだファイルの作り置きは、更新時刻・大きさが変わったら読み直す") {
    TempDir tmp;
    const std::string path = tmp.write("cube.obj", cube_obj(false));
    ModelFileCache cache;
    const auto s1 = stat_file(path);
    REQUIRE(s1);
    const auto a = cache.get(*s1);
    const auto b = cache.get(*s1);
    CHECK(a == b);
    CHECK(cache.loads() == 1);
    tmp.write("cube.obj", cube_obj(false) + "f 1 2 3\n");
    const auto s2 = stat_file(path);
    REQUIRE(s2);
    CHECK_FALSE(*s1 == *s2);
    CHECK(cache.get(*s2)->triangle_count == 13);
    CHECK(cache.loads() == 2);
    CHECK_FALSE(stat_file((tmp.dir / "none.obj").string()));
    CHECK_FALSE(stat_file(tmp.dir.string()));  // フォルダ
}

TEST_CASE("モデル: 形の作り置き (相対パスで探す・無ければ代わりの箱・共有の作り置き)") {
    TempDir tmp;
    fs::create_directories(tmp.dir / "assets");
    const std::string model = tmp.write("assets/cube.obj", cube_obj(false));
    const std::string project = (tmp.dir / "project.aup2").string();
    Scene scene;
    const ModelFile file = load_model_file(model);
    const std::string id = add_model(scene, make_asset_path(model, project), file);
    Object o = *find_object(scene, id);
    CHECK(o.name == "cube");
    CHECK(o.model.file.path.find("assets") != std::string::npos);
    CHECK_FALSE(is_absolute_path(o.model.file.path));

    SharedShapeCache shared;
    NoGlyphs glyphs;
    ShapeBuilder b(&shared);
    b.project_file = project;
    const auto s = b.get(o, ShapeQuality::Final, glyphs);
    REQUIRE(s);
    CHECK(s->ok);
    CHECK(s->error.empty());
    REQUIRE(s->model);
    CHECK(s->model->triangle_count == 12);
    CHECK(b.get(o, ShapeQuality::Final, glyphs) == s);  // 同じ鍵
    ShapeBuilder other(&shared);
    other.project_file = project;
    CHECK(other.get(o, ShapeQuality::Final, glyphs) == s);  // 共有の作り置き
    CHECK(other.shared_hits == 1);
    CHECK(shared.models.loads() == 1);
    // glTF・OBJ は大きさを変えても作り直さない (描くときに model_draw_scale を掛ける)
    CHECK(s->mesh->bounds.max.x == doctest::Approx(200.0f));  // 基準の大きさ 400
    o.model.size = 100.0f;
    const auto small = b.get(o, ShapeQuality::Final, glyphs);
    CHECK(small == s);
    CHECK(model_draw_scale(o) == doctest::Approx(0.25f));
    CHECK(model_draw_bounds(o, small->mesh->bounds).max.x == doctest::Approx(50.0f));
    {
        Scene one;
        one.objects.push_back(o);
        const std::vector<FrameObject> fos = frame_objects(one);
        REQUIRE(fos.size() == 1);
        CHECK(fos[0].world.m[0][0] == doctest::Approx(0.25f));  // 見た目の大きさは描く行列に入る
    }
    // 合わせないとき: 基準は 1 単位 = 100 px、「1 単位」は描くときに掛ける
    o.model.fit = false;
    o.model.units = 10.0f;
    const auto raw = b.get(o, ShapeQuality::Final, glyphs);
    CHECK(raw != s);
    CHECK(raw->mesh->bounds.max.x - raw->mesh->bounds.min.x == doctest::Approx(200.0f));  // 2 単位の立方体
    CHECK(model_draw_bounds(o, raw->mesh->bounds).max.x - model_draw_bounds(o, raw->mesh->bounds).min.x ==
          doctest::Approx(20.0f));
    o.model.units = 50.0f;
    CHECK(b.get(o, ShapeQuality::Final, glyphs) == raw);
    o.model.fit = true;
    o.model.size = 100.0f;
    CHECK(shared.models.loads() == 1);
    // glTF・OBJ は粗い形を作らない
    CHECK_FALSE(has_draft_shape(o));
    // ファイルが無い: 代わりの箱
    fs::remove(model);
    const auto missing = b.get(o, ShapeQuality::Final, glyphs);
    REQUIRE(missing);
    CHECK_FALSE(missing->ok);
    CHECK(missing->error == "ファイルが見つかりません");
    CHECK(missing->mesh->triangle_count == 12);
    CHECK(model_draw_bounds(o, missing->mesh->bounds).max.x == doctest::Approx(50.0f));  // 見た目は「大きさ」
}

TEST_CASE("モデル: 裏も見える面は、三角形を足さずに裏からも描く") {
    TempDir tmp;
    const ModelFile f = parse_obj("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", (tmp.dir / "t.obj").string());
    Object o;
    o.type = ObjectType::Model;
    const text3d::TextMesh one = build_model_mesh(f, o);
    CHECK(all_triangles(one).size() == 3);
    CHECK_FALSE(is_closed_solid(one));
    o.model.double_sided = true;
    const text3d::TextMesh two = build_model_mesh(f, o);
    const TriangleList t = all_triangles(two);
    REQUIRE(t.size() == 3);
    text3d::test::check_triangle_winding(t);
    REQUIRE(two.glyphs.size() == 1);
    CHECK(two.glyphs[0].double_sided);
    CHECK_FALSE(is_closed_solid(two));  // 厚みが無い
}

TEST_CASE("モデル: 質感の一覧への読み替え・読み直し・描く質感・保存") {
    TempDir tmp;
    tmp.write("cube.mtl", kCubeMtl);
    const std::string path = tmp.write("cube.obj", cube_obj(true));
    const ModelFile file = load_model_file(path);
    Scene scene;
    const std::size_t before = scene.materials.size();
    const std::string id = add_model(scene, make_asset_path(path, ""), file);
    Object* o = nullptr;
    for (Object& x : scene.objects) {
        if (x.id == id) o = &x;
    }
    REQUIRE(o);
    REQUIRE(o->model.materials.size() == 2);
    CHECK(scene.materials.size() == before + 2);
    const Material* red = find_material(scene, o->model.materials[0]);
    REQUIRE(red);
    CHECK(red->name == "Red");
    CHECK_FALSE(red->preset.has_value());
    CHECK(red->metallic == doctest::Approx(0.0f));

    // 描く質感: 番号 1 の枠 (前面以外の面の枠) に 2 つ目の質感
    const text3d::MeshMaterials mm = object_materials(scene, *o);
    CHECK(mm.text.front.base_color.x == doctest::Approx(0.8f));
    CHECK(mm.text.bevel.metallic == doctest::Approx(1.0f));
    CHECK(mm.borders[0].front.base_color.x == doctest::Approx(0.8f));  // 無い番号は 1 つ目

    // 変えた値を読み直しで戻す。ファイルの質感が減ったら余りを外す (質感は消さず未使用に残す。M1-1)
    for (Material& m : scene.materials) {
        if (m.id == o->model.materials[0]) m.base_color = {0, 1, 0};
    }
    const std::string second = o->model.materials[1];
    const ModelFile one = parse_obj(cube_obj(false), path);  // 質感なし → 「既定」1 つ
    reload_model_materials(scene, *o, one);
    REQUIRE(o->model.materials.size() == 1);
    CHECK(find_material(scene, o->model.materials[0])->name == "既定");
    CHECK(find_material(scene, second));
    CHECK(unused_materials(scene) == std::vector<std::string>{second});
    reload_model_materials(scene, *o, file);
    REQUIRE(o->model.materials.size() == 2);
    CHECK(find_material(scene, o->model.materials[0])->base_color.x == doctest::Approx(0.8f));

    // 保存して読み直しても同じ
    o->model.fit = false;
    o->model.units = 25.0f;
    o->model.double_sided = true;
    o->bevel.width = 2.0f;
    const std::string text = write_scene(scene);
    Scene back;
    const auto r = parse_scene(text, back);
    REQUIRE(r.ok);
    CHECK(r.warnings.empty());
    const Object* ob = find_object(back, id);
    REQUIRE(ob);
    CHECK(ob->type == ObjectType::Model);
    CHECK(ob->model.file == o->model.file);
    CHECK_FALSE(ob->model.fit);
    CHECK(ob->model.units == doctest::Approx(25.0f));
    CHECK(ob->model.double_sided);
    CHECK(ob->model.materials == o->model.materials);
    CHECK(ob->bevel.width == doctest::Approx(2.0f));
    CHECK(validate(back).empty());

    // 複製は質感を共有する (M1-1)。消しても質感は消えない
    const std::vector<std::string> mats = o->model.materials;
    const std::size_t n = scene.materials.size();
    const std::string copy = duplicate_object(scene, id);
    REQUIRE_FALSE(copy.empty());
    const Object* c = find_object(scene, copy);
    REQUIRE(c);
    CHECK(c->model.materials == mats);
    CHECK(scene.materials.size() == n);
    // モデルの枠も「単独にする」で別にできる
    Object* cm = nullptr;
    for (Object& x : scene.objects) {
        if (x.id == copy) cm = &x;
    }
    const std::string own = make_slot_material_unique(scene, *cm, kSlotModel + 1);
    REQUIRE_FALSE(own.empty());
    CHECK(cm->model.materials[0] == mats[0]);
    CHECK(cm->model.materials[1] == own);
    CHECK(scene.materials.size() == n + 1);
    CHECK(delete_object(scene, copy));
    CHECK(scene.materials.size() == n + 1);
    CHECK(unused_materials(scene) == std::vector<std::string>{second, own});
}

TEST_CASE("モデル: SVG の奥行き・ベベルはキーを打てる") {
    Scene scene;
    Object o;
    o.id = "o5";
    o.type = ObjectType::Model;
    o.model.file.path = "logo.svg";
    scene.objects.push_back(o);
    const std::vector<std::string> props = list_properties(scene);
    CHECK(std::find(props.begin(), props.end(), "o5.model.depth") != props.end());
    CHECK(std::find(props.begin(), props.end(), "o5.bevel.width") != props.end());
    CHECK(has_draft_shape(o));
}

TEST_CASE("モデル: 裏のスレッドでも作る (プロジェクトからの相対で探す)") {
    TempDir tmp;
    const std::string model = tmp.write("cube.obj", cube_obj(false));
    const std::string project = (tmp.dir / "p.aup2").string();
    Scene scene;
    const std::string id = add_model(scene, make_asset_path(model, project), load_model_file(model));
    NoGlyphs glyphs;
    SharedShapeCache shared;
    std::atomic<int> ready{0};
    ShapeWorker worker(glyphs, &shared, [&] { ++ready; });
    worker.request(scene, false, project);
    worker.wait_idle();
    const auto s = worker.shape(id);
    REQUIRE(s);
    CHECK(s->ok);
    CHECK(ready.load() >= 1);
}

TEST_CASE("モデル: 法線のある頂点は共有して番号で描く (S4-8。頂点の数が約 1/3)") {
    // 球の格子 (v + vn、隣の三角形と頂点を共有する)
    constexpr int kN = 12;
    std::string obj;
    for (int i = 0; i <= kN; ++i) {
        for (int j = 0; j <= kN; ++j) {
            const double th = 3.14159265358979 * i / kN, ph = 2 * 3.14159265358979 * j / kN;
            const double x = std::sin(th) * std::cos(ph), y = std::cos(th), z = std::sin(th) * std::sin(ph);
            obj += "v " + std::to_string(x) + " " + std::to_string(y) + " " + std::to_string(z) + "\n";
            obj += "vn " + std::to_string(x) + " " + std::to_string(y) + " " + std::to_string(z) + "\n";
        }
    }
    for (int i = 0; i < kN; ++i) {
        for (int j = 0; j < kN; ++j) {
            const int a = i * (kN + 1) + j + 1, b = a + 1, c = a + kN + 1, d = c + 1;
            // 外から見て反時計回り (OBJ の決まり)
            obj += "f " + std::to_string(a) + "//" + std::to_string(a) + " " + std::to_string(b) + "//" + std::to_string(b) +
                   " " + std::to_string(c) + "//" + std::to_string(c) + "\n";
            obj += "f " + std::to_string(b) + "//" + std::to_string(b) + " " + std::to_string(d) + "//" + std::to_string(d) +
                   " " + std::to_string(c) + "//" + std::to_string(c) + "\n";
        }
    }
    TempDir tmp;
    const ModelFile f = parse_obj(obj, (tmp.dir / "ball.obj").string());
    REQUIRE(f.ok());
    Object o;
    o.type = ObjectType::Model;
    const text3d::TextMesh m = build_model_mesh(f, o);
    std::size_t verts = 0, idx = 0;
    for (const auto& g : m.glyphs) {
        CHECK(g.caps.empty());
        verts += g.walls.size();
        idx += g.indices.size();
        for (const std::uint32_t k : g.indices) CHECK(k < g.walls.size());
    }
    REQUIRE(idx > 0);
    CHECK(idx == m.triangle_count * 3);
    CHECK(verts <= static_cast<std::size_t>((kN + 1) * (kN + 1)));  // 使う頂点だけ
    CHECK(verts * 2 < idx);
    // 広げた三角形は、ファイルの三角形を同じ順で (面積の無い極の三角形は飛ばす)
    const TriangleList t = all_triangles(m);
    REQUIRE(t.size() == idx);
    text3d::test::check_triangle_winding(t);
    for (const auto& v : t) {
        CHECK(text3d::length(v.normal) == doctest::Approx(1.0f).epsilon(1e-3));
        CHECK(text3d::dot(v.normal, v.pos) > 0.0f);  // 外向き (球の中心は原点)
        CHECK(v.rest.x == v.pos.x);
        CHECK(v.letter == text3d::kNoLetter);
    }
    // 両面: 形は同じで、裏からも描く印だけが付く (M1-9。前は裏向きの三角形を足していた)
    for (const auto& g : m.glyphs) CHECK_FALSE(g.double_sided);
    o.model.double_sided = true;
    const text3d::TextMesh two = build_model_mesh(f, o);
    CHECK(two.triangle_count == m.triangle_count);
    for (const auto& g : two.glyphs) CHECK(g.double_sided);
    // 視点でクリックすると当たる (番号で描く形も三角形として見る)
    Scene s = make_default_stage(Settings{});
    Object& placed = s.objects.emplace_back(o);
    placed.id = "ball";
    const auto mesh = std::make_shared<text3d::TextMesh>(m);
    const auto mesh_of = [&](const Object& x) -> const text3d::TextMesh* { return x.id == "ball" ? mesh.get() : nullptr; };
    const float w = 960.0f, h = 540.0f;
    const FrameCamera cam = make_frame_camera(active_camera(s), w, h, h);
    CHECK(pick_object(s, cam, w, h, w * 0.5f, h * 0.5f, mesh_of) == "ball");
    CHECK(pick_object(s, cam, w, h, 2.0f, 2.0f, mesh_of).empty());
}

TEST_CASE("モデル: 法線の壊れた頂点がある塊は、三角形ごとの形のまま (面の向きを法線にする)") {
    TempDir tmp;
    const ModelFile f = parse_obj("v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 0\nf 1//1 2//1 3//1\n", (tmp.dir / "t.obj").string());
    REQUIRE(f.ok());
    Object o;
    o.type = ObjectType::Model;
    const text3d::TextMesh m = build_model_mesh(f, o);
    REQUIRE(m.glyphs.size() == 1);
    CHECK(m.glyphs[0].indices.empty());
    CHECK(m.glyphs[0].walls.size() == 3);
    for (const auto& v : m.glyphs[0].walls) CHECK(std::abs(v.normal.z) == doctest::Approx(1.0f));
}

TEST_CASE("モデル: UV の無い部品だけが使う質感は、三面投影から始まる (M1-4)") {
    TempDir tmp;
    tmp.write("t.mtl", "newmtl with\nnewmtl without\n");
    // with = UV あり、without = UV なし
    const std::string path = tmp.write("t.obj",
                                       "mtllib t.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\n"
                                       "usemtl with\nf 1/1 2/2 3/3\nusemtl without\nf 1 2 3\n");
    const ModelFile file = load_model_file(path);
    REQUIRE(file.ok());
    REQUIRE(file.materials.size() >= 2);
    Scene scene;
    const std::string id = add_model(scene, make_asset_path(path, ""), file);
    const Object* o = find_object(scene, id);
    REQUIRE(o);
    REQUIRE(o->model.materials.size() >= 2);
    CHECK(find_material(scene, o->model.materials[0])->projection == UvProjection::Uv);
    CHECK(find_material(scene, o->model.materials[1])->projection == UvProjection::Box);
    // 1 つでも UV のある部品が使うなら UV のまま。SVG (部品なし) も UV
    ModelFile both = file;
    REQUIRE(both.parts.size() == 2);
    both.parts[1].material = both.parts[0].material;
    Scene scene2;
    const Object* o2 = find_object(scene2, add_model(scene2, make_asset_path(path, ""), both));
    REQUIRE(o2);
    CHECK(find_material(scene2, o2->model.materials[0])->projection == UvProjection::Uv);
}

TEST_CASE("モデル: 質感の数に上限は無い (M1-2。37 個目以降も自分の質感で描く)") {
    // 質感 40 個 (三角形 1 枚ずつ)
    std::string mtl, obj = "mtllib many.mtl\n";
    constexpr int kCount = 40;
    for (int i = 0; i < kCount; ++i) {
        mtl += "newmtl m" + std::to_string(i) + "\nKd " + std::to_string(static_cast<float>(i) / kCount) + " 0 0\n";
        const float x = static_cast<float>(i) * 2.0f;
        obj += "v " + std::to_string(x) + " 0 0\nv " + std::to_string(x + 1.0f) + " 0 0\nv " + std::to_string(x) + " 1 0\n";
        obj += "usemtl m" + std::to_string(i) + "\nf " + std::to_string(i * 3 + 1) + " " + std::to_string(i * 3 + 2) + " " +
               std::to_string(i * 3 + 3) + "\n";
    }
    TempDir tmp;
    tmp.write("many.mtl", mtl);
    const std::string path = tmp.write("many.obj", obj);
    const ModelFile file = load_model_file(path);
    REQUIRE(file.ok());
    REQUIRE(file.materials.size() == kCount);
    Scene scene;
    const std::string id = add_model(scene, make_asset_path(path, ""), file);
    const Object* o = find_object(scene, id);
    REQUIRE(o);
    REQUIRE(o->model.materials.size() == kCount);

    // 形の塊に質感の番号 (上限なし)。頂点の面は 36 個目まで
    const text3d::TextMesh mesh = build_model_mesh(file, *o);
    std::set<std::uint32_t> seen;
    for (const auto& g : mesh.glyphs) {
        seen.insert(g.material);
        if (g.material >= static_cast<std::uint32_t>(kMaxModelMaterials)) {
            for (const auto& v : g.walls) CHECK(model_material_index(v.face) == kMaxModelMaterials - 1);
        }
    }
    CHECK(seen.size() == kCount);
    CHECK(*seen.rbegin() == kCount - 1);
    const std::vector<text3d::MaterialRange> ranges = text3d::material_ranges(mesh, true);
    CHECK(ranges.size() == kCount);

    // 描く値: ファイルの順に全部 (37 個目以降も自分の色)。枠 (36 個目まで) と同じ値
    const std::vector<text3d::PbrMaterial> all = model_materials(scene, *o);
    REQUIRE(all.size() == kCount);
    CHECK(all[39].base_color.x == doctest::Approx(39.0f / kCount).epsilon(0.01));
    CHECK(all[38].base_color.x != doctest::Approx(all[35].base_color.x));
    const text3d::MeshMaterials mm = object_materials(scene, *o);
    CHECK(mm.borders[7].back.base_color.x == doctest::Approx(all[35].base_color.x));
    const std::vector<FrameObject> fos = frame_objects(scene);
    REQUIRE(fos.size() == 1);
    CHECK(fos[0].model_materials.size() == kCount);

    // 保存して読み直しても 40 個 (前は 36 個で切っていた)
    Scene back;
    REQUIRE(parse_scene(write_scene(scene), back).ok);
    const Object* ob = find_object(back, id);
    REQUIRE(ob);
    CHECK(ob->model.materials.size() == kCount);
}
