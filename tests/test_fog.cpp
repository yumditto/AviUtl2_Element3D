// 霧と光の筋 (M2-54) のテスト
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <random>

#include "text3d/fog.hpp"

using namespace text3d;

namespace {
constexpr float kPi = 3.14159265358979f;

// 奥行きの区切りごとに進めた結果 (シェーダの fog_volume.hlsl と同じ手順)
FogSample march(const FogParams& f, const FogSlices& s, int slices, Vec3 dir, Vec3 light, float until) {
    FogSample out;
    for (int k = 0; k < slices; ++k) {
        const float a = fog_slice_depth(s, static_cast<float>(k) / static_cast<float>(slices));
        const float b = std::min(fog_slice_depth(s, static_cast<float>(k + 1) / static_cast<float>(slices)), until);
        if (b <= a) break;
        out = fog_step(out, fog_density(f, dir * ((a + b) * 0.5f)), light, b - a);
    }
    return out;
}
}  // namespace

TEST_CASE("霧: 濃さは 1000 px 先の物が隠れる割合で決まる") {
    for (const float cover : {0.1f, 0.3f, 0.9f}) {
        CHECK(std::exp(-fog_density_from_cover(cover) * kFogCoverDistance) == doctest::Approx(1.0f - cover).epsilon(1e-4));
    }
    CHECK(fog_density_from_cover(0.0f) == 0.0f);
    CHECK(fog_density_from_cover(-1.0f) == 0.0f);
    CHECK(std::isfinite(fog_density_from_cover(1.0f)));  // 100% でも無限大にしない
    CHECK(fog_density_from_cover(NAN) == 0.0f);
}

TEST_CASE("霧: 一様な霧は、区切りの数によらず式のとおり") {
    FogParams f;
    f.density = fog_density_from_cover(0.5f);
    const FogSlices s{0.0f, 5000.0f};
    const Vec3 light{0.8f, 0.5f, 0.2f};
    for (const int n : {8, 40, 96}) {
        for (const float d : {300.0f, 1000.0f, 5000.0f}) {
            const FogSample r = march(f, s, n, {0.0f, 0.0f, 1.0f}, light, d);
            const float t = std::exp(-f.density * d);
            CHECK(r.through == doctest::Approx(t).epsilon(1e-3));
            CHECK(r.light.x == doctest::Approx(0.8f * (1.0f - t)).epsilon(1e-3));
            CHECK(r.light.z == doctest::Approx(0.2f * (1.0f - t)).epsilon(1e-3));
        }
    }
}

TEST_CASE("霧: 奥行きの区切りは手前ほど細かく、行って戻れる") {
    for (const FogSlices& s : {FogSlices{0.0f, 5000.0f}, FogSlices{800.0f, 3000.0f}, FogSlices{0.0f, 100000.0f}}) {
        CHECK(fog_slice_depth(s, 0.0f) == doctest::Approx(s.first));
        CHECK(fog_slice_depth(s, 1.0f) == doctest::Approx(s.last).epsilon(1e-3));
        float before = s.first, thin = 0.0f;
        for (int i = 1; i <= 64; ++i) {
            const float w = static_cast<float>(i) / 64.0f, z = fog_slice_depth(s, w);
            CHECK(z - before > thin);
            thin = (z - before) * 0.999f;
            before = z;
            CHECK(fog_slice_coord(s, z) == doctest::Approx(w).epsilon(1e-3));
        }
        CHECK(fog_slice_coord(s, s.first - 100.0f) == 0.0f);
        CHECK(fog_slice_coord(s, s.last * 3.0f) == 1.0f);
    }
}

TEST_CASE("霧: 高さで薄くなる") {
    FogParams f;
    f.density = 0.001f;
    f.height_base = 200.0f;
    f.height_fade = 400.0f;
    CHECK(fog_density(f, {0.0f, 500.0f, 0.0f}) == doctest::Approx(0.001f));  // 基準より下 (+Y) は変わらない
    CHECK(fog_density(f, {0.0f, 200.0f, 0.0f}) == doctest::Approx(0.001f));
    CHECK(fog_density(f, {0.0f, -200.0f, 0.0f}) == doctest::Approx(0.001f * std::exp(-3.0f)));  // 400 上で約 5%
    f.height_fade = 0.0f;
    CHECK(fog_density(f, {0.0f, -5000.0f, 0.0f}) == doctest::Approx(0.001f));
}

TEST_CASE("霧: ムラは平均の濃さを変えず、つながっていて、変化は 1 周で戻る") {
    std::mt19937 rng(3);
    std::uniform_real_distribution<float> u(-50.0f, 50.0f);
    double sum = 0.0;
    float lo = 9.0f, hi = -9.0f;
    int clear = 0;
    constexpr int kCount = 20000;
    for (int i = 0; i < kCount; ++i) {
        const Vec3 q{u(rng), u(rng), u(rng)};
        const float n = fog_noise(q, 0.0f);
        sum += n;
        lo = std::min(lo, n);
        hi = std::max(hi, n);
        clear += n < 0.25f ? 1 : 0;
        CHECK(std::abs(fog_noise(q + Vec3{1e-3f, 0.0f, 0.0f}, 0.0f) - n) < 0.05f);
        if (i < 200) CHECK(fog_noise(q, 2.0f * kPi) == doctest::Approx(n).epsilon(1e-3));
    }
    CHECK(sum / kCount == doctest::Approx(1.0).epsilon(0.03));
    CHECK(lo >= 0.0f);
    CHECK(hi <= 2.0f);
    CHECK(clear > kCount / 50);  // 切れ間ができる
    // ずらす量は px (模様の大きさに関係なく、その距離だけ動く)
    FogParams f;
    f.density = 0.001f;
    f.noise = 1.0f;
    f.noise_size = 300.0f;
    const Vec3 p{40.0f, -70.0f, 900.0f}, move{120.0f, -30.0f, 5.0f};
    FogParams g = f;
    g.noise_offset = move;
    CHECK(fog_density(g, p + move) == doctest::Approx(fog_density(f, p)).epsilon(1e-3));
    f.noise = 0.0f;
    CHECK(fog_density(f, p) == doctest::Approx(0.001f));
}

TEST_CASE("霧: 散らす向きの偏りは、全部の向きの合計を変えない") {
    CHECK(fog_phase(0.3f, 0.0f) == doctest::Approx(1.0f));
    for (const float g : {-0.4f, 0.3f, 0.8f}) {
        double sum = 0.0;
        constexpr int kSteps = 20000;
        for (int i = 0; i < kSteps; ++i) sum += fog_phase(-1.0f + 2.0f * (static_cast<float>(i) + 0.5f) / kSteps, g);
        CHECK(sum / kSteps == doctest::Approx(1.0).epsilon(0.01));
        CHECK((fog_phase(1.0f, g) > fog_phase(-1.0f, g)) == (g > 0.0f));
    }
    CHECK(std::isfinite(fog_phase(1.0f, 1.0f)));
}

TEST_CASE("霧: 掛けた霧を、手前の分だけ取り除ける") {
    FogSample near_part{{0.1f, 0.05f, 0.02f}, 0.7f};
    const Vec3 color{0.4f, 0.3f, 0.9f};
    // 奥まで = 手前 + その先
    const FogSample rest{{0.2f, 0.1f, 0.05f}, 0.5f};
    const FogSample whole{near_part.light + rest.light * near_part.through, near_part.through * rest.through};
    for (const float alpha : {1.0f, 0.4f, 0.0f}) {
        const FogPixel c{color * alpha, alpha};
        const FogPixel back = fog_remove(near_part, fog_cover(whole, c)), want = fog_cover(rest, c);
        CHECK(back.color.x == doctest::Approx(want.color.x));
        CHECK(back.color.y == doctest::Approx(want.color.y));
        CHECK(back.color.z == doctest::Approx(want.color.z));
        CHECK(back.alpha == doctest::Approx(want.alpha));
        // 重ねる面 (over) に掛けてから、何も無い所の霧の上に重ねても同じ
        const FogPixel over = fog_over(whole, c), empty = fog_cover(whole, {});
        const FogPixel all = fog_cover(whole, c);
        CHECK(over.color.x + empty.color.x * (1.0f - alpha) == doctest::Approx(all.color.x));
        CHECK(over.alpha + empty.alpha * (1.0f - alpha) == doctest::Approx(all.alpha));
    }
    CHECK(fog_over(whole, {}).color.x == 0.0f);  // 何も無い画素 (α = 0) には足さない
}

TEST_CASE("霧: 格子の大きさ") {
    const FogGrid light = fog_grid(FogQuality::Light, 1920, 1080), standard = fog_grid(FogQuality::Standard, 1920, 1080),
                  high = fog_grid(FogQuality::High, 1920, 1080);
    CHECK(light.width == 240);
    CHECK(light.height == 135);
    CHECK(standard.width == 480);
    CHECK(standard.height == 270);
    CHECK(high.width == 640);
    CHECK(high.height == 360);
    CHECK(light.slices < standard.slices);
    CHECK(standard.slices < high.slices);
    const FogGrid big = fog_grid(FogQuality::High, 7680, 4320);  // 大きな絵でも GPU のメモリを使いすぎない
    CHECK(big.width == 640);
    CHECK(big.height == 360);
    CHECK(fog_grid(FogQuality::Light, 1, 1).width == 1);
}
