// 煙・雲の濃さ (M2-55)
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "text3d/volume.hpp"

using namespace text3d;

namespace {
VolumeParams cloud(VolumeShape shape = VolumeShape::Sphere) {
    VolumeParams v;
    v.shape = shape;
    v.half = {300.0f, 150.0f, 200.0f};
    v.density = 0.01f;
    v.noise = 0.8f;
    v.noise_size = 120.0f;
    return v;
}
}  // namespace

TEST_CASE("ボリューム: 範囲の外は濃さ 0、一様なら真ん中が一番濃い") {
    for (const VolumeShape shape : {VolumeShape::Box, VolumeShape::Sphere, VolumeShape::Cylinder}) {
        VolumeParams v = cloud(shape);
        for (int i = 0; i < 400; ++i) {
            const float a = static_cast<float>(i) * 2.4f, h = static_cast<float>(i) / 199.5f - 1.0f, r = std::sqrt(std::max(1.0f - h * h, 0.0f));
            const Vec3 edge{v.half.x * r * std::cos(a) * 1.001f, v.half.y * h * 1.001f, v.half.z * r * std::sin(a) * 1.001f};
            if (shape == VolumeShape::Sphere) CHECK(volume_density(v, edge) == 0.0f);
            CHECK(volume_density(v, {v.half.x * 1.001f, edge.y, edge.z}) == 0.0f);
        }
        v.noise = 0.0f;
        CHECK(volume_density(v, {}) == doctest::Approx(v.density));
        CHECK(volume_density(v, {v.half.x * 0.9f, 0.0f, 0.0f}) < v.density * 0.2f);
        v.edge = 0.0f;  // くっきり
        CHECK(volume_density(v, {v.half.x * 0.9f, 0.0f, 0.0f}) == doctest::Approx(v.density));
    }
}

TEST_CASE("ボリューム: 大きいムラと細かいムラに分けても、足せば同じ") {
    VolumeParams v = cloud();
    v.detail = 5;
    v.puff = 0.6f;
    v.noise_phase = 1.1f;
    for (int i = 0; i < 200; ++i) {
        const float t = static_cast<float>(i);
        const Vec3 p{std::sin(t) * 250.0f, std::cos(t * 1.7f) * 120.0f, std::sin(t * 0.6f) * 150.0f};
        for (int cut = 0; cut <= 5; ++cut) CHECK(volume_value(v, p, cut) + volume_fine(v, p, cut) == doctest::Approx(volume_value(v, p)).epsilon(1e-4));
    }
}

TEST_CASE("ボリューム: ムラを強くすると、すき間と濃い所に分かれる") {
    VolumeParams v = cloud(VolumeShape::Box);
    v.edge = 0.3f;
    for (const float puff : {0.0f, 1.0f}) {
        v.puff = puff;
        v.noise = 1.0f;
        int empty = 0, full = 0, total = 0;
        for (float z = -140.0f; z <= 140.0f; z += 14.0f) {
            for (float y = -100.0f; y <= 100.0f; y += 10.0f) {
                for (float x = -200.0f; x <= 200.0f; x += 10.0f) {
                    const float c = volume_cover(v, volume_value(v, {x, y, z}), volume_body(v, {x, y, z}));
                    empty += c <= 0.0f;
                    full += c >= 1.0f;
                    ++total;
                }
            }
        }
        CAPTURE(puff);
        CAPTURE(empty);
        CAPTURE(full);
        CHECK(empty > total / 50);
        CHECK(full > total / 4);
    }
}

TEST_CASE("ボリューム: 模様は 1 周の変化で戻り、画像は繰り返す") {
    const Vec3 q{3.3f, 7.8f, 11.2f};
    CHECK(volume_octave(q, 0.0f) == doctest::Approx(volume_octave(q, 6.2831853f)).epsilon(1e-4));
    const float wrap = static_cast<float>(kVolumeNoiseCells);
    CHECK(volume_octave(q, 0.7f) == doctest::Approx(volume_octave({q.x - wrap, q.y + wrap, q.z - 2.0f * wrap}, 0.7f)).epsilon(1e-3));
    float low = 0.0f, high = 0.0f;
    double sum = 0.0;
    int count = 0;
    for (float z = 0.1f; z < wrap; z += 0.61f) {
        for (float y = 0.2f; y < wrap; y += 0.53f) {
            for (float x = 0.3f; x < wrap; x += 0.47f) {
                const float n = volume_octave({x, y, z}, 0.4f);
                low = std::min(low, n);
                high = std::max(high, n);
                sum += n;
                ++count;
            }
        }
    }
    CHECK(low < -0.6f);
    CHECK(low > -1.6f);
    CHECK(high > 0.6f);
    CHECK(high < 1.6f);
    CHECK(std::abs(sum / count) < 0.03);
    // 画像を補間した値は、式の値とほぼ同じ (描画は画像を引く)
    constexpr int n = 64;
    const auto image = volume_noise_image(n);
    REQUIRE(image.size() == static_cast<std::size_t>(n) * n * n * 2);
    const auto at = [&](int x, int y, int z) {
        const auto w = [](int v) { return static_cast<std::size_t>((v % n + n) % n); };
        return static_cast<float>(image[(w(z) * n * n + w(y) * n + w(x)) * 2]) / 32767.0f;
    };
    float worst = 0.0f;
    for (int i = 0; i < 300; ++i) {
        const Vec3 p{std::fmod(static_cast<float>(i) * 0.731f, wrap), std::fmod(static_cast<float>(i) * 1.37f, wrap), std::fmod(static_cast<float>(i) * 2.11f, wrap)};
        const float s = static_cast<float>(n) / wrap;
        const float x = p.x * s - 0.5f, y = p.y * s - 0.5f, z = p.z * s - 0.5f;
        const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y)), iz = static_cast<int>(std::floor(z));
        float v = 0.0f;
        for (int k = 0; k < 8; ++k) {
            const int ox = k & 1, oy = (k >> 1) & 1, oz = k >> 2;
            const float fx = x - static_cast<float>(ix), fy = y - static_cast<float>(iy), fz = z - static_cast<float>(iz);
            v += at(ix + ox, iy + oy, iz + oz) * (ox ? fx : 1.0f - fx) * (oy ? fy : 1.0f - fy) * (oz ? fz : 1.0f - fz);
        }
        worst = std::max(worst, std::abs(v * 1.6f - volume_octave(p, 0.0f)));
    }
    CHECK(worst < 0.15f);
}

TEST_CASE("ボリューム: 視線が範囲を通る所") {
    for (const VolumeShape shape : {VolumeShape::Box, VolumeShape::Sphere, VolumeShape::Cylinder}) {
        VolumeParams v = cloud(shape);
        float a = 0.0f, b = 0.0f;
        REQUIRE(volume_span(v, {0.0f, 0.0f, -1000.0f}, {0.0f, 0.0f, 1.0f}, a, b));
        CHECK(a == doctest::Approx(800.0f));
        CHECK(b == doctest::Approx(1200.0f));
        REQUIRE(volume_span(v, {}, {1.0f, 0.0f, 0.0f}, a, b));  // 中から
        CHECK(a == 0.0f);
        CHECK(b == doctest::Approx(300.0f));
        CHECK_FALSE(volume_span(v, {0.0f, 0.0f, 1000.0f}, {0.0f, 0.0f, 1.0f}, a, b));    // 後ろにある
        CHECK_FALSE(volume_span(v, {0.0f, 160.0f, -1000.0f}, {0.0f, 0.0f, 1.0f}, a, b));  // 外れる
        // 通る所の外には濃さが無い
        const Vec3 o{-700.0f, 260.0f, -500.0f}, d = normalize(Vec3{0.72f, -0.24f, 0.55f});
        REQUIRE(volume_span(v, o, d, a, b));
        v.noise = 0.0f;
        for (float t = 0.0f; t < 2000.0f; t += 5.0f) {
            const bool inside = t > a && t < b;
            CHECK((volume_density(v, o + d * t) > 0.0f) == inside);
        }
    }
}

TEST_CASE("ボリューム: 直線で変わる間の割合の平均") {
    for (const float a : {-2.0f, -0.3f, 0.0f, 0.4f, 1.0f, 1.7f}) {
        for (const float b : {-1.0f, 0.0f, 0.4005f, 0.9f, 3.0f}) {
            double sum = 0.0;
            for (int i = 0; i < 2000; ++i) sum += std::clamp(a + (b - a) * (static_cast<float>(i) + 0.5f) / 2000.0f, 0.0f, 1.0f);
            CHECK(volume_cover_mean(a, b) == doctest::Approx(sum / 2000.0).epsilon(0.002));
        }
    }
}

TEST_CASE("ボリューム: 格子の大きさ") {
    VolumeParams v = cloud(VolumeShape::Box);  // 600×300×400
    v.half = {400.0f, 100.0f, 4.0f};
    v.detail = 6;
    int before = 0;
    for (const FogQuality q : {FogQuality::Light, FogQuality::Standard, FogQuality::High}) {
        const VolumeGrid g = volume_grid(q, v);
        CHECK(g.cells[0] > before);
        before = g.cells[0];
        CHECK(g.cells[1] == g.cells[0] / 4);  // 升目はほぼ立方体
        CHECK(g.cells[2] >= 8);
        CHECK(g.lit[0] < g.cells[0]);
        CHECK(g.steps > g.shadow_steps);
    }
    // 細かいムラほど、格子に入る段が減る
    v.noise_size = 800.0f;
    const int all = volume_grid(FogQuality::Standard, v).split;
    v.noise_size = 50.0f;
    const int few = volume_grid(FogQuality::Standard, v).split;
    v.noise_size = 10.0f;
    CHECK(all == 6);
    CHECK(few == 2);
    CHECK(volume_grid(FogQuality::Standard, v).split == 0);
}

TEST_CASE("ボリューム: 値の格子を使い回せるか") {
    const VolumeParams v = cloud();
    VolumeParams w = v;
    w.density = 0.5f;
    CHECK(same_volume_value(v, w));  // 濃さは描くときに掛ける
    w.noise_offset.y = 3.0f;
    CHECK_FALSE(same_volume_value(v, w));
    VolumeParams plain = v;
    plain.noise = w.noise = 0.0f;
    CHECK(same_volume_value(plain, w));  // ムラを使わなければ、模様の値は関係しない
    w.half.x += 1.0f;
    CHECK_FALSE(same_volume_value(plain, w));
}
