#pragma once
// 3Dシーン M1-5: 質感のテクスチャ (画像) の式 (docs/m1-material-design.md 5.4・4.8)
//
// 質感 1 つが持てる画像の種類 (スロット)・画像の座標の変換 (拡大率・ずらし・回転)・読んだ画素を質感の値に掛ける式・
// 法線マップの式。画像の読み込みと GPU への転送は plugin/render の texture_cache、画像の縮小 (ミップ) は image_mips。
// 式は plugin/render/shaders/texture_maps.hlsl に写してある (変えるときは両方をそろえる)
#include <array>
#include <cstdint>

#include "text3d/math.hpp"
#include "text3d/pbr.hpp"

namespace text3d {

// 画像のスロット
enum class TextureKind : std::uint8_t {
    BaseColor = 0,          // 基本色 (sRGB)。α は不透明度に掛ける (切り抜き・半透明のとき。glTF と同じ)
    Metallic = 1,           // 金属感 (リニア。channel のチャンネル)
    Roughness = 2,          // 粗さ (リニア。channel。invert なら光沢の画像として読む)
    MetallicRoughness = 3,  // 金属感 = B・粗さ = G をまとめた画像 (glTF・ORM / ARM。R の AO は Occlusion に同じ画像を入れて使う)
    Normal = 4,             // 法線マップ (リニア。緑が上 = OpenGL 式。invert なら緑が下 = DirectX 式)
    Occlusion = 5,          // AO (リニア。channel)
    Emission = 6,           // 発光 (sRGB)
    Opacity = 7,            // 不透明度 (リニア。channel)
    Height = 8,             // 高さ (リニア。channel。明るいほど高い。invert なら深さの画像として読む)。式は parallax.hpp (M1-11)
};
inline constexpr int kTextureKindCount = 9;
// 色の画像 (sRGB) か。false はデータ (リニア)
constexpr bool texture_is_color(TextureKind k) { return k == TextureKind::BaseColor || k == TextureKind::Emission; }

// 0〜1 の外の貼り方。繰り返し / 鏡 (1 枚ごとに裏返す) / 端で止める
enum class TextureWrap : std::uint8_t { Repeat = 0, Mirror = 1, Clamp = 2 };
inline constexpr int kTextureWrapCount = 3;

// 形の画像の座標 (投影した後の uv) → 画像の座標。画像の中心のまわりに、uv を拡大 → 回転 → ずらし の順:
//   画像 = 回転(-rotation) × ((uv - 0.5) × scale) + 0.5 - offset
// scale = UV の拡大率 (2 なら画像が 2 枚ずつ並ぶ = 半分の大きさに見える)。拡大を先にするので、横長の形の縦横比を scale で
// 直してから回しても画像がゆがまない (glTF の KHR_texture_transform と同じ順)。
// rotation = 度 (正で画像が時計回り)。offset = 画像 1 枚を 1 としたずらし (正で画像が画像の右・下へ動く。1 動くと元に戻る)
struct TextureTransform {
    Vec2 scale{1.0f, 1.0f};
    Vec2 offset{0.0f, 0.0f};
    float rotation = 0.0f;
};
// 2×3 の行列。画像の u = u0 * x + u1 * y + u2、v = v0 * x + v1 * y + v2
struct UvMatrix {
    float u0 = 1.0f, u1 = 0.0f, u2 = 0.0f;
    float v0 = 0.0f, v1 = 1.0f, v2 = 0.0f;
};
UvMatrix texture_uv_matrix(const TextureTransform& t);
Vec2 transform_uv(const UvMatrix& m, Vec2 uv);
// 1 つの座標を貼り方で 0〜1 に収める (GPU のサンプラーの WRAP / MIRROR / CLAMP と同じ)
float wrap_coordinate(TextureWrap wrap, float t);

// スロット 1 つの描く値 (画像そのものは持たない)
struct TextureMap {
    bool on = false;         // 画像がある
    UvMatrix uv;
    float strength = 1.0f;   // 0 = 効かない、1 = 画像どおり。法線は傾きの倍率 (質感の「法線の強さ」)、AO は質感の「AO」、
                             // 高さは白と黒の差の深さ (質感の「高さの強さ」。画像 1 枚の大きさに対する割合)
    int channel = 0;         // 0 R, 1 G, 2 B, 3 A (Metallic・Roughness・Occlusion・Opacity・Height)
    bool invert = false;     // 値を裏返す (1 - 値)。法線では緑を裏返す (DirectX 式)
    TextureWrap wrap = TextureWrap::Repeat;
    bool relief = false;     // 高さだけ: 形をこの画像で彫ってある (scene3d の relief.hpp)。視差のずらしはしない (陰影は作る)
};
using TextureMaps = std::array<TextureMap, kTextureKindCount>;

// 読んだ画素 (色の画像はリニアに直した後)
struct Texel {
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
};
using Texels = std::array<Texel, kTextureKindCount>;

// データの画像の 1 つの値: チャンネルを選び、裏返し、強さで 1 へ近づける
float texture_scalar(const TextureMap& map, const Texel& t);
// 画像の画素を質感の値に掛ける (基本色・金属感・粗さ・AO・発光・不透明度。glTF と同じく全部掛け算)
PbrMaterial apply_texture_maps(const PbrMaterial& m, const TextureMaps& maps, const Texels& texels);

// 法線マップ。n = 面の法線 (長さ 1、視点側へ向けたもの)、
// px・py = 位置の、画面の右・下へ 1 画素の変化。uvx・uvy = 画像の座標の同じ変化。
// 接線は頂点に持たず、この 4 つから画像の u・v が増える向きを求める (Schüler の cotangent frame)
Vec3 mapped_normal(Vec3 n, Vec3 px, Vec3 py, Vec2 uvx, Vec2 uvy, const TextureMap& map, const Texel& t);

}  // namespace text3d
