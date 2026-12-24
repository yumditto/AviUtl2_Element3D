#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "text3d/environment.hpp"
#include "text3d/pbr.hpp"
#include "text3d/ray_sampling.hpp"

using namespace text3d;

namespace {
constexpr float kPi = 3.14159265358979f;
Vec3 reflect(Vec3 v, Vec3 h) { return h * (2.0f * dot(v, h)) - v; }
}  // namespace

TEST_CASE("光線のくじ: 2 の累乗個ごとに平らに散らばり、画素ごとに違う") {
    for (const std::uint32_t seed : {1u, 77u, 123456789u}) {
        const std::uint32_t mask = ray_index_mask(64);
        CHECK(mask == 63u);
        // 64 個は、縦横 8×8・64×1・1×64 のどの分け方でも、ます 1 つに 1 個ずつ
        std::vector<int> grid(64, 0), columns(64, 0), rows(64, 0);
        for (std::uint32_t i = 0; i < 64; ++i) {
            const Vec2 u = ray_random(i, mask, seed);
            REQUIRE((u.x >= 0.0f && u.x < 1.0f && u.y >= 0.0f && u.y < 1.0f));
            ++grid[static_cast<std::size_t>(u.y * 8.0f) * 8 + static_cast<std::size_t>(u.x * 8.0f)];
            ++columns[static_cast<std::size_t>(u.x * 64.0f)];
            ++rows[static_cast<std::size_t>(u.y * 64.0f)];
        }
        for (const auto& cells : {grid, columns, rows}) CHECK(std::all_of(cells.begin(), cells.end(), [](int n) { return n == 1; }));
    }
    CHECK(ray_random(3, 63, 1).x != ray_random(3, 63, 2).x);
    CHECK(ray_index_mask(1) == 0u);
    CHECK(ray_index_mask(37) == 63u);
    CHECK(ray_index_mask(1000000) == static_cast<std::uint32_t>(kMaxRayPasses) - 1u);
}

TEST_CASE("光線のくじ: 画素の中の位置は真ん中のまわりに散らばる") {
    CHECK(ray_pixel_offset(0, 1).x == 0.0f);
    Vec2 sum{};
    for (int i = 0; i < 64; ++i) {
        const Vec2 p = ray_pixel_offset(i, 64);
        CHECK((std::abs(p.x) <= 0.5f && std::abs(p.y) <= 0.5f));
        sum = {sum.x + p.x / 64.0f, sum.y + p.y / 64.0f};
    }
    CHECK(std::abs(sum.x) < 0.01f);
    CHECK(std::abs(sum.y) < 0.01f);
}

TEST_CASE("レイトレーシング: 粒を見る回と、終えてよい粒の大きさ") {
    CHECK(ray_checks(16).empty());  // 見た目のテストの 16 回は、全部の画素を最後まで描く
    CHECK(ray_checks(1).empty());
    CHECK(ray_checks(64) == std::vector<RayCheck>{{16, 8}, {24, 16}, {32, 24}, {48, 32}});
    const std::vector<RayCheck> most = ray_checks(1024);
    CHECK(most.back() == RayCheck{768, 512});
    for (std::size_t i = 1; i < most.size(); ++i) CHECK(most[i].since == most[i - 1].at);
    // 同じ重さの 2 つなら、全体の平均のずれは差の半分。片方だけなら比べられない
    CHECK(ray_noise_scale(0.25f, 0.25f) == doctest::Approx(0.5f));
    CHECK(ray_noise_scale(0.2f, 0.1f) == doctest::Approx(std::sqrt(2.0f) / 3.0f));
    CHECK(ray_noise_scale(0.0f, 0.5f) == 0.0f);
    CHECK(ray_noise_limit(128) == doctest::Approx(2.0f));
    CHECK(ray_noise_limit(32) == doctest::Approx(4.0f));
    CHECK(ray_noise_masking(0.0f) == 1.0f);
    CHECK(ray_noise_masking(13.0f) == doctest::Approx(2.0f));
    CHECK(ray_noise_masking(200.0f) == 3.0f);
    // 途中でやめても偏らない: 見る回までの番号の組が、それぞれ 2 × 2 のますに同じ数ずつ入る
    for (std::uint32_t seed = 0; seed < 20; ++seed) {
        int cell[4] = {};
        for (std::uint32_t i = 0; i < 16; ++i) {
            const Vec2 u = ray_random(i, ray_index_mask(128), seed);
            ++cell[(u.x < 0.5f ? 0 : 1) + (u.y < 0.5f ? 0 : 2)];
        }
        for (const int n : cell) CHECK(n == 4);
    }
}

TEST_CASE("拡散の向き: 余弦に比例する") {
    const Vec3 n = normalize(Vec3{0.3f, -0.8f, -0.4f});
    Vec3 t, b;
    ray_frame(n, t, b);
    CHECK(std::abs(dot(t, b)) < 1e-6f);
    CHECK(std::abs(dot(t, n)) < 1e-6f);
    CHECK(length(t) == doctest::Approx(1.0f));
    CHECK(length(b) == doctest::Approx(1.0f));
    ray_frame({0, 0, -1}, t, b);
    CHECK(length(cross(t, b)) == doctest::Approx(1.0f));

    float mean = 0.0f;
    Vec3 sum{};
    for (std::uint32_t i = 0; i < 1024; ++i) {
        const Vec3 d = sample_cosine(n, ray_random(i, 1023, 5));
        CHECK(length(d) == doctest::Approx(1.0f));
        CHECK(dot(d, n) >= -1e-6f);
        mean += dot(d, n) / 1024.0f;
        sum = sum + d * (1.0f / 1024.0f);
    }
    CHECK(mean == doctest::Approx(2.0f / 3.0f).epsilon(0.01));  // 余弦で重み付けした余弦の平均
    CHECK(length(sum - n * mean) < 0.01f);                      // 片寄らない
}

TEST_CASE("粗い鏡の向き: 確率の密度を足すと 1、重みを平均すると今の映り込みの強さになる") {
    const Vec3 n{0, 0, 1};
    for (const float rough : {0.2f, 0.5f, 0.9f}) {
        const float alpha = ray_alpha(rough);
        for (const float cos_v : {0.95f, 0.6f, 0.3f}) {
            const Vec3 v{std::sqrt(1.0f - cos_v * cos_v), 0.0f, cos_v};
            // 選んだ向きの重み = フレネル × 遮蔽の比 (Smith)。白い面 (F0 = 1) の平均は、反射の割合 (0〜1)
            float energy = 0.0f;
            constexpr int kCount = 4096;
            for (std::uint32_t i = 0; i < kCount; ++i) {
                const Vec3 h = sample_ggx_normal(n, v, alpha, ray_random(i, kCount - 1, 9));
                CHECK(length(h) == doctest::Approx(1.0f));
                CHECK(dot(h, v) > 0.0f);  // 見えている面だけ
                const Vec3 l = reflect(v, h);
                if (l.z <= 0.0f) continue;
                const float a2 = alpha * alpha;
                energy += 2.0f * l.z / (l.z + std::sqrt(a2 + (1.0f - a2) * l.z * l.z)) / static_cast<float>(kCount);
            }
            CHECK(energy <= 1.0f);
            CHECK(energy == doctest::Approx(env_brdf_approx({1, 1, 1}, rough, cos_v).x).epsilon(0.12));

            // 密度を半球の上で足すと、面の下へはね返る分を除いて 1
            double total = 0.0, below = 0.0;
            constexpr int kRows = 400, kColumns = 800;
            for (int y = 0; y < kRows; ++y) {
                const float theta = (static_cast<float>(y) + 0.5f) / kRows * kPi;
                for (int x = 0; x < kColumns; ++x) {
                    const float phi = (static_cast<float>(x) + 0.5f) / kColumns * 2.0f * kPi;
                    const Vec3 l{std::sin(theta) * std::cos(phi), std::sin(theta) * std::sin(phi), std::cos(theta)};
                    const Vec3 sum = l + v;
                    if (length(sum) < 1e-4f) continue;
                    const Vec3 h = normalize(sum);
                    if (h.z <= 0.0f || dot(h, v) <= 0.0f) continue;
                    const double p = ggx_reflection_density(cos_v, h.z, alpha) * std::sin(theta) * (kPi / kRows) * (2.0f * kPi / kColumns);
                    (l.z > 0.0f ? total : below) += p;
                }
            }
            CHECK(total + below == doctest::Approx(1.0).epsilon(0.02));
        }
    }
}

TEST_CASE("粗い鏡の向き: 粗さ 0 はぴったり鏡、わずかに粗ければわずかに散る") {
    const Vec3 n = normalize(Vec3{0.2f, -0.7f, 0.6f}), v = normalize(Vec3{0.1f, -0.2f, 0.9f});
    float spread = 0.0f;
    for (std::uint32_t i = 0; i < 64; ++i) {
        const Vec2 u = ray_random(i, 63, 3);
        CHECK(length(sample_ggx_normal(n, v, ray_alpha(0.0f), u) - n) == 0.0f);
        const float off = length(sample_ggx_normal(n, v, ray_alpha(0.03f), {u.x, u.y * 0.9f}) - n);
        CHECK(off < 0.004f);  // 裾を 1 割切ったときの一番外れた向き (約 3.2 × alpha)
        spread += off / 64.0f;
    }
    CHECK(spread > 0.0003f);
    // 密度は粗さ 0 でも有限
    CHECK(std::isfinite(ggx_reflection_density(0.9f, 1.0f, 0.0f)));
    CHECK(ggx_reflection_density(0.9f, 1.0f, 0.0f) > 1e5f);
}

TEST_CASE("ガラスの境目: 正面の反射は今の F0、すれすれと全反射は 1、屈折は行って戻ると元の向き") {
    float cos_t = 0.0f;
    CHECK(fresnel_dielectric(1.0f, 1.0f / 1.5f, cos_t) == doctest::Approx(dielectric_f0(1.5f)));
    CHECK(cos_t == doctest::Approx(1.0f));
    CHECK(fresnel_dielectric(1.0f, 1.5f, cos_t) == doctest::Approx(dielectric_f0(1.5f)));  // 中から出るときも同じ
    CHECK(fresnel_dielectric(0.001f, 1.0f / 1.5f, cos_t) > 0.98f);
    CHECK(fresnel_dielectric(0.5f, 1.5f, cos_t) == 1.0f);  // 臨界角 (約 42 度) より浅い
    CHECK(fresnel_dielectric(0.7f, 1.0f, cos_t) == doctest::Approx(0.0f));  // 屈折率 1 なら無いのと同じ
    CHECK(cos_t == doctest::Approx(0.7f));

    const Vec3 n{0, 0, -1};
    const Vec3 d = normalize(Vec3{0.6f, 0.1f, 0.5f});
    float cos_in = 0.0f, cos_out = 0.0f;
    fresnel_dielectric(dot(d, n) * -1.0f, 1.0f / 1.5f, cos_in);
    const Vec3 inner = refract_ray(d, n, 1.0f / 1.5f, -dot(d, n), cos_in);
    CHECK(length(inner) == doctest::Approx(1.0f));
    CHECK(std::sqrt(1.0f - inner.z * inner.z) == doctest::Approx(std::sqrt(1.0f - d.z * d.z) / 1.5f));  // スネルの法則
    fresnel_dielectric(-dot(inner, n), 1.5f, cos_out);
    CHECK(length(refract_ray(inner, n, 1.5f, -dot(inner, n), cos_out) - d) < 1e-3f);
    // 今の描き方の向き (refract_into) とも同じ
    CHECK(length(inner - refract_into(d * -1.0f, n, 1.0f / 1.5f)) < 1e-4f);

    CHECK(ray_ior(1.5f, 1.0f) == 1.5f);
    CHECK(ray_ior(1.5f, 0.0f) == 1.0f);
    CHECK(ray_ior(0.5f, 1.0f) == 1.0f);
    const Vec3 a = glass_absorption({0.25f, 1.0f, 0.0f}, 50.0f);
    CHECK(a.x == doctest::Approx(0.5f));
    CHECK(a.y == 1.0f);
    CHECK(a.z == 0.0f);
    CHECK(glass_absorption({0.25f, 0.5f, 0.0f}, 0.0f).z == 1.0f);
}

TEST_CASE("分散: 全部の回の平均は白で、色の真ん中のずれは今の 3 色と同じ") {
    for (const int passes : {3, 16, 37, 64, 100, 256}) {
        Vec3 sum{}, center{};
        std::vector<float> shifts;
        for (int i = 0; i < passes; ++i) {
            const RaySpectrum s = ray_spectrum(i, passes);
            CHECK((s.weight.x >= 0.0f && s.weight.y >= 0.0f && s.weight.z >= 0.0f));
            const float n = static_cast<float>(passes);
            sum = sum + s.weight * (1.0f / n);
            center = center + s.weight * (s.shift / n);
            shifts.push_back(s.shift);
        }
        CHECK(sum.x == doctest::Approx(1.0f));
        CHECK(sum.y == doctest::Approx(1.0f));
        CHECK(sum.z == doctest::Approx(1.0f));
        CHECK(center.x == doctest::Approx(-0.95f).epsilon(0.08));
        CHECK(std::abs(center.y) < 0.01f);
        CHECK(center.z == doctest::Approx(0.95f).epsilon(0.08));
        // どの波長も 1 回ずつ
        std::sort(shifts.begin(), shifts.end());
        for (std::size_t i = 1; i < shifts.size(); ++i) CHECK(shifts[i] - shifts[i - 1] == doctest::Approx(3.0f / static_cast<float>(passes)).epsilon(0.01));
    }
    CHECK(ray_spectrum(0, 1).weight.x == 1.0f);
    CHECK(ray_spectrum(0, 1).shift == 0.0f);
}

TEST_CASE("環境の縮小の段: 立体角が 4 倍で 1 段、画素より細かければ 0") {
    const float texel = 2.0f * kPi / 1024.0f;
    CHECK(environment_level(texel * texel, 1024) == doctest::Approx(0.0f));
    CHECK(environment_level(texel * texel * 16.0f, 1024) == doctest::Approx(2.0f));
    CHECK(environment_level(0.0f, 1024) == 0.0f);
    CHECK(environment_level(texel * texel, 2048) == doctest::Approx(1.0f));
}
