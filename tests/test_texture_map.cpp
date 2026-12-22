#include <doctest.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "text3d/image_mips.hpp"
#include "text3d/lighting.hpp"
#include "text3d/material_draw.hpp"
#include "text3d/texture_map.hpp"

using namespace text3d;
using doctest::Approx;

namespace {

void check_uv(const TextureTransform& t, Vec2 uv, Vec2 expected) {
    const Vec2 got = transform_uv(texture_uv_matrix(t), uv);
    CHECK(got.x == Approx(expected.x).epsilon(1e-5));
    CHECK(got.y == Approx(expected.y).epsilon(1e-5));
}

TextureMap on(float strength = 1.0f, int channel = 0, bool invert = false) {
    TextureMap m;
    m.on = true;
    m.strength = strength;
    m.channel = channel;
    m.invert = invert;
    return m;
}

Rgba8Image solid(int w, int h, std::array<std::uint8_t, 4> c) {
    Rgba8Image img{w, h, std::vector<std::uint8_t>(static_cast<std::size_t>(w * h) * 4)};
    for (std::size_t i = 0; i < img.pixels.size(); ++i) img.pixels[i] = c[i % 4];
    return img;
}

}  // namespace

TEST_CASE("テクスチャ: UV の拡大率・ずらし・回転は画像の中心のまわり") {
    check_uv({}, {0.2f, 0.7f}, {0.2f, 0.7f});
    // 拡大率 2: 画像が 2 枚ずつ並ぶ。中心は動かない
    check_uv({{2.0f, 2.0f}, {}, 0.0f}, {0.5f, 0.5f}, {0.5f, 0.5f});
    check_uv({{2.0f, 1.0f}, {}, 0.0f}, {1.0f, 1.0f}, {1.5f, 1.0f});
    // ずらし +0.25: 画像が右へ動く (中心には、画像の中心より左の色が来る)
    check_uv({{1.0f, 1.0f}, {0.25f, 0.0f}, 0.0f}, {0.5f, 0.5f}, {0.25f, 0.5f});
    // 時計回りに 90 度: 画像の上の辺 (0.5, 0) が、形では右の辺 (1, 0.5) に来る
    check_uv({{1.0f, 1.0f}, {}, 90.0f}, {1.0f, 0.5f}, {0.5f, 0.0f});
    // 拡大してから回す: 横 4 倍の形を拡大率 (4, 1) で直すと、回しても形の上の向きどうしは直角のまま
    const UvMatrix m = texture_uv_matrix({{4.0f, 1.0f}, {}, 30.0f});
    const Vec2 right{m.u0 / 4.0f, m.v0 / 4.0f}, down{m.u1, m.v1};  // 形の上で同じ長さ動いたときの画像の動き
    CHECK(right.x * down.x + right.y * down.y == Approx(0.0f).epsilon(1e-5));
    CHECK(std::hypot(right.x, right.y) == Approx(std::hypot(down.x, down.y)));
    // 数でない値は既定値
    check_uv({{NAN, 1.0f}, {INFINITY, 0.0f}, NAN}, {0.3f, 0.4f}, {0.3f, 0.4f});
}

TEST_CASE("テクスチャ: 貼り方 (繰り返し・鏡・端で止める)") {
    CHECK(wrap_coordinate(TextureWrap::Repeat, 1.25f) == Approx(0.25f));
    CHECK(wrap_coordinate(TextureWrap::Repeat, -0.25f) == Approx(0.75f));
    CHECK(wrap_coordinate(TextureWrap::Mirror, 1.25f) == Approx(0.75f));
    CHECK(wrap_coordinate(TextureWrap::Mirror, -0.25f) == Approx(0.25f));
    CHECK(wrap_coordinate(TextureWrap::Mirror, 2.25f) == Approx(0.25f));
    CHECK(wrap_coordinate(TextureWrap::Clamp, 1.25f) == 1.0f);
    CHECK(wrap_coordinate(TextureWrap::Clamp, -3.0f) == 0.0f);
}

TEST_CASE("テクスチャ: 画像の値を質感の値に掛ける (チャンネル・裏返し・強さ)") {
    PbrMaterial m;
    m.base_color = {0.8f, 0.5f, 1.0f};
    m.metallic = 1.0f;
    m.roughness = 0.5f;
    m.emission = {2.0f, 2.0f, 2.0f};
    TextureMaps maps{};
    Texels tex{};
    // 画像が無ければそのまま
    CHECK(apply_texture_maps(m, maps, tex).base_color.x == m.base_color.x);
    CHECK(apply_texture_maps(m, maps, tex).occlusion == 1.0f);

    maps[0] = on();
    tex[0] = {0.5f, 0.2f, 0.0f, 0.25f};
    maps[2] = on(1.0f, 1, true);  // 粗さ = 1 - 緑 (光沢の画像)
    tex[2] = {0.9f, 0.4f, 0.9f, 0.9f};
    maps[3] = on(0.5f);  // 金属感 = B、粗さ = G。強さ 50%
    tex[3] = {0.0f, 0.6f, 0.2f, 1.0f};
    maps[5] = on(0.5f);
    tex[5] = {0.2f, 0.0f, 0.0f, 0.0f};
    maps[6] = on();
    tex[6] = {0.5f, 0.0f, 1.0f, 1.0f};
    maps[7] = on(1.0f, 3);
    tex[7] = {0.0f, 0.0f, 0.0f, 0.5f};
    const PbrMaterial r = apply_texture_maps(m, maps, tex);
    CHECK(r.base_color.x == Approx(0.4f));
    CHECK(r.base_color.y == Approx(0.1f));
    CHECK(r.base_color.z == Approx(0.0f));
    CHECK(r.roughness == Approx(0.5f * 0.6f * 0.8f));
    CHECK(r.metallic == Approx(0.6f));
    CHECK(r.occlusion == Approx(0.6f));
    CHECK(r.emission.x == Approx(1.0f));
    CHECK(r.emission.y == Approx(0.0f));
    CHECK(r.opacity == Approx(0.25f * 0.5f));  // 基本色の画像のαと不透明度の画像の両方
}

TEST_CASE("テクスチャ: 法線マップ (緑が上 = OpenGL 式。裏返すと DirectX 式)") {
    // 正面の板: 法線は手前 (-z)、画面の右 = +x = u、画面の下 = +y = v
    const Vec3 n{0.0f, 0.0f, -1.0f}, px{1.0f, 0.0f, 0.0f}, py{0.0f, 1.0f, 0.0f};
    const Vec2 ux{0.01f, 0.0f}, uy{0.0f, 0.01f};
    const Texel flat{0.5f, 0.5f, 1.0f, 1.0f}, right{0.8f, 0.5f, 0.9f, 1.0f}, up{0.5f, 0.8f, 0.9f, 1.0f};
    CHECK(mapped_normal(n, px, py, ux, uy, on(), flat).z == Approx(-1.0f));
    Vec3 r = mapped_normal(n, px, py, ux, uy, on(), right);
    CHECK(r.x == Approx(0.6f));  // (0.6, 0, 0.8)
    CHECK(r.z == Approx(-0.8f));
    r = mapped_normal(n, px, py, ux, uy, on(), up);
    CHECK(r.y == Approx(-0.6f));  // 緑が大きい = 上 (-y) を向く
    r = mapped_normal(n, px, py, ux, uy, on(1.0f, 0, true), up);
    CHECK(r.y == Approx(0.6f));
    // 強さ 0 なら元の法線
    CHECK(mapped_normal(n, px, py, ux, uy, on(0.0f), right).x == Approx(0.0f));
    // 画像が左右逆 (u が左へ増える) なら、赤の向きも逆
    CHECK(mapped_normal(n, px, py, {-0.01f, 0.0f}, uy, on(), right).x == Approx(-0.6f));
    // 裏から見た面 (法線を視点側へ返した後。画面の右は形の -x): u が増える +x へ傾くのは同じ
    r = mapped_normal({0.0f, 0.0f, 1.0f}, {-1.0f, 0.0f, 0.0f}, py, {-0.01f, 0.0f}, uy, on(), right);
    CHECK(r.x == Approx(0.6f));
    CHECK(r.z == Approx(0.8f));
    // 画像の座標が変わらない面 (UV なし) は元の法線のまま
    CHECK(mapped_normal(n, px, py, {}, {}, on(), right).z == Approx(-1.0f));
}

TEST_CASE("テクスチャ: AO は周りの光だけを減らし、ライトの光は減らさない") {
    const EnvImage gray{4, 2, std::vector<Vec3>(8, Vec3{0.5f, 0.5f, 0.5f})};
    const EnvMips env = prefilter_environment(gray, 2, 4);
    PbrMaterial m;
    m.metallic = 0.0f;
    m.roughness = 0.8f;
    LightingParams p;
    const Vec3 n{0.0f, 0.0f, -1.0f};
    p.key_light = 0.0f;
    const Vec3 full = shade_surface(m, n, n, env, p);
    m.occlusion = 0.0f;
    CHECK(shade_surface(m, n, n, env, p).x == Approx(0.0f));
    m.occlusion = 0.5f;
    CHECK(shade_surface(m, n, n, env, p).x == Approx(full.x * 0.5f));
    p.key_light = 1.0f;
    p.env_intensity = 0.0f;
    const Vec3 lit = shade_surface(m, n, n, env, p);
    m.occlusion = 1.0f;
    CHECK(lit.x == Approx(shade_surface(m, n, n, env, p).x));
}

TEST_CASE("テクスチャ: 描き分け (画像の組が違えば別に描く・不透明度の画像)") {
    PbrMaterial m;
    m.textures = 3;
    CHECK(draw_state(m).textures == 3);
    CHECK(draw_state(m).pass == DrawPass::Opaque);
    CHECK_FALSE(draw_state(m).clip);
    CHECK_FALSE(draw_state(m) == draw_state(PbrMaterial{}));
    m.alpha_image = true;
    m.alpha_mode = AlphaMode::Mask;
    CHECK(draw_state(m).pass == DrawPass::Opaque);
    CHECK(draw_state(m).clip);  // 影も切り抜く
    CHECK_FALSE(is_translucent(m));
    m.alpha_mode = AlphaMode::Blend;  // 不透明度 1 でも画像で透けるので、不透明の後に重ねる
    CHECK(draw_state(m).pass == DrawPass::Blend);
    CHECK(is_translucent(m));
    m.opacity = 0.0f;
    CHECK(draw_state(m).pass == DrawPass::Hidden);
}

TEST_CASE("ミップ: 1×1 まで半分ずつ (奇数の大きさも)") {
    const auto mips = build_mips(solid(5, 3, {10, 20, 30, 255}), false);
    REQUIRE(mips.size() == 3);
    CHECK(mips[1].width == 2);
    CHECK(mips[1].height == 1);
    CHECK(mips[2].width == 1);
    for (const Rgba8Image& m : mips) {
        CHECK(m.pixels[0] == 10);
        CHECK(m.pixels[2] == 30);
        CHECK(m.pixels[3] == 255);
    }
    CHECK(build_mips(Rgba8Image{}, true).empty());
    // 奇数: 真ん中の画素は両側へ半分ずつ
    Rgba8Image row = solid(5, 1, {0, 0, 0, 255});
    row.pixels[2 * 4] = 200;
    const auto half = build_mips(row, false);
    CHECK(half[1].pixels[0] == 40);  // (0 + 0 + 200 / 2) / 2.5
    CHECK(half[1].pixels[4] == 40);
}

TEST_CASE("ミップ: 色はリニアで平均し、透明な画素の色はにじませない。データはそのまま平均") {
    Rgba8Image bw{2, 1, {0, 0, 0, 255, 255, 255, 255, 255}};
    CHECK(build_mips(bw, true)[1].pixels[0] == 188);  // リニアの 0.5
    CHECK(build_mips(bw, false)[1].pixels[0] == 128);
    Rgba8Image cut{2, 1, {255, 0, 0, 255, 0, 0, 0, 0}};  // 赤と透明な黒
    const auto mips = build_mips(cut, true);
    CHECK(mips[1].pixels[0] == 255);
    CHECK(mips[1].pixels[3] == 128);
    // 同じ色なら縮めても変わらない (sRGB の変換の往復)
    for (int v = 0; v < 256; ++v) {
        const auto c = static_cast<std::uint8_t>(v);
        CHECK(build_mips(solid(2, 2, {c, c, c, 255}), true)[1].pixels[0] == c);
    }
}

TEST_CASE("ミップ: HDR の画像") {
    const auto mips = build_mips(EnvImage{3, 1, {{3.0f, 0.0f, 0.0f}, {0.0f, 6.0f, 0.0f}, {0.0f, 0.0f, 9.0f}}});
    REQUIRE(mips.size() == 2);
    CHECK(mips[1].texels[0].x == Approx(1.0f));
    CHECK(mips[1].texels[0].y == Approx(2.0f));
    CHECK(mips[1].texels[0].z == Approx(3.0f));
}
