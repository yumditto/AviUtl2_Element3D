#include <doctest.h>

#include <cmath>

#include "scene3d/arrange.hpp"
#include "scene3d/gizmo.hpp"
#include "scene3d/object_edit.hpp"

using namespace scene3d;
using text3d::Bounds;
using text3d::Vec3;

namespace {

constexpr float kW = 960.0f, kH = 540.0f;

Body box_at(Vec3 p, float half = 50.0f) {
    Transform t;
    t.position = p;
    return {transform_matrix(t), Bounds{{-half, -half, -half}, {half, half, half}}};
}

text3d::Vec2 screen(const FrameCamera& cam, Vec3 p) {
    const text3d::ScreenPoint s = text3d::project_to_screen(cam.view_proj, p, kW, kH);
    REQUIRE(s.visible);
    return {s.x, s.y};
}

FrameCamera front_camera(Vec3 eye = {0.0f, 0.0f, -1000.0f}) {
    Camera c;
    c.position = eye;
    c.target = {0.0f, 0.0f, 0.0f};
    return make_frame_camera(&c, kW, kH, kH);
}

}  // namespace

TEST_CASE("吸着: ワールドの外接直方体と点") {
    Transform t;
    t.position = {100.0f, 0.0f, 0.0f};
    t.rotation = {0.0f, 0.0f, 90.0f};
    const Body b{transform_matrix(t), Bounds{{-50.0f, -10.0f, -5.0f}, {50.0f, 10.0f, 5.0f}}};
    const Bounds w = world_bounds(b);
    CHECK(w.min.x == doctest::Approx(90.0f));
    CHECK(w.max.x == doctest::Approx(110.0f));
    CHECK(w.min.y == doctest::Approx(-50.0f));
    CHECK(w.max.y == doctest::Approx(50.0f));
    CHECK(snap_points(b).size() == 15);
}

TEST_CASE("吸着: マウスの近くの角に、動かしている物の一番近い角を合わせる") {
    const FrameCamera cam = front_camera();
    const Body moved = box_at({-30.0f, 0.0f, 0.0f});
    const Body other = box_at({200.0f, 0.0f, 0.0f});
    const Body others[] = {other};
    // 相手の左上手前の角 (150, -50, -50) の近くにマウス
    const Vec3 corner{150.0f, -50.0f, -50.0f};
    const text3d::Vec2 m = screen(cam, corner);
    const SnapResult r = snap_to_bodies(moved, others, cam, kW, kH, {m.x + 3.0f, m.y - 2.0f}, 12.0f, {-30.0f, 0.0f, 0.0f});
    REQUIRE(r.kind == SnapKind::Point);
    CHECK(r.at.x == doctest::Approx(corner.x));
    // 動かしている物の右上手前の角 (20, -50, -50) が合う
    CHECK(r.offset.x == doctest::Approx(130.0f));
    CHECK(r.offset.y == doctest::Approx(0.0f));
    CHECK(r.offset.z == doctest::Approx(0.0f));

    // 軸 (Y) で動かしているときは、その向きにしか動かさない
    const Vec3 ay{0.0f, 1.0f, 0.0f};
    const SnapResult ry = snap_to_bodies(moved, others, cam, kW, kH, m, 12.0f, {}, &ay);
    REQUIRE(ry.kind == SnapKind::Point);
    CHECK(ry.offset.x == doctest::Approx(0.0f));
    CHECK(ry.offset.z == doctest::Approx(0.0f));

    // 遠ければ吸い付かない (面も無い所)
    CHECK(snap_to_bodies(moved, others, cam, kW, kH, {5.0f, 5.0f}, 12.0f, {}).kind == SnapKind::None);
}

TEST_CASE("吸着: 面の上に接するように置く") {
    // 斜め上から見下ろす。相手は大きな板 (上の面 y = -10。y は下向きなので上の面は min.y)
    const FrameCamera cam = front_camera({0.0f, -800.0f, -800.0f});
    Transform ft;
    const Body floor{transform_matrix(ft), Bounds{{-400.0f, -10.0f, -400.0f}, {400.0f, 10.0f, 400.0f}}};
    const Body others[] = {floor};
    const Body moved = box_at({0.0f, -300.0f, 0.0f}, 30.0f);
    // 床の上の点 (100, -10, 50) を指す (点からは離れた所)
    const Vec3 on{100.0f, -10.0f, 50.0f};
    const text3d::Vec2 m = screen(cam, on);
    const SnapResult r = snap_to_bodies(moved, others, cam, kW, kH, m, 4.0f, {0.0f, -300.0f, 0.0f});
    REQUIRE(r.kind == SnapKind::Face);
    CHECK(r.normal.y == doctest::Approx(-1.0f));
    // 置いた後: 箱の底 (max.y = 中心 + 30) が床の上の面 (-10) に、中心は指した所の上
    const Vec3 c = Vec3{0.0f, -300.0f, 0.0f} + r.offset;
    CHECK(c.y + 30.0f == doctest::Approx(-10.0f).epsilon(0.001));
    CHECK(c.x == doctest::Approx(on.x).epsilon(0.01));
    CHECK(c.z == doctest::Approx(on.z).epsilon(0.01));

    // Y の軸で動かす: 横には動かさずに面に付ける
    const Vec3 ay{0.0f, 1.0f, 0.0f};
    const SnapResult ry = snap_to_bodies(moved, others, cam, kW, kH, m, 4.0f, {}, &ay);
    REQUIRE(ry.kind == SnapKind::Face);
    CHECK(ry.offset.x == doctest::Approx(0.0f));
    CHECK(-300.0f + ry.offset.y + 30.0f == doctest::Approx(-10.0f).epsilon(0.001));
    // X の軸 (面と平行) では付かない
    const Vec3 ax{1.0f, 0.0f, 0.0f};
    CHECK(snap_to_bodies(moved, others, cam, kW, kH, m, 4.0f, {}, &ax).kind == SnapKind::None);
}

TEST_CASE("整列: 最小・中央・最大と基準") {
    const Bounds boxes[] = {Bounds{{0.0f, 0.0f, 0.0f}, {10.0f, 10.0f, 10.0f}},
                            Bounds{{50.0f, 0.0f, 0.0f}, {70.0f, 10.0f, 10.0f}},
                            Bounds{{-30.0f, 0.0f, 0.0f}, {-20.0f, 10.0f, 10.0f}}};
    std::vector<float> o = align_offsets(boxes, 0, AlignEdge::Min);
    CHECK(o[0] == doctest::Approx(-30.0f));
    CHECK(o[1] == doctest::Approx(-80.0f));
    CHECK(o[2] == doctest::Approx(0.0f));
    o = align_offsets(boxes, 0, AlignEdge::Max);
    CHECK(o[0] == doctest::Approx(60.0f));
    CHECK(o[1] == doctest::Approx(0.0f));
    o = align_offsets(boxes, 0, AlignEdge::Center);  // 全体の範囲 -30〜70 の中央 20
    CHECK(o[0] == doctest::Approx(15.0f));
    CHECK(o[1] == doctest::Approx(-40.0f));
    CHECK(o[2] == doctest::Approx(45.0f));
    o = align_offsets(boxes, 0, AlignEdge::Center, std::size_t{1});  // 2 つ目の中央 60
    CHECK(o[0] == doctest::Approx(55.0f));
    CHECK(o[1] == doctest::Approx(0.0f));
    o = align_offsets(boxes, 1, AlignEdge::Min);  // Y は同じなので動かない
    for (float v : o) CHECK(v == doctest::Approx(0.0f));
}

TEST_CASE("整列: 等間隔 (中心・隙間)。両端は動かさない") {
    // 並びは 0 (中心 5)、2 (中心 32)、1 (中心 100)、3 (中心 200)
    const Bounds boxes[] = {Bounds{{0.0f, 0.0f, 0.0f}, {10.0f, 1.0f, 1.0f}},
                            Bounds{{90.0f, 0.0f, 0.0f}, {110.0f, 1.0f, 1.0f}},
                            Bounds{{30.0f, 0.0f, 0.0f}, {34.0f, 1.0f, 1.0f}},
                            Bounds{{190.0f, 0.0f, 0.0f}, {210.0f, 1.0f, 1.0f}}};
    std::vector<float> o = distribute_offsets(boxes, 0, Spacing::Centers);
    CHECK(o[0] == doctest::Approx(0.0f));
    CHECK(o[3] == doctest::Approx(0.0f));
    CHECK(32.0f + o[2] == doctest::Approx(70.0f));   // 5 + 195 × 1/3
    CHECK(100.0f + o[1] == doctest::Approx(135.0f));  // 5 + 195 × 2/3
    o = distribute_offsets(boxes, 0, Spacing::Gaps);
    // 外側 0〜210、大きさの合計 10 + 20 + 4 + 20 = 54 → 隙間 (210 - 54) / 3 = 52
    CHECK(30.0f + o[2] == doctest::Approx(62.0f));
    CHECK(90.0f + o[1] == doctest::Approx(118.0f));
    CHECK(110.0f + o[1] + 52.0f == doctest::Approx(190.0f));
    // 2 つ以下は動かさない
    CHECK(distribute_offsets(std::span<const Bounds>(boxes, 2), 0, Spacing::Centers)[1] == 0.0f);
}
