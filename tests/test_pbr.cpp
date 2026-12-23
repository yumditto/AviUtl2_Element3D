#include <doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>

#include "text3d/environment.hpp"
#include "text3d/half.hpp"
#include "text3d/lighting.hpp"
#include "text3d/pbr.hpp"

using namespace text3d;

namespace {

EnvImage uniform_env(int width, Vec3 value) {
    EnvImage img;
    img.width = width;
    img.height = width / 2;
    img.texels.assign(static_cast<size_t>(img.width * img.height), value);
    return img;
}

float luminance(Vec3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }

}  // namespace

TEST_CASE("半精度: 代表値の往復と丸め") {
    CHECK(float_to_half(0.0f) == 0x0000);
    CHECK(float_to_half(-0.0f) == 0x8000);
    CHECK(float_to_half(1.0f) == 0x3c00);
    CHECK(float_to_half(-2.0f) == 0xc000);
    CHECK(float_to_half(65504.0f) == 0x7bff);
    CHECK(float_to_half(1e6f) == 0x7c00);  // 範囲外は無限大
    CHECK(float_to_half(std::numeric_limits<float>::infinity()) == 0x7c00);
    CHECK((float_to_half(std::numeric_limits<float>::quiet_NaN()) & 0x7fff) > 0x7c00);
    CHECK(float_to_half(5.9604645e-8f) == 0x0001);  // 最小の非正規化数
    CHECK(float_to_half(1e-9f) == 0x0000);
    // 1 + 2^-11 はちょうど中間 → 偶数側 (1.0) へ
    CHECK(float_to_half(1.0f + 1.0f / 2048.0f) == 0x3c00);
    CHECK(float_to_half(1.0f + 3.0f / 2048.0f) == 0x3c02);

    for (std::uint32_t h = 0; h < 0x7c00; h += 7) {
        const auto bits = static_cast<std::uint16_t>(h);
        CHECK(float_to_half(half_to_float(bits)) == bits);
    }
    CHECK(half_to_float(0x3555) == doctest::Approx(0.33325f).epsilon(1e-4));
}

TEST_CASE("半精度: 範囲を超える明るさは、色合いを保って収める") {
    // 範囲の中はそのまま (今までの絵を変えない)
    const Vec3 same = fit_half_range({0.25f, 65504.0f, 3.0f});
    CHECK(same.x == 0.25f);
    CHECK(same.y == 65504.0f);
    CHECK(same.z == 3.0f);
    // HDRI の太陽: 赤だけ・緑だけが無限大になって色が変わるのを防ぐ
    const Vec3 sun = fit_half_range({140000.0f, 118000.0f, 60000.0f});
    CHECK(sun.x == doctest::Approx(65504.0f));
    CHECK(sun.y / sun.x == doctest::Approx(118.0f / 140.0f));
    CHECK(sun.z / sun.x == doctest::Approx(60.0f / 140.0f));
    // 数でない値・負の値・無限大
    const float inf = std::numeric_limits<float>::infinity();
    const Vec3 bad = fit_half_range({std::numeric_limits<float>::quiet_NaN(), -2.0f, inf});
    CHECK(bad.x == 0.0f);
    CHECK(bad.y == 0.0f);
    CHECK(bad.z == doctest::Approx(65504.0f));
    for (const Vec3 c : {Vec3{inf, inf, inf}, Vec3{1e30f, 1.0f, 0.0f}, Vec3{65520.0f, 65519.0f, 65505.0f}}) {
        const Vec3 f = fit_half_range(c);
        for (const float v : {f.x, f.y, f.z}) CHECK((float_to_half(v) & 0x7c00) != 0x7c00);  // 無限大・NaN にならない
    }
}

TEST_CASE("RGB9E5: 往復の誤差と、範囲の外") {
    CHECK(pack_rgb9e5({0.0f, 0.0f, 0.0f}) == 0u);
    CHECK(pack_rgb9e5({1.0f, 1.0f, 1.0f}) == ((16u << 27) | (256u << 18) | (256u << 9) | 256u));  // 仕様の値
    for (int i = -40; i <= 31; ++i) {
        const float peak = std::exp2(static_cast<float>(i) * 0.5f) * 1.37f;
        for (const Vec3 c : {Vec3{peak, peak * 0.4f, 0.0f}, Vec3{peak * 0.01f, peak, peak * 0.999f}}) {
            const Vec3 r = unpack_rgb9e5(pack_rgb9e5(c));
            const float step = std::max(peak, 6.2e-5f) / 256.0f;  // 一番明るい成分の 1/512 以内 (小さすぎる値は決まった刻み)
            CHECK(std::abs(r.x - c.x) <= step * 0.51f);
            CHECK(std::abs(r.y - c.y) <= step * 0.51f);
            CHECK(std::abs(r.z - c.z) <= step * 0.51f);
        }
    }
    // 丸めで桁が上がる値・上限を超える値・数でない値
    CHECK(unpack_rgb9e5(pack_rgb9e5({1.9999f, 0.0f, 0.0f})).x == doctest::Approx(2.0f));
    CHECK(unpack_rgb9e5(pack_rgb9e5({65408.0f, 0.0f, 0.0f})).x == 65408.0f);
    const Vec3 sun = unpack_rgb9e5(pack_rgb9e5({140000.0f, 118000.0f, 60000.0f}));
    CHECK(sun.x == doctest::Approx(65408.0f));
    CHECK(sun.y / sun.x == doctest::Approx(118.0f / 140.0f).epsilon(0.01));
    CHECK(pack_rgb9e5({std::numeric_limits<float>::quiet_NaN(), -1.0f, 0.0f}) == 0u);
}

TEST_CASE("材質: 金属の F0 は基本色、非金属は 4%") {
    const PbrMaterial gold = preset_material(MaterialPreset::Gold);
    const Vec3 f0 = specular_f0(gold);
    CHECK(f0.x == doctest::Approx(1.0f));
    CHECK(f0.y == doctest::Approx(0.766f));
    CHECK(diffuse_color(gold).x == doctest::Approx(0.0f));

    const PbrMaterial plastic = preset_material(MaterialPreset::WhitePlastic);
    CHECK(specular_f0(plastic).y == doctest::Approx(0.04f));
    CHECK(diffuse_color(plastic).y == doctest::Approx(0.8f));

    for (int i = 0; i < kMaterialPresetCount; ++i) {
        const PbrMaterial m = preset_material(static_cast<MaterialPreset>(i));
        CHECK(m.roughness >= 0.0f);
        CHECK(m.roughness <= 1.0f);
    }
}

TEST_CASE("材質: 面の種類ごとに引ける (ベベルは前後共通)") {
    FaceMaterials fm;
    fm.front.roughness = 0.1f;
    fm.bevel.roughness = 0.2f;
    fm.side.roughness = 0.3f;
    fm.back.roughness = 0.4f;
    CHECK(face_material(fm, {FaceGroup::Front, 0}).roughness == doctest::Approx(0.1f));
    CHECK(face_material(fm, {FaceGroup::FrontBevel, 3}).roughness == doctest::Approx(0.2f));
    CHECK(face_material(fm, {FaceGroup::BackBevel, 0}).roughness == doctest::Approx(0.2f));
    CHECK(face_material(fm, {FaceGroup::Side, 0}).roughness == doctest::Approx(0.3f));
    CHECK(face_material(fm, {FaceGroup::Back, 0}).roughness == doctest::Approx(0.4f));
}

TEST_CASE("材質: 縁取りの番号ごとに引け、GPU の番号は layer * 4 + 面") {
    MeshMaterials mm;
    mm.text.front.roughness = 0.1f;
    for (int i = 0; i < kMaxBorderLayers; ++i) {
        mm.borders[static_cast<size_t>(i)] = uniform_face_materials({{1, 1, 1}, 1.0f, 0.5f + 0.1f * static_cast<float>(i)});
    }
    CHECK(mesh_material(mm, {FaceGroup::Front, 0, 0}).roughness == doctest::Approx(0.1f));
    CHECK(mesh_material(mm, {FaceGroup::Side, 0, 1}).roughness == doctest::Approx(0.5f));
    CHECK(mesh_material(mm, {FaceGroup::Back, 0, 4}).roughness == doctest::Approx(0.8f));
    CHECK(mesh_material(mm, {FaceGroup::Back, 0, 8}).roughness == doctest::Approx(1.2f));
    CHECK(mesh_material(mm, {FaceGroup::Back, 0, 12}).roughness == doctest::Approx(1.2f));  // 範囲外は一番外側
    CHECK(mesh_material_slot({FaceGroup::Front, 0, 0}) == 0);
    CHECK(mesh_material_slot({FaceGroup::BackBevel, 2, 2}) == 9);
    CHECK(mesh_material_slot({FaceGroup::Back, 0, 8}) == kMeshMaterialSlots - 1);
    // 面を選ぶビットは 4 本目まで。5 本目以降は 4 本目と同じビット
    CHECK(effect_slot(mesh_material_slot({FaceGroup::Side, 0, 3})) == 14);
    CHECK(effect_slot(mesh_material_slot({FaceGroup::Side, 0, 7})) == 18);
    CHECK(effect_slot(mesh_material_slot({FaceGroup::Back, 0, 8})) == kEffectSlots - 1);

    const PbrMaterial t = tinted(preset_material(MaterialPreset::Silver), {0.5f, 0.0f, 1.0f});
    CHECK(t.base_color.x == doctest::Approx(0.972f * 0.5f));
    CHECK(t.base_color.y == doctest::Approx(0.0f));
    CHECK(t.roughness == doctest::Approx(0.15f));
}

TEST_CASE("反射の式: 環境の BRDF 近似は 0〜1 で、正面より斜めが強い") {
    const Vec3 f0{0.04f, 0.04f, 0.04f};
    const Vec3 head_on = env_brdf_approx(f0, 0.2f, 1.0f);
    const Vec3 grazing = env_brdf_approx(f0, 0.2f, 0.05f);
    CHECK(head_on.x == doctest::Approx(0.04f).epsilon(0.3));
    CHECK(grazing.x > head_on.x);
    const Vec3 white = env_brdf_approx({1, 1, 1}, 0.0f, 1.0f);
    CHECK(white.x > 0.9f);
    CHECK(white.x < 1.05f);
}

TEST_CASE("sRGB とリニアの変換は往復する") {
    for (float c : {0.0f, 0.002f, 0.04f, 0.2f, 0.5f, 0.9f, 1.0f}) {
        CHECK(linear_to_srgb(srgb_to_linear(c)) == doctest::Approx(c).epsilon(1e-4));
    }
    CHECK(srgb_to_linear(0.5f) == doctest::Approx(0.214f).epsilon(0.01));
}

TEST_CASE("環境マップ: 向きと座標の対応") {
    // 視点の方向 (-z) は横の中央、真上は上端、右 (+x) は u = 0.75
    Vec2 uv = direction_to_equirect({0, 0, -1});
    CHECK(uv.x == doctest::Approx(0.5f));
    CHECK(uv.y == doctest::Approx(0.5f));
    uv = direction_to_equirect({0, -1, 0});
    CHECK(uv.y == doctest::Approx(0.0f).epsilon(1e-3));
    uv = direction_to_equirect({1, 0, 0});
    CHECK(uv.x == doctest::Approx(0.75f));

    for (float u : {0.1f, 0.37f, 0.5f, 0.81f}) {
        for (float v : {0.05f, 0.3f, 0.5f, 0.92f}) {
            const Vec2 back = direction_to_equirect(equirect_to_direction(u, v));
            CHECK(back.x == doctest::Approx(u).epsilon(1e-4));
            CHECK(back.y == doctest::Approx(v).epsilon(1e-4));
        }
    }
}

TEST_CASE("環境マップ: 回転は縦軸まわりで、360 度で元に戻る") {
    const Vec3 d = normalize(Vec3{0.3f, -0.4f, -0.8f});
    const Vec3 r = rotate_environment_direction(d, 90.0f);
    CHECK(r.y == doctest::Approx(d.y));
    CHECK(length(r) == doctest::Approx(1.0f));
    const Vec3 full = rotate_environment_direction(d, 360.0f);
    CHECK(full.x == doctest::Approx(d.x).epsilon(1e-4));
    CHECK(full.z == doctest::Approx(d.z).epsilon(1e-4));
}

TEST_CASE("環境を背景に: 画素の向きは、カメラで写した点の向きと同じ (M2-20)") {
    const Vec3 eye{500.0f, -260.0f, -1250.0f};
    const Mat4 view_proj = perspective_px(1920.0f, 1080.0f, 1600.0f, 1.0f, 100000.0f) * look_at(eye, {20.0f, 40.0f, 0.0f}, {0.1f, 1.0f, 0.0f});
    ViewRays rays;
    REQUIRE(view_rays(view_proj, 0.0f, {}, rays));
    ViewRays turned;
    EnvAdjust tilted;
    tilted.tilt_x = 20.0f;
    tilted.tilt_z = -50.0f;
    REQUIRE(view_rays(view_proj, 35.0f, tilted, turned));
    for (const Vec3 p : {Vec3{0.0f, 0.0f, 0.0f}, Vec3{-460.0f, 200.0f, 90.0f}, Vec3{300.0f, -240.0f, -200.0f}}) {
        const Vec4 c = view_proj * Vec4{p.x, p.y, p.z, 1.0f};
        const Vec3 d = normalize(rays.at(c.x / c.w, -c.y / c.w)), want = normalize(p - eye);
        CHECK(d.x == doctest::Approx(want.x).epsilon(1e-4));
        CHECK(d.y == doctest::Approx(want.y).epsilon(1e-4));
        CHECK(d.z == doctest::Approx(want.z).epsilon(1e-4));
        const Vec3 t = normalize(turned.at(c.x / c.w, -c.y / c.w)), want_t = environment_direction(want, 35.0f, tilted);
        CHECK(t.x == doctest::Approx(want_t.x).epsilon(1e-4));
        CHECK(t.z == doctest::Approx(want_t.z).epsilon(1e-4));
    }
    Mat4 flat = view_proj;
    for (float& v : flat.m[3]) v = 0.0f;
    CHECK_FALSE(view_rays(flat, 0.0f, {}, rays));
}

TEST_CASE("環境の詳しい調節: 傾き・映り込みと拡散の強さ・色 (M2-21)") {
    // 傾き: 景色を X → Z の順に傾けてから、縦軸まわりに回す
    EnvAdjust a;
    a.tilt_x = 30.0f;
    a.tilt_z = -70.0f;
    const Vec3 content = normalize(Vec3{0.3f, -0.8f, 0.4f});
    const Vec3 tilted = rotation_z(-70.0f) * (rotation_x(30.0f) * content);
    const Vec3 world = rotate_environment_direction(tilted, -40.0f);  // 40 度回した景色が見える向き
    const Vec3 back = environment_direction(world, 40.0f, a);
    CHECK(back.x == doctest::Approx(content.x).epsilon(1e-4));
    CHECK(back.y == doctest::Approx(content.y).epsilon(1e-4));
    CHECK(back.z == doctest::Approx(content.z).epsilon(1e-4));
    CHECK_FALSE(EnvAdjust{}.tilts());
    CHECK_FALSE(EnvAdjust{}.colors());

    // 平均の明るさ: 上半分だけ 2 の環境 = 1
    EnvImage img;
    img.width = 32;
    img.height = 16;
    img.texels.assign(32 * 16, Vec3{});
    for (std::size_t i = 0; i < 32 * 8; ++i) img.texels[i] = {2.0f, 2.0f, 2.0f};
    const EnvMips half = prefilter_environment(img, 3, 32);
    CHECK(half.average == doctest::Approx(1.0f).epsilon(0.02));

    // 色: 初めの値はそのまま。平均と同じ明るさの灰色は、コントラストを変えても動かない
    const Vec3 c{0.9f, 0.4f, 0.1f};
    CHECK(adjust_environment_color(c, EnvAdjust{}, 0.5f).x == c.x);
    EnvAdjust hard;
    hard.contrast = 2.0f;
    CHECK(adjust_environment_color({0.5f, 0.5f, 0.5f}, hard, 0.5f).y == doctest::Approx(0.5f));
    CHECK(adjust_environment_color({1.0f, 1.0f, 1.0f}, hard, 0.5f).y == doctest::Approx(2.0f));
    CHECK(adjust_environment_color({0.25f, 0.25f, 0.25f}, hard, 0.5f).y == doctest::Approx(0.125f));
    CHECK(adjust_environment_color({900.0f, 900.0f, 900.0f}, hard, 0.5f).y == doctest::Approx(900.0f * kEnvContrastGain));
    EnvAdjust flat;
    flat.contrast = 0.0f;
    CHECK(adjust_environment_color({3.0f, 3.0f, 3.0f}, flat, 0.5f).y == doctest::Approx(0.5f));
    EnvAdjust gray;
    gray.saturation = 0.0f;
    gray.tint = {1.0f, 0.5f, 0.25f};
    const Vec3 g = adjust_environment_color(c, gray, 0.5f);
    CHECK(g.y == doctest::Approx(g.x * 0.5f));
    CHECK(g.z == doctest::Approx(g.x * 0.25f));
    CHECK(g.x == doctest::Approx(0.2126f * 0.9f + 0.7152f * 0.4f + 0.0722f * 0.1f));

    // 映り込みは金属だけ、拡散は金属でない面だけに効く (粗さ 1・同じ明るさの環境)
    EnvImage white;
    white.width = 32;
    white.height = 16;
    white.texels.assign(32 * 16, Vec3{1.0f, 1.0f, 1.0f});
    const EnvMips env = prefilter_environment(white, 3, 16);
    PbrMaterial metal;
    metal.metallic = 1.0f;
    metal.roughness = 0.5f;
    metal.base_color = {0.8f, 0.6f, 0.2f};
    PbrMaterial clay;
    clay.metallic = 0.0f;
    clay.specular = 0.0f;
    clay.roughness = 0.5f;
    clay.base_color = {0.8f, 0.6f, 0.2f};
    LightingParams p;
    p.key_light = 0.0f;
    const Vec3 n{0.0f, 0.0f, -1.0f};
    const float metal0 = shade_surface(metal, n, n, env, p).x, clay0 = shade_surface(clay, n, n, env, p).x;
    p.env_adjust.reflection = 0.5f;
    CHECK(shade_surface(metal, n, n, env, p).x == doctest::Approx(metal0 * 0.5f));
    p.env_adjust.reflection = 1.0f;
    p.env_adjust.diffuse = 0.25f;
    CHECK(shade_surface(metal, n, n, env, p).x == doctest::Approx(metal0));
    CHECK(shade_surface(clay, n, n, env, p).x < clay0 * 0.5f);
}

TEST_CASE("プリフィルタ: 一様な環境は一様のまま (明るさを保つ)") {
    const EnvMips mips = prefilter_environment(uniform_env(64, {2.0f, 1.0f, 0.5f}), 5, 32);
    REQUIRE(mips.levels.size() == 5);
    CHECK(mips.levels[1].width == 32);
    CHECK(mips.levels[4].width == 4);
    for (const EnvImage& lv : mips.levels) {
        for (const Vec3& t : lv.texels) {
            CHECK(t.x == doctest::Approx(2.0f).epsilon(1e-3));
            CHECK(t.z == doctest::Approx(0.5f).epsilon(1e-3));
        }
    }
}

TEST_CASE("プリフィルタ: 粗いほど明るい光がぼけて、ピークが下がり裾が広がる") {
    const EnvImage studio = make_studio_environment(128);
    const EnvMips mips = prefilter_environment(studio, 6, 64);
    REQUIRE(mips.levels.size() == 6);
    auto peak = [](const EnvImage& img) {
        float m = 0.0f;
        for (const Vec3& t : img.texels) m = std::max(m, luminance(t));
        return m;
    };
    CHECK(peak(mips.levels[5]) < peak(mips.levels[2]));
    CHECK(peak(mips.levels[2]) < peak(mips.levels[0]) + 1e-3f);
    // 全体の平均の明るさは大きくは変わらない (±20%)
    auto mean = [](const EnvImage& img) {
        double s = 0.0, wsum = 0.0;
        for (int y = 0; y < img.height; ++y) {
            const double w = std::sin((y + 0.5) / img.height * 3.14159265);
            for (int x = 0; x < img.width; ++x) {
                s += w * luminance(img.at(x, y));
                wsum += w;
            }
        }
        return s / wsum;
    };
    CHECK(mean(mips.levels[5]) == doctest::Approx(mean(mips.levels[0])).epsilon(0.2));
}

TEST_CASE("明るさの計算: 白い金属は一様な環境で環境とほぼ同じ明るさ (白い炉のテスト)") {
    const EnvMips mips = prefilter_environment(uniform_env(32, {1, 1, 1}), 4, 16);
    LightingParams p;
    p.key_light = 0.0f;
    PbrMaterial white{{1, 1, 1}, 1.0f, 0.0f};
    for (float rough : {0.0f, 0.3f, 0.7f}) {
        white.roughness = rough;
        const Vec3 c = shade_surface(white, {0, 0, -1}, {0, 0, -1}, mips, p);
        CHECK(c.x > 0.85f);
        CHECK(c.x < 1.05f);
    }
}

TEST_CASE("明るさの計算: 金は赤>緑>青、裏から見ても法線を裏返して同じ") {
    const EnvMips mips = prefilter_environment(make_studio_environment(64), 4, 16);
    const PbrMaterial gold = preset_material(MaterialPreset::Gold);
    const LightingParams p;
    const Vec3 n = normalize(Vec3{0.1f, -0.3f, -1.0f});
    const Vec3 c = shade_surface(gold, n, {0, 0, -1}, mips, p);
    CHECK(c.x > c.y);
    CHECK(c.y > c.z);
    const Vec3 flipped = shade_surface(gold, -n, {0, 0, -1}, mips, p);
    CHECK(flipped.x == doctest::Approx(c.x));
}

TEST_CASE("クリスタル: 屈折率からの F0・屈折・透けて見える割合") {
    CHECK(dielectric_f0(1.5f) == doctest::Approx(0.04f));
    CHECK(dielectric_f0(2.42f) == doctest::Approx(0.172f).epsilon(0.01));
    // 既存の非金属 (屈折率の既定 1.5) の F0 は従来どおり 4%
    CHECK(specular_f0(preset_material(MaterialPreset::BlackPlastic)).x == doctest::Approx(0.04f));

    // 真正面からはまっすぐ入る。斜めはスネルの法則 (sin の比 = 屈折率)
    const Vec3 n{0, 0, -1};
    const Vec3 straight = refract_into({0, 0, -1}, n, 1.0f / 1.5f);
    CHECK(straight.z == doctest::Approx(1.0f));
    const float s = std::sin(0.6f);
    const Vec3 v{s, 0, -std::cos(0.6f)};
    const Vec3 t = refract_into(v, n, 1.0f / 1.5f);
    CHECK(length(t) == doctest::Approx(1.0f));
    CHECK(-t.x == doctest::Approx(s / 1.5f));  // 視点側と反対へ曲がって進む

    const PbrMaterial crystal = preset_material(MaterialPreset::Crystal);
    CHECK(crystal.transmission == doctest::Approx(1.0f));
    CHECK(diffuse_color(crystal).x == doctest::Approx(0.0f));
    // 正面の面: ほとんど透ける (αが低い)。大きく傾いた面 (ベベル): 曲がりが大きいので透けない
    const TransmissionTerms front = transmission_terms(crystal, n, {0, 0, -1});
    CHECK(front.coverage < 0.3f);
    CHECK(front.env_weight > 0.0f);
    const Vec3 tilted = normalize(Vec3{2, 0, -1});  // 60 度あまり傾いた面
    const TransmissionTerms bevel = transmission_terms(crystal, tilted, {0, 0, -1});
    CHECK(bevel.coverage > 0.95f);
    CHECK(bevel.env_weight > front.env_weight);
    // 透けない材質は α 1
    CHECK(surface_coverage(preset_material(MaterialPreset::Gold), n, {0, 0, -1}) == 1.0f);
    CHECK(surface_coverage(preset_material(MaterialPreset::WhitePlastic), n, {0, 0, -1}) == 1.0f);
}

TEST_CASE("M1-2 質感: スペキュラーは非金属の F0 の倍率 (金属は変わらない)") {
    PbrMaterial plastic = preset_material(MaterialPreset::WhitePlastic);
    CHECK(dielectric_specular_f0(plastic) == doctest::Approx(0.04f));
    plastic.specular = 0.5f;
    CHECK(specular_f0(plastic).x == doctest::Approx(0.02f));
    plastic.specular = 0.0f;
    CHECK(specular_f0(plastic).x == doctest::Approx(0.0f));
    plastic.specular = 100.0f;  // 1 で止める
    CHECK(dielectric_specular_f0(plastic) == doctest::Approx(1.0f));
    PbrMaterial gold = preset_material(MaterialPreset::Gold);
    const Vec3 f0 = specular_f0(gold);
    gold.specular = 0.2f;
    CHECK(specular_f0(gold).x == doctest::Approx(f0.x));
    // 映り込みが弱くなる (拡散の無い黒いプラスチックで比べる)
    const EnvMips mips = prefilter_environment(make_studio_environment(64), 4, 16);
    const LightingParams p;
    PbrMaterial black = preset_material(MaterialPreset::BlackPlastic);
    const Vec3 a = shade_surface(black, {0, 0, -1}, {0, 0, -1}, mips, p);
    black.specular = 0.25f;
    const Vec3 b = shade_surface(black, {0, 0, -1}, {0, 0, -1}, mips, p);
    CHECK(luminance(b) < luminance(a));
}

TEST_CASE("M1-2 質感: 透明の扱い (不透明は不透明度を使わない・切り抜き・半透明)") {
    PbrMaterial m = preset_material(MaterialPreset::WhitePlastic);
    m.opacity = 0.3f;
    CHECK(material_alpha(m) == 1.0f);  // 不透明 (glTF の OPAQUE と同じ)
    CHECK_FALSE(is_translucent(m));
    m.alpha_mode = AlphaMode::Mask;
    CHECK(material_alpha(m) == 0.0f);  // 0.3 < しきい値 0.5
    m.alpha_cutoff = 0.25f;
    CHECK(material_alpha(m) == 1.0f);
    CHECK_FALSE(is_translucent(m));
    m.alpha_mode = AlphaMode::Blend;
    CHECK(material_alpha(m) == doctest::Approx(0.3f));
    CHECK(is_translucent(m));
    m.opacity = 1.0f;
    CHECK_FALSE(is_translucent(m));  // 半透明でも不透明度 1 なら不透明として描く
    // 乗算済み: 色もαも不透明度倍
    const EnvMips mips = prefilter_environment(make_studio_environment(64), 4, 16);
    const LightingParams p;
    const Vec3 n{0, 0, -1};
    const Vec3 full = shade_surface(m, n, {0, 0, -1}, mips, p);
    m.opacity = 0.5f;
    const Vec3 half = shade_surface(m, n, {0, 0, -1}, mips, p);
    CHECK(half.x == doctest::Approx(full.x * 0.5f));
    CHECK(surface_coverage(m, n, {0, 0, -1}) == doctest::Approx(0.5f));
    // 既定 (版 4 までの質感) は変わらない
    const PbrMaterial gold = preset_material(MaterialPreset::Gold);
    CHECK(gold.alpha_mode == AlphaMode::Opaque);
    CHECK(gold.opacity == 1.0f);
    CHECK(gold.specular == 1.0f);
    CHECK(gold.refraction == 1.0f);
    CHECK_FALSE(gold.double_sided);
}

TEST_CASE("M1-2 質感: 屈折の強さ 0 はまっすぐ透ける (斜めの面でも透けて見える)") {
    PbrMaterial crystal = preset_material(MaterialPreset::Crystal);
    const Vec3 tilted = normalize(Vec3{2, 0, -1});
    const TransmissionTerms bent = transmission_terms(crystal, tilted, {0, 0, -1});
    crystal.refraction = 0.0f;
    const TransmissionTerms straight = transmission_terms(crystal, tilted, {0, 0, -1});
    CHECK(straight.coverage < bent.coverage);
    // 屈折の強さ 1 は今までと同じ
    crystal.refraction = 1.0f;
    CHECK(transmission_terms(crystal, tilted, {0, 0, -1}).coverage == bent.coverage);
    // 映り込む環境は曲がらない向き (一様でない環境で、正面と同じ景色になるかで見る)
    const EnvMips mips = prefilter_environment(make_studio_environment(64), 4, 16);
    LightingParams p;
    p.key_light = 0.0f;
    PbrMaterial a = preset_material(MaterialPreset::Crystal);
    a.see_through = 0.0f;
    a.dispersion = 0.0f;
    PbrMaterial b = a;
    b.refraction = 0.0f;
    const Vec3 ca = shade_surface(a, tilted, {0, 0, -1}, mips, p);
    const Vec3 cb = shade_surface(b, tilted, {0, 0, -1}, mips, p);
    CHECK(std::abs(luminance(ca) - luminance(cb)) > 1e-4f);
}

TEST_CASE("M1-6 質感: 厚みは中を通る光を基本色に染める") {
    const Vec3 n{0, 0, -1}, v{0, 0, -1};
    PbrMaterial m = preset_material(MaterialPreset::Crystal);
    m.base_color = {0.25f, 0.5f, 1.0f};
    // 厚み 0 は今までと同じ (吸収なし。環境に掛ける色 = 基本色 × 重み)
    const TransmissionTerms thin = transmission_terms(m, n, v);
    CHECK(volume_absorption(m, n, v).x == 1.0f);
    CHECK(thin.env_color.x == m.base_color.x * thin.env_weight);
    CHECK(thin.env_color.y == m.base_color.y * thin.env_weight);
    // ごく薄いと 0 とつながる (キーで動かしても飛ばない)
    m.thickness = 0.01f;
    const TransmissionTerms tiny = transmission_terms(m, n, v);
    CHECK(tiny.coverage == doctest::Approx(thin.coverage).epsilon(0.001));
    CHECK(tiny.env_color.x == doctest::Approx(thin.env_color.x).epsilon(0.01));
    // 正面で 100px = 基本色を 1 回掛けた濃さ。白い成分は減らない
    m.thickness = kAbsorptionDistance;
    const Vec3 a = volume_absorption(m, n, v);
    CHECK(a.x == doctest::Approx(0.25f));
    CHECK(a.y == doctest::Approx(0.5f));
    CHECK(a.z == doctest::Approx(1.0f));
    // 後ろの映像は一番吸収される色 (赤) の割合だけ透ける
    const TransmissionTerms thick = transmission_terms(m, n, v);
    CHECK(1.0f - thick.coverage == doctest::Approx((1.0f - thin.coverage) * 0.25f));
    // 厚いほど覆い、斜めに見るほど長く通るので濃い
    m.thickness = 300.0f;
    CHECK(transmission_terms(m, n, v).coverage > thick.coverage);
    CHECK(volume_absorption(m, normalize(Vec3{1, 0, -1}), v).y < volume_absorption(m, n, v).y);
    // 光の総量は増えない (通る光 = 環境の分 + 後ろの分が、薄いときの合計を超えない)
    const float passed = thin.env_weight + 1.0f - thin.coverage;
    for (const float t : {1.0f, 50.0f, 300.0f, 10000.0f}) {
        m.thickness = t;
        const TransmissionTerms k = transmission_terms(m, n, v);
        CHECK(k.env_color.z + 1.0f - k.coverage <= passed + 1e-5f);
        CHECK(k.coverage <= 1.0f);
        CHECK(k.env_color.x >= 0.0f);
    }
    // 白いガラスは厚くても変わらない。おかしな値は厚み 0 と同じ
    PbrMaterial white = m;
    white.base_color = {1.0f, 1.0f, 1.0f};
    white.thickness = 0.0f;
    const TransmissionTerms w0 = transmission_terms(white, n, v);
    white.thickness = 500.0f;
    CHECK(transmission_terms(white, n, v).coverage == doctest::Approx(w0.coverage));
    CHECK(transmission_terms(white, n, v).env_color.x == doctest::Approx(w0.env_color.x));
    m.thickness = std::nanf("");
    CHECK(transmission_terms(m, n, v).coverage == thin.coverage);
    // 透けない質感・金属には効かない
    PbrMaterial gold = preset_material(MaterialPreset::Gold);
    gold.thickness = 500.0f;
    CHECK(transmission_terms(gold, n, v).coverage == 1.0f);
    CHECK(transmission_terms(gold, n, v).env_color.x == 0.0f);
}

TEST_CASE("フレネルの発光: 0 ならどこも同じ、1 なら輪郭だけが光る") {
    PbrMaterial m;
    m.emission = {1.0f, 2.0f, 3.0f};
    for (const float c : {0.0f, 0.3f, 1.0f}) CHECK(edge_emission(m, c) == 1.0f);
    m.emission_edge = 1.0f;
    CHECK(edge_emission(m, 1.0f) == doctest::Approx(0.0f));
    CHECK(edge_emission(m, 0.0f) == doctest::Approx(1.0f));
    CHECK(edge_emission(m, 0.5f) == doctest::Approx(0.25f));
    m.emission_edge = 0.5f;
    CHECK(edge_emission(m, 1.0f) == doctest::Approx(0.5f));
}
