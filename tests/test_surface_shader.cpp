// シェーダーの種類 (M2-26): 種類ごとの明るさの式
#include <doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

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

// ---- M2-27 ----

namespace {

PbrMaterial of(ShaderType type, Vec3 base, float metallic, float roughness, Vec3 color, std::array<float, 4> params) {
    PbrMaterial m;
    m.base_color = base;
    m.metallic = metallic;
    m.roughness = roughness;
    m.shader = type;
    m.shader_color = color;
    m.shader_params = params;
    return m;
}
PbrMaterial standard(PbrMaterial m) {
    m.shader = ShaderType::Standard;
    return m;
}
Vec3 tilted(float deg) {  // 視線 (kFront) から deg 度傾いた法線
    const float a = deg * 3.14159265f / 180.0f;
    return {std::sin(a), 0.0f, -std::cos(a)};
}

}  // namespace

TEST_CASE("クリアコート: 強さ 0 なら標準と同じ。膜の色と映り込みが重なり、同じ明るさの中では光を増やさない") {
    const EnvMips env = even_env(1.0f);
    const Vec3 white{1.0f, 1.0f, 1.0f};
    for (float deg : {0.0f, 40.0f, 75.0f}) {
        CAPTURE(deg);
        const Vec3 n = tilted(deg);
        const PbrMaterial off = of(ShaderType::Clearcoat, {0.7f, 0.2f, 0.1f}, 1.0f, 0.5f, {0.1f, 0.5f, 0.9f}, {0.0f, 0.1f, 0.0f, 0.0f});
        check_vec(shade_surface(off, n, kFront, env, lights(1.0f)), shade_surface(standard(off), n, kFront, env, lights(1.0f)));
        // 白い金属 (全部返す) に透明な膜: 1 を大きく超えない
        const PbrMaterial mirror = of(ShaderType::Clearcoat, white, 1.0f, 0.4f, white, {1.0f, 0.0f, 0.0f, 0.0f});
        const float all = shade_surface(mirror, n, kFront, env, lights(0.0f)).x;
        CHECK(all > 0.9f);
        CHECK(all < 1.06f);
        // 黒い下地なら膜の映り込みだけ。斜めほど強い
        const PbrMaterial black = of(ShaderType::Clearcoat, {0.0f, 0.0f, 0.0f}, 1.0f, 1.0f, white, {1.0f, 0.0f, 0.0f, 0.0f});
        CHECK(shade_surface(black, n, kFront, env, lights(0.0f)).x > shade_surface(standard(black), n, kFront, env, lights(0.0f)).x);
    }
    const PbrMaterial candy = of(ShaderType::Clearcoat, white, 1.0f, 0.4f, {0.9f, 0.1f, 0.05f}, {1.0f, 0.0f, 0.0f, 0.0f});
    check_vec(coat_tint(candy, 1.0f), candy.shader_color);
    CHECK(coat_tint(candy, 0.1f).y < 0.08f);  // 斜めに見る所ほど濃い
    CHECK(coat_reflectance(candy, 1.0f) == doctest::Approx(kCoatF0));
    CHECK(coat_reflectance(candy, 0.0f) == doctest::Approx(1.0f));
    // 膜の粗さは下の粗さと別: 粗い下地でも、膜の鋭いハイライトが出る
    const PbrMaterial matte = of(ShaderType::Clearcoat, {0.2f, 0.2f, 0.2f}, 0.0f, 1.0f, white, {1.0f, 0.1f, 0.0f, 0.0f});
    const EnvMips dark = even_env(0.0f);
    CHECK(shade_surface(matte, kFront, kFront, dark, lights(1.0f)).x >
          shade_surface(standard(matte), kFront, kFront, dark, lights(1.0f)).x + 1.0f);
}

TEST_CASE("ヘアライン: 筋の向きは面に沿い、正面と側面のきまりどおり") {
    const float deg = 3.14159265f / 180.0f;
    for (const HairlineShape shape : {HairlineShape::Straight, HairlineShape::CircleZ, HairlineShape::CircleY}) {
        for (int i = 0; i < 400; ++i) {
            const float t = static_cast<float>(i);
            const Vec3 n = normalize(Vec3{std::sin(t * 1.7f), std::cos(t * 2.3f), std::sin(t * 0.61f + 1.0f)});
            const HairlineFrame f = hairline_frame(n, {std::cos(t) * 50.0f, std::sin(t * 1.3f) * 50.0f, t - 200.0f}, t * 0.1f, shape);
            CHECK(std::fabs(dot(f.along, n)) < 1e-3f);
            CHECK(std::fabs(dot(f.across, n)) < 1e-3f);
            CHECK(std::fabs(dot(f.along, f.across)) < 1e-3f);
            CHECK(dot(f.along, f.along) == doctest::Approx(1.0f).epsilon(1e-3));
        }
    }
    // 直線: 正面は画面の横を角度だけ回した向き (y は下なので正で時計回り)
    check_vec(hairline_frame(kFront, {}, 0.0f, HairlineShape::Straight).along, {1.0f, 0.0f, 0.0f});
    check_vec(hairline_frame(kFront, {}, 90.0f * deg, HairlineShape::Straight).along, {0.0f, 1.0f, 0.0f});
    // 側面: 0 度は輪郭に沿う向き、90 度は奥行き
    CHECK(std::fabs(hairline_frame({1.0f, 0.0f, 0.0f}, {}, 0.0f, HairlineShape::Straight).along.y) == doctest::Approx(1.0f));
    CHECK(std::fabs(hairline_frame({0.0f, 1.0f, 0.0f}, {}, 0.0f, HairlineShape::Straight).along.x) == doctest::Approx(1.0f));
    CHECK(std::fabs(hairline_frame({0.6f, 0.8f, 0.0f}, {}, 90.0f * deg, HairlineShape::Straight).along.z) == doctest::Approx(1.0f));
    // 円: 中心から離れる向きに直角。縦の軸は、円柱の上の面でも側面でも軸のまわり
    CHECK(std::fabs(hairline_frame(kFront, {30.0f, 0.0f, 0.0f}, 0.0f, HairlineShape::CircleZ).along.y) == doctest::Approx(1.0f));
    CHECK(std::fabs(hairline_frame({0.0f, -1.0f, 0.0f}, {30.0f, 0.0f, 0.0f}, 0.0f, HairlineShape::CircleY).along.z) == doctest::Approx(1.0f));
    CHECK(std::fabs(hairline_frame({1.0f, 0.0f, 0.0f}, {30.0f, 9.0f, 0.0f}, 0.0f, HairlineShape::CircleY).along.z) == doctest::Approx(1.0f));
}

TEST_CASE("ヘアライン: 異方性の分布は光を増やさず、筋に直角な向きへだけ伸びる") {
    // 分布 × cos を半球で足すと 1 (GGX と同じ決まり)
    for (const auto& [ax, ay] : {std::pair{0.1f, 0.1f}, std::pair{0.1f, 0.6f}, std::pair{0.3f, 0.9f}}) {
        double sum = 0.0;
        constexpr int kTheta = 1200, kPhi = 240;
        for (int i = 0; i < kTheta; ++i) {
            const double t = (i + 0.5) / kTheta * 1.5707963;
            for (int k = 0; k < kPhi; ++k) {
                const double p = (k + 0.5) / kPhi * 6.2831853;
                sum += static_cast<double>(anisotropic_ggx(static_cast<float>(std::sin(t) * std::cos(p)), static_cast<float>(std::sin(t) * std::sin(p)),
                                                           static_cast<float>(std::cos(t)), ax, ay)) *
                       std::cos(t) * std::sin(t);
            }
        }
        CHECK(sum * (1.5707963 / kTheta) * (6.2831853 / kPhi) == doctest::Approx(1.0).epsilon(0.02));
    }
    // 同じ α なら ggx_distribution と同じ
    const float h = 0.2f, c = std::sqrt(1.0f - h * h);
    CHECK(anisotropic_ggx(h, 0.0f, c, 0.25f, 0.25f) == doctest::Approx(ggx_distribution(c, 0.5f)).epsilon(1e-3));
    // 強さ 0 なら標準と同じ
    const EnvMips env = even_env(0.6f);
    const PbrMaterial off = of(ShaderType::Hairline, {0.9f, 0.8f, 0.6f}, 1.0f, 0.4f, {}, {0.0f, 0.0f, 0.5f, 2.0f});
    check_vec(shade_surface(off, tilted(20.0f), kFront, env, lights(1.0f)), shade_surface(standard(off), tilted(20.0f), kFront, env, lights(1.0f)), 5e-3f);
    // 横の筋 (0 度): 法線を上下に傾けても明るく、左右に傾けると暗くなる
    const EnvMips dark = even_env(0.0f);
    const PbrMaterial line = of(ShaderType::Hairline, {0.9f, 0.9f, 0.9f}, 1.0f, 0.3f, {}, {0.8f, 0.0f, 0.0f, 2.0f});
    const Vec3 side = tilted(25.0f), up{0.0f, -side.x, side.z};
    CHECK(shade_surface(line, up, kFront, dark, lights(1.0f)).x > 5.0f * shade_surface(line, side, kFront, dark, lights(1.0f)).x);
    // 一様な明るさの中では、伸ばしても明るさがほとんど変わらない
    const PbrMaterial white = of(ShaderType::Hairline, {1.0f, 1.0f, 1.0f}, 1.0f, 0.3f, {}, {1.0f, 0.0f, 0.0f, 2.0f});
    CHECK(shade_surface(white, kFront, kFront, even_env(1.0f), lights(0.0f)).x == doctest::Approx(1.0f).epsilon(0.03));
}

TEST_CASE("光る面の補正: 同じ粗さなら同じ値、鋭い膜ほど強く割る") {
    const float a = 0.5f * 0.5f, wide = a / (a + 0.2f);
    CHECK(area_highlight_scale(wide * wide, 0.5f, a) == doctest::Approx(wide * wide).epsilon(1e-3));
    const float sharp = 0.01f / 0.21f;
    CHECK(area_highlight_scale(wide * wide, 0.5f, 0.01f) == doctest::Approx(sharp * sharp).epsilon(1e-2));
    CHECK(area_highlight_scale(1.0f, 0.5f, 0.01f) == doctest::Approx(1.0f).epsilon(1e-3));  // 点の光
}

TEST_CASE("ラメ: 量 0 なら標準と同じ。透ける質感でも粒は透けない") {
    const EnvMips env = even_env(0.8f);
    PbrMaterial m = of(ShaderType::Glitter, {0.1f, 0.1f, 0.5f}, 0.0f, 0.4f, {1.0f, 1.0f, 1.0f}, {0.0f, 6.0f, 1.0f, 0.5f});
    check_vec(shade_surface(m, kFront, kFront, env, lights(1.0f)), shade_surface(standard(m), kFront, kFront, env, lights(1.0f)));
    m.transmission = 1.0f;
    m.see_through = 1.0f;
    const float clear = surface_coverage(m, kFront, kFront);
    m.shader_params[kGlitterDensity] = 1.0f;
    CHECK(surface_coverage(m, kFront, kFront) > clear + 0.2f);
    CHECK(glitter_coverage(0.0f) == 0.0f);
    CHECK(glitter_coverage(1.0f) < 0.6f);
    CHECK(glitter_coverage(0.5f) > glitter_coverage(0.2f));
}

TEST_CASE("サブサーフェス: 影の側へ色が付いてにじみ、全体の明るさは増やさない") {
    PbrMaterial m = of(ShaderType::Subsurface, {1.0f, 1.0f, 1.0f}, 0.0f, 0.6f, {1.0f, 0.2f, 0.0f}, {1.0f, 0.6f, 0.0f, 0.0f});
    const Vec3 dusk = subsurface_light(m, -0.1f, 0.0f, 1.0f);  // 光の横を少し過ぎた面
    CHECK(dusk.x > 0.1f);
    CHECK(dusk.x > dusk.y * 3.0f);
    CHECK(dusk.z == 0.0f);
    // 球の全部の面で足すと、ふつうの拡散 (4 分の 1) と同じ
    double sum[3] = {0.0, 0.0, 0.0};
    constexpr int kSteps = 4000;
    for (int i = 0; i < kSteps; ++i) {
        const Vec3 k = subsurface_light(m, -1.0f + (static_cast<float>(i) + 0.5f) * 2.0f / kSteps, 0.0f, 1.0f);
        sum[0] += static_cast<double>(k.x) / kSteps;
        sum[1] += static_cast<double>(k.y) / kSteps;
        sum[2] += static_cast<double>(k.z) / kSteps;
    }
    for (double v : sum) CHECK(v == doctest::Approx(0.25).epsilon(0.01));
    // 影は光の側の面にだけ掛かり、裏側の面へなめらかにつながる
    CHECK(subsurface_light(m, 0.8f, 0.0f, 0.0f).x == 0.0f);
    check_vec(subsurface_light(m, 0.0f, 0.0f, 0.0f), subsurface_light(m, 0.0f, 0.0f, 1.0f));
    // 裏からの光: 光へ向かって見たときだけ
    m.shader_params[kScatterThrough] = 1.0f;
    CHECK(subsurface_light(m, -0.9f, 1.0f, 1.0f).x == doctest::Approx(1.0f));
    CHECK(subsurface_light(m, -0.9f, -1.0f, 1.0f).x == 0.0f);
    // 強さ 0・裏からの光 0 なら標準の拡散
    m.shader_params = {0.0f, 0.6f, 0.0f, 0.0f};
    const EnvMips env = even_env(0.5f);
    for (float deg : {0.0f, 50.0f}) {
        check_vec(shade_surface(m, tilted(deg), kFront, env, lights(1.0f)), shade_surface(standard(m), tilted(deg), kFront, env, lights(1.0f)));
    }
}

TEST_CASE("ハーフトーン: 暗さと塗る面積がそろい、明るい所には点が出ない") {
    for (float darkness : {0.0f, 0.1f, 0.3f, 0.5f, 0.8f, 1.0f}) {
        CAPTURE(darkness);
        double sum = 0.0;
        constexpr int kSide = 200;
        for (int y = 0; y < kSide; ++y) {
            for (int x = 0; x < kSide; ++x) {
                const float p = halftone_pattern((static_cast<float>(x) + 0.5f) / kSide, (static_cast<float>(y) + 0.5f) / kSide);
                CHECK_FALSE((p < 0.0f || p > 1.0f));
                sum += static_cast<double>(halftone_ink(p, darkness, 0.02f));
            }
        }
        CHECK(sum / (kSide * kSide) == doctest::Approx(static_cast<double>(darkness)).epsilon(0.03));
    }
    CHECK(halftone_ink(1.0f, 0.0f, 0.5f) == 0.0f);  // 点の真ん中でも塗らない
    CHECK(halftone_ink(0.0f, 1.0f, 0.5f) == 1.0f);
    const PbrMaterial m = of(ShaderType::Halftone, {0.9f, 0.6f, 0.1f}, 0.0f, 1.0f, {0.0f, 0.0f, 0.2f}, {12.0f, 0.8f, 1.0f, 0.0f});
    check_vec(halftone_color(m, {2.0f, 2.0f, 2.0f}, {}, 1.0f, 0.1f), m.base_color);                 // 明るい
    check_vec(halftone_color(m, {0.0f, 0.0f, 0.0f}, {}, 0.0f, 0.1f), {0.0f, 0.0f, 0.1f * 0.2f});  // 真っ暗
}

TEST_CASE("種類が使わない項目の表") {
    for (int i = 0; i < kShaderTypeCount; ++i) {
        const ShaderUses u = shader_uses(static_cast<ShaderType>(i));
        if (!u.specular) CHECK_FALSE(u.transmission);  // 映り込まない種類は透けない
    }
    CHECK(shader_uses(ShaderType::Standard).transmission);
    CHECK_FALSE(shader_uses(ShaderType::Flat).occlusion);
    CHECK(shader_uses(ShaderType::Halftone).metallic);
}
