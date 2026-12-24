// 被写界深度のピントとぼけの大きさ (M2-25b。docs/m2-dof.md)
#include <doctest.h>

#include <cmath>

#include "scene3d/animation.hpp"
#include "scene3d/camera_object.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"

using namespace scene3d;

namespace {

Scene stage() { return make_default_stage(Settings{}); }

std::string add_box(Scene& s, Vec3 position, const std::string& parent = "") {
    Object o;
    o.id = make_unique_id(s, "o");
    o.type = ObjectType::Shape;
    o.parent = parent;
    o.transform.position = position;
    s.objects.push_back(o);
    return o.id;
}

CameraProps& props(Scene& s) { return active_camera_object(s)->camera; }
float focus(const Scene& s) { return active_camera(s)->focus_depth; }

}  // namespace

TEST_CASE("ピントの相手: 注視点・距離・オブジェクト") {
    Scene s = stage();  // カメラは z = -1000 から原点を見る
    CHECK_FALSE(props(s).dof);
    CHECK(props(s).focus_target == FocusTarget::LookAt);
    CHECK(focus(s) == doctest::Approx(1000.0f));

    props(s).focus_target = FocusTarget::Distance;
    props(s).focus = 640.0f;
    CHECK(focus(s) == doctest::Approx(640.0f));
    props(s).focus = 0.0f;  // 0 は注視点 (前の版の決まり)
    CHECK(focus(s) == doctest::Approx(1000.0f));

    const std::string group = add_box(s, {0.0f, 0.0f, 200.0f});
    const std::string box = add_box(s, {300.0f, 0.0f, 100.0f}, group);  // ワールドで z = 300
    props(s).focus_target = FocusTarget::Object;
    props(s).focus_object = box;
    CHECK(focus(s) == doctest::Approx(1300.0f));  // 視線に沿った奥行き (横のずれは入らない)
    props(s).focus_offset = -50.0f;
    CHECK(focus(s) == doctest::Approx(1250.0f));
    props(s).focus_offset = 0.0f;
    CHECK(make_frame_camera(active_camera(s), 1920.0f, 1080.0f, 1080.0f).focus_distance == doctest::Approx(1300.0f));

    // 無い・カメラの後ろにあるオブジェクトは注視点
    props(s).focus_object = "gone";
    CHECK(focus(s) == doctest::Approx(1000.0f));
    props(s).focus_object = add_box(s, {0.0f, 0.0f, -5000.0f});
    CHECK(focus(s) == doctest::Approx(1000.0f));
}

TEST_CASE("ピントの相手: 動くオブジェクトと動くカメラを追いかける") {
    Scene s = stage();
    const std::string box = add_box(s, {0.0f, 0.0f, 0.0f});
    props(s).focus_target = FocusTarget::Object;
    props(s).focus_object = box;
    s.animation.push_back(Track{box + ".position", {Key{0.0, {0.0f, 0.0f, 0.0f}, Ease::Linear, {}, {}},
                                                    Key{2.0, {0.0f, 0.0f, 800.0f}, Ease::Linear, {}, {}}}});
    CHECK(focus(evaluate(s, 0.0)) == doctest::Approx(1000.0f));
    CHECK(focus(evaluate(s, 1.0)) == doctest::Approx(1400.0f));
    CHECK(focus(evaluate(s, 2.0)) == doctest::Approx(1800.0f));
}

TEST_CASE("ピント送り: 0% で元の相手、100% で送り先に合う") {
    Scene s = stage();
    CameraProps& c = props(s);
    const std::string a = add_box(s, {0.0f, 0.0f, -500.0f}), b = add_box(s, {0.0f, 0.0f, 1000.0f});  // 500 と 2000
    CameraProps& p = props(s);
    (void)c;
    p.focus_target = FocusTarget::Object;
    p.focus_object = a;
    p.pull = 100.0f;
    CHECK(focus(s) == doctest::Approx(500.0f));  // 送り先が「なし」なら動かない
    p.pull_target = FocusTarget::Object;
    p.pull_object = b;
    CHECK(focus(s) == doctest::Approx(2000.0f));
    p.pull = 0.0f;
    CHECK(focus(s) == doctest::Approx(500.0f));
    p.pull = 50.0f;
    CHECK(focus(s) == doctest::Approx(800.0f));  // 1 ÷ 奥行き の真ん中
    p.pull = 140.0f;
    CHECK(focus(s) == doctest::Approx(2000.0f));  // 行き過ぎるイージングでも送り先で止まる
    p.pull_target = FocusTarget::Distance;
    p.pull_focus = 1500.0f;
    CHECK(focus(s) == doctest::Approx(1500.0f));

    // キーで送る
    s.animation.push_back(Track{active_camera_object(s)->id + ".pull", {Key{0.0, {0.0f}, Ease::Linear, {}, {}}, Key{1.0, {100.0f}, Ease::Linear, {}, {}}}});
    CHECK(focus(evaluate(s, 0.0)) == doctest::Approx(500.0f));
    CHECK(focus(evaluate(s, 1.0)) == doctest::Approx(1500.0f));
}

TEST_CASE("焦点距離と画角") {
    const float aspect = 16.0f / 9.0f;
    // 横 36 mm: 50 mm の横の画角は 39.6 度 (After Effects の 50 mm と同じ)
    const float fov = fov_from_focal_length(50.0f, aspect);
    const float half_w = std::tan(fov * 0.5f * 3.14159265f / 180.0f) * aspect;
    CHECK(2.0f * std::atan(half_w) * 180.0f / 3.14159265f == doctest::Approx(39.6f).epsilon(0.002));
    for (const float mm : {15.0f, 35.0f, 50.0f, 200.0f}) CHECK(focal_length_mm(fov_from_focal_length(mm, aspect), aspect) == doctest::Approx(mm).epsilon(1e-3));
}

TEST_CASE("ぼけの大きさ: レンズの値") {
    const float aspect = 1920.0f / 1080.0f;
    Camera c;
    static_cast<DofProps&>(c) = new_camera_dof();
    c.fov = fov_from_focal_length(50.0f, aspect);
    CHECK_FALSE(text3d::dof_enabled(camera_dof_params(c, 1920.0f, 1080.0f, 1.0f)));  // 初めはオフ
    c.dof = true;
    c.f_stop = 5.6f;
    c.focus_range = 0.0f;
    const float zoom = 50.0f / 36.0f * 1920.0f;  // 焦点距離 (px)。ピントがここなら、無限に遠い所の半径 = レンズの半径
    const text3d::DofParams p = camera_dof_params(c, 1920.0f, 1080.0f, 1.0f);
    // After Effects の 50 mm F5.6 の絞りは直径 25.3 px
    CHECK(text3d::dof_empty_radius(zoom, p) == doctest::Approx(25.3f * 0.5f).epsilon(0.002));
    // F 値が半分なら 2 倍、焦点距離が 2 倍で画角も合わせると、同じ所のぼけは 4 倍
    c.f_stop = 2.8f;
    CHECK(text3d::dof_coc(1500.0f, 1000.0f, camera_dof_params(c, 1920.0f, 1080.0f, 1.0f)) == doctest::Approx(2.0f * text3d::dof_coc(1500.0f, 1000.0f, p)));
    c.f_stop = 5.6f;
    c.fov = fov_from_focal_length(100.0f, aspect);
    CHECK(text3d::dof_coc(1200.0f, 1000.0f, camera_dof_params(c, 1920.0f, 1080.0f, 1.0f)) ==
          doctest::Approx(4.0f * text3d::dof_coc(1200.0f, 1000.0f, p)).epsilon(1e-3));
    // エディタの小さな表示では、同じ割合で縮む
    const text3d::DofParams half = camera_dof_params(c, 1920.0f, 1080.0f, 0.5f), full = camera_dof_params(c, 1920.0f, 1080.0f, 1.0f);
    CHECK(text3d::dof_coc(1200.0f, 1000.0f, half) == doctest::Approx(0.5f * text3d::dof_coc(1200.0f, 1000.0f, full)));
    CHECK(text3d::dof_max_radius(half) == doctest::Approx(0.5f * text3d::dof_max_radius(full)));
    // 上限と手前のぼけ
    c.f_stop = 0.5f;
    c.blur_max = 30.0f;
    CHECK(text3d::dof_coc(50000.0f, 1000.0f, camera_dof_params(c, 1920.0f, 1080.0f, 1.0f)) == doctest::Approx(30.0f));
    CHECK(text3d::dof_coc(100.0f, 1000.0f, camera_dof_params(c, 1920.0f, 1080.0f, 1.0f)) == doctest::Approx(30.0f));
    c.blur_near = 0.0f;
    CHECK(text3d::dof_coc(100.0f, 1000.0f, camera_dof_params(c, 1920.0f, 1080.0f, 1.0f)) == 0.0f);
    CHECK(text3d::dof_coc(50000.0f, 1000.0f, camera_dof_params(c, 1920.0f, 1080.0f, 1.0f)) == doctest::Approx(30.0f));
}

TEST_CASE("ぼけの形: 描く値とキー") {
    Scene s = stage();
    CameraProps& c = props(s);
    c.dof = true;
    c.blades = 5;
    c.blade_rotation = 30.0f;
    c.bokeh_rim = 80.0f;
    text3d::DofParams p = camera_dof_params(*active_camera(s), 1920.0f, 1080.0f, 1.0f);
    CHECK(p.shape.blades == 0);  // 円のときは羽根の値を使わない
    CHECK(p.shape.rim == doctest::Approx(0.8f));
    c.aperture_shape = ApertureShape::Polygon;
    c.blade_round = 25.0f;
    c.bokeh_aspect = 0.5f;
    p = camera_dof_params(*active_camera(s), 1920.0f, 1080.0f, 1.0f);
    CHECK(p.shape.blades == 5);
    CHECK(p.shape.rotation_deg == doctest::Approx(30.0f));
    CHECK(p.shape.roundness == doctest::Approx(0.25f));
    CHECK(p.shape.aspect == doctest::Approx(0.5f));
    const std::string id = active_camera_object(s)->id;
    for (const char* name : {".blade_rotation", ".blade_round", ".bokeh_aspect", ".bokeh_rim"}) {
        s.animation.push_back(Track{id + name, {Key{0.0, {10.0f}, Ease::Linear, {}, {}}, Key{1.0, {20.0f}, Ease::Linear, {}, {}}}});
    }
    CHECK(validate(s).empty());
    Scene now = evaluate(s, 0.5);
    CHECK(props(now).blade_rotation == doctest::Approx(15.0f));
    CHECK(props(now).bokeh_rim == doctest::Approx(15.0f));
}

TEST_CASE("被写界深度の保存と読み込み") {
    Scene s = stage();
    const std::string box = add_box(s, {0.0f, 0.0f, 0.0f});
    CameraProps& c = props(s);
    c.dof = true;
    c.focus_target = FocusTarget::Object;
    c.focus_object = box;
    c.focus_offset = -12.0f;
    c.pull_target = FocusTarget::Distance;
    c.pull_focus = 1234.0f;
    c.pull_object = box;
    c.pull = 25.0f;
    c.blur_mode = BlurMode::Lens;
    c.f_stop = 1.4f;
    c.blur_max = 60.0f;
    c.blur_near = 40.0f;
    c.aperture_shape = ApertureShape::Polygon;
    c.blades = 8;
    c.blade_rotation = 15.0f;
    c.blade_round = 30.0f;
    c.bokeh_aspect = 0.6f;
    c.bokeh_rim = -50.0f;
    s.render.preview.dof = DofQuality::Light;
    s.render.final.dof = DofQuality::High;
    s.render.final.dof_views = 61;
    CHECK(write_scene(s).find("ray_passes") == std::string::npos);  // 使わなければ書かない
    CHECK(write_scene(s).find("\"crystal\"") == std::string::npos);
    CHECK(write_scene(s).find("\"reflection\":\"") == std::string::npos);
    s.render.final.ray_passes = 64;  // レイトレーシング (M2-34)
    s.render.preview.crystal = CrystalQuality::Standard;  // クリスタルの中を通る光 (M2-35)
    s.render.final.crystal = CrystalQuality::High;
    s.render.preview.reflection = ReflectionQuality::High;  // 映り込み (M2-39)
    s.render.final.reflection = ReflectionQuality::Standard;
    Scene back;
    REQUIRE(parse_scene(write_scene(s), back).ok);
    const CameraProps& b = props(back);
    CHECK(b.dof);
    CHECK((b.focus_target == FocusTarget::Object));
    CHECK((b.focus_object == box));
    CHECK(b.focus_offset == doctest::Approx(-12.0f));
    CHECK((b.pull_target == FocusTarget::Distance));
    CHECK(b.pull_focus == doctest::Approx(1234.0f));
    CHECK((b.pull_object == box));
    CHECK(b.pull == doctest::Approx(25.0f));
    CHECK((b.blur_mode == BlurMode::Lens));
    CHECK(b.f_stop == doctest::Approx(1.4f));
    CHECK(b.blur_max == doctest::Approx(60.0f));
    CHECK(b.blur_near == doctest::Approx(40.0f));
    CHECK((b.aperture_shape == ApertureShape::Polygon));
    CHECK(b.blades == 8);
    CHECK(b.blade_rotation == doctest::Approx(15.0f));
    CHECK(b.blade_round == doctest::Approx(30.0f));
    CHECK(b.bokeh_aspect == doctest::Approx(0.6f));
    CHECK(b.bokeh_rim == doctest::Approx(-50.0f));
    CHECK((back.render.preview.dof == DofQuality::Light));
    CHECK((back.render.final.dof == DofQuality::High));
    CHECK(back.render.preview.dof_views == 37);
    CHECK(back.render.final.dof_views == 61);
    CHECK(back.render.preview.ray_passes == 0);
    CHECK(back.render.final.ray_passes == 64);
    CHECK((back.render.preview.crystal == CrystalQuality::Standard));
    CHECK((back.render.final.crystal == CrystalQuality::High));
    CHECK((back.render.preview.reflection == ReflectionQuality::High));
    CHECK((back.render.final.reflection == ReflectionQuality::Standard));
    c.dof = false;
    REQUIRE(parse_scene(write_scene(s), back).ok);
    CHECK_FALSE(props(back).dof);
}

TEST_CASE("カメラとピントの相手を一緒に複製すると、写した方に合わせる") {
    Scene s = stage();
    const std::string box = add_box(s, {0.0f, 0.0f, 300.0f}), other = add_box(s, {0.0f, 0.0f, 0.0f});
    CameraProps& c = props(s);
    c.focus_target = FocusTarget::Object;
    c.focus_object = box;
    c.pull_object = other;
    const std::string cam = active_camera_object(s)->id;
    const std::vector<std::string> copies = paste_objects(s, copy_objects(s, std::vector<std::string>{cam, box}));
    REQUIRE(copies.size() == 2);
    const Object* a = find_object(s, copies[0]);
    const Object* b = find_object(s, copies[1]);
    const Object* camera = a->type == ObjectType::Camera ? a : b;
    CHECK((camera->camera.focus_object == (a == camera ? b->id : a->id)));
    CHECK((camera->camera.pull_object == other));  // 一緒に写していない物はそのまま
}

TEST_CASE("前の版のシーンデータの被写界深度は、同じ見た目で読む") {
    const auto load = [](const char* camera, const char* animation) {
        const std::string text = std::string(R"({"format": 7, "objects": [{"id": "c1", "type": "camera", "transform": {"position": [0, 0, -1000]}, "camera": )") +
                                 camera + "}], \"active_camera\": \"c1\", \"animation\": [" + animation + "]}";
        Scene s;
        REQUIRE(parse_scene(text, s).ok);
        return s;
    };
    Scene s = load(R"({"target": [0, 0, 0], "fov": 40, "focus": 0, "aperture": 14, "focus_range": 40, "focus_falloff": 300})", "");
    CHECK(props(s).dof);
    CHECK((props(s).blur_mode == BlurMode::Amount));
    CHECK((props(s).focus_target == FocusTarget::LookAt));  // 距離 0 = 注視点
    const text3d::DofParams p = camera_dof_params(*active_camera(s), 1920.0f, 1080.0f, 1.0f);
    CHECK(text3d::dof_coc(1170.0f, focus(s), p) == doctest::Approx(7.0f));  // 端 (1020) から 150 で半分
    CHECK(text3d::dof_coc(830.0f, focus(s), p) == doctest::Approx(7.0f));
    CHECK(text3d::dof_empty_radius(focus(s), p) == doctest::Approx(14.0f));

    s = load(R"({"target": [0, 0, 0], "fov": 40, "focus": 700, "aperture": 14})", "");
    CHECK((props(s).focus_target == FocusTarget::Distance));
    CHECK(focus(s) == doctest::Approx(700.0f));
    // ぼけの強さ 0 = 被写界深度なし。新しいカメラと同じ初めの値にする (キーで動くならそのまま)
    s = load(R"({"target": [0, 0, 0], "fov": 40, "focus": 0, "aperture": 0})", "");
    CHECK_FALSE(props(s).dof);
    CHECK((props(s).blur_mode == BlurMode::Lens));
    s = load(R"({"target": [0, 0, 0], "fov": 40, "focus": 0, "aperture": 0})", R"({"target": "c1.aperture", "keys": [{"t": 0, "v": 0}, {"t": 1, "v": 20}]})");
    CHECK(props(s).dof);
    CHECK((props(s).blur_mode == BlurMode::Amount));
    // 今の版で「ぼけの強さ」0 のまま保存しても、設定は変えない
    props(s).aperture = 0.0f;
    s.animation.clear();
    Scene again;
    REQUIRE(parse_scene(write_scene(s), again).ok);
    CHECK(props(again).dof);
    CHECK((props(again).blur_mode == BlurMode::Amount));
    // 距離にキーがあれば、今の値が 0 でも距離のまま (キーが効かなくならないように)
    s = load(R"({"target": [0, 0, 0], "fov": 40, "focus": 0, "aperture": 14})", R"({"target": "c1.focus", "keys": [{"t": 0, "v": 0}, {"t": 1, "v": 600}]})");
    CHECK((props(s).focus_target == FocusTarget::Distance));
    CHECK(focus(evaluate(s, 1.0)) == doctest::Approx(600.0f));
}
