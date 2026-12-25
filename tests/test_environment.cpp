#include <doctest.h>

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "text3d/environment.hpp"

using namespace text3d;

namespace {

std::vector<std::uint8_t> header(const std::string& text) { return std::vector<std::uint8_t>(text.begin(), text.end()); }

void append(std::vector<std::uint8_t>& v, std::initializer_list<int> bytes) {
    for (int b : bytes) v.push_back(static_cast<std::uint8_t>(b));
}

bool finite_nonneg(Vec3 c) {
    return std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z) && c.x >= 0.0f && c.y >= 0.0f && c.z >= 0.0f;
}

float luminance_like(Vec3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }

Vec3 mean(const EnvImage& img) {
    Vec3 s{};
    for (const Vec3& t : img.texels) s = s + t;
    return s * (1.0f / static_cast<float>(img.texels.size()));
}

}  // namespace

TEST_CASE("環境の種類: どれも有限で負にならず、互いに違う") {
    std::vector<EnvImage> imgs;
    for (int p = 0; p < kEnvPresetCount; ++p) {
        const EnvImage img = make_preset_environment(static_cast<EnvPreset>(p), 64);
        CHECK(img.width == 64);
        CHECK(img.height == 32);
        for (const Vec3& t : img.texels) REQUIRE(finite_nonneg(t));
        // どれも何かしら明るい所がある (真っ黒ではない)
        float peak = 0.0f;
        for (const Vec3& t : img.texels) peak = std::max(peak, std::max(t.x, std::max(t.y, t.z)));
        CHECK(peak > 0.5f);
        imgs.push_back(img);
    }
    for (size_t a = 0; a < imgs.size(); ++a) {
        for (size_t b = a + 1; b < imgs.size(); ++b) {
            float diff = 0.0f;
            for (size_t i = 0; i < imgs[a].texels.size(); ++i) diff += length(imgs[a].texels[i] - imgs[b].texels[i]);
            CHECK(diff > 1.0f);
        }
    }
    // スタジオは従来の studio_radiance と同じ
    const EnvImage studio = make_studio_environment(64);
    const EnvImage preset = make_preset_environment(EnvPreset::Studio, 64);
    for (size_t i = 0; i < studio.texels.size(); ++i) CHECK(length(studio.texels[i] - preset.texels[i]) < 1e-6f);
    // 暖色は赤が青より強く、ネオンと黒バックは平均が暗い
    const Vec3 warm = mean(imgs[1]);
    CHECK(warm.x > warm.z * 1.3f);
    CHECK(luminance_like(mean(imgs[2])) < luminance_like(mean(imgs[0])));
}

TEST_CASE("Radiance HDR: 平らな形式を読む") {
    auto bytes = header("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\nEXPOSURE=1.0\n\n-Y 2 +X 2\n");
    // (128,128,128,129) = 約 1.0、(0,0,0,0) = 0、(64,128,192,130) = 約 (1,2,3)、(255,0,0,128)
    append(bytes, {128, 128, 128, 129, 0, 0, 0, 0, 64, 128, 192, 130, 255, 0, 0, 128});
    EnvImage img;
    std::string err;
    REQUIRE(parse_radiance_hdr(bytes, img, &err));
    CHECK(img.width == 2);
    CHECK(img.height == 2);
    CHECK(img.at(0, 0).x == doctest::Approx(1.0f).epsilon(0.01));
    CHECK(img.at(1, 0).y == 0.0f);
    CHECK(img.at(0, 1).x == doctest::Approx(1.0f).epsilon(0.01));
    CHECK(img.at(0, 1).y == doctest::Approx(2.0f).epsilon(0.01));
    CHECK(img.at(0, 1).z == doctest::Approx(3.0f).epsilon(0.01));
    CHECK(img.at(1, 1).x == doctest::Approx(255.5f / 256.0f).epsilon(0.001));
}

TEST_CASE("Radiance HDR: 新しい RLE を読む") {
    auto bytes = header("#?RGBE\n\n-Y 1 +X 8\n");  // FORMAT 行なしも RGBE とみなす
    append(bytes, {2, 2, 0, 8});
    append(bytes, {128 + 8, 128});                          // R: 8 個とも 128
    append(bytes, {8, 0, 16, 32, 48, 64, 80, 96, 112});     // G: そのまま 8 個
    append(bytes, {128 + 3, 64, 5, 1, 2, 3, 4, 5});         // B: 3 個の繰り返し + 5 個そのまま
    append(bytes, {128 + 8, 129});                          // E: 8 個とも 129
    EnvImage img;
    std::string err;
    REQUIRE_MESSAGE(parse_radiance_hdr(bytes, img, &err), err);
    REQUIRE(img.width == 8);
    REQUIRE(img.height == 1);
    for (int x = 0; x < 8; ++x) {
        const Vec3 c = img.at(x, 0);
        CHECK(c.x == doctest::Approx(128.5f / 128.0f));
        CHECK(c.y == doctest::Approx((16.0f * static_cast<float>(x) + 0.5f) / 128.0f));
        const float b = x < 3 ? 64.0f : static_cast<float>(x - 2);
        CHECK(c.z == doctest::Approx((b + 0.5f) / 128.0f));
    }
}

TEST_CASE("Radiance HDR: 壊れたファイルは理由付きで失敗する") {
    EnvImage img;
    std::string err;
    CHECK_FALSE(parse_radiance_hdr(header("P6\n2 2\n255\n"), img, &err));
    CHECK_FALSE(err.empty());
    err.clear();
    CHECK_FALSE(parse_radiance_hdr(header("#?RADIANCE\nFORMAT=32-bit_rle_xyze\n\n-Y 1 +X 1\n...."), img, &err));
    CHECK_FALSE(err.empty());
    err.clear();
    CHECK_FALSE(parse_radiance_hdr(header("#?RADIANCE\n\n+Y 1 +X 1\n...."), img, &err));
    CHECK_FALSE(err.empty());
    err.clear();
    // 画素が足りない
    CHECK_FALSE(parse_radiance_hdr(header("#?RADIANCE\n\n-Y 2 +X 2\n12345678"), img, &err));
    CHECK_FALSE(err.empty());
    // RLE の長さが行を超える
    auto bad = header("#?RADIANCE\n\n-Y 1 +X 8\n");
    append(bad, {2, 2, 0, 8, 128 + 9, 1});
    CHECK_FALSE(parse_radiance_hdr(bad, img, &err));
    CHECK(img.texels.size() <= 8);
}

TEST_CASE("8 ビット sRGB からリニアへ") {
    const std::vector<std::uint8_t> rgba = {0, 128, 255, 255, 255, 255, 255, 0, /* 行の余り */ 9, 9, 9, 9};
    const EnvImage img = environment_from_srgb8(rgba.data(), 2, 1, 12);
    REQUIRE(img.width == 2);
    CHECK(img.at(0, 0).x == 0.0f);
    CHECK(img.at(0, 0).y == doctest::Approx(0.2158f).epsilon(0.01));
    CHECK(img.at(0, 0).z == doctest::Approx(1.0f));
    CHECK(img.at(1, 0).x == doctest::Approx(1.0f));
}

TEST_CASE("正距円筒の作り直し: 大きさと平均の明るさを保つ") {
    const EnvImage src = make_preset_environment(EnvPreset::Sky, 512);
    const EnvImage small = resample_equirect(src, 64);
    CHECK(small.width == 64);
    CHECK(small.height == 32);
    const EnvImage big = resample_equirect(make_preset_environment(EnvPreset::Studio, 16), 100);
    CHECK(big.width == 100);
    CHECK(big.height == 50);
    // 一様な画像は一様なまま。縦横比が 2:1 でない画像も 2:1 にする
    EnvImage odd;
    odd.width = 30;
    odd.height = 7;
    odd.texels.assign(30 * 7, Vec3{0.25f, 0.5f, 2.0f});
    const EnvImage fixed = resample_equirect(odd, 32);
    CHECK(fixed.height == 16);
    for (const Vec3& t : fixed.texels) CHECK(length(t - Vec3{0.25f, 0.5f, 2.0f}) < 1e-5f);
    // 縮めても全体の明るさはだいたい同じ (緯度で重み付けしない単純平均)
    const float a = luminance_like(mean(src));
    const float b = luminance_like(mean(small));
    CHECK(b == doctest::Approx(a).epsilon(0.08));
}

TEST_CASE("プリフィルタした環境には毎回違う番号が付く") {
    const EnvImage img = make_preset_environment(EnvPreset::Dark, 32);
    const EnvMips a = prefilter_environment(img, 3, 8);
    const EnvMips b = prefilter_environment(img, 3, 8);
    CHECK(a.id != 0);
    CHECK(b.id != 0);
    CHECK(a.id != b.id);
}

TEST_CASE("8 ビット画像の明るい所を持ち上げる") {
    EnvImage img;
    img.width = 4;
    img.height = 1;
    img.texels = {{0.2f, 0.2f, 0.2f}, {0.6f, 0.5f, 0.1f}, {0.8f, 0.8f, 0.8f}, {1.0f, 0.5f, 0.0f}};
    expand_ldr_highlights(img, 3.0f);
    CHECK(img.texels[0].x == doctest::Approx(0.2f));  // 暗い所はそのまま
    CHECK(img.texels[1].x == doctest::Approx(0.6f));
    CHECK(img.texels[2].x > 0.8f);
    CHECK(img.texels[2].x < 4.0f * 0.8f);
    CHECK(img.texels[3].x == doctest::Approx(4.0f));  // 白は 1 + gain 倍
    CHECK(img.texels[3].y == doctest::Approx(2.0f));  // 色の比は保つ
    CHECK(img.texels[3].z == 0.0f);
}

TEST_CASE("環境マップの座標の変化: 差分と合い、真上・真下では横の伸びを止める") {
    for (const Vec3 raw : {Vec3{0.3f, 0.2f, -0.9f}, Vec3{-0.7f, -0.5f, 0.4f}, Vec3{0.8f, 0.6f, 0.1f}}) {
        const Vec3 dir = normalize(raw);
        for (const Vec3 step : {Vec3{0.004f, 0.0f, 0.001f}, Vec3{-0.001f, 0.003f, 0.002f}}) {
            const Vec3 next = normalize(dir + step);
            const Vec2 a = direction_to_equirect(dir), b = direction_to_equirect(next);
            const Vec2 g = equirect_gradient(dir, next - dir);
            CHECK(g.x == doctest::Approx(b.x - a.x).epsilon(0.02));
            CHECK(g.y == doctest::Approx(b.y - a.y).epsilon(0.02));
        }
    }
    const Vec2 pole = equirect_gradient({0.0f, -1.0f, 0.0f}, {0.01f, 0.0f, 0.0f});
    CHECK(std::isfinite(pole.x));
    CHECK(std::abs(equirect_gradient(normalize({0.0f, -1.0f, -0.01f}), {0.01f, 0.0f, 0.0f}).x) < 0.01f);
}

TEST_CASE("1 画素が映す範囲をならして読む: 範囲が 0 か、粗さが 1 段目より上なら前と同じ") {
    const EnvMips env = prefilter_environment(make_studio_environment(128), 6, 16);
    REQUIRE(env.mirror_mips.size() >= 4);
    CHECK(env.mirror_mips[0].width == 64);
    CHECK(env.mirror_mips[1].width == 32);
    const EnvFootprint wide{{0.2f, 0.0f, 0.1f}, {0.0f, 0.1f, 0.0f}};
    for (int i = 0; i < 40; ++i) {
        const Vec3 dir = equirect_to_direction(static_cast<float>(i) * 0.137f, 0.02f + 0.024f * static_cast<float>(i));
        for (const float rough : {0.0f, 0.05f, 0.19f, 0.2f, 0.5f, 1.0f}) {
            CHECK(length(env.sample(dir, rough, {}) - env.sample(dir, rough)) < 1e-3f);
            if (rough >= 0.2f) CHECK(length(env.sample(dir, rough, wide) - env.sample(dir, rough)) < 1e-6f);
        }
    }
}

TEST_CASE("鏡の縮小版: 太陽の強さが広い範囲を真っ白にしない") {
    EnvImage img = make_preset_environment(EnvPreset::Dark, 64);
    const EnvMips plain = prefilter_environment(img, 3, 8);
    img.texels[64 * 10 + 20] = {140000.0f, 70000.0f, 0.0f};
    const EnvMips env = prefilter_environment(img, 3, 8);
    CHECK(env.levels[0].at(20, 10).x == 140000.0f);  // 元の大きさはそのまま
    const Vec3 half = env.mirror_mips[0].at(10, 5);
    CHECK(half.x == doctest::Approx(250.0f).epsilon(0.05));  // 4 画素の平均 (1000 で抑えてから)
    CHECK(half.y / half.x == doctest::Approx(0.5f).epsilon(0.05));  // 色合いはそのまま
    // 太陽の無い所は変わらない
    for (int x = 12; x < 32; ++x) CHECK(length(env.mirror_mips[0].at(x, 5) - plain.mirror_mips[0].at(x, 5)) == 0.0f);
}

TEST_CASE("小さな鏡の球のちらつき: 1 画素が映す範囲をならすと、細かく描いて縮めた絵に近づく") {
    const EnvMips env = prefilter_environment(make_studio_environment(512), 6, 16);
    const auto reflected = [](float x, float y, float radius) {  // 手前 (-z) から見た球の映り込みの向き
        const float a = x / radius, b = y / radius;
        const Vec3 n{a, b, -std::sqrt(std::max(0.0f, 1.0f - a * a - b * b))};
        const Vec3 v{0.0f, 0.0f, -1.0f};
        return n * (2.0f * dot(n, v)) - v;
    };
    const auto shown = [](Vec3 c) { return std::min(luminance_like(c), 1.0f); };
    for (const float radius : {12.0f, 40.0f}) {
        double before = 0.0, after = 0.0;
        const int r = static_cast<int>(radius * 0.9f);
        for (int y = -r; y <= r; ++y) {
            for (int x = -r; x <= r; ++x) {
                const float fx = static_cast<float>(x), fy = static_cast<float>(y);
                if (std::hypot(fx, fy) > radius * 0.85f) continue;
                const Vec3 dir = reflected(fx, fy, radius);
                const EnvFootprint fp{reflected(fx + 1.0f, fy, radius) - dir, reflected(fx, fy + 1.0f, radius) - dir};
                Vec3 truth{};
                for (int j = 0; j < 64; ++j) {
                    truth = truth + env.sample(reflected(fx + (static_cast<float>(j % 8) - 3.5f) / 8.0f,
                                                         fy + (static_cast<float>(j / 8) - 3.5f) / 8.0f, radius), 0.0f);
                }
                const float t = shown(truth * (1.0f / 64.0f));
                before += std::pow(shown(env.sample(dir, 0.0f)) - t, 2.0);
                after += std::pow(shown(env.sample(dir, 0.0f, fp)) - t, 2.0);
            }
        }
        INFO("半径 " << radius << " 前 " << std::sqrt(before) << " 後 " << std::sqrt(after));
        CHECK(std::sqrt(after) < 0.7 * std::sqrt(before));
    }
}

TEST_CASE("環境: 全方向の平均の色 (霧が散らす周りの光)") {
    EnvImage img;
    img.width = 64;
    img.height = 32;
    img.texels.assign(64 * 32, Vec3{0.2f, 0.4f, 0.8f});
    const EnvMips env = prefilter_environment(img, 3, 16);
    EnvAdjust a;
    Vec3 m = environment_mean(env, a);
    CHECK(m.x == doctest::Approx(0.2f).epsilon(1e-3));
    CHECK(m.z == doctest::Approx(0.8f).epsilon(1e-3));
    a.tint = {0.5f, 1.0f, 1.0f};
    m = environment_mean(env, a);
    CHECK(m.x == doctest::Approx(0.1f).epsilon(1e-2));
    CHECK(environment_mean(EnvMips{}, a).x == 0.0f);
}
