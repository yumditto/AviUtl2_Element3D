#pragma once
// 色の扱いの決まり (S4-1、docs/s4-color.md)
// - 計算 (光・ブルームなど) はすべてリニア。
// - 人が選ぶ色 (ダイアログ・エディタの色) と、色を表す画像は sRGB で持ち、読むときにリニアへ直す。
// - 本体へ渡す画像は乗算済みα・sRGB でエンコードした値 (plugin/render/shaders/post.hlsl)。

namespace scene3d {

// テクスチャの使い道。S4-7 で glTF / OBJ の質感を読むときに使う
enum class TextureUsage {
    BaseColor,  // 色 (glTF baseColorTexture)
    Emission,   // 光る色 (glTF emissiveTexture)
    Normal,     // 法線 (glTF normalTexture)
    Roughness,  // 粗さ (glTF metallicRoughnessTexture の G)
    Metallic,   // 金属 (glTF metallicRoughnessTexture の B)
    Occlusion,  // すき間の陰り (glTF occlusionTexture の R)
};

// sRGB として読む (GPU では *_SRGB の形式で読み、シェーダにはリニアで渡す) なら true。
// 色を表すものだけ sRGB で、値を表すもの (法線・粗さ・金属・陰り) はリニアのまま読む (glTF 2.0 の決まりと同じ)
constexpr bool texture_is_srgb(TextureUsage usage) {
    return usage == TextureUsage::BaseColor || usage == TextureUsage::Emission;
}

}  // namespace scene3d
