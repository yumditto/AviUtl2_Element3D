#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

#include "text3d/bloom.hpp"
#include "text3d/environment.hpp"
#include "text3d/lighting.hpp"
#include "text3d/pbr.hpp"

using namespace text3d;

TEST_CASE("ブルーム: 段の数と大きさ") {
    CHECK(bloom_level_size(1920, 0) == 960);
    CHECK(bloom_level_size(1920, 3) == 120);
    CHECK(bloom_level_size(3, 4) == 1);
    // 1080 → 540, 270, 135, 67, 33, 16, 8 の 7 段
    CHECK(bloom_level_count(1920, 1080, 8) == 7);
    CHECK(bloom_level_count(1920, 1080, 3) == 3);
    CHECK(bloom_level_count(4, 4, 8) == 1);
}

TEST_CASE("ブルーム: しきい値より暗い所はにじまない") {
    CHECK(bloom_prefilter({0.2f, 0.2f, 0.2f}, 1.0f, 0.0f).x == doctest::Approx(0.0f));
    const Vec3 bright = bloom_prefilter({3.0f, 1.5f, 0.0f}, 1.0f, 0.5f);
    CHECK(bright.x == doctest::Approx(2.0f));  // 超えた分 (3 - 1) が、色の比を保って残る
    CHECK(bright.y == doctest::Approx(1.0f));
    // しきい値の近くはなめらか (knee の中では 0 より大きく、超えた分より大きい)
    const Vec3 soft = bloom_prefilter({1.0f, 1.0f, 1.0f}, 1.0f, 0.5f);
    CHECK(soft.x > 0.0f);
    CHECK(soft.x < 0.5f);
}

TEST_CASE("ブルーム: 双線形補間は D3D の LINEAR + CLAMP と同じ") {
    HdrImage img(2, 1);
    img.at(0, 0) = {0, 0, 0, 0};
    img.at(1, 0) = {1, 1, 1, 1};
    CHECK(sample_bilinear(img, 0.25f, 0.5f).x == doctest::Approx(0.0f));
    CHECK(sample_bilinear(img, 0.5f, 0.5f).x == doctest::Approx(0.5f));
    CHECK(sample_bilinear(img, 0.0f, 0.5f).x == doctest::Approx(0.0f));  // 端は止める
    CHECK(sample_bilinear(img, 1.0f, 0.5f).x == doctest::Approx(1.0f));
}

TEST_CASE("ブルーム: 縮小・拡大は一様な画像を変えない") {
    HdrImage img(16, 8);
    std::fill(img.pixels.begin(), img.pixels.end(), Vec4{2.0f, 1.0f, 0.5f, 1.0f});
    const HdrImage d = bloom_downsample(img, 8, 4);
    CHECK(d.at(3, 2).x == doctest::Approx(2.0f));
    const HdrImage u = bloom_upsample(d, 16, 8);
    CHECK(u.at(0, 0).y == doctest::Approx(1.0f));
    CHECK(u.at(15, 7).z == doctest::Approx(0.5f));
}

TEST_CASE("ブルーム: 明るい点の周りに光がにじみ、文字の外の不透明度が上がる") {
    HdrImage img(64, 64);
    for (int y = 30; y < 34; ++y) {
        for (int x = 30; x < 34; ++x) img.at(x, y) = {20.0f, 4.0f, 20.0f, 1.0f};  // 紫に強く光る
    }
    BloomParams bp;
    bp.intensity = 1.0f;
    bp.threshold = 1.0f;
    HdrImage out = img;
    apply_bloom(out, bp);
    // 点から離れた所 (元は透明) に、紫の光と不透明度が出る
    const Vec4 near = out.at(38, 32);
    CHECK(near.x > 0.0f);
    CHECK(near.x > near.y);
    CHECK(near.w > 0.0f);
    CHECK(near.w <= 1.0f);
    // 遠いほど弱い
    CHECK(out.at(44, 32).x < near.x);
    // 中心は元より明るい
    CHECK(out.at(31, 31).x > 20.0f);
    // 強さ 0 なら変わらない
    HdrImage same = img;
    bp.intensity = 0.0f;
    apply_bloom(same, bp);
    CHECK(same.at(38, 32).w == doctest::Approx(0.0f));
}

TEST_CASE("ブルーム: 合成は乗算済みα") {
    const Vec4 a = bloom_composite({0, 0, 0, 0}, {0.5f, 0.25f, 0.0f});
    CHECK(a.w == doctest::Approx(0.5f));
    CHECK(a.x == doctest::Approx(0.5f));
    const Vec4 b = bloom_composite({0.3f, 0.3f, 0.3f, 1.0f}, {0.5f, 0.0f, 0.0f});
    CHECK(b.w == doctest::Approx(1.0f));
    CHECK(b.x == doctest::Approx(0.8f));
}

TEST_CASE("発光: 光が当たらなくても emission の分だけ明るい") {
    PbrMaterial m = preset_material(MaterialPreset::BlackPlastic);
    EnvMips env;
    EnvImage black;
    black.width = 8;
    black.height = 4;
    black.texels.assign(32, Vec3{0, 0, 0});
    env.levels = {black};
    LightingParams lp;
    lp.key_light = 0.0f;
    const Vec3 dark = shade_surface(m, {0, 0, -1}, {0, 0, -1}, env, lp);
    m.emission = {2.0f, 0.0f, 1.0f};
    const Vec3 lit = shade_surface(m, {0, 0, -1}, {0, 0, -1}, env, lp);
    CHECK(lit.x - dark.x == doctest::Approx(2.0f * lp.exposure));
    CHECK(lit.y - dark.y == doctest::Approx(0.0f));
    CHECK(lit.z - dark.z == doctest::Approx(1.0f * lp.exposure));
}

TEST_CASE("グリント: 筋の向きと減衰") {
    GlintParams gp;
    gp.rays = 4;
    gp.angle_deg = 0.0f;
    const Vec2f d0 = glint_ray_direction(gp, 0);
    const Vec2f d1 = glint_ray_direction(gp, 1);
    CHECK(d0.x == doctest::Approx(1.0f));
    CHECK(d1.y == doctest::Approx(1.0f));  // 90 度 (y 下なので下向き)
    gp.length = 0.1f;
    const float a = glint_attenuation(gp, 500);  // 50 画素で 5%
    CHECK(std::pow(a, 50.0f) == doctest::Approx(0.05f).epsilon(1e-3));
    gp.length = 0.0f;
    CHECK(glint_attenuation(gp, 500) == doctest::Approx(0.0f));
}

TEST_CASE("グリント: 4 回のパスで距離 n に a^n の重みで伸びる") {
    // 1 行の画像の左端の点を右へ伸ばす
    HdrImage img(300, 1);
    img.at(0, 0) = {1, 1, 1, 0};
    const float a = 0.97f;
    HdrImage cur = img;
    int step = 1;
    for (int p = 0; p < kGlintPasses; ++p) {
        cur = glint_streak_pass(cur, {1.0f, 0.0f}, step, a, 1.0f);
        step *= 4;
    }
    CHECK(cur.at(0, 0).x == doctest::Approx(1.0f));
    CHECK(cur.at(1, 0).x == doctest::Approx(a));
    CHECK(cur.at(37, 0).x == doctest::Approx(std::pow(a, 37.0f)).epsilon(1e-4));
    CHECK(cur.at(200, 0).x == doctest::Approx(std::pow(a, 200.0f)).epsilon(1e-3));
}

TEST_CASE("グリント: 明るい点から十字に筋が出る (斜めには出ない)") {
    HdrImage img(128, 128);
    for (int y = 62; y < 66; ++y) {
        for (int x = 62; x < 66; ++x) img.at(x, y) = {30.0f, 30.0f, 30.0f, 1.0f};
    }
    GlintParams gp;
    gp.intensity = 1.0f;
    gp.rays = 4;
    gp.angle_deg = 0.0f;
    gp.length = 0.3f;
    HdrImage out = img;
    apply_glow(out, BloomParams{}, gp);
    const float right = out.at(90, 64).x;
    const float up = out.at(64, 38).x;
    const float diag = out.at(84, 84).x;
    CHECK(right > 0.01f);
    CHECK(up > 0.01f);
    CHECK(diag < right * 0.1f);
    CHECK(out.at(90, 64).w > 0.0f);
}

TEST_CASE("グリント: 明るい線から間隔をあけた点だけが残る") {
    HdrImage img(256, 64);
    for (int x = 20; x < 236; ++x) {
        for (int y = 30; y < 34; ++y) img.at(x, y) = {10.0f, 10.0f, 10.0f, 1.0f};  // 横に長いハイライト
    }
    GlintParams gp;
    gp.threshold = 2.0f;
    gp.spacing = 0.25f;  // 1/2 の高さ 32 × 0.25 = 半径 8
    CHECK(glint_spacing_radius(gp, 32) == 8);
    const HdrImage src = glint_source(img, gp);
    std::vector<int> xs;
    for (int y = 0; y < src.height; ++y) {
        for (int x = 0; x < src.width; ++x) {
            if (src.at(x, y).x > 0.0f) xs.push_back(x);
        }
    }
    CHECK(xs.size() >= 4);
    CHECK(xs.size() <= 16);  // 線の長さ 108 / 間隔 8 程度
    // どの 2 点も半径より離れている (同じ行・列の窓に 2 点入らない)
    for (size_t i = 0; i < xs.size(); ++i) {
        for (size_t j = i + 1; j < xs.size(); ++j) {
            if (std::abs(xs[i] - xs[j]) <= 8) {
                // 同じ x 付近なら別の行のはず (この画像は 2 行しかないので起きない)
                CHECK(false);
            }
        }
    }
    // 間隔 0 なら全部残る
    gp.spacing = 0.0f;
    const HdrImage all = glint_source(img, gp);
    int count = 0;
    for (const Vec4& p : all.pixels) count += p.x > 0.0f ? 1 : 0;
    CHECK(count > 150);
}
