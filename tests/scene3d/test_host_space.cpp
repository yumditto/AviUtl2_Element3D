#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>

#include "scene3d/basic_shape.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/host_space.hpp"

using namespace scene3d;
using text3d::Vec3;

namespace {

constexpr float kW = 1920.0f, kH = 1080.0f;

// 実機で読んだ行列 (12/23)。カメラ制御は X 301.83・Y -490.5・Z -846.69・目標 0,0,0・視野角 0
text3d::Mat4 real_matrix() {
    text3d::Mat4 m;
    const float v[4][4] = {{1.00473f, 0.0f, 0.35817f, 0.0f},
                           {-0.305004f, -1.66459f, 0.855595f, 5.78704e-05f},
                           {0.0f, 0.0f, 0.0f, 51.2f},
                           {-0.294756f, 0.479004f, 0.826846f, 1024.0f}};
    std::copy(&v[0][0], &v[0][0] + 16, &m.m[0][0]);
    return m;
}

struct Px {
    float x, y, w;
};
Px project(const text3d::Mat4& m, Vec3 p) {
    const text3d::Vec4 c = m * text3d::Vec4{p.x, p.y, p.z, 1.0f};
    return {(c.x / c.w * 0.5f + 0.5f) * kW, (0.5f - c.y / c.w * 0.5f) * kH, c.w};
}

// 本体が貼る画像の位置 (奥行きに合わせて補間した u・v) と、本当の画面の位置のずれ (px) の一番大きいもの
float worst_uv_error(const HostView& view, const std::vector<HostVertex>& v) {
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    float worst = 0.0f;
    for (std::size_t i = 0; i + 2 < v.size(); i += 3) {
        for (int k = 0; k < 8; ++k) {
            float a = uni(rng), b = uni(rng);
            if (a + b > 1.0f) {
                a = 1.0f - a;
                b = 1.0f - b;
            }
            const float c = 1.0f - a - b;
            const HostVertex &p = v[i], &q = v[i + 1], &r = v[i + 2];
            const Px at = project(view.matrix, {p.x * a + q.x * b + r.x * c, p.y * a + q.y * b + r.y * c, p.z * a + q.z * b + r.z * c});
            if (at.x < 0.0f || at.x > kW || at.y < 0.0f || at.y > kH) continue;
            worst = std::max({worst, std::abs((p.u * a + q.u * b + r.u * c) * kW - at.x),
                              std::abs((p.v * a + q.v * b + r.v * c) * kH - at.y)});
        }
    }
    return worst;
}

void add_quad(HostGeometry& g, Vec3 a, Vec3 b, Vec3 c, Vec3 d) {
    g.add(g.point(a), g.point(b), g.point(c), true);
    g.add(g.point(a), g.point(c), g.point(d), true);
}

}  // namespace

TEST_CASE("本体の 3D 空間: 実機の行列から、カメラ制御と同じ視点・焦点距離を読む") {
    const auto v = host_view(real_matrix(), kW, kH);
    REQUIRE(v);
    CHECK(v->eye.x == doctest::Approx(301.83f).epsilon(1e-3));
    CHECK(v->eye.y == doctest::Approx(-490.5f).epsilon(1e-3));
    CHECK(v->eye.z == doctest::Approx(-846.69f).epsilon(1e-3));
    CHECK(v->focal_px == doctest::Approx(1024.0f).epsilon(1e-3));
    CHECK(v->near_w == doctest::Approx(51.2f));
    CHECK(v->w_per_depth == doctest::Approx(1.0f).epsilon(1e-3));
    // シーンのカメラに直しても、同じ画素に写る
    const Camera c = camera_from_host_view(*v, kH, Camera{});
    const FrameCamera fc = make_frame_camera(&c, kW, kH, kH);
    for (const Vec3 p : {Vec3{0, 0, 0}, Vec3{400, -200, 300}, Vec3{-500, 250, -100}}) {
        const Px a = project(v->matrix, p), b = project(fc.view_proj, p);
        CHECK(a.x == doctest::Approx(b.x).epsilon(2e-4));
        CHECK(a.y == doctest::Approx(b.y).epsilon(2e-4));
    }
}

TEST_CASE("本体の 3D 空間: 傾いたカメラ・拡大したオブジェクトの行列も読む。カメラでない行列は使わない") {
    Camera tilted;
    tilted.position = {-300.0f, 200.0f, -900.0f};
    tilted.target = {50.0f, 0.0f, 100.0f};
    tilted.roll = 35.0f;
    tilted.fov = 50.0f;
    const FrameCamera fc = make_frame_camera(&tilted, kW, kH, kH);
    Transform t;
    t.position = {120.0f, -40.0f, 60.0f};
    t.rotation = {20.0f, 30.0f, 10.0f};
    t.scale = {2.0f, 2.0f, 2.0f};
    for (const text3d::Mat4& m : {fc.view_proj, fc.view_proj * transform_matrix(t)}) {
        const auto v = host_view(m, kW, kH);
        REQUIRE(v);
        const Camera c = camera_from_host_view(*v, kH, Camera{});
        CHECK(c.fov == doctest::Approx(50.0f).epsilon(1e-3));
        const FrameCamera back = make_frame_camera(&c, kW, kH, kH);
        for (const Vec3 p : {Vec3{0, 0, 0}, Vec3{100, -50, 80}, Vec3{-90, 60, -30}}) {
            const Px a = project(m, p), b = project(back.view_proj, p);
            CHECK(std::abs(a.x - b.x) < 0.1f);
            CHECK(std::abs(a.y - b.y) < 0.1f);
        }
    }
    text3d::Mat4 bad = real_matrix();
    bad.m[0][1] = 0.5f;  // 向きが直交しない
    CHECK_FALSE(host_view(bad, kW, kH));
    bad = real_matrix();
    bad.m[3][0] = bad.m[3][1] = bad.m[3][2] = 0.0f;  // 遠近が無い
    CHECK_FALSE(host_view(bad, kW, kH));
    bad = real_matrix();
    bad.m[1][1] = NAN;
    CHECK_FALSE(host_view(bad, kW, kH));
    CHECK_FALSE(host_view(real_matrix(), kW, kW));  // 縦横の倍率が合わない
    CHECK_FALSE(host_view(text3d::Mat4{}, kW, kH));
}

TEST_CASE("本体の 3D 空間: 貼った絵のずれは 0.5 px 未満。大きな床が視点の後ろまで続いても、画面の中だけを分ける") {
    const auto view = host_view(real_matrix(), kW, kH);
    REQUIRE(view);
    HostGeometry g(*view, kW, kH);
    add_quad(g, {-5000, 100, -5000}, {5000, 100, -5000}, {5000, 100, 5000}, {-5000, 100, 5000});  // 床
    add_quad(g, {-300, -300, -400}, {-300, -300, 400}, {-300, 300, 400}, {-300, 300, -400});      // 奥へ向いた壁
    const std::vector<HostVertex> v = g.triangles();
    CHECK(g.input_count() == 4);
    CHECK(g.triangle_count() * 3 == v.size());
    CHECK(g.triangle_count() > 100);
    CHECK(g.triangle_count() < 20000);
    for (const HostVertex& p : v) CHECK(project(view->matrix, {p.x, p.y, p.z}).w >= view->near_w * 0.999f);
    CHECK(worst_uv_error(*view, v) < 0.5f);
    // 分けないと大きくずれる
    const auto raw = [&](Vec3 a, Vec3 b, Vec3 c) {
        std::vector<HostVertex> t;
        for (const Vec3 p : {a, b, c}) {
            const Px s = project(view->matrix, p);
            t.push_back({p.x, p.y, p.z, s.x / kW, s.y / kH, 1.0f});
        }
        return worst_uv_error(*view, t);
    };
    CHECK(raw({-300, -300, -400}, {-300, -300, 400}, {-300, 300, 400}) > 10.0f);
}

TEST_CASE("本体の 3D 空間: 手前から並べる。面積を保つ (すき間・重なりなし)") {
    const auto view = host_view(real_matrix(), kW, kH);
    REQUIRE(view);
    HostGeometry g(*view, kW, kH);
    add_quad(g, {-200, -150, 300}, {200, -150, 300}, {200, 150, 300}, {-200, 150, 300});
    add_quad(g, {-200, -150, -300}, {200, -150, -300}, {200, 150, -300}, {-200, 150, -300});
    const std::vector<HostVertex> v = g.triangles();
    double area = 0.0;
    float last = 0.0f;
    for (std::size_t i = 0; i < v.size(); i += 3) {
        const Vec3 a{v[i].x, v[i].y, v[i].z}, b{v[i + 1].x, v[i + 1].y, v[i + 1].z}, c{v[i + 2].x, v[i + 2].y, v[i + 2].z};
        area += 0.5 * text3d::length(text3d::cross(b - a, c - a));
        const float w = project(view->matrix, (a + b + c) * (1.0f / 3.0f)).w;
        CHECK(w > last * 0.995f);
        last = std::max(last, w);
    }
    CHECK(area == doctest::Approx(2.0 * 400.0 * 300.0).epsilon(1e-4));
}

TEST_CASE("本体の 3D 空間: 形の外の板は画素の境にそろい、奥行きは近くの形に合わせる") {
    const auto view = host_view(real_matrix(), kW, kH);
    REQUIRE(view);
    HostGeometry empty(*view, kW, kH);
    CHECK(empty.halo(100.0f).empty());
    HostGeometry g(*view, kW, kH);
    add_quad(g, {-250, -50, 0}, {-150, -50, 0}, {-150, 50, 0}, {-250, 50, 0});
    add_quad(g, {150, -50, 600}, {250, -50, 600}, {250, 50, 600}, {150, 50, 600});
    const Px near_box = project(view->matrix, {-200, 0, 0}), far_box = project(view->matrix, {200, 0, 600});
    const auto w_at = [&](const std::vector<HostVertex>& h, float x, float y) {
        for (std::size_t i = 0; i + 5 < h.size(); i += 6) {
            const HostVertex &a = h[i], &c = h[i + 2];
            if (x >= a.u * kW && x < c.u * kW && y >= a.v * kH && y < c.v * kH) return project(view->matrix, {a.x, a.y, a.z}).w;
        }
        return 0.0f;
    };
    const std::vector<HostVertex> small = g.halo(2.0f), all = g.halo(4000.0f);
    CHECK(small.size() < all.size());
    double px = 0.0;
    for (std::size_t i = 0; i < all.size(); i += 6) px += (all[i + 2].u - all[i].u) * kW * (all[i + 2].v - all[i].v) * kH;
    CHECK(px == doctest::Approx(kW * kH).epsilon(1e-4));  // 画面全部をすき間なく・重ねずに
    CHECK(all.size() < 15000u * 6u);
    for (const HostVertex& p : all) {
        const Px s = project(view->matrix, {p.x, p.y, p.z});
        CHECK(std::abs(s.x - p.u * kW) < 0.02f);
        CHECK(std::abs(s.y - p.v * kH) < 0.02f);
        CHECK(std::abs(p.u * kW - std::round(p.u * kW)) < 1e-3f);
    }
    CHECK(w_at(small, near_box.x, near_box.y) == doctest::Approx(near_box.w).epsilon(0.05));
    CHECK(w_at(small, far_box.x, far_box.y) == doctest::Approx(far_box.w).epsilon(0.05));
    CHECK(w_at(small, 10.0f, 10.0f) == 0.0f);
    CHECK(w_at(all, near_box.x - 200.0f, near_box.y) == doctest::Approx(near_box.w).epsilon(0.05));
    CHECK(w_at(all, far_box.x + 200.0f, far_box.y) == doctest::Approx(far_box.w).epsilon(0.05));
}

TEST_CASE("本体の 3D 空間: 輪郭の外の板の奥行きは、輪郭の奥行き (丸い形は横の端、箱は手前の面・側面の奥の端)") {
    // 正面から見る本体の初めのカメラ
    text3d::Mat4 m;
    const float v[4][4] = {{2048.0f / kW, 0, 0, 0}, {0, -2048.0f / kH, 0, 0}, {0, 0, 0, 51.2f}, {0, 0, 1, 1024.0f}};
    std::copy(&v[0][0], &v[0][0] + 16, &m.m[0][0]);
    const auto view = host_view(m, kW, kH);
    REQUIRE(view);
    CHECK(view->eye.z == doctest::Approx(-1024.0f));
    const auto edge = [&](BasicShapeKind kind, bool two_sided, float y) {
        HostGeometry g(*view, kW, kH);
        BasicShape s;
        s.kind = kind;
        s.size = {300.0f, 300.0f, 300.0f};
        s.segments = 64;
        s.rings = 48;
        const text3d::TriangleList tris = text3d::concat_triangles(build_basic_shape_mesh(s));
        for (std::size_t i = 0; i < tris.size(); i += 3) {
            const auto p = [&](std::size_t k) { return g.point({tris[i + k].pos.x, tris[i + k].pos.y, tris[i + k].pos.z}); };
            g.add(p(0), p(1), p(2), two_sided);
        }
        // 右の輪郭のすぐ外の板の奥行き
        const std::vector<HostVertex> h = g.halo(8.0f);
        float w = 0.0f, right = 0.0f;
        for (std::size_t i = 0; i < h.size(); i += 6) {
            if (h[i].v * kH <= y && h[i + 2].v * kH > y && h[i].u * kW > right) {
                right = h[i].u * kW;
                w = project(m, {h[i].x, h[i].y, h[i].z}).w;
            }
        }
        return w;
    };
    // 箱は正面から見ると手前の面 (w = 874) だけが見える。球の輪郭は中心の少し手前 (w = 1024 - 150² / 1024 = 1002)
    for (const bool two_sided : {false, true}) {
        CHECK(edge(BasicShapeKind::Box, two_sided, 540.0f) == doctest::Approx(874.0f).epsilon(0.005));
        CHECK(edge(BasicShapeKind::Sphere, two_sided, 540.0f) == doctest::Approx(1002.0f).epsilon(0.015));
    }
}

TEST_CASE("本体の 3D 空間: 裏の面は、両面の質感のときだけ、表の面の後に描く") {
    const auto view = host_view(real_matrix(), kW, kH);
    REQUIRE(view);
    const text3d::TriangleList tris = text3d::concat_triangles(build_basic_shape_mesh(BasicShape{}));
    const auto build = [&](bool two_sided) {
        HostGeometry g(*view, kW, kH);
        for (std::size_t i = 0; i < tris.size(); i += 3) {
            g.add(g.point(tris[i].pos), g.point(tris[i + 1].pos), g.point(tris[i + 2].pos), two_sided);
        }
        return g.triangles();
    };
    // 画面で時計回り (上の辺が下に向かう y で正) が表
    const auto front = [](const std::vector<HostVertex>& v, std::size_t i) {
        return (v[i + 1].u - v[i].u) * (v[i + 2].v - v[i].v) - (v[i + 2].u - v[i].u) * (v[i + 1].v - v[i].v) > 0.0f;
    };
    const std::vector<HostVertex> one = build(false), two = build(true);
    REQUIRE_FALSE(one.empty());
    for (std::size_t i = 0; i < one.size(); i += 3) CHECK(front(one, i));
    CHECK(two.size() > one.size());
    for (std::size_t i = 0; i < two.size(); i += 3) CHECK(front(two, i) == (i < one.size()));
}

TEST_CASE("本体の 3D 空間: 分けて集めて足しても、まとめて集めたのと同じ") {
    const auto view = host_view(real_matrix(), kW, kH);
    REQUIRE(view);
    BasicShape sphere;
    sphere.kind = BasicShapeKind::Sphere;
    const text3d::TriangleList tris = text3d::concat_triangles(build_basic_shape_mesh(sphere));
    const auto collect = [&](std::size_t begin, std::size_t end) {
        HostGeometry g(*view, kW, kH);
        for (std::size_t i = begin; i < end; i += 3) {
            g.add(g.point(tris[i].pos), g.point(tris[i + 1].pos), g.point(tris[i + 2].pos), true);
        }
        return g;
    };
    const std::size_t half = tris.size() / 6 * 3;
    const HostGeometry whole = collect(0, tris.size());
    HostGeometry parts = collect(0, half);
    parts.append(collect(half, tris.size()));
    CHECK(parts.triangle_count() == whole.triangle_count());
    CHECK(parts.input_count() == whole.input_count());
    const auto same = [](const std::vector<HostVertex>& a, const std::vector<HostVertex>& b) {
        return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(HostVertex)) == 0;
    };
    CHECK(same(parts.triangles(), whole.triangles()));
    CHECK(same(parts.halo(50.0f), whole.halo(50.0f)));
}
