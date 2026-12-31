#pragma once
// 描画 (Renderer) を分けたファイル (renderer_*.cpp・d3d_renderer.cpp) だけが使う、共通の物 (M2-60。docs/code-map.md)
//   - シェーダの b・t・s・u の番号の表。新しい番号はここに足す (前の番号とぶつからないことを static_assert で見る)
//   - 2 つ以上のファイルが使う、HLSL の cbuffer・struct と同じ並びの構造体。1 つの機能だけの物は、その .cpp に置く
//   - core の値を GPU へ渡す形に直す小さな関数
// Renderer の外 (scene3d_render を使う側) からは include しない。外へ見せる物は d3d_renderer.hpp
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <string>

#include "d3d_renderer.hpp"

namespace text3d::win {

using Microsoft::WRL::ComPtr;

constexpr DXGI_FORMAT kColorFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr DXGI_FORMAT kDepthFormat = DXGI_FORMAT_D32_FLOAT;
constexpr UINT kMaxSize = static_cast<UINT>(kMaxTextureSize);

// HLSL の struct Material と同じ並び (16 バイト境界)
struct GpuMaterial {
    float base[3];
    float metallic;
    float roughness;
    float emission[3];
    float transmission;
    float ior;
    float dispersion;
    float see_through;
    float opacity;  // 出力のαの倍率 (material_alpha。不透明 1、半透明は不透明度)
    float specular;
    float refraction;
    std::uint32_t projection;  // 画像の貼り方 (UvProjection。M1-4)
    float thickness;           // 厚み (px。M1-6)
    float emission_edge;       // フレネルの発光 (M1-8)
    float iridescence;         // 虹色の映り込みの強さ (M1-9)
    float film_thickness;      // 虹色の膜の厚さ (nm)
};
static_assert(sizeof(GpuMaterial) == 80);

// HLSL の struct Style と同じ並び。シェーダーの種類・種類の色と値 (M2-26)
struct GpuStyle {
    float color[3];
    std::uint32_t type;
    float params[4];
};
static_assert(sizeof(GpuStyle) == 32);

// scene.hlsl の cbuffer Range (b2): 範囲ごとの質感 (M1-2。37 個目以降のモデルの質感)。use 0 なら頂点の面の枠の値
struct RangeConstants {
    GpuMaterial material;
    std::uint32_t use;
    std::uint32_t refract;  // 1 = 後ろの絵の写しを読む (M1-6)
    std::uint32_t reflect;  // 1 = 映った物の色を足す、2 = 物が映る画素だけを描き直す (M2-39)
    std::uint32_t pad;
    GpuStyle style;
};
static_assert(sizeof(RangeConstants) == 128);

// scene.hlsl の cbuffer Styles (b4)。標準でない種類の質感がある物を描くときだけ書く
struct StylesConstants {
    GpuStyle styles[kMeshMaterialSlots];
    GpuStyle groove_styles[kEffectBorderLayers + 1];
    GpuStyle letter_styles[4 * kMaxLetterMaterials];
};

// HLSL の struct Pattern と同じ並び (core の SurfacePattern)
struct GpuPattern {
    std::uint32_t type;
    std::uint32_t mask;
    float strength;
    float scale;
    float color[3];
    float angle;
};
static_assert(sizeof(GpuPattern) == 32);

// HLSL の struct Light と同じ並び (core の scene3d::ShadeLight)
struct GpuLight {
    float radiance[3];
    std::uint32_t type;
    float position[3];
    std::uint32_t flags;  // bit 0 = 円、bit 8〜15 = 減衰、bit 16〜 = 配光の番号 + 1
    float forward[3];
    float radius;
    float half_right[3];
    float falloff_distance;
    float half_up[3];
    float cos_outer;
    float cos_inner;
    std::int32_t shadow_first;  // 影の最初のスライス (-1 なら影なし)
    float shadow_darkness;
    float source_radius;
};
static_assert(sizeof(GpuLight) == 96);

// HLSL の struct ShadowSlice と cbuffer Shadows と同じ並び (core の scene3d::ShadowSlice)
struct GpuShadowSlice {
    float mat[16];
    float near_z;
    float far_z;
    float scale;
    std::uint32_t flags;  // bit 0 = 正射影、bit 1 = 何も写らない
};
static_assert(sizeof(GpuShadowSlice) == 80);
struct ShadowsConstants {
    GpuShadowSlice slices[kMaxShadowSlices];
    float info[4];  // 縦横 (px), 1 / 縦横, -, -
};
static_assert(kMaxShadowSlices == 48, "scene.hlsl の shadow_slices[] の数と合わせる");

// 変形 1 つ (deform.hlsl の Deform)
struct GpuDeform {
    float axis[3];
    std::uint32_t type;
    float u[3];
    float lo;
    float v[3];
    float hi;
    float center[3];
    float base;
    float length;
    float amount;
    float freq;
    float phase;
};
static_assert(sizeof(GpuDeform) == 80);
static_assert(kMaxMeshDeforms == 8, "scene.hlsl / shadow.hlsl の deforms[] の数と合わせる");

// グループの座標で掛ける変形 (M2-17) の行列 (scene.hlsl / shadow.hlsl の deform_to・deform_from)。行ごと、4 行目は (0, 0, 0, 1) なので持たない
struct GpuDeformSpace {
    float to[3][4];
    float from[3][4];
};
static_assert(sizeof(GpuDeformSpace) == 96);

inline void put_deform_space(const DrawItem& item, GpuDeformSpace& out, std::uint32_t& in_group) {
    in_group = item.deform_count > 0 && item.deform_in_group ? 1u : 0u;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
            out.to[r][c] = item.deform_to.m[r][c];
            out.from[r][c] = item.deform_from.m[r][c];
        }
    }
}

// 変形 (DrawItem) を定数に写す
inline void put_deforms(const DrawItem& item, GpuDeform (&out)[kMaxMeshDeforms], std::uint32_t& count, float& eps) {
    const auto put = [](float* dst, Vec3 v) {
        dst[0] = v.x;
        dst[1] = v.y;
        dst[2] = v.z;
    };
    count = static_cast<std::uint32_t>(std::clamp(item.deform_count, 0, kMaxMeshDeforms));
    eps = item.deform_eps > 0.0f ? item.deform_eps : 1.0f;
    for (std::uint32_t i = 0; i < count; ++i) {
        const MeshDeform& d = item.deforms[i];
        GpuDeform& g = out[i];
        put(g.axis, d.axis);
        g.type = static_cast<std::uint32_t>(d.type);
        put(g.u, d.u);
        g.lo = d.lo;
        put(g.v, d.v);
        g.hi = d.hi;
        put(g.center, d.center);
        g.base = d.base;
        g.length = d.length;
        g.amount = d.amount;
        g.freq = d.freq;
        g.phase = d.phase;
    }
}

// shadow.hlsl の cbuffer ShadowPass
struct ShadowPassConstants {
    float slice_world_view_proj[16];
    GpuDeform deforms[kMaxMeshDeforms];
    std::uint32_t deform_count;
    float deform_eps;
    // 平面・三面投影の範囲 (切り抜きの影。M1-5)
    float proj_inv_planar;
    float proj_inv_box;
    float proj_center[3];
    std::uint32_t deform_in_group;  // グループの座標で変形する (M2-17)
    GpuDeformSpace deform_space;
    std::uint32_t copy_count;  // 写しの数 (0 なら写しでなく 1 つ。M2-49)
    std::uint32_t pad[3];
};
static_assert(sizeof(ShadowPassConstants) == 64 + 80 * kMaxMeshDeforms + 32 + sizeof(GpuDeformSpace) + 16);

// texture_maps.hlsl の cbuffer Textures (b3。M1-5)
struct GpuTexSlot {
    float u[3];
    float strength;
    float v[3];
    std::uint32_t mode;
};
struct TexturesConstants {
    GpuTexSlot slots[kTextureKindCount];
    std::uint32_t bits;
    std::uint32_t alpha_mode;
    float opacity;
    float cutoff;
    std::uint32_t projection;
    std::uint32_t pad[3];
    float height_range[2];  // 高さの画像の値の範囲 (反転の後。core の HeightRange。M1-11)
    float height_size[2];   // 高さの画像の大きさ (px)
};
static_assert(sizeof(TexturesConstants) == 32 * kTextureKindCount + 48);
static_assert(kTextureKindCount == 9, "texture_maps.hlsl の tex_slots[] の数と合わせる");
constexpr UINT kTexSrvFirst = 4;      // t4〜
constexpr UINT kTexSamplerFirst = 3;  // s3〜
constexpr UINT kTexSlots = static_cast<UINT>(kTextureKindCount);
constexpr UINT kProfileSrv = 13;        // t13 (配光。質感の画像の t4〜t12 の次。M2-23)
constexpr UINT kLensCb = 5;             // b5 (頂点シェーダ。被写界深度の高品質。M2-25d)
constexpr UINT kMirrorSampler = 12;     // s12 (鏡の環境。質感の画像の s3〜s11 の次)
constexpr UINT kRaysCb = 6;             // b6 (レイトレーシング。M2-34)
constexpr UINT kRayRoundCb = 7;         // b7 (光線を詰め直しながら追う。計算シェーダだけ。M2-36)
constexpr UINT kRayListSrv = 19;        // t19・t20 (光線の並びと数。計算シェーダだけ)
constexpr UINT kRayLightSrv = 5;        // t5・t6 (集めた光。最後に足すときだけ)
constexpr UINT kRayUavs = 5;            // u0〜u4 (raytrace.hlsl の計算シェーダが書く所)
constexpr UINT kCrystalCb = 7;          // b7 (クリスタルの中を通る光。M2-35)
constexpr UINT kCrystalSrvFirst = 19;   // t19 = その光 (scene.hlsl が読む)、t20・t21 = 絵の写しと同じときの深度 (crystal.hlsl が読む)
constexpr UINT kCrystalSrvs = 3;
constexpr UINT kReflectCb = 7;          // b7 (映り込み。計算シェーダだけ。M2-39)
constexpr UINT kReflectSrvFirst = 22;   // t22〜t25 (reflect.hlsl の reflect_position・reflect_normals・reflect_seen・reflect_width)
constexpr UINT kReflectSrvs = 4;
static_assert(kCrystalSrvFirst + kCrystalSrvs == kReflectSrvFirst);
constexpr UINT kPhotonsCb = 7;          // CS・VS の b7 (caustics.hlsl。M2-37)
constexpr UINT kCausticsCb = 8;         // b8 (クリスタルを通ったライトの光。M2-37)
constexpr UINT kCausticSrvFirst = 26;   // t26 = その絵、t27 = ガラスでない面の奥行き
constexpr UINT kCausticSrvs = 2;
constexpr UINT kSplatSrv = 24;          // VS の t24 (落ちた点の並び)
static_assert(kReflectSrvFirst + kReflectSrvs == kCausticSrvFirst);
constexpr UINT kLateSrvs = kCrystalSrvs + kReflectSrvs + kCausticSrvs;  // t19〜t27 (描く前の値を取っておく所)
constexpr UINT kComputeSrvs = kCausticSrvFirst + kCausticSrvs;
constexpr UINT kCopiesSrv = 28;         // VS・PS の t28 (写しの行列。copies.hlsl。M2-49)
static_assert(kCausticSrvFirst + kCausticSrvs == kCopiesSrv);
constexpr UINT kFogCb = 9;              // b9 (霧。fog.hlsl。M2-54)
constexpr UINT kFogSrv = 29;            // t29 (その格子)
static_assert(kCopiesSrv + 1 == kFogSrv);
constexpr UINT kVolumeCb = 10;          // b10 (煙・雲。volume.hlsl。M2-55)
constexpr UINT kVolumeSrvFirst = 30;    // t30〜t36 (値・光・模様・深度・MSAA の深度・レイトレーシングの見える面と位置)
constexpr UINT kVolumeSrvs = 7;
constexpr UINT kVolumeSampler = 13;     // s13・s14 (繰り返し・端で止める)
constexpr UINT kVolumeUav = 1;          // u1・u2 (値・光。u0 は fog_volume.hlsl)
static_assert(kFogSrv + 1 == kVolumeSrvFirst);
// 空気中の浮遊物 (motes.hlsl。M2-56) は、煙・雲と同じ所を使う: b10・u1・t30〜t34 (粒・届いた光・質感・深度・MSAA の深度)。t30・t31 は VS も
constexpr UINT kMotesCb = kVolumeCb, kMotesUav = kVolumeUav, kMotesSrvFirst = kVolumeSrvFirst, kMotesVsSrvs = 2;
constexpr UINT kEffectsCb = 11;          // PS の b11 (描く文字の質感の効果。M2-79)
constexpr UINT kEffectsSrvFirst = 37;    // CS の t37・t38 (使う効果の組の表。光線の先で引く)
constexpr UINT kEffectsSrvs = 2;
static_assert(kVolumeSrvFirst + kVolumeSrvs == kEffectsSrvFirst);
static_assert(kTexSamplerFirst + kTexSlots == kMirrorSampler);
static_assert(kTexSrvFirst + kTexSlots == kProfileSrv);
static_assert(kProfileSrv + 1 == kRaySrvFirst);

struct SceneConstants {
    float world_view_proj[16];
    float world[16];
    float eye[3];
    float exposure;
    float env_rotation;
    float env_intensity;
    std::uint32_t view_mode;
    std::uint32_t light_count;
    float env_max_level;
    float ambient[3];
    GpuLight lights[kMaxSceneLights];
    GpuMaterial materials[kMeshMaterialSlots];  // core の mesh_material_slot の順
    std::uint32_t item_flags;  // bit 0 = 影を受ける、bit 1 = 影だけ (S4-6)、bit 2・8〜 = 奥行きの区切り (scene.hlsl)
    std::uint32_t copy_count;  // 写しの数 (0 なら写しでなく 1 つ。M2-49)
    std::uint32_t item_pad[2];
    // 変形 (S6-5)
    GpuDeform deforms[kMaxMeshDeforms];
    std::uint32_t deform_count;
    float deform_eps;
    // 平面・三面投影の範囲 (core の ProjectionFrame。M1-4)
    float proj_inv_planar;
    float proj_inv_box;
    float proj_center[3];
    std::uint32_t deform_in_group;  // グループの座標で変形する (M2-17)
    GpuDeformSpace deform_space;
    // 後ろの物の屈折 (M1-6)
    float view_proj[16];
    float copy_info[4];  // 1 / 写しの大きさ、一番粗いミップの段、写しの幅
    // 環境の詳しい調節 (M2-21)
    float env_tilt[3][4];
    float env_tint[3];
    float env_saturation;
    float env_contrast;
    float env_inv_average;
    float env_reflection;
    float env_diffuse;
    std::uint32_t env_flags;  // bit 0 傾きあり、bit 1 色の調節あり
    std::uint32_t env_pad[3];
    float frame_info[4];  // 出力の枠 (M2-66): 左上 (px)、1 / 高さ、幅
};
static_assert(kMeshMaterialSlots == 36, "scene.hlsl の materials[] の数と合わせる");
static_assert(kMaxSceneLights == 32, "scene.hlsl の lights[] の数と合わせる");
static_assert(sizeof(SceneConstants) == 176 + 96 * kMaxSceneLights + sizeof(GpuMaterial) * kMeshMaterialSlots + 16 + 80 * kMaxMeshDeforms + 32 +
                                            sizeof(GpuDeformSpace) + 80 + 96 + 16);
static_assert(offsetof(SceneConstants, deforms) % 16 == 0);

// 文字の質感の効果 1 組 (M2-79。core の TextEffectParams)。scene.hlsl の struct TextEffects・LetterEffects と同じ並び。
// 描くときは cbuffer (b11)、光線の先では表 (t37・t38) で読む。表の 1 つは 2048 バイトまで
struct GpuTextEffects {
    float shine_dir[2];
    float shine_center;
    float shine_width;
    float shine_color[3];
    float shine_softness;
    float shine_strength;
    std::uint32_t shine_mask;
    float shine_pad[2];
    GpuPattern patterns[kMaxSurfacePatterns];  // 傷や模様
    float grad_stops[kMaxGradientStops][4];    // 多色グラデーション: 色 (リニア) と位置 (0〜1)、位置の小さい順
    float grad_dir[2];
    std::uint32_t grad_count;  // 0 ならなし
    std::uint32_t grad_mask;
    float grad_whole[4];  // 「文字列全体」の範囲 (lo.x, lo.y, hi.x, hi.y)
    std::uint32_t grad_blend;  // 0 掛ける, 1 置き換える
    std::uint32_t grad_range;  // 0 文字列全体, 1 文字ごと
    float grad_pad[2];
    float iri_strength;  // 虹色の映り込み
    float iri_thickness;
    float iri_variation;
    float iri_scale;
    std::uint32_t iri_mask;
    float iri_pad[3];
    float glow_color[3];  // 文字本体の発光 (core/include/text3d/text_glow.hpp)。点滅は掛けてある
    float glow_strength;
    std::uint32_t glow_mask;
    std::uint32_t glow_mode;  // 0 指定の色 / 1 面の色
    float glow_pad[2];
    // 側面の溝 (core/include/text3d/side_groove.hpp)。[縁の番号 (0 = 文字, 1〜4 = 縁取り。5 本目からは 4 と同じ)]
    std::uint32_t groove_info[kEffectBorderLayers + 1][4];  // 本数 (0 ならなし), 当てる面のビット, 底まで切るか, 底の質感が 1 つ内側と同じか
    float groove_shape[kEffectBorderLayers + 1][4];         // 幅, 深さ, 暗さ, -
    float groove_range[kEffectBorderLayers + 1][4];  // 縁ごとの側面の奥行きの範囲 (z0, z1, -, -)
    GpuMaterial groove_mats[kEffectBorderLayers + 1];  // 底まで切った溝の底の質感 (1 つ内側と同じでないとき)
    // 縁取りごとのグラデーション ([i] = 縁取り i + 1)。色の並びは grad_stops と同じ
    float bgrad_stops[kEffectBorderLayers][kMaxGradientStops][4];
    float bgrad_box[kEffectBorderLayers][4];          // 範囲 = 縁取りの外接矩形 (lo.x, lo.y, hi.x, hi.y)
    float bgrad_dir[kEffectBorderLayers][4];          // 向き (x, y, -, -)
    std::uint32_t bgrad_info[kEffectBorderLayers][4];  // 色の数 (0 ならなし), 当てる面のビット, 0 掛ける / 1 置き換える, 発光の強さ (float のビット)
};
// 文字ごとの質感: [(番号 - 1) * 4 + 面] の材質、文字のグラデーションも掛けるか (ビット 番号 - 1)、
// 位置ごとの番号 (4 ビットずつ、1 つの uint に 8 文字)
struct GpuLetterEffects {
    GpuMaterial mats[kMaxLetterMaterials * 4];
    std::uint32_t flags[4];
    std::uint32_t ids[kMaxLetterMaterialLetters / 8];
};
struct GpuEffectSet {
    GpuTextEffects text;
    GpuLetterEffects letters;
};
static_assert(kMaxSurfacePatterns == 4, "scene.hlsl の patterns[] の数と合わせる");
static_assert(kMaxGradientStops == 8, "scene.hlsl の grad_stops[] の数と合わせる");
static_assert(kEffectBorderLayers == 4, "scene.hlsl の bgrad_*・groove_range の数と合わせる");
static_assert(kMaxLetterMaterials == 3 && kMaxLetterMaterialLetters == 1024, "scene.hlsl の LetterEffects の数と合わせる");
static_assert(sizeof(GpuTextEffects) == 48 + 32 * kMaxSurfacePatterns + 16 * kMaxGradientStops + 48 + 32 + 32 + (16 * 3 + sizeof(GpuMaterial)) * (kEffectBorderLayers + 1) +
                                            16 * kMaxGradientStops * kEffectBorderLayers + 48 * kEffectBorderLayers);
static_assert(sizeof(GpuLetterEffects) == sizeof(GpuMaterial) * 4 * kMaxLetterMaterials + 16 + 4 * (kMaxLetterMaterialLetters / 8));
static_assert(sizeof(GpuTextEffects) <= 2048 && sizeof(GpuTextEffects) % 16 == 0 && sizeof(GpuLetterEffects) <= 2048 && sizeof(GpuLetterEffects) % 16 == 0);
static_assert(offsetof(GpuTextEffects, patterns) % 16 == 0 && offsetof(GpuTextEffects, groove_info) % 16 == 0 && offsetof(GpuTextEffects, bgrad_stops) % 16 == 0);
static_assert(offsetof(GpuEffectSet, letters) == sizeof(GpuTextEffects));

inline GpuLight to_gpu(const SceneLight& l) {
    GpuLight g{};
    const auto put = [](float* dst, Vec3 v) {
        dst[0] = v.x;
        dst[1] = v.y;
        dst[2] = v.z;
    };
    put(g.radiance, l.radiance);
    g.type = static_cast<std::uint32_t>(l.type);
    put(g.position, l.position);
    g.flags = (l.disc ? 1u : 0u) | (static_cast<std::uint32_t>(l.falloff) << 8) | (static_cast<std::uint32_t>(l.profile + 1) << 16);
    put(g.forward, l.forward);
    g.radius = l.radius;
    put(g.half_right, l.half_right);
    g.falloff_distance = l.falloff_distance;
    put(g.half_up, l.half_up);
    g.cos_outer = l.cos_outer;
    g.cos_inner = l.cos_inner;
    g.shadow_first = l.shadow_first;
    g.shadow_darkness = std::clamp(l.shadow_darkness, 0.0f, 1.0f);
    g.source_radius = std::max(l.source_radius, 0.0f);
    return g;
}

inline GpuMaterial to_gpu(const PbrMaterial& m) {
    return {{m.base_color.x, m.base_color.y, m.base_color.z},
            m.metallic,
            m.roughness,
            {m.emission.x, m.emission.y, m.emission.z},
            m.transmission,
            m.ior,
            m.dispersion,
            m.see_through,
            material_alpha(m),
            std::isfinite(m.specular) ? std::max(m.specular, 0.0f) : 1.0f,
            std::isfinite(m.refraction) ? std::clamp(m.refraction, 0.0f, 1.0f) : 1.0f,
            static_cast<std::uint32_t>(m.projection),
            std::isfinite(m.thickness) ? std::max(m.thickness, 0.0f) : 0.0f,
            std::isfinite(m.emission_edge) ? std::clamp(m.emission_edge, 0.0f, 1.0f) : 0.0f,
            std::isfinite(m.iridescence) ? std::clamp(m.iridescence, 0.0f, 1.0f) : 0.0f,
            std::isfinite(m.film_thickness) ? std::max(m.film_thickness, 0.0f) : 0.0f};
}

inline GpuStyle to_gpu_style(const PbrMaterial& m) {
    return {{m.shader_color.x, m.shader_color.y, m.shader_color.z},
            static_cast<std::uint32_t>(m.shader),
            {m.shader_params[0], m.shader_params[1], m.shader_params[2], m.shader_params[3]}};
}

struct PostConstants {
    std::uint32_t tonemap;
    std::uint32_t encode_srgb;
    float bloom_intensity;
    float glint_intensity;
    float out_size[2];       // 書く所の内部の大きさ (出力 × ssaa)
    std::uint32_t ssaa;      // 高品質の縮小の倍率 (1 = なし)
    float pad2;
    float origin[2];         // 書く所の左上 (内部の px)
    float pad3[2];
};
static_assert(sizeof(PostConstants) == 48);

inline void copy_matrix(float (&dst)[16], const Mat4& m) {
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) dst[i * 4 + j] = m.m[i][j];
    }
}

inline std::wstring hr_text(const wchar_t* what, HRESULT hr) {
    wchar_t buf[160];
    std::swprintf(buf, std::size(buf), L"%ls (hr=0x%08lX)", what, static_cast<unsigned long>(hr));
    return buf;
}

// GpuVertex の並び
constexpr D3D11_INPUT_ELEMENT_DESC kVertexElements[] = {
    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"FACEID", 0, DXGI_FORMAT_R32_UINT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"RESTPOS", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"GLYPHBOX", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"LETTER", 0, DXGI_FORMAT_R32_UINT, 0, 56, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 60, D3D11_INPUT_PER_VERTEX_DATA, 0},
};
static_assert(sizeof(GpuVertex) == 68);

// 標準でないシェーダーの種類 (M2-26) の質感があるか
inline bool styled(const PbrMaterial& m) { return m.shader != ShaderType::Standard; }
// レイトレーシング (M2-34) で描くか
inline bool ray_traced(const FrameParams& params) { return params.ray_passes > 0 && params.view_mode == 0; }
inline bool styled(const FaceMaterials& f) { return styled(f.front) || styled(f.bevel) || styled(f.side) || styled(f.back); }

void put_lights(SceneConstants& c, const FrameParams& params, bool shadows);  // renderer_items.cpp

}  // namespace text3d::win
