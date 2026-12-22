// カメラの「注視点を向ける」のオン・オフ (M2-1c。12/22)
#include <doctest.h>

#include <algorithm>
#include <vector>

#include "scene3d/animation.hpp"
#include "scene3d/camera_object.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/light.hpp"
#include "scene3d/scene_io.hpp"

using namespace scene3d;

namespace {

Scene scene_with_camera() {
    Scene s;
    Object cam = default_camera_object("c1");
    cam.transform.position = {0.0f, 0.0f, -500.0f};
    cam.camera.target = {0.0f, 0.0f, 0.0f};
    s.objects.push_back(cam);
    s.active_camera = "c1";
    return s;
}

void check_vec(text3d::Vec3 a, text3d::Vec3 b) {
    CHECK(a.x == doctest::Approx(b.x).epsilon(1e-4).scale(500.0));
    CHECK(a.y == doctest::Approx(b.y).epsilon(1e-4).scale(500.0));
    CHECK(a.z == doctest::Approx(b.z).epsilon(1e-4).scale(500.0));
}

}  // namespace

TEST_CASE("カメラの注視点: オン (初め) は注視点を向き、回転は使わない") {
    Scene s = scene_with_camera();
    Object& cam = s.objects[0];
    CHECK(cam.camera.aim);
    cam.transform.rotation = {0.0f, 90.0f, 0.0f};
    const Camera w = world_camera(s, cam);
    check_vec(w.target, {0.0f, 0.0f, 0.0f});
}

TEST_CASE("カメラの注視点: オフなら回転の向きを、注視点と同じ距離で見る") {
    Scene s = scene_with_camera();
    Object& cam = s.objects[0];
    cam.camera.aim = false;
    cam.transform.rotation = {0.0f, 0.0f, 0.0f};
    check_vec(world_camera(s, cam).target, {0.0f, 0.0f, 0.0f});  // 回転 0 は奥 (+Z)
    cam.transform.rotation = {0.0f, 90.0f, 0.0f};                  // 右 (+X) を見る
    check_vec(world_camera(s, cam).target, {500.0f, 0.0f, -500.0f});
    // 注視点を動かしても向きは変わらない (距離だけ)
    cam.camera.target = {0.0f, 0.0f, 500.0f};
    check_vec(world_camera(s, cam).target, {1000.0f, 0.0f, -500.0f});
    // 注視点が位置と同じなら距離 1000
    cam.camera.target = cam.transform.position;
    check_vec(world_camera(s, cam).target, {1000.0f, 0.0f, -500.0f});
}

TEST_CASE("カメラの注視点: オフのカメラへワールドの値を書くと回転で向く") {
    Scene s = scene_with_camera();
    Object& cam = s.objects[0];
    cam.camera.aim = false;
    Camera w = world_camera(s, cam);
    w.position = {100.0f, -200.0f, -300.0f};
    w.target = {400.0f, 0.0f, 100.0f};
    set_world_camera(s, cam, w);
    CHECK(!cam.camera.aim);
    const text3d::Vec3 fwd = light_forward(cam.transform.rotation);
    const text3d::Vec3 want = text3d::normalize(w.target - w.position);
    check_vec(fwd * 500.0f, want * 500.0f);
    check_vec(world_camera(s, cam).target, w.target);
}

TEST_CASE("カメラの注視点: 保存はオフのときだけ書き、読み直すと戻る。回転はキーを打てる") {
    Scene s = scene_with_camera();
    CHECK(write_scene_compact(s).find("\"aim\"") == std::string::npos);
    s.objects[0].camera.aim = false;
    s.objects[0].transform.rotation = {10.0f, 20.0f, 0.0f};
    Scene back;
    REQUIRE(parse_scene(write_scene_compact(s), back).ok);
    REQUIRE(back.objects.size() == 1);
    CHECK(!back.objects[0].camera.aim);
    CHECK(back.objects[0].transform.rotation.y == doctest::Approx(20.0f));

    const std::vector<std::string> props = list_properties(back);
    CHECK(std::find(props.begin(), props.end(), "c1.rotation") != props.end());
    const float r0[3] = {0.0f, 0.0f, 0.0f};
    const float r1[3] = {0.0f, 90.0f, 0.0f};
    set_key(back, "c1.rotation", 0.0, r0, 1e-6);
    set_key(back, "c1.rotation", 1.0, r1, 1e-6);
    const Scene mid = evaluate(back, 1.0);
    const std::optional<Camera> c = active_camera(mid);
    REQUIRE(c);
    check_vec(c->target, {500.0f, 0.0f, -500.0f});
}
