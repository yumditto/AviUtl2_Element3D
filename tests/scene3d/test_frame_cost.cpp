// S4-8 ドラッグ中の重さ: 1 フレームの処理を軽くした所が、今までと同じ結果になるか
#include <doctest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/light.hpp"
#include "scene3d/model.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"
#include "text3d/text_mesh.hpp"

using namespace scene3d;

namespace {

// オブジェクト・質感・カメラ・ライト・文字アニメ・グループのあるシーン
Scene busy_scene() {
    Scene s = make_default_stage(Settings{});
    s.objects.push_back(default_camera_object("cam2"));
    std::vector<std::string> ids;
    for (int i = 0; i < 6; ++i) ids.push_back(add_shape(s, static_cast<BasicShapeKind>(i)));
    add_light(s, LightType::Spot);
    group_objects(s, std::vector<std::string>{ids[0], ids[1]}, {0.0f, 0.0f, 0.0f}, 0.0);
    s.text_animators.push_back(make_text_animator(TextAnimKind::Entrance, "textanim1"));
    return s;
}

// どのプロパティにも、元の値から少し動くキーを 2 つ打つ (成分ごとに違う値)
void key_everything(Scene& s) {
    int n = 0;
    for (const std::string& target : list_properties(s)) {
        const std::vector<float> now = read_property(s, target);
        if (now.empty()) continue;
        std::vector<float> to = now;
        for (std::size_t i = 0; i < to.size(); ++i) to[i] += 1.0f + static_cast<float>((static_cast<std::size_t>(n) + i) % 7);
        ++n;
        s.animation.push_back(Track{target, {Key{0.0, now}, Key{2.0, to}}});
    }
}

}  // namespace

TEST_CASE("重さ: id の表で探しても、順に調べたときと同じプロパティに書く") {
    Scene base = busy_scene();
    key_everything(base);
    REQUIRE(base.animation.size() > 20);  // 表を使う数
    const Scene all = evaluate(base, 1.0);
    for (const Track& t : base.animation) {
        // 1 本だけなら順に調べる (今までの探し方)
        Scene one = base;
        one.animation = {t};
        const Scene ref = evaluate(one, 1.0);
        CHECK_MESSAGE(read_property(all, t.target) == read_property(ref, t.target), t.target);
    }
}

TEST_CASE("重さ: 同じ id のオブジェクトが 2 つあれば、先のものに書く (順に調べるときと同じ)") {
    Scene base = busy_scene();
    Object dup = default_camera_object(base.objects.back().id);  // 前のオブジェクトと同じ id のカメラ (壊れたファイル)
    dup.transform.position = {0.0f, 0.0f, -500.0f};
    base.objects.push_back(dup);
    for (int i = 0; i < 6; ++i) {
        base.animation.push_back(Track{dup.id + ".position", {Key{0.0, {1.0f, 2.0f, 3.0f + static_cast<float>(i)}}}});
    }
    const Scene s = evaluate(base, 0.0);
    CHECK(s.objects[s.objects.size() - 2].transform.position.z == doctest::Approx(8.0f));
    CHECK(s.objects.back().transform.position.z == doctest::Approx(-500.0f));
}

TEST_CASE("重さ: 描くための evaluate はキーを写さないだけで、ほかは同じ") {
    Scene base = busy_scene();
    key_everything(base);
    base.controls.push_back(Control{"ctl1", "c", 10.0f, 0.0f, 100.0f, {ControlBinding{base.objects[2].id + ".rotation", 2, 2.0f, 0.0f}}});
    const float ctl[] = {30.0f};
    Scene full = evaluate(base, 0.7, ctl);
    const Scene frame = evaluate_frame(base, 0.7, ctl);
    CHECK(frame.animation.empty());
    CHECK_FALSE(full.animation.empty());
    full.animation.clear();
    CHECK(write_scene_compact(frame) == write_scene_compact(full));
    // キーを除いた写しも、キーのほかは同じ
    Scene copy = copy_without_animation(base);
    CHECK(copy.animation.empty());
    copy.animation = base.animation;
    CHECK(write_scene_compact(copy) == write_scene_compact(base));
    CHECK(copy.next_id == base.next_id);
}

TEST_CASE("重さ: 描くオブジェクトの行列・質感・見えるかは、id の表でも 1 つずつ探したときと同じ") {
    Scene s = busy_scene();
    s.objects[3].visible = false;
    for (Object& o : s.objects) o.transform.position = {static_cast<float>(o.id.size()) * 10.0f, 5.0f, 0.0f};
    const SceneIds ids(s);
    const std::vector<FrameObject> fos = frame_objects(s);
    REQUIRE_FALSE(fos.empty());
    std::size_t visible = 0;
    for (const Object& o : s.objects) {
        CHECK(is_visible(s, o, &ids) == is_visible(s, o));
        const text3d::Mat4 a = world_matrix(s, o, &ids), b = world_matrix(s, o);
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) CHECK(a.m[r][c] == b.m[r][c]);
        }
        const text3d::MeshMaterials ma = object_materials(s, o, &ids), mb = object_materials(s, o);
        CHECK(ma.text.front.base_color.x == mb.text.front.base_color.x);
        CHECK(ma.text.side.roughness == mb.text.side.roughness);
        if (has_shape(o) && is_visible(s, o)) ++visible;
    }
    CHECK(fos.size() == visible);
    CHECK(ids.object("nothing") == SceneIds::npos);
    CHECK(find_object(s, s.objects[2].id, &ids) == &s.objects[2]);
}

TEST_CASE("重さ: 形の作り置きは、消えたオブジェクトの分だけ捨てる") {
    class NoGlyphs : public GlyphSourceFactory {
    public:
        std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
    } glyphs;
    Scene s = busy_scene();
    ShapeBuilder b;
    for (const Object& o : s.objects) b.get(o, ShapeQuality::Final, glyphs);
    const int built = b.built;
    CHECK(built == 6);
    for (const Object& o : s.objects) {
        if (o.type == ObjectType::Shape) {
            remove_object(s, o.id);
            break;
        }
    }
    b.prune(s);
    for (const Object& o : s.objects) b.get(o, ShapeQuality::Final, glyphs);
    CHECK(b.built == built);  // 残ったものは作り直さない
    // 値を変えたら作り直す (前回の値と比べる近道でも)
    for (Object& o : s.objects) {
        if (o.type != ObjectType::Shape) continue;
        o.shape.size.x += 1.0f;
        b.get(o, ShapeQuality::Final, glyphs);
        break;
    }
    CHECK(b.built == built + 1);
}
