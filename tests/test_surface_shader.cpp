// シェーダーの種類 (M2-26): 種類ごとの明るさの式
#include <doctest.h>

#include <algorithm>
#include <cmath>

#include "text3d/lighting.hpp"
#include "text3d/surface_shader.hpp"

using namespace text3d;

namespace {

EnvMips even_env(float value) {
    EnvImage img;
    img.width = 32;
    img.height = 16;
    img.texels.assign(32 * 16, Vec3{value, value, value});
    return prefilter_environment(img, 3, 16);
}

PbrMaterial toon(Vec3 base, float steps = 3.0f) {
    PbrMaterial m;
    m.base_color = base;
    m.metallic = 0.0f;
    m.roughness = 0.5f;
    m.shader = ShaderType::Toon;
    m.shader_color = {0.2f, 0.3f, 0.4f};
    m.shader_params = {steps, 0.5f, 0.05f, 0.0f};
    return m;
}

LightingParams lights(float key) {
    LightingParams p;
    p.key_light = key;
    p.key_dir = {0.0f, 0.0f, -1.0f};
    return p;
}

const Vec3 kFront{0.0f, 0.0f, -1.0f};

void check_vec(Vec3 a, Vec3 b, float eps = 1e-3f) {
    CHECK(a.x == doctest::Approx(b.x).epsilon(eps));
    CHECK(a.y == doctest::Approx(b.y).epsilon(eps));
    CHECK(a.z == doctest::Approx(b.z).epsilon(eps));
}

}  // namespace

TEST_CASE("トゥーン: 明るさが段に分かれ、境目で一番明るい段になる") {
    for (int steps = kMinToonSteps; steps <= kMaxToonSteps; ++steps) {
        CAPTURE(steps);
        const auto n = static_cast<float>(steps);
        int found = 1;
        float before = toon_level(0.0f, n, 0.0f);
        CHECK(before == 0.0f);
        for (int i = 1; i <= 3000; ++i) {
            const float v = toon_level(static_cast<float>(i) * 0.0005f + 0.00013f, n, 0.0f);
            CHECK(v >= before);
            if (v > before + 1e-4f) ++found;
            before = v;
        }
        CHECK(found == steps);
        CHECK(before == 1.0f);
        CHECK(toon_level(0.99f, n, 0.0f) < 1.0f);
        CHECK(toon_level(1.01f, n, 0.0f) == 1.0f);
        CHECK(toon_level(50.0f, n, 0.3f) == 1.0f);
        // ぼかしが 100% ならとびがない
        before = 0.0f;
        for (int i = 1; i <= 3000; ++i) {
            const float v = toon_level(static_cast<float>(i) * 0.0005f, n, 1.0f);
            CHECK(v - before < 0.0125f);
            before = v;
        }
    }
    CHECK(toon_level(0.5f, 0.0f, 0.0f) == 0.0f);  // 段の数が足りなければ 2 段
    CHECK(toon_level(NAN, 3.0f, 0.0f) == 1.0f);
}

TEST_CASE("トゥーン: 光が強ければ基本色、届かなければ影の色。光の色は掛かる") {
    const EnvMips dark = even_env(0.0f);
    const Vec3 base{0.8f, 0.4f, 0.1f};
    const PbrMaterial m = toon(base);
    check_vec(shade_surface(m, kFront, kFront, dark, lights(1.0f)), base);
    check_vec(shade_surface(m, kFront, kFront, dark, lights(8.0f)), base);  // 明るくしても白くならない
    const Vec3 shadow{base.x * 0.2f, base.y * 0.3f, base.z * 0.4f};
    check_vec(shade_surface(m, kFront, kFront, dark, lights(0.0f)), shadow);
    // 真ん中の段は、影の色と基本色の真ん中
    const Vec3 mid = shade_surface(m, kFront, kFront, dark, lights(0.35f));
    check_vec(mid, (base + shadow) * 0.5f);
    // 色の光
    LightingParams p = lights(0.0f);
    p.lights.push_back({kFront, kFront, {2.0f, 1.0f, 0.0f}, 1.0f});
    const Vec3 c = shade_surface(m, kFront, kFront, dark, p);
    CHECK(c.x == doctest::Approx(base.x).epsilon(0.01));
    CHECK(c.y == doctest::Approx(base.y * 0.5f).epsilon(0.01));
    CHECK(c.z < 0.01f);
    // 環境だけでも段が決まる
    check_vec(shade_surface(m, kFront, kFront, even_env(1.0f), lights(0.0f)), base, 0.01f);
}

TEST_CASE("トゥーン: 金属は映り込みの明るさで段が決まる。非金属の強い映り込みは白いハイライト") {
    PbrMaterial m = toon({0.9f, 0.6f, 0.2f});
    m.metallic = 1.0f;
    check_vec(shade_surface(m, kFront, kFront, even_env(1.0f), lights(0.0f)), m.base_color, 0.01f);
    // 正面の光でも、映り込まない向きの金属は影の色
    const Vec3 side = shade_surface(m, normalize({0.0f, -1.0f, -1.0f}), kFront, even_env(0.0f), lights(1.0f));
    CHECK(side.x == doctest::Approx(m.base_color.x * 0.2f).epsilon(0.02));

    PbrMaterial paint = toon({0.1f, 0.1f, 0.6f});
    paint.roughness = 0.2f;
    paint.shader_params[kToonHighlight] = 1.0f;
    check_vec(shade_surface(paint, kFront, kFront, even_env(0.0f), lights(1.0f)), {1.0f, 1.0f, 1.0f});
    paint.shader_params[kToonHighlight] = 0.0f;
    check_vec(shade_surface(paint, kFront, kFront, even_env(0.0f), lights(1.0f)), paint.base_color);
}

TEST_CASE("フレネル: 正面は標準のまま、輪郭は指定の色。透ける質感でも輪郭は透けない") {
    PbrMaterial plain = preset_material(MaterialPreset::Glass);
    PbrMaterial m = plain;
    m.shader = ShaderType::Fresnel;
    m.shader_color = {0.0f, 2.0f, 4.0f};
    m.shader_params = {1.0f, 3.0f, 0.0f, 0.0f};
    const EnvMips env = even_env(0.5f);
    const LightingParams p = lights(0.0f);
    check_vec(shade_surface(m, kFront, kFront, env, p), shade_surface(plain, kFront, kFront, env, p));
    CHECK(surface_coverage(m, kFront, kFront) == doctest::Approx(surface_coverage(plain, kFront, kFront)));
    const Vec3 edge = normalize({1.0f, 0.0f, -0.001f});
    check_vec(shade_surface(m, edge, kFront, env, p), m.shader_color, 0.01f);
    CHECK(surface_coverage(m, edge, kFront) == doctest::Approx(1.0f).epsilon(0.01));
    // 強さ 0 なら標準と同じ、鋭いほど細い
    PbrMaterial off = m;
    off.shader_params[kFresnelStrength] = 0.0f;
    check_vec(shade_surface(off, edge, kFront, env, p), shade_surface(plain, edge, kFront, env, p));
    PbrMaterial sharp = m;
    sharp.shader_params[kFresnelPower] = 8.0f;
    CHECK(fresnel_rim(sharp, 0.5f) < fresnel_rim(m, 0.5f));
}

TEST_CASE("ベルベット: 毛足が返す割合の近似が、数値積分と合う") {
    constexpr float kPi = 3.14159265f;
    for (const float rough : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
        for (const float nv : {0.05f, 0.2f, 0.5f, 0.8f, 1.0f}) {
            const Vec3 v{std::sqrt(1.0f - nv * nv), 0.0f, nv};
            constexpr int kTheta = 100, kPhi = 120;
            double sum = 0.0;
            for (int i = 0; i < kTheta; ++i) {
                const float z = (static_cast<float>(i) + 0.5f) / kTheta, s = std::sqrt(1.0f - z * z);
                for (int j = 0; j < kPhi; ++j) {
                    const float a = (static_cast<float>(j) + 0.5f) / kPhi * 2.0f * kPi;
                    const Vec3 l{s * std::cos(a), s * std::sin(a), z};
                    sum += velvet_lobe(z, nv, normalize(l + v).z, rough);
                }
            }
            const float exact = static_cast<float>(sum * 2.0 / (kTheta * kPhi));  // 白い拡散の面なら 1
            CAPTURE(rough);
            CAPTURE(nv);
            CHECK(std::abs(velvet_albedo(nv, rough) - std::min(exact, 1.0f)) < 0.035f);
        }
    }
}

TEST_CASE("ベルベット: 輪郭ほど毛足の色になり、同じ明るさの光の中で明るくなりすぎない") {
    PbrMaterial m;
    m.base_color = {0.3f, 0.0f, 0.02f};
    m.metallic = 0.0f;
    m.shader = ShaderType::Velvet;
    m.shader_color = {1.0f, 0.6f, 0.6f};
    m.shader_params = {1.0f, 0.4f, 0.0f, 0.0f};
    const EnvMips env = even_env(1.0f);
    const LightingParams p = lights(0.0f);
    float before = shade_surface(m, kFront, kFront, env, p).y;
    for (const float x : {0.5f, 1.0f, 2.0f, 6.0f}) {
        const float now = shade_surface(m, normalize({x, 0.0f, -1.0f}), kFront, env, p).y;
        CHECK(now > before);
        before = now;
    }
    m.base_color = m.shader_color = {1.0f, 1.0f, 1.0f};
    for (const float x : {0.0f, 1.0f, 6.0f}) {
        CHECK(shade_surface(m, normalize({x, 0.0f, -1.0f}), kFront, env, p).x == doctest::Approx(1.0f).epsilon(0.01));
    }
    // ライトの向きと同じ側の輪郭が光る
    LightingParams side = lights(1.0f);
    side.key_dir = {1.0f, 0.0f, -0.2f};
    const EnvMips dark = even_env(0.0f);
    m.base_color = {0.0f, 0.0f, 0.0f};
    CHECK(shade_surface(m, normalize({3.0f, 0.0f, -1.0f}), kFront, dark, side).x >
          shade_surface(m, kFront, kFront, dark, side).x * 3.0f);
}

TEST_CASE("フラット: 光が変わっても基本色のまま。発光は足す") {
    PbrMaterial m;
    m.base_color = {0.2f, 0.5f, 0.7f};
    m.shader = ShaderType::Flat;
    for (const float k : {0.0f, 5.0f}) {
        check_vec(shade_surface(m, normalize({1.0f, 0.3f, -1.0f}), kFront, even_env(k), lights(k)), m.base_color);
    }
    m.emission = {1.0f, 0.0f, 0.0f};
    CHECK(shade_surface(m, kFront, kFront, even_env(1.0f), lights(1.0f)).x == doctest::Approx(1.2f));
}
