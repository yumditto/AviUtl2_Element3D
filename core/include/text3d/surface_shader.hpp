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
#include "text3d/math.hpp"
#include "text3d/pbr.hpp"

namespace text3d {

// PbrMaterial::shader_params の番号
enum ToonParam : int { kToonSteps = 0, kToonBorder = 1, kToonSoftness = 2, kToonHighlight = 3 };
enum FresnelParam : int { kFresnelStrength = 0, kFresnelPower = 1 };
enum VelvetParam : int { kVelvetStrength = 0, kVelvetRoughness = 1 };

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

}  // namespace text3d
