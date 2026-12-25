#pragma once
// 3Dテキスト コア: 金属の質感 (PBR のメタリック・ラフネス方式) の材質と反射の計算式
//
// B方式のシェーダ (plugin/bcommon/shaders/scene.hlsl) はここの式をそのまま HLSL に写したもの。
// CPU の試し描き (tools/preview) と単体テストもこの実装を使うので、式を変えるときは両方を揃える。
//
// 色はすべてリニア (ガンマをかける前) の値。
#include <array>
#include <cstdint>

#include "text3d/math.hpp"
#include "text3d/mesh.hpp"
#include "text3d/uv_projection.hpp"

namespace text3d {

// 透明の扱い (3Dシーンの M1-2 で追加)。不透明 / 切り抜き (opacity が alpha_cutoff 未満なら描かない) / 半透明 (opacity で混ぜる)。
// glTF の alphaMode と同じ意味 (不透明では opacity を使わない)
enum class AlphaMode : std::uint8_t { Opaque, Mask, Blend };

// シェーダーの種類 (M2-26)。光の当たり方を絵にする式を替える。式は surface_shader.hpp
enum class ShaderType : std::uint8_t {
    Standard = 0,  // 標準: 金属・非金属の PBR (前からの見た目)
    Clearcoat,     // クリアコート: 標準の絵の上に、つやのある透明な膜を重ねる (M2-27)
    Hairline,      // ヘアライン: 磨いた筋の向きに直角に伸びる映り込み (異方性反射。M2-27)
    Glitter,       // ラメ: 標準の絵に、向きのばらばらな小さい鏡の粒を散らす (M2-27)
    Velvet,        // ベルベット: つやのない下地 + 毛足の光 (シーン。輪郭ほど明るい)
    Subsurface,    // サブサーフェス: 中で散った光が影の側へにじみ、裏からの光が透ける (M2-27)
    Fresnel,       // フレネル: 標準の絵の輪郭 (見る向きに対して傾いた面) に色を重ねる
    Toon,          // トゥーン: 明るさを段に分けて塗る
    Halftone,      // ハーフトーン: 暗い所ほど大きい網点で塗る (M2-27)
    Flat,          // フラット: 光を受けず、基本色をそのまま塗る
};
inline constexpr int kShaderTypeCount = 10;
// ヘアラインの筋の形 (M2-27)。円は形の中心を通る軸のまわり
enum class HairlineShape : std::uint8_t {
    Straight = 0,  // 直線
    CircleZ,       // 円 (奥行きの軸)。文字や板の正面が円盤のように光る
    CircleY,       // 円 (縦の軸)。回転体・円柱をろくろで磨いたように光る
};
inline constexpr int kHairlineShapeCount = 3;
// 種類が使う質感の項目 (使わない項目は描くときに効かない値にし、設定画面では薄く出す)
struct ShaderUses {
    bool metallic = true;
    bool roughness = true;
    bool specular = true;      // 非金属の映り込みの強さ (スペキュラー・屈折率)
    bool transmission = true;  // 透過・屈折・分散・透けて見える割合・厚み
    bool iridescence = true;   // 虹色・膜の厚さ
    bool occlusion = true;     // AO の画像
};
ShaderUses shader_uses(ShaderType type);

struct PbrMaterial {
    Vec3 base_color{1.0f, 1.0f, 1.0f};  // 金属では反射の色、非金属では拡散色 (リニア)
    float metallic = 1.0f;              // 0 = 非金属 (プラスチックなど), 1 = 金属
    float roughness = 0.25f;            // 0 = 鏡, 1 = つや消し
    Vec3 emission{0.0f, 0.0f, 0.0f};    // 自分で光る明るさ (リニア HDR)。ネオンの縁など。ブルームでにじむ
    // ---- クリスタル (透ける非金属) ----
    float transmission = 0.0f;  // 0 = 透けない, 1 = 拡散の代わりにすべて中を通る (base_color が通る光の色)
    float ior = 1.5f;           // 屈折率。非金属の F0 = ((ior-1)/(ior+1))^2 (1.5 で 4%)
    float dispersion = 0.0f;    // 分散 (虹色のにじみ)。赤は ior - dispersion、青は ior + dispersion で屈折させる
    // 透けて見える割合 (0〜1)。中を通る光のうちこの割合は、環境の代わりに後ろの映像 (出力の透明部分) を見せる。
    // 出力のαが 1 - transmission × (1 - フレネル) × see_through になる (surface_coverage)
    float see_through = 0.0f;
    // ---- 虹色の映り込み (薄膜干渉。表面に薄い透明な膜があるときの、見る角度で変わる色) ----
    float iridescence = 0.0f;       // 0 = なし, 1 = 映り込みの色を膜の色にする
    float film_thickness = 400.0f;  // 膜の厚さ (nm)。厚さと見る角度で色が決まる
    // ---- 3Dシーンの質感 (M1-2 で追加。既定値なら 3Dtext と同じ見た目) ----
    float opacity = 1.0f;     // 不透明度 (0〜1)。alpha_mode が Blend なら色とαに掛け、Mask なら alpha_cutoff と比べる
    float specular = 1.0f;    // スペキュラー: 非金属の F0 の倍率 (KHR_materials_specular。1 = 屈折率どおり)
    float refraction = 1.0f;  // 屈折の強さ (0〜1。0 = 曲がらずまっすぐ透ける、1 = 屈折率どおり)
    AlphaMode alpha_mode = AlphaMode::Opaque;
    float alpha_cutoff = 0.5f;  // 切り抜きのしきい値
    bool double_sided = false;  // 両面 (裏面カリングなし。裏から見た面は法線を返して照らす)
    UvProjection projection = UvProjection::Uv;  // 画像の貼り方 (M1-4)
    // ---- テクスチャ (M1-5。式は texture_map.hpp) ----
    float occlusion = 1.0f;      // 周りの光 (環境の映り込みと拡散・環境光) が届く割合。AO の画像で画素ごとに変わる
    std::uint32_t textures = 0;  // 画像の組の番号 (0 = なし。FrameParams::textures の番号 + 1)
    bool alpha_image = false;    // 不透明度が画素ごとに変わる (基本色・不透明度の画像がある切り抜き・半透明)
    // ---- 透過 (M1-6) ----
    float thickness = 0.0f;  // 厚み (px)。中を通る光が基本色に染まる深さ (volume_absorption)。0 なら 3Dtext と同じ
    // ---- フレネルの発光 (M1-8) ----
    float emission_edge = 0.0f;  // 発光が見る角度で強くなる割合 (0 = どこも同じ、1 = 輪郭だけ光る。edge_emission)
    // ---- シェーダーの種類 (M2-26)。標準なら使わない。値の意味は種類ごと (surface_shader.hpp の ShaderParam) ----
    ShaderType shader = ShaderType::Standard;
    Vec3 shader_color{0.0f, 0.0f, 0.0f};             // トゥーン: 影の色、フレネル: 輪郭の色 × 明るさ、ベルベット: 毛足の色など
    std::array<float, 4> shader_params{0, 0, 0, 0};  // 種類ごとの値
};

// 薄膜干渉の反射の色 (cos_i = 法線と視線の cos)。膜 (屈折率 kFilmIor) の表と、下の面 (振幅反射率 kFilmBaseAmplitude) で
// 反射した光が、厚さと角度で決まる波長ごとに強め合う・弱め合う。赤 650nm・緑 532nm・青 450nm の 3 波長で計算し、
// 明るさの平均が base_f0 の明るさになるよう合わせ、彩度を kFilmSaturation 倍にする (材質の明るさは変えない)
inline constexpr float kFilmIor = 1.8f;
inline constexpr float kFilmBaseAmplitude = 0.7f;
inline constexpr float kFilmSaturation = 1.4f;
Vec3 thin_film_reflectance(float cos_i, float thickness_nm, Vec3 base_f0);
// m.iridescence に応じて F0 を膜の色へ近づける (shade_surface が使う)
Vec3 iridescent_f0(const PbrMaterial& m, float n_dot_v);

// 正面から見たときの反射率 F0。非金属は屈折率から (1.5 で 4%) にスペキュラーを掛けたもの、金属は base_color
Vec3 specular_f0(const PbrMaterial& m);
// 屈折率 ior の非金属の F0
float dielectric_f0(float ior);
// 質感の非金属の F0 = dielectric_f0(ior) × specular (1 まで)
float dielectric_specular_f0(const PbrMaterial& m);
// 透明の扱いで決まる出力のαの倍率 (不透明 1、切り抜き 0 か 1、半透明 opacity)。shade_surface・surface_coverage が掛ける。
// 画像の不透明度は掛け算なので、画像を読む前のこの値が 0 ならどの画素も見えない
float material_alpha(const PbrMaterial& m);
// 後ろが透けて見える質感 (クリスタルなどの透けて見える割合、または半透明で opacity < 1)。不透明なものの後に奥から描く
bool is_translucent(const PbrMaterial& m);
// 拡散の色。金属と、透ける (transmission) 分は拡散しないので 0
Vec3 diffuse_color(const PbrMaterial& m);
// 表面から中へ屈折する向き (v は表面から視点へ、n は外向き。どちらも単位ベクトル)。
// eta = 1 / 屈折率。全反射は外から入るときには起きない
Vec3 refract_into(Vec3 v, Vec3 n, float eta);
// クリスタルの、中を通る光の分け方。n・v は単位ベクトル (n は視点側へ向けたもの)
//   bend: 屈折で曲がる大きさ (中へ屈折した向きと視線の差の長さ × 屈折の強さ)。大きく曲がる面 (ベベルなど) ほど
//         後ろの映像はまっすぐ見えないので、透けて見える割合を減らす
//         (bend が kCrystalBendStart〜kCrystalBendFull で 1 → 0 へ滑らかに)
//   env_weight: 屈折した向きの環境を足す重み、coverage: 出力のα (覆う割合。透けない材質は 1)
//   env_color: 屈折した向きの環境に掛ける色 (基本色と厚みの吸収を掛けた重み)。厚み 0 なら base_color × env_weight
//   scene_color: 屈折した先に写るシーンの物の色 (乗算済み) に掛ける色。厚みのある質感だけ (refraction.hpp)
struct TransmissionTerms {
    float env_weight = 0.0f;
    float coverage = 1.0f;
    Vec3 env_color{0.0f, 0.0f, 0.0f};
    Vec3 scene_color{0.0f, 0.0f, 0.0f};
};
inline constexpr float kCrystalBendStart = 0.12f;
inline constexpr float kCrystalBendFull = 0.35f;
// scene_alpha: 屈折した先にシーンの物がある割合 (0 = 無い。後ろの映像か環境だけ)。物がある所は曲げて見せられるので、
// 大きく曲がる面でも透けて見える割合を減らさない
TransmissionTerms transmission_terms(const PbrMaterial& m, Vec3 n, Vec3 v, float scene_alpha = 0.0f);
// 中へ屈折した向き (曲がりを kRefractionBoost 倍に強調し、屈折の強さを掛ける。単位ベクトル)
inline constexpr float kRefractionBoost = 3.0f;
Vec3 refracted_direction(const PbrMaterial& m, Vec3 n, Vec3 v, float channel_ior);
// 厚みのある質感として扱う割合 (0 = 厚み 0、kVolumeFull px 以上で 1)。厚みを 0 からキーで動かしても見た目が飛ばないように
inline constexpr float kVolumeFull = 20.0f;
float volume_blend(const PbrMaterial& m);
// 厚み (M1-6): 中を進む間に光が染まる割合 (Beer-Lambert の吸収)。基本色を (進む長さ ÷ kAbsorptionDistance) 乗したもの。
// 進む長さ = 厚み ÷ 屈折した向きと面の角度の cos (斜めに見る所ほど長い)。厚み 0 なら 1 (吸収なし)。
// 後ろの映像を透かす分 (出力のα) は色ごとに変えられないので、一番吸収される色の割合だけ透かし、
// ほかの色の残りは屈折した向きの環境の光で補う (transmission_terms)
inline constexpr float kAbsorptionDistance = 100.0f;
Vec3 volume_absorption(const PbrMaterial& m, Vec3 n, Vec3 v);
// 出力のα (透けて見える分と透明の扱い material_alpha の両方。フレネルの輪郭の色とラメの粒は透けない)
float surface_coverage(const PbrMaterial& m, Vec3 n, Vec3 v);

// 発光に掛ける割合 (M1-8。ホログラムなど、輪郭だけが光る見た目)。n_dot_v = 法線と視線の cos。
// 正面を向いた面ほど (1 - n_dot_v)^kEdgePower で暗くし、emission_edge で効き具合を決める
inline constexpr float kEdgePower = 2.0f;
float edge_emission(const PbrMaterial& m, float n_dot_v);

// 質感のプリセット。値は代表的な実測値 (金属の F0) をもとにした目安
enum class MaterialPreset : std::uint8_t {
    Gold = 0,
    Silver,
    Copper,
    Chrome,
    RedMetal,     // 赤のメタリック (遊技文字の赤メタ)
    BlueMetal,
    GreenMetal,
    PinkGold,
    WhitePlastic,
    BlackPlastic,
    Crystal,      // クリスタル (透明、屈折率 1.55、弱い分散)
    Diamond,      // ダイヤ (透明、屈折率 2.42、強い分散)
    ColorMetal,   // 色のメタル: 白い金属。色 (tinted) を掛けて指定の色の金属にする (3Dシーンで追加 12/10)
    // 3Dシーンの M1-8 で追加。木目・コンクリートの画像は scene3d の apply_preset_values が入れる (builtin_image.hpp)
    Aluminum,
    Glass,        // ガラス (透明。厚みがあり、後ろの物が曲がって見える)
    Plastic,      // 色付きのプラスチック
    Rubber,
    Ceramic,
    Wood,
    Concrete,
    Emissive,     // 自分で光る (ネオン)
    Hologram,     // ホログラム (半透明の走査線 + 輪郭の光)
    // 宝石 (M2-44)。屈折率・分散は実物の値、色は 100 px 進んだときの光の色
    Ruby,
    Garnet,
    PinkSapphire,
    RoseQuartz,   // 少し濁った石
    Topaz,
    Citrine,
    Peridot,
    Emerald,
    Paraiba,      // パライバトルマリン
    Aquamarine,
    Sapphire,
    Tanzanite,
    Amethyst,
    SmokyQuartz,
    Count,
};
constexpr int kMaterialPresetCount = static_cast<int>(MaterialPreset::Count);

PbrMaterial preset_material(MaterialPreset preset);

// 面の種類ごとの材質。前面側・背面側のベベルは共通
struct FaceMaterials {
    PbrMaterial front;
    PbrMaterial bevel;
    PbrMaterial side;
    PbrMaterial back;
};
const PbrMaterial& face_material(const FaceMaterials& m, FaceId face);
// GPU の定数バッファに並べる順 (0 前面, 1 ベベル, 2 側面, 3 背面)
int face_material_slot(FaceGroup group);

// 4 面とも同じ材質
FaceMaterials uniform_face_materials(const PbrMaterial& m);

// 色を掛けた材質 (tint はリニアの色。白なら元のまま)。縁取りの「色」に使う
PbrMaterial tinted(const PbrMaterial& m, Vec3 tint);

// 文字と縁取り (FaceId::layer) ごとの材質
struct MeshMaterials {
    FaceMaterials text;
    std::array<FaceMaterials, kMaxBorderLayers> borders{};
};
// layer が範囲外なら一番外側の縁のものを使う
const PbrMaterial& mesh_material(const MeshMaterials& m, FaceId face);
// GPU の定数バッファに並べる順: layer * 4 + face_material_slot(group)
inline constexpr int kMeshMaterialSlots = (kMaxBorderLayers + 1) * 4;
int mesh_material_slot(FaceId face);

// ---- 反射の式 ----

// GGX (Trowbridge-Reitz) の法線分布。a = roughness^2
float ggx_distribution(float n_dot_h, float roughness);

// 環境の映り込みの強さ (split-sum 近似の後半)。Karis "Physically Based Shading on Mobile" (2014) の近似式。
// F0 と粗さと視線の角度から、反射のフレネルと粗さによる減衰をまとめて返す
Vec3 env_brdf_approx(Vec3 f0, float roughness, float n_dot_v);

// ACES のトーンマップ (Narkowicz 2015 の近似)。HDR → 0〜1
Vec3 tonemap_aces(Vec3 c);

float srgb_to_linear(float c);
float linear_to_srgb(float c);
Vec3 srgb_to_linear(Vec3 c);

}  // namespace text3d
