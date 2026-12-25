#include <doctest.h>

#include <algorithm>
#include <map>
#include <memory>

#include "camera_helpers.hpp"
#include "material_helpers.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"

using namespace scene3d;

TEST_CASE("一覧: オブジェクトは質感を割り当てずに足す (M2-12)") {
    Scene s = test::stage_without_camera();
    const std::vector<std::string> ids = {add_shape(s, BasicShapeKind::Sphere), add_extrude(s, ProfileKind::Star), add_revolve(s),
                                          add_sweep(s), add_helix(s)};
    CHECK(s.materials.empty());
    for (const std::string& id : ids) {
        const Object* o = find_object(s, id);
        REQUIRE(o);
        CHECK(object_material_refs(*o).empty());
        CHECK(test::same_look(object_materials(s, *o).text.front, text3d::preset_material(kUnassignedLook)));
    }
    CHECK(validate(s).empty());
    // 枠にプリセットを付けると、その物だけの質感ができる
    set_slot_material(s, s.objects[0], kSlotFront, text3d::MaterialPreset::Silver, {});
    CHECK(s.materials.size() == 1);
    CHECK(s.objects[0].materials.front == s.materials[0].id);
    CHECK(s.objects[1].materials.front.empty());
}

TEST_CASE("一覧: 図形ごとの質感を変えてもほかの図形は変わらない") {
    Scene s = test::stage_without_camera();
    const std::string a = test::golden(s, add_shape(s, BasicShapeKind::Sphere));
    const std::string b = test::golden(s, add_shape(s, BasicShapeKind::Box));
    REQUIRE(s.objects.size() == 2);
    Object& oa = s.objects[0];
    Object& ob = s.objects[1];
    CHECK(oa.id == a);
    CHECK(oa.name == "球");
    CHECK(oa.type == ObjectType::Shape);
    CHECK(oa.shape.kind == BasicShapeKind::Sphere);
    REQUIRE_FALSE(oa.materials.front.empty());
    CHECK(oa.materials.front != ob.materials.front);
    set_shape_material(s, oa, text3d::MaterialPreset::ColorMetal, {1.0f, 0.0f, 0.0f});
    const Material* ma = find_material(s, oa.materials.front);
    const Material* mb = find_material(s, ob.materials.front);
    REQUIRE(ma);
    REQUIRE(mb);
    CHECK(ma->preset == text3d::MaterialPreset::ColorMetal);
    CHECK(ma->base_color.y == doctest::Approx(0.0f));
    CHECK(mb->preset == text3d::MaterialPreset::Gold);
    CHECK(validate(s).empty());
}

TEST_CASE("一覧: 複製は元のすぐ後ろに、キーも写す。質感は共有し、単独にすると別になる (M1-1)") {
    Scene s = test::stage_without_camera();
    const std::string a = test::golden(s, add_shape(s, BasicShapeKind::Box));
    const std::string b = test::golden(s, add_shape(s, BasicShapeKind::Cone));
    Object& oa = s.objects[0];
    oa.transform.position = {10.0f, 20.0f, 30.0f};
    oa.locked = true;
    const std::string ma = oa.materials.front;
    s.animation.push_back(Track{a + ".position", {Key{0.0, {0.0f, 0.0f, 0.0f}, Ease::Linear, {}, {}},
                                                  Key{1.0, {100.0f, 0.0f, 0.0f}, Ease::Linear, {}, {}}}});
    s.animation.push_back(Track{ma + ".roughness", {Key{0.0, {0.1f}, Ease::Linear, {}, {}}, Key{1.0, {0.9f}, Ease::Linear, {}, {}}}});
    const std::string c = duplicate_object(s, a);
    REQUIRE_FALSE(c.empty());
    REQUIRE(s.objects.size() == 3);
    CHECK(s.objects[1].id == c);  // 元のすぐ後ろ
    CHECK(s.objects[2].id == b);
    const Object& oc = s.objects[1];
    CHECK(oc.name == "立方体 のコピー");
    CHECK(oc.locked);
    CHECK(oc.transform.position.y == doctest::Approx(20.0f));
    const std::size_t materials = s.materials.size();
    CHECK(oc.materials.front == ma);  // 共有 (質感もキーも増やさない)
    CHECK(s.materials.size() == materials);
    CHECK(find_track(s, c + ".position") != nullptr);
    CHECK(std::count_if(s.animation.begin(), s.animation.end(), [&](const Track& t) { return t.target == ma + ".roughness"; }) == 1);
    CHECK(material_use_counts(s).at(ma) == 2);
    CHECK(validate(s).empty());
    // 共有している質感の枠をプリセットにすると、ほかの物を変えないよう新しく作る
    set_shape_material(s, s.objects[1], text3d::MaterialPreset::Silver, {});
    CHECK(s.objects[1].materials.front != ma);
    CHECK(find_material(s, ma)->preset == text3d::MaterialPreset::Gold);
    CHECK(find_material(s, s.objects[1].materials.front)->preset == text3d::MaterialPreset::Silver);
    // 単独にする: 値とキーを写した新しい質感に付け替える (元は変えない)
    s.objects[1].materials.front = ma;
    const std::string own = make_slot_material_unique(s, s.objects[1], kSlotFront);
    REQUIRE_FALSE(own.empty());
    CHECK(own != ma);
    CHECK(s.objects[0].materials.front == ma);
    CHECK(s.objects[1].materials.front == own);
    CHECK(find_material(s, own)->name == find_material(s, ma)->name + " のコピー");
    CHECK(find_track(s, own + ".roughness") != nullptr);
    CHECK(find_track(s, ma + ".roughness") != nullptr);
    CHECK(material_use_counts(s).at(ma) == 1);
    CHECK(make_slot_material_unique(s, s.objects[1], kSlotBevel).empty());  // 空の枠は何もしない
    CHECK(validate(s).empty());
    // ダイアログの文字は複製できない
    Object text;
    text.id = kTextObjectId;
    text.type = ObjectType::Text;
    s.objects.insert(s.objects.begin(), text);
    CHECK(duplicate_object(s, kTextObjectId).empty());
}

TEST_CASE("一覧: コピーして別のシーンに貼り付けられる (親子・質感・キーを付け替える)") {
    Scene src = test::stage_without_camera();
    const std::string parent = test::golden(src, add_shape(src, BasicShapeKind::Box));
    const std::string child = test::golden(src, add_shape(src, BasicShapeKind::Sphere));
    src.objects[1].parent = parent;
    src.animation.push_back(Track{child + ".scale", {Key{0.0, {1.0f, 1.0f, 1.0f}, Ease::Linear, {}, {}},
                                                     Key{1.0, {2.0f, 2.0f, 2.0f}, Ease::Linear, {}, {}}}});
    const std::string both[2] = {parent, child};
    const std::string clip = copy_objects(src, both);

    Scene dst = test::stage_without_camera();
    test::golden(dst, add_shape(dst, BasicShapeKind::Torus));  // o2 / m3 を先に使っておく
    const std::vector<std::string> added = paste_objects(dst, clip);
    REQUIRE(added.size() == 2);
    REQUIRE(dst.objects.size() == 3);
    const Object& p = dst.objects[1];
    const Object& c = dst.objects[2];
    CHECK(p.id == added[0]);
    CHECK(c.parent == p.id);  // 親子は付け替える
    CHECK(c.materials.front != p.materials.front);
    CHECK(find_track(dst, c.id + ".scale") != nullptr);
    CHECK(validate(dst).empty());

    // 子だけをコピーすると、親は外れる
    const std::string only[1] = {child};
    Scene dst2 = test::stage_without_camera();
    const std::vector<std::string> one = paste_objects(dst2, copy_objects(src, only));
    REQUIRE(one.size() == 1);
    CHECK(dst2.objects[0].parent.empty());
    // 読めない文字列は何もしない
    CHECK(paste_objects(dst2, "ただの文字").empty());
    CHECK(dst2.objects.size() == 1);
}

TEST_CASE("一覧: ロックはシーンデータに書いて読み戻せる (ロックしていなければ書かない)") {
    Scene s = test::stage_without_camera();
    test::golden(s, add_shape(s, BasicShapeKind::Plane));
    CHECK(write_scene(s).find("locked") == std::string::npos);
    s.objects[0].locked = true;
    Scene back;
    REQUIRE(parse_scene(write_scene(s), back).ok);
    CHECK(back.objects[0].locked);
}

TEST_CASE("一覧: 消しても質感は消えず未使用に残る (M1-1)。未使用を削除で消える") {
    Scene s = test::stage_without_camera();
    const std::string a = test::golden(s, add_shape(s, BasicShapeKind::Box));
    const std::string b = test::golden(s, add_shape(s, BasicShapeKind::Sphere));
    const std::string ma = s.objects[0].materials.front;
    const std::string mb = s.objects[1].materials.front;
    s.animation.push_back(Track{a + ".position", {Key{0.0, {0.0f, 0.0f, 0.0f}, Ease::Linear, {}, {}}}});
    s.animation.push_back(Track{ma + ".roughness", {Key{0.0, {0.1f}, Ease::Linear, {}, {}}}});
    s.objects[1].parent = a;
    const std::size_t materials = s.materials.size();
    CHECK(delete_object(s, a));
    REQUIRE(s.objects.size() == 1);
    CHECK(s.objects[0].parent.empty());  // 子は親なしに
    CHECK(find_material(s, ma) != nullptr);
    CHECK(find_material(s, mb) != nullptr);
    CHECK(s.materials.size() == materials);
    CHECK(s.animation.size() == 1);  // オブジェクトのキーは消え、質感のキーは残る
    CHECK(unused_materials(s) == std::vector<std::string>{ma});
    CHECK_FALSE(delete_object(s, a));  // もう無い

    // ほかの図形も使っている質感は残す
    const std::string c = test::golden(s, add_shape(s, BasicShapeKind::Cone));
    Object* oc = nullptr;
    for (Object& o : s.objects) {
        if (o.id == c) oc = &o;
    }
    REQUIRE(oc);
    const std::string mc = oc->materials.front;
    oc->materials.front = mb;
    CHECK(delete_object(s, b));
    CHECK(find_material(s, mb) != nullptr);
    CHECK(unused_materials(s) == std::vector<std::string>{ma, mc});
    CHECK(remove_unused_materials(s) == 2);
    CHECK(find_material(s, ma) == nullptr);
    CHECK(find_material(s, mc) == nullptr);
    CHECK(s.animation.empty());  // 消した質感のキーも消える
    CHECK(validate(s).empty());

    // ダイアログの文字も消せる (3Dテキストで足し直せる)
    REQUIRE(add_dialog_text(s));
    CHECK(s.objects.front().id == kTextObjectId);
    CHECK(s.objects.front().name == "3Dテキスト");
    CHECK(delete_object(s, kTextObjectId));
    CHECK(find_object(s, kTextObjectId) == nullptr);
}

TEST_CASE("一覧: 視点でクリックした所の一番手前のオブジェクトを選ぶ") {
    Scene s = test::stage_without_camera();
    const std::string far_box = test::golden(s, add_shape(s, BasicShapeKind::Box));
    const std::string near_box = test::golden(s, add_shape(s, BasicShapeKind::Box));
    const std::string side = test::golden(s, add_shape(s, BasicShapeKind::Sphere));
    s.objects[1].transform.position = {0.0f, 0.0f, -300.0f};
    s.objects[2].transform.position = {600.0f, 0.0f, 0.0f};
    std::map<std::string, std::shared_ptr<text3d::TextMesh>> meshes;
    for (const Object& o : s.objects) meshes[o.id] = std::make_shared<text3d::TextMesh>(build_basic_shape_mesh(o.shape));
    const auto mesh_of = [&](const Object& o) -> const text3d::TextMesh* {
        const auto it = meshes.find(o.id);
        return it == meshes.end() ? nullptr : it->second.get();
    };
    const float w = 960.0f, h = 540.0f;
    const FrameCamera cam = make_frame_camera(active_camera(s), w, h, h);
    CHECK(pick_object(s, cam, w, h, w * 0.5f, h * 0.5f, mesh_of) == near_box);  // 重なっていれば手前
    const text3d::ScreenPoint sp = text3d::project_to_screen(cam.view_proj, {600.0f, 0.0f, 0.0f}, w, h);
    REQUIRE(sp.visible);
    CHECK(pick_object(s, cam, w, h, sp.x, sp.y, mesh_of) == side);
    CHECK(pick_object(s, cam, w, h, 2.0f, 2.0f, mesh_of).empty());  // 何も無い所
    // 隠したものは選ばない (奥のものが選ばれる)
    s.objects[1].visible = false;
    CHECK(pick_object(s, cam, w, h, w * 0.5f, h * 0.5f, mesh_of) == far_box);
    // 形がまだ無いものは選ばない
    meshes.erase(far_box);
    CHECK(pick_object(s, cam, w, h, w * 0.5f, h * 0.5f, mesh_of).empty());
}

TEST_CASE("描く順: 不透明なものが先、透けるもの (クリスタル) は後に奥から") {
    Scene s = test::stage_without_camera();
    test::golden(s, add_shape(s, BasicShapeKind::Box));     // 0: 金
    test::golden(s, add_shape(s, BasicShapeKind::Box));     // 1: クリスタル (手前)
    test::golden(s, add_shape(s, BasicShapeKind::Sphere));  // 2: クリスタル (奥)
    test::golden(s, add_shape(s, BasicShapeKind::Sphere));  // 3: 金
    set_shape_material(s, s.objects[1], text3d::MaterialPreset::Crystal, {1.0f, 1.0f, 1.0f});
    set_shape_material(s, s.objects[2], text3d::MaterialPreset::Crystal, {1.0f, 1.0f, 1.0f});
    s.objects[1].transform.position = {0.0f, 0.0f, -200.0f};
    s.objects[2].transform.position = {0.0f, 0.0f, 300.0f};
    const std::vector<FrameObject> objects = frame_objects(s);
    REQUIRE(objects.size() == 4);
    CHECK_FALSE(has_see_through(objects[0].materials));
    CHECK(has_see_through(objects[1].materials));
    const FrameCamera cam = make_frame_camera(active_camera(s), 960.0f, 540.0f, 540.0f);
    const std::vector<text3d::Vec3> centers(objects.size());
    const std::vector<std::size_t> order = draw_order(objects, centers, cam);
    REQUIRE(order.size() == 4);
    CHECK(order[0] == 0);
    CHECK(order[1] == 3);
    CHECK(order[2] == 2);  // 奥のクリスタル
    CHECK(order[3] == 1);  // 手前のクリスタルは最後
    // 動かして前後が入れ替われば順も入れ替わる
    s.objects[1].transform.position = {0.0f, 0.0f, 600.0f};
    const std::vector<std::size_t> order2 = draw_order(frame_objects(s), centers, cam);
    CHECK(order2[2] == 1);
    CHECK(order2[3] == 2);
}

TEST_CASE("描く順: フェード中の文字も、透けるものと一緒に後に奥から (M2-41)") {
    Scene s = test::stage_without_camera();
    for (int i = 0; i < 4; ++i) test::golden(s, add_shape(s, BasicShapeKind::Box));
    set_shape_material(s, s.objects[2], text3d::MaterialPreset::Crystal, {1.0f, 1.0f, 1.0f});
    s.objects[2].transform.position = {0.0f, 0.0f, 100.0f};
    s.objects[0].transform.position = {0.0f, 0.0f, 0.0f};
    s.objects[1].transform.position = {0.0f, 0.0f, 300.0f};
    const std::vector<FrameObject> objects = frame_objects(s);
    const FrameCamera cam = make_frame_camera(active_camera(s), 960.0f, 540.0f, 540.0f);
    const std::vector<text3d::Vec3> centers(objects.size());
    CHECK(draw_order(objects, centers, cam) == std::vector<std::size_t>{0, 1, 3, 2});
    // 0・1 がフェード中: 不透明な 3 が先、残りは奥から (1 → クリスタルの 2 → 0)
    const std::vector<std::uint8_t> fading{1, 1, 0, 0};
    CHECK(draw_order(objects, centers, cam, fading) == std::vector<std::size_t>{3, 1, 2, 0});
}

TEST_CASE("描く順: 半透明 (不透明度 < 1) の質感も透けるものとして後に奥から (M1-2)") {
    Scene s = test::stage_without_camera();
    test::golden(s, add_shape(s, BasicShapeKind::Box));  // 0: 半透明 (手前)
    test::golden(s, add_shape(s, BasicShapeKind::Box));  // 1: 金
    s.objects[0].transform.position = {0.0f, 0.0f, -200.0f};
    Material* m = nullptr;
    for (Material& x : s.materials) {
        if (x.id == s.objects[0].materials.front) m = &x;
    }
    REQUIRE(m);
    m->opacity = 0.5f;
    // 不透明のままなら不透明度は使わない
    CHECK_FALSE(has_translucent(frame_objects(s)[0]));
    m->alpha_mode = AlphaMode::Blend;
    const std::vector<FrameObject> objects = frame_objects(s);
    CHECK(has_translucent(objects[0]));
    CHECK_FALSE(has_see_through(objects[0].materials));  // クリスタルの透けて見える割合とは別
    CHECK(objects[0].materials.text.front.alpha_mode == text3d::AlphaMode::Blend);
    CHECK(objects[0].materials.text.front.opacity == doctest::Approx(0.5f));
    const FrameCamera cam = make_frame_camera(active_camera(s), 960.0f, 540.0f, 540.0f);
    const std::vector<std::size_t> order = draw_order(objects, std::vector<text3d::Vec3>(2), cam);
    CHECK(order == std::vector<std::size_t>{1, 0});
    // 描く値は新しい項目を写す (スペキュラー・屈折の強さ・両面・しきい値)
    m->specular = 0.3f;
    m->refraction = 0.2f;
    m->double_sided = true;
    m->alpha_cutoff = 0.7f;
    const text3d::PbrMaterial p = resolve_material(*m);
    CHECK(p.specular == doctest::Approx(0.3f));
    CHECK(p.refraction == doctest::Approx(0.2f));
    CHECK(p.double_sided);
    CHECK(p.alpha_cutoff == doctest::Approx(0.7f));
}
