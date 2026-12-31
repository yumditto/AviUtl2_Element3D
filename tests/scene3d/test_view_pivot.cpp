// 回り込みとホイールの中心 (M2-74)
#include <doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

#include "scene3d/camera_object.hpp"
#include "scene3d/view_axes.hpp"
#include "scene3d/view_pivot.hpp"
#include "text3d/camera.hpp"

using namespace scene3d;
using doctest::Approx;
using text3d::Vec3;

namespace {

constexpr float kWidth = 1400.0f, kHeight = 790.0f;

FrameCamera shot(const Camera& c) { return make_frame_camera(&c, kWidth, kHeight, 1080.0f, kHeight / 1080.0f); }

text3d::ScreenPoint on_screen(const Camera& c, Vec3 p) { return text3d::project_to_screen(shot(c).view_proj, p, kWidth, kHeight); }

// 2 つのカメラで、同じ場所の写り方が画面で何 px 違うか
float apart(const Camera& a, const Camera& b, Vec3 p) {
    const text3d::ScreenPoint x = on_screen(a, p), y = on_screen(b, p);
    REQUIRE(x.visible);
    REQUIRE(y.visible);
    return std::hypot(x.x - y.x, x.y - y.y);
}

Camera look(Vec3 from, Vec3 to, float roll = 0.0f, float fov = 40.0f) {
    Camera c;
    c.position = from;
    c.target = to;
    c.roll = roll;
    c.fov = fov;
    return c;
}

const std::array<Camera, 5>& cameras() {
    static const std::array<Camera, 5> kCameras{
        look({0.0f, 0.0f, -1000.0f}, {}),
        look({300.0f, -500.0f, -900.0f}, {40.0f, 20.0f, 10.0f}, 25.0f),
        look({-800.0f, 300.0f, 500.0f}, {0.0f, -100.0f, 0.0f}, -70.0f, 90.0f),
        look({5000.0f, -200.0f, 4000.0f}, {4900.0f, 0.0f, 3000.0f}, 0.0f, 10.0f),
        look({10.0f, -950.0f, -40.0f}, {0.0f, 0.0f, 0.0f}, 180.0f),
    };
    return kCameras;
}

// 画面のいろいろな場所・奥行きの点
std::vector<Vec3> points(const Camera& c) {
    std::vector<Vec3> out;
    for (const float x : {200.0f, 700.0f, 1390.0f}) {
        for (const float y : {30.0f, 395.0f, 700.0f}) {
            for (const float depth : {150.0f, 1000.0f, 6000.0f}) {
                const std::optional<Vec3> p = point_at_depth(shot(c), kWidth, kHeight, {x, y}, depth);
                REQUIRE(p.has_value());
                out.push_back(*p);
            }
        }
    }
    return out;
}

}  // namespace

TEST_CASE("中心: 画面の点と奥行きから決めた場所は、同じ所に写る") {
    for (const Camera& c : cameras()) {
        const FrameCamera f = shot(c);
        for (const float depth : {20.0f, 1000.0f, 90000.0f}) {
            const std::optional<Vec3> p = point_at_depth(f, kWidth, kHeight, {1234.0f, 56.0f}, depth);
            REQUIRE(p.has_value());
            const text3d::ScreenPoint s = on_screen(c, *p);
            CHECK(std::hypot(s.x - 1234.0f, s.y - 56.0f) < 0.5f);
            CHECK(view_depth(f, *p) == Approx(depth).epsilon(1e-3));
        }
        CHECK(view_depth(f, c.target) == Approx(text3d::length(c.target - c.position)).epsilon(1e-4));
        CHECK(view_depth(f, c.position + (c.position - c.target)) < 0.0f);
    }
}

TEST_CASE("回り込みの中心: 回し始めた瞬間に、絵が飛ばない") {
    for (const Camera& c : cameras()) {
        for (const Vec3& center : points(c)) {
            Camera still = c;
            REQUIRE(orbit_camera_around(still, center, 0.0f, 0.0f));
            for (const Vec3& p : points(c)) CHECK(apart(c, still, p) < 0.1f);
        }
    }
}

TEST_CASE("回り込みの中心: 中心は画面の同じ所に残り、向きは今までの回り込みと同じ") {
    for (const Camera& c : cameras()) {
        for (const Vec3& center : points(c)) {
            Camera now = c, old = c;
            for (int i = 0; i < 400; ++i) {  // 長いドラッグ
                const float yaw = i % 3 == 0 ? 0.9f : 0.3f, pitch = i % 100 < 50 ? -0.3f : 0.3f;
                REQUIRE(orbit_camera_around(now, center, yaw, pitch));
                orbit_camera(old, yaw, pitch);
            }
            CHECK(apart(c, now, center) < 1.0f);
            CHECK(text3d::length(now.target - now.position) == Approx(text3d::length(c.target - c.position)).epsilon(1e-3));
            const Vec3 a = text3d::normalize(now.target - now.position), b = text3d::normalize(old.target - old.position);
            CHECK(text3d::length(a - b) < 0.01f);
            CHECK(now.roll == c.roll);
            CHECK(now.fov == c.fov);
        }
    }
}

TEST_CASE("回り込みの中心: 注視点を中心にすると、今までと同じ所を通る") {
    for (const Camera& c : cameras()) {
        Camera now = c, plain = c, old = c;
        for (int i = 0; i < 100; ++i) {
            REQUIRE(orbit_camera_around(now, c.target, 1.2f, 0.3f));
            REQUIRE(orbit_camera_around(plain, std::nullopt, 1.2f, 0.3f));
            REQUIRE(orbit_camera(old, 1.2f, 0.3f));
        }
        const float scale = text3d::length(c.position);
        CHECK(text3d::length(now.position - old.position) < scale * 1e-3f);
        CHECK(text3d::length(now.target - c.target) < scale * 1e-4f);
        // 中心を渡さなければ、1 つの値も違わない (注視点は動かない)
        CHECK(plain.position.x == old.position.x);
        CHECK(plain.position.y == old.position.y);
        CHECK(plain.position.z == old.position.z);
        CHECK(plain.target.x == c.target.x);
        CHECK(plain.target.y == c.target.y);
        CHECK(plain.target.z == c.target.z);
    }
}

TEST_CASE("回り込みの中心: 真上・真下を越えず、そこからも絵が回らない") {
    const Vec3 center{200.0f, 0.0f, 100.0f};
    Camera c = look({0.0f, 0.0f, -1000.0f}, {});
    const Camera front = c;
    REQUIRE(orbit_camera_around(c, center, 0.0f, 500.0f));
    CHECK(orbit_angles(c.target, c.position).pitch_deg == Approx(kOrbitPitchMax).epsilon(1e-3));
    for (int i = 0; i < 300; ++i) REQUIRE(orbit_camera_around(c, center, 1.2f, 0.3f));  // 上から見たまま横に回す
    CHECK(orbit_angles(c.target, c.position).pitch_deg == Approx(kOrbitPitchMax).epsilon(1e-3));
    CHECK(apart(front, c, center) < 1.0f);
    for (const float up : {1.0f, -1.0f}) {
        // ちょうど真上・真下から見ているカメラ (オブジェクトの値では作れる)
        const Camera straight = look({0.0f, -800.0f * up, 0.0f}, {});
        Camera turned = straight;
        REQUIRE(orbit_camera_around(turned, center, 0.0f, 0.0f));
        for (const Vec3& p : {Vec3{0.0f, 0.0f, 0.0f}, Vec3{100.0f, 0.0f, -80.0f}}) CHECK(apart(straight, turned, p) < 3.0f);  // 90 → 89.9 度の分だけ
    }
}

TEST_CASE("ホイールの中心: カーソルの下の場所は、画面の同じ所に残る") {
    for (const Camera& c : cameras()) {
        for (const Vec3& center : points(c)) {
            Camera now = c;
            float before = view_depth(shot(now), center);
            for (int i = 0; i < 200; ++i) {
                if (!dolly_camera(now, center, 0.9f)) break;
                CHECK(apart(c, now, center) < 1.0f);
                // 突き抜けない。進む量は、近づくほど細かい
                const float depth = view_depth(shot(now), center);
                CHECK(depth > kDollyNear * 0.99f);
                CHECK(depth < before);
                CHECK(depth >= before * 0.899f);
                before = depth;
            }
            CHECK(before == Approx(kDollyNear).epsilon(0.01));  // 近い限りまで寄れる
            CHECK_FALSE(dolly_camera(now, center, 0.9f));
            // 向きは変わらない
            const Vec3 a = text3d::normalize(now.target - now.position), b = text3d::normalize(c.target - c.position);
            CHECK(text3d::length(a - b) < 1e-3f);
        }
    }
}

TEST_CASE("ホイールの中心: 寄った分だけ戻すと、元の絵に戻る") {
    for (const Camera& c : cameras()) {
        const std::vector<Vec3> all = points(c);
        for (const Vec3& center : all) {
            Camera now = c;
            for (int i = 0; i < 20; ++i) REQUIRE(dolly_camera(now, center, 0.9f));
            for (int i = 0; i < 20; ++i) REQUIRE(dolly_camera(now, center, 1.0f / 0.9f));
            for (const Vec3& p : all) CHECK(apart(c, now, p) < 0.5f);
        }
    }
}

TEST_CASE("ホイールの中心: 注視点までの距離は、中心の奥行きへ少しずつ合う") {
    const Camera c = look({0.0f, 0.0f, -1000.0f}, {});
    for (const float depth : {200.0f, 1000.0f, 8000.0f}) {
        CAPTURE(depth);
        const Vec3 center{0.0f, 0.0f, -1000.0f + depth};
        Camera now = c;
        float last = 1000.0f;
        for (int i = 0; i < 25; ++i) {
            REQUIRE(dolly_camera(now, center, 0.9f));
            const float distance = text3d::length(now.target - now.position);
            CHECK(distance <= last * 1.001f);          // 寄っている間に遠くならない
            CHECK(distance >= last * 0.81f * 0.999f);  // 1 回に 2 段分より速くは縮まない (グリッドの幅が急に変わらない)
            last = distance;
        }
        CHECK(last == Approx(view_depth(shot(now), center)).epsilon(0.02));
    }
}

TEST_CASE("ホイールの中心: 近い限りより近ければ動かさず、遠い限りで止まる") {
    const Camera c = look({0.0f, 0.0f, -1000.0f}, {});
    Camera now = c;
    CHECK_FALSE(dolly_camera(now, Vec3{0.0f, 0.0f, -995.0f}, 0.9f));
    CHECK(now.position.z == c.position.z);
    REQUIRE(dolly_camera(now, Vec3{0.0f, 0.0f, -995.0f}, 1.25f));  // 離れる方は効く
    CHECK(now.position.z == Approx(-1001.25f));
    now = c;
    CHECK_FALSE(dolly_camera(now, Vec3{0.0f, 0.0f, -2000.0f}, 0.9f));  // カメラの後ろ
    now = c;
    for (int i = 0; i < 100; ++i) dolly_camera(now, Vec3{}, 1.25f);
    CHECK(now.position.z == Approx(-kDollyFar));
}

TEST_CASE("ホイールの中心: 注視点なら、今までと同じ値") {
    for (const Camera& c : cameras()) {
        Camera now = c;
        Vec3 eye = c.position;
        for (int i = 0; i < 80; ++i) {
            const float scale = i < 60 ? 0.9f : std::pow(0.9f, -3.0f);
            REQUIRE(dolly_camera(now, std::nullopt, scale));
            const Vec3 d = eye - c.target;  // M2-73 までの式
            const float len = std::clamp(text3d::length(d) * scale, 10.0f, 1.0e6f);
            eye = c.target + d * (len / text3d::length(d));
            CHECK(now.position.x == eye.x);
            CHECK(now.position.y == eye.y);
            CHECK(now.position.z == eye.z);
            CHECK(now.target.x == c.target.x);
        }
    }
}

TEST_CASE("回り込みとホイールの中心: おかしな値では動かさない") {
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    const Camera c = look({0.0f, 0.0f, -1000.0f}, {});
    Camera now = c;
    CHECK_FALSE(orbit_camera_around(now, Vec3{nan, 0.0f, 0.0f}, 1.0f, 1.0f));
    CHECK_FALSE(orbit_camera_around(now, Vec3{}, nan, 1.0f));
    CHECK_FALSE(dolly_camera(now, Vec3{inf, 0.0f, 0.0f}, 0.9f));
    for (const float scale : {0.0f, -1.0f, nan, inf}) {
        CHECK_FALSE(dolly_camera(now, Vec3{}, scale));
        CHECK_FALSE(dolly_camera(now, std::nullopt, scale));
    }
    CHECK(now.position.z == c.position.z);
    // 視点と注視点が同じ: 奥を向いているとして動く
    Camera same = look({5.0f, 5.0f, 5.0f}, {5.0f, 5.0f, 5.0f});
    REQUIRE(orbit_camera_around(same, Vec3{5.0f, 5.0f, 100.0f}, 90.0f, 0.0f));
    CHECK(same.position.x == Approx(5.0f - 95.0f));
    CHECK(same.position.z == Approx(100.0f).epsilon(1e-3));
    CHECK(text3d::length(same.target - same.position) == Approx(1.0f).epsilon(1e-3));
}

TEST_CASE("描画カメラの中心: オブジェクトへ書いて読み直しても、中心は同じ所に写る") {
    const auto turn = [](Scene& s, Object& o, Vec3 center) {
        Camera w = world_camera(s, o);
        REQUIRE(orbit_camera_around(w, center, 40.0f, 15.0f));
        for (int i = 0; i < 5; ++i) REQUIRE(dolly_camera(w, center, 0.9f));
        set_world_camera(s, o, w);
    };
    Scene s;
    Object parent;
    parent.id = "p";
    parent.type = ObjectType::Empty;
    parent.transform.position = {100.0f, 50.0f, -20.0f};
    parent.transform.rotation = {0.0f, 30.0f, 0.0f};
    Object cam = default_camera_object("c");
    cam.parent = "p";
    cam.transform.position = {0.0f, -200.0f, -900.0f};
    cam.camera.target = {30.0f, 0.0f, 0.0f};
    s.objects = {parent, cam};
    const Vec3 center{150.0f, 20.0f, 60.0f};
    for (const bool aim : {true, false}) {
        CAPTURE(aim);
        Scene now = s;
        Object& o = now.objects[1];
        o.camera.aim = aim;
        o.transform.rotation = {-10.0f, 8.0f, 0.0f};  // aim がオフのときの向き (真上・真下でない所)
        const Camera before = world_camera(now, o);
        const Object start = o;
        turn(now, o, center);
        CHECK(apart(before, world_camera(now, o), center) < 0.5f);
        CHECK(o.transform.position.x != start.transform.position.x);
        CHECK((o.transform.rotation.y != start.transform.rotation.y) == !aim);  // 注視点を向くカメラの回転には触らない
        CHECK(o.camera.target.x != start.camera.target.x);
    }
}

TEST_CASE("中心: 複数の範囲を全部囲む") {
    CHECK_FALSE(merged_bounds({}).has_value());
    const std::array<text3d::Bounds, 3> boxes{{{{0.0f, 0.0f, 0.0f}, {10.0f, 10.0f, 10.0f}}, {{-30.0f, 5.0f, 0.0f}, {-20.0f, 6.0f, 1.0f}}, {{0.0f, 0.0f, 90.0f}, {1.0f, 40.0f, 90.0f}}}};
    const std::optional<text3d::Bounds> all = merged_bounds(boxes);
    REQUIRE(all.has_value());
    CHECK(all->min.x == -30.0f);
    CHECK(all->min.y == 0.0f);
    CHECK(all->max.x == 10.0f);
    CHECK(all->max.y == 40.0f);
    CHECK(all->max.z == 90.0f);
}
