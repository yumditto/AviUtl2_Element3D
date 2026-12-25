// モデルのメッシュと質感スロット (M1-7。docs/m1-material-design.md 4.12)
#include <doctest.h>

#include <algorithm>
#include <map>
#include <ostream>  // MSVC: string_view の比較を doctest が書き出すのに要る
#include <string>
#include <vector>

#include "material_helpers.hpp"
#include "scene3d/deform.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/material_preset.hpp"
#include "scene3d/model.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "text3d/material_draw.hpp"

using namespace scene3d;

namespace {

// 1 枚の三角形 (左から index 番目) の頂点と面。面の角は後ろから数える番号
std::string tri(int index) {
    const std::string x0 = std::to_string(index * 2), x1 = std::to_string(index * 2 + 1);
    return "v " + x0 + " 0 0\nv " + x1 + " 0 0\nv " + x0 + " 1 0\nf -3 -2 -1\n";
}

// 質感 2 つ・メッシュ 3 つ (Body は両方の質感を使う)
std::string robot() {
    return "o Body\nusemtl A\n" + tri(0) + "usemtl B\n" + tri(1) + "o Arm\nusemtl A\n" + tri(2) + "o Leg\nusemtl A\n" + tri(3);
}

Object& find(Scene& s, const std::string& id) {
    for (Object& o : s.objects) {
        if (o.id == id) return o;
    }
    throw std::runtime_error("no object");
}

// x の整数部 / 2 = 三角形の番号 → 質感の番号
std::map<int, std::uint32_t> materials_by_triangle(const ModelFile& f, Object o) {
    o.model.fit = false;  // 1 単位 = 100
    std::map<int, std::uint32_t> out;
    for (const auto& g : build_model_mesh(f, o).glyphs) {
        text3d::TriangleList t;
        text3d::append_triangles(g, t);
        for (std::size_t i = 0; i + 2 < t.size(); i += 3) {
            const float x = std::min({t[i].pos.x, t[i + 1].pos.x, t[i + 2].pos.x});
            out[static_cast<int>(x / 200.0f + 0.25f)] = g.material;
            CHECK(model_material_index(t[i].face) == static_cast<int>(g.material));
        }
    }
    return out;
}

}  // namespace

TEST_CASE("OBJ のメッシュ: o で分け、無ければ g。同じ名前は同じメッシュ、面の無い区切りは数えない") {
    const ModelFile f = parse_obj(robot(), "robot.obj");
    REQUIRE(f.ok());
    CHECK(f.meshes == std::vector<std::string>{"Body", "Arm", "Leg"});
    REQUIRE(f.parts.size() == 2);  // 部品は今までどおり質感ごと
    CHECK(f.parts[0].runs == std::vector<MeshRun>{{0, 0}, {1, 1}, {2, 2}});
    CHECK(f.parts[1].runs == std::vector<MeshRun>{{0, 0}});

    CHECK(parse_obj("g x\ng y y2\n" + tri(0) + "g z\n" + tri(1) + "g y y2\n" + tri(2), "a.obj").meshes ==
          std::vector<std::string>{"y y2", "z"});
    // o が 1 つだけで中が g なら g
    CHECK(parse_obj("o all\ng p\n" + tri(0) + "g q\n" + tri(1), "a.obj").meshes == std::vector<std::string>{"p", "q"});
    CHECK(parse_obj(tri(0) + "o later\n" + tri(1), "a.obj").meshes == std::vector<std::string>{"メッシュ", "later"});
    CHECK(parse_obj(tri(0), "a.obj").meshes.size() == 1);
}

TEST_CASE("glTF のメッシュ: ノードごと。同じ名前には番号を付ける") {
    const std::string json = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1,2,3]}],
"nodes":[{"mesh":0,"name":"Part"},{"mesh":0,"name":"Part","translation":[2,0,0]},{"mesh":0,"translation":[4,0,0]},{"name":"empty"}],
"meshes":[{"name":"Data","primitives":[{"attributes":{"POSITION":0}}]}],
"buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"}],
"bufferViews":[{"buffer":0,"byteLength":36}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}]})";
    const ModelFile f = parse_gltf(json.data(), json.size(), "a.gltf");
    REQUIRE(f.ok());
    CHECK(f.meshes == std::vector<std::string>{"Part", "Part (2)", "Data"});
    REQUIRE(f.parts.size() == 1);
    CHECK(f.parts[0].runs == std::vector<MeshRun>{{0, 0}, {1, 1}, {2, 2}});
}

TEST_CASE("glTF の名前: JSON のエスケープを直して読み、直す前に保存した割り当ても外れない") {
    const std::string json = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1,2,3]}],
"nodes":[{"mesh":0,"name":"\u8d64\u3044\u8eca"},{"mesh":0,"name":"\u8d64\u3044\u8eca","translation":[2,0,0]},{"mesh":0,"name":"A\\B","translation":[4,0,0]},
{"mesh":0,"name":"plain","translation":[6,0,0]}],
"meshes":[{"name":"Data","primitives":[{"attributes":{"POSITION":0},"material":0}]}],"materials":[{"name":"\u5857\u88c5"}],
"buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"}],
"bufferViews":[{"buffer":0,"byteLength":36}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}]})";
    const ModelFile f = parse_gltf(json.data(), json.size(), "a.gltf");
    REQUIRE(f.ok());
    CHECK(f.meshes == std::vector<std::string>{"赤い車", "赤い車 (2)", "A\\B", "plain"});
    REQUIRE(f.materials.size() == 1);
    CHECK(f.materials[0].name == "塗装");

    // 前の保存: 名前がファイルに書いてある形のまま (plain_names なし)
    const auto saved = [](const char* file, const char* names) {
        std::string text = R"({"format":7,"materials":[{"id":"m1","name":"\\u5857\\u88c5"},{"id":"m2","name":"金"}],"objects":[{"id":"o1","type":"model",
"model":{"file":{"path":")" + std::string(file) + R"("},"materials":["m1"],"slots":[{"id":"s1","material":"m2"}],"meshes":[)";
        return text + names + "]}}]}";
    };
    constexpr const char* kOldNames = R"x({"mesh":"\\u8d64\\u3044\\u8eca (2)","slot":"s1"},{"mesh":"A\\\\B","slot":"s1"},{"mesh":"plain","slot":"s1"})x";
    Scene s;
    REQUIRE(parse_scene(saved("m/a.gltf", kOldNames), s).ok);
    CHECK(model_mesh_slots(f, find(s, "o1").model) == std::vector<int>{-1, 0, 0, 0});
    CHECK(s.materials[0].name == "塗装");

    // 今の形で保存し直しても同じ (「A\B」を 2 回直さない)
    const std::string text = write_scene(s);
    CHECK(text.find("\"plain_names\": true") != std::string::npos);
    Scene back;
    const auto r = parse_scene(text, back);
    REQUIRE(r.ok);
    CHECK(r.warnings.empty());
    CHECK(find(back, "o1").model.meshes == find(s, "o1").model.meshes);
    CHECK(model_mesh_slots(f, find(back, "o1").model) == std::vector<int>{-1, 0, 0, 0});

    // OBJ の名前は前からファイルのまま。直さない・印も書かない
    Scene obj;
    REQUIRE(parse_scene(saved("m/a.obj", R"({"mesh":"A\\\\B","slot":"s1"})"), obj).ok);
    CHECK(find(obj, "o1").model.meshes[0].mesh == "A\\\\B");
    CHECK(write_scene(obj).find("plain_names") == std::string::npos);
}

TEST_CASE("質感スロット: メッシュに割り当てると、そのメッシュの面だけ質感が替わる") {
    const ModelFile f = parse_obj(robot(), "robot.obj");
    Scene s;
    const std::string id = add_model(s, {"robot.obj", ""}, f);
    Object& o = find(s, id);
    REQUIRE(o.model.materials.size() == 2);
    const std::string key = model_shape_key(o, FileStamp{"robot.obj", 1, 1});
    using Map = std::map<int, std::uint32_t>;
    CHECK(materials_by_triangle(f, o) == Map{{0, 0}, {1, 1}, {2, 0}, {3, 0}});

    // スロットを足しただけでは形も描く質感も変わらない
    const std::string gold = add_material(s, "金", text3d::MaterialPreset::Gold);
    const std::string s1 = add_model_slot(o, gold);
    CHECK(s1 == "s1");
    CHECK(model_shape_key(o, FileStamp{"robot.obj", 1, 1}) == key);
    CHECK(model_materials(s, o).size() == 2);
    CHECK(material_slots_of(o).size() == 3);

    // Body は質感 2 つとも替わる。Leg も一緒に
    const std::vector<std::string> picked{"Body", "Leg"};
    REQUIRE(assign_mesh_slot(o, picked, s1));
    CHECK(materials_by_triangle(f, o) == Map{{0, 2}, {1, 2}, {2, 0}, {3, 2}});
    CHECK(model_shape_key(o, FileStamp{"robot.obj", 1, 1}) != key);
    const auto mats = model_materials(s, o);
    REQUIRE(mats.size() == 3);
    CHECK(mats[2].metallic == doctest::Approx(1.0f));
    // 同じ質感は続けて並ぶ (描く回数 = 質感の数)
    CHECK(text3d::material_ranges(build_model_mesh(f, o), true).size() == 2);

    // 枠の番号: ファイルの質感の後ろ
    REQUIRE(material_slot(o, kSlotModel + 2));
    CHECK(*material_slot(o, kSlotModel + 2) == gold);
    CHECK_FALSE(material_slot(o, kSlotModel + 3));
    CHECK(material_slot_at(o, {}, 2) == kSlotModel + 2);

    // ファイルの質感が増えたのにオブジェクトの枠が少ないとき、追加したスロットと取り違えない
    Object fewer = o;
    fewer.model.materials.resize(1);
    CHECK(materials_by_triangle(f, fewer) == Map{{0, 1}, {1, 1}, {2, 0}, {3, 1}});

    // 戻す・スロットを消す
    REQUIRE(assign_mesh_slot(o, std::vector<std::string>{"Leg"}, ""));
    CHECK(mesh_slot(o, "Leg").empty());
    CHECK(mesh_slot(o, "Body") == s1);
    CHECK_FALSE(assign_mesh_slot(o, picked, "nothing"));
    CHECK(remove_model_slot(o, s1));
    CHECK_FALSE(remove_model_slot(o, s1));
    CHECK(o.model.meshes.empty());
    CHECK(model_shape_key(o, FileStamp{"robot.obj", 1, 1}) == key);
    CHECK(find_material(s, gold));  // 質感は残る
}

TEST_CASE("質感スロット: 一覧の質感をメッシュへまとめて割り当てる (スロットを増やしすぎない)") {
    const ModelFile f = parse_obj(robot(), "robot.obj");
    Scene s;
    const std::string id = add_model(s, {"robot.obj", ""}, f);
    Object& o = find(s, id);
    const std::string gold = add_material(s, "金", text3d::MaterialPreset::Gold);
    const std::string silver = add_material(s, "銀", text3d::MaterialPreset::Silver);
    const std::string chrome = add_material(s, "クローム", text3d::MaterialPreset::Chrome);
    const std::vector<std::string> two{"Body", "Arm"}, leg{"Leg"}, arm{"Arm"};
    const std::string a = assign_mesh_material(s, o, two, gold);
    REQUIRE_FALSE(a.empty());
    CHECK(assign_mesh_material(s, o, two, silver) == a);  // 選んだものだけが使うスロットは質感を替える
    CHECK(o.model.slots.size() == 1);
    CHECK(o.model.slots[0].material == silver);
    CHECK(assign_mesh_material(s, o, leg, silver) == a);  // 同じ質感のスロットを使う
    const std::string b = assign_mesh_material(s, o, arm, chrome);  // ほかと共有しているので新しいスロット
    CHECK(b != a);
    CHECK(o.model.slots.size() == 2);
    CHECK(mesh_slot(o, "Body") == a);
    CHECK(mesh_slot(o, "Arm") == b);
    CHECK(assign_mesh_material(s, o, arm, "nothing").empty());
    CHECK(assign_mesh_material(s, o, {}, gold).empty());

    // 使用数・未使用・削除も追加したスロットを見る
    CHECK(material_use_counts(s).at(silver) == 1);
    CHECK(unused_materials(s) == std::vector<std::string>{gold});
    CHECK(delete_material(s, silver));
    CHECK(o.model.slots[0].material.empty());
    CHECK(validate(s).empty());
    // 空のスロットは質感 1 と同じ
    CHECK(model_materials(s, o)[2].base_color.x == doctest::Approx(model_materials(s, o)[0].base_color.x));

    // 質感の読み直し・別のファイル
    reload_model_materials(s, o, f);
    CHECK(o.model.slots.size() == 2);
    prune_mesh_slots(o, std::vector<std::string>{"Arm", "Head"});
    REQUIRE(o.model.meshes.size() == 1);
    CHECK(o.model.meshes[0].mesh == "Arm");
}

TEST_CASE("質感スロット: 保存・読み込み・複製・コピー") {
    const ModelFile f = parse_obj(robot(), "robot.obj");
    Scene s;
    const std::string id = add_model(s, {"robot.obj", ""}, f);
    CHECK(write_scene(s).find("\"slots\"") == std::string::npos);  // 使わなければ書かない (今までのシーンデータと同じ)
    CHECK(write_scene(s).find("\"meshes\"") == std::string::npos);
    const std::string gold = add_material(s, "金", text3d::MaterialPreset::Gold);
    assign_mesh_material(s, find(s, id), std::vector<std::string>{"Arm"}, gold);
    add_model_slot(find(s, id));
    Scene back;
    const auto r = parse_scene(write_scene(s), back);
    REQUIRE(r.ok);
    CHECK(r.warnings.empty());
    CHECK(find(back, id).model.slots == find(s, id).model.slots);
    CHECK(find(back, id).model.meshes == find(s, id).model.meshes);

    const std::string copy = duplicate_object(s, id);
    CHECK(find(s, copy).model.slots[0].material == gold);  // 複製は共有
    Scene other;
    const std::vector<std::string> ids{id};
    const std::vector<std::string> pasted = paste_objects(other, copy_objects(s, ids));
    REQUIRE(pasted.size() == 1);
    const Object& p = find(other, pasted[0]);
    REQUIRE(find_material(other, p.model.slots[0].material));
    CHECK(find_material(other, p.model.slots[0].material)->name == "金");
    CHECK(p.model.meshes == find(s, id).model.meshes);

    // 壊れたデータ: 無いスロット・重なりは警告して読み飛ばす
    std::string text = write_scene_compact(s);
    const std::string from = R"("slot":"s1"})";
    const std::size_t at = text.find(from);
    REQUIRE(at != std::string::npos);
    text.insert(at + from.size(), R"(,{"mesh":"Arm","slot":"s1"},{"mesh":"Leg","slot":"zz"})");
    Scene broken;
    const auto rb = parse_scene(text, broken);
    REQUIRE(rb.ok);
    CHECK(rb.warnings.size() == 2);
    CHECK(find(broken, id).model.meshes.size() == 1);
}

TEST_CASE("質感スロット: メッシュの外接直方体は形の頂点と同じ座標") {
    const ModelFile f = parse_obj(robot(), "robot.obj");
    Object o;
    o.type = ObjectType::Model;
    o.model.fit = false;
    const std::vector<std::uint32_t> ids{1, 9, 0};  // Arm・無いメッシュ・Body (2 つの部品にまたがる)
    auto b = model_mesh_bounds(f, o, ids);
    REQUIRE(b.size() == 3);
    REQUIRE(b[0]);
    CHECK(b[0]->min.x == doctest::Approx(400.0f));
    CHECK(b[0]->max.x == doctest::Approx(500.0f));
    CHECK_FALSE(b[1]);
    REQUIRE(b[2]);
    CHECK(b[2]->max.x == doctest::Approx(300.0f));
    o.model.fit = true;
    b = model_mesh_bounds(f, o, ids);
    CHECK(b[2]->min.x == doctest::Approx(-200.0f));
}

TEST_CASE("質感の割り当て: 選んだオブジェクトにまとめて (グループの中も・ロックは除く)") {
    Scene s;
    const ModelFile f = parse_obj(robot(), "robot.obj");
    const std::string model = add_model(s, {"robot.obj", ""}, f);
    add_model_slot(find(s, model));
    const std::string star = test::golden(s, add_extrude(s, ProfileKind::Star));
    const std::string ball = test::golden(s, add_shape(s, BasicShapeKind::Sphere));
    const std::string locked = test::golden(s, add_shape(s, BasicShapeKind::Box));
    find(s, locked).locked = true;
    Object group;
    group.id = make_unique_id(s, "o");
    const std::string group_id = group.id;
    s.objects.push_back(group);
    find(s, ball).parent = group_id;
    find(s, locked).parent = group_id;

    const std::vector<std::string> picked{model, star, group_id};
    std::vector<std::string> targets = material_targets(s, picked);
    std::sort(targets.begin(), targets.end());
    std::vector<std::string> want{model, star, ball};
    std::sort(want.begin(), want.end());
    CHECK(targets == want);

    const std::size_t count = s.materials.size();
    const std::string before = find(s, locked).materials.front;
    const Material chrome_values = make_named_preset(text3d::MaterialPreset::Chrome);
    const Material gold_values = make_named_preset(text3d::MaterialPreset::Gold);
    const std::string id = assign_material_to_objects(s, picked, {}, &chrome_values);
    REQUIRE_FALSE(id.empty());
    CHECK(s.materials.size() == count + 1);  // 1 つを共有する
    CHECK(find(s, ball).materials.front == id);
    CHECK(find(s, star).materials.side == id);
    CHECK(find(s, model).model.materials == std::vector<std::string>{id, id});
    CHECK(find(s, model).model.slots[0].material == id);
    CHECK(find(s, locked).materials.front == before);

    // 割り当てる物が無い・無い質感なら何もしない
    const std::vector<std::string> none{locked};
    CHECK(assign_material_to_objects(s, none, {}, &gold_values).empty());
    CHECK(assign_material_to_objects(s, picked, "nothing").empty());
    CHECK(s.materials.size() == count + 1);

    // 解除: 前面も空にできる (既定の質感で描く)。質感は残る
    CHECK(assign_slot_material(s, find(s, ball), kSlotFront, {}));
    CHECK(find(s, ball).materials.front.empty());
    CHECK(find_material(s, id));
    CHECK(validate(s).empty());
}

TEST_CASE("質感スロット: 視点で当たった三角形からメッシュを見つける (両面・割り当て済み・変形も)") {
    const ModelFile f = parse_obj(robot(), "robot.obj");
    Scene s = make_default_stage(Settings{});
    const std::string id = add_model(s, {"robot.obj", ""}, f);
    const float w = 1280.0f, h = 720.0f;
    const FrameCamera cam = make_frame_camera(active_camera(s), w, h, h);
    const auto mesh_under = [&](int triangle) {
        Object& o = find(s, id);
        const text3d::TextMesh mesh = build_model_mesh(f, o);
        // 三角形の中ほどの点を画面へ (合わせた大きさ: 幅 7 → 400)
        const float unit = 400.0f / 7.0f;
        const text3d::Vec4 c = cam.view_proj * text3d::Vec4{(static_cast<float>(triangle) * 2.0f + 0.25f - 3.5f) * unit, 0.2f * unit, 0.0f, 1.0f};
        const auto hit = pick_surface(s, cam, w, h, (c.x / c.w * 0.5f + 0.5f) * w, (0.5f - c.y / c.w * 0.5f) * h,
                                      [&](const Object& x) { return x.id == id ? &mesh : nullptr; });
        return hit ? model_mesh_at(f, o, hit->triangle) : -2;
    };
    CHECK(mesh_under(0) == 0);
    CHECK(mesh_under(1) == 0);
    CHECK(mesh_under(2) == 1);
    CHECK(mesh_under(3) == 2);
    find(s, id).model.double_sided = true;
    CHECK(mesh_under(2) == 1);
    Object& o = find(s, id);
    assign_mesh_slot(o, std::vector<std::string>{"Leg"}, add_model_slot(o));
    CHECK(mesh_under(3) == 2);
    Deformer d = make_deformer(DeformType::Twist);
    d.id = "d1";
    d.amount = 5.0f;
    o.deforms.push_back(d);
    CHECK(mesh_under(2) == 1);
    CHECK(model_mesh_at(f, o, {}) == -1);
}
