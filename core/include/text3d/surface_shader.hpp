#pragma once
// 3Dテキスト コア: シェーダーの種類ごとの明るさの式 (M2-26)
//
// 種類は PbrMaterial::shader。標準のほかの式だけをここに置く。GPU の式 (plugin/render/shaders/scene.hlsl の STYLES の部分) は
// ここを HLSL に写したものなので、変えるときは両方をそろえる。
//
// - トゥーン: 面に届く光の明るさを「境目」で割り、段に分けて 影の色 → 基本色 の間を塗る。光の色は段の色に掛ける (明るさは掛けない)。
//   届く光は、非金属では拡散の光、金属では映り込みの光 (金属感で混ぜる)。非金属は強い映り込みを白いハイライトにする
// - フレネル: 標準の絵に、輪郭の色を (1 - cos)^鋭さ で重ねる。透ける質感でも輪郭は透けない
// - ベルベット: 拡散の下地に、毛足の先が光る分 (Charlie の分布。Estevez & Kulla 2017) を足す。足した分だけ下地を暗くする
// - フラット: 基本色そのまま
// M2-27 で足した種類:
// - クリアコート: 標準の絵に、非金属の薄い膜の映り込みを重ねる。膜が返した分だけ下を暗くし、膜の色を掛ける
// - ヘアライン: 筋に直角な向きへ伸ばした GGX (異方性反射)。環境は、伸びる向きに法線を振って何回か読んでならす
// - ラメ: 形に貼り付いた粒ごとに法線を変え、金属の粒として映り込みを計算する。粒の位置は GPU だけで、ここは遠くから見た平均
// - サブサーフェス: 拡散の光を色ごとに影の側へ広げ (赤いほど広く、など)、光へ向かって見たときに裏からの光を足す
// - ハーフトーン: トゥーンと同じ光の明るさを、画面に並べた網点の大きさにする
#include "text3d/math.hpp"
#include "text3d/pbr.hpp"

namespace text3d {

// PbrMaterial::shader_params の番号
enum ToonParam : int { kToonSteps = 0, kToonBorder = 1, kToonSoftness = 2, kToonHighlight = 3 };
enum FresnelParam : int { kFresnelStrength = 0, kFresnelPower = 1 };
enum VelvetParam : int { kVelvetStrength = 0, kVelvetRoughness = 1 };
enum ClearcoatParam : int { kCoatStrength = 0, kCoatRoughness = 1 };
enum HairlineParam : int { kHairAnisotropy = 0, kHairAngle = 1, kHairStreak = 2, kHairSize = 3 };  // 角度はラジアン
enum GlitterParam : int { kGlitterDensity = 0, kGlitterSize = 1, kGlitterStrength = 2, kGlitterSpread = 3 };
enum SubsurfaceParam : int { kScatterStrength = 0, kScatterSpread = 1, kScatterThrough = 2 };
enum HalftoneParam : int { kHalftoneSize = 0, kHalftoneAngle = 1, kHalftoneBorder = 2, kHalftoneHighlight = 3 };

inline constexpr int kMinToonSteps = 2;
inline constexpr int kMaxToonSteps = 8;
// 段の番号 (0 = 影の色 〜 1 = 基本色)。x = 明るさ ÷ 境目 (1 で一番明るい段)、steps = 段の数、
// blur = 境目のぼかし (0 = くっきり、1 = なめらかにつながる)。境目は 1 / (steps - 1) ごと
float toon_level(float x, float steps, float blur);
// トゥーンのハイライトの割合。映り込みの輝度が kToonHighlightStart を超えた所 (段の境目を動かしても変わらない)
inline constexpr float kToonHighlightStart = 2.5f;
float toon_highlight(float mirror_luminance, float blur);
// 1 点の色。diffuse_light = 拡散の光 (環境 + ライト)、mirror_light = 映り込みの光 (反射率 100% のとき)
Vec3 toon_color(const PbrMaterial& m, Vec3 diffuse_light, Vec3 mirror_light);

// フレネル: 輪郭の色を重ねる割合
float fresnel_rim(const PbrMaterial& m, float n_dot_v);

// ベルベット: 光 1 つの、毛足の光る割合 (N・L 込み。拡散と同じ単位 = 白い拡散の面で N・L)
float velvet_lobe(float n_dot_l, float n_dot_v, float n_dot_h, float roughness);
// 毛足が全部の向きからの同じ明るさの光を返す割合 (velvet_lobe を光の向きで平均したもの。0〜1)
float velvet_albedo(float n_dot_v, float roughness);

// クリアコート: 膜の F0 (屈折率 1.5)・膜が返して下へ届かない割合・膜の色を通った光に掛ける色 (斜めに見る所ほど濃い)
inline constexpr float kCoatF0 = 0.04f;
float coat_reflectance(const PbrMaterial& m, float n_dot_v);
Vec3 coat_tint(const PbrMaterial& m, float n_dot_v);

// ヘアライン: 筋の向き (along) と、それに直角な、映り込みが伸びる向き (across)。どちらも面に沿う単位ベクトル
struct HairlineFrame {
    Vec3 along;
    Vec3 across;
};
// 筋の向き。n = 動かす前の座標の法線、p = 形の中心からの位置。
// 直線: 画面の横を angle だけ回した平行な線で、形を切った切り口の向き。側面 (|n.z| < kHairlineSide) は輪郭に沿う向きを
// angle だけ回した向き。円: 軸のまわりの向き (angle は使わない)
inline constexpr float kHairlineSide = 0.2f;
HairlineFrame hairline_frame(Vec3 n, Vec3 p, float angle, HairlineShape shape);
// 伸びる向きの粗さ (α = 粗さ²)。強さ 0 ならもとの α
float hairline_alpha(float alpha, float anisotropy);
// 縦横で粗さの違う GGX の法線分布 (ggx_distribution と同じ単位)。引数はハーフベクトルの成分
float anisotropic_ggx(float h_along, float h_across, float n_dot_h, float a_along, float a_across);
// 環境を読む回数と、k 回目に法線を伸びる向きへ振る傾き (GGX の断面に沿って同じ重みで並べる)
inline constexpr int kHairlineTaps = 16;
float hairline_tap(int k, float a_across);
// 1 回が受け持つ幅で広げた、読むときの粗さ
float hairline_tap_roughness(float alpha, float a_across);
// 光る面 (エリアライト) の補正。specular_scale (粗さ rough で求めたもの) から、別の α の補正を求める
float area_highlight_scale(float specular_scale, float rough, float alpha);

// ラメ: 1 画素に粒がいくつも入るときの、粒の色を混ぜる割合と粗さ。粒の強い光は画面で白く飛ぶので、面積の割合より少なくする
float glitter_coverage(float density);
inline constexpr float kGlitterRoughness = 0.2f;     // 粒の粗さ
inline constexpr float kGlitterFarRoughness = 0.7f;  // 粒が見分けられないほど小さいときの粗さ

// サブサーフェス: 光 1 つの、拡散の代わりに掛ける割合。shadow = 影 (1 = 届く)、v_dot_through = 光を背にした向きと視線の cos
Vec3 subsurface_light(const PbrMaterial& m, float n_dot_l, float v_dot_through, float shadow);
inline constexpr float kThroughBend = 0.3f;  // 裏からの光を法線で曲げる割合

// ハーフトーン: 網点の模様の高さ (0〜1。u・v は点の間隔 = 1 の座標)。暗さがこの値を超えた所を塗る
float halftone_pattern(float u, float v);
// 塗る割合 (0 = 基本色、1 = 点の色)。width = 1 画素での模様の変化
float halftone_ink(float pattern, float darkness, float width);
Vec3 halftone_color(const PbrMaterial& m, Vec3 diffuse_light, Vec3 mirror_light, float pattern, float width);

}  // namespace text3d
