#include <doctest.h>

#include <cmath>

#include "camera_helpers.hpp"
#include "scene3d/gizmo.hpp"
#include "scene3d/object_edit.hpp"

using namespace scene3d;

namespace {

constexpr float kW = 960.0f, kH = 540.0f;

text3d::Vec2 screen(const FrameCamera& cam, text3d::Vec3 p) {
    const text3d::ScreenPoint s = text3d::project_to_screen(cam.view_proj, p, kW, kH);
    REQUIRE(s.visible);
    return {s.x, s.y};
}

text3d::Vec3 world_origin(const Scene& s, const Object& o) {
    const text3d::Mat4 m = world_matrix(s, o);
    const text3d::Vec4 c = m * text3d::Vec4{o.transform.pivot.x, o.transform.pivot.y, o.transform.pivot.z, 1.0f};
    return {c.x, c.y, c.z};
}

Scene one_box(text3d::Vec3 eye = {0.0f, 0.0f, -1000.0f}) {
    Scene s = make_default_stage(Settings{});
    s.objects[0].transform.position = eye;  // カメラ (c1)
    add_shape(s, BasicShapeKind::Box);
    test::cameras_last(s);
    return s;
}

}  // namespace

TEST_CASE("ピボット: 回転・拡大の中心。置き場所を変えずにピボットを動かせる") {
    Transform t;
    t.position = {100.0f, 0.0f, 0.0f};
    t.rotation = {0.0f, 0.0f, 90.0f};
    t.scale = {2.0f, 2.0f, 2.0f};
    t.pivot = {50.0f, 0.0f, 0.0f};
    // ピボットの点は position に来る
    const text3d::Vec4 p = transform_matrix(t) * text3d::Vec4{50.0f, 0.0f, 0.0f, 1.0f};
    CHECK(p.x == doctest::Approx(100.0f));
    CHECK(p.y == doctest::Approx(0.0f).epsilon(1e-4));
    // ピボットを動かしても、形の点の場所は変わらない
    const text3d::Vec4 before = transform_matrix(t) * text3d::Vec4{-30.0f, 20.0f, 5.0f, 1.0f};
    move_pivot_keep_place(t, {0.0f, 10.0f, 0.0f});
    const text3d::Vec4 after = transform_matrix(t) * text3d::Vec4{-30.0f, 20.0f, 5.0f, 1.0f};
    CHECK(after.x == doctest::Approx(before.x));
    CHECK(after.y == doctest::Approx(before.y));
    CHECK(after.z == doctest::Approx(before.z));
}

TEST_CASE("ギズモ: 移動の軸・真ん中は、マウスの下へ原点を動かす") {
    Scene s = one_box();
    const FrameCamera cam = make_frame_camera(active_camera(s), kW, kH, kH);
    Object& o = s.objects[0];
    const GizmoFrame g = make_gizmo(s, o, GizmoMode::Move, cam, kW, kH, 80.0f);
    REQUIRE(g.visible);
    CHECK(g.origin.x == doctest::Approx(kW * 0.5f));
    // 軸の先は 80px 先
    CHECK(g.tips[0].x - g.origin.x == doctest::Approx(80.0f).epsilon(0.01));
    CHECK(hit_gizmo(g, GizmoMode::Move, g.tips[0], 6.0f, 6.0f) == GizmoHandle::X);
    CHECK(hit_gizmo(g, GizmoMode::Move, g.tips[1], 6.0f, 6.0f) == GizmoHandle::Y);
    CHECK(hit_gizmo(g, GizmoMode::Move, g.origin, 6.0f, 6.0f) == GizmoHandle::All);
    CHECK(hit_gizmo(g, GizmoMode::Move, {10.0f, 10.0f}, 6.0f, 6.0f) == GizmoHandle::None);

    GizmoDrag d = begin_gizmo_drag(s, o, GizmoMode::Move, GizmoHandle::X, g, g.origin);
    const text3d::Vec2 to{g.origin.x + 120.0f, g.origin.y + 30.0f};  // 縦のずれは X 軸では無視
    o.transform = drag_gizmo(d, cam, kW, kH, to, GizmoSnap{});
    CHECK(o.transform.position.y == doctest::Approx(0.0f));
    CHECK(screen(cam, world_origin(s, o)).x == doctest::Approx(to.x).epsilon(0.001));
    // スナップ: 10 の倍数
    GizmoSnap snap;
    snap.on = true;
    o.transform = drag_gizmo(d, cam, kW, kH, to, snap);
    CHECK(std::fmod(std::abs(o.transform.position.x), 10.0f) == doctest::Approx(0.0f));

    // 真ん中: 画面に平行に動かす
    o.transform = d.start;
    GizmoDrag all = begin_gizmo_drag(s, o, GizmoMode::Move, GizmoHandle::All, g, g.origin);
    const text3d::Vec2 to2{g.origin.x - 50.0f, g.origin.y + 70.0f};
    o.transform = drag_gizmo(all, cam, kW, kH, to2, GizmoSnap{});
    const text3d::Vec2 at = screen(cam, world_origin(s, o));
    CHECK(at.x == doctest::Approx(to2.x).epsilon(0.001));
    CHECK(at.y == doctest::Approx(to2.y).epsilon(0.001));
    CHECK(o.transform.position.z == doctest::Approx(0.0f).epsilon(0.001));
}

TEST_CASE("ギズモ: 親があるときは、ワールドで動かした量を親の座標に直す") {
    Scene s = one_box();
    add_shape(s, BasicShapeKind::Sphere);
    test::cameras_last(s);
    Object& parent = s.objects[0];
    parent.transform.rotation = {0.0f, 0.0f, 90.0f};
    parent.transform.scale = {2.0f, 2.0f, 2.0f};
    Object& child = s.objects[1];
    child.parent = parent.id;
    const FrameCamera cam = make_frame_camera(active_camera(s), kW, kH, kH);
    const GizmoFrame g = make_gizmo(s, child, GizmoMode::Move, cam, kW, kH, 80.0f);
    const text3d::Vec3 before = world_origin(s, child);
    GizmoDrag d = begin_gizmo_drag(s, child, GizmoMode::Move, GizmoHandle::X, g, g.origin);
    child.transform = drag_gizmo(d, cam, kW, kH, {g.origin.x + 100.0f, g.origin.y}, GizmoSnap{});
    const text3d::Vec3 after = world_origin(s, child);
    CHECK(after.x > before.x + 10.0f);  // ワールドの X へ動く
    CHECK(after.y == doctest::Approx(before.y).epsilon(0.001));
    CHECK(child.transform.position.y < -1.0f);  // 親は Z で 90 度回っているので、親の座標では -Y
}

TEST_CASE("ギズモ: 回転はマウスで回した角度だけ回す (向きも合う)") {
    // Z: 正面から見る
    {
        Scene s = one_box();
        const FrameCamera cam = make_frame_camera(active_camera(s), kW, kH, kH);
        Object& o = s.objects[0];
        const GizmoFrame g = make_gizmo(s, o, GizmoMode::Rotate, cam, kW, kH, 80.0f);
        REQUIRE(g.rings[2].size() > 8);
        const text3d::Vec2 ring_point = g.rings[2][0];
        CHECK(hit_gizmo(g, GizmoMode::Rotate, ring_point, 6.0f, 6.0f) == GizmoHandle::Z);
        const text3d::Vec3 p0{200.0f, 0.0f, 0.0f};
        const text3d::Vec3 p1 = text3d::rotation_z(30.0f) * p0;
        GizmoDrag d = begin_gizmo_drag(s, o, GizmoMode::Rotate, GizmoHandle::Z, g, screen(cam, p0));
        o.transform = drag_gizmo(d, cam, kW, kH, screen(cam, p1), GizmoSnap{});
        CHECK(o.transform.rotation.z == doctest::Approx(30.0f).epsilon(0.01));
        CHECK(o.transform.rotation.x == doctest::Approx(0.0f));
    }
    // Z: 裏から見る (視点が Z 軸の先の側。画面では回る向きが逆に見える)
    {
        Scene s = one_box({0.0f, 0.0f, 1000.0f});
        const FrameCamera cam = make_frame_camera(active_camera(s), kW, kH, kH);
        Object& o = s.objects[0];
        const GizmoFrame g = make_gizmo(s, o, GizmoMode::Rotate, cam, kW, kH, 80.0f);
        const text3d::Vec3 p0{0.0f, 200.0f, 0.0f};
        const text3d::Vec3 p1 = text3d::rotation_z(25.0f) * p0;
        GizmoDrag d = begin_gizmo_drag(s, o, GizmoMode::Rotate, GizmoHandle::Z, g, screen(cam, p0));
        o.transform = drag_gizmo(d, cam, kW, kH, screen(cam, p1), GizmoSnap{});
        CHECK(o.transform.rotation.z == doctest::Approx(25.0f).epsilon(0.01));
    }
    // Y: 上から見る (視点が -Y の側 = Y 軸の先の反対側)
    {
        Scene s = one_box({0.0f, -1000.0f, 0.0f});
        const FrameCamera cam = make_frame_camera(active_camera(s), kW, kH, kH);
        Object& o = s.objects[0];
        const GizmoFrame g = make_gizmo(s, o, GizmoMode::Rotate, cam, kW, kH, 80.0f);
        const text3d::Vec3 p0{200.0f, 0.0f, 0.0f};
        const text3d::Vec3 p1 = text3d::rotation_y(-40.0f) * p0;
        GizmoDrag d = begin_gizmo_drag(s, o, GizmoMode::Rotate, GizmoHandle::Y, g, screen(cam, p0));
        o.transform = drag_gizmo(d, cam, kW, kH, screen(cam, p1), GizmoSnap{});
        CHECK(o.transform.rotation.y == doctest::Approx(-40.0f).epsilon(0.01));
        // スナップは 15 度刻み
        GizmoSnap snap;
        snap.on = true;
        GizmoDrag d2 = begin_gizmo_drag(s, o, GizmoMode::Rotate, GizmoHandle::Y, g, screen(cam, p0));
        d2.start.rotation = {};
        CHECK(drag_gizmo(d2, cam, kW, kH, screen(cam, p1), snap).rotation.y == doctest::Approx(-45.0f));
    }
}

TEST_CASE("ギズモ: 拡大縮小は軸の向きの距離の割合、真ん中は 3 つとも") {
    Scene s = one_box();
    const FrameCamera cam = make_frame_camera(active_camera(s), kW, kH, kH);
    Object& o = s.objects[0];
    o.transform.rotation = {0.0f, 0.0f, 90.0f};  // X 軸は画面の下を向く
    const GizmoFrame g = make_gizmo(s, o, GizmoMode::Scale, cam, kW, kH, 80.0f);
    CHECK(g.tips[0].y - g.origin.y == doctest::Approx(80.0f).epsilon(0.01));
    GizmoDrag d = begin_gizmo_drag(s, o, GizmoMode::Scale, GizmoHandle::X, g, {g.origin.x, g.origin.y + 40.0f});
    const Transform t = drag_gizmo(d, cam, kW, kH, {g.origin.x + 15.0f, g.origin.y + 100.0f}, GizmoSnap{});
    CHECK(t.scale.x == doctest::Approx(2.5f));
    CHECK(t.scale.y == doctest::Approx(1.0f));
    GizmoDrag all = begin_gizmo_drag(s, o, GizmoMode::Scale, GizmoHandle::All, g, {g.origin.x + 20.0f, g.origin.y});
    const Transform u = drag_gizmo(all, cam, kW, kH, {g.origin.x, g.origin.y + 10.0f}, GizmoSnap{});
    CHECK(u.scale.x == doctest::Approx(0.5f));
    CHECK(u.scale.z == doctest::Approx(0.5f));
}

TEST_CASE("バウンディングボックス: 12 本の辺を画面に写し、奥の辺は隠す") {
    Scene s = one_box();
    const FrameCamera cam = make_frame_camera(active_camera(s), kW, kH, kH);
    const text3d::Bounds b{{-100.0f, -100.0f, -100.0f}, {100.0f, 100.0f, 100.0f}};
    const auto edges = bounds_edges(world_matrix(s, s.objects[0]), b, cam, kW, kH);
    int visible = 0;
    for (const ScreenEdge& e : edges) visible += e.visible ? 1 : 0;
    CHECK(visible == 4);  // 正面から: 手前の面の 4 本だけ
    // 斜め上から: 見える 3 面の 9 本
    Scene d = one_box({-700.0f, -700.0f, -700.0f});
    const FrameCamera dc = make_frame_camera(active_camera(d), kW, kH, kH);
    const auto diag = bounds_edges(world_matrix(d, d.objects[0]), b, dc, kW, kH);
    int seen = 0;
    for (const ScreenEdge& e : diag) seen += e.visible ? 1 : 0;
    CHECK(seen == 9);
    // 厚みの無い板は輪郭の 4 本が見える
    const text3d::Bounds flat{{-100.0f, -100.0f, 0.0f}, {100.0f, 100.0f, 0.0f}};
    int plane = 0;
    for (const ScreenEdge& e : bounds_edges(world_matrix(d, d.objects[0]), flat, dc, kW, kH)) plane += e.visible ? 1 : 0;
    CHECK(plane >= 4);
    // 視点の後ろにかかる辺は出さない
    s.objects[0].transform.position = {0.0f, 0.0f, -1000.0f};
    const auto behind = bounds_edges(world_matrix(s, s.objects[0]), b, cam, kW, kH);
    int shown = 0;
    for (const ScreenEdge& e : behind) shown += e.visible ? 1 : 0;
    CHECK(shown < 12);
}

TEST_CASE("ギズモ: スナップはワールドのグリッド (始めの位置が刻みに無くても刻みに止まる)") {
    Scene s = one_box();
    const FrameCamera cam = make_frame_camera(active_camera(s), kW, kH, kH);
    Object& o = s.objects[0];
    o.transform.position = {3.0f, 7.0f, 0.0f};
    const GizmoFrame g = make_gizmo(s, o, GizmoMode::Move, cam, kW, kH, 80.0f);
    GizmoSnap snap;
    snap.on = true;
    GizmoDrag d = begin_gizmo_drag(s, o, GizmoMode::Move, GizmoHandle::X, g, g.origin);
    const Transform t = drag_gizmo(d, cam, kW, kH, {g.origin.x + 57.0f, g.origin.y}, snap);
    CHECK(std::fmod(std::abs(t.position.x), 10.0f) == doctest::Approx(0.0f));
    CHECK(t.position.y == doctest::Approx(7.0f));  // ほかの軸はそのまま
    GizmoDrag all = begin_gizmo_drag(s, o, GizmoMode::Move, GizmoHandle::All, g, g.origin);
    const Transform t2 = drag_gizmo(all, cam, kW, kH, {g.origin.x + 33.0f, g.origin.y + 21.0f}, snap);
    CHECK(std::fmod(std::abs(t2.position.x), 10.0f) == doctest::Approx(0.0f));
    CHECK(std::fmod(std::abs(t2.position.y), 10.0f) == doctest::Approx(0.0f));
}

TEST_CASE("ギズモ: ドラッグ中に打った数値") {
    Scene s = one_box();
    const FrameCamera cam = make_frame_camera(active_camera(s), kW, kH, kH);
    Object& o = s.objects[0];
    o.transform.position = {10.0f, 0.0f, 0.0f};
    o.transform.scale = {2.0f, 1.0f, 1.0f};
    GizmoFrame g = make_gizmo(s, o, GizmoMode::Move, cam, kW, kH, 80.0f);
    GizmoDrag d = begin_gizmo_drag(s, o, GizmoMode::Move, GizmoHandle::Z, g, g.origin);
    CHECK(typed_gizmo(d, 100.0f).position.z == doctest::Approx(100.0f));
    CHECK(typed_gizmo(d, 100.0f).position.x == doctest::Approx(10.0f));
    g = make_gizmo(s, o, GizmoMode::Rotate, cam, kW, kH, 80.0f);
    d = begin_gizmo_drag(s, o, GizmoMode::Rotate, GizmoHandle::Y, g, g.tips[1]);
    CHECK(typed_gizmo(d, 45.0f).rotation.y == doctest::Approx(45.0f));
    g = make_gizmo(s, o, GizmoMode::Scale, cam, kW, kH, 80.0f);
    d = begin_gizmo_drag(s, o, GizmoMode::Scale, GizmoHandle::X, g, g.tips[0]);
    CHECK(typed_gizmo(d, 1.5f).scale.x == doctest::Approx(3.0f));
    CHECK(typed_gizmo(d, 1.5f).scale.y == doctest::Approx(1.0f));
    d = begin_gizmo_drag(s, o, GizmoMode::Scale, GizmoHandle::All, g, g.origin);
    CHECK(typed_gizmo(d, 0.5f).scale.y == doctest::Approx(0.5f));
}

TEST_CASE("ギズモ: 複数選んでいるときは、ほかのオブジェクトも同じだけ動かす") {
    Scene s = one_box();
    add_shape(s, BasicShapeKind::Sphere);
    add_shape(s, BasicShapeKind::Cone);
    test::cameras_last(s);
    Object& lead = s.objects[0];
    Object& other = s.objects[1];
    other.transform.position = {300.0f, 0.0f, 0.0f};
    other.transform.scale = {2.0f, 2.0f, 2.0f};
    Object& child = s.objects[2];
    child.parent = other.id;  // 親は 2 倍: 親の座標では半分動かす
    const FrameCamera cam = make_frame_camera(active_camera(s), kW, kH, kH);
    const GizmoFrame g = make_gizmo(s, lead, GizmoMode::Move, cam, kW, kH, 80.0f);
    GizmoDrag d = begin_gizmo_drag(s, lead, GizmoMode::Move, GizmoHandle::X, g, g.origin);
    const Transform now = typed_gizmo(d, 100.0f);
    const Transform o2 = follow_gizmo(d, now, other.transform, parent_linear(s, other));
    CHECK(o2.position.x == doctest::Approx(400.0f));
    const Transform c2 = follow_gizmo(d, now, child.transform, parent_linear(s, child));
    CHECK(c2.position.x == doctest::Approx(50.0f));

    const GizmoFrame gr = make_gizmo(s, lead, GizmoMode::Rotate, cam, kW, kH, 80.0f);
    GizmoDrag r = begin_gizmo_drag(s, lead, GizmoMode::Rotate, GizmoHandle::Z, gr, gr.tips[2]);
    CHECK(follow_gizmo(r, typed_gizmo(r, 30.0f), other.transform, parent_linear(s, other)).rotation.z == doctest::Approx(30.0f));
    const GizmoFrame gs = make_gizmo(s, lead, GizmoMode::Scale, cam, kW, kH, 80.0f);
    GizmoDrag sc = begin_gizmo_drag(s, lead, GizmoMode::Scale, GizmoHandle::All, gs, gs.origin);
    const Transform o3 = follow_gizmo(sc, typed_gizmo(sc, 1.5f), other.transform, parent_linear(s, other));
    CHECK(o3.scale.x == doctest::Approx(3.0f));
    CHECK(o3.position.x == doctest::Approx(300.0f));
}

TEST_CASE("ギズモ: 視点のすぐ近く (近くの面より手前) の原点は出さない (再生中の点滅を防ぐ。12/22)") {
    Scene s = one_box();
    const FrameCamera cam = make_frame_camera(active_camera(s), kW, kH, kH);
    Object& o = s.objects[0];
    // 視点の 0.5 手前 (近くの面 1 より手前): 出さない
    o.transform.position = {0.0f, 0.0f, -999.5f};
    CHECK_FALSE(make_gizmo(s, o, GizmoMode::Move, cam, kW, kH, 80.0f).visible);
    // 視点のほぼ真横で少しだけ前: 出さない
    o.transform.position = {3.0f, 0.0f, -999.8f};
    CHECK_FALSE(make_gizmo(s, o, GizmoMode::Rotate, cam, kW, kH, 80.0f).visible);
    // 10 前なら出す
    o.transform.position = {0.0f, 0.0f, -990.0f};
    CHECK(make_gizmo(s, o, GizmoMode::Move, cam, kW, kH, 80.0f).visible);
}
