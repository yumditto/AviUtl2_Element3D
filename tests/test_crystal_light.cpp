#include <doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

#include "text3d/camera.hpp"
#include "text3d/crystal_light.hpp"
#include "text3d/ray_sampling.hpp"

using namespace text3d;

namespace {
constexpr float kPi = 3.14159265358979f;
float apart(Vec3 a, Vec3 b) { return length(a - b); }

// 束を、面の並び (法線は光と向かい合う側) に通す。reflect = true の面でははね返す
struct Step {
    Vec3 n;
    bool leaving, reflect;
};
GlassBeam pass(GlassBeam b, const std::vector<Step>& steps, float ior, float dispersion) {
    for (const Step& s : steps) {
        float f = 0.0f;
        b = s.reflect ? reflect_beam(b, s.n, 0.0f, 0.0f) : refract_beam(b, s.n, ior, dispersion, s.leaving, 0.0f, 0.0f, f);
    }
    return b;
}
}  // namespace

TEST_CASE("クリスタル: 品質が高いほど細かく見て、動かしている間は軽くする") {
    const CrystalQuality standard = crystal_quality(kCrystalStandard, false, false), high = crystal_quality(kCrystalHigh, false, false);
    CHECK(high.samples > standard.samples);
    CHECK(high.rays > standard.rays);
    CHECK(high.least < standard.least);
    CHECK(high.waves);
    for (const int level : {kCrystalStandard, kCrystalHigh}) {
        for (const bool moving : {false, true}) {
            const CrystalQuality q = crystal_quality(level, moving, false), one = crystal_quality(level, moving, true);
            CHECK((q.enough >= 1 && q.enough <= q.samples));
            CHECK(q.samples <= crystal_quality(level, false, false).samples);
            CHECK(one.samples == 1);
            CHECK(!one.waves);
        }
        CHECK(crystal_quality(level, true, false).samples < crystal_quality(level, false, false).samples);
    }
}

TEST_CASE("クリスタル: 画素の中の位置は、初めの数個でもばらける") {
    CHECK(crystal_sample(0, 1).x == 0.5f);
    CHECK(crystal_sample(0, 1).z == 0.5f);
    for (const int count : {2, 4, 8, 16}) {
        Vec3 sum{};
        float nearest = 1.0f;
        std::vector<Vec3> points;
        for (int i = 0; i < count; ++i) {
            const Vec3 p = crystal_sample(i, 16);
            REQUIRE((p.x >= 0.0f && p.x < 1.0f && p.y >= 0.0f && p.y < 1.0f && p.z >= 0.0f && p.z < 1.0f));
            for (const Vec3& q : points) nearest = std::min(nearest, std::hypot(p.x - q.x, p.y - q.y));
            points.push_back(p);
            sum = sum + p * (1.0f / static_cast<float>(count));
        }
        CHECK(nearest > 0.5f / std::sqrt(static_cast<float>(count)));
        CHECK(std::abs(sum.x - 0.5f) < 0.1f);
        CHECK(std::abs(sum.y - 0.5f) < 0.1f);
    }
}

TEST_CASE("クリスタル: 波長の重みは白に戻る") {
    Vec3 sum{};
    for (int k = 0; k < kCrystalTaps; ++k) {
        const Vec3 w = crystal_wave((static_cast<float>(k) + 0.5f) / static_cast<float>(kCrystalTaps));
        sum = sum + Vec3{w.x / kCrystalTapSum.x, w.y / kCrystalTapSum.y, w.z / kCrystalTapSum.z};
    }
    CHECK(sum.x == doctest::Approx(1.0f));
    CHECK(sum.y == doctest::Approx(1.0f));
    CHECK(sum.z == doctest::Approx(1.0f));
    // 波長を 1 回ごとに変えるとき: 途中で終わる一番少ない回数でも、赤・緑・青のどれにも重みがある
    const CrystalQuality q = crystal_quality(kCrystalHigh, false, false);
    Vec3 got{};
    for (int i = 0; i < q.enough; ++i) got = got + crystal_wave(crystal_sample(i, q.samples).z);
    CHECK(std::min({got.x, got.y, got.z}) > 0.8f);
    // レイトレーシングの波長 (ray_spectrum) と同じ山
    for (int i = 0; i < 16; ++i) {
        const RaySpectrum s = ray_spectrum(i, 16);
        const Vec3 w = crystal_wave(s.shift / 3.0f + 0.5f);
        CHECK((w.x > 0.0f) == (s.weight.x > 0.0f));
        CHECK((w.z > 0.0f) == (s.weight.z > 0.0f));
        CHECK(crystal_wave_shift(s.shift / 3.0f + 0.5f) == doctest::Approx(s.shift).epsilon(1e-4));
    }
}

TEST_CASE("クリスタル: 分散の開き (fan) は、屈折率を少し変えて通した差と同じ") {
    // 三角柱を、入る → 中ではね返る → 出る
    const std::vector<Step> prism = {{normalize(Vec3{-0.8f, -0.3f, -0.6f}), false, false},
                                     {normalize(Vec3{-0.2f, -0.9f, 0.3f}), true, true},
                                     {normalize(Vec3{-0.5f, 0.35f, -0.8f}), true, false}};
    const Vec3 d = normalize(Vec3{0.3f, 0.2f, 1.0f});
    const float ior = 1.5f, dispersion = 0.02f, h = 0.05f;
    const GlassBeam beam = pass({d, {}, 0.0f}, prism, ior, dispersion);
    const Vec3 low = pass({d, {}, 0.0f}, prism, ior - dispersion * h, 0.0f).d, high = pass({d, {}, 0.0f}, prism, ior + dispersion * h, 0.0f).d;
    const Vec3 slope = (high - low) * (0.5f / h);
    CHECK(length(slope) > 1e-3f);
    CHECK(apart(beam.fan, slope) < length(slope) * 0.02f);
    // 分散が無ければ開かない
    CHECK(length(pass({d, {}, 0.0f}, prism, ior, 0.0f).fan) == 0.0f);
}

TEST_CASE("クリスタル: 束の広がりは、隣の画素の光線の開きに合う") {
    // 球 (半径 100) を通り抜ける。隣の光線を 0.5 px ずらして同じ道をたどり、向きの差を比べる
    const float radius = 100.0f, ior = 1.5f, pixel = 0.5f;
    const auto through = [&](float x) {
        GlassBeam b{{0.0f, 0.0f, 1.0f}, {}, 0.0f};
        Vec3 p{x, 0.0f, -std::sqrt(radius * radius - x * x)};
        float width = pixel, f = 0.0f;
        b = refract_beam(b, p * (1.0f / radius), ior, 0.0f, false, width / radius, 0.0f, f);
        CHECK((f > 0.0f && f < 0.2f));
        const float t = -2.0f * dot(p, b.d);
        p = p + b.d * t;
        width += b.spread * t;
        return refract_beam(b, p * (-1.0f / radius), ior, 0.0f, true, width / radius, 0.0f, f);
    };
    for (const float x : {5.0f, 30.0f, 55.0f}) {
        const float real = apart(through(x).d, through(x + pixel).d), said = through(x).spread;
        CHECK(said > real * 0.6f);
        CHECK(said < real * 4.0f);
    }
    // 平らな面 (傾き 0・粗さ 0) では、入って出れば元の広がりに戻る
    const Vec3 n = normalize(Vec3{0.2f, 0.1f, -1.0f});
    float f = 0.0f;
    GlassBeam b{{0.0f, 0.0f, 1.0f}, {}, 0.01f};
    b = refract_beam(refract_beam(b, n, ior, 0.0f, false, 0.0f, 0.0f, f), n, ior, 0.0f, true, 0.0f, 0.0f, f);
    CHECK(b.spread == doctest::Approx(0.01f));
    CHECK(b.d.z == doctest::Approx(1.0f));
    // 粗い面は広がり、全反射は全部はね返る
    CHECK(refract_beam({{0.0f, 0.0f, 1.0f}, {}, 0.0f}, n, ior, 0.0f, false, 0.0f, 0.4f, f).spread > 0.0f);
    CHECK(reflect_beam({{0.0f, 0.0f, 1.0f}, {}, 0.0f}, n, 0.0f, 0.4f).spread == doctest::Approx(0.32f));
    refract_beam({normalize(Vec3{1.0f, 0.0f, 0.3f}), {}, 0.0f}, {0.0f, 0.0f, -1.0f}, ior, 0.0f, true, 0.0f, 0.0f, f);
    CHECK(f == 1.0f);
}

TEST_CASE("クリスタル: ライトの光る所を全部の向きで足すと、拡散の面が受ける光になる") {
    for (const float size : {0.0f, 0.1f, 0.2f}) {
        double sum = 0.0;
        constexpr int kSteps = 20000;
        for (int i = 0; i < kSteps; ++i) {
            const double angle = (i + 0.5) * kPi * 0.5 / kSteps;
            sum += crystal_light_disc(2.0f * static_cast<float>(std::sin(angle * 0.5)), size) * 2.0 * kPi * std::sin(angle) * kPi * 0.5 / kSteps;
        }
        CHECK(sum == doctest::Approx(kPi).epsilon(0.02));  // シーンのライトの明るさは ÷ π 済み
    }
}

TEST_CASE("クリスタル: 画面の点から作った光線は、その点に写る") {
    const Vec3 eye{120.0f, -340.0f, -900.0f};
    const Mat4 view_proj = perspective_px(1280.0f, 720.0f, 1100.0f, 10.0f, 10000.0f) * look_at(eye, {30.0f, 20.0f, 50.0f});
    const auto screen = [&](Vec3 p, float& depth) {
        const auto row = [&](int r) { return view_proj.m[r][0] * p.x + view_proj.m[r][1] * p.y + view_proj.m[r][2] * p.z + view_proj.m[r][3]; };
        depth = row(3);
        return Vec2{row(0) / depth, row(1) / depth};
    };
    for (const Vec2 slide : {Vec2{0.0f, 0.0f}, Vec2{-14.0f, 9.0f}}) {
        const Vec2 shift = slide.x != 0.0f ? Vec2{0.02f, -0.01f} : Vec2{0.0f, 0.0f};
        const CrystalView v = crystal_view(view_proj, eye, shift, slide);
        for (const Vec2 at : {Vec2{0.0f, 0.0f}, Vec2{0.7f, -0.4f}, Vec2{-1.0f, 1.0f}}) {
            const Vec3 d = v.dir + v.right * at.x + v.up * at.y;
            for (const float z : {200.0f, 900.0f, 4000.0f}) {
                float depth = 0.0f;
                const Vec2 p = screen(v.origin + d * z, depth);
                CHECK(depth == doctest::Approx(z).epsilon(1e-3));
                CHECK(std::abs(p.x + shift.x + slide.x / depth - at.x) < 1e-3f);
                CHECK(std::abs(p.y + shift.y + slide.y / depth - at.y) < 1e-3f);
            }
        }
    }
}

TEST_CASE("クリスタル: 光を追う画素は、どれも 1 回ずつ、近い順に並ぶ") {
    for (const auto& [w, h] : {std::pair{1, 1}, std::pair{8, 8}, std::pair{37, 21}, std::pair{64, 3}}) {
        std::vector<int> seen(static_cast<std::size_t>(w * h));
        CrystalPixel last;
        for (int i = 0; i < crystal_pixels(w, h); ++i) {
            const CrystalPixel p = crystal_pixel(i, w);
            if (i % 64 != 0) CHECK(std::max(std::abs(p.x - last.x), std::abs(p.y - last.y)) <= 7);
            last = p;
            if (p.x < w && p.y < h) ++seen[static_cast<std::size_t>(p.y * w + p.x)];
        }
        CHECK(std::all_of(seen.begin(), seen.end(), [](int n) { return n == 1; }));
    }
    CHECK(crystal_pixels(0, 10) == 0);
}

TEST_CASE("クリスタル: 光を追う仕事は、短く区切る") {
    CHECK(crystal_batches(crystal_pixels(100, 100), 8) == 1);
    CHECK(crystal_batches(crystal_pixels(1920, 1080), 16) >= 16);
    CHECK(crystal_batches(0, 0) == 1);
    CHECK(crystal_bands(100, 100, 8) == 1);
    CHECK(crystal_bands(1920, 1080, 16) >= 40);
    CHECK(crystal_bands(100000, 3, 16) == 3);  // 高さより細かくは分けられない
    CHECK(crystal_bands(0, 0, 0) == 1);
}
