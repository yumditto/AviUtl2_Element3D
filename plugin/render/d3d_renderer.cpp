#include "d3d_renderer.hpp"

#include <d3dcompiler.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <initializer_list>
#include <memory>
#include <future>
#include <mutex>
#include <numeric>
#include <utility>

#include "render_shaders.hpp"
#include "text3d/ambient_occlusion.hpp"
#include "text3d/bloom.hpp"
#include "text3d/crystal_light.hpp"
#include "text3d/supersample.hpp"
#include "text3d/half.hpp"
#include "text3d/parallel.hpp"
#include "text3d/ray_sampling.hpp"
#include "text3d/reflection.hpp"
#include "text3d/text_mesh.hpp"

using Microsoft::WRL::ComPtr;

namespace text3d::win {

namespace {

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

void put_deform_space(const DrawItem& item, GpuDeformSpace& out, std::uint32_t& in_group) {
    in_group = item.deform_count > 0 && item.deform_in_group ? 1u : 0u;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
            out.to[r][c] = item.deform_to.m[r][c];
            out.from[r][c] = item.deform_from.m[r][c];
        }
    }
}

// 変形 (DrawItem) を定数に写す
void put_deforms(const DrawItem& item, GpuDeform (&out)[kMaxMeshDeforms], std::uint32_t& count, float& eps) {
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
constexpr UINT kRayGroup = 64;          // raytrace.hlsl の RAY_GROUP
// 詰め直すまでに進める回数 (raytrace.hlsl の ray_steps)。最後 (RAY_STEPS) は残りの全部。はね返るほど続く光線は減るので、後の方はまとめる
// (RTX 3080 で 9 通り計った。1 回ごとに 6 段まで分けても 1% しか変わらない。docs/m2-raytracing.md の「重さ」)
constexpr std::uint32_t kRayRounds[] = {1, 1, 2, 56};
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
constexpr std::uint64_t kCopyKeepRenders = 8;  // 使わなくなった写しのバッファを捨てるまでの、render の回数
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
// 1 度に GPU へ渡す束の数と、落ちた点を入れておける数 (束 1 つの枝ごとに 1 点。入りきらない弱い光は捨てる)
constexpr UINT kPhotonBatch = 1u << 16, kPhotonGroup = 64u, kSplatRoom = kPhotonBatch * 4u;
constexpr UINT kCrystalGroups = 2048;    // クリスタルを並べて追う組の数 (64 画素ずつ。M2-38)。GPU が一度に持てる数より多ければよい (余った組はすぐ終わる)
// レイトレーシング: GPU に 1 度に渡す仕事の長さの目安 (Windows は 2 秒を超えた仕事を止める)、分ける数 (縦横それぞれ) の上限、
// フレームの最初の 1 回の下限 (前のフレームが軽くても、急に重いシーンになることがある)、先に積んでおく仕事の長さ
constexpr double kRayTileMs = 40.0;
constexpr int kRayTilesMax = 8;
constexpr int kRayTilesFirst = 4;
constexpr double kRayAheadMs = 60.0;
constexpr int kRayKeepRenders = 60;  // 使わなくなってから、絵と形のメモリを放すまでに描く回数 (何個ものオブジェクトを交互に描くことがある)
static_assert(kTexSamplerFirst + kTexSlots == kMirrorSampler);
static_assert(kTexSrvFirst + kTexSlots == kProfileSrv);
static_assert(kProfileSrv + 1 == kRaySrvFirst);

// raytrace.hlsl の cbuffer Rays (b6。M2-34)
struct RaysConstants {
    std::uint32_t index;
    std::uint32_t mask;
    float share;
    float shift;
    float weight[3];
    float backdrop;
    float backdrop_gain;
    std::uint32_t pad[3];
};
static_assert(sizeof(RaysConstants) == 48);

// raytrace.hlsl の cbuffer RayRound (b7。M2-36)
struct RayRoundConstants {
    std::uint32_t tile[4] = {0, 0, 0, 0};
    std::uint32_t begin = 0;
    std::uint32_t steps = 0;
    std::uint32_t capacity = 0;
    std::uint32_t pad = 0;
};
static_assert(sizeof(RayRoundConstants) == 32);
// crystal.hlsl の cbuffer Crystal (b7。M2-35)
struct CrystalConstants {
    float dir[3];
    std::uint32_t root;
    float right[3];
    std::uint32_t samples;
    float up[3];
    std::uint32_t rays;
    float origin[3];
    float least;
    float size[2];
    float pixel;
    float same;
    float copy_size[2];
    float copy_pixel;
    std::uint32_t copy_samples;
    float near_z;
    float far_z;
    float backdrop;
    float backdrop_gain;
    float shift[2];
    float slide[2];
    std::uint32_t enough;
    std::uint32_t waves;
    std::uint32_t corner[2];
    std::uint32_t area[2];
    std::uint32_t end;
    std::uint32_t pad;
};
static_assert(sizeof(CrystalConstants) == 160);

// reflect.hlsl の cbuffer Reflect (b7。M2-39)
struct ReflectConstants {
    std::uint32_t origin[2];
    std::uint32_t end[2];
    float copy_size[2];
    float copy_pixel;
    std::uint32_t copy_samples;
    float near_z;
    float far_z;
    float pixel;
    float least;
    std::uint32_t samples;
    std::uint32_t enough;
    std::uint32_t rays;
    std::uint32_t first;
    std::uint32_t lens;
    std::uint32_t rough;
    std::uint32_t stride;
    std::uint32_t pad;
};
static_assert(sizeof(ReflectConstants) == 80);

// caustics.hlsl の cbuffer Photons (b7。M2-37)
struct PhotonConstants {
    float origin[3];
    std::uint32_t ortho;
    float dir[3];
    std::uint32_t light;
    float right[3];
    std::uint32_t rays;
    float up[3];
    float least;
    float view_proj[16];
    float lo[2];
    float cell[2];
    std::uint32_t grid[2];
    std::uint32_t first;
    std::uint32_t count;
    float size;
    std::uint32_t slice;
    std::uint32_t room;
    float radius;
    float near_z;
    float far_z;
    float texel;
    std::uint32_t floors;
};
static_assert(sizeof(PhotonConstants) == 192);
constexpr UINT kSplatStride = 48;  // caustics.hlsl の PhotonSplat

// scene.hlsl の cbuffer Caustics (b8。M2-37)
constexpr std::size_t kMaxCaustics = 8;  // core の scene3d::kMaxShadowLights
struct CausticsConstants {
    struct View {
        float mat[16];
        float texel;
        float strength;
        std::uint32_t ortho;
        std::uint32_t pad;
    } views[kMaxCaustics];
    std::uint32_t of[kMaxSceneLights];  // ライトの番号 → views の番号 + 1 (0 なら無し)
};
static_assert(sizeof(CausticsConstants) == 80 * kMaxCaustics + 4 * kMaxSceneLights);

// fog.hlsl の cbuffer Fog (b9。M2-54)
struct FogConstants {
    float view_proj[16];
    float first;
    float log;
    float slices;
    std::uint32_t on;
    float center[3];
    float thick;
    float right[3];
    float start;
    float down[3];
    float range;
    float color[3];
    float side;
    float ambient[3];
    float light;
    float base;
    float fade;
    float noise;
    float noise_scale;
    float noise_offset[3];
    float noise_cos;
    std::uint32_t cells[3];
    float noise_sin;
    std::uint32_t steps;
    float pixel[2];
    float pad;
    float gain[kMaxSceneLights];
};
static_assert(sizeof(FogConstants) == 224 + 4 * kMaxSceneLights);

// volume.hlsl の cbuffer Volume (b10。M2-55)
struct VolumeConstants {
    float to_local[16];
    float to_world[16];
    float rect[4];
    float eye[3];
    float density;
    float center[3];
    float edge;
    float right[3];
    float noise;
    float down[3];
    float noise_scale;
    float half[3];
    float puff;
    float offset[3];
    float cos;
    float color[3];
    float sin;
    float ambient[3];
    float light;
    float glow[3];
    float side;
    std::uint32_t cells[3];
    float shadow;
    std::uint32_t lit_cells[3];
    std::uint32_t shape;
    std::uint32_t octaves, split, steps, shadow_steps;
    float depth_a, depth_b;
    std::uint32_t samples;
    float exposure;
};
static_assert(sizeof(VolumeConstants) == 352);

// motes.hlsl の cbuffer Motes (b10。M2-56)
struct MotesConstants {
    float view_proj[16];
    float eye[3];
    float exposure;
    float wide[2];
    float px[2];
    float lens_at[2];
    float jitter[2];
    float blur;
    float scale;
    float depth_a, depth_b;
    float area;
    float rim;
    float max_alpha;
    std::uint32_t samples;
    std::uint32_t first, count;
    std::uint32_t pad[2];
    DofEdges edges;
};
static_assert(sizeof(MotesConstants) == 160 + 4 * kDofEdges);
static_assert(sizeof(MoteDot) == 32 && sizeof(MoteLook) == 48);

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
    float shine_dir[2];
    float shine_center;
    float shine_width;
    float shine_color[3];
    float shine_softness;
    float shine_strength;
    std::uint32_t shine_mask;
    std::uint32_t item_flags;  // bit 0 = 影を受ける、bit 1 = 影だけ (S4-6)、bit 2・8〜 = 奥行きの区切り (scene.hlsl)
    std::uint32_t copy_count;  // 写しの数 (0 なら写しでなく 1 つ。M2-49)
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
    // 文字ごとの質感: [(番号 - 1) * 4 + 面] の材質、文字のグラデーションも掛けるか (ビット 番号 - 1)、
    // 位置ごとの番号 (4 ビットずつ、1 つの uint に 8 文字)
    GpuMaterial letter_mats[kMaxLetterMaterials * 4];
    std::uint32_t letter_flags[4];
    std::uint32_t letter_ids[kMaxLetterMaterialLetters / 8];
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
};
static_assert(kMeshMaterialSlots == 36, "scene.hlsl の materials[] の数と合わせる");
static_assert(kMaxSurfacePatterns == 4, "scene.hlsl の patterns[] の数と合わせる");
static_assert(kMaxGradientStops == 8, "scene.hlsl の grad_stops[] の数と合わせる");
static_assert(kMaxSceneLights == 32, "scene.hlsl の lights[] の数と合わせる");
static_assert(sizeof(SceneConstants) == 176 + 96 * kMaxSceneLights + sizeof(GpuMaterial) * kMeshMaterialSlots + 48 + 32 * kMaxSurfacePatterns + 16 * kMaxGradientStops + 48 + 32 + 32 + (16 * 3 + sizeof(GpuMaterial)) * (kEffectBorderLayers + 1) +
              16 * kMaxGradientStops * kEffectBorderLayers + 48 * kEffectBorderLayers + sizeof(GpuMaterial) * 4 * kMaxLetterMaterials + 16 +
              4 * (kMaxLetterMaterialLetters / 8) + 80 * kMaxMeshDeforms + 32 + sizeof(GpuDeformSpace) + 80 + 96);
static_assert(kEffectBorderLayers == 4, "scene.hlsl の bgrad_*・groove_range の数と合わせる");
static_assert(kMaxLetterMaterials == 3 && kMaxLetterMaterialLetters == 1024, "scene.hlsl の letter_* の数と合わせる");
static_assert(offsetof(SceneConstants, letter_ids) % 16 == 0);
static_assert(offsetof(SceneConstants, deforms) % 16 == 0);

GpuLight to_gpu(const SceneLight& l) {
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

GpuMaterial to_gpu(const PbrMaterial& m) {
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

GpuStyle to_gpu_style(const PbrMaterial& m) {
    return {{m.shader_color.x, m.shader_color.y, m.shader_color.z},
            static_cast<std::uint32_t>(m.shader),
            {m.shader_params[0], m.shader_params[1], m.shader_params[2], m.shader_params[3]}};
}
void put_styles(GpuStyle* out, const FaceMaterials& f) {  // 面の並びは face_material_slot
    out[0] = to_gpu_style(f.front);
    out[1] = to_gpu_style(f.bevel);
    out[2] = to_gpu_style(f.side);
    out[3] = to_gpu_style(f.back);
}

// 光線の先の面の質感 (raytrace.hlsl の ray_materials。M2-34)。画像は全体の平均の値で、段に分ける種類・光を使わない種類は
// 近い見え方の標準の質感で代用する (最初に見える面は psmain がそのまま描くので、変わるのは映り込みなどの中だけ)
GpuMaterial to_gpu_ray(const PbrMaterial& material, const TextureMaps* maps, const Texels* average) {
    PbrMaterial m = maps && average ? apply_texture_maps(material, *maps, *average) : material;
    switch (m.shader) {
        case ShaderType::Flat:  // 基本色のまま光る面
            m.emission = m.emission + m.base_color;
            m.emission_edge = 0.0f;
            m.base_color = {};
            m.metallic = 0.0f;
            m.transmission = 0.0f;
            m.specular = 0.0f;
            m.roughness = 1.0f;
            break;
        case ShaderType::Toon:
        case ShaderType::Halftone:
        case ShaderType::Velvet:
            m.specular = 0.0f;
            m.roughness = 1.0f;
            break;
        default: break;
    }
    GpuMaterial g = to_gpu(m);
    // 画像の不透明度: 画素ごとには切り抜けないので、見える割合だけ光線を止める
    if (m.alpha_image && m.alpha_mode != AlphaMode::Opaque) g.opacity = std::clamp(m.opacity, 0.0f, 1.0f);
    return g;
}

// 既定の環境マップの大きさ: 幅 1024 (鏡の映り込み用) から 6 段 (粗さ 0, 0.2, …, 1.0)
constexpr int kEnvLevels = 6;
constexpr int kEnvSamples = 64;

struct PostConstants {
    std::uint32_t tonemap;
    std::uint32_t encode_srgb;
    float bloom_intensity;
    float glint_intensity;
    float out_size[2];       // 内部の大きさ (出力 × ssaa)
    std::uint32_t ssaa;      // 高品質の縮小の倍率 (1 = なし)
    float pad2;
};
static_assert(sizeof(PostConstants) == 32);


void copy_matrix(float (&dst)[16], const Mat4& m) {
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) dst[i * 4 + j] = m.m[i][j];
    }
}

std::wstring hr_text(const wchar_t* what, HRESULT hr) {
    wchar_t buf[160];
    std::swprintf(buf, std::size(buf), L"%ls (hr=0x%08lX)", what, static_cast<unsigned long>(hr));
    return buf;
}

std::wstring to_wide(const char* s, size_t n) {
    std::wstring w;
    for (size_t i = 0; i < n && s[i]; ++i) w.push_back(static_cast<wchar_t>(static_cast<unsigned char>(s[i])));
    return w;
}

// 埋め込んだシェーダの #include "texture_maps.hlsl"・"deform.hlsl"・"raytrace.hlsl" など
class ShaderInclude final : public ID3DInclude {
public:
    HRESULT STDMETHODCALLTYPE Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override {
        const std::string_view file = name;
        const std::string* text = file == "texture_maps.hlsl" ? &shaders::k_texture_maps
                                  : file == "deform.hlsl"     ? &shaders::k_deform
                                  : file == "copies.hlsl"     ? &shaders::k_copies
                                  : file == "raytrace.hlsl"   ? &shaders::k_raytrace
                                  : file == "crystal.hlsl"    ? &shaders::k_crystal
                                  : file == "reflect.hlsl"    ? &shaders::k_reflect
                                  : file == "caustics.hlsl"   ? &shaders::k_caustics
                                  : file == "fog.hlsl"        ? &shaders::k_fog
                                  : file == "fog_volume.hlsl" ? &shaders::k_fog_volume
                                  : file == "volume.hlsl"     ? &shaders::k_volume
                                  : file == "motes.hlsl"      ? &shaders::k_motes
                                                              : nullptr;
        if (!text) return E_FAIL;
        *data = text->data();
        *bytes = static_cast<UINT>(text->size());
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Close(LPCVOID) override { return S_OK; }
};

bool compile(const std::string& src, const char* entry, const char* target, ComPtr<ID3DBlob>& out,
             std::wstring& error, const D3D_SHADER_MACRO* defines = nullptr) {
    ShaderInclude include;
    ComPtr<ID3DBlob> err;
    const HRESULT hr = D3DCompile(src.data(), src.size(), "text3d_bspike", defines, &include, entry, target,
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &out, &err);
    if (FAILED(hr)) {
        error = hr_text(L"シェーダのコンパイルに失敗", hr);
        if (err) error += L": " + to_wide(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize());
        return false;
    }
    return true;
}

// シェーダの中間コード (デバイスによらない)。D3DCompile は 25 回で数百 ms〜数秒かかるので、
// プロセスで 1 回だけ作り、メディアオブジェクトとエディタの両方の Renderer で使う。
// 起動時に warm_up_shaders() で裏のスレッドで作り始め、最初の描画で待つ時間を減らす
struct ShaderBlobs {
    ComPtr<ID3DBlob> vs, ps, post_vs, post_ps, bloom_vs, bloom_pre, bloom_down, bloom_up, glint_bright, glint_rowmax,
        glint_select, glint_streak, ao_ps[2], ao_blur[2], ao_apply, dof_split[2], dof_far, dof_tile,
        dof_spread, dof_near, dof_apply[2], shadow_vs, background_vs, background_ps;
    std::wstring error;
    double compile_ms = 0.0;
};

void compile_all(ShaderBlobs& b) {
    const auto t0 = std::chrono::steady_clock::now();

    const std::string& scene = shaders::k_scene;
    const std::string& ao = shaders::k_ao;
    const D3D_SHADER_MACRO ao_msaa[] = {{"AO_MSAA", "1"}, {nullptr, nullptr}};
    const std::string& dof = shaders::k_dof;
    const D3D_SHADER_MACRO dof_msaa[] = {{"DOF_MSAA", "1"}, {nullptr, nullptr}};
    const std::string& post = shaders::k_post;
    const std::string& bloom = shaders::k_bloom;
    if (!compile(scene, "vsmain", "vs_5_0", b.vs, b.error) ||
        !compile(scene, "psmain", "ps_5_0", b.ps, b.error) ||
        !compile(post, "vsmain", "vs_5_0", b.post_vs, b.error) ||
        !compile(post, "psmain", "ps_5_0", b.post_ps, b.error) ||
        !compile(bloom, "vsmain", "vs_5_0", b.bloom_vs, b.error) ||
        !compile(bloom, "psprefilter", "ps_5_0", b.bloom_pre, b.error) ||
        !compile(bloom, "psdown", "ps_5_0", b.bloom_down, b.error) ||
        !compile(bloom, "psup", "ps_5_0", b.bloom_up, b.error) ||
        !compile(bloom, "psglintbright", "ps_5_0", b.glint_bright, b.error) ||
        !compile(bloom, "psglintrowmax", "ps_5_0", b.glint_rowmax, b.error) ||
        !compile(bloom, "psglintselect", "ps_5_0", b.glint_select, b.error) ||
        !compile(bloom, "psglintstreak", "ps_5_0", b.glint_streak, b.error) ||
        !compile(ao, "psao", "ps_5_0", b.ao_ps[0], b.error) ||
        !compile(ao, "psao", "ps_5_0", b.ao_ps[1], b.error, ao_msaa) ||
        !compile(ao, "psaoblur", "ps_5_0", b.ao_blur[0], b.error) ||
        !compile(ao, "psaoblur", "ps_5_0", b.ao_blur[1], b.error, ao_msaa) ||
        !compile(ao, "psaoapply", "ps_5_0", b.ao_apply, b.error) ||
        !compile(dof, "psdofsplit", "ps_5_0", b.dof_split[0], b.error) ||
        !compile(dof, "psdofsplit", "ps_5_0", b.dof_split[1], b.error, dof_msaa) ||
        !compile(dof, "psdoffar", "ps_5_0", b.dof_far, b.error) ||
        !compile(dof, "psdoftile", "ps_5_0", b.dof_tile, b.error) ||
        !compile(dof, "psdofspread", "ps_5_0", b.dof_spread, b.error) ||
        !compile(dof, "psdofnear", "ps_5_0", b.dof_near, b.error) ||
        !compile(dof, "psdofapply", "ps_5_0", b.dof_apply[0], b.error) ||
        !compile(dof, "psdofapply", "ps_5_0", b.dof_apply[1], b.error, dof_msaa) ||
        !compile(shaders::k_background, "vsmain", "vs_5_0", b.background_vs, b.error) ||
        !compile(shaders::k_background, "psbackground", "ps_5_0", b.background_ps, b.error) ||
        !compile(shaders::k_shadow, "vsshadow", "vs_5_0", b.shadow_vs, b.error)) {
        return;
    }
    b.compile_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

// 質感の画像 (M1-5) を読むシェーダ。画像のある質感を描くときだけ待つ
struct TextureBlobs {
    ComPtr<ID3DBlob> scene_ps, shadow_vs, shadow_ps;
    std::wstring error;
};

void compile_textured(TextureBlobs& b) {
    const D3D_SHADER_MACRO defines[] = {{"TEXTURES", "1"}, {nullptr, nullptr}};
    if (compile(shaders::k_scene, "psmain", "ps_5_0", b.scene_ps, b.error, defines) &&
        compile(shaders::k_shadow, "vsshadowmask", "vs_5_0", b.shadow_vs, b.error, defines)) {
        compile(shaders::k_shadow, "psshadowmask", "ps_5_0", b.shadow_ps, b.error, defines);
    }
}

// シェーダーの種類 (M2-26。トゥーンなど) も描く版。標準でない質感を描くときと、エディタを開いたときだけ作る
struct StyleBlobs {
    ComPtr<ID3DBlob> scene_ps;
    std::wstring error;
};

void compile_styled(StyleBlobs& b) {
    const D3D_SHADER_MACRO defines[] = {{"TEXTURES", "1"}, {"STYLES", "1"}, {nullptr, nullptr}};
    compile(shaders::k_scene, "psmain", "ps_5_0", b.scene_ps, b.error, defines);
}

std::mutex g_blob_mutex;
std::shared_future<std::shared_ptr<const TextureBlobs>> g_texture_blobs;

std::shared_future<std::shared_ptr<const TextureBlobs>> texture_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_texture_blobs.valid()) {
        g_texture_blobs = std::async(std::launch::async, [] {
                              auto b = std::make_shared<TextureBlobs>();
                              compile_textured(*b);
                              return std::shared_ptr<const TextureBlobs>(std::move(b));
                          }).share();
    }
    return g_texture_blobs;
}

// 被写界深度の高品質 (M2-25d) のシェーダ。使うときに初めて作る (約 0.3 秒。起動時の時間を延ばさない)
struct LensBlobs {
    ComPtr<ID3DBlob> vs, add_ps, mean_ps;
    std::wstring error;
};
const LensBlobs& lens_blobs() {
    static const LensBlobs blobs = [] {
        LensBlobs b;
        const D3D_SHADER_MACRO defines[] = {{"LENS", "1"}, {nullptr, nullptr}};
        if (compile(shaders::k_scene, "vsmain", "vs_5_0", b.vs, b.error, defines) &&
            compile(shaders::k_dof, "psdofadd", "ps_5_0", b.add_ps, b.error)) {
            compile(shaders::k_dof, "psdofmean", "ps_5_0", b.mean_ps, b.error);
        }
        return b;
    }();
    return blobs;
}

std::shared_future<std::shared_ptr<const StyleBlobs>> g_style_blobs;

std::shared_future<std::shared_ptr<const StyleBlobs>> style_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_style_blobs.valid()) {
        g_style_blobs = std::async(std::launch::async, [] {
                            auto b = std::make_shared<StyleBlobs>();
                            compile_styled(*b);
                            return std::shared_ptr<const StyleBlobs>(std::move(b));
                        }).share();
    }
    return g_style_blobs;
}

// レイトレーシング (M2-34) のシェーダ。使うときだけ作る (10 秒前後かかるので、2 つを並べて)
struct RayBlobs {
    ComPtr<ID3DBlob> surface_ps, list_cs, trace_cs, mix_ps;
    ComPtr<ID3DBlob> noise_ps, stop_ps, hide_ps, add_ps, mean_ps;  // 粒が消えた画素を早く終える (M2-36)
    std::wstring error;
};
std::shared_future<std::shared_ptr<const RayBlobs>> g_ray_blobs;

std::shared_future<std::shared_ptr<const RayBlobs>> ray_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_ray_blobs.valid()) {
        g_ray_blobs = std::async(std::launch::async, [] {
                          static constexpr D3D_SHADER_MACRO defines[] = {{"TEXTURES", "1"}, {"STYLES", "1"}, {"RAYS", "1"}, {nullptr, nullptr}};
                          auto b = std::make_shared<RayBlobs>();
                          std::wstring trace_error;
                          std::future<bool> trace = std::async(std::launch::async, [&] {
                              return compile(shaders::k_scene, "csraytrace", "cs_5_0", b->trace_cs, trace_error, defines) &&
                                     compile(shaders::k_scene, "csraylist", "cs_5_0", b->list_cs, trace_error, defines) &&
                                     compile(shaders::k_scene, "psraymix", "ps_5_0", b->mix_ps, trace_error, defines);
                          });
                          compile(shaders::k_scene, "psrays", "ps_5_0", b->surface_ps, b->error, defines);
                          if (!trace.get() && b->error.empty()) b->error = trace_error;
                          if (b->error.empty()) {
                              for (const auto& [entry, blob] : std::initializer_list<std::pair<const char*, ComPtr<ID3DBlob>*>>{
                                       {"psraynoise", &b->noise_ps}, {"psraystop", &b->stop_ps}, {"psrayhide", &b->hide_ps},
                                       {"psrayadd", &b->add_ps}, {"psraymean", &b->mean_ps}}) {
                                  if (!compile(shaders::k_ray_stop, entry, "ps_5_0", *blob, b->error)) break;
                              }
                          }
                          return std::shared_ptr<const RayBlobs>(std::move(b));
                      }).share();
    }
    return g_ray_blobs;
}

// クリスタルの中を通る光 (M2-35) と、通ったライトの光 (M2-37) のシェーダ
struct CrystalBlobs {
    ComPtr<ID3DBlob> cs, photon_cs, splat_vs, splat_ps;
    std::wstring error, caustic_error;
};
std::shared_future<std::shared_ptr<const CrystalBlobs>> g_crystal_blobs;

std::shared_future<std::shared_ptr<const CrystalBlobs>> crystal_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_crystal_blobs.valid()) {
        g_crystal_blobs = std::async(std::launch::async, [] {
                              static constexpr D3D_SHADER_MACRO defines[] = {{"CRYSTAL", "1"}, {nullptr, nullptr}};
                              static constexpr D3D_SHADER_MACRO splat[] = {{"CAUSTICS", "1"}, {nullptr, nullptr}};
                              static constexpr D3D_SHADER_MACRO photons[] = {{"CAUSTICS", "1"}, {"PHOTONS", "1"}, {nullptr, nullptr}};
                              auto b = std::make_shared<CrystalBlobs>();
                              std::future<void> caustics = std::async(std::launch::async, [&] {
                                  if (compile(shaders::k_scene, "csphotons", "cs_5_0", b->photon_cs, b->caustic_error, photons) &&
                                      compile(shaders::k_scene, "vssplat", "vs_5_0", b->splat_vs, b->caustic_error, splat)) {
                                      compile(shaders::k_scene, "pssplat", "ps_5_0", b->splat_ps, b->caustic_error, splat);
                                  }
                              });
                              compile(shaders::k_scene, "cscrystal", "cs_5_0", b->cs, b->error, defines);
                              caustics.get();
                              return std::shared_ptr<const CrystalBlobs>(std::move(b));
                          }).share();
    }
    return g_crystal_blobs;
}

// 映り込み (M2-39) のシェーダ。数秒かかるので 3 つを並べて作る
struct ReflectBlobs {
    ComPtr<ID3DBlob> surface_ps, draw_ps, trace_cs, blur_cs;
    std::wstring error;
};
std::shared_future<std::shared_ptr<const ReflectBlobs>> g_reflect_blobs;

std::shared_future<std::shared_ptr<const ReflectBlobs>> reflect_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_reflect_blobs.valid()) {
        g_reflect_blobs = std::async(std::launch::async, [] {
                              static constexpr D3D_SHADER_MACRO surface[] = {{"TEXTURES", "1"}, {"STYLES", "1"}, {"REFLECT_SURFACE", "1"}, {nullptr, nullptr}};
                              static constexpr D3D_SHADER_MACRO draw[] = {{"TEXTURES", "1"}, {"STYLES", "1"}, {"REFLECT_DRAW", "1"}, {nullptr, nullptr}};
                              static constexpr D3D_SHADER_MACRO trace[] = {{"REFLECT", "1"}, {nullptr, nullptr}};
                              auto b = std::make_shared<ReflectBlobs>();
                              std::wstring draw_error, trace_error;
                              std::future<bool> drawn = std::async(std::launch::async, [&] {
                                  return compile(shaders::k_scene, "psmain", "ps_5_0", b->draw_ps, draw_error, draw);
                              });
                              std::future<bool> traced = std::async(std::launch::async, [&] {
                                  return compile(shaders::k_scene, "csreflect", "cs_5_0", b->trace_cs, trace_error, trace) &&
                                         compile(shaders::k_scene, "csreflectblur", "cs_5_0", b->blur_cs, trace_error, trace);
                              });
                              compile(shaders::k_scene, "psreflect", "ps_5_0", b->surface_ps, b->error, surface);
                              if (!drawn.get() && b->error.empty()) b->error = draw_error;
                              if (!traced.get() && b->error.empty()) b->error = trace_error;
                              return std::shared_ptr<const ReflectBlobs>(std::move(b));
                          }).share();
    }
    return g_reflect_blobs;
}

// 霧 (M2-54) のシェーダ
struct FogBlobs {
    ComPtr<ID3DBlob> cs, sum_cs, back_ps, ray_ps, ao_ps[2];
    std::wstring error;
};
std::shared_future<std::shared_ptr<const FogBlobs>> g_fog_blobs;

std::shared_future<std::shared_ptr<const FogBlobs>> fog_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_fog_blobs.valid()) {
        g_fog_blobs = std::async(std::launch::async, [] {
                          static constexpr D3D_SHADER_MACRO volume[] = {{"FOG_VOLUME", "1"}, {nullptr, nullptr}};
                          static constexpr D3D_SHADER_MACRO ao[] = {{"AO_FOG", "1"}, {nullptr, nullptr}};
                          static constexpr D3D_SHADER_MACRO ao_msaa[] = {{"AO_FOG", "1"}, {"AO_MSAA", "1"}, {nullptr, nullptr}};
                          auto b = std::make_shared<FogBlobs>();
                          if (compile(shaders::k_scene, "csfog", "cs_5_0", b->cs, b->error, volume) &&
                              compile(shaders::k_scene, "csfogsum", "cs_5_0", b->sum_cs, b->error, volume) &&
                              compile(shaders::k_fog_screen, "psfogback", "ps_5_0", b->back_ps, b->error) &&
                              compile(shaders::k_fog_screen, "psfogray", "ps_5_0", b->ray_ps, b->error) &&
                              compile(shaders::k_ao, "psaofog", "ps_5_0", b->ao_ps[0], b->error, ao)) {
                              compile(shaders::k_ao, "psaofog", "ps_5_0", b->ao_ps[1], b->error, ao_msaa);
                          }
                          return std::shared_ptr<const FogBlobs>(std::move(b));
                      }).share();
    }
    return g_fog_blobs;
}

// 煙・雲 (M2-55) のシェーダと、ムラの模様 (作るのに数十 ms かかるので一緒に裏で作る)
struct VolumeBlobs {
    ComPtr<ID3DBlob> cs, light_cs, vs, ps, depth_ps;
    std::vector<std::int16_t> pattern;
    std::wstring error;
};
std::shared_future<std::shared_ptr<const VolumeBlobs>> g_volume_blobs;

std::shared_future<std::shared_ptr<const VolumeBlobs>> volume_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_volume_blobs.valid()) {
        g_volume_blobs = std::async(std::launch::async, [] {
                             static constexpr D3D_SHADER_MACRO defines[] = {{"VOLUME", "1"}, {nullptr, nullptr}};
                             auto b = std::make_shared<VolumeBlobs>();
                             const auto build = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& out) {
                                 return compile(shaders::k_scene, entry, target, out, b->error, defines);
                             };
                             if (build("csvolume", "cs_5_0", b->cs) && build("csvolumelight", "cs_5_0", b->light_cs) &&
                                 build("vsvolume", "vs_5_0", b->vs) && build("psvolume", "ps_5_0", b->ps) && build("psvolumedepth", "ps_5_0", b->depth_ps)) {
                                 b->pattern = volume_noise_image();
                             }
                             return std::shared_ptr<const VolumeBlobs>(std::move(b));
                         }).share();
    }
    return g_volume_blobs;
}

struct MotesBlobs {
    ComPtr<ID3DBlob> cs, vs, ps, alpha_ps;
    std::wstring error;
};
std::shared_future<std::shared_ptr<const MotesBlobs>> g_motes_blobs;

std::shared_future<std::shared_ptr<const MotesBlobs>> motes_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_motes_blobs.valid()) {
        g_motes_blobs = std::async(std::launch::async, [] {
                            static constexpr D3D_SHADER_MACRO defines[] = {{"MOTES", "1"}, {nullptr, nullptr}};
                            auto b = std::make_shared<MotesBlobs>();
                            const auto build = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& out) {
                                return compile(shaders::k_scene, entry, target, out, b->error, defines);
                            };
                            build("csmotes", "cs_5_0", b->cs) && build("vsmotes", "vs_5_0", b->vs) && build("psmotes", "ps_5_0", b->ps) &&
                                build("psmotesalpha", "ps_5_0", b->alpha_ps);
                            return std::shared_ptr<const MotesBlobs>(std::move(b));
                        }).share();
    }
    return g_motes_blobs;
}

std::shared_future<std::shared_ptr<const ShaderBlobs>> g_blobs;

std::shared_future<std::shared_ptr<const ShaderBlobs>> shader_blobs_future() {
    const std::lock_guard lock(g_blob_mutex);
    if (!g_blobs.valid()) {
        g_blobs = std::async(std::launch::async, [] {
                      auto b = std::make_shared<ShaderBlobs>();
                      compile_all(*b);
                      return std::shared_ptr<const ShaderBlobs>(std::move(b));
                  }).share();
    }
    return g_blobs;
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

// 描画の前後で比べる、本体側の主要な状態 (検証 #9)。ポインタの一致だけを見る
struct StateSnapshot {
    ComPtr<ID3D11RenderTargetView> rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
    ComPtr<ID3D11DepthStencilView> dsv;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11GeometryShader> gs;
    ComPtr<ID3D11InputLayout> layout;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ComPtr<ID3D11Buffer> vb0;
    UINT vb0_stride = 0, vb0_offset = 0;
    ComPtr<ID3D11Buffer> vs_cb0, vs_lens_cb, ps_cb0, ps_cb1, ps_cb2;
    ComPtr<ID3D11ShaderResourceView> ps_srv0, ps_srv1, ps_srv2, ps_srv3;  // t0 = 環境マップ・HDR、t1 = ブルーム、t2 = グリント、t3 = 本体が使っていれば戻す
    ComPtr<ID3D11SamplerState> ps_sampler0, ps_sampler1, ps_sampler2;
    // 質感の画像 (M1-5): b3・t4〜t12・s3〜s11
    ComPtr<ID3D11Buffer> ps_cb3, ps_cb4;  // b4 = シェーダーの種類 (M2-26)
    ComPtr<ID3D11ShaderResourceView> tex_srvs[kTexSlots];
    ComPtr<ID3D11SamplerState> tex_samplers[kTexSlots];
    ComPtr<ID3D11SamplerState> mirror_sampler;  // s12
    ComPtr<ID3D11ShaderResourceView> profile_srv;  // t13
    ComPtr<ID3D11Buffer> rays_cb;                  // b6・t14〜t18 (レイトレーシング。M2-34)
    ComPtr<ID3D11ShaderResourceView> ray_srvs[kRaySrvs];
    // 計算シェーダ (M2-36・M2-37・M2-39・M2-54・M2-55): b0・b1・b5〜b10、t0〜t27・t29〜t32、s0〜s2・s13・s14、u0〜u4
    static constexpr UINT kComputeCbs[] = {0, 1, kLensCb, kRaysCb, kRayRoundCb, kCausticsCb, kFogCb, kVolumeCb};
    ComPtr<ID3D11ComputeShader> cs;
    ComPtr<ID3D11Buffer> cs_cbs[std::size(kComputeCbs)];
    ComPtr<ID3D11ShaderResourceView> cs_srvs[kComputeSrvs];
    ComPtr<ID3D11SamplerState> cs_samplers[3];
    ComPtr<ID3D11UnorderedAccessView> cs_uavs[kRayUavs];
    ComPtr<ID3D11Buffer> crystal_cb;               // b7・t19〜t27 (クリスタルの中を通る光・映り込み・集光模様。M2-35・M2-39・M2-37)
    ComPtr<ID3D11ShaderResourceView> late_srvs[kLateSrvs];
    ComPtr<ID3D11Buffer> caustics_cb, splat_cb;    // b8、頂点シェーダの b7・t24 (クリスタルを通ったライトの光。M2-37)
    ComPtr<ID3D11ShaderResourceView> splat_srv;
    ComPtr<ID3D11ShaderResourceView> vs_copies, ps_copies;  // 頂点・ピクセルシェーダの t28 (写しの行列。M2-49)
    ComPtr<ID3D11Buffer> fog_cb;                            // b9・t29 (霧。M2-54)
    ComPtr<ID3D11ShaderResourceView> ps_fog, cs_fog;
    ComPtr<ID3D11Buffer> vs_volume_cb, ps_volume_cb;        // b10・t30〜t36・s13・s14 (煙・雲。M2-55)
    ComPtr<ID3D11ShaderResourceView> ps_volume[kVolumeSrvs], cs_volume[kVolumeSrvs];
    ComPtr<ID3D11SamplerState> ps_volume_samplers[2], cs_volume_samplers[2];
    ComPtr<ID3D11ShaderResourceView> vs_motes[kMotesVsSrvs];  // 頂点シェーダの t30・t31 (空気中の浮遊物。M2-56)
    ComPtr<ID3D11RasterizerState> rs;
    UINT viewport_count = 0;
    D3D11_VIEWPORT viewport0{};
    ComPtr<ID3D11BlendState> blend;
    float blend_factor[4] = {};
    UINT sample_mask = 0;
    ComPtr<ID3D11DepthStencilState> dss;
    UINT stencil_ref = 0;

    void capture(ID3D11DeviceContext* ctx) {
        ID3D11RenderTargetView* r[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
        ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, r, &dsv);
        for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) rtv[i].Attach(r[i]);
        ctx->VSGetShader(&vs, nullptr, nullptr);
        ctx->PSGetShader(&ps, nullptr, nullptr);
        ctx->GSGetShader(&gs, nullptr, nullptr);
        ctx->IAGetInputLayout(&layout);
        ctx->IAGetPrimitiveTopology(&topology);
        ctx->IAGetVertexBuffers(0, 1, &vb0, &vb0_stride, &vb0_offset);
        ctx->VSGetConstantBuffers(0, 1, &vs_cb0);
        ctx->VSGetConstantBuffers(kLensCb, 1, &vs_lens_cb);
        ctx->PSGetConstantBuffers(0, 1, &ps_cb0);
        ctx->PSGetConstantBuffers(1, 1, &ps_cb1);
        ctx->PSGetConstantBuffers(2, 1, &ps_cb2);
        ctx->PSGetShaderResources(0, 1, &ps_srv0);
        ctx->PSGetShaderResources(1, 1, &ps_srv1);
        ctx->PSGetShaderResources(2, 1, &ps_srv2);
        ctx->PSGetShaderResources(3, 1, &ps_srv3);
        ctx->PSGetSamplers(0, 1, &ps_sampler0);
        ctx->PSGetSamplers(1, 1, &ps_sampler1);
        ctx->PSGetSamplers(2, 1, &ps_sampler2);
        ctx->PSGetConstantBuffers(3, 1, &ps_cb3);
        ctx->PSGetConstantBuffers(4, 1, &ps_cb4);
        for (UINT i = 0; i < kTexSlots; ++i) {
            ctx->PSGetShaderResources(kTexSrvFirst + i, 1, &tex_srvs[i]);
            ctx->PSGetSamplers(kTexSamplerFirst + i, 1, &tex_samplers[i]);
        }
        ctx->PSGetSamplers(kMirrorSampler, 1, &mirror_sampler);
        ctx->PSGetShaderResources(kProfileSrv, 1, &profile_srv);
        ctx->PSGetConstantBuffers(kRaysCb, 1, &rays_cb);
        for (UINT i = 0; i < kRaySrvs; ++i) ctx->PSGetShaderResources(kRaySrvFirst + i, 1, &ray_srvs[i]);
        ctx->CSGetShader(&cs, nullptr, nullptr);
        for (UINT i = 0; i < std::size(kComputeCbs); ++i) ctx->CSGetConstantBuffers(kComputeCbs[i], 1, &cs_cbs[i]);
        for (UINT i = 0; i < std::size(cs_srvs); ++i) ctx->CSGetShaderResources(i, 1, &cs_srvs[i]);
        for (UINT i = 0; i < std::size(cs_samplers); ++i) ctx->CSGetSamplers(i, 1, &cs_samplers[i]);
        for (UINT i = 0; i < kRayUavs; ++i) ctx->CSGetUnorderedAccessViews(i, 1, &cs_uavs[i]);
        ctx->PSGetConstantBuffers(kCrystalCb, 1, &crystal_cb);
        for (UINT i = 0; i < kLateSrvs; ++i) ctx->PSGetShaderResources(kCrystalSrvFirst + i, 1, &late_srvs[i]);
        ctx->PSGetConstantBuffers(kCausticsCb, 1, &caustics_cb);
        ctx->VSGetConstantBuffers(kPhotonsCb, 1, &splat_cb);
        ctx->VSGetShaderResources(kSplatSrv, 1, &splat_srv);
        ctx->VSGetShaderResources(kCopiesSrv, 1, &vs_copies);
        ctx->PSGetShaderResources(kCopiesSrv, 1, &ps_copies);
        ctx->PSGetConstantBuffers(kFogCb, 1, &fog_cb);
        ctx->PSGetShaderResources(kFogSrv, 1, &ps_fog);
        ctx->CSGetShaderResources(kFogSrv, 1, &cs_fog);
        ctx->VSGetConstantBuffers(kVolumeCb, 1, &vs_volume_cb);
        ctx->PSGetConstantBuffers(kVolumeCb, 1, &ps_volume_cb);
        for (UINT i = 0; i < kVolumeSrvs; ++i) {
            ctx->PSGetShaderResources(kVolumeSrvFirst + i, 1, &ps_volume[i]);
            ctx->CSGetShaderResources(kVolumeSrvFirst + i, 1, &cs_volume[i]);
        }
        for (UINT i = 0; i < 2; ++i) {
            ctx->PSGetSamplers(kVolumeSampler + i, 1, &ps_volume_samplers[i]);
            ctx->CSGetSamplers(kVolumeSampler + i, 1, &cs_volume_samplers[i]);
        }
        for (UINT i = 0; i < kMotesVsSrvs; ++i) ctx->VSGetShaderResources(kMotesSrvFirst + i, 1, &vs_motes[i]);
        ctx->RSGetState(&rs);
        viewport_count = 1;
        ctx->RSGetViewports(&viewport_count, &viewport0);
        ctx->OMGetBlendState(&blend, blend_factor, &sample_mask);
        ctx->OMGetDepthStencilState(&dss, &stencil_ref);
    }

    // 違っていた項目の名前を並べる (空なら一致)
    std::wstring diff(const StateSnapshot& o) const {
        std::wstring d;
        auto add = [&d](bool same, const wchar_t* name) {
            if (same) return;
            if (!d.empty()) d += L",";
            d += name;
        };
        for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) add(rtv[i] == o.rtv[i], L"RTV");
        add(dsv == o.dsv, L"DSV");
        add(vs == o.vs, L"VS");
        add(ps == o.ps, L"PS");
        add(gs == o.gs, L"GS");
        add(layout == o.layout, L"InputLayout");
        add(topology == o.topology, L"Topology");
        add(vb0 == o.vb0 && vb0_stride == o.vb0_stride && vb0_offset == o.vb0_offset, L"VB0");
        add(vs_cb0 == o.vs_cb0, L"VS_CB0");
        add(vs_lens_cb == o.vs_lens_cb, L"VS_CB5");
        add(ps_cb0 == o.ps_cb0, L"PS_CB0");
        add(ps_cb1 == o.ps_cb1, L"PS_CB1");
        add(ps_cb2 == o.ps_cb2, L"PS_CB2");
        add(ps_srv0 == o.ps_srv0, L"PS_SRV0");
        add(ps_srv1 == o.ps_srv1, L"PS_SRV1");
        add(ps_srv2 == o.ps_srv2, L"PS_SRV2");
        add(ps_srv3 == o.ps_srv3, L"PS_SRV3");
        add(ps_sampler0 == o.ps_sampler0, L"PS_Sampler0");
        add(ps_sampler1 == o.ps_sampler1, L"PS_Sampler1");
        add(ps_sampler2 == o.ps_sampler2, L"PS_Sampler2");
        add(ps_cb3 == o.ps_cb3, L"PS_CB3");
        add(ps_cb4 == o.ps_cb4, L"PS_CB4");
        add(std::equal(std::begin(tex_srvs), std::end(tex_srvs), std::begin(o.tex_srvs)), L"PS_SRV4-12");
        add(std::equal(std::begin(tex_samplers), std::end(tex_samplers), std::begin(o.tex_samplers)), L"PS_Sampler3-11");
        add(mirror_sampler == o.mirror_sampler, L"PS_Sampler12");
        add(profile_srv == o.profile_srv, L"PS_SRV13");
        add(rays_cb == o.rays_cb, L"PS_CB6");
        add(std::equal(std::begin(ray_srvs), std::end(ray_srvs), std::begin(o.ray_srvs)), L"PS_SRV14-18");
        add(cs == o.cs, L"CS");
        add(std::equal(std::begin(cs_cbs), std::end(cs_cbs), std::begin(o.cs_cbs)), L"CS_CB");
        add(std::equal(std::begin(cs_srvs), std::end(cs_srvs), std::begin(o.cs_srvs)), L"CS_SRV");
        add(std::equal(std::begin(cs_samplers), std::end(cs_samplers), std::begin(o.cs_samplers)), L"CS_Sampler");
        add(std::equal(std::begin(cs_uavs), std::end(cs_uavs), std::begin(o.cs_uavs)), L"CS_UAV");
        add(crystal_cb == o.crystal_cb, L"PS_CB7");
        add(std::equal(std::begin(late_srvs), std::end(late_srvs), std::begin(o.late_srvs)), L"PS_SRV19-27");
        add(caustics_cb == o.caustics_cb, L"PS_CB8");
        add(splat_cb == o.splat_cb && splat_srv == o.splat_srv, L"VS_CB7/SRV24");
        add(vs_copies == o.vs_copies && ps_copies == o.ps_copies, L"SRV28");
        add(fog_cb == o.fog_cb && ps_fog == o.ps_fog && cs_fog == o.cs_fog, L"PS_CB9/SRV29");
        add(vs_volume_cb == o.vs_volume_cb && ps_volume_cb == o.ps_volume_cb, L"CB10");
        add(std::equal(std::begin(ps_volume), std::end(ps_volume), std::begin(o.ps_volume)) &&
                std::equal(std::begin(cs_volume), std::end(cs_volume), std::begin(o.cs_volume)),
            L"SRV30-36");
        add(std::equal(std::begin(ps_volume_samplers), std::end(ps_volume_samplers), std::begin(o.ps_volume_samplers)) &&
                std::equal(std::begin(cs_volume_samplers), std::end(cs_volume_samplers), std::begin(o.cs_volume_samplers)),
            L"Sampler13-14");
        add(std::equal(std::begin(vs_motes), std::end(vs_motes), std::begin(o.vs_motes)), L"VS_SRV30-31");
        add(rs == o.rs, L"Rasterizer");
        add(viewport_count == o.viewport_count && viewport0.TopLeftX == o.viewport0.TopLeftX &&
                viewport0.TopLeftY == o.viewport0.TopLeftY && viewport0.Width == o.viewport0.Width &&
                viewport0.Height == o.viewport0.Height && viewport0.MinDepth == o.viewport0.MinDepth &&
                viewport0.MaxDepth == o.viewport0.MaxDepth,
            L"Viewport");
        add(blend == o.blend && std::equal(std::begin(blend_factor), std::end(blend_factor), std::begin(o.blend_factor)) &&
                sample_mask == o.sample_mask,
            L"Blend");
        add(dss == o.dss && stencil_ref == o.stencil_ref, L"DepthStencil");
        // 同じ名前が複数回入らないよう RTV はまとめる
        const std::wstring rtv_twice = L"RTV,RTV";
        for (size_t p; (p = d.find(rtv_twice)) != std::wstring::npos;) d.erase(p, 4);
        return d;
    }
};

// Manual 方式: このレンダラが触るスロットをすべて退避し、デストラクタで戻す
class ManualStateBackup {
public:
    explicit ManualStateBackup(ID3D11DeviceContext* ctx) : ctx_(ctx) {
        snap_.capture(ctx);
        ctx->HSGetShader(&hs_, nullptr, nullptr);
        ctx->DSGetShader(&ds_, nullptr, nullptr);
        ctx->IAGetIndexBuffer(&ib_, &ib_format_, &ib_offset_);
        scissor_count_ = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        ctx->RSGetScissorRects(&scissor_count_, scissors_);
        viewport_count_ = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        ctx->RSGetViewports(&viewport_count_, viewports_);
    }
    ~ManualStateBackup() {
        ID3D11RenderTargetView* r[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
        for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) r[i] = snap_.rtv[i].Get();
        ctx_->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, r, snap_.dsv.Get());
        ctx_->VSSetShader(snap_.vs.Get(), nullptr, 0);
        ctx_->PSSetShader(snap_.ps.Get(), nullptr, 0);
        ctx_->GSSetShader(snap_.gs.Get(), nullptr, 0);
        ctx_->HSSetShader(hs_.Get(), nullptr, 0);
        ctx_->DSSetShader(ds_.Get(), nullptr, 0);
        ctx_->IASetInputLayout(snap_.layout.Get());
        ctx_->IASetPrimitiveTopology(snap_.topology);
        ID3D11Buffer* vb = snap_.vb0.Get();
        ctx_->IASetVertexBuffers(0, 1, &vb, &snap_.vb0_stride, &snap_.vb0_offset);
        ctx_->IASetIndexBuffer(ib_.Get(), ib_format_, ib_offset_);
        ID3D11Buffer* cb = snap_.vs_cb0.Get();
        ctx_->VSSetConstantBuffers(0, 1, &cb);
        ID3D11Buffer* lens_cb = snap_.vs_lens_cb.Get();
        ctx_->VSSetConstantBuffers(kLensCb, 1, &lens_cb);
        ID3D11Buffer* ps_cbs[5] = {snap_.ps_cb0.Get(), snap_.ps_cb1.Get(), snap_.ps_cb2.Get(), snap_.ps_cb3.Get(), snap_.ps_cb4.Get()};
        ctx_->PSSetConstantBuffers(0, 5, ps_cbs);
        ID3D11ShaderResourceView* srvs[4] = {snap_.ps_srv0.Get(), snap_.ps_srv1.Get(), snap_.ps_srv2.Get(), snap_.ps_srv3.Get()};
        ctx_->PSSetShaderResources(0, 4, srvs);
        ID3D11SamplerState* smp[3] = {snap_.ps_sampler0.Get(), snap_.ps_sampler1.Get(), snap_.ps_sampler2.Get()};
        ctx_->PSSetSamplers(0, 3, smp);
        for (UINT i = 0; i < kTexSlots; ++i) {
            ID3D11ShaderResourceView* srv = snap_.tex_srvs[i].Get();
            ID3D11SamplerState* sampler = snap_.tex_samplers[i].Get();
            ctx_->PSSetShaderResources(kTexSrvFirst + i, 1, &srv);
            ctx_->PSSetSamplers(kTexSamplerFirst + i, 1, &sampler);
        }
        ID3D11SamplerState* mirror_sampler = snap_.mirror_sampler.Get();
        ctx_->PSSetSamplers(kMirrorSampler, 1, &mirror_sampler);
        ID3D11ShaderResourceView* profile_srv = snap_.profile_srv.Get();
        ctx_->PSSetShaderResources(kProfileSrv, 1, &profile_srv);
        ID3D11Buffer* rays_cb = snap_.rays_cb.Get();
        ctx_->PSSetConstantBuffers(kRaysCb, 1, &rays_cb);
        for (UINT i = 0; i < kRaySrvs; ++i) {
            ID3D11ShaderResourceView* srv = snap_.ray_srvs[i].Get();
            ctx_->PSSetShaderResources(kRaySrvFirst + i, 1, &srv);
        }
        ctx_->CSSetShader(snap_.cs.Get(), nullptr, 0);
        for (UINT i = 0; i < std::size(StateSnapshot::kComputeCbs); ++i) {
            ID3D11Buffer* compute_cb = snap_.cs_cbs[i].Get();
            ctx_->CSSetConstantBuffers(StateSnapshot::kComputeCbs[i], 1, &compute_cb);
        }
        for (UINT i = 0; i < kRayUavs; ++i) {
            ID3D11UnorderedAccessView* uav = snap_.cs_uavs[i].Get();
            ctx_->CSSetUnorderedAccessViews(i, 1, &uav, nullptr);
        }
        for (UINT i = 0; i < std::size(snap_.cs_srvs); ++i) {
            ID3D11ShaderResourceView* srv = snap_.cs_srvs[i].Get();
            ctx_->CSSetShaderResources(i, 1, &srv);
        }
        for (UINT i = 0; i < std::size(snap_.cs_samplers); ++i) {
            ID3D11SamplerState* compute_sampler = snap_.cs_samplers[i].Get();
            ctx_->CSSetSamplers(i, 1, &compute_sampler);
        }
        ID3D11Buffer* crystal_cb = snap_.crystal_cb.Get();
        ctx_->PSSetConstantBuffers(kCrystalCb, 1, &crystal_cb);
        for (UINT i = 0; i < kLateSrvs; ++i) {
            ID3D11ShaderResourceView* srv = snap_.late_srvs[i].Get();
            ctx_->PSSetShaderResources(kCrystalSrvFirst + i, 1, &srv);
        }
        ID3D11Buffer* caustics_cb = snap_.caustics_cb.Get();
        ctx_->PSSetConstantBuffers(kCausticsCb, 1, &caustics_cb);
        ID3D11Buffer* splat_cb = snap_.splat_cb.Get();
        ctx_->VSSetConstantBuffers(kPhotonsCb, 1, &splat_cb);
        ID3D11ShaderResourceView* splat_srv = snap_.splat_srv.Get();
        ctx_->VSSetShaderResources(kSplatSrv, 1, &splat_srv);
        ID3D11ShaderResourceView* copy_srvs[2] = {snap_.vs_copies.Get(), snap_.ps_copies.Get()};
        ctx_->VSSetShaderResources(kCopiesSrv, 1, &copy_srvs[0]);
        ctx_->PSSetShaderResources(kCopiesSrv, 1, &copy_srvs[1]);
        ID3D11Buffer* fog_cb = snap_.fog_cb.Get();
        ctx_->PSSetConstantBuffers(kFogCb, 1, &fog_cb);
        ID3D11ShaderResourceView* fog_srvs[2] = {snap_.ps_fog.Get(), snap_.cs_fog.Get()};
        ctx_->PSSetShaderResources(kFogSrv, 1, &fog_srvs[0]);
        ctx_->CSSetShaderResources(kFogSrv, 1, &fog_srvs[1]);
        ID3D11Buffer* volume_cbs[2] = {snap_.vs_volume_cb.Get(), snap_.ps_volume_cb.Get()};
        ctx_->VSSetConstantBuffers(kVolumeCb, 1, &volume_cbs[0]);
        ctx_->PSSetConstantBuffers(kVolumeCb, 1, &volume_cbs[1]);
        for (UINT i = 0; i < kVolumeSrvs; ++i) {
            ID3D11ShaderResourceView* volume_srvs[2] = {snap_.ps_volume[i].Get(), snap_.cs_volume[i].Get()};
            ctx_->PSSetShaderResources(kVolumeSrvFirst + i, 1, &volume_srvs[0]);
            ctx_->CSSetShaderResources(kVolumeSrvFirst + i, 1, &volume_srvs[1]);
        }
        for (UINT i = 0; i < 2; ++i) {
            ID3D11SamplerState* volume_samplers[2] = {snap_.ps_volume_samplers[i].Get(), snap_.cs_volume_samplers[i].Get()};
            ctx_->PSSetSamplers(kVolumeSampler + i, 1, &volume_samplers[0]);
            ctx_->CSSetSamplers(kVolumeSampler + i, 1, &volume_samplers[1]);
        }
        for (UINT i = 0; i < kMotesVsSrvs; ++i) {
            ID3D11ShaderResourceView* motes_srv = snap_.vs_motes[i].Get();
            ctx_->VSSetShaderResources(kMotesSrvFirst + i, 1, &motes_srv);
        }
        ctx_->RSSetState(snap_.rs.Get());
        ctx_->RSSetViewports(viewport_count_, viewports_);
        ctx_->RSSetScissorRects(scissor_count_, scissors_);
        ctx_->OMSetBlendState(snap_.blend.Get(), snap_.blend_factor, snap_.sample_mask);
        ctx_->OMSetDepthStencilState(snap_.dss.Get(), snap_.stencil_ref);
    }
    ManualStateBackup(const ManualStateBackup&) = delete;
    ManualStateBackup& operator=(const ManualStateBackup&) = delete;

private:
    ID3D11DeviceContext* ctx_;
    StateSnapshot snap_;
    ComPtr<ID3D11HullShader> hs_;
    ComPtr<ID3D11DomainShader> ds_;
    ComPtr<ID3D11Buffer> ib_;
    DXGI_FORMAT ib_format_ = DXGI_FORMAT_UNKNOWN;
    UINT ib_offset_ = 0;
    UINT scissor_count_ = 0;
    D3D11_RECT scissors_[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    UINT viewport_count_ = 0;
    D3D11_VIEWPORT viewports_[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
};

std::uint32_t pack_face(FaceId f) {
    return static_cast<std::uint32_t>(f.group) | (static_cast<std::uint32_t>(f.segment) << 8) |
           (static_cast<std::uint32_t>(f.layer) << 16);
}

GpuVertex to_gpu(const MeshVertex& v) {
    return {v.pos.x,     v.pos.y,     v.pos.z,      v.normal.x,   v.normal.y,   v.normal.z,
            pack_face(v.face), v.rest.x, v.rest.y, v.rest.z,
            {v.glyph_lo_x, v.glyph_lo_y, v.glyph_hi_x, v.glyph_hi_y}, v.letter, v.uv.x, v.uv.y};
}

}  // namespace

GpuVertices to_gpu_vertices(const TriangleList& tris) {
    GpuVertices out;
    out.reserve(tris.size());
    for (const MeshVertex& v : tris) out.push_back(to_gpu(v));
    return out;
}

GpuVertices to_gpu_vertices(const TextMesh& mesh) {
    // 頂点を共有する形 (読み込んだモデル) は、3 頂点ずつに広げてから直す (番号で描かないとき用)
    const auto indexed = [](const ExtrudedGlyph& g) { return !g.indices.empty(); };
    if (std::any_of(mesh.glyphs.begin(), mesh.glyphs.end(), indexed) ||
        std::any_of(mesh.borders.begin(), mesh.borders.end(), indexed)) {
        return to_gpu_vertices(concat_triangles(mesh));
    }
    // 仕事 = 三角形の並びの一部 (src から count 個を out[dst] へ)。並びは concat_triangles と同じ
    struct Piece {
        const MeshVertex* src;
        std::size_t count;
        std::size_t dst;
    };
    constexpr std::size_t kPiece = std::size_t{1} << 16;
    std::vector<Piece> pieces;
    std::size_t total = 0;
    const auto add = [&](const TriangleList& list) {
        for (std::size_t i = 0; i < list.size(); i += kPiece) {
            const std::size_t n = std::min(kPiece, list.size() - i);
            pieces.push_back({list.data() + i, n, total});
            total += n;
        }
    };
    for (const auto& g : mesh.glyphs) {
        add(g.walls);
        add(g.caps);
    }
    for (const auto& g : mesh.borders) {
        add(g.walls);
        add(g.caps);
    }
    GpuVertices out(total);
    const auto fill = [&](std::size_t i) {
        const Piece& p = pieces[i];
        for (std::size_t k = 0; k < p.count; ++k) out[p.dst + k] = to_gpu(p.src[k]);
    };
    if (pieces.size() > 1) {
        text3d::parallel_for(pieces.size(), fill);
    } else if (!pieces.empty()) {
        fill(0);
    }
    return out;
}

GpuVertices to_gpu_vertices(const TextMesh& mesh, std::vector<std::uint32_t>& indices) {
    indices.clear();
    const auto indexed = [](const ExtrudedGlyph& g) { return !g.indices.empty(); };
    if (std::none_of(mesh.glyphs.begin(), mesh.glyphs.end(), indexed) &&
        std::none_of(mesh.borders.begin(), mesh.borders.end(), indexed)) {
        return to_gpu_vertices(mesh);  // 頂点を共有する形が無い: 今まで通り 3 頂点ずつ
    }
    // 形ごと (文字 → 縁取り) に、頂点 (walls → caps) の置き場所と番号の置き場所を決める
    struct Part {
        const ExtrudedGlyph* g;
        std::size_t vertex_at;  // walls の先頭の頂点の番号 (caps はその後ろ)
        std::size_t index_at;
    };
    std::vector<Part> parts;
    std::size_t vertices = 0, index_total = 0;
    const auto add = [&](const ExtrudedGlyph& g) {
        parts.push_back({&g, vertices, index_total});
        vertices += g.walls.size() + g.caps.size();
        index_total += (g.indices.empty() ? g.walls.size() : g.indices.size() / 3 * 3) + g.caps.size();
    };
    for (const auto& g : mesh.glyphs) add(g);
    for (const auto& g : mesh.borders) add(g);
    if (vertices > std::numeric_limits<std::uint32_t>::max()) {
        return to_gpu_vertices(mesh);  // 32 ビットの番号に収まらない (実際には無い)
    }
    GpuVertices out(vertices);
    indices.resize(index_total);
    const auto fill = [&](std::size_t i) {
        const Part& p = parts[i];
        const ExtrudedGlyph& g = *p.g;
        GpuVertex* dst = out.data() + p.vertex_at;
        for (const MeshVertex& v : g.walls) *dst++ = to_gpu(v);
        for (const MeshVertex& v : g.caps) *dst++ = to_gpu(v);
        std::uint32_t* ind = indices.data() + p.index_at;
        const auto base = static_cast<std::uint32_t>(p.vertex_at);
        if (g.indices.empty()) {
            for (std::size_t k = 0; k < g.walls.size(); ++k) *ind++ = base + static_cast<std::uint32_t>(k);
        } else {
            const std::size_t n = g.indices.size() / 3 * 3;
            const auto walls = static_cast<std::uint32_t>(g.walls.size());
            for (std::size_t k = 0; k < n; ++k) *ind++ = base + std::min(g.indices[k], walls == 0 ? 0u : walls - 1u);
        }
        const auto caps_base = base + static_cast<std::uint32_t>(g.walls.size());
        for (std::size_t k = 0; k < g.caps.size(); ++k) *ind++ = caps_base + static_cast<std::uint32_t>(k);
    };
    if (parts.size() > 1) {
        text3d::parallel_for(parts.size(), fill);
    } else if (!parts.empty()) {
        fill(0);
    }
    return out;
}

GpuVertices to_gpu_vertices(const TextMesh& mesh, std::vector<std::uint32_t>& indices, std::vector<MaterialRange>& ranges) {
    GpuVertices out = to_gpu_vertices(mesh, indices);
    ranges = material_ranges(mesh, !indices.empty());
    // 位置の数え方が直した結果と合わなければ使わない (頂点の面の枠で描く)
    const std::uint64_t total = indices.empty() ? out.size() : indices.size();
    std::uint64_t sum = 0;
    for (const MaterialRange& r : ranges) sum = std::max<std::uint64_t>(sum, std::uint64_t{r.first} + r.count);
    if (sum != total) ranges.clear();
    return out;
}

void share_vertices(GpuVertices& vertices, std::vector<std::uint32_t>& indices) {
    static_assert(sizeof(GpuVertex) == 17 * sizeof(std::uint32_t), "すき間 (詰め物) があると、値の比較が正しくない");
    if (!indices.empty() || vertices.empty() || vertices.size() > 0x7fffffffu) return;
    std::size_t slots = 16;
    while (slots < vertices.size() * 2) slots *= 2;
    constexpr std::uint32_t kEmpty = 0xffffffffu;
    std::vector<std::uint32_t> table(slots, kEmpty);
    indices.resize(vertices.size());
    std::uint32_t count = 0;
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        std::uint32_t words[17];
        std::memcpy(words, &vertices[i], sizeof(words));
        std::uint64_t h = 0;
        for (const std::uint32_t w : words) h = (h ^ w) * 0x9e3779b97f4a7c15ull;
        std::size_t at = static_cast<std::size_t>(h >> 20) & (slots - 1);
        while (table[at] != kEmpty && std::memcmp(&vertices[table[at]], &vertices[i], sizeof(GpuVertex)) != 0) {
            at = (at + 1) & (slots - 1);
        }
        if (table[at] == kEmpty) {
            table[at] = count;
            if (count != i) vertices[count] = vertices[i];  // 前から詰める (count は i を超えない)
            ++count;
        }
        indices[i] = table[at];
    }
    vertices.resize(count);
    vertices.shrink_to_fit();
}

GpuVertices to_gpu_vertices(const AnimatedTextMesh& mesh, std::vector<TranslucentRange>& ranges) {
    GpuVertices out = to_gpu_vertices(mesh.triangles);
    ranges.clear();
    ranges.reserve(mesh.translucent.size());
    for (const TranslucentGlyph& g : mesh.translucent) {
        if (g.first + g.count > out.size() || g.count == 0) continue;
        // 透明度 (0 = 不透明, 255 = 透明)。半透明の範囲に入れた文字は 1 以上にする
        const float a = std::clamp(g.opacity, 0.0f, 1.0f);
        const auto t = static_cast<std::uint32_t>(std::clamp(std::lround((1.0f - a) * 255.0f), 1L, 255L));
        for (std::size_t k = g.first; k < g.first + g.count; ++k) out[k].face = (out[k].face & 0x00ffffffu) | (t << 24);
        TranslucentRange r{static_cast<std::uint32_t>(g.first), static_cast<std::uint32_t>(g.count), g.center, {}};
        const GpuVertex& v0 = out[g.first];
        r.bounds = {{v0.px, v0.py, v0.pz}, {v0.px, v0.py, v0.pz}};
        for (std::size_t k = g.first; k < g.first + g.count; ++k) {
            const GpuVertex& v = out[k];
            r.bounds.min = {std::min(r.bounds.min.x, v.px), std::min(r.bounds.min.y, v.py), std::min(r.bounds.min.z, v.pz)};
            r.bounds.max = {std::max(r.bounds.max.x, v.px), std::max(r.bounds.max.y, v.py), std::max(r.bounds.max.z, v.pz)};
        }
        ranges.push_back(r);
    }
    return out;
}

GpuVertices quads_to_gpu_vertices(const QuadList& quads) {
    GpuVertices out;
    out.reserve(quads.size() / 4 * 6);
    for (size_t i = 0; i + 3 < quads.size(); i += 4) {
        for (size_t k : {0u, 1u, 2u, 0u, 2u, 3u}) out.push_back(to_gpu(quads[i + k]));
    }
    return out;
}

const EnvMips& default_environment() { return preset_environment(EnvPreset::Studio); }

const EnvMips& preset_environment(EnvPreset preset) {
    // 種類ごとに初めて使うときに作り、終了まで持つ (1 つ 数百 ms・約 11 MB)
    static std::mutex mutex;
    static std::unique_ptr<EnvMips> cache[kEnvPresetCount];
    int i = static_cast<int>(preset);
    if (i < 0 || i >= kEnvPresetCount) i = 0;
    std::lock_guard lock(mutex);
    if (!cache[i]) {
        cache[i] = std::make_unique<EnvMips>(
            prefilter_environment(make_preset_environment(static_cast<EnvPreset>(i), kEnvWidth), kEnvLevels, kEnvSamples));
    }
    return *cache[i];
}

std::shared_ptr<const EnvMips> environment_from_image(const EnvImage& image, int width) {
    if (image.empty()) return nullptr;
    return std::make_shared<const EnvMips>(prefilter_environment(resample_equirect(image, width), kEnvLevels, kEnvSamples));
}

void Renderer::reset() { *this = Renderer{}; }

void Renderer::forget(const void* cache_key) {
    meshes_.erase(cache_key);
    ray_scene_.forget(cache_key);
}

void warm_up_shaders() {
    shader_blobs_future();
    texture_blobs_future();
}

void warm_up_style_shaders() { style_blobs_future(); }

void warm_up_ray_shaders() {
    try {
        ray_blobs_future();
    } catch (...) {
        // スレッドを作れなければ使うときに作る
    }
}

void warm_up_crystal_shaders() {
    try {
        crystal_blobs_future();
    } catch (...) {
        // スレッドを作れなければ使うときに作る
    }
}

bool crystal_shaders_ready() {
    const std::shared_future<std::shared_ptr<const CrystalBlobs>> b = crystal_blobs_future();
    return b.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

void warm_up_reflection_shaders() {
    try {
        reflect_blobs_future();
    } catch (...) {
        // スレッドを作れなければ使うときに作る
    }
}

bool reflection_shaders_ready() {
    const std::shared_future<std::shared_ptr<const ReflectBlobs>> b = reflect_blobs_future();
    return b.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

void warm_up_fog_shaders() {
    try {
        fog_blobs_future();
    } catch (...) {
        // スレッドを作れなければ使うときに作る
    }
}

bool fog_shaders_ready() {
    const std::shared_future<std::shared_ptr<const FogBlobs>> b = fog_blobs_future();
    return b.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

void warm_up_volume_shaders() {
    try {
        volume_blobs_future();
    } catch (...) {
        // スレッドを作れなければ使うときに作る
    }
}

bool volume_shaders_ready() {
    const std::shared_future<std::shared_ptr<const VolumeBlobs>> b = volume_blobs_future();
    return b.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

void warm_up_motes_shaders() {
    try {
        motes_blobs_future();
    } catch (...) {
        // スレッドを作れなければ使うときに作る
    }
}

bool motes_shaders_ready() {
    const std::shared_future<std::shared_ptr<const MotesBlobs>> b = motes_blobs_future();
    return b.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

bool Renderer::ensure_device(ID3D11Device* device, RenderReport& report) {
    if (device_.Get() == device && scene_ps_) return true;
    reset();
    device_ = device;
    report.resources_recreated = true;

    {
        wchar_t buf[256];
        std::swprintf(buf, std::size(buf), L"device=%p feature_level=0x%X creation_flags=0x%X", static_cast<void*>(device),
                      static_cast<unsigned>(device->GetFeatureLevel()), device->GetCreationFlags());
        device_summary_ = buf;
    }

    // シェーダ: プロセスで 1 回だけコンパイルしたものを使う (まだなら出来るまで待つ)
    const auto t0 = std::chrono::steady_clock::now();
    const std::shared_ptr<const ShaderBlobs> blobs = shader_blobs_future().get();
    if (!blobs->error.empty()) {
        report.error = blobs->error;
        return false;
    }
    const ShaderBlobs& b = *blobs;
    // 待った時間 (裏で作り終わっていれば 0 に近い)。作るのにかかった時間はログの別の値
    report.shader_compile_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    report.shader_build_ms = b.compile_ms;

    HRESULT hr = device->CreateVertexShader(b.vs->GetBufferPointer(), b.vs->GetBufferSize(), nullptr, &scene_vs_);
    if (SUCCEEDED(hr)) hr = device->CreatePixelShader(b.ps->GetBufferPointer(), b.ps->GetBufferSize(), nullptr, &scene_ps_);
    if (SUCCEEDED(hr))
        hr = device->CreateVertexShader(b.post_vs->GetBufferPointer(), b.post_vs->GetBufferSize(), nullptr, &post_vs_);
    if (SUCCEEDED(hr))
        hr = device->CreatePixelShader(b.post_ps->GetBufferPointer(), b.post_ps->GetBufferSize(), nullptr, &post_ps_);
    if (SUCCEEDED(hr))
        hr = device->CreateVertexShader(b.bloom_vs->GetBufferPointer(), b.bloom_vs->GetBufferSize(), nullptr, &bloom_vs_);
    if (SUCCEEDED(hr))
        hr = device->CreatePixelShader(b.bloom_pre->GetBufferPointer(), b.bloom_pre->GetBufferSize(), nullptr,
                                       &bloom_prefilter_ps_);
    if (SUCCEEDED(hr))
        hr = device->CreatePixelShader(b.bloom_down->GetBufferPointer(), b.bloom_down->GetBufferSize(), nullptr, &bloom_down_ps_);
    if (SUCCEEDED(hr))
        hr = device->CreatePixelShader(b.bloom_up->GetBufferPointer(), b.bloom_up->GetBufferSize(), nullptr, &bloom_up_ps_);
    const auto make_ps = [&](ID3DBlob* blob, ComPtr<ID3D11PixelShader>& out) {
        if (SUCCEEDED(hr)) hr = device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &out);
    };
    make_ps(b.glint_bright.Get(), glint_bright_ps_);
    make_ps(b.glint_rowmax.Get(), glint_rowmax_ps_);
    make_ps(b.glint_select.Get(), glint_select_ps_);
    make_ps(b.glint_streak.Get(), glint_streak_ps_);
    for (int i = 0; i < 2; ++i) {
        make_ps(b.ao_ps[i].Get(), ao_ps_[i]);
        make_ps(b.ao_blur[i].Get(), ao_blur_ps_[i]);
    }
    make_ps(b.ao_apply.Get(), ao_apply_ps_);
    make_ps(b.dof_far.Get(), dof_far_ps_);
    make_ps(b.dof_tile.Get(), dof_tile_ps_);
    make_ps(b.dof_spread.Get(), dof_spread_ps_);
    make_ps(b.dof_near.Get(), dof_near_ps_);
    for (int i = 0; i < 2; ++i) {
        make_ps(b.dof_split[i].Get(), dof_split_ps_[i]);
        make_ps(b.dof_apply[i].Get(), dof_apply_ps_[i]);
    }
    make_ps(b.background_ps.Get(), background_ps_);
    if (SUCCEEDED(hr))
        hr = device->CreateVertexShader(b.background_vs->GetBufferPointer(), b.background_vs->GetBufferSize(), nullptr,
                                        &background_vs_);
    if (SUCCEEDED(hr))
        hr = device->CreateVertexShader(b.shadow_vs->GetBufferPointer(), b.shadow_vs->GetBufferSize(), nullptr, &shadow_vs_);
    if (FAILED(hr)) {
        report.error = hr_text(L"シェーダの作成に失敗", hr);
        return false;
    }

    hr = device->CreateInputLayout(kVertexElements, static_cast<UINT>(std::size(kVertexElements)), b.vs->GetBufferPointer(),
                                   b.vs->GetBufferSize(), &layout_);
    if (FAILED(hr)) {
        report.error = hr_text(L"InputLayout の作成に失敗", hr);
        return false;
    }

    D3D11_BUFFER_DESC cb{};
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    cb.ByteWidth = sizeof(SceneConstants);
    hr = device->CreateBuffer(&cb, nullptr, &scene_cb_);
    cb.ByteWidth = sizeof(RangeConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &range_cb_);
    cb.ByteWidth = sizeof(PostConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &post_cb_);
    cb.ByteWidth = sizeof(GlowConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &bloom_cb_);
    cb.ByteWidth = sizeof(AoConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &ao_cb_);
    cb.ByteWidth = sizeof(DofConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &dof_cb_);
    cb.ByteWidth = kDofPoints * 4 * sizeof(float);  // dof.hlsl の cbuffer DofKernel
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &dof_kernel_cb_);
    cb.ByteWidth = sizeof(BackgroundConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &background_cb_);
    cb.ByteWidth = sizeof(ShadowPassConstants);  // shadow.hlsl の cbuffer ShadowPass
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &shadow_pass_cb_);
    cb.ByteWidth = sizeof(ShadowsConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &shadows_cb_);
    cb.ByteWidth = sizeof(TexturesConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &textures_cb_);
    cb.ByteWidth = sizeof(StylesConstants);
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &styles_cb_);

    D3D11_RASTERIZER_DESC rs{};
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_BACK;
    rs.FrontCounterClockwise = FALSE;  // 画面で時計回りが表 (core の頂点順の規約、tests/test_camera.cpp)
    rs.DepthClipEnable = TRUE;
    rs.MultisampleEnable = TRUE;
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&rs, &rs_cull_);
    rs.CullMode = D3D11_CULL_FRONT;
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&rs, &rs_back_);
    rs.CullMode = D3D11_CULL_NONE;
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&rs, &rs_nocull_);
    rs.MultisampleEnable = FALSE;
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&rs, &rs_post_);
    // 影のスライス: 両面を描き、傾いた面ほど奥へ少しずらす (自分の影の縞を減らす。ずらしの主はシェーダの法線方向のずらし)
    rs.SlopeScaledDepthBias = 1.0f;
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&rs, &rs_shadow_);

    D3D11_DEPTH_STENCIL_DESC ds{};
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    ds.DepthFunc = D3D11_COMPARISON_LESS;
    if (SUCCEEDED(hr)) hr = device->CreateDepthStencilState(&ds, &ds_test_);
    ds.DepthEnable = FALSE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    if (SUCCEEDED(hr)) hr = device->CreateDepthStencilState(&ds, &ds_off_);
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    if (SUCCEEDED(hr)) hr = device->CreateDepthStencilState(&ds, &ds_equal_);

    // 半透明の文字: 乗算済みαで重ねる (scene.hlsl は色 × α を出す)
    D3D11_BLEND_DESC bd{};
    D3D11_RENDER_TARGET_BLEND_DESC& rt = bd.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = D3D11_BLEND_ONE;
    rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOp = D3D11_BLEND_OP_ADD;
    rt.SrcBlendAlpha = D3D11_BLEND_ONE;
    rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&bd, &blend_premultiplied_);
    rt.BlendEnable = FALSE;
    rt.SrcBlend = D3D11_BLEND_ONE;
    rt.DestBlend = D3D11_BLEND_ZERO;
    rt.SrcBlendAlpha = D3D11_BLEND_ONE;
    rt.DestBlendAlpha = D3D11_BLEND_ZERO;
    rt.RenderTargetWriteMask = 0;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&bd, &blend_no_color_);
    // グリントの筋を足し合わせる
    rt.BlendEnable = TRUE;
    rt.SrcBlend = D3D11_BLEND_ONE;
    rt.DestBlend = D3D11_BLEND_ONE;
    rt.BlendOp = D3D11_BLEND_OP_ADD;
    rt.SrcBlendAlpha = D3D11_BLEND_ONE;
    rt.DestBlendAlpha = D3D11_BLEND_ONE;
    rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&bd, &blend_additive_);
    // すき間の陰り: 色 = 色 × 出力、α はそのまま
    rt.SrcBlend = D3D11_BLEND_ZERO;
    rt.DestBlend = D3D11_BLEND_SRC_COLOR;
    rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
    rt.DestBlendAlpha = D3D11_BLEND_ONE;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&bd, &blend_multiply_);
    // 今ある絵 (乗算済みα) の下に敷く: 今の絵 + 出力 × (1 − 今のα)
    rt.SrcBlend = D3D11_BLEND_INV_DEST_ALPHA;
    rt.DestBlend = D3D11_BLEND_ONE;
    rt.SrcBlendAlpha = D3D11_BLEND_INV_DEST_ALPHA;
    rt.DestBlendAlpha = D3D11_BLEND_ONE;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&bd, &blend_under_);
    // 霧 (M2-54)。どちらもαはそのまま。すき間の陰りと霧: 出力 + 今の色 × 出力のα、レイトレーシングの面: 出力 × 今のα + 今の色 × 出力のα
    rt.SrcBlend = D3D11_BLEND_ONE;
    rt.DestBlend = D3D11_BLEND_SRC_ALPHA;
    rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
    rt.DestBlendAlpha = D3D11_BLEND_ONE;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&bd, &blend_fog_ao_);
    rt.SrcBlend = D3D11_BLEND_DEST_ALPHA;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&bd, &blend_fog_ray_);

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;   // 方位は一周つながる
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;  // 真上・真下は端で止める
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &env_sampler_);
    // 鏡の環境: 曲面の映り込みは細長くつぶれるので、長い方に沿ってならす (小さな鏡面のちらつき対策)
    sd.Filter = D3D11_FILTER_ANISOTROPIC;
    sd.MaxAnisotropy = static_cast<UINT>(kEnvAnisotropy);
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &env_mirror_sampler_);
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.MaxAnisotropy = 0;
    // ブルーム: 線形補間・端で止める (core の sample_bilinear と同じ)
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &linear_clamp_);
    // 煙・雲のムラの模様 (M2-55): 線形補間・どの向きにも繰り返す
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &linear_wrap_);
    // グリントの筋: 画像の外は 0 (core の sample_bilinear の border_zero と同じ)
    sd.AddressU = D3D11_TEXTURE_ADDRESS_BORDER;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_BORDER;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
    sd.BorderColor[0] = sd.BorderColor[1] = sd.BorderColor[2] = sd.BorderColor[3] = 0.0f;
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &border_zero_);
    // 影: 比べて 2×2 を線形補間 (core の compare_bilinear と同じ) と、遮る物を探す Gather 用 (どちらも端で止める)
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    sd.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
    sd.MaxLOD = 0.0f;
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &shadow_cmp_);
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &point_clamp_);
    // 質感の画像 (M1-5): 貼り方ごと。斜めから見た面もぼけにくいように異方性フィルタ
    sd.Filter = D3D11_FILTER_ANISOTROPIC;
    sd.MaxAnisotropy = 8;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    constexpr D3D11_TEXTURE_ADDRESS_MODE kWraps[kTextureWrapCount] = {
        D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_MIRROR, D3D11_TEXTURE_ADDRESS_CLAMP};  // TextureWrap の順
    for (std::size_t i = 0; i < texture_samplers_.size(); ++i) {
        sd.AddressU = sd.AddressV = kWraps[i];
        if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &texture_samplers_[i]);
    }

    D3D11_QUERY_DESC q{};
    q.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
    if (SUCCEEDED(hr)) hr = device->CreateQuery(&q, &q_disjoint_);
    q.Query = D3D11_QUERY_TIMESTAMP;
    if (SUCCEEDED(hr)) hr = device->CreateQuery(&q, &q_begin_);
    if (SUCCEEDED(hr)) hr = device->CreateQuery(&q, &q_end_);
    if (FAILED(hr)) {
        report.error = hr_text(L"描画ステートの作成に失敗", hr);
        return false;
    }

    // Swap 方式用の自前の状態。本体のデバイスが SINGLETHREADED で作られていれば合わせる
    ComPtr<ID3D11Device1> device1;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&device1)))) {
        const D3D_FEATURE_LEVEL level = device->GetFeatureLevel();
        const UINT flags = (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
                               ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED
                               : 0;
        hr = device1->CreateDeviceContextState(flags, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr,
                                               &state_);
        if (FAILED(hr)) device_summary_ += L" " + hr_text(L"CreateDeviceContextState 失敗", hr);
    } else {
        device_summary_ += L" ID3D11Device1 なし";
    }
    return true;
}

bool Renderer::ensure_targets(UINT width, UINT height, int msaa, RenderReport& report) {
    // 使える MSAA の数まで下げる
    int samples = 1;
    for (int s : {8, 4, 2}) {
        if (s > msaa) continue;
        UINT quality = 0;
        if (SUCCEEDED(device_->CheckMultisampleQualityLevels(kColorFormat, static_cast<UINT>(s), &quality)) && quality > 0 &&
            SUCCEEDED(device_->CheckMultisampleQualityLevels(kDepthFormat, static_cast<UINT>(s), &quality)) && quality > 0) {
            samples = s;
            break;
        }
    }
    report.msaa_used = samples;
    if (width == width_ && height == height_ && samples == msaa_ && resolved_) return true;

    color_ms_.Reset();
    color_ms_rtv_.Reset();
    depth_.Reset();
    dsv_.Reset();
    depth_srv_.Reset();
    resolved_.Reset();
    resolved_rtv_.Reset();
    resolved_srv_.Reset();
    copy_.Reset();
    copy_srv_.Reset();
    crystal_depth_.Reset();
    crystal_depth_srv_.Reset();
    reflect_depth_.Reset();
    reflect_dsv_.Reset();
    width_ = height_ = 0;
    msaa_ = 0;
    report.resources_recreated = true;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = width;
    td.Height = height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = kColorFormat;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    HRESULT hr = device_->CreateTexture2D(&td, nullptr, &resolved_);
    if (SUCCEEDED(hr)) hr = device_->CreateRenderTargetView(resolved_.Get(), nullptr, &resolved_rtv_);
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(resolved_.Get(), nullptr, &resolved_srv_);
    if (SUCCEEDED(hr) && samples > 1) {
        td.SampleDesc.Count = static_cast<UINT>(samples);
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        hr = device_->CreateTexture2D(&td, nullptr, &color_ms_);
        if (SUCCEEDED(hr)) hr = device_->CreateRenderTargetView(color_ms_.Get(), nullptr, &color_ms_rtv_);
    }
    // 深度は すき間の陰り (AO) で読むので、型なしで作り DSV (D32_FLOAT) と SRV (R32_FLOAT) を付ける
    td.Format = DXGI_FORMAT_R32_TYPELESS;
    td.SampleDesc.Count = static_cast<UINT>(samples);
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    if (SUCCEEDED(hr)) hr = device_->CreateTexture2D(&td, nullptr, &depth_);
    if (SUCCEEDED(hr)) {
        D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
        dd.Format = kDepthFormat;
        dd.ViewDimension = samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
        hr = device_->CreateDepthStencilView(depth_.Get(), &dd, &dsv_);
    }
    if (SUCCEEDED(hr)) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = DXGI_FORMAT_R32_FLOAT;
        sv.ViewDimension = samples > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
        if (samples <= 1) sv.Texture2D.MipLevels = 1;
        hr = device_->CreateShaderResourceView(depth_.Get(), &sv, &depth_srv_);
    }
    if (FAILED(hr)) {
        report.error = hr_text(L"描画用テクスチャの作成に失敗", hr);
        resolved_.Reset();
        return false;
    }
    width_ = width;
    height_ = height;
    msaa_ = samples;
    return true;
}

// 後ろの物の屈折 (M1-6): 描いている途中の絵の写し (全部のミップ付き)。使うフレームで初めて作る
bool Renderer::ensure_scene_copy(RenderReport& report) {
    if (copy_srv_) return true;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = width_;
    td.Height = height_;
    td.MipLevels = 0;  // 1×1 まで
    td.ArraySize = 1;
    td.Format = kColorFormat;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    HRESULT hr = device_->CreateTexture2D(&td, nullptr, &copy_);
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(copy_.Get(), nullptr, &copy_srv_);
    if (FAILED(hr)) {
        copy_.Reset();
        report.error = hr_text(L"屈折用の絵の写しの作成に失敗", hr);
        return false;
    }
    return true;
}

void Renderer::copy_scene(ID3D11DeviceContext* ctx, RenderReport& report) {
    if (msaa_ > 1) {
        ctx->ResolveSubresource(copy_.Get(), 0, color_ms_.Get(), 0, kColorFormat);
    } else {
        ctx->CopySubresourceRegion(copy_.Get(), 0, 0, 0, 0, resolved_.Get(), 0, nullptr);
    }
    ctx->GenerateMips(copy_srv_.Get());
    ++report.scene_copies;
}

Renderer::MeshBuffer* Renderer::vertex_buffer(const DrawItem& item, RenderReport& report) {
    MeshBuffer& mb = meshes_[item.cache_key];
    if (mb.vb && mb.version == item.version) return &mb;
    mb.vb.Reset();
    mb.ib.Reset();
    mb.count = 0;
    mb.index_count = 0;
    mb.slot_ready = false;
    mb.slot_limit = 0;
    mb.slot_ib.Reset();
    mb.slot_present = 0;
    mb.letters_ready = false;
    mb.letters_ib.Reset();
    mb.letters_start.clear();
    mb.version = item.version;
    mb.serial = ++mesh_serial_;
    if (item.vertices->empty()) return nullptr;

    D3D11_BUFFER_DESC bd{};
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    bd.ByteWidth = static_cast<UINT>(item.vertices->size() * sizeof(GpuVertex));
    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = item.vertices->data();
    HRESULT hr = device_->CreateBuffer(&bd, &init, &mb.vb);
    if (FAILED(hr)) {
        report.error = hr_text(L"頂点バッファの作成に失敗", hr);
        mb.vb.Reset();
        return nullptr;
    }
    if (item.indices && !item.indices->empty()) {
        D3D11_BUFFER_DESC ibd{};
        ibd.Usage = D3D11_USAGE_IMMUTABLE;
        ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        ibd.ByteWidth = static_cast<UINT>(item.indices->size() * sizeof(std::uint32_t));
        D3D11_SUBRESOURCE_DATA iinit{};
        iinit.pSysMem = item.indices->data();
        hr = device_->CreateBuffer(&ibd, &iinit, &mb.ib);
        if (FAILED(hr)) {
            report.error = hr_text(L"番号のバッファの作成に失敗", hr);
            mb.vb.Reset();
            mb.ib.Reset();
            return nullptr;
        }
        mb.index_count = static_cast<UINT>(item.indices->size());
    }
    mb.count = static_cast<UINT>(item.vertices->size());
    return &mb;
}

// 頂点の面の種類 (pack_face) → 面の枠
static std::uint8_t slot_of_face(std::uint32_t face) {
    FaceId f;
    f.group = static_cast<FaceGroup>(face & 0xffu);
    f.layer = static_cast<std::uint8_t>((face >> 16) & 0xffu);
    return static_cast<std::uint8_t>(mesh_material_slot(f));
}

static HRESULT create_index_buffer(ID3D11Device* device, const std::vector<std::uint32_t>& ib, ComPtr<ID3D11Buffer>& out) {
    D3D11_BUFFER_DESC bd{};
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    bd.ByteWidth = static_cast<UINT>(ib.size() * sizeof(std::uint32_t));
    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = ib.data();
    return device->CreateBuffer(&bd, &init, &out);
}

bool Renderer::ensure_slot_order(const DrawItem& item, MeshBuffer& mb, UINT limit) {
    if (mb.slot_ready && mb.slot_limit == limit) return mb.slot_ib != nullptr;
    mb.slot_ready = true;
    mb.slot_limit = limit;
    mb.slot_ib.Reset();
    mb.slot_present = 0;
    // 三角形ごとの枠 (1 つめの頂点の面の種類。三角形の中は同じ)
    const bool indexed = item.indices && !item.indices->empty() && mb.ib;
    const std::size_t tris = limit / 3;
    const auto vertex_of = [&](std::size_t element) -> std::uint32_t {
        return indexed ? (*item.indices)[element] : static_cast<std::uint32_t>(element);
    };
    std::vector<std::uint8_t> slots(tris);
    for (std::size_t t = 0; t < tris; ++t) {
        const std::uint32_t v = vertex_of(t * 3);
        if (v >= item.vertices->size()) continue;
        slots[t] = slot_of_face((*item.vertices)[v].face);
    }
    const SlotSort sort = sort_triangles_by_slot(slots);
    std::vector<std::uint32_t> ib(tris * 3);
    for (std::size_t k = 0; k < tris; ++k) {
        const std::size_t t = sort.order[k];
        for (std::size_t c = 0; c < 3; ++c) ib[k * 3 + c] = vertex_of(t * 3 + c);
    }
    if (ib.empty()) return false;
    if (FAILED(create_index_buffer(device_.Get(), ib, mb.slot_ib))) {
        mb.slot_ib.Reset();
        return false;
    }
    mb.slot_start = sort.start;
    mb.slot_present = sort.present;
    return true;
}

bool Renderer::ensure_letters_order(const DrawItem& item, MeshBuffer& mb) {
    if (mb.letters_ready) return mb.letters_ib != nullptr;
    mb.letters_ready = true;
    std::vector<std::uint32_t> ib;
    std::vector<std::uint8_t> slots;
    for (const TranslucentRange& r : *item.translucent) {
        auto& start = mb.letters_start.emplace_back();
        const auto base = static_cast<std::uint32_t>(ib.size());
        start.fill(base);
        if (std::size_t{r.first} + r.count > item.vertices->size()) continue;
        const std::size_t tris = r.count / 3;
        slots.resize(tris);
        for (std::size_t t = 0; t < tris; ++t) slots[t] = slot_of_face((*item.vertices)[r.first + t * 3].face);
        const SlotSort sort = sort_triangles_by_slot(slots);
        for (const std::uint32_t t : sort.order) {
            for (std::uint32_t c = 0; c < 3; ++c) ib.push_back(r.first + t * 3 + c);
        }
        for (std::size_t s = 0; s < start.size(); ++s) start[s] = base + sort.start[s] * 3;
    }
    return !ib.empty() && SUCCEEDED(create_index_buffer(device_.Get(), ib, mb.letters_ib));
}

void Renderer::for_letter_groups(const MeshBuffer& mb, const ItemPlan& plan, std::size_t letter,
                                 const std::function<void(UINT, UINT, const SegmentState&)>& fn) {
    const auto& start = mb.letters_start[letter];
    const SegmentState* group = nullptr;  // まとめている枠の描き方
    std::uint32_t first = 0;
    for (std::size_t i = 0; i < plan.states.size(); ++i) {
        if (start[i] == start[i + 1]) continue;  // 使っていない枠
        const SegmentState& st = plan.states[i];
        if (group && same_letter_group(*group, st)) continue;
        if (group && group->pass != DrawPass::Hidden) fn(first, start[i] - first, *group);
        group = &st;
        first = start[i];
    }
    if (group && group->pass != DrawPass::Hidden) fn(first, start.back() - first, *group);
}

// 標準でないシェーダーの種類 (M2-26) の質感があるか
static bool styled(const PbrMaterial& m) { return m.shader != ShaderType::Standard; }
// レイトレーシング (M2-34) で描くか
static bool ray_traced(const FrameParams& params) { return params.ray_passes > 0 && params.view_mode == 0; }
static bool styled(const FaceMaterials& f) { return styled(f.front) || styled(f.bevel) || styled(f.side) || styled(f.back); }

bool Renderer::traces_reflections(const FrameParams& params) {
    return params.reflection > kReflectionOff && params.view_mode == 0 && !ray_traced(params);
}
bool Renderer::traces_crystals(const FrameParams& params) { return params.crystal > kCrystalOff && params.view_mode == 0 && !ray_traced(params); }

Renderer::ItemPlan Renderer::plan_item(const DrawItem& item, MeshBuffer& mb, const FrameParams& params) {
    ItemPlan plan;
    const UINT total = mb.ib ? mb.index_count : mb.count;
    // 半透明の文字 (文字アニメ) は 3 頂点ずつの並びのときだけ。その前までを範囲ごとに描く
    const bool has_translucent = !mb.ib && item.translucent && !item.translucent->empty();
    plan.limit = has_translucent ? std::min(total, item.translucent->front().first) : total;
    const MeshMaterials& mats = item.materials ? *item.materials : params.materials;
    const bool crystal = traces_crystals(params) && !item.shadow_only;
    SlotStates states = slot_states(mats, crystal);
    if (crystal && item.text_effects) {
        // 文字ごとの質感・底まで切った溝の底だけがクリスタルのときも、その面を含む枠で中を通る光を使う (使うかは画素ごとに質感で分かれる)
        for (const LetterMaterial& l : params.letter_materials) {
            const PbrMaterial* faces[4] = {&l.materials.front, &l.materials.bevel, &l.materials.side, &l.materials.back};
            for (std::size_t face = 0; face < 4 && !params.letter_ids.empty(); ++face) {
                states[face].refract = states[face].refract || light_passes(*faces[face]);
            }
        }
        for (std::size_t layer = 0; layer < params.side_grooves.size(); ++layer) {
            const SideGrooveParams& g = params.side_grooves[layer];
            const SideGrooveInlay& inlay = params.groove_inlays[layer];
            const bool inner = inlay.from_inner && layer > 0;
            if (g.count > 0 && g.cut && (inner ? states[layer * 4 - 2].refract : light_passes(inlay.material))) states[layer * 4 + 2].refract = true;
        }
    }
    plan.states = states;
    for (const SegmentState& st : states) {
        plan.letters_cull = plan.letters_cull && st.cull;
        plan.refract = plan.refract || st.refract;
    }
    if (item.ranges && item.range_materials) {
        for (const PbrMaterial& m : *item.range_materials) plan.refract = plan.refract || draw_state(m, crystal).refract;
    }
    // 影だけ・検証用の絵は質感を描かない。レイトレーシングは、後ろの絵の写しでなく光線で屈折させる
    if (item.shadow_only || params.view_mode != 0 || ray_traced(params)) plan.refract = false;
    if (!item.shadow_only && params.view_mode == 0) {
        plan.styled = styled(mats.text) || std::any_of(mats.borders.begin(), mats.borders.end(), [](const FaceMaterials& f) { return styled(f); });
        if (item.text_effects) {
            for (const LetterMaterial& l : params.letter_materials) plan.styled = plan.styled || styled(l.materials);
            for (const SideGrooveInlay& g : params.groove_inlays) plan.styled = plan.styled || styled(g.material);
        }
    }
    if (traces_reflections(params) && !item.shadow_only) {
        // ほかの物が映り込む面があるか。中を通る光を追うクリスタルは、面の映り込みもそちらで足す (crystal.hlsl)
        const auto shiny = [&](const PbrMaterial& m) { return m.opacity > 0.0f && reflects_objects(m) && !(crystal && light_passes(m)); };
        const auto shiny_faces = [&](const FaceMaterials& f) { return shiny(f.front) || shiny(f.bevel) || shiny(f.side) || shiny(f.back); };
        plan.reflect = shiny_faces(mats.text) || std::any_of(mats.borders.begin(), mats.borders.end(), shiny_faces);
        if (item.text_effects) {
            for (const LetterMaterial& l : params.letter_materials) plan.reflect = plan.reflect || (!params.letter_ids.empty() && shiny_faces(l.materials));
            for (const SideGrooveInlay& g : params.groove_inlays) plan.reflect = plan.reflect || shiny(g.material);
        }
        if (item.ranges && item.range_materials) {
            plan.reflect = plan.reflect || std::any_of(item.range_materials->begin(), item.range_materials->end(), shiny);
        }
    }
    if (plan.refract) {
        // 屈折した先が届く距離 = 一番厚い質感の厚み
        const auto reach = [&plan](const PbrMaterial& m) {
            if (refracts_scene(m)) plan.refract_reach = std::max(plan.refract_reach, m.thickness);
        };
        const auto reach_faces = [&reach](const FaceMaterials& f) {
            for (const PbrMaterial* m : {&f.front, &f.bevel, &f.side, &f.back}) reach(*m);
        };
        reach_faces(mats.text);
        for (const FaceMaterials& f : mats.borders) reach_faces(f);
        if (item.ranges && item.range_materials) {
            for (const PbrMaterial& m : *item.range_materials) reach(m);
        }
    }
    if (has_translucent && letters_need_slots(states)) {
        plan.letters_by_slot = ensure_letters_order(item, mb);
        if (plan.letters_by_slot) {
            for (const SegmentState& st : states) {
                plan.any_clip = plan.any_clip || st.clip;
                plan.any_hidden = plan.any_hidden || st.pass == DrawPass::Hidden;  // 影も枠ごとに描く
            }
        }
    }
    std::vector<DrawSegment> segs;
    const bool by_range = item.ranges && !item.ranges->empty() && item.range_materials &&
                          (!item.range_materials->empty() || std::any_of(item.ranges->begin(), item.ranges->end(),
                                                                         [](const MaterialRange& r) { return r.double_sided; }));
    if (by_range) {
        // 塊に質感の番号を持つ形 (読み込んだモデル): 塊の並びのまま質感ごとに
        segs = plan_range_segments(*item.ranges, *item.range_materials, kMeshMaterialSlots, plan.limit, states.front(), crystal);
    } else if (slot_states_uniform(states) || plan.limit == 0) {
        segs.push_back({0, plan.limit, kSlotMaterial, states.front(), false});  // 今までどおり 1 回で
    } else {
        const SlotSort* sort = nullptr;
        SlotSort view;
        if (ensure_slot_order(item, mb, plan.limit)) {
            view.start = mb.slot_start;
            view.present = mb.slot_present;
            sort = &view;
        }
        if (sort) {
            segs = plan_slot_segments(states, plan.limit, sort);
        } else {
            segs.push_back({0, plan.limit, kSlotMaterial, states.front(), false});  // 作れなければ 1 回で (前面の描き方)
        }
    }
    plan.any_styled = plan.styled;
    if (by_range && !item.shadow_only && params.view_mode == 0) {
        for (const PbrMaterial& m : *item.range_materials) plan.any_styled = plan.any_styled || styled(m);
    }
    for (const DrawSegment& seg : segs) {
        plan.any_hidden = plan.any_hidden || seg.state.pass == DrawPass::Hidden;
        plan.any_clip = plan.any_clip || seg.state.clip;
    }
    plan.segments = order_segments(std::move(segs), item.blend);
    return plan;
}

HRESULT Renderer::create_copy_buffer(std::size_t count, const CopyMatrix* data, CopyBuffer& out) const {
    out = CopyBuffer{};
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = static_cast<UINT>(count * sizeof(CopyMatrix));
    bd.Usage = data ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DYNAMIC;
    if (!data) bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = sizeof(CopyMatrix);
    const D3D11_SUBRESOURCE_DATA init{data, 0, 0};
    HRESULT hr = device_->CreateBuffer(&bd, data ? &init : nullptr, &out.buffer);
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(out.buffer.Get(), nullptr, &out.srv);
    if (FAILED(hr)) out = CopyBuffer{};
    else out.count = count;
    return hr;
}

std::uint32_t Renderer::bind_copies(ID3D11DeviceContext* ctx, const DrawItem& item, const Mat4& clip, CopyOrder order, const Vec2& margin,
                                    bool keep) {
    copies_ = 1;
    if (!item.copies) return 0;
    const std::vector<CopyMatrix>& list = item.copies->items;
    ID3D11ShaderResourceView* srv = nullptr;
    const auto bind = [&](std::uint32_t count) {
        copies_ = srv ? count : 0;  // メモリ不足などで作れなければ、この物は描かない
        ctx->VSSetShaderResources(kCopiesSrv, 1, &srv);
        ctx->PSSetShaderResources(kCopiesSrv, 1, &srv);
        return copies_;
    };
    std::array<float, 25> view{};
    if (keep) {
        std::memcpy(view.data(), &clip.m[0][0], sizeof(float) * 16);
        const Bounds& b = item.copy_box;
        const float rest[9] = {b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z, margin.x, margin.y, static_cast<float>(order)};
        std::copy(std::begin(rest), std::end(rest), view.begin() + 16);
        for (PickedCopies& p : picked_copies_) {
            if (p.serial != item.copies->serial || p.view != view) continue;
            if (p.buffer.last_used != copy_tick_) copies_in_view_ += p.count;
            p.buffer.last_used = copy_tick_;
            srv = p.buffer.srv.Get();
            return bind(p.count);
        }
    }
    const std::vector<std::uint32_t> draws = copies_to_draw(*item.copies, item.copy_box, clip, order, margin);
    if (keep) copies_in_view_ += draws.size();
    const auto count = static_cast<std::uint32_t>(draws.size());
    const auto write = [&](CopyBuffer& b) {
        if (draws.empty()) return true;
        if (b.count < draws.size() && FAILED(create_copy_buffer(draws.size() + draws.size() / 4, nullptr, b))) return false;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(b.buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
        auto* out = static_cast<CopyMatrix*>(mapped.pData);
        for (const std::uint32_t i : draws) *out++ = list[i];
        ctx->Unmap(b.buffer.Get(), 0);
        return true;
    };
    if ((order == CopyOrder::All || order == CopyOrder::Listed) && draws.size() == list.size()) {
        CopyBuffer& b = copy_buffers_[item.copies->serial];
        if (!b.buffer) create_copy_buffer(list.size(), list.data(), b);
        b.last_used = copy_tick_;
        srv = b.srv.Get();
    } else if (keep) {
        // 視点が動いている間は毎回選び直すので、前の前より古いものを書き直して使う
        auto old = std::find_if(picked_copies_.begin(), picked_copies_.end(),
                                [&](const PickedCopies& p) { return p.buffer.last_used + 1 < copy_tick_ && p.buffer.count >= draws.size(); });
        if (old == picked_copies_.end()) old = picked_copies_.insert(old, PickedCopies{});
        if (write(old->buffer)) {
            old->serial = item.copies->serial;
            old->view = view;
            old->count = count;
            old->buffer.last_used = copy_tick_;
            srv = old->buffer.srv.Get();
        } else {
            picked_copies_.erase(old);
        }
    } else if (!draws.empty() && write(copy_scratch_)) {
        srv = copy_scratch_.srv.Get();
    }
    return bind(count);
}

// 物を描く。写し (散布) と、被写界深度の高品質の奥行きの区切りの数だけ重ねて描く
void Renderer::draw(ID3D11DeviceContext* ctx, UINT count, UINT first, bool indexed) const {
    const UINT instances = instances_ * copies_;
    if (instances == 0) return;
    if (instances > 1) {
        if (indexed) ctx->DrawIndexedInstanced(count, instances, first, 0, 0);
        else ctx->DrawInstanced(count, instances, first, 0);
    } else if (indexed) {
        ctx->DrawIndexed(count, first, 0);
    } else {
        ctx->Draw(count, first);
    }
}

void Renderer::draw_segment(ID3D11DeviceContext* ctx, const MeshBuffer& mb, const DrawSegment& seg) {
    if (seg.sorted) {
        ctx->IASetIndexBuffer(mb.slot_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
        draw(ctx, seg.count, seg.first, true);
        ctx->IASetIndexBuffer(mb.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
    } else {
        draw(ctx, seg.count, seg.first, mb.ib != nullptr);
    }
}

void Renderer::bind_mesh(ID3D11DeviceContext* ctx, const MeshBuffer& mb) {
    ID3D11Buffer* vb = mb.vb.Get();
    const UINT stride = sizeof(GpuVertex), offset = 0;
    ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    if (mb.ib) ctx->IASetIndexBuffer(mb.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
}

UINT Renderer::draw_mesh(ID3D11DeviceContext* ctx, const MeshBuffer& mb, UINT count_limit) {
    bind_mesh(ctx, mb);
    if (mb.ib) {
        const UINT n = std::min(count_limit, mb.index_count);
        if (n > 0) draw(ctx, n, 0, true);
        return n;
    }
    const UINT n = std::min(count_limit, mb.count);
    if (n > 0) draw(ctx, n, 0, false);
    return n;
}

bool Renderer::ensure_environment(const EnvMips& env, RenderReport& report) {
    // 同じ番号なら送り直さない (番号は prefilter_environment が作るたびに変える。0 は番号なし → アドレスで見る)
    if (env_srv_ && (env.id != 0 ? env_id_ == env.id : env_source_ == &env)) return true;
    env_mirror_tex_.Reset();
    env_mirror_srv_.Reset();
    env_tex_.Reset();
    env_srv_.Reset();
    env_source_ = nullptr;
    env_id_ = 0;
    if (env.empty()) {
        report.error = L"環境マップが空";
        return false;
    }
    const auto t0 = std::chrono::steady_clock::now();
    // 縦横が半分ずつになっている段までを 1 枚のテクスチャのミップにする
    const auto make_texture = [this](const std::vector<const EnvImage*>& images, ComPtr<ID3D11Texture2D>& tex,
                                     ComPtr<ID3D11ShaderResourceView>& srv) {
        const EnvImage& base = *images.front();
        UINT levels = 0;
        for (const EnvImage* lv : images) {
            if (lv->width != std::max(1, base.width >> levels) || lv->height != std::max(1, base.height >> levels)) break;
            ++levels;
        }
        std::vector<std::vector<std::uint16_t>> data(levels);
        std::vector<D3D11_SUBRESOURCE_DATA> init(levels);
        for (UINT i = 0; i < levels; ++i) {
            const EnvImage& lv = *images[i];
            data[i].resize(lv.texels.size() * 4);
            for (size_t k = 0; k < lv.texels.size(); ++k) {
                const Vec3 c = fit_half_range(lv.texels[k]);
                data[i][k * 4 + 0] = float_to_half(c.x);
                data[i][k * 4 + 1] = float_to_half(c.y);
                data[i][k * 4 + 2] = float_to_half(c.z);
                data[i][k * 4 + 3] = float_to_half(1.0f);
            }
            init[i].pSysMem = data[i].data();
            init[i].SysMemPitch = static_cast<UINT>(lv.width) * 8u;
        }
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(base.width);
        td.Height = static_cast<UINT>(base.height);
        td.MipLevels = levels;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const HRESULT hr = device_->CreateTexture2D(&td, init.data(), &tex);
        return SUCCEEDED(hr) ? device_->CreateShaderResourceView(tex.Get(), nullptr, &srv) : hr;
    };
    // 鏡 (粗さ 0) はふつうの縮小版付き、粗さ 1 段目からは別のテクスチャ (同じ絵を 2 回持たない)。
    // prefilter_environment は必ず 2 段以上作る
    std::vector<const EnvImage*> mirror{&env.levels.front()}, rough;
    for (const EnvImage& lv : env.mirror_mips) mirror.push_back(&lv);
    for (size_t i = 1; i < env.levels.size(); ++i) rough.push_back(&env.levels[i]);
    if (rough.empty()) rough.push_back(&env.levels.front());
    HRESULT hr = make_texture(mirror, env_mirror_tex_, env_mirror_srv_);
    if (SUCCEEDED(hr)) hr = make_texture(rough, env_tex_, env_srv_);
    if (FAILED(hr)) {
        report.error = hr_text(L"環境マップのテクスチャを作れません", hr);
        env_mirror_tex_.Reset();
        env_mirror_srv_.Reset();
        env_tex_.Reset();
        env_srv_.Reset();
        return false;
    }
    D3D11_TEXTURE2D_DESC made{};
    env_tex_->GetDesc(&made);
    env_source_ = &env;
    env_id_ = env.id;
    env_inv_average_ = 1.0f / std::max(env.average, 1e-4f);
    env_max_level_ = static_cast<float>(made.MipLevels);  // 粗さ 1 = env_map の最後の段 (鏡の段を 0 と数える)
    report.env_upload_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

bool Renderer::ensure_light_profiles(const std::vector<LightProfileImage>& profiles, RenderReport& report) {
    if (profiles.empty()) return true;  // 使わない間も持っておく (小さい)
    std::vector<std::uint64_t> ids;
    for (const LightProfileImage& p : profiles) ids.push_back(p.id);
    if (profile_srv_ && ids == profile_ids_) return true;
    profile_srv_.Reset();
    profile_ids_.clear();
    const int width = profiles.front().width, height = profiles.front().height;
    std::vector<std::vector<std::uint16_t>> data;
    std::vector<D3D11_SUBRESOURCE_DATA> init;
    for (const LightProfileImage& p : profiles) {
        const std::size_t n = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        std::vector<std::uint16_t> half(n);
        if (p.texels && p.width == width && p.height == height) std::transform(p.texels, p.texels + n, half.begin(), float_to_half);
        data.push_back(std::move(half));
        init.push_back({data.back().data(), static_cast<UINT>(width) * 2u, 0});
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(width);
    td.Height = static_cast<UINT>(height);
    td.MipLevels = 1;
    td.ArraySize = static_cast<UINT>(profiles.size());
    td.Format = DXGI_FORMAT_R16_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> tex;
    HRESULT hr = device_->CreateTexture2D(&td, init.data(), &tex);
    if (SUCCEEDED(hr)) {
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};  // 1 枚でも配列として読む
        vd.Format = td.Format;
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        vd.Texture2DArray.MipLevels = 1;
        vd.Texture2DArray.ArraySize = td.ArraySize;
        hr = device_->CreateShaderResourceView(tex.Get(), &vd, &profile_srv_);
    }
    if (FAILED(hr)) {
        report.error = hr_text(L"配光のテクスチャを作れません", hr);
        return false;
    }
    profile_ids_ = std::move(ids);
    return true;
}

bool Renderer::ensure_bloom(int levels, RenderReport& report) {
    const auto matches = [&](const std::vector<BloomLevel>& v, int count) {
        if (static_cast<int>(v.size()) != count) return false;
        for (int i = 0; i < count; ++i) {
            if (v[static_cast<size_t>(i)].width != static_cast<UINT>(bloom_level_size(static_cast<int>(width_), i)) ||
                v[static_cast<size_t>(i)].height != static_cast<UINT>(bloom_level_size(static_cast<int>(height_), i)))
                return false;
        }
        return true;
    };
    if (matches(bloom_down_, levels) && matches(bloom_up_, levels - 1)) return true;
    bloom_down_.clear();
    bloom_up_.clear();
    const auto make = [&](std::vector<BloomLevel>& v, int count) {
        for (int i = 0; i < count; ++i) {
            BloomLevel lv;
            const HRESULT hr = create_level(static_cast<UINT>(bloom_level_size(static_cast<int>(width_), i)),
                                            static_cast<UINT>(bloom_level_size(static_cast<int>(height_), i)), kColorFormat, lv);
            if (FAILED(hr)) {
                report.error = hr_text(L"ブルーム用テクスチャの作成に失敗", hr);
                return false;
            }
            v.push_back(std::move(lv));
        }
        return true;
    };
    if (!make(bloom_down_, levels) || !make(bloom_up_, levels - 1)) {
        bloom_down_.clear();
        bloom_up_.clear();
        return false;
    }
    report.resources_recreated = true;
    return true;
}

// ブルーム (core の compute_bloom と同じ手順)。にじみ (1/2 の大きさ) の SRV を返す。失敗・なしなら null
static_assert(sizeof(Renderer::GlowConstants) == 64, "bloom.hlsl の cbuffer Bloom と合わせる");

void Renderer::begin_glow_passes(ID3D11DeviceContext* ctx) {
    ctx->OMSetDepthStencilState(ds_off_.Get(), 0);
    ctx->RSSetState(rs_post_.Get());
    ctx->IASetInputLayout(nullptr);
    ID3D11Buffer* no_vb = nullptr;
    const UINT zero = 0;
    ctx->IASetVertexBuffers(0, 1, &no_vb, &zero, &zero);
    ctx->VSSetShader(bloom_vs_.Get(), nullptr, 0);
    ID3D11Buffer* cb = bloom_cb_.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ID3D11SamplerState* smp[2] = {linear_clamp_.Get(), border_zero_.Get()};
    ctx->PSSetSamplers(0, 2, smp);
}

// 1 パス: t0 (と t1) を読んで dst へ書く。blend が null なら上書き
void Renderer::glow_pass(ID3D11DeviceContext* ctx, ID3D11PixelShader* ps, ID3D11ShaderResourceView* t0,
                         ID3D11ShaderResourceView* t1, UINT src_w, UINT src_h, const BloomLevel& dst, GlowConstants c,
                         ID3D11BlendState* blend) {
    ID3D11ShaderResourceView* none[2] = {nullptr, nullptr};
    ctx->PSSetShaderResources(0, 2, none);  // 前のパスの出力を読み取りから外してから書き込み先にする
    ID3D11RenderTargetView* rtv = dst.rtv.Get();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ctx->OMSetBlendState(blend, nullptr, 0xffffffff);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(dst.width), static_cast<float>(dst.height), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    c.src_size[0] = static_cast<float>(src_w);
    c.src_size[1] = static_cast<float>(src_h);
    c.dst_size[0] = static_cast<float>(dst.width);
    c.dst_size[1] = static_cast<float>(dst.height);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(ctx->Map(bloom_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, &c, sizeof(c));
        ctx->Unmap(bloom_cb_.Get(), 0);
    }
    ID3D11ShaderResourceView* srvs[2] = {t0, t1};
    ctx->PSSetShaderResources(0, 2, srvs);
    ctx->PSSetShader(ps, nullptr, 0);
    ctx->Draw(3, 0);
}

void Renderer::end_glow_passes(ID3D11DeviceContext* ctx) {
    ID3D11ShaderResourceView* none[2] = {nullptr, nullptr};
    ctx->PSSetShaderResources(0, 2, none);
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
}

// ブルーム (core の compute_bloom と同じ手順)。にじみ (1/2 の大きさ) の SRV を返す。失敗・なしなら null
ID3D11ShaderResourceView* Renderer::run_bloom(ID3D11DeviceContext* ctx, const FrameParams& params, RenderReport& report) {
    if (!(params.bloom.intensity > 0.0f)) return nullptr;
    const int levels = bloom_level_count(static_cast<int>(width_), static_cast<int>(height_), params.bloom.max_levels);
    if (!ensure_bloom(levels, report)) return nullptr;
    begin_glow_passes(ctx);
    GlowConstants c{};
    c.threshold = params.bloom.threshold;
    c.knee = params.bloom.knee;
    c.scatter = std::clamp(params.bloom.scatter, 0.0f, 1.0f);

    glow_pass(ctx, bloom_prefilter_ps_.Get(), resolved_srv_.Get(), nullptr, width_, height_, bloom_down_[0], c, nullptr);
    for (int i = 1; i < levels; ++i) {
        const BloomLevel& prev = bloom_down_[static_cast<size_t>(i - 1)];
        glow_pass(ctx, bloom_down_ps_.Get(), prev.srv.Get(), nullptr, prev.width, prev.height,
                  bloom_down_[static_cast<size_t>(i)], c, nullptr);
    }
    // 拡大: up[i] = lerp(down[i], 拡大 (up[i+1]), scatter)。一番小さい段は down をそのまま使う
    const BloomLevel* lower = &bloom_down_[static_cast<size_t>(levels - 1)];
    for (int i = levels - 2; i >= 0; --i) {
        const BloomLevel& dst = bloom_up_[static_cast<size_t>(i)];
        glow_pass(ctx, bloom_up_ps_.Get(), lower->srv.Get(), bloom_down_[static_cast<size_t>(i)].srv.Get(), lower->width,
                  lower->height, dst, c, nullptr);
        lower = &dst;
    }
    end_glow_passes(ctx);
    return lower->srv.Get();
}

static_assert(sizeof(Renderer::AoConstants) == 32, "ao.hlsl の cbuffer Ao と合わせる");
static_assert(sizeof(Renderer::DofConstants) == 112, "dof.hlsl の cbuffer Dof と合わせる");
static_assert(sizeof(Renderer::BackgroundConstants) == 160, "background.hlsl の cbuffer Background と合わせる");

// 環境を背景に描けるなら、描くための値を c に入れる
bool Renderer::background_constants(const FrameParams& params, BackgroundConstants& c) const {
    const auto unit = [](float v, float fallback) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : fallback; };
    c = {};
    c.opacity = unit(params.background.opacity, 0.0f);
    ViewRays rays;
    // レンズの位置をずらしているときは、無限に遠い物のぼけの半径だけずれる
    Mat4 view_proj = params.view_proj;
    if (lens_) {
        const float far_radius = lens_->slabs.back().offset;
        for (int i = 0; i < 4; ++i) {
            view_proj.m[0][i] += (far_radius * lens_->at.x + lens_->jitter.x) * view_proj.m[3][i];
            view_proj.m[1][i] += (far_radius * lens_->at.y + lens_->jitter.y) * view_proj.m[3][i];
        }
    }
    if (params.view_mode != 0 || c.opacity <= 0.0f || !view_rays(view_proj, params.env_rotation_deg, sanitized(params.env_adjust), rays)) {
        return false;
    }
    const auto put = [](float (&out)[3], Vec3 v) {
        out[0] = v.x;
        out[1] = v.y;
        out[2] = v.z;
    };
    put(c.center, rays.center);
    put(c.right, rays.right);
    put(c.down, rays.down);
    c.level = unit(params.background.blur, 0.0f) * env_max_level_;
    const float bright = std::isfinite(params.background.brightness) ? std::max(params.background.brightness, 0.0f) : 1.0f;
    c.scale = params.env_intensity * bright * params.exposure;
    c.size[0] = static_cast<float>(width_);
    c.size[1] = static_cast<float>(height_);
    const EnvAdjust adjust = sanitized(params.env_adjust);
    c.inv_average = env_inv_average_;
    c.contrast = adjust.contrast;
    put(c.tint, adjust.tint);
    c.saturation = adjust.saturation;
    c.colors = adjust.colors() ? 1u : 0u;
    if (const AtmosphereSky* sky = params.background.sky; sky && sky_srv_ && sky_id_ == sky->id()) {
        const AtmosphereSky::Drawing& d = sky->drawing();
        c.sky = 1u;
        c.sun_side[0] = d.sun_side.x;
        c.sun_side[1] = d.sun_side.y;
        put(c.sun, d.sun);
        c.sky_gain = d.gain;
        put(c.disc, d.disc);
        c.disc_radius = d.disc_radius;
        put(c.ground, d.ground);
        put(c.haze, d.haze);
    }
    return true;
}

// 大気の空の表を GPU へ送る (空気・もや・何度も散らばった光を横に並べた 1 枚)。作れなければ環境の画像を描く
void Renderer::ensure_sky(const FrameParams& params) {
    const AtmosphereSky* sky = params.background.opacity > 0.0f ? params.background.sky : nullptr;
    if (!sky || (sky_srv_ && sky_id_ == sky->id())) return;
    sky_srv_.Reset();
    constexpr std::size_t kRows = AtmosphereSky::kRows, kColumns = AtmosphereSky::kColumns;
    std::vector<float> data(kRows * kColumns * 3 * 4);
    for (std::size_t i = 0; i < kRows * kColumns; ++i) {
        const AtmosphereSky::Entry& e = sky->table()[i];
        const Vec3 parts[3] = {e.rayleigh, e.mie, e.multi};
        for (std::size_t k = 0; k < 3; ++k) {
            float* to = &data[(i / kColumns * kColumns * 3 + k * kColumns + i % kColumns) * 4];
            to[0] = parts[k].x;
            to[1] = parts[k].y;
            to[2] = parts[k].z;
        }
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(kColumns * 3);
    td.Height = static_cast<UINT>(kRows);
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA init{data.data(), td.Width * 16u, 0};
    ComPtr<ID3D11Texture2D> tex;
    if (SUCCEEDED(device_->CreateTexture2D(&td, &init, &tex)) && SUCCEEDED(device_->CreateShaderResourceView(tex.Get(), nullptr, &sky_srv_))) {
        sky_id_ = sky->id();
    }
}

// 今の描画先に描いてある絵の下に環境を敷く (深度は見ない・書かない)。シェーダ・定数・画像は、この後で描く物が付け直す
void Renderer::draw_background(ID3D11DeviceContext* ctx, const BackgroundConstants& c) {
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(background_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(background_cb_.Get(), 0);
    ctx->OMSetDepthStencilState(ds_off_.Get(), 0);
    ctx->OMSetBlendState(blend_under_.Get(), nullptr, 0xffffffff);
    ctx->RSSetState(rs_nocull_.Get());
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(background_vs_.Get(), nullptr, 0);
    ctx->PSSetShader(background_ps_.Get(), nullptr, 0);
    ctx->GSSetShader(nullptr, nullptr, 0);
    ctx->HSSetShader(nullptr, nullptr, 0);
    ctx->DSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer* cb = background_cb_.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ID3D11ShaderResourceView* srvs[3] = {env_srv_.Get(), backdrop_srv_ ? backdrop_srv_.Get() : env_mirror_srv_.Get(), sky_srv_.Get()};
    ctx->PSSetShaderResources(0, 3, srvs);
    ID3D11SamplerState* smp[2] = {env_sampler_.Get(), env_mirror_sampler_.Get()};
    ctx->PSSetSamplers(0, 2, smp);
    ctx->Draw(3, 0);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);  // この後の後処理・書き出しは上書き
}

// 被写界深度のテクスチャ (dof_ の並び)。層は段々に縮めた絵 (ミップ) を持つ
enum DofTexture : std::size_t {
    kDofFarColor,
    kDofFarData,
    kDofNearColor,
    kDofNearData,
    kDofFocus,
    kDofFarBlur,
    kDofRest,
    kDofRestWeight,
    kDofTile1,
    kDofTile2,
    kDofNearBlur,
    kDofNearCover,
    kDofTextures
};

bool Renderer::ensure_dof(UINT layer_w, UINT layer_h, UINT tile_w, UINT tile_h, RenderReport& report) {
    if (dof_.size() == kDofTextures && dof_[0].width == layer_w && dof_[0].height == layer_h && dof_[kDofTile1].width == tile_w &&
        dof_[kDofTile1].height == tile_h && dof_sharp_.width == width_ && dof_sharp_.height == height_) {
        return true;
    }
    dof_.clear();
    dof_sharp_ = BloomLevel{};
    struct Format {
        DXGI_FORMAT format;
        bool mips;
    };
    static constexpr DXGI_FORMAT kData = DXGI_FORMAT_R16G16B16A16_FLOAT, kWeights = DXGI_FORMAT_R16G16_FLOAT, kOne = DXGI_FORMAT_R16_FLOAT;
    static constexpr Format kFormats[kDofTextures] = {
        {kColorFormat, true}, {kData, true}, {kColorFormat, true}, {kData, true}, {kColorFormat, false}, {kColorFormat, false},
        {kColorFormat, true}, {kWeights, true}, {kOne, false}, {kOne, false}, {kColorFormat, false}, {kOne, false}};
    HRESULT hr = S_OK;
    for (std::size_t i = 0; i < kDofTextures && SUCCEEDED(hr); ++i) {
        const bool tile = i == kDofTile1 || i == kDofTile2;
        BloomLevel lv;
        hr = create_level(tile ? tile_w : layer_w, tile ? tile_h : layer_h, kFormats[i].format, lv,
                          kFormats[i].mips ? static_cast<UINT>(kDofMips) : 1u);
        dof_.push_back(std::move(lv));
    }
    if (SUCCEEDED(hr)) hr = create_level(width_, height_, kColorFormat, dof_sharp_);
    if (FAILED(hr)) {
        report.error = hr_text(L"被写界深度用テクスチャの作成に失敗", hr);
        dof_.clear();
        dof_sharp_ = BloomLevel{};
        return false;
    }
    report.resources_recreated = true;
    return true;
}

// 被写界深度 (core の apply_depth_of_field と同じ手順)。resolved_ をぼかした画像に置き換える
void Renderer::run_dof(ID3D11DeviceContext* ctx, const FrameParams& params, const DofParams& dp, const DofLensView* view, RenderReport& report) {
    if (!dof_enabled(dp) || !depth_srv_) return;
    const int factor = dof_downsample_factor(ssaa_);
    const int sw = dof_small_size(static_cast<int>(width_), factor), sh = dof_small_size(static_cast<int>(height_), factor);
    const UINT lw = static_cast<UINT>(dof_layer_size(sw)), lh = static_cast<UINT>(dof_layer_size(sh));
    const UINT tw = static_cast<UINT>((sw + kDofTile - 1) / kDofTile), th = static_cast<UINT>((sh + kDofTile - 1) / kDofTile);
    if (!ensure_dof(lw, lh, tw, th, report)) return;
    const int ms = msaa_ > 1 ? 1 : 0;
    DofConstants c{};
    c.full_size[0] = static_cast<float>(width_);
    c.full_size[1] = static_cast<float>(height_);
    c.small_size[0] = c.full_size[0] / static_cast<float>(factor);
    c.small_size[1] = c.full_size[1] / static_cast<float>(factor);
    c.layer_size[0] = static_cast<float>(lw);
    c.layer_size[1] = static_cast<float>(lh);
    c.near_z = params.proj_near;
    c.far_z = params.proj_far;
    c.focus_z = params.dof_focus_z;
    c.blur = dp.blur;
    c.focus_range = dp.focus_range;
    c.falloff = dp.falloff;
    c.lens = dp.lens;
    c.near_scale = dp.near_scale;
    c.limit = dp.limit;
    c.empty_radius = dof_empty_radius(params.dof_focus_z, dp);
    c.rim = view ? 0.0f : std::clamp(dp.shape.rim, -1.0f, 1.0f);
    c.max_rings = std::clamp(dp.rings, 2, kDofMaxRings);
    c.sharp = dp.sharp;
    c.soft = dp.soft;
    c.max_alpha = dp.max_alpha;
    c.favor_small = dp.favor_small ? 1u : 0u;
    c.to_small = static_cast<float>(ssaa_) / static_cast<float>(factor);
    c.factor = static_cast<std::uint32_t>(factor);
    c.span = static_cast<std::int32_t>(std::ceil((dof_max_radius(dp) * c.to_small + 1.0f) / static_cast<float>(kDofTile))) + 1;
    BackgroundConstants unused;
    c.backdrop = background_constants(params, unused) ? 1u : 0u;
    auto upload = [&](float dx, float dy) {
        c.dir[0] = dx;
        c.dir[1] = dy;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(dof_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
        std::memcpy(mapped.pData, &c, sizeof(c));
        ctx->Unmap(dof_cb_.Get(), 0);
        return true;
    };
    if (!upload(1.0f, 0.0f)) return;
    {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(dof_kernel_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
        float* out = static_cast<float*>(mapped.pData);
        for (const DofPoint& k : view ? view->points : dof_shape_points(dp.shape)) {
            const float v[4] = {k.x, k.y, k.weight, 0.0f};
            std::memcpy(out, v, sizeof(v));
            out += 4;
        }
        ctx->Unmap(dof_kernel_cb_.Get(), 0);
    }

    // 元の画像をコピー (読みながら resolved_ へ書くため)
    ctx->CopyResource(dof_sharp_.tex.Get(), resolved_.Get());

    begin_glow_passes(ctx);
    ID3D11Buffer* cbs[2] = {dof_cb_.Get(), dof_kernel_cb_.Get()};
    ctx->PSSetConstantBuffers(0, 2, cbs);
    // 読む絵 (dof.hlsl の t0〜t12) と書く絵を付けて 1 回描く。使わない所は空にする (書く絵を同時に読まないように)
    constexpr UINT kSlots = 13;
    struct Input {
        UINT slot;
        ID3D11ShaderResourceView* srv;
    };
    const auto srv = [&](DofTexture t) { return dof_[t].srv.Get(); };
    const auto rtv = [&](DofTexture t) { return dof_[t].rtv.Get(); };
    auto pass = [&](ID3D11PixelShader* ps, std::initializer_list<ID3D11RenderTargetView*> targets, UINT w, UINT h,
                    std::initializer_list<Input> inputs) {
        ID3D11ShaderResourceView* srvs[kSlots] = {};
        ctx->PSSetShaderResources(0, kSlots, srvs);
        ctx->OMSetRenderTargets(static_cast<UINT>(targets.size()), targets.begin(), nullptr);
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
        ctx->RSSetViewports(1, &vp);
        for (const Input& in : inputs) srvs[in.slot] = in.srv;
        ctx->PSSetShaderResources(0, kSlots, srvs);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->Draw(3, 0);
    };
    const auto make_mips = [&](std::initializer_list<DofTexture> textures) {
        ID3D11RenderTargetView* none[5] = {};
        ctx->OMSetRenderTargets(5, none, nullptr);
        for (const DofTexture t : textures) ctx->GenerateMips(srv(t));
    };
    pass(dof_split_ps_[ms].Get(), {rtv(kDofFarColor), rtv(kDofFarData), rtv(kDofNearColor), rtv(kDofNearData), rtv(kDofFocus)}, lw, lh,
         {{0, dof_sharp_.srv.Get()}, {1, depth_srv_.Get()}});
    make_mips({kDofFarColor, kDofFarData, kDofNearColor, kDofNearData});
    pass(dof_far_ps_.Get(), {rtv(kDofFarBlur), rtv(kDofRest), rtv(kDofRestWeight)}, lw, lh,
         {{2, srv(kDofFarColor)}, {3, srv(kDofFarData)}, {5, srv(kDofNearData)}, {6, srv(kDofFocus)}});
    make_mips({kDofRest, kDofRestWeight});
    pass(dof_tile_ps_.Get(), {rtv(kDofTile1)}, tw, th, {{5, srv(kDofNearData)}});
    pass(dof_spread_ps_.Get(), {rtv(kDofTile2)}, tw, th, {{10, srv(kDofTile1)}});
    if (upload(0.0f, 1.0f)) {
        pass(dof_spread_ps_.Get(), {rtv(kDofTile1)}, tw, th, {{10, srv(kDofTile2)}});
        pass(dof_near_ps_.Get(), {rtv(kDofNearBlur), rtv(kDofNearCover)}, lw, lh,
             {{4, srv(kDofNearColor)}, {5, srv(kDofNearData)}, {10, srv(kDofTile1)}});
        pass(dof_apply_ps_[ms].Get(), {resolved_rtv_.Get()}, width_, height_,
             {{0, dof_sharp_.srv.Get()}, {1, depth_srv_.Get()}, {7, srv(kDofFarBlur)}, {8, srv(kDofRest)}, {9, srv(kDofRestWeight)},
              {11, srv(kDofNearBlur)}, {12, srv(kDofNearCover)}});
    }
    ID3D11ShaderResourceView* none[kSlots] = {};
    ctx->PSSetShaderResources(0, kSlots, none);
    end_glow_passes(ctx);
}

HRESULT Renderer::create_level(UINT w, UINT h, DXGI_FORMAT format, BloomLevel& lv, UINT mips, UINT bind) {
    lv = BloomLevel{};
    lv.width = w;
    lv.height = h;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = mips;
    td.ArraySize = 1;
    td.Format = format;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | bind;
    td.MiscFlags = mips > 1 ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
    HRESULT hr = device_->CreateTexture2D(&td, nullptr, &lv.tex);
    if (SUCCEEDED(hr)) hr = device_->CreateRenderTargetView(lv.tex.Get(), nullptr, &lv.rtv);
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(lv.tex.Get(), nullptr, &lv.srv);
    return hr;
}

bool Renderer::ensure_ao(RenderReport& report) {
    if (ao_.size() == 2 && ao_[0].width == width_ && ao_[0].height == height_) return true;
    ao_.clear();
    for (int i = 0; i < 2; ++i) {
        BloomLevel lv;
        const HRESULT hr = create_level(width_, height_, kColorFormat, lv);
        if (FAILED(hr)) {
            report.error = hr_text(L"AO 用テクスチャの作成に失敗", hr);
            ao_.clear();
            return false;
        }
        ao_.push_back(std::move(lv));
    }
    report.resources_recreated = true;
    return true;
}

// すき間の陰り (core の compute_ao_raw → blur_ao → ao_factor と同じ)。target の色に掛ける
void Renderer::run_ao(ID3D11DeviceContext* ctx, const FrameParams& params, ID3D11RenderTargetView* target, RenderReport& report) {
    const AoParams& ap = params.ao;
    if (!(ap.strength > 0.0f) || !(ap.radius > 0.0f) || !(params.proj_focal_px > 0.0f) || !depth_srv_) return;
    if (!ensure_ao(report)) return;
    const int ms = msaa_ > 1 ? 1 : 0;
    AoConstants c{};
    c.size[0] = static_cast<float>(width_);
    c.size[1] = static_cast<float>(height_);
    c.focal = params.proj_focal_px;
    c.near_z = params.proj_near;
    c.far_z = params.proj_far;
    c.radius = ap.radius;
    c.bias = ao_bias(ap);
    c.strength = std::clamp(ap.strength, 0.0f, 1.0f);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(ao_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(ao_cb_.Get(), 0);

    begin_glow_passes(ctx);  // 全画面三角形の状態 (頂点シェーダは同じ全画面三角形)
    ID3D11Buffer* cb = ao_cb_.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    auto pass = [&](ID3D11PixelShader* ps, ID3D11ShaderResourceView* t1, ID3D11RenderTargetView* rtv, ID3D11BlendState* blend) {
        ID3D11ShaderResourceView* none[2] = {nullptr, nullptr};
        ctx->PSSetShaderResources(0, 2, none);
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->OMSetBlendState(blend, nullptr, 0xffffffff);
        ID3D11ShaderResourceView* srvs[2] = {depth_srv_.Get(), t1};
        ctx->PSSetShaderResources(0, 2, srvs);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->Draw(3, 0);
    };
    pass(ao_ps_[ms].Get(), nullptr, ao_[0].rtv.Get(), nullptr);
    pass(ao_blur_ps_[ms].Get(), ao_[0].srv.Get(), ao_[1].rtv.Get(), nullptr);
    if (fog_ready_) {  // 霧 (M2-54) が足した光は暗くしない
        bind_fog(ctx);
        pass(fog_ao_ps_[ms].Get(), ao_[1].srv.Get(), target, blend_fog_ao_.Get());
        unbind_fog(ctx);
    } else {
        pass(ao_apply_ps_.Get(), ao_[1].srv.Get(), target, blend_multiply_.Get());
    }
    end_glow_passes(ctx);
}

bool Renderer::ensure_glint(RenderReport& report) {
    const UINT w = static_cast<UINT>(bloom_level_size(static_cast<int>(width_), 0));
    const UINT h = static_cast<UINT>(bloom_level_size(static_cast<int>(height_), 0));
    if (glint_.size() == kGlintTextures && glint_[0].width == w && glint_[0].height == h) return true;
    glint_.clear();
    for (size_t i = 0; i < kGlintTextures; ++i) {
        BloomLevel lv;
        const HRESULT hr = create_level(w, h, kColorFormat, lv);
        if (FAILED(hr)) {
            report.error = hr_text(L"グリント用テクスチャの作成に失敗", hr);
            glint_.clear();
            return false;
        }
        glint_.push_back(std::move(lv));
    }
    report.resources_recreated = true;
    return true;
}

// グリント (core の compute_glint と同じ手順)。筋 (1/2 の大きさ) の SRV を返す。失敗・なしなら null
ID3D11ShaderResourceView* Renderer::run_glint(ID3D11DeviceContext* ctx, const FrameParams& params, RenderReport& report) {
    const GlintParams& gp = params.glint;
    if (!(gp.intensity > 0.0f)) return nullptr;
    if (!ensure_glint(report)) return nullptr;
    BloomLevel& bright = glint_[0];
    BloomLevel& rowmax = glint_[1];
    BloomLevel& source = glint_[2];
    BloomLevel& ping = glint_[3];
    BloomLevel& pong = glint_[4];
    BloomLevel& accum = glint_[5];
    const float a = glint_attenuation(gp, static_cast<int>(bright.height));
    const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    ctx->ClearRenderTargetView(accum.rtv.Get(), clear);
    if (a <= 0.0f) return accum.srv.Get();

    begin_glow_passes(ctx);
    GlowConstants c{};
    c.threshold = gp.threshold;
    c.knee = gp.knee;
    c.glint_radius = glint_spacing_radius(gp, static_cast<int>(bright.height));
    // 1. 明るい所を抜き出し、2. まわりで一番明るい点だけ残す
    glow_pass(ctx, glint_bright_ps_.Get(), resolved_srv_.Get(), nullptr, width_, height_, bright, c, nullptr);
    const BloomLevel* src = &bright;
    if (c.glint_radius > 0) {
        glow_pass(ctx, glint_rowmax_ps_.Get(), bright.srv.Get(), nullptr, bright.width, bright.height, rowmax, c, nullptr);
        glow_pass(ctx, glint_select_ps_.Get(), rowmax.srv.Get(), bright.srv.Get(), bright.width, bright.height, source, c,
                  nullptr);
        src = &source;
    }
    // 3. 向きごとに筋を伸ばして accum に足す
    const int rays = std::clamp(gp.rays, 1, kMaxGlintRays);
    for (int k = 0; k < rays; ++k) {
        const Vec2f d = glint_ray_direction(gp, k);
        c.streak_dir[0] = d.x;
        c.streak_dir[1] = d.y;
        c.streak_atten = a;
        const BloomLevel* in = src;
        int step = 1;
        for (int p = 0; p < kGlintPasses; ++p) {
            const bool last = p == kGlintPasses - 1;
            c.streak_step = static_cast<float>(step);
            c.streak_gain = last ? (1.0f - a) : 1.0f;
            const BloomLevel& out = last ? accum : (in == &ping ? pong : ping);
            glow_pass(ctx, glint_streak_ps_.Get(), in->srv.Get(), nullptr, in->width, in->height, out, c,
                      last ? blend_additive_.Get() : nullptr);
            in = &out;
            step *= 4;
        }
    }
    end_glow_passes(ctx);
    return accum.srv.Get();
}

bool Renderer::ensure_texture_shaders(RenderReport& report) {
    if (scene_tex_ps_ && shadow_mask_vs_ && shadow_mask_ps_) return true;
    const std::shared_ptr<const TextureBlobs> b = texture_blobs_future().get();
    if (!b->error.empty()) {
        report.error = b->error;
        return false;
    }
    HRESULT hr = device_->CreatePixelShader(b->scene_ps->GetBufferPointer(), b->scene_ps->GetBufferSize(), nullptr, &scene_tex_ps_);
    if (SUCCEEDED(hr))
        hr = device_->CreateVertexShader(b->shadow_vs->GetBufferPointer(), b->shadow_vs->GetBufferSize(), nullptr, &shadow_mask_vs_);
    if (SUCCEEDED(hr))
        hr = device_->CreatePixelShader(b->shadow_ps->GetBufferPointer(), b->shadow_ps->GetBufferSize(), nullptr, &shadow_mask_ps_);
    if (FAILED(hr)) {
        report.error = hr_text(L"画像を読むシェーダの作成に失敗", hr);
        return false;
    }
    return true;
}

bool Renderer::ensure_style_shader(RenderReport& report) {
    if (scene_style_ps_) return true;
    const std::shared_ptr<const StyleBlobs> b = style_blobs_future().get();
    if (!b->error.empty()) {
        report.error = b->error;
        return false;
    }
    const HRESULT hr =
        device_->CreatePixelShader(b->scene_ps->GetBufferPointer(), b->scene_ps->GetBufferSize(), nullptr, &scene_style_ps_);
    if (FAILED(hr)) report.error = hr_text(L"シェーダーの種類を描くシェーダの作成に失敗", hr);
    return SUCCEEDED(hr);
}

bool Renderer::prepare_textures(const std::vector<ItemPlan>& plans, const FrameParams& params, RenderReport& report) {
    texture_sets_.clear();
    bound_textures_ = 0;
    // 描く範囲が使う組
    std::vector<std::uint32_t> sets;
    const auto use = [&](std::uint32_t set) {
        if (set != 0 && set <= params.textures.size() && std::find(sets.begin(), sets.end(), set) == sets.end()) sets.push_back(set);
    };
    for (const ItemPlan& plan : plans) {
        for (const DrawSegment& seg : plan.segments) use(seg.state.textures);
        if (plan.letters_by_slot) {
            for (const SegmentState& st : plan.states) use(st.textures);
        }
    }
    // 背景に描く景色 (M2-20)
    backdrop_srv_.Reset();
    BackgroundConstants unused;
    const bool backdrop = !params.background.files.empty() && background_constants(params, unused);
    if (sets.empty() && !backdrop && !texture_cache_) return true;
    if (!texture_cache_) texture_cache_ = TextureCache::for_device(device_.Get());

    std::vector<TextureRequest> requests;
    std::vector<std::pair<std::uint32_t, std::size_t>> where;  // (組, スロット)
    for (const std::uint32_t set : sets) {
        const MaterialTextures& m = params.textures[set - 1];
        for (std::size_t k = 0; k < m.maps.size(); ++k) {
            if (!m.maps[k].on) continue;
            requests.push_back({m.files[k].paths, texture_is_color(static_cast<TextureKind>(k)), m.files[k].image});
            where.emplace_back(set, k);
        }
    }
    if (backdrop) requests.push_back({.paths = params.background.files, .backdrop = true});
    // 使う画像が無くても呼ぶ (使わなくなった画像を捨てるため)
    std::vector<TextureResult> results = texture_cache_->get(requests, report.texture_stats);
    if (backdrop) {
        backdrop_srv_ = std::move(results.back().srv);
        if (backdrop_srv_) report.backdrop_width = results.back().width;
        results.pop_back();
    }
    for (std::size_t i = 0; i < results.size(); ++i) {
        const auto [set, k] = where[i];
        if (!results[i].srv) {
            report.texture_errors.push_back({set - 1, static_cast<TextureKind>(k), std::move(results[i].error)});
            continue;
        }
        BoundTextures& b = texture_sets_[set];
        b.srvs[k] = std::move(results[i].srv);
        b.bits |= 1u << k;
        b.average[k] = results[i].average;
        if (static_cast<TextureKind>(k) == TextureKind::Height) {
            const TextureMap& map = params.textures[set - 1].maps[k];
            b.height = height_range(results[i].ranges, map.channel, map.invert);
            b.height_w = results[i].width;
            b.height_h = results[i].height;
        }
        ++report.textures;
    }
    return texture_sets_.empty() || ensure_texture_shaders(report);
}

void Renderer::bind_no_textures(ID3D11DeviceContext* ctx) {
    if (bound_textures_ == kNoTextures) return;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(textures_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memset(mapped.pData, 0, sizeof(TexturesConstants));  // 使っているスロットなし・切り抜きなし
    ctx->Unmap(textures_cb_.Get(), 0);
    ID3D11Buffer* cb = textures_cb_.Get();
    ctx->PSSetConstantBuffers(3, 1, &cb);
    bound_textures_ = kNoTextures;
}

ID3D11PixelShader* Renderer::color_shader(ID3D11DeviceContext* ctx, bool styled, std::uint32_t set, const FrameParams& params) {
    const bool textured = bind_textures(ctx, set, params);
    if (reflecting_) {  // 映り込みを読む版 (画像も種類も描く)
        if (!textured) bind_no_textures(ctx);
        return reflect_draw_ps_.Get();
    }
    if (!styled) return textured ? scene_tex_ps_.Get() : scene_ps_.Get();
    if (!textured) bind_no_textures(ctx);  // 種類も描く版は、画像の無い質感でも画像の設定を読む
    return scene_style_ps_.Get();
}

bool Renderer::bind_textures(ID3D11DeviceContext* ctx, std::uint32_t set, const FrameParams& params) {
    if (set == 0) return false;
    if (set == bound_textures_) return true;
    const auto it = texture_sets_.find(set);
    if (it == texture_sets_.end()) return false;  // 1 枚も読めなかった
    const MaterialTextures& m = params.textures[set - 1];
    TexturesConstants c{};
    ID3D11ShaderResourceView* srvs[kTexSlots] = {};
    ID3D11SamplerState* samplers[kTexSlots] = {};
    for (std::size_t k = 0; k < m.maps.size(); ++k) {
        const TextureMap& map = m.maps[k];
        GpuTexSlot& g = c.slots[k];
        g.u[0] = map.uv.u0;
        g.u[1] = map.uv.u1;
        g.u[2] = map.uv.u2;
        g.v[0] = map.uv.v0;
        g.v[1] = map.uv.v1;
        g.v[2] = map.uv.v2;
        g.strength = map.strength;
        g.mode = (static_cast<std::uint32_t>(map.channel) & 3u) | (map.invert ? 4u : 0u) | (map.relief ? 8u : 0u);
        srvs[k] = it->second.srvs[k].Get();
        samplers[k] = texture_samplers_[std::min<std::size_t>(static_cast<std::size_t>(map.wrap), texture_samplers_.size() - 1)].Get();
    }
    c.bits = it->second.bits;
    c.alpha_mode = static_cast<std::uint32_t>(m.alpha_mode);
    c.opacity = m.opacity;
    c.cutoff = m.alpha_cutoff;
    c.projection = static_cast<std::uint32_t>(m.projection);
    c.height_range[0] = it->second.height.lo;
    c.height_range[1] = it->second.height.hi;
    c.height_size[0] = static_cast<float>(it->second.height_w);
    c.height_size[1] = static_cast<float>(it->second.height_h);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(textures_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(textures_cb_.Get(), 0);
    ID3D11Buffer* cb = textures_cb_.Get();
    ctx->PSSetConstantBuffers(3, 1, &cb);
    ctx->PSSetShaderResources(kTexSrvFirst, kTexSlots, srvs);
    ctx->PSSetSamplers(kTexSamplerFirst, kTexSlots, samplers);
    bound_textures_ = set;
    return true;
}

// 外接直方体を行列で動かした外接直方体
static Bounds transformed(const Mat4& m, const Bounds& b) {
    Bounds out{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    for (int i = 0; i < 8; ++i) {
        const Vec4 p = m * Vec4{(i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z, 1.0f};
        out.min = {std::min(out.min.x, p.x), std::min(out.min.y, p.y), std::min(out.min.z, p.z)};
        out.max = {std::max(out.max.x, p.x), std::max(out.max.y, p.y), std::max(out.max.z, p.z)};
    }
    return out;
}

std::size_t Renderer::draw_translucent(ID3D11DeviceContext* ctx, const DrawItem& item, const MeshBuffer& mb, const ItemPlan& plan,
                                       const FrameParams& params, SceneCopyTracker& copies, RenderReport& report) {
    // 奥から順に並べる (視点からの距離 = クリップ座標の w)
    const Mat4 wvp = params.view_proj * item.world;
    std::vector<std::pair<float, std::size_t>> order;
    order.reserve(item.translucent->size());
    for (std::size_t i = 0; i < item.translucent->size(); ++i) {
        const TranslucentRange& r = (*item.translucent)[i];
        if (r.count == 0 || r.first + r.count > mb.count) continue;
        const Vec4 c = wvp * Vec4{r.center.x, r.center.y, r.center.z, 1.0f};
        order.emplace_back(c.w, i);
    }
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });

    // 文字ごとに: 1) 深度だけ書く 2) 一番手前の面 (深度が同じ所) だけ色を重ねる。
    // 文字の奥の面や重なったベベルが透けて二重に見えないよう、文字全体を 1 枚の板のように薄くする
    const bool by_slot = plan.letters_by_slot && params.view_mode == 0;
    if (by_slot) ctx->IASetIndexBuffer(mb.letters_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
    std::size_t triangles = 0;
    for (const auto& [depth, index] : order) {
        (void)depth;
        const TranslucentRange& r = (*item.translucent)[index];
        // 画像で切り抜く面は、深度も切り抜いて書く
        const auto draw_letter = [&](bool color) {
            if (!by_slot) {
                ctx->PSSetShader(color ? color_shader(ctx, plan.styled, 0, params) : nullptr, nullptr, 0);
                draw(ctx, r.count, r.first, false);
                return;
            }
            for_letter_groups(mb, plan, index, [&](UINT first, UINT count, const SegmentState& state) {
                ctx->RSSetState(state.cull && params.culling ? rs_cull_.Get() : rs_nocull_.Get());
                ID3D11PixelShader* ps = nullptr;
                if (color) {
                    ps = color_shader(ctx, plan.styled, state.textures, params);
                } else if (state.clip && bind_textures(ctx, state.textures, params)) {
                    ps = scene_tex_ps_.Get();
                }
                ctx->PSSetShader(ps, nullptr, 0);
                draw(ctx, count, first, true);
            });
        };
        // 後ろの物を屈折させる文字 (M1-6): 重なる物を描いた後なら写しを取り直す。混ぜた結果をシェーダが出すので上書きする
        if (plan.refract) {
            const Bounds world = item.deform_count > 0 || item.copies ? item.bounds : transformed(item.world, r.bounds);
            if (copies.needs_copy(item_rect(params, world, plan.refract_reach))) copy_scene(ctx, report);
            copies.drawn(item_rect(params, world, 0.0f));
        }
        ctx->OMSetBlendState(blend_no_color_.Get(), nullptr, 0xffffffff);
        ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
        draw_letter(false);
        ctx->OMSetBlendState(plan.refract ? nullptr : blend_premultiplied_.Get(), nullptr, 0xffffffff);
        ctx->OMSetDepthStencilState(ds_equal_.Get(), 0);
        draw_letter(true);
        triangles += r.count / 3 * std::size_t{copies_};
    }
    // 次の DrawItem のために不透明の状態へ戻す
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
    ctx->PSSetShader(scene_ps_.Get(), nullptr, 0);
    return triangles;
}

// 影のスライス (R32 の配列) を用意する。数が増えたときと縦横が変わったときだけ作り直す
bool Renderer::ensure_shadow_maps(int resolution, int count, RenderReport& report) {
    if (shadow_tex_ && resolution == shadow_res_ && count <= shadow_count_) return true;
    shadow_tex_.Reset();
    shadow_srv_.Reset();
    shadow_dsv_.clear();
    shadow_keys_.clear();
    shadow_res_ = shadow_count_ = 0;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = static_cast<UINT>(resolution);
    td.MipLevels = 1;
    td.ArraySize = static_cast<UINT>(count);
    td.Format = DXGI_FORMAT_R32_TYPELESS;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    HRESULT hr = device_->CreateTexture2D(&td, nullptr, &shadow_tex_);
    if (SUCCEEDED(hr)) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = DXGI_FORMAT_R32_FLOAT;
        sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        sv.Texture2DArray.MipLevels = 1;
        sv.Texture2DArray.ArraySize = static_cast<UINT>(count);
        hr = device_->CreateShaderResourceView(shadow_tex_.Get(), &sv, &shadow_srv_);
    }
    for (int i = 0; SUCCEEDED(hr) && i < count; ++i) {
        D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
        dd.Format = kDepthFormat;
        dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
        dd.Texture2DArray.FirstArraySlice = static_cast<UINT>(i);
        dd.Texture2DArray.ArraySize = 1;
        ComPtr<ID3D11DepthStencilView> dsv;
        hr = device_->CreateDepthStencilView(shadow_tex_.Get(), &dd, &dsv);
        shadow_dsv_.push_back(dsv);
    }
    if (FAILED(hr)) {
        report.error = hr_text(L"影のテクスチャの作成に失敗", hr);
        shadow_tex_.Reset();
        shadow_srv_.Reset();
        shadow_dsv_.clear();
        return false;
    }
    shadow_res_ = resolution;
    shadow_count_ = count;
    shadow_keys_.assign(static_cast<std::size_t>(count), {});
    report.resources_recreated = true;
    return true;
}

// 1.5 ライトの影: スライスごとに、そのスライスに写る「影を落とす物」の奥行きだけを描く。
// 写る物の形・場所・変形とライトの行列が前の絵と同じスライスは描き直さない (カメラだけ動く・質感を調整しているとき。M2-24)
void Renderer::draw_shadow_maps(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items,
                                const std::vector<MeshBuffer*>& buffers, const std::vector<ItemPlan>& plans,
                                const FrameParams& params, RenderReport& report) {
    ID3D11ShaderResourceView* no_srv = nullptr;
    ctx->PSSetShaderResources(1, 1, &no_srv);  // 前のフレームで読んでいたものを外す (書き込む前に)
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(shadow_res_), static_cast<float>(shadow_res_), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetState(rs_shadow_.Get());
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
    ctx->IASetInputLayout(layout_.Get());  // 位置だけを読む (余分な要素は使わない)
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(shadow_vs_.Get(), nullptr, 0);
    ctx->PSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer* cb = shadow_pass_cb_.Get();
    ctx->VSSetConstantBuffers(0, 1, &cb);
    struct Caster {
        std::size_t index;
        ShadowPassConstants constants;
    };
    std::vector<Caster> casters;
    std::vector<unsigned char> key;
    const auto add_key = [&key](const auto& value) {
        const auto* bytes = reinterpret_cast<const unsigned char*>(&value);
        key.insert(key.end(), bytes, bytes + sizeof(value));
    };
    const int count = std::min(static_cast<int>(params.shadow_slices.size()), kMaxShadowSlices);
    for (int si = 0; si < count; ++si) {
        const SceneShadowSlice& slice = params.shadow_slices[static_cast<std::size_t>(si)];
        if (slice.empty) continue;  // 調べない (シェーダは影なしにする)
        casters.clear();
        key.clear();
        add_key(slice.view_proj);
        bool reusable = true;
        for (std::size_t i = 0; i < items.size(); ++i) {
            const DrawItem& item = items[i];
            const MeshBuffer* mb = buffers[i];
            if (!mb || ((item.shadow_slices >> si) & 1u) == 0) continue;
            const ItemPlan& plan = plans[i];
            if (plan.any_hidden && plan.segments.empty() && plan.limit == (mb->ib ? mb->index_count : mb->count)) continue;
            // 見えない範囲・画像で切り抜く範囲がある物は、質感と画像で影の形が変わるので使い回さない
            if (plan.any_hidden || plan.any_clip) reusable = false;
            Caster& c = casters.emplace_back(Caster{i, {}});
            ShadowPassConstants& sc = c.constants;
            copy_matrix(sc.slice_world_view_proj, slice.view_proj * item.world);
            put_deforms(item, sc.deforms, sc.deform_count, sc.deform_eps);
            put_deform_space(item, sc.deform_space, sc.deform_in_group);
            sc.proj_inv_planar = item.projection.inv_planar;
            sc.proj_inv_box = item.projection.inv_box;
            sc.proj_center[0] = item.projection.center.x;
            sc.proj_center[1] = item.projection.center.y;
            sc.proj_center[2] = item.projection.center.z;
            sc.copy_count = item.copies ? static_cast<std::uint32_t>(item.copies->items.size()) : 0u;
            add_key(mb->serial);
            add_key(sc);
            add_key(item.copies ? item.copies->serial : std::uint64_t{0});
        }
        std::vector<unsigned char>& drawn = shadow_keys_[static_cast<std::size_t>(si)];
        if (reusable && key == drawn) {
            ++report.shadow_reused;
            continue;
        }
        drawn = reusable ? key : std::vector<unsigned char>{};
        ID3D11RenderTargetView* no_rtv = nullptr;
        ctx->OMSetRenderTargets(1, &no_rtv, shadow_dsv_[static_cast<std::size_t>(si)].Get());
        ctx->ClearDepthStencilView(shadow_dsv_[static_cast<std::size_t>(si)].Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
        ++report.shadow_slices;
        for (const Caster& c : casters) {
            const MeshBuffer* mb = buffers[c.index];
            const ItemPlan& plan = plans[c.index];
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(ctx->Map(shadow_pass_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                drawn.clear();
                continue;
            }
            std::memcpy(mapped.pData, &c.constants, sizeof(c.constants));
            ctx->Unmap(shadow_pass_cb_.Get(), 0);
            bind_copies(ctx, items[c.index], slice.view_proj * items[c.index].world);
            if (!plan.any_hidden && !plan.any_clip) {
                const UINT n = draw_mesh(ctx, *mb, std::numeric_limits<UINT>::max());  // 半透明の文字も影を落とす (薄くはしない)
                report.shadow_triangles += n / 3 * std::size_t{copies_};
                continue;
            }
            // 切り抜きで見えない範囲 (M1-2) は影も落とさない。画像で切り抜く範囲 (M1-5) は画像を読んで影も切り抜く
            const auto set_mask = [&](const SegmentState& state) {
                const bool mask = state.clip && bind_textures(ctx, state.textures, params);
                ctx->VSSetShader(mask ? shadow_mask_vs_.Get() : shadow_vs_.Get(), nullptr, 0);
                ctx->PSSetShader(mask ? shadow_mask_ps_.Get() : nullptr, nullptr, 0);
            };
            ctx->PSSetConstantBuffers(0, 1, &cb);
            bind_mesh(ctx, *mb);
            for (const DrawSegment& seg : plan.segments) {
                set_mask(seg.state);
                draw_segment(ctx, *mb, seg);
                report.shadow_triangles += seg.count / 3 * std::size_t{copies_};
            }
            const UINT total = mb->ib ? mb->index_count : mb->count;
            if (plan.limit < total) {  // 半透明の文字
                if (plan.letters_by_slot) {
                    ctx->IASetIndexBuffer(mb->letters_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                    for (std::size_t k = 0; k < mb->letters_start.size(); ++k) {
                        for_letter_groups(*mb, plan, k, [&](UINT first, UINT n, const SegmentState& state) {
                            set_mask(state);
                            draw(ctx, n, first, true);
                        });
                    }
                } else {
                    set_mask(SegmentState{});
                    draw(ctx, total - plan.limit, plan.limit, false);
                }
                report.shadow_triangles += (total - plan.limit) / 3 * std::size_t{copies_};
            }
            set_mask(SegmentState{});
        }
    }
    copies_ = 1;
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
}

bool Renderer::draw_scene(ID3D11DeviceContext* ctx, ID3D11Texture2D* target, const std::vector<DrawItem>& items,
                          const FrameParams& params, RenderReport& report) {
    // 書き込み先 (本体の object 画像) の RTV。SDK サンプル case 3 と同じく、画像の Format のまま作る
    D3D11_RENDER_TARGET_VIEW_DESC rtv_desc{};
    rtv_desc.Format = report.target_desc.Format;
    rtv_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11RenderTargetView> target_rtv;
    HRESULT hr = device_->CreateRenderTargetView(target, &rtv_desc, &target_rtv);
    if (FAILED(hr)) {
        report.error = hr_text(L"object 画像の RTV を作れません", hr);
        return false;
    }

    const bool measure = params.measure_gpu;
    if (measure) {
        ctx->Begin(q_disjoint_.Get());
        ctx->End(q_begin_.Get());
    }

    caustics_ready_ = caustics_tried_ = fog_ready_ = volumes_ready_ = motes_ready_ = false;
    // 0. 頂点バッファと、質感ごとの描く範囲 (M1-2。影と色の両方で使う)
    std::vector<MeshBuffer*> buffers(items.size(), nullptr);
    std::vector<ItemPlan> plans(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (!items[i].vertices) continue;
        buffers[i] = vertex_buffer(items[i], report);
        if (buffers[i]) plans[i] = plan_item(items[i], *buffers[i], params);
    }
    if (!prepare_textures(plans, params, report)) return false;  // 質感の画像 (M1-5)
    const bool rays = ray_traced(params);
    if (rays && !prepare_rays(ctx, items, plans, params, buffers, report)) {
        // 光線で調べる形を GPU に置けない (メモリ不足など): 今までの描き方で描く
        if (measure) {
            ctx->End(q_end_.Get());
            ctx->End(q_disjoint_.Get());
        }
        FrameParams plain = params;
        plain.ray_passes = 0;
        return ensure_targets(width_, height_, plain.msaa, report) && draw_scene(ctx, target, items, plain, report);
    }
    bool ray_scene_ready = false;  // 光線で調べる形は、クリスタルと映り込みで同じものを使う
    const auto rays_ready = [&] { return ray_scene_ready || (ray_scene_ready = prepare_rays(ctx, items, plans, params, buffers, report)); };
    // クリスタルの中を通る光 (M2-35)。使えない・まだ使えないときは、表面だけから計算する (M1-6)
    if (traces_crystals(params) && std::any_of(plans.begin(), plans.end(), [](const ItemPlan& p) { return p.refract; }) &&
        (!ensure_crystal(params, report) || !rays_ready())) {
        if (report.crystal_error.empty()) report.crystal_error = std::exchange(report.ray_error, {});
        if (measure) {
            ctx->End(q_end_.Get());
            ctx->End(q_disjoint_.Get());
        }
        FrameParams plain = params;
        plain.crystal = kCrystalOff;
        return draw_scene(ctx, target, items, plain, report);
    }
    // 映り込み (M2-39)。使えない・まだ使えないときは、環境だけが映る今までの描き方で描く
    const bool reflections = std::any_of(plans.begin(), plans.end(), [](const ItemPlan& p) { return p.reflect; });
    if (reflections && (!ensure_reflection(params, report) || !ensure_scene_copy(report) || !rays_ready())) {
        if (report.reflection_error.empty()) report.reflection_error = std::exchange(report.ray_error, {});
        if (measure) {
            ctx->End(q_end_.Get());
            ctx->End(q_disjoint_.Get());
        }
        FrameParams plain = params;
        plain.reflection = kReflectionOff;
        return draw_scene(ctx, target, items, plain, report);
    }
    if (!rays && std::any_of(plans.begin(), plans.end(), [](const ItemPlan& p) { return p.any_styled; }) && !ensure_style_shader(report)) return false;
    // 後ろの物を屈折させる質感 (M1-6) があるときだけ、描いている途中の絵の写しを使う
    const bool refraction = std::any_of(plans.begin(), plans.end(), [](const ItemPlan& p) { return p.refract; });
    if (refraction && !ensure_scene_copy(report)) return false;

    // 霧 (M2-54)。使えない・まだ使えないときは、霧なしで描く
    const bool fog = draws_fog(params) && ensure_fog(params, report);
    // 煙・雲 (M2-55) も同じ
    const bool volumes = draws_volumes(params) && ensure_volumes(params, report);
    // 空気中の浮遊物 (M2-56) も同じ
    const bool motes = draws_motes(params) && ensure_motes(params, report);
    const bool in_air = fog || volumes || motes;

    // 1. ライトの影のスライス (S4-6)。影を受ける物か霧・煙・雲・浮遊物があり、影を落とすライトがあるときだけ
    const int slice_count = std::min(static_cast<int>(params.shadow_slices.size()), kMaxShadowSlices);
    const bool shadows = slice_count > 0 && (in_air || std::any_of(items.begin(), items.end(), [](const DrawItem& it) {
        return it.receive_shadows || it.shadow_only;
    }));
    if (shadows && (!rays || in_air)) {  // レイトレーシングは影も光線で調べる (霧・煙・雲・浮遊物に落ちる影は同じ絵を使う)
        const int res = std::clamp(params.shadow_resolution, 256, 4096);
        if (!ensure_shadow_maps(res, slice_count, report)) return false;
        draw_shadow_maps(ctx, items, buffers, plans, params, report);
    }
    {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(ctx->Map(shadows_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            auto* sc = static_cast<ShadowsConstants*>(mapped.pData);
            std::memset(sc, 0, sizeof(ShadowsConstants));
            for (int i = 0; shadows && i < slice_count; ++i) {
                const SceneShadowSlice& sl = params.shadow_slices[static_cast<std::size_t>(i)];
                GpuShadowSlice& g = sc->slices[i];
                copy_matrix(g.mat, sl.view_proj);
                g.near_z = sl.near_z;
                g.far_z = sl.far_z;
                g.scale = sl.scale;
                g.flags = (sl.ortho ? 1u : 0u) | (sl.empty ? 2u : 0u);
            }
            sc->info[0] = static_cast<float>(shadow_res_ > 0 ? shadow_res_ : 1);
            sc->info[1] = 1.0f / sc->info[0];
            ctx->Unmap(shadows_cb_.Get(), 0);
        }
    }
    if (fog) build_fog(ctx, params, shadows, report);
    if (volumes) build_volumes(ctx, params, shadows, report);
    if (motes) build_motes(ctx, params, shadows, report);

    // 2. メッシュを描いて HDR の絵 (resolved_) を作る。被写界深度の高品質なら、レンズの位置をずらした何十枚もの平均。
    // レイトレーシングも、光線の向きを変えた何十枚もの平均
    if (rays || (params.dof_views > 1 && dof_max_radius(params.dof) >= 1.0f)) {
        if (!ensure_lens(report)) return false;
        draw_lens_views(ctx, items, params, buffers, plans, shadows, refraction, report);
    } else {
        draw_view(ctx, items, params, buffers, plans, shadows, refraction, params.dof, nullptr, report);
    }
    texture_sets_.clear();

    // 3. ブルーム・グリント (HDR のまま)
    ID3D11ShaderResourceView* bloom_srv = run_bloom(ctx, params, report);
    ID3D11ShaderResourceView* glint_srv = run_glint(ctx, params, report);

    // 4. トーンマップして object 画像へ書き込む (乗算済みα)
    ID3D11RenderTargetView* out_rtv = target_rtv.Get();
    ctx->OMSetRenderTargets(1, &out_rtv, nullptr);
    ctx->OMSetDepthStencilState(ds_off_.Get(), 0);
    ctx->RSSetState(rs_post_.Get());
    ctx->IASetInputLayout(nullptr);
    ID3D11Buffer* no_vb = nullptr;
    const UINT zero = 0;
    ctx->IASetVertexBuffers(0, 1, &no_vb, &zero, &zero);
    ctx->VSSetShader(post_vs_.Get(), nullptr, 0);
    ctx->PSSetShader(post_ps_.Get(), nullptr, 0);
    const D3D11_VIEWPORT post_vp{0.0f, 0.0f, static_cast<float>(report.target_desc.Width),
                                 static_cast<float>(report.target_desc.Height), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &post_vp);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(ctx->Map(post_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        const PostConstants pc{params.tonemap ? 1u : 0u,
                               params.output_srgb ? 1u : 0u,
                               bloom_srv ? params.bloom.intensity : 0.0f,
                               glint_srv ? params.glint.intensity : 0.0f,
                               {static_cast<float>(width_), static_cast<float>(height_)},
                               static_cast<std::uint32_t>(ssaa_),
                               0.0f};
        std::memcpy(mapped.pData, &pc, sizeof(pc));
        ctx->Unmap(post_cb_.Get(), 0);
    }
    ID3D11Buffer* cb = post_cb_.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ID3D11ShaderResourceView* srvs[3] = {resolved_srv_.Get(), bloom_srv, glint_srv};
    ctx->PSSetShaderResources(0, 3, srvs);
    ID3D11SamplerState* post_smp[1] = {linear_clamp_.Get()};
    ctx->PSSetSamplers(0, 1, post_smp);
    ctx->Draw(3, 0);

    // 自前のリソースを外しておく (本体の画像を参照し続けないため)
    ID3D11ShaderResourceView* no_srv[3] = {nullptr, nullptr, nullptr};
    ctx->PSSetShaderResources(0, 3, no_srv);
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);

    if (measure) {
        ctx->End(q_end_.Get());
        ctx->End(q_disjoint_.Get());
    }
    return true;
}

// ライトを定数に写す
static void put_lights(SceneConstants& c, const FrameParams& params, bool shadows) {
    const int slice_count = std::min(static_cast<int>(params.shadow_slices.size()), kMaxShadowSlices);
    c.light_count = static_cast<std::uint32_t>(std::min<std::size_t>(params.lights.size(), kMaxSceneLights));
    for (std::uint32_t li = 0; li < c.light_count; ++li) {
        c.lights[li] = to_gpu(params.lights[li]);
        if (!shadows || c.lights[li].shadow_first >= slice_count) c.lights[li].shadow_first = -1;
        if (params.lights[li].profile >= static_cast<int>(params.light_profiles.size())) c.lights[li].flags &= 0xffffu;
    }
}

// 物を奥行きと一緒に描く (不透明 → 透けて見える物の順。環境を背景に敷く)
void Renderer::draw_items(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const FrameParams& params,
                          const std::vector<MeshBuffer*>& buffers, const std::vector<ItemPlan>& plans, bool shadows, bool refraction,
                          RenderReport& report) {
    SceneCopyTracker copies;
    const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (ray_) {
        // レイトレーシング (M2-34): 色の代わりに、最初に見える面を 8 枚の絵に書く。αが 0 の所は何も無い (ほかの 7 枚は読まない)
        ID3D11RenderTargetView* targets[kRayTargets];
        for (std::size_t i = 0; i < kRayTargets; ++i) targets[i] = ray_targets_[i].rtv.Get();
        if (ray_->band == 0) {
            ctx->ClearRenderTargetView(targets[0], clear);
            ctx->ClearDepthStencilView(dsv_.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
            if (ray_->hide) {  // 粒が消えた画素は、奥行きを一番手前にしておくと何も描かれず、光線も出ない (αが 0 のまま)
                begin_glow_passes(ctx);
                ctx->OMSetRenderTargets(0, nullptr, dsv_.Get());
                ctx->OMSetDepthStencilState(ds_ray_hide_.Get(), 0);
                const D3D11_VIEWPORT whole{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
                ctx->RSSetViewports(1, &whole);
                ctx->PSSetShaderResources(2, 1, &ray_->hide);
                ctx->PSSetShader(ray_hide_ps_.Get(), nullptr, 0);
                if (ray_->hidden) ctx->Begin(ray_->hidden);
                ctx->Draw(3, 0);
                if (ray_->hidden) ctx->End(ray_->hidden);
            }
        }
        ctx->OMSetRenderTargets(static_cast<UINT>(kRayTargets), targets, dsv_.Get());
        const LONG top = static_cast<LONG>(height_) * ray_->band / ray_->bands, bottom = static_cast<LONG>(height_) * (ray_->band + 1) / ray_->bands;
        const D3D11_RECT band{0, top, static_cast<LONG>(width_), bottom};
        ctx->RSSetScissorRects(1, &band);
    } else {
        // MSAA + 深度で描く (HDR, R16G16B16A16_FLOAT)
        ID3D11RenderTargetView* scene_rtv = msaa_ > 1 ? color_ms_rtv_.Get() : resolved_rtv_.Get();
        ctx->ClearRenderTargetView(scene_rtv, clear);
        ctx->ClearDepthStencilView(dsv_.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
        ctx->OMSetRenderTargets(1, &scene_rtv, dsv_.Get());
    }
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    ID3D11RasterizerState* rs_nocull = ray_ ? rs_ray_nocull_.Get() : rs_nocull_.Get();
    ID3D11RasterizerState* rs_default = !params.culling ? rs_nocull : ray_ ? rs_ray_cull_.Get() : rs_cull_.Get();
    // 物を描く状態 (背景を敷いた後にも付け直す)
    ID3D11ShaderResourceView* scene_srvs[4] = {env_srv_.Get(), shadows && !ray_ ? shadow_srv_.Get() : nullptr,
                                               refraction ? copy_srv_.Get() : nullptr, env_mirror_srv_.Get()};
    const auto bind_scene = [&] {
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
        ctx->RSSetState(rs_default);
        ctx->IASetInputLayout(lens_ ? lens_layout_.Get() : layout_.Get());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(lens_ ? lens_vs_.Get() : scene_vs_.Get(), nullptr, 0);
        ctx->PSSetShader(ray_ ? ray_surface_ps_.Get() : scene_ps_.Get(), nullptr, 0);
        ctx->GSSetShader(nullptr, nullptr, 0);
        ctx->HSSetShader(nullptr, nullptr, 0);
        ctx->DSSetShader(nullptr, nullptr, 0);
        ID3D11Buffer* cb = scene_cb_.Get();
        ctx->VSSetConstantBuffers(0, 1, &cb);
        if (lens_) {
            ID3D11Buffer* lens_cb = lens_cb_.Get();
            ctx->VSSetConstantBuffers(kLensCb, 1, &lens_cb);
        }
        ctx->PSSetConstantBuffers(0, 1, &cb);
        ID3D11Buffer* shadows_cb = shadows_cb_.Get();
        ctx->PSSetConstantBuffers(1, 1, &shadows_cb);
        ctx->PSSetShaderResources(0, 4, scene_srvs);
        ID3D11SamplerState* scene_smp[3] = {env_sampler_.Get(), shadow_cmp_.Get(), point_clamp_.Get()};
        ctx->PSSetSamplers(0, 3, scene_smp);
        ID3D11SamplerState* mirror_smp = env_mirror_sampler_.Get();
        ctx->PSSetSamplers(kMirrorSampler, 1, &mirror_smp);
        ID3D11ShaderResourceView* profiles = params.light_profiles.empty() ? nullptr : profile_srv_.Get();
        ctx->PSSetShaderResources(kProfileSrv, 1, &profiles);
        ID3D11Buffer* caustics_cb = caustics_ready_ ? caustics_cb_.Get() : nullptr;  // 置かなければ 0 (集光模様なし)
        ctx->PSSetConstantBuffers(kCausticsCb, 1, &caustics_cb);
        ID3D11ShaderResourceView* caustics[kCausticSrvs] = {caustics_ready_ ? caustic_map_srv_.Get() : nullptr,
                                                            caustics_ready_ ? caustic_depth_srv_.Get() : nullptr};
        ctx->PSSetShaderResources(kCausticSrvFirst, kCausticSrvs, caustics);
        bind_fog(ctx);
        if (ray_) {
            ID3D11Buffer* rays_cb = rays_cb_.Get();
            ctx->PSSetConstantBuffers(kRaysCb, 1, &rays_cb);
            ray_scene_.bind(ctx);
        }
    };
    bind_scene();
    // 範囲ごとの質感 (b2)。初めは使わない (頂点の面の枠の値)
    // refract: 後ろの絵の写しを読む (M1-6)
    bool range_active = true;
    // reflect: 映り込み (M2-39。scene.hlsl の range_reflect)
    const auto set_range = [&](const PbrMaterial* m, bool refract, std::uint32_t reflect = 0) {
        if (!m && !refract && reflect == 0 && !range_active) return;
        D3D11_MAPPED_SUBRESOURCE rm{};
        if (FAILED(ctx->Map(range_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &rm))) return;
        RangeConstants rc{};
        if (m) {
            rc.material = to_gpu(*m);
            rc.style = to_gpu_style(*m);
        }
        rc.use = m ? 1u : 0u;
        rc.refract = !refract ? 0u : traces_crystals(params) ? 2u : 1u;
        rc.reflect = reflect;
        std::memcpy(rm.pData, &rc, sizeof(rc));
        ctx->Unmap(range_cb_.Get(), 0);
        range_active = m != nullptr || refract || reflect != 0;
    };
    // 画像のある質感 (M1-5) は画像を読む版、標準でない種類 (M2-26) は種類も描く版のシェーダで描く
    ID3D11PixelShader* scene_shader = ray_ ? ray_surface_ps_.Get() : scene_ps_.Get();  // 今置いてある版
    const auto set_shader = [&](ID3D11PixelShader* ps) {
        if (ps == scene_shader) return;
        ctx->PSSetShader(ps, nullptr, 0);
        scene_shader = ps;
    };
    set_range(nullptr, false);
    ID3D11Buffer* range_cb = range_cb_.Get();
    ctx->PSSetConstantBuffers(2, 1, &range_cb);
    const bool reflections = std::any_of(plans.begin(), plans.end(), [](const ItemPlan& p) { return p.reflect; });
    if (ray_ || reflections || std::any_of(plans.begin(), plans.end(), [](const ItemPlan& p) { return p.any_styled; })) {
        ID3D11Buffer* styles_cb = styles_cb_.Get();
        ctx->PSSetConstantBuffers(4, 1, &styles_cb);
    }

    // 1 フレームで同じ値 (カメラ・ライト・効果・文字の質感の効果) は先に 1 回だけ詰める (S4-8)。
    // 以前は物ごとに全部を詰め直していたので、物が多いと CPU の時間が物の数 × 約 7.6KB 分かかっていた。
    // text_base = 文字用、plain_base = 文字でないもの (基本図形・モデル) 用 (文字の質感の効果を当てない)
    auto text_base = std::make_unique<SceneConstants>();
    {
        SceneConstants& c = *text_base;
        c.eye[0] = params.eye.x;
        c.eye[1] = params.eye.y;
        c.eye[2] = params.eye.z;
        c.exposure = params.exposure;
        c.env_rotation = degrees_to_radians(params.env_rotation_deg);
        c.env_intensity = params.env_intensity;
        {
            const EnvAdjust adjust = sanitized(params.env_adjust);
            const Mat3 tilt = environment_tilt(adjust);
            for (int row = 0; row < 3; ++row) {
                for (int col = 0; col < 3; ++col) c.env_tilt[row][col] = tilt.m[row][col];
            }
            c.env_tint[0] = adjust.tint.x;
            c.env_tint[1] = adjust.tint.y;
            c.env_tint[2] = adjust.tint.z;
            c.env_saturation = adjust.saturation;
            c.env_contrast = adjust.contrast;
            c.env_inv_average = env_inv_average_;
            c.env_reflection = adjust.reflection;
            c.env_diffuse = adjust.diffuse;
            c.env_flags = (adjust.tilts() ? 1u : 0u) | (adjust.colors() ? 2u : 0u);
        }
        c.view_mode = static_cast<std::uint32_t>(params.view_mode);
        c.env_max_level = env_max_level_;
        copy_matrix(c.view_proj, params.view_proj);
        c.copy_info[0] = 1.0f / static_cast<float>(width_);
        c.copy_info[1] = 1.0f / static_cast<float>(height_);
        c.copy_info[2] = std::floor(std::log2(static_cast<float>(std::max(width_, height_))));
        c.copy_info[3] = static_cast<float>(width_);
        c.ambient[0] = params.ambient.x;
        c.ambient[1] = params.ambient.y;
        c.ambient[2] = params.ambient.z;
        put_lights(c, params, shadows);
        const Vec2 sd = shine_direction(params.shine.angle_deg);
        c.shine_dir[0] = sd.x;
        c.shine_dir[1] = sd.y;
        c.shine_center = params.shine_center;
        c.shine_width = params.shine.width;
        c.shine_color[0] = params.shine.color.x;
        c.shine_color[1] = params.shine.color.y;
        c.shine_color[2] = params.shine.color.z;
        c.shine_softness = params.shine.softness;
        c.shine_strength = params.shine.strength;
        c.shine_mask = params.shine.slot_mask;
        for (size_t k = 0; k < params.patterns.size(); ++k) {
            const SurfacePattern& pat = params.patterns[k];
            GpuPattern& g = c.patterns[k];
            g.type = static_cast<std::uint32_t>(pat.type);
            g.mask = pat.slot_mask;
            g.strength = std::clamp(pat.strength, 0.0f, 1.0f);
            g.scale = std::isfinite(pat.scale) ? std::max(pat.scale, 0.1f) : 1.0f;
            g.color[0] = pat.color.x;
            g.color[1] = pat.color.y;
            g.color[2] = pat.color.z;
            g.angle = std::isfinite(pat.angle_deg) ? pat.angle_deg : 0.0f;
        }
        {
            ColorGradient grad = params.gradient;
            sort_gradient_stops(grad);
            c.grad_count = grad.enabled ? static_cast<std::uint32_t>(grad.count) : 0u;
            for (int k = 0; k < grad.count; ++k) {
                const GradientStop& st = grad.stops[static_cast<std::size_t>(k)];
                c.grad_stops[k][0] = st.color.x;
                c.grad_stops[k][1] = st.color.y;
                c.grad_stops[k][2] = st.color.z;
                c.grad_stops[k][3] = st.position;
            }
            const Vec2 dir = gradient_direction(grad.angle_deg);
            c.grad_dir[0] = dir.x;
            c.grad_dir[1] = dir.y;
            GradientSet set;
            set.text = grad;
            set.borders = params.border_gradients;
            c.grad_mask = text_gradient_mask(set);  // 自分のグラデーションを持つ縁取りの面は除く
            c.grad_whole[0] = params.gradient_lo.x;
            c.grad_whole[1] = params.gradient_lo.y;
            c.grad_whole[2] = params.gradient_hi.x;
            c.grad_whole[3] = params.gradient_hi.y;
            c.grad_blend = grad.blend == GradientBlend::Replace ? 1u : 0u;
            c.grad_range = grad.range == GradientRange::PerGlyph ? 1u : 0u;
            for (int l = 0; l < kEffectBorderLayers; ++l) {
                const auto li = static_cast<std::size_t>(l);
                ColorGradient bg = params.border_gradients[li];
                sort_gradient_stops(bg);
                const bool on = bg.enabled && bg.count > 0;
                c.bgrad_info[l][0] = on ? static_cast<std::uint32_t>(bg.count) : 0u;
                c.bgrad_info[l][1] = bg.slot_mask;
                c.bgrad_info[l][2] = bg.blend == GradientBlend::Replace ? 1u : 0u;
                const float glow = std::isfinite(params.border_glow[li]) ? std::max(params.border_glow[li], 0.0f) : 0.0f;
                std::memcpy(&c.bgrad_info[l][3], &glow, sizeof(float));
                for (int k = 0; k < bg.count; ++k) {
                    const GradientStop& st = bg.stops[static_cast<std::size_t>(k)];
                    c.bgrad_stops[l][k][0] = st.color.x;
                    c.bgrad_stops[l][k][1] = st.color.y;
                    c.bgrad_stops[l][k][2] = st.color.z;
                    c.bgrad_stops[l][k][3] = st.position;
                }
                const Vec2 bd = gradient_direction(bg.angle_deg);
                c.bgrad_dir[l][0] = bd.x;
                c.bgrad_dir[l][1] = bd.y;
                c.bgrad_box[l][0] = params.border_gradient_lo[li].x;
                c.bgrad_box[l][1] = params.border_gradient_lo[li].y;
                c.bgrad_box[l][2] = params.border_gradient_hi[li].x;
                c.bgrad_box[l][3] = params.border_gradient_hi[li].y;
            }
            // 文字ごとの質感
            for (int k = 0; k < kMaxLetterMaterials; ++k) {
                const LetterMaterial& lm = params.letter_materials[static_cast<std::size_t>(k)];
                c.letter_mats[k * 4 + 0] = to_gpu(lm.materials.front);
                c.letter_mats[k * 4 + 1] = to_gpu(lm.materials.bevel);
                c.letter_mats[k * 4 + 2] = to_gpu(lm.materials.side);
                c.letter_mats[k * 4 + 3] = to_gpu(lm.materials.back);
                if (lm.gradient) c.letter_flags[0] |= 1u << k;
            }
            const std::size_t nl = std::min(params.letter_ids.size(), kMaxLetterMaterialLetters);
            for (std::size_t i = 0; i < nl; ++i) {
                const std::uint32_t id = std::min<std::uint32_t>(params.letter_ids[i], kMaxLetterMaterials);
                c.letter_ids[i / 8] |= id << ((i % 8) * 4);
            }
        }
        {
            const IridescenceParams& ip = params.iridescence;
            c.iri_strength = std::isfinite(ip.strength) ? std::clamp(ip.strength, 0.0f, 1.0f) : 0.0f;
            c.iri_thickness = std::isfinite(ip.thickness) ? std::max(ip.thickness, 0.0f) : 400.0f;
            c.iri_variation = std::isfinite(ip.variation) ? std::clamp(ip.variation, 0.0f, 1.0f) : 0.0f;
            c.iri_scale = std::isfinite(ip.scale) ? std::max(ip.scale, 1.0f) : 60.0f;
            c.iri_mask = ip.slot_mask;
            const TextGlowParams& gp = params.text_glow;
            c.glow_strength = std::isfinite(gp.strength) ? std::clamp(gp.strength, 0.0f, 100.0f) : 0.0f;
            c.glow_color[0] = gp.color.x;
            c.glow_color[1] = gp.color.y;
            c.glow_color[2] = gp.color.z;
            c.glow_mask = gp.slot_mask;
            c.glow_mode = gp.mode == TextGlowColor::Surface ? 1u : 0u;
            for (int l = 0; l <= kEffectBorderLayers; ++l) {
                const SideGrooveParams& sg = params.side_grooves[static_cast<std::size_t>(l)];
                const SideGrooveInlay& inlay = params.groove_inlays[static_cast<std::size_t>(l)];
                c.groove_info[l][0] = static_cast<std::uint32_t>(std::clamp(sg.count, 0, kMaxSideGrooves));
                c.groove_info[l][1] = sg.slot_mask;
                c.groove_info[l][2] = sg.cut ? 1u : 0u;
                c.groove_info[l][3] = inlay.from_inner ? 1u : 0u;
                c.groove_shape[l][0] = std::isfinite(sg.width) ? std::max(sg.width, 0.0f) : 0.0f;
                c.groove_shape[l][1] = std::isfinite(sg.depth) ? std::max(sg.depth, 0.0f) : 0.0f;
                c.groove_shape[l][2] = std::isfinite(sg.darkness) ? std::clamp(sg.darkness, 0.0f, 1.0f) : 0.0f;
                c.groove_mats[l] = to_gpu(inlay.material);
                c.groove_range[l][0] = params.side_z[static_cast<std::size_t>(l)].x;
                c.groove_range[l][1] = params.side_z[static_cast<std::size_t>(l)].y;
            }
        }
    }
    auto plain_base = std::make_unique<SceneConstants>(*text_base);
    {
        SceneConstants& c = *plain_base;
        // 文字ではないもの (基本図形): 文字の質感の効果 (シャイン・模様・グラデ・虹色・発光・溝・文字ごとの質感) を当てない
        c.shine_strength = 0.0f;
        for (GpuPattern& pt : c.patterns) pt.type = 0u;
        c.grad_count = 0u;
        for (auto& bi : c.bgrad_info) bi[0] = 0u;
        for (std::uint32_t& ids : c.letter_ids) ids = 0u;
        c.iri_strength = 0.0f;
        c.glow_strength = 0.0f;
        for (auto& gi : c.groove_info) gi[0] = 0u;
    }
    auto item_c = std::make_unique<SceneConstants>();
    const bool crystals = traces_crystals(params) && std::any_of(plans.begin(), plans.end(), [](const ItemPlan& p) { return p.refract; });
    for (ID3D11Buffer* scene : {crystals ? crystal_scene_cb_.Get() : nullptr, reflections ? reflect_scene_cb_.Get() : nullptr}) {
        D3D11_MAPPED_SUBRESOURCE cm{};
        if (scene && SUCCEEDED(ctx->Map(scene, 0, D3D11_MAP_WRITE_DISCARD, 0, &cm))) {
            std::memcpy(cm.pData, text_base.get(), sizeof(SceneConstants));
            ctx->Unmap(scene, 0);
        }
    }
    // 物 1 つの写る所の、中を通る光を求める (描いている途中の絵と深度の写しを取ってから)。その後は、物を描く状態に戻す
    const auto copy_with_depth = [&] {
        if (!copies.needs_copy({{-1.0f, -1.0f}, {1.0f, 1.0f}})) return;
        copy_scene(ctx, report);
        ctx->CopyResource(crystal_depth_.Get(), depth_.Get());
    };
    const auto back_to_scene = [&] {
        ID3D11RenderTargetView* rtv = msaa_ > 1 ? color_ms_rtv_.Get() : resolved_rtv_.Get();
        ctx->OMSetRenderTargets(1, &rtv, dsv_.Get());
        ctx->RSSetViewports(1, &vp);
        bind_scene();
        scene_shader = scene_ps_.Get();
    };
    if (crystals && !caustics_tried_ && shadows && !params.caustics.empty()) {
        // クリスタルを通ったライトの光 (M2-37)
        caustics_tried_ = true;
        const std::span<const std::byte> all = std::as_bytes(std::span(text_base.get(), 1));
        constexpr std::size_t from = offsetof(SceneConstants, grad_stops), to = offsetof(SceneConstants, deforms);
        draw_caustics(ctx, items, buffers, plans, params, all.subspan(from, to - from), report);
        back_to_scene();
    }
    const auto trace = [&](std::size_t index, const MeshBuffer& mesh) {
        copy_with_depth();
        trace_crystal(ctx, index, items[index], params, report);
        back_to_scene();
        bind_mesh(ctx, mesh);
    };
    // 環境を背景に (M2-20)。描いてある絵の下に敷く: 影だけの床は後ろの物を隠してαだけを残すので、先に描くと背景まで消える。
    // 屈折 (後ろの絵の写しを読む) があれば、その最初の物の前に敷く。物の順は不透明 → 透けて見える物なので、影だけの床はその前に済んでいる
    // レイトレーシングは、光を集めた後に敷く (draw_view)
    // 何も無い所の霧 (M2-54) は、環境より手前なので先に敷く
    BackgroundConstants backdrop;
    const bool sky_behind = !ray_ && background_constants(params, backdrop), fog_behind = !ray_ && fog_ready_ && params.fog.backdrop;
    bool backdrop_left = sky_behind || fog_behind;
    const auto lay_backdrop = [&] {
        if (fog_behind) draw_fog_backdrop(ctx);
        if (sky_behind) draw_background(ctx, backdrop);
        backdrop_left = false;
    };

    // 物 1 つの値 (行列・質感など) を書く
    const auto put_item = [&](std::size_t item_index) {
        const DrawItem& item = items[item_index];
        const ItemPlan& plan = plans[item_index];
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(scene_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
        SceneConstants& c = *item_c;
        c = item.text_effects ? *text_base : *plain_base;
        copy_matrix(c.world_view_proj, params.view_proj * item.world);
        copy_matrix(c.world, item.world);
        // 影だけのものはいつも影を受ける
        c.item_flags = (item.receive_shadows || item.shadow_only ? 1u : 0u) | (item.shadow_only ? 2u : 0u);
        if (lens_) {
            const auto [first, count] = lens_slabs_of(*lens_, params, item);
            c.item_flags |= 4u | (first << 8) | (count << 16);
            instances_ = count;
        }
        // 写し (散布 M2-49)。混ぜて重ねる物は奥から、ほかは手前から (隠れる画素を塗らずに済むように。M2-52)。
        // レイトレースで混ぜる物は、写しの番号でくじを引く (scene.hlsl)。番号がずれると、カメラを動かしたときに粒がちらつくので全部描く
        const bool blends = item.blend || std::any_of(plan.segments.begin(), plan.segments.end(), [](const DrawSegment& s) { return s.state.pass == DrawPass::Blend; });
        const CopyOrder order = !blends ? CopyOrder::FrontToBack : ray_ ? CopyOrder::All : CopyOrder::BackToFront;
        c.copy_count = bind_copies(ctx, item, params.view_proj * item.world, order, lens_ ? lens_->margin : Vec2{}, true);
        put_deforms(item, c.deforms, c.deform_count, c.deform_eps);
        put_deform_space(item, c.deform_space, c.deform_in_group);
        c.proj_inv_planar = item.projection.inv_planar;
        c.proj_inv_box = item.projection.inv_box;
        c.proj_center[0] = item.projection.center.x;
        c.proj_center[1] = item.projection.center.y;
        c.proj_center[2] = item.projection.center.z;
        c.env_pad[0] = static_cast<std::uint32_t>(item_index);  // 半透明のくじを物ごとに変える (raytrace の版だけが読む)
        const MeshMaterials& item_materials = item.materials ? *item.materials : params.materials;
        for (int layer = 0; layer <= kMaxBorderLayers; ++layer) {
            const FaceMaterials& fm =
                layer == 0 ? item_materials.text : item_materials.borders[static_cast<size_t>(layer - 1)];
            c.materials[layer * 4 + 0] = to_gpu(fm.front);
            c.materials[layer * 4 + 1] = to_gpu(fm.bevel);
            c.materials[layer * 4 + 2] = to_gpu(fm.side);
            c.materials[layer * 4 + 3] = to_gpu(fm.back);
        }
        std::memcpy(mapped.pData, &c, sizeof(c));
        ctx->Unmap(scene_cb_.Get(), 0);
        if (plan.styled || plan.reflect || ray_) {
            StylesConstants st{};
            put_styles(st.styles, item_materials.text);
            for (std::size_t l = 0; l < item_materials.borders.size(); ++l) put_styles(st.styles + (l + 1) * 4, item_materials.borders[l]);
            for (std::size_t l = 0; l < std::size(st.groove_styles); ++l) st.groove_styles[l] = to_gpu_style(params.groove_inlays[l].material);
            for (std::size_t k = 0; k < params.letter_materials.size(); ++k) {
                put_styles(st.letter_styles + k * 4, params.letter_materials[k].materials);
            }
            if (SUCCEEDED(ctx->Map(styles_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                std::memcpy(mapped.pData, &st, sizeof(st));
                ctx->Unmap(styles_cb_.Get(), 0);
            }
        }
        return true;
    };
    // 物の範囲のうち、混ぜずに描くもの (後ろの絵も読まない) か。映り込みがあるときは、これを全部描いてから、映り込み、残りの順に描く
    enum class Part { All, Solid, Rest };
    const auto solid = [&](const DrawItem& item, const ItemPlan& plan, const DrawSegment& seg) {
        return !item.blend && seg.state.pass != DrawPass::Blend && !(plan.refract && seg.state.refract);
    };
    const auto range_material = [&](const DrawItem& item, const DrawSegment& seg) -> const PbrMaterial* {
        const bool own = seg.material != kSlotMaterial && item.range_materials && seg.material < item.range_materials->size();
        return own ? &(*item.range_materials)[seg.material] : nullptr;
    };
    const auto translucent_letters = [&](std::size_t i) { return !buffers[i]->ib && items[i].translucent && !items[i].translucent->empty(); };
    // 映り込む面を書いて、光線で調べる (M2-39)。Solid は不透明な物の全部、Rest は物 1 つ (only) の残り
    const auto reflect = [&](Part part, std::size_t only) {
        copy_with_depth();
        ID3D11ShaderResourceView* none[kReflectSrvs] = {};
        ctx->PSSetShaderResources(kReflectSrvFirst, kReflectSrvs, none);
        ID3D11RenderTargetView* rtvs[2] = {reflect_position_.rtv.Get(), reflect_normals_.rtv.Get()};
        ctx->ClearRenderTargetView(rtvs[0], clear);
        ctx->ClearDepthStencilView(reflect_dsv_.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
        ctx->OMSetRenderTargets(2, rtvs, reflect_dsv_.Get());
        const D3D11_VIEWPORT out_vp{0.0f, 0.0f, static_cast<float>(reflect_position_.width), static_cast<float>(reflect_position_.height), 0.0f, 1.0f};
        ctx->RSSetViewports(1, &out_vp);
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
        ctx->PSSetShader(reflect_surface_ps_.Get(), nullptr, 0);
        ScreenRect area{{1.0f, 1.0f}, {-1.0f, -1.0f}};
        for (std::size_t i = part == Part::Rest ? only : 0; i < (part == Part::Rest ? only + 1 : items.size()); ++i) {
            const DrawItem& item = items[i];
            const ItemPlan& plan = plans[i];
            if (!buffers[i] || !plan.reflect || !put_item(i)) continue;
            const MeshBuffer& mb = *buffers[i];
            bind_mesh(ctx, mb);
            const auto textures = [&](std::uint32_t set) {
                if (!bind_textures(ctx, set, params)) bind_no_textures(ctx);
            };
            bool any = false;
            for (const DrawSegment& seg : plan.segments) {
                if (solid(item, plan, seg) != (part == Part::Solid)) continue;
                set_range(range_material(item, seg), plan.refract && seg.state.refract);
                ctx->RSSetState(seg.state.cull || seg.state.front_first ? rs_default : rs_nocull);
                textures(seg.state.textures);
                draw_segment(ctx, mb, seg);
                any = true;
            }
            if (part == Part::Rest && translucent_letters(i)) {
                set_range(nullptr, plan.refract);
                if (plan.letters_by_slot) ctx->IASetIndexBuffer(mb.letters_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                for (std::size_t k = 0; k < item.translucent->size(); ++k) {
                    const TranslucentRange& r = (*item.translucent)[k];
                    if (r.count == 0 || r.first + r.count > mb.count) continue;
                    if (plan.letters_by_slot) {
                        for_letter_groups(mb, plan, k, [&](UINT first, UINT n, const SegmentState& state) {
                            ctx->RSSetState(state.cull ? rs_default : rs_nocull);
                            textures(state.textures);
                            draw(ctx, n, first, true);
                        });
                    } else {
                        ctx->RSSetState(plan.letters_cull ? rs_default : rs_nocull);
                        textures(0);
                        draw(ctx, r.count, r.first, false);
                    }
                }
                any = true;
            }
            if (!any) continue;
            const ScreenRect r = item_rect(params, item.bounds, 0.0f);
            area.lo = {std::min(area.lo.x, r.lo.x), std::min(area.lo.y, r.lo.y)};
            area.hi = {std::max(area.hi.x, r.hi.x), std::max(area.hi.y, r.hi.y)};
        }
        set_range(nullptr, false);
        trace_reflection(ctx, area, params, report);
        back_to_scene();
    };
    // 不透明な面のうち、ほかの物が映っている画素だけを、その色を足して描き直す
    const auto redraw = [&] {
        reflecting_ = true;
        ctx->OMSetDepthStencilState(ds_equal_.Get(), 0);
        for (std::size_t i = 0; i < items.size(); ++i) {
            const ItemPlan& plan = plans[i];
            if (!buffers[i] || !plan.reflect || !std::any_of(plan.segments.begin(), plan.segments.end(), [&](const DrawSegment& s) { return solid(items[i], plan, s); }) ||
                !put_item(i)) {
                continue;
            }
            bind_mesh(ctx, *buffers[i]);
            for (const DrawSegment& seg : plan.segments) {
                if (!solid(items[i], plan, seg)) continue;
                set_range(range_material(items[i], seg), false, 2);
                ctx->RSSetState(seg.state.cull ? rs_default : rs_nocull);
                set_shader(color_shader(ctx, true, seg.state.textures, params));
                draw_segment(ctx, *buffers[i], seg);
            }
        }
        reflecting_ = false;
        set_range(nullptr, false);
        set_shader(scene_ps_.Get());
        ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
        copies.drawn({{-1.0f, -1.0f}, {1.0f, 1.0f}});
    };

    const auto draw_item = [&](std::size_t item_index, Part part) {
        const DrawItem& item = items[item_index];
        const MeshBuffer* mb = buffers[item_index];
        if (!mb) return;
        const ItemPlan& plan = plans[item_index];
        const bool letters_left = part != Part::Solid && translucent_letters(item_index);
        if (part != Part::All && !letters_left &&
            std::none_of(plan.segments.begin(), plan.segments.end(), [&](const DrawSegment& s) { return solid(item, plan, s) == (part == Part::Solid); })) {
            return;
        }
        if (backdrop_left && plan.refract && part != Part::Solid) {
            lay_backdrop();
            bind_scene();
        }
        // 透ける物の映り込みは、ここまでに描いた絵を使って 1 つずつ調べる
        const bool reflected = part == Part::Rest && plan.reflect;
        if (reflected) reflect(Part::Rest, item_index);
        if (!put_item(item_index)) return;
        reflecting_ = reflected;

        // 半透明の範囲は 3 頂点ずつの並びのときだけ (番号で描く形は持たない)
        const bool has_translucent = letters_left;
        // 質感ごとの範囲 (M1-2): 不透明 → 半透明の順。描き方がみな同じなら今までどおり全体を 1 回
        bind_mesh(ctx, *mb);
        bool traced = false;  // この物の中を通る光を求めたか (M2-35)
        for (const DrawSegment& seg : plan.segments) {
            if (part != Part::All && solid(item, plan, seg) != (part == Part::Solid)) continue;
            const PbrMaterial* own = range_material(item, seg);
            const bool refract = plan.refract && seg.state.refract;
            if (refract && crystals) {
                if (!traced) trace(item_index, *mb);
                traced = true;
            } else if (refract && copies.needs_copy(item_rect(params, item.bounds, plan.refract_reach))) {
                copy_scene(ctx, report);
            }
            set_range(own, refract, reflected ? 1u : 0u);
            // 屈折は混ぜた結果をシェーダが出す。レイトレーシングは、不透明度のくじに当たった回だけ描く
            const bool blend = !ray_ && !refract && (item.blend || seg.state.pass == DrawPass::Blend);
            const bool front_then_back = blend && seg.state.front_first && params.culling;
            ctx->RSSetState(seg.state.cull || front_then_back ? rs_default : rs_nocull);
            ctx->OMSetBlendState(blend ? blend_premultiplied_.Get() : nullptr, nullptr, 0xffffffff);
            if (ray_) {
                if (!bind_textures(ctx, seg.state.textures, params)) bind_no_textures(ctx);
            } else if (params.view_mode == 0) {
                const bool style = own ? styled(*own) && !item.shadow_only : plan.styled;
                set_shader(color_shader(ctx, style, seg.state.textures, params));
            }
            draw_segment(ctx, *mb, seg);
            report.triangles += seg.count / 3 * std::size_t{copies_};
            if (front_then_back) {
                if (reflected) set_range(own, refract);  // 調べたのは手前の面だけ
                ctx->RSSetState(rs_back_.Get());
                draw_segment(ctx, *mb, seg);
                report.triangles += seg.count / 3 * std::size_t{copies_};
            }
            // 同じ物の屈折の範囲どうし (ガラスの前面と側面など) は、描く前の写しを共に読む
            if (refraction && !refract) copies.drawn(item_rect(params, item.bounds, 0.0f));
        }
        if (plan.refract || part != Part::All) copies.drawn(item_rect(params, item.bounds, 0.0f));
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        set_range(nullptr, plan.refract && has_translucent, reflected && has_translucent ? 1u : 0u);
        if (!ray_) set_shader(scene_ps_.Get());
        if (has_translucent && ray_) {
            // 半透明の文字も、文字ごとのくじに当たった回だけ描く (奥から並べなくてよい)
            if (plan.letters_by_slot) {
                ctx->IASetIndexBuffer(mb->letters_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                for (std::size_t k = 0; k < mb->letters_start.size(); ++k) {
                    for_letter_groups(*mb, plan, k, [&](UINT first, UINT n, const SegmentState& state) {
                        ctx->RSSetState(state.cull ? rs_default : rs_nocull);
                        if (!bind_textures(ctx, state.textures, params)) bind_no_textures(ctx);
                        draw(ctx, n, first, true);
                    });
                }
            } else {
                ctx->RSSetState(plan.letters_cull ? rs_default : rs_nocull);
                bind_no_textures(ctx);
                draw(ctx, mb->count - plan.limit, plan.limit, false);
            }
            report.triangles += (mb->count - plan.limit) / 3 * std::size_t{copies_};
        } else if (has_translucent) {
            if (plan.refract && crystals && !traced) trace(item_index, *mb);
            ctx->RSSetState(plan.letters_cull ? rs_default : rs_nocull);
            report.triangles += draw_translucent(ctx, item, *mb, plan, params, copies, report);
            if (refraction || part != Part::All) copies.drawn(item_rect(params, item.bounds, 0.0f));
            set_range(nullptr, false);
        }
        reflecting_ = false;
        ctx->RSSetState(rs_default);
    };
    // 煙・雲 (M2-55) と浮遊物 (M2-56)。透ける物の間に、奥から順に重ねる。すき間の陰りは、煙・雲・浮遊物を暗くしないように、
    // 最初の 1 つの前に済ませる (それより手前の透ける物には掛からない)。レイトレーシングは、光を集めた後に重ねる (draw_view)
    ao_done_ = false;
    std::size_t next_air = ray_ ? params.airs.size() : 0;
    const auto draw_airs = [&](std::size_t item_index) {
        bool any = false;
        for (; next_air < params.airs.size() && params.airs[next_air].before <= item_index; ++next_air) {
            const AirPass& air = params.airs[next_air];
            if (!draws_air(air)) continue;
            if (!ao_done_) run_ao(ctx, params, msaa_ > 1 ? color_ms_rtv_.Get() : resolved_rtv_.Get(), report);
            ao_done_ = any = true;
            draw_air(ctx, params, air);
        }
        if (!any) return;
        copies.drawn({{-1.0f, -1.0f}, {1.0f, 1.0f}});
        back_to_scene();
    };
    if (reflections) {
        for (std::size_t i = 0; i < items.size(); ++i) draw_item(i, Part::Solid);
        const auto shiny_solid = [&](const std::size_t i) {
            return buffers[i] && plans[i].reflect && std::any_of(plans[i].segments.begin(), plans[i].segments.end(), [&](const DrawSegment& s) { return solid(items[i], plans[i], s); });
        };
        bool any = false;
        for (std::size_t i = 0; i < items.size() && !any; ++i) any = shiny_solid(i);
        if (any) {
            reflect(Part::Solid, 0);
            redraw();
        }
        for (std::size_t i = 0; i < items.size(); ++i) {
            draw_airs(i);
            draw_item(i, Part::Rest);
        }
        ID3D11ShaderResourceView* none[kReflectSrvs] = {};
        ctx->PSSetShaderResources(kReflectSrvFirst, kReflectSrvs, none);
    } else {
        for (std::size_t i = 0; i < items.size(); ++i) {
            draw_airs(i);
            draw_item(i, Part::All);
        }
    }
    draw_airs(std::numeric_limits<std::size_t>::max());
    instances_ = copies_ = 1;
    if (backdrop_left) lay_backdrop();

    // 影のスライスを外す (次のフレームで書き込むため)。質感の画像も外す (使わなくなったら捨てられるように)
    if (bound_textures_ != 0) {
        ID3D11ShaderResourceView* none[kTexSlots] = {};
        ctx->PSSetShaderResources(kTexSrvFirst, kTexSlots, none);
        bound_textures_ = 0;
    }
    {
        ID3D11ShaderResourceView* none[3] = {nullptr, nullptr, nullptr};  // 屈折用の写し・鏡の環境も
        ctx->PSSetShaderResources(1, 3, none);
        ctx->PSSetShaderResources(kProfileSrv, 1, none);
        ctx->PSSetShaderResources(kCausticSrvFirst, kCausticSrvs, none);
    }
    unbind_fog(ctx);
    if (ray_) {
        // 光を集めるシェーダは、文字の質感の効果も入った値を読む (物ごとに当てるかは RayInstance::flags)
        RayScene::unbind(ctx);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(ctx->Map(scene_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, text_base.get(), sizeof(SceneConstants));
            ctx->Unmap(scene_cb_.Get(), 0);
        }
    }
}

void Renderer::draw_view(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const FrameParams& params,
                         const std::vector<MeshBuffer*>& buffers, const std::vector<ItemPlan>& plans, bool shadows, bool refraction,
                         const DofParams& dof, const DofLensView* view, RenderReport& report) {
    motes_late_ = dof_enabled(dof);
    const auto late_motes = [&] {  // 浮遊物は粒ごとにぼかすので、絵をぼかした後に重ねる
        if (motes_ready_ && motes_late_) draw_motes(ctx, params, 0, static_cast<std::uint32_t>(params.motes.size()), view, dof.max_alpha);
    };
    if (ray_) {
        if (ray_->timed) ctx->End(ray_times_[0].Get());
        for (ray_->band = 0; ray_->band < ray_->bands; ++ray_->band) {
            draw_items(ctx, items, params, buffers, plans, shadows, false, report);
            if (ray_->bands > 1) ctx->Flush();
        }
        if (ray_->timed) ctx->End(ray_times_[1].Get());
        trace_rays(ctx, params);
        if (ray_->timed) ctx->End(ray_times_[2].Get());
        if (fog_ready_) {  // 最初に見える面までの霧 (M2-54) を掛ける
            bind_fog(ctx);
            ID3D11ShaderResourceView* seen[2] = {ray_targets_[0].srv.Get(), ray_targets_[1].srv.Get()};
            ctx->PSSetShaderResources(0, 2, seen);
            ctx->OMSetBlendState(blend_fog_ray_.Get(), nullptr, 0xffffffff);
            ctx->PSSetShader(fog_ray_ps_.Get(), nullptr, 0);
            ctx->Draw(3, 0);
            seen[0] = seen[1] = nullptr;
            ctx->PSSetShaderResources(0, 2, seen);
            if (params.fog.backdrop) draw_fog_backdrop(ctx);
            unbind_fog(ctx);
        }
        // 最初に見える面の手前の煙・雲 (M2-55) と浮遊物 (M2-56)
        for (const AirPass& air : params.airs) {
            if (draws_air(air)) draw_air(ctx, params, air);
        }
        if (volumes_ready_ || motes_ready_) {
            ID3D11RenderTargetView* rtv = resolved_rtv_.Get();
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
        }
        if (BackgroundConstants backdrop; background_constants(params, backdrop)) draw_background(ctx, backdrop);
        ID3D11RenderTargetView* none = nullptr;
        ctx->OMSetRenderTargets(1, &none, nullptr);
        if (volumes_ready_ && dof_enabled(dof)) {
            for (std::size_t i = 0; i < params.volumes.size(); ++i) draw_volume(ctx, params, i, true);
        }
        run_dof(ctx, params, dof, view, report);  // すき間の陰り (run_ao) は、光線が本当に調べているので掛けない
        late_motes();
        return;
    }
    draw_items(ctx, items, params, buffers, plans, shadows, refraction, report);
    if (msaa_ > 1) ctx->ResolveSubresource(resolved_.Get(), 0, color_ms_.Get(), 0, kColorFormat);
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
    if (!ao_done_) run_ao(ctx, params, resolved_rtv_.Get(), report);  // すき間の陰り (色を暗くする)
    if (volumes_ready_ && dof_enabled(dof)) {  // 煙・雲のある所は、煙・雲の奥行きでぼかす
        for (std::size_t i = 0; i < params.volumes.size(); ++i) draw_volume(ctx, params, i, true);
    }
    run_dof(ctx, params, dof, view, report);  // 被写界深度 (陰りの後)
    late_motes();
}

// ---- 被写界深度の高品質 (M2-25d) ----

bool Renderer::ensure_lens(RenderReport& report) {
    HRESULT hr = S_OK;
    if (!lens_cb_) {
        const LensBlobs& b = lens_blobs();
        if (!b.error.empty()) {
            report.error = b.error;
            return false;
        }
        hr = device_->CreateVertexShader(b.vs->GetBufferPointer(), b.vs->GetBufferSize(), nullptr, &lens_vs_);
        if (SUCCEEDED(hr)) hr = device_->CreateInputLayout(kVertexElements, static_cast<UINT>(std::size(kVertexElements)),
                                                           b.vs->GetBufferPointer(), b.vs->GetBufferSize(), &lens_layout_);
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(b.add_ps->GetBufferPointer(), b.add_ps->GetBufferSize(), nullptr, &dof_add_ps_);
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(b.mean_ps->GetBufferPointer(), b.mean_ps->GetBufferSize(), nullptr, &dof_mean_ps_);
        D3D11_BLEND_DESC bd{};
        D3D11_RENDER_TARGET_BLEND_DESC& rt = bd.RenderTarget[0];
        rt.BlendEnable = TRUE;
        rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_BLEND_FACTOR;
        rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_ONE;
        rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (SUCCEEDED(hr)) hr = device_->CreateBlendState(&bd, &blend_weighted_);
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cb.ByteWidth = sizeof(LensConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &lens_cb_);
    }
    if (SUCCEEDED(hr) && (!lens_sum_.tex || lens_sum_.width != width_ || lens_sum_.height != height_)) {
        lens_sum_ = BloomLevel{};
        // 何十枚も足すので 32 ビット (16 ビットだと丸めの差が積もって縞になる)。混ぜられない GPU だけ 16 ビット
        UINT support = 0;
        const bool wide = SUCCEEDED(device_->CheckFormatSupport(DXGI_FORMAT_R32G32B32A32_FLOAT, &support)) &&
                          (support & D3D11_FORMAT_SUPPORT_BLENDABLE) != 0;
        hr = create_level(width_, height_, wide ? DXGI_FORMAT_R32G32B32A32_FLOAT : kColorFormat, lens_sum_);
        report.resources_recreated = true;
    }
    if (FAILED(hr)) {
        report.error = hr_text(L"被写界深度 (高品質) の準備に失敗", hr);
        lens_cb_.Reset();
        lens_sum_ = BloomLevel{};
        return false;
    }
    return true;
}

ScreenRect Renderer::item_rect(const FrameParams& params, const Bounds& bounds, float reach) const {
    ScreenRect r = screen_rect(params.view_proj, bounds, reach);
    if (lens_) {
        const float x = std::abs(lens_->at.x) * lens_->reach + std::abs(lens_->jitter.x);
        const float y = std::abs(lens_->at.y) * lens_->reach + std::abs(lens_->jitter.y);
        r.lo = {r.lo.x - x, r.lo.y - y};
        r.hi = {r.hi.x + x, r.hi.y + y};
    }
    return r;
}

std::pair<UINT, UINT> Renderer::lens_slabs_of(const LensDraw& lens, const FrameParams& params, const DrawItem& item) {
    const UINT all = static_cast<UINT>(lens.slabs.size());
    float lo = std::numeric_limits<float>::infinity(), hi = 0.0f;
    for (int i = 0; i < 8; ++i) {
        const Bounds& b = item.bounds;
        const Vec4 c = params.view_proj * Vec4{(i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z, 1.0f};
        if (!std::isfinite(c.w)) return {0u, all};
        lo = std::min(lo, c.w);
        hi = std::max(hi, c.w);
    }
    const float margin = 1e-3f * std::max(hi, 1.0f);  // 頂点シェーダの計算との丸めの差
    UINT first = 0, last = all - 1;
    while (first < last && lens.slabs[first].to < lo - margin) ++first;
    while (last > first && lens.slabs[last].from > hi + margin) --last;
    return {first, last - first + 1};
}

// レンズの区切りごとに描いて、重みを掛けて足し、resolved_ に平均を書く。深度は最後に描く真ん中の絵のものが残る。
// レイトレーシング (M2-34) も、光線の向きを変えながら同じように平均する (ぼけが無ければレンズの位置は真ん中のまま、縁だけずらす)
void Renderer::draw_lens_views(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const FrameParams& params,
                               const std::vector<MeshBuffer*>& buffers, const std::vector<ItemPlan>& plans, bool shadows,
                               bool refraction, RenderReport& report) {
    const bool rays = ray_traced(params), blurred = dof_max_radius(params.dof) >= 1.0f;
    const int passes = std::clamp(params.ray_passes, 1, kMaxRayPasses);
    std::vector<DofLensView> views;
    if (blurred) {
        views = dof_lens_views(params.dof.shape, rays ? dof_ray_lens_count(passes) : params.dof_views);
        const std::size_t lens = views.size(), repeat = rays ? std::max<std::size_t>(static_cast<std::size_t>(passes) / lens, 1) : 1;
        for (DofLensView& v : views) v.weight /= static_cast<float>(repeat);
        views.reserve(lens * repeat);
        for (std::size_t i = lens; i < lens * repeat; ++i) views.push_back(views[i - lens]);
    } else {
        views.resize(static_cast<std::size_t>(passes));
        for (int i = 0; i < passes; ++i) {
            views[static_cast<std::size_t>(i)].jitter = ray_pixel_offset(i, passes);
            views[static_cast<std::size_t>(i)].weight = 1.0f / static_cast<float>(passes);
        }
    }
    // 出力の 1 px は、クリップ座標で 2 ÷ 出力の大きさ (上が正)
    const float px = 2.0f * static_cast<float>(ssaa_) / static_cast<float>(width_), py = -2.0f * static_cast<float>(ssaa_) / static_cast<float>(height_);
    LensDraw draw;
    draw.slabs = blurred ? dof_lens_slabs(params.dof_focus_z, params.dof) : std::vector<DofLensSlab>{{0.0f, 1e9f, 0.0f, 0.0f}};
    draw.reach = blurred ? dof_max_radius(params.dof) : 0.0f;
    for (const DofLensView& v : views) {
        draw.margin.x = std::max(draw.margin.x, (std::abs(v.at.x) * draw.reach * 1.05f + std::abs(v.jitter.x)) * std::abs(px));
        draw.margin.y = std::max(draw.margin.y, (std::abs(v.at.y) * draw.reach * 1.05f + std::abs(v.jitter.y)) * std::abs(py));
    }
    LensConstants c{};
    for (std::size_t i = 0; i < draw.slabs.size() && i < kDofMaxLensSlabs; ++i) {
        const DofLensSlab& s = draw.slabs[i];
        // 隣の区切りとの間に、丸めの差で画素のすき間ができないように少し重ねる
        c.slabs[i][0] = s.from * (1.0f - 3e-5f);
        c.slabs[i][1] = std::min(s.to * (1.0f + 3e-5f), 1e9f);
        c.slabs[i][2] = s.offset;
        c.slabs[i][3] = s.slope;
    }
    // 全画面の 1 回: 今の絵を足す / 足した絵を書き戻す
    const auto pass = [&](ID3D11PixelShader* ps, ID3D11ShaderResourceView* from, ID3D11RenderTargetView* to, ID3D11BlendState* blend, float weight) {
        begin_glow_passes(ctx);
        ctx->OMSetRenderTargets(1, &to, nullptr);
        const float factor[4] = {weight, weight, weight, weight};
        ctx->OMSetBlendState(blend, factor, 0xffffffff);
        const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
        ctx->RSSetViewports(1, &vp);
        ctx->PSSetShaderResources(0, 1, &from);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->Draw(3, 0);
        end_glow_passes(ctx);
    };
    const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    ctx->ClearRenderTargetView(lens_sum_.rtv.Get(), clear);
    lens_ = &draw;
    RayPass ray;
    ray.passes = static_cast<int>(views.size());
    std::size_t ahead = 1;  // GPU へ先に積んでおく回数
    if (rays) ray_ = &ray;
    // 粒が消えた画素を早く終える (M2-36): checks の回の後に見て、終えた画素は次の回から描かない。
    // 被写界深度があるときは使わない (ぼけた光の粒は、レンズの位置によって初めて届くので、途中では終わったかが分からない)
    std::vector<RayCheck> checks = rays && !blurred ? ray_checks(ray.passes) : std::vector<RayCheck>{};
    if (!checks.empty() && !ensure_ray_stop(checks.size(), report.ray_error)) checks.clear();  // 作れなければ全部の画素を最後まで
    std::size_t checked = 0;
    float added = 0.0f, first = 0.0f;  // 今までに足した重み、そのうち前に見たときまでの分
    if (!checks.empty()) ctx->ClearRenderTargetView(ray_stop_[0].rtv.Get(), clear);
    const double all_pixels = static_cast<double>(width_) * static_cast<double>(height_);
    const auto count_of = [&](ID3D11Query* query, bool wait) {  // 数え終わっていなければ -1
        UINT64 n = 0;
        if (wait) wait_for_gpu(ctx, query);
        return ctx->GetData(query, &n, sizeof(n), wait ? 0 : D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK ? static_cast<double>(n) : -1.0;
    };
    for (std::size_t index = 0; index < views.size(); ++index) {
        const DofLensView& view = views[index];
        const auto t0 = std::chrono::steady_clock::now();
        ray.index = lens_view_ = static_cast<int>(index);
        ray.tiles = index == 0 ? std::max(ray_tiles_, kRayTilesFirst) : ray_tiles_;
        ray.bands = std::max(ray.tiles / 2, 1);
        ray.timed = rays && params.measure_gpu && index == 1;
        ray.hide = checked == 0 ? nullptr : ray_stop_[0].srv.Get();
        ray.hidden = checked > 0 && static_cast<int>(index) == checks[checked - 1].at ? ray_counts_[checked].Get() : nullptr;
        draw.at = {view.at.x * px, view.at.y * py};
        draw.jitter = {view.jitter.x * px, view.jitter.y * py};
        c.at[0] = draw.at.x;
        c.at[1] = draw.at.y;
        c.jitter[0] = draw.jitter.x;
        c.jitter[1] = draw.jitter.y;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(lens_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) continue;
        std::memcpy(mapped.pData, &c, sizeof(c));
        ctx->Unmap(lens_cb_.Get(), 0);
        if (rays && !put_ray_constants(ctx, params, ray)) continue;
        draw_view(ctx, items, params, buffers, plans, shadows, refraction, dof_view_params(params.dof, view), &view, report);
        if (checked > 0) {
            ray_stop_pass(ctx, ray_add_ps_.Get(), {resolved_srv_.Get(), nullptr, ray_stop_[0].srv.Get()}, lens_sum_.rtv.Get(),
                          blend_weighted_.Get(), view.weight, {});
        } else {
            pass(dof_add_ps_.Get(), resolved_srv_.Get(), lens_sum_.rtv.Get(), blend_weighted_.Get(), view.weight);
        }
        added += view.weight;
        const int drawn = static_cast<int>(index) + 1;
        if (checked < checks.size() && drawn == checks[checked].at) {
            RayStopConstants stop;
            stop.first_inverse = 1.0f / std::max(first, 1e-6f);
            stop.rest_inverse = 1.0f / std::max(added - first, 1e-6f);
            stop.all_inverse = 1.0f / std::max(added, 1e-6f);
            stop.noise_scale = ray_noise_scale(first, added - first);
            stop.noise_limit = ray_noise_limit(ray.passes);
            stop.tonemap = params.tonemap ? 1u : 0u;
            check_ray_noise(ctx, stop, checked == 0 ? ray_counts_[0].Get() : nullptr);
            ++checked;
        }
        if (checked < checks.size() && drawn == checks[checked].since) {
            pass(dof_add_ps_.Get(), lens_sum_.srv.Get(), ray_first_.rtv.Get(), nullptr, 1.0f);
            first = added;
        }
        ID3D11Query* done = rays ? ray_done_[index % kRayQueue].Get() : nullptr;
        if (done) ctx->End(done);
        ctx->Flush();  // 1 枚ごとに GPU へ渡す (まとめると 1 回が長くなり、Windows に止められることがある)
        if (!rays) {
            ++report.dof_views;
            continue;
        }
        report.ray_passes = ray.passes;
        if (index == 0) {
            // 最初の 1 回の時間から、1 度に渡す仕事が長くなりすぎない分け方と、先に積む回数を決める
            wait_for_gpu(ctx, done);
            report.ray_pass_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            ray_tiles_ = std::clamp(static_cast<int>(std::ceil(std::sqrt(report.ray_pass_ms / kRayTileMs))), 1, kRayTilesMax);
            ahead = static_cast<std::size_t>(std::clamp(kRayAheadMs / std::max(report.ray_pass_ms, 1.0), 1.0, static_cast<double>(kRayQueue - 1)));
            report.ray_tiles = ray_tiles_ * ray_tiles_;
        } else if (index >= ahead) {
            wait_for_gpu(ctx, ray_done_[(index - ahead) % kRayQueue].Get());
        }
        // 全部の画素が終わったら、残りの回は描かない
        if (checked > 0 && drawn > checks[checked - 1].at && count_of(ray_counts_[checked].Get(), false) >= all_pixels) break;
    }
    lens_ = nullptr;
    ray_ = nullptr;
    if (checked > 0) {
        ray_stop_pass(ctx, ray_mean_ps_.Get(), {lens_sum_.srv.Get(), nullptr, ray_stop_[0].srv.Get()}, resolved_rtv_.Get(), nullptr, 1.0f, {});
    } else {
        pass(dof_mean_ps_.Get(), lens_sum_.srv.Get(), resolved_rtv_.Get(), nullptr, 1.0f);
    }
    if (rays && params.measure_gpu) {
        // 物のある画素 1 つあたりの、描いた回数の平均
        report.ray_mean_passes = static_cast<double>(ray.passes);
        if (checked > 0) {
            const double lit = std::max(count_of(ray_counts_[0].Get(), true), 1.0);
            double drawn = lit * checks[0].at;
            for (std::size_t i = 1; i <= checked; ++i) {
                const double hidden = count_of(ray_counts_[i].Get(), true);
                drawn += std::max(all_pixels - hidden, 0.0) * ((i < checked ? checks[i].at : ray.passes) - checks[i - 1].at);
            }
            report.ray_mean_passes = drawn / lit;
        }
    }
}

// 粒が消えた画素を早く終えるための絵・シェーダ (1 画素 16 バイト)
bool Renderer::ensure_ray_stop(std::size_t checks, std::wstring& error) {
    HRESULT hr = S_OK;
    if (!ray_stop_cb_) {
        const std::shared_ptr<const RayBlobs> b = ray_blobs_future().get();
        for (const auto& [blob, ps] : std::initializer_list<std::pair<ID3DBlob*, ComPtr<ID3D11PixelShader>*>>{
                 {b->noise_ps.Get(), &ray_noise_ps_}, {b->stop_ps.Get(), &ray_stop_ps_}, {b->hide_ps.Get(), &ray_hide_ps_},
                 {b->add_ps.Get(), &ray_add_ps_}, {b->mean_ps.Get(), &ray_mean_ps_}}) {
            if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, ps->ReleaseAndGetAddressOf());
        }
        D3D11_DEPTH_STENCIL_DESC ds{};
        ds.DepthEnable = TRUE;
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc = D3D11_COMPARISON_ALWAYS;
        if (SUCCEEDED(hr)) hr = device_->CreateDepthStencilState(&ds, ds_ray_hide_.ReleaseAndGetAddressOf());
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cb.ByteWidth = sizeof(RayStopConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &ray_stop_cb_);
    }
    D3D11_QUERY_DESC q{};
    q.Query = D3D11_QUERY_OCCLUSION;
    while (SUCCEEDED(hr) && ray_counts_.size() < checks + 1) {
        ComPtr<ID3D11Query> query;
        hr = device_->CreateQuery(&q, &query);
        if (SUCCEEDED(hr)) ray_counts_.push_back(std::move(query));
    }
    const auto level = [&](BloomLevel& lv, DXGI_FORMAT format) {
        if (SUCCEEDED(hr) && (!lv.tex || lv.width != width_ || lv.height != height_)) hr = create_level(width_, height_, format, lv);
    };
    level(ray_first_, kColorFormat);
    level(ray_stop_[0], DXGI_FORMAT_R32_FLOAT);
    level(ray_stop_[1], DXGI_FORMAT_R32_FLOAT);
    if (SUCCEEDED(hr)) return true;
    error = hr_text(L"粒が消えた画素を早く終える準備に失敗 (全部の画素を最後まで描きます)", hr);
    ray_stop_cb_.Reset();
    ray_first_ = BloomLevel{};
    ray_stop_ = {};
    return false;
}

// 全画面の 1 回: ray_stop.hlsl の t0〜 に inputs を置いて、to へ描く
void Renderer::ray_stop_pass(ID3D11DeviceContext* ctx, ID3D11PixelShader* ps, std::initializer_list<ID3D11ShaderResourceView*> inputs,
                             ID3D11RenderTargetView* to, ID3D11BlendState* blend, float weight, const RayStopConstants& c) {
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(ray_stop_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(ray_stop_cb_.Get(), 0);
    begin_glow_passes(ctx);
    ctx->OMSetRenderTargets(1, &to, nullptr);
    const float factor[4] = {weight, weight, weight, weight};
    ctx->OMSetBlendState(blend, factor, 0xffffffff);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    ID3D11Buffer* cb = ray_stop_cb_.Get();
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ctx->PSSetShaderResources(0, static_cast<UINT>(inputs.size()), inputs.begin());
    ctx->PSSetShader(ps, nullptr, 0);
    ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none[4] = {};
    ctx->PSSetShaderResources(0, static_cast<UINT>(std::size(none)), none);
    end_glow_passes(ctx);
}

void Renderer::check_ray_noise(ID3D11DeviceContext* ctx, RayStopConstants c, ID3D11Query* count) {
    c.size[0] = static_cast<std::int32_t>(width_);
    c.size[1] = static_cast<std::int32_t>(height_);
    // 見える面の絵は、次の回で描き直すまで空いているので、途中の計算に使う (R16G16B16A16_FLOAT の 1 枚)
    const BloomLevel& work = ray_targets_[6];
    const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    ctx->ClearRenderTargetView(work.rtv.Get(), clear);
    if (count) ctx->Begin(count);
    ray_stop_pass(ctx, ray_noise_ps_.Get(), {lens_sum_.srv.Get(), ray_first_.srv.Get(), ray_stop_[0].srv.Get()}, work.rtv.Get(), nullptr, 1.0f, c);
    if (count) ctx->End(count);
    ray_stop_pass(ctx, ray_stop_ps_.Get(), {lens_sum_.srv.Get(), nullptr, ray_stop_[0].srv.Get(), work.srv.Get()}, ray_stop_[1].rtv.Get(), nullptr, 1.0f, c);
    std::swap(ray_stop_[0], ray_stop_[1]);
}

// ---- レイトレーシング (M2-34。docs/m2-raytracing.md) ----

bool Renderer::ensure_ray_shaders(std::wstring& error) {
    if (rays_cb_) return true;
    const std::shared_ptr<const RayBlobs> b = ray_blobs_future().get();
    if (!b->error.empty()) {
        error = b->error;
        return false;
    }
    HRESULT hr = device_->CreatePixelShader(b->surface_ps->GetBufferPointer(), b->surface_ps->GetBufferSize(), nullptr, &ray_surface_ps_);
    if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(b->mix_ps->GetBufferPointer(), b->mix_ps->GetBufferSize(), nullptr, &ray_mix_ps_);
    if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->list_cs->GetBufferPointer(), b->list_cs->GetBufferSize(), nullptr, &ray_list_cs_);
    if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->trace_cs->GetBufferPointer(), b->trace_cs->GetBufferSize(), nullptr, &ray_trace_cs_);
    D3D11_RASTERIZER_DESC rs{};
    if (SUCCEEDED(hr)) {
        rs_cull_->GetDesc(&rs);
        rs.ScissorEnable = TRUE;
        hr = device_->CreateRasterizerState(&rs, &rs_ray_cull_);
        rs.CullMode = D3D11_CULL_NONE;
        if (SUCCEEDED(hr)) hr = device_->CreateRasterizerState(&rs, &rs_ray_nocull_);
    }
    D3D11_QUERY_DESC q{};
    q.Query = D3D11_QUERY_EVENT;
    for (auto& query : ray_done_) {
        if (SUCCEEDED(hr)) hr = device_->CreateQuery(&q, &query);
    }
    q.Query = D3D11_QUERY_TIMESTAMP;
    for (auto& query : ray_times_) {
        if (SUCCEEDED(hr)) hr = device_->CreateQuery(&q, query.ReleaseAndGetAddressOf());
    }
    D3D11_BUFFER_DESC cb{};
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    cb.ByteWidth = sizeof(RaysConstants);
    if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &rays_cb_);
    cb.ByteWidth = sizeof(RayRoundConstants);
    if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &ray_round_cb_);
    if (FAILED(hr)) {
        error = hr_text(L"レイトレーシングの準備に失敗", hr);
        rays_cb_.Reset();
        return false;
    }
    return true;
}

// 最初に見える面を書く 8 枚の絵 (raytrace.hlsl の RayTargets の順。1 画素 68 バイト)
bool Renderer::ensure_ray_targets(std::wstring& error) {
    if (ray_targets_[0].width == width_ && ray_targets_[0].height == height_) return true;
    static constexpr DXGI_FORMAT kFormats[kRayTargets] = {
        kColorFormat, DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R16G16B16A16_SNORM, kColorFormat,
        kColorFormat, kColorFormat, kColorFormat, DXGI_FORMAT_R16G16_SNORM};
    ray_targets_ = {};
    HRESULT hr = S_OK;
    for (std::size_t i = 0; i < kRayTargets && SUCCEEDED(hr); ++i) hr = create_level(width_, height_, kFormats[i], ray_targets_[i]);
    if (FAILED(hr)) {
        error = hr_text(L"レイトレーシング用テクスチャの作成に失敗", hr);
        ray_targets_ = {};
        return false;
    }
    return true;
}

bool Renderer::prepare_rays(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const std::vector<ItemPlan>& plans, const FrameParams& params,
                            const std::vector<MeshBuffer*>& buffers, RenderReport& report) {
    if (ray_traced(params) && (!ensure_ray_targets(report.ray_error) || !ensure_ray_queues(report.ray_error))) return false;
    ray_objects_.assign(items.size(), std::numeric_limits<std::size_t>::max());
    std::vector<RayScene::Object> objects;
    std::vector<GpuMaterial> table;  // 並びは raytrace.hlsl の ray_materials
    const auto put = [&](const PbrMaterial& m) {
        const auto it = m.textures != 0 && m.textures <= params.textures.size() ? texture_sets_.find(m.textures) : texture_sets_.end();
        if (it == texture_sets_.end()) {
            table.push_back(to_gpu_ray(m, nullptr, nullptr));
            return;
        }
        TextureMaps maps = params.textures[m.textures - 1].maps;
        for (std::size_t k = 0; k < maps.size(); ++k) maps[k].on = (it->second.bits >> k & 1u) != 0u;
        table.push_back(to_gpu_ray(m, &maps, &it->second.average));
    };
    const auto put_faces = [&](const FaceMaterials& f) {
        for (const PbrMaterial* m : {&f.front, &f.bevel, &f.side, &f.back}) put(*m);
    };
    for (std::size_t i = 0; i < items.size(); ++i) {
        const DrawItem& item = items[i];
        if (!buffers[i] || item.shadow_only) continue;  // 影だけの床は、ほかの物に映らない
        const MeshMaterials& materials = item.materials ? *item.materials : params.materials;
        ray_objects_[i] = objects.size();
        objects.push_back({&item, &materials, static_cast<std::uint32_t>(table.size()), traces_crystals(params) && plans[i].refract});
        put_faces(materials.text);
        for (const FaceMaterials& f : materials.borders) put_faces(f);
        for (const SideGrooveInlay& g : params.groove_inlays) put(g.material);
        for (const LetterMaterial& l : params.letter_materials) put_faces(l.materials);
        if (item.ranges && item.range_materials) {
            for (const PbrMaterial& m : *item.range_materials) put(m);
        }
    }
    const std::span<const std::byte> bytes = std::as_bytes(std::span(table));
    ray_materials_.assign(bytes.begin(), bytes.end());
    return ray_scene_.update(device_.Get(), ctx, objects, bytes, sizeof(GpuMaterial), report.ray_scene, report.ray_error);
}

// 光線を詰め直しながら追うための入れ物。1 画素 16 バイトの絵 + 16 バイトの並び + 32 バイトの途中の光線
bool Renderer::ensure_ray_queues(std::wstring& error) {
    if (ray_queues_.light[0].width == width_ && ray_queues_.light[0].height == height_) return true;
    ray_queues_ = RayQueues{};
    RayQueues q;
    const UINT pixels = width_ * height_;
    q.capacity = std::max(pixels / 2, 65536u);
    HRESULT hr = S_OK;
    const auto make = [&](UINT stride, UINT count, UINT misc, ComPtr<ID3D11Buffer>& buffer, ComPtr<ID3D11ShaderResourceView>* srv,
                          ComPtr<ID3D11UnorderedAccessView>& uav) {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = stride * count;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        if (srv) d.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = misc;
        const bool raw = (misc & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) == 0;
        d.StructureByteStride = raw ? 0u : stride;
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&d, nullptr, &buffer);
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};
        u.Format = raw ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_UNKNOWN;
        u.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        u.Buffer.NumElements = count;
        if (raw) u.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(buffer.Get(), &u, &uav);
        if (!srv) return;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};
        v.Format = u.Format;
        v.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        v.BufferEx.NumElements = count;
        if (raw) v.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(buffer.Get(), &v, &*srv);
    };
    for (std::size_t i = 0; i < 2; ++i) {
        // 初めの並びは 1 画素に 2 本まで、次からは paths に入る数まで。[1] は初めの並びにはならない
        make(4, i == 0 ? std::max(pixels * 2, q.capacity) : q.capacity, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, q.queue[i].list, &q.queue[i].list_srv, q.queue[i].list_uav);
        make(4, 4, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS | D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, q.queue[i].size, &q.queue[i].size_srv, q.queue[i].size_uav);
        if (SUCCEEDED(hr)) hr = create_level(width_, height_, kColorFormat, q.light[i], 1, D3D11_BIND_UNORDERED_ACCESS);
        if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(q.light[i].tex.Get(), nullptr, &q.light_uav[i]);
    }
    make(64, q.capacity, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, q.paths, nullptr, q.paths_uav);
    if (FAILED(hr)) {
        error = hr_text(L"光線を追うためのメモリの確保に失敗", hr);
        return false;
    }
    ray_queues_ = std::move(q);
    return true;
}

// 見えている面へ周りから来る光を集め、resolved_ に書く。長い仕事を 1 度に渡すと Windows に止められるので、何枚かに分けて渡す
void Renderer::trace_rays(ID3D11DeviceContext* ctx, const FrameParams& params) {
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
    ID3D11Buffer* cbs[2] = {scene_cb_.Get(), rays_cb_.Get()};
    ctx->CSSetConstantBuffers(0, 1, &cbs[0]);
    ctx->CSSetConstantBuffers(kRaysCb, 1, &cbs[1]);
    ID3D11Buffer* round_cb = ray_round_cb_.Get();
    ctx->CSSetConstantBuffers(kRayRoundCb, 1, &round_cb);
    ID3D11SamplerState* sampler = env_sampler_.Get();
    ctx->CSSetSamplers(0, 1, &sampler);
    ID3D11ShaderResourceView* mirror = env_mirror_srv_.Get();
    ctx->CSSetShaderResources(3, 1, &mirror);
    ID3D11ShaderResourceView* seen[kRayTargets];
    for (std::size_t i = 0; i < kRayTargets; ++i) seen[i] = ray_targets_[i].srv.Get();
    ctx->CSSetShaderResources(kTexSrvFirst, static_cast<UINT>(kRayTargets), seen);
    ID3D11ShaderResourceView* profiles = params.light_profiles.empty() ? nullptr : profile_srv_.Get();
    ctx->CSSetShaderResources(kProfileSrv, 1, &profiles);
    ray_scene_.bind_compute(ctx);

    RayQueues& q = ray_queues_;
    const float black[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    for (const auto& uav : q.light_uav) ctx->ClearUnorderedAccessViewFloat(uav.Get(), black);
    ID3D11UnorderedAccessView* fixed[2] = {q.light_uav[0].Get(), q.light_uav[1].Get()};
    ctx->CSSetUnorderedAccessViews(0, 2, fixed, nullptr);
    ID3D11UnorderedAccessView* paths = q.paths_uav.Get();
    ctx->CSSetUnorderedAccessViews(4, 1, &paths, nullptr);
    RayRoundConstants round;
    round.capacity = q.capacity;
    // from の並びを読んで、続きを to に並べる
    const auto run = [&](ID3D11ComputeShader* cs, const RayQueue* from, const RayQueue& to) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(ray_round_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
        std::memcpy(mapped.pData, &round, sizeof(round));
        ctx->Unmap(ray_round_cb_.Get(), 0);
        const std::uint32_t empty[4] = {0, 1, 1, 0};
        ctx->UpdateSubresource(to.size.Get(), 0, nullptr, empty, 0, 0);
        ID3D11UnorderedAccessView* out[2] = {to.list_uav.Get(), to.size_uav.Get()};
        ctx->CSSetUnorderedAccessViews(2, 2, out, nullptr);
        ID3D11ShaderResourceView* in[2] = {from ? from->list_srv.Get() : nullptr, from ? from->size_srv.Get() : nullptr};
        ctx->CSSetShaderResources(kRayListSrv, 2, in);
        ctx->CSSetShader(cs, nullptr, 0);
        if (from) ctx->DispatchIndirect(from->size.Get(), 0);
        else ctx->Dispatch((round.tile[2] + 7) / 8, (round.tile[3] + 7) / 8, 2);
    };
    // 1 度の Dispatch は 65535 組まで
    UINT n = static_cast<UINT>(ray_->tiles);
    while (static_cast<std::uint64_t>(width_ / n + 1) * (height_ / n + 1) * 2 > 65535ull * kRayGroup) ++n;
    for (UINT i = 0; i < n * n; ++i) {
        const UINT x0 = width_ * (i % n) / n, x1 = width_ * (i % n + 1) / n, y0 = height_ * (i / n) / n, y1 = height_ * (i / n + 1) / n;
        if (x0 == x1 || y0 == y1) continue;
        round.tile[0] = x0;
        round.tile[1] = y0;
        round.tile[2] = x1 - x0;
        round.tile[3] = y1 - y0;
        run(ray_list_cs_.Get(), nullptr, q.queue[0]);
        for (std::size_t k = 0; k < std::size(kRayRounds); ++k) {
            round.begin = k == 0 ? 1u : 0u;
            round.steps = kRayRounds[k];
            run(ray_trace_cs_.Get(), &q.queue[k % 2], q.queue[(k + 1) % 2]);
        }
        if (n > 1) ctx->Flush();
    }
    ID3D11UnorderedAccessView* no_uav[kRayUavs] = {};
    ctx->CSSetUnorderedAccessViews(0, kRayUavs, no_uav, nullptr);
    ID3D11ShaderResourceView* none[kRayListSrv + 2] = {};
    ctx->CSSetShaderResources(0, static_cast<UINT>(std::size(none)), none);
    ctx->CSSetShader(nullptr, nullptr, 0);

    // 2 本の光と、見えている面の光を足す
    begin_glow_passes(ctx);
    ID3D11RenderTargetView* rtv = resolved_rtv_.Get();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    const D3D11_VIEWPORT whole{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &whole);
    ctx->PSSetConstantBuffers(0, 1, &cbs[0]);
    ID3D11ShaderResourceView* light[2] = {q.light[0].srv.Get(), q.light[1].srv.Get()};
    ctx->PSSetShaderResources(kRayLightSrv, 2, light);
    ctx->PSSetShaderResources(kTexSrvFirst, 1, seen);
    ctx->PSSetShader(ray_mix_ps_.Get(), nullptr, 0);
    ctx->Draw(3, 0);
    ctx->PSSetShaderResources(kRayLightSrv, 2, none);
    ctx->PSSetShaderResources(kTexSrvFirst, 1, none);
}

bool Renderer::put_ray_constants(ID3D11DeviceContext* ctx, const FrameParams& params, const RayPass& ray) {
    RaysConstants c{};
    c.index = static_cast<std::uint32_t>(ray.index);
    c.mask = ray_index_mask(ray.passes);
    c.share = 1.0f / static_cast<float>(ray.passes);
    const RaySpectrum spectrum = ray_spectrum(ray.index, ray.passes);
    c.shift = spectrum.shift;
    c.weight[0] = spectrum.weight.x;
    c.weight[1] = spectrum.weight.y;
    c.weight[2] = spectrum.weight.z;
    if (BackgroundConstants backdrop; background_constants(params, backdrop)) {
        c.backdrop = backdrop.opacity;
        c.backdrop_gain = std::isfinite(params.background.brightness) ? std::max(params.background.brightness, 0.0f) : 1.0f;
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(rays_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(rays_cb_.Get(), 0);
    return true;
}

// ---- クリスタルの中を通る光 (M2-35。docs/m2-crystal.md) ----

bool Renderer::ensure_crystal(const FrameParams& params, RenderReport& report) {
    HRESULT hr = S_OK;
    if (!crystal_cs_) {
        if (device_->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) {
            report.crystal_error = L"Direct3D 11 に対応した GPU が要ります";
            return false;
        }
        if (!params.wait_crystal && !crystal_shaders_ready()) {
            report.crystal_pending = true;
            return false;
        }
        const std::shared_ptr<const CrystalBlobs> b = crystal_blobs_future().get();
        if (!b->error.empty()) {
            report.crystal_error = b->error;
            return false;
        }
        hr = device_->CreateComputeShader(b->cs->GetBufferPointer(), b->cs->GetBufferSize(), nullptr, &crystal_cs_);
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cb.ByteWidth = sizeof(CrystalConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &crystal_cb_);
        cb.ByteWidth = sizeof(SceneConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &crystal_scene_cb_);
        D3D11_BUFFER_DESC next{};
        next.ByteWidth = 16;
        next.Usage = D3D11_USAGE_DEFAULT;
        next.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        next.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&next, nullptr, &crystal_next_);
        D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};
        uv.Format = DXGI_FORMAT_R32_TYPELESS;
        uv.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        uv.Buffer.NumElements = 4;
        uv.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(crystal_next_.Get(), &uv, &crystal_next_uav_);
    }
    const UINT w = width_ / static_cast<UINT>(ssaa_), h = height_ / static_cast<UINT>(ssaa_);
    if (SUCCEEDED(hr) && (!crystal_light_.tex || crystal_light_.width != w || crystal_light_.height != h)) {
        crystal_light_uav_.Reset();
        hr = create_level(w, h, kColorFormat, crystal_light_, 1, D3D11_BIND_UNORDERED_ACCESS);
        if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(crystal_light_.tex.Get(), nullptr, &crystal_light_uav_);
    }
    if (SUCCEEDED(hr)) hr = ensure_depth_copy();
    if (FAILED(hr)) {
        report.crystal_error = hr_text(L"光を追う準備に失敗", hr);
        release_crystal();
        return false;
    }
    return true;
}

void Renderer::release_crystal() {
    crystal_cs_.Reset();
    crystal_next_.Reset();
    crystal_next_uav_.Reset();
    crystal_cb_.Reset();
    crystal_scene_cb_.Reset();
    crystal_light_ = BloomLevel{};
    crystal_light_uav_.Reset();
    crystal_depth_.Reset();
    crystal_depth_srv_.Reset();
    release_caustics();
}

void Renderer::trace_crystal(ID3D11DeviceContext* ctx, std::size_t index, const DrawItem& item, const FrameParams& params, RenderReport& report) {
    const UINT w = crystal_light_.width, h = crystal_light_.height;
    ID3D11ShaderResourceView* light = nullptr;
    ctx->PSSetShaderResources(kCrystalSrvFirst, 1, &light);
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
    // 写る所 (縁の画素が隣を使えるように、少し広げる)
    const ScreenRect rect = item_rect(params, item.bounds, 0.0f);
    const auto edge = [](float ndc, UINT size, int margin) {
        const float at = (ndc * 0.5f + 0.5f) * static_cast<float>(size) + static_cast<float>(margin);
        return static_cast<int>(std::clamp(margin < 0 ? std::floor(at) : std::ceil(at), 0.0f, static_cast<float>(size)));
    };
    const int x0 = edge(rect.lo.x, w, -2), x1 = edge(rect.hi.x, w, 2), y0 = edge(-rect.hi.y, h, -2), y1 = edge(-rect.lo.y, h, 2);
    const std::uint32_t instance = index < ray_objects_.size() ? ray_scene_.instance_of(ray_objects_[index]) : RayScene::kNoInstance;
    if (instance == RayScene::kNoInstance) {
        const float none[4] = {0.0f, 0.0f, 0.0f, -1.0f};
        ctx->ClearRenderTargetView(crystal_light_.rtv.Get(), none);
    }

    const CrystalQuality q = crystal_quality(params.crystal, params.crystal_moving, lens_ != nullptr);
    Vec2 shift, slide;
    if (lens_) {  // レンズの位置をずらした投影 (scene.hlsl の vslens)。ずれ方は物の真ん中の奥行きの区切りで決める
        const auto [first, count] = lens_slabs_of(*lens_, params, item);
        const DofLensSlab& slab = lens_->slabs[first + count / 2];
        shift = {slab.offset * lens_->at.x + lens_->jitter.x, slab.offset * lens_->at.y + lens_->jitter.y};
        slide = {slab.slope * lens_->at.x, slab.slope * lens_->at.y};
    }
    const CrystalView view = crystal_view(params.view_proj, params.eye, shift, slide);
    CrystalConstants c{};
    const auto put3 = [](float (&out)[3], Vec3 v) {
        out[0] = v.x;
        out[1] = v.y;
        out[2] = v.z;
    };
    put3(c.origin, view.origin);
    put3(c.dir, view.dir);
    put3(c.right, view.right);
    put3(c.up, view.up);
    c.root = instance == RayScene::kNoInstance ? 0u : ray_scene_.root_of(ray_objects_[index]);
    c.samples = static_cast<std::uint32_t>(q.samples);
    c.enough = static_cast<std::uint32_t>(q.enough);
    c.rays = static_cast<std::uint32_t>(q.rays);
    c.least = q.least;
    c.same = q.same;
    c.waves = q.waves ? 1u : 0u;
    c.size[0] = static_cast<float>(w);
    c.size[1] = static_cast<float>(h);
    c.pixel = 2.0f * length(view.right) / static_cast<float>(w);
    c.copy_size[0] = static_cast<float>(width_);
    c.copy_size[1] = static_cast<float>(height_);
    c.copy_pixel = 2.0f * length(view.right) / static_cast<float>(width_);
    c.copy_samples = static_cast<std::uint32_t>(msaa_);
    c.near_z = params.proj_near;
    c.far_z = params.proj_far;
    if (BackgroundConstants backdrop; background_constants(params, backdrop)) {
        c.backdrop = backdrop.opacity;
        c.backdrop_gain = std::isfinite(params.background.brightness) ? std::max(params.background.brightness, 0.0f) : 1.0f;
    }
    c.shift[0] = shift.x;
    c.shift[1] = shift.y;
    c.slide[0] = slide.x;
    c.slide[1] = slide.y;
    if (instance != RayScene::kNoInstance && x0 < x1 && y0 < y1) {
        c.corner[0] = static_cast<std::uint32_t>(x0);
        c.corner[1] = static_cast<std::uint32_t>(y0);
        c.area[0] = static_cast<std::uint32_t>(x1 - x0);
        c.area[1] = static_cast<std::uint32_t>(y1 - y0);
        ID3D11Buffer* cbs[3] = {crystal_scene_cb_.Get(), shadows_cb_.Get(), crystal_cb_.Get()};
        ctx->CSSetConstantBuffers(0, 2, cbs);
        ctx->CSSetConstantBuffers(kCrystalCb, 1, &cbs[2]);
        ID3D11SamplerState* samplers[3] = {env_sampler_.Get(), shadow_cmp_.Get(), point_clamp_.Get()};
        ctx->CSSetSamplers(0, 3, samplers);
        ID3D11ShaderResourceView* scene[4] = {env_srv_.Get(), shadow_srv_.Get(), copy_srv_.Get(), env_mirror_srv_.Get()};
        ctx->CSSetShaderResources(0, 4, scene);
        ID3D11ShaderResourceView* profiles = params.light_profiles.empty() ? nullptr : profile_srv_.Get();
        ctx->CSSetShaderResources(kProfileSrv, 1, &profiles);
        ID3D11Buffer* caustics_cb = caustics_ready_ ? caustics_cb_.Get() : nullptr;  // 中に見える面にも集光模様 (M2-37)
        ctx->CSSetConstantBuffers(kCausticsCb, 1, &caustics_cb);
        ID3D11ShaderResourceView* caustics[kCausticSrvs] = {caustics_ready_ ? caustic_map_srv_.Get() : nullptr,
                                                            caustics_ready_ ? caustic_depth_srv_.Get() : nullptr};
        ctx->CSSetShaderResources(kCausticSrvFirst, kCausticSrvs, caustics);
        bind_fog(ctx, true);
        ray_scene_.bind_compute(ctx);
        ID3D11ShaderResourceView* depth[2] = {msaa_ > 1 ? nullptr : crystal_depth_srv_.Get(), msaa_ > 1 ? crystal_depth_srv_.Get() : nullptr};
        ctx->CSSetShaderResources(kCrystalSrvFirst + 1, 2, depth);
        ID3D11UnorderedAccessView* uavs[2] = {crystal_light_uav_.Get(), crystal_next_uav_.Get()};
        ctx->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
        ctx->CSSetShader(crystal_cs_.Get(), nullptr, 0);
        // 1 度に渡す仕事が長くなりすぎないように、画素の番号で分ける
        const int count = crystal_pixels(x1 - x0, y1 - y0), bands = crystal_batches(count, q.samples);
        for (int i = 0; i < bands; ++i) {
            const auto edge_of = [&](int band) { return static_cast<std::uint32_t>(static_cast<std::int64_t>(count) * band / bands); };
            const std::uint32_t next[4] = {edge_of(i), 0, 0, 0};
            c.end = edge_of(i + 1);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(ctx->Map(crystal_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) break;
            std::memcpy(mapped.pData, &c, sizeof(c));
            ctx->Unmap(crystal_cb_.Get(), 0);
            ctx->UpdateSubresource(crystal_next_.Get(), 0, nullptr, next, 0, 0);
            ctx->Dispatch(std::min((c.end - next[0] + 63) / 64, kCrystalGroups), 1, 1);
            if (bands > 1) ctx->Flush();
        }
        uavs[0] = uavs[1] = nullptr;
        ctx->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
        ID3D11ShaderResourceView* none[kComputeSrvs] = {};
        ctx->CSSetShaderResources(0, kComputeSrvs, none);
        unbind_fog(ctx, true);
        ctx->CSSetShader(nullptr, nullptr, 0);
        ++report.crystals;
    }
    light = crystal_light_.srv.Get();
    ctx->PSSetShaderResources(kCrystalSrvFirst, 1, &light);
}

HRESULT Renderer::ensure_depth_copy() {
    if (crystal_depth_srv_) return S_OK;
    D3D11_TEXTURE2D_DESC td{};
    depth_->GetDesc(&td);
    HRESULT hr = device_->CreateTexture2D(&td, nullptr, &crystal_depth_);
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
    depth_srv_->GetDesc(&sv);
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(crystal_depth_.Get(), &sv, &crystal_depth_srv_);
    return hr;
}

// ---- 映り込み (M2-39。docs/m2-reflection.md) ----

bool Renderer::ensure_reflection(const FrameParams& params, RenderReport& report) {
    HRESULT hr = S_OK;
    if (!reflect_cs_) {
        if (device_->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) {
            report.reflection_error = L"Direct3D 11 に対応した GPU が要ります";
            return false;
        }
        if (!params.wait_crystal && !reflection_shaders_ready()) {
            report.reflection_pending = true;
            return false;
        }
        const std::shared_ptr<const ReflectBlobs> b = reflect_blobs_future().get();
        if (!b->error.empty()) {
            report.reflection_error = b->error;
            return false;
        }
        hr = device_->CreatePixelShader(b->surface_ps->GetBufferPointer(), b->surface_ps->GetBufferSize(), nullptr, &reflect_surface_ps_);
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(b->draw_ps->GetBufferPointer(), b->draw_ps->GetBufferSize(), nullptr, &reflect_draw_ps_);
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->blur_cs->GetBufferPointer(), b->blur_cs->GetBufferSize(), nullptr, &reflect_blur_cs_);
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cb.ByteWidth = sizeof(ReflectConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &reflect_cb_);
        cb.ByteWidth = sizeof(SceneConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, &reflect_scene_cb_);
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->trace_cs->GetBufferPointer(), b->trace_cs->GetBufferSize(), nullptr, &reflect_cs_);
    }
    const UINT w = width_ / static_cast<UINT>(ssaa_), h = height_ / static_cast<UINT>(ssaa_);
    if (SUCCEEDED(hr) && (!reflect_dsv_ || reflect_position_.width != w || reflect_position_.height != h)) {
        hr = create_level(w, h, DXGI_FORMAT_R32G32B32A32_FLOAT, reflect_position_);
        if (SUCCEEDED(hr)) hr = create_level(w, h, DXGI_FORMAT_R16G16B16A16_SNORM, reflect_normals_);
        const auto writable = [&](DXGI_FORMAT format, BloomLevel& lv, ComPtr<ID3D11UnorderedAccessView>& uav) {
            if (SUCCEEDED(hr)) hr = create_level(w, h, format, lv, 1, D3D11_BIND_UNORDERED_ACCESS);
            if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(lv.tex.Get(), nullptr, uav.ReleaseAndGetAddressOf());
        };
        writable(kColorFormat, reflect_seen_, reflect_seen_uav_);
        writable(DXGI_FORMAT_R16_FLOAT, reflect_width_, reflect_width_uav_);
        writable(kColorFormat, reflect_work_, reflect_work_uav_);
        D3D11_TEXTURE2D_DESC td{};
        td.Width = w;
        td.Height = h;
        td.MipLevels = td.ArraySize = 1;
        td.Format = kDepthFormat;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (SUCCEEDED(hr)) hr = device_->CreateTexture2D(&td, nullptr, reflect_depth_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = device_->CreateDepthStencilView(reflect_depth_.Get(), nullptr, reflect_dsv_.ReleaseAndGetAddressOf());
    }
    if (SUCCEEDED(hr)) hr = ensure_depth_copy();
    if (FAILED(hr)) {
        report.reflection_error = hr_text(L"映り込みの準備に失敗", hr);
        release_reflection();
        return false;
    }
    return true;
}

void Renderer::release_reflection() {
    reflect_surface_ps_.Reset();
    reflect_draw_ps_.Reset();
    reflect_cs_.Reset();
    reflect_blur_cs_.Reset();
    reflect_cb_.Reset();
    reflect_scene_cb_.Reset();
    reflect_position_ = reflect_normals_ = reflect_seen_ = reflect_width_ = reflect_work_ = BloomLevel{};
    reflect_seen_uav_.Reset();
    reflect_width_uav_.Reset();
    reflect_work_uav_.Reset();
    reflect_depth_.Reset();
    reflect_dsv_.Reset();
}

void Renderer::trace_reflection(ID3D11DeviceContext* ctx, const ScreenRect& rect, const FrameParams& params, RenderReport& report) {
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
    const UINT w = reflect_work_.width, h = reflect_work_.height;
    const float unknown[4] = {0.0f, 0.0f, 0.0f, -1.0f};
    ctx->ClearUnorderedAccessViewFloat(reflect_seen_uav_.Get(), unknown);
    ctx->ClearUnorderedAccessViewFloat(reflect_work_uav_.Get(), unknown);
    // 写る所 (縁の画素が隣を使えるように、少し広げる)
    const auto edge = [](float ndc, UINT size, float margin) {
        return static_cast<UINT>(std::clamp((ndc * 0.5f + 0.5f) * static_cast<float>(size) + margin, 0.0f, static_cast<float>(size)));
    };
    const UINT x0 = edge(rect.lo.x, w, -2.0f), x1 = edge(rect.hi.x, w, 3.0f), y0 = edge(-rect.hi.y, h, -2.0f), y1 = edge(-rect.lo.y, h, 3.0f);
    if (x0 < x1 && y0 < y1) {
        const ReflectionQuality q = reflection_quality(params.reflection, params.crystal_moving, lens_ != nullptr);
        const float across = length(crystal_view(params.view_proj, params.eye, {}, {}).right) * 2.0f;
        ReflectConstants c{};
        c.copy_size[0] = static_cast<float>(width_);
        c.copy_size[1] = static_cast<float>(height_);
        c.copy_pixel = across / static_cast<float>(width_);
        c.copy_samples = static_cast<std::uint32_t>(msaa_);
        c.near_z = params.proj_near;
        c.far_z = params.proj_far;
        c.pixel = across / static_cast<float>(w);
        c.least = q.least;
        c.samples = static_cast<std::uint32_t>(q.samples);
        c.enough = static_cast<std::uint32_t>(q.enough);
        c.rough = static_cast<std::uint32_t>(q.rough);
        c.rays = static_cast<std::uint32_t>(q.rays);
        c.first = lens_ ? static_cast<std::uint32_t>(lens_view_) : 0u;
        c.lens = lens_ ? 1u : 0u;

        ID3D11Buffer* cbs[2] = {reflect_scene_cb_.Get(), shadows_cb_.Get()};
        ctx->CSSetConstantBuffers(0, 2, cbs);
        ID3D11Buffer* lens_cb = lens_ ? lens_cb_.Get() : nullptr;
        ctx->CSSetConstantBuffers(kLensCb, 1, &lens_cb);
        ID3D11Buffer* cb = reflect_cb_.Get();
        ctx->CSSetConstantBuffers(kReflectCb, 1, &cb);
        ID3D11SamplerState* samplers[3] = {env_sampler_.Get(), shadow_cmp_.Get(), point_clamp_.Get()};
        ctx->CSSetSamplers(0, 3, samplers);
        ID3D11ShaderResourceView* scene[4] = {env_srv_.Get(), shadow_srv_.Get(), copy_srv_.Get(), env_mirror_srv_.Get()};
        ctx->CSSetShaderResources(0, 4, scene);
        ID3D11ShaderResourceView* profiles = params.light_profiles.empty() ? nullptr : profile_srv_.Get();
        ctx->CSSetShaderResources(kProfileSrv, 1, &profiles);
        ray_scene_.bind_compute(ctx);
        ID3D11ShaderResourceView* late[2 + kReflectSrvs] = {msaa_ > 1 ? nullptr : crystal_depth_srv_.Get(), msaa_ > 1 ? crystal_depth_srv_.Get() : nullptr,
                                                             reflect_position_.srv.Get(), reflect_normals_.srv.Get(), nullptr, nullptr};
        ctx->CSSetShaderResources(kReflectSrvFirst - 2, 2 + kReflectSrvs, late);
        ID3D11Buffer* caustics_cb = caustics_ready_ ? caustics_cb_.Get() : nullptr;  // 映った面にも集光模様 (M2-37)
        ctx->CSSetConstantBuffers(kCausticsCb, 1, &caustics_cb);
        ID3D11ShaderResourceView* caustics[kCausticSrvs] = {caustics_ready_ ? caustic_map_srv_.Get() : nullptr,
                                                            caustics_ready_ ? caustic_depth_srv_.Get() : nullptr};
        ctx->CSSetShaderResources(kCausticSrvFirst, kCausticSrvs, caustics);
        bind_fog(ctx, true);
        // 1 度に渡す仕事が長くなりすぎないように、横長の帯に分ける
        const auto run = [&](ID3D11ComputeShader* cs, UINT bands) {
            ctx->CSSetShader(cs, nullptr, 0);
            for (UINT i = 0; i < bands; ++i) {
                c.origin[0] = x0;
                c.origin[1] = y0 + (y1 - y0) * i / bands;
                c.end[0] = x1;
                c.end[1] = y0 + (y1 - y0) * (i + 1) / bands;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (FAILED(ctx->Map(reflect_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
                std::memcpy(mapped.pData, &c, sizeof(c));
                ctx->Unmap(reflect_cb_.Get(), 0);
                ctx->Dispatch((c.end[0] - c.origin[0] + 7) / 8, (c.end[1] - c.origin[1] + 7) / 8, 1);
                if (bands > 1) ctx->Flush();
            }
        };
        ID3D11UnorderedAccessView* out[2] = {reflect_seen_uav_.Get(), reflect_width_uav_.Get()};
        ctx->CSSetUnorderedAccessViews(0, 2, out, nullptr);
        run(reflect_cs_.Get(), static_cast<UINT>(crystal_bands(static_cast<int>(x1 - x0), static_cast<int>(y1 - y0), q.samples)));
        // 粗い面をならす (reflect_seen_ → reflect_work_ → reflect_seen_)
        out[1] = nullptr;
        for (const std::uint32_t stride : {1u, 4u}) {
            out[0] = nullptr;
            ctx->CSSetUnorderedAccessViews(0, 2, out, nullptr);
            ID3D11ShaderResourceView* found[2] = {(stride == 1 ? reflect_seen_ : reflect_work_).srv.Get(), reflect_width_.srv.Get()};
            ctx->CSSetShaderResources(kReflectSrvFirst + 2, 2, found);
            out[0] = (stride == 1 ? reflect_work_uav_ : reflect_seen_uav_).Get();
            ctx->CSSetUnorderedAccessViews(0, 2, out, nullptr);
            c.stride = stride;
            run(reflect_blur_cs_.Get(), 1);
        }
        out[0] = nullptr;
        ctx->CSSetUnorderedAccessViews(0, 2, out, nullptr);
        ID3D11ShaderResourceView* none[kComputeSrvs] = {};
        ctx->CSSetShaderResources(0, kComputeSrvs, none);
        unbind_fog(ctx, true);
        ctx->CSSetShader(nullptr, nullptr, 0);
        ++report.reflections;
    }
    ID3D11ShaderResourceView* seen[kReflectSrvs] = {reflect_position_.srv.Get(), reflect_normals_.srv.Get(), reflect_seen_.srv.Get(), nullptr};
    ctx->PSSetShaderResources(kReflectSrvFirst, kReflectSrvs, seen);
}

// ---- 霧と光の筋 (M2-54。docs/m2-volume.md) ----

bool Renderer::draws_fog(const FrameParams& params) { return params.fog.params.visible() && params.view_mode == 0; }

bool Renderer::ensure_fog(const FrameParams& params, RenderReport& report) {
    HRESULT hr = S_OK;
    if (!fog_cs_) {
        if (device_->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) {
            report.fog_error = L"Direct3D 11 に対応した GPU が要ります";
            return false;
        }
        if (!params.wait_crystal && !fog_shaders_ready()) {
            report.fog_pending = true;
            return false;
        }
        const std::shared_ptr<const FogBlobs> b = fog_blobs_future().get();
        if (!b->error.empty()) {
            report.fog_error = b->error;
            return false;
        }
        const auto pixel = [&](const ComPtr<ID3DBlob>& blob, ComPtr<ID3D11PixelShader>& ps) {
            if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, ps.ReleaseAndGetAddressOf());
        };
        pixel(b->back_ps, fog_back_ps_);
        pixel(b->ray_ps, fog_ray_ps_);
        pixel(b->ao_ps[0], fog_ao_ps_[0]);
        pixel(b->ao_ps[1], fog_ao_ps_[1]);
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cb.ByteWidth = sizeof(FogConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&cb, nullptr, fog_cb_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->sum_cs->GetBufferPointer(), b->sum_cs->GetBufferSize(), nullptr, fog_sum_cs_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->cs->GetBufferPointer(), b->cs->GetBufferSize(), nullptr, &fog_cs_);
    }
    const FogGrid grid = fog_grid(params.fog.quality, static_cast<int>(width_) / ssaa_, static_cast<int>(height_) / ssaa_);
    if (SUCCEEDED(hr) && (!fog_uav_[1] || grid.width != fog_grid_.width || grid.height != fog_grid_.height || grid.slices != fog_grid_.slices)) {
        release_fog();
        D3D11_TEXTURE3D_DESC td{};
        td.Width = static_cast<UINT>(grid.width);
        td.Height = static_cast<UINT>(grid.height);
        td.Depth = static_cast<UINT>(grid.slices);
        td.MipLevels = 1;
        td.Format = kColorFormat;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        for (std::size_t i = 0; i < fog_uav_.size() && SUCCEEDED(hr); ++i) {
            ComPtr<ID3D11Texture3D> tex;
            hr = device_->CreateTexture3D(&td, nullptr, &tex);
            if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(tex.Get(), nullptr, &fog_srv_[i]);
            if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(tex.Get(), nullptr, &fog_uav_[i]);
        }
        report.resources_recreated = true;
    }
    fog_grid_ = grid;
    if (FAILED(hr)) {
        report.fog_error = hr_text(L"霧の準備に失敗", hr);
        release_fog();
        return false;
    }
    return true;
}

void Renderer::release_fog() {
    fog_srv_ = {};
    fog_uav_ = {};
    fog_grid_ = {};
    fog_ready_ = false;
}

void Renderer::build_fog(ID3D11DeviceContext* ctx, const FrameParams& params, bool shadows, RenderReport& report) {
    const FogParams& f = params.fog.params;
    ViewRays rays;
    if (!view_rays(params.view_proj, 0.0f, EnvAdjust{}, rays)) return;
    // 奥行きは正面の向きに測るので、霧の始まりは、画面で一番斜めの向き (角) に合わせる
    float longest = 1.0f;
    for (const float x : {-1.0f, 1.0f}) {
        for (const float y : {-1.0f, 1.0f}) longest = std::max(longest, length(rays.center + rays.right * x + rays.down * y));
    }
    const FogSlices slices{std::max(f.start, 0.0f) / longest, f.range};
    FogConstants c{};
    const auto put = [](float (&out)[3], Vec3 v) {
        out[0] = v.x;
        out[1] = v.y;
        out[2] = v.z;
    };
    copy_matrix(c.view_proj, params.view_proj);
    c.first = slices.first;
    c.log = 1.0f / std::log2(1.0f + (slices.last - slices.first) / kFogSliceScale);
    c.slices = static_cast<float>(fog_grid_.slices - 1);
    c.on = 1u;
    put(c.center, rays.center);
    put(c.right, rays.right);
    put(c.down, rays.down);
    c.thick = f.density;
    c.start = f.start;
    c.range = f.range;
    put(c.color, f.color);
    c.side = f.anisotropy;
    put(c.ambient, f.ambient);
    c.light = f.light;
    c.base = f.height_base;
    c.fade = f.height_fade > 0.0f ? 3.0f / f.height_fade : 0.0f;
    c.noise = f.noise;
    c.noise_scale = 1.0f / std::max(f.noise_size, 1e-3f);
    put(c.noise_offset, f.noise_offset);
    c.noise_cos = std::cos(f.noise_phase);
    c.noise_sin = std::sin(f.noise_phase);
    c.cells[0] = static_cast<std::uint32_t>(fog_grid_.width);
    c.cells[1] = static_cast<std::uint32_t>(fog_grid_.height);
    c.cells[2] = static_cast<std::uint32_t>(fog_grid_.slices);
    c.steps = static_cast<std::uint32_t>(fog_grid_.steps);
    c.pixel[0] = 1.0f / static_cast<float>(width_);
    c.pixel[1] = 1.0f / static_cast<float>(height_);
    for (std::size_t i = 0; i < std::min<std::size_t>(params.lights.size(), kMaxSceneLights); ++i) c.gain[i] = params.lights[i].fog;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(fog_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(fog_cb_.Get(), 0);
    if (!bind_air_lights(ctx, params, shadows)) return;
    ID3D11Buffer* cb = fog_cb_.Get();
    ctx->CSSetConstantBuffers(kFogCb, 1, &cb);
    ID3D11ShaderResourceView* none = nullptr;
    const auto run = [&](ID3D11ComputeShader* cs, std::size_t to, UINT group, UINT depth) {
        ID3D11ShaderResourceView* from = to == 0 ? nullptr : fog_srv_[0].Get();
        ID3D11UnorderedAccessView* uav = fog_uav_[to].Get();
        ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
        ctx->CSSetShaderResources(kFogSrv, 1, &from);
        ctx->CSSetShader(cs, nullptr, 0);
        ctx->Dispatch((c.cells[0] + group - 1) / group, (c.cells[1] + group - 1) / group, depth);
        ctx->CSSetShaderResources(kFogSrv, 1, &none);
        uav = nullptr;
        ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    };
    run(fog_cs_.Get(), 0, 4, (c.cells[2] + 3) / 4);
    run(fog_sum_cs_.Get(), 1, 8, 1);
    unbind_air_lights(ctx);
    fog_ready_ = true;
    report.fog_cells = fog_grid_.width * fog_grid_.height * fog_grid_.slices;
}

bool Renderer::bind_air_lights(ID3D11DeviceContext* ctx, const FrameParams& params, bool shadows) {
    const auto scene = std::make_unique<SceneConstants>();
    scene->eye[0] = params.eye.x;
    scene->eye[1] = params.eye.y;
    scene->eye[2] = params.eye.z;
    scene->exposure = params.exposure;
    put_lights(*scene, params, shadows);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(scene_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    std::memcpy(mapped.pData, scene.get(), sizeof(SceneConstants));
    ctx->Unmap(scene_cb_.Get(), 0);

    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
    ID3D11Buffer* cbs[2] = {scene_cb_.Get(), shadows_cb_.Get()};
    ctx->CSSetConstantBuffers(0, 2, cbs);
    ID3D11SamplerState* samplers[2] = {linear_clamp_.Get(), shadow_cmp_.Get()};
    ctx->CSSetSamplers(0, 2, samplers);
    ID3D11ShaderResourceView* shadow = shadows ? shadow_srv_.Get() : nullptr;
    ctx->CSSetShaderResources(1, 1, &shadow);
    ID3D11ShaderResourceView* profiles = params.light_profiles.empty() ? nullptr : profile_srv_.Get();
    ctx->CSSetShaderResources(kProfileSrv, 1, &profiles);
    return true;
}

void Renderer::unbind_air_lights(ID3D11DeviceContext* ctx) {
    ID3D11ShaderResourceView* none = nullptr;
    ctx->CSSetShaderResources(1, 1, &none);
    ctx->CSSetShaderResources(kProfileSrv, 1, &none);
    ctx->CSSetShader(nullptr, nullptr, 0);
}

void Renderer::bind_fog(ID3D11DeviceContext* ctx, bool compute) const {
    ID3D11Buffer* cb = fog_ready_ ? fog_cb_.Get() : nullptr;  // 置かなければ 0 (霧なし)
    ID3D11ShaderResourceView* srv = fog_ready_ ? fog_srv_[1].Get() : nullptr;
    if (compute) {
        ctx->CSSetConstantBuffers(kFogCb, 1, &cb);
        ctx->CSSetShaderResources(kFogSrv, 1, &srv);
    } else {
        ctx->PSSetConstantBuffers(kFogCb, 1, &cb);
        ctx->PSSetShaderResources(kFogSrv, 1, &srv);
    }
}

void Renderer::unbind_fog(ID3D11DeviceContext* ctx, bool compute) {
    ID3D11ShaderResourceView* none = nullptr;
    if (compute) {
        ctx->CSSetShaderResources(kFogSrv, 1, &none);
    } else {
        ctx->PSSetShaderResources(kFogSrv, 1, &none);
    }
}

void Renderer::draw_fog_backdrop(ID3D11DeviceContext* ctx) {
    begin_glow_passes(ctx);
    ctx->RSSetState(rs_nocull_.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->OMSetBlendState(blend_under_.Get(), nullptr, 0xffffffff);
    bind_fog(ctx);
    ctx->PSSetShader(fog_back_ps_.Get(), nullptr, 0);
    ctx->Draw(3, 0);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
}

// ---- 煙・雲 (M2-55。docs/m2-volume.md) ----

bool Renderer::draws_volumes(const FrameParams& params) { return !params.volumes.empty() && params.view_mode == 0; }

bool Renderer::ensure_volumes(const FrameParams& params, RenderReport& report) {
    HRESULT hr = S_OK;
    if (!volume_cs_) {
        if (device_->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) {
            report.volume_error = L"Direct3D 11 に対応した GPU が要ります";
            return false;
        }
        if (!params.wait_crystal && !volume_shaders_ready()) {
            report.volume_pending = true;
            return false;
        }
        const std::shared_ptr<const VolumeBlobs> b = volume_blobs_future().get();
        if (!b->error.empty()) {
            report.volume_error = b->error;
            return false;
        }
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cb.ByteWidth = sizeof(VolumeConstants);
        hr = device_->CreateBuffer(&cb, nullptr, volume_cb_.ReleaseAndGetAddressOf());
        const auto code = [](const ComPtr<ID3DBlob>& blob) { return std::pair{blob->GetBufferPointer(), blob->GetBufferSize()}; };
        const auto [vs, vs_size] = code(b->vs);
        if (SUCCEEDED(hr)) hr = device_->CreateVertexShader(vs, vs_size, nullptr, volume_vs_.ReleaseAndGetAddressOf());
        const auto [ps, ps_size] = code(b->ps);
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(ps, ps_size, nullptr, volume_ps_.ReleaseAndGetAddressOf());
        const auto [depth, depth_size] = code(b->depth_ps);
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(depth, depth_size, nullptr, volume_depth_ps_.ReleaseAndGetAddressOf());
        const auto [light, light_size] = code(b->light_cs);
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(light, light_size, nullptr, volume_light_cs_.ReleaseAndGetAddressOf());
        D3D11_TEXTURE3D_DESC td{};
        td.Width = td.Height = td.Depth = static_cast<UINT>(kVolumeNoiseTexels);
        td.MipLevels = 1;
        td.Format = DXGI_FORMAT_R16G16_SNORM;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{};
        data.pSysMem = b->pattern.data();
        data.SysMemPitch = td.Width * 4;
        data.SysMemSlicePitch = data.SysMemPitch * td.Height;
        ComPtr<ID3D11Texture3D> tex;
        if (SUCCEEDED(hr)) hr = device_->CreateTexture3D(&td, &data, &tex);
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(tex.Get(), nullptr, volume_pattern_srv_.ReleaseAndGetAddressOf());
        const auto [cs, cs_size] = code(b->cs);
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(cs, cs_size, nullptr, &volume_cs_);
    }
    volume_cells_.resize(params.volumes.size());
    for (std::size_t i = 0; i < params.volumes.size() && SUCCEEDED(hr); ++i) {
        VolumeCells& v = volume_cells_[i];
        const VolumeGrid grid = volume_grid(params.volume_quality, params.volumes[i].params);
        const auto make = [&](const std::array<int, 3>& size, DXGI_FORMAT format, ComPtr<ID3D11ShaderResourceView>& srv, ComPtr<ID3D11UnorderedAccessView>& uav) {
            srv.Reset();
            uav.Reset();
            D3D11_TEXTURE3D_DESC td{};
            td.Width = static_cast<UINT>(size[0]);
            td.Height = static_cast<UINT>(size[1]);
            td.Depth = static_cast<UINT>(size[2]);
            td.MipLevels = 1;
            td.Format = format;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            ComPtr<ID3D11Texture3D> tex;
            hr = device_->CreateTexture3D(&td, nullptr, &tex);
            if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(tex.Get(), nullptr, &srv);
            if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(tex.Get(), nullptr, &uav);
            report.resources_recreated = true;
        };
        if (!v.value_uav || v.grid.cells != grid.cells) {
            v.ready = false;
            make(grid.cells, DXGI_FORMAT_R16_FLOAT, v.value, v.value_uav);
        }
        if (SUCCEEDED(hr) && (!v.lit_uav || v.grid.lit != grid.lit)) make(grid.lit, kColorFormat, v.lit, v.lit_uav);
        if (v.grid.split != grid.split) v.ready = false;
        v.grid = grid;
    }
    if (FAILED(hr)) {
        report.volume_error = hr_text(L"煙・雲の準備に失敗", hr);
        release_volumes();
        return false;
    }
    return true;
}

void Renderer::release_volumes() {
    volume_cells_.clear();
    volumes_ready_ = false;
}

bool Renderer::put_volume(ID3D11DeviceContext* ctx, const FrameParams& params, std::size_t index) {
    const SceneVolume& v = params.volumes[index];
    const VolumeParams& p = v.params;
    const VolumeGrid& grid = volume_cells_[index].grid;
    ViewRays rays;
    if (!view_rays(params.view_proj, 0.0f, EnvAdjust{}, rays)) return false;
    Bounds bounds{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    float nearest = std::numeric_limits<float>::infinity(), farthest = 0.0f;
    for (int i = 0; i < 8; ++i) {
        const Vec4 w = v.world * Vec4{(i & 1) ? p.half.x : -p.half.x, (i & 2) ? p.half.y : -p.half.y, (i & 4) ? p.half.z : -p.half.z, 1.0f};
        bounds.min = {std::min(bounds.min.x, w.x), std::min(bounds.min.y, w.y), std::min(bounds.min.z, w.z)};
        bounds.max = {std::max(bounds.max.x, w.x), std::max(bounds.max.y, w.y), std::max(bounds.max.z, w.z)};
        const float depth = (params.view_proj * w).w;
        nearest = std::min(nearest, depth);
        farthest = std::max(farthest, depth);
    }
    if (!(farthest > 0.0f)) return false;  // 視点の後ろ
    const ScreenRect r = item_rect(params, bounds, 0.0f);
    VolumeConstants c{};
    c.rect[0] = std::max(r.lo.x, -1.0f);
    c.rect[1] = std::max(r.lo.y, -1.0f);
    c.rect[2] = std::min(r.hi.x, 1.0f);
    c.rect[3] = std::min(r.hi.y, 1.0f);
    if (!(c.rect[0] < c.rect[2]) || !(c.rect[1] < c.rect[3])) return false;  // 画面の外
    Vec3 eye = params.eye, center = rays.center;
    if (lens_) {
        // レンズの位置をずらした絵 (scene.hlsl の vsmain と同じずれ)。ずれ × 奥行き が奥行きの 1 次式なので、視点と画素の向きをずらせばよい
        const DofLensSlab s = dof_lens_chord(lens_->slabs, std::max(nearest, params.proj_near), farthest);
        eye = eye - (rays.right * lens_->at.x - rays.down * lens_->at.y) * s.slope;
        center = center - rays.right * (s.offset * lens_->at.x + lens_->jitter.x) + rays.down * (s.offset * lens_->at.y + lens_->jitter.y);
    }
    const auto put = [](float (&out)[3], Vec3 value) {
        out[0] = value.x;
        out[1] = value.y;
        out[2] = value.z;
    };
    copy_matrix(c.to_local, v.local);
    copy_matrix(c.to_world, v.world);
    put(c.eye, eye);
    c.density = p.density;
    put(c.center, center);
    c.edge = std::clamp(p.edge, 1e-3f, 1.0f);
    put(c.right, rays.right);
    c.noise = p.noise;
    put(c.down, rays.down);
    c.noise_scale = 1.0f / std::max(p.noise_size, 1e-3f);
    put(c.half, p.half);
    c.puff = p.puff;
    put(c.offset, p.noise_offset);
    c.cos = std::cos(p.noise_phase);
    c.sin = std::sin(p.noise_phase);
    put(c.color, v.color);
    put(c.ambient, v.ambient);
    c.light = v.light;
    put(c.glow, v.glow);
    c.side = v.anisotropy;
    for (std::size_t i = 0; i < 3; ++i) {
        c.cells[i] = static_cast<std::uint32_t>(grid.cells[i]);
        c.lit_cells[i] = static_cast<std::uint32_t>(grid.lit[i]);
    }
    c.shadow = v.shadow;
    c.shape = static_cast<std::uint32_t>(p.shape);
    c.octaves = p.noise > 0.0f ? static_cast<std::uint32_t>(std::clamp(p.detail, 1, kVolumeMaxDetail)) : 0u;
    c.split = std::min(static_cast<std::uint32_t>(grid.split), c.octaves);
    c.steps = static_cast<std::uint32_t>(grid.steps);
    c.shadow_steps = static_cast<std::uint32_t>(grid.shadow_steps);
    // 深度 = z の行 ÷ w の行。向きの成分は平行なので、比 a と、残りの定数 b で表せる
    const auto& m = params.view_proj.m;
    const Vec3 z{m[2][0], m[2][1], m[2][2]}, w{m[3][0], m[3][1], m[3][2]};
    c.depth_a = dot(z, w) / std::max(dot(w, w), 1e-20f);
    c.depth_b = m[2][3] - c.depth_a * m[3][3];
    c.samples = ray_ ? 0u : static_cast<std::uint32_t>(msaa_);
    c.exposure = params.exposure;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(volume_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(volume_cb_.Get(), 0);
    return true;
}

void Renderer::build_volumes(ID3D11DeviceContext* ctx, const FrameParams& params, bool shadows, RenderReport& report) {
    if (!bind_air_lights(ctx, params, shadows)) return;
    ID3D11Buffer* cb = volume_cb_.Get();
    ctx->CSSetConstantBuffers(kVolumeCb, 1, &cb);
    ID3D11SamplerState* samplers[2] = {linear_wrap_.Get(), linear_clamp_.Get()};
    ctx->CSSetSamplers(kVolumeSampler, 2, samplers);
    for (std::size_t i = 0; i < params.volumes.size(); ++i) {
        if (!put_volume(ctx, params, i)) continue;  // 写らない
        VolumeCells& v = volume_cells_[i];
        const auto run = [&](ID3D11ComputeShader* cs, UINT slot, ID3D11UnorderedAccessView* uav, const std::array<int, 3>& size) {
            ctx->CSSetUnorderedAccessViews(slot, 1, &uav, nullptr);
            ctx->CSSetShader(cs, nullptr, 0);
            const auto groups = [&](std::size_t axis) { return static_cast<UINT>(size[axis] + 3) / 4; };
            ctx->Dispatch(groups(0), groups(1), groups(2));
            uav = nullptr;
            ctx->CSSetUnorderedAccessViews(slot, 1, &uav, nullptr);
        };
        ID3D11ShaderResourceView* srvs[3] = {nullptr, nullptr, volume_pattern_srv_.Get()};
        ctx->CSSetShaderResources(kVolumeSrvFirst, 3, srvs);
        if (!v.ready || !same_volume_value(v.built, params.volumes[i].params)) {
            run(volume_cs_.Get(), kVolumeUav, v.value_uav.Get(), v.grid.cells);
            v.built = params.volumes[i].params;
            v.ready = true;
            ++report.volumes_built;
        }
        srvs[0] = v.value.Get();
        ctx->CSSetShaderResources(kVolumeSrvFirst, 3, srvs);
        run(volume_light_cs_.Get(), kVolumeUav + 1, v.lit_uav.Get(), v.grid.lit);
    }
    ID3D11ShaderResourceView* none[3] = {};
    ctx->CSSetShaderResources(kVolumeSrvFirst, 3, none);
    unbind_air_lights(ctx);
    volumes_ready_ = true;
    report.volumes = static_cast<int>(params.volumes.size());
}

bool Renderer::draws_air(const AirPass& air) const { return air.volume >= 0 ? volumes_ready_ : motes_ready_ && !motes_late_; }

void Renderer::draw_air(ID3D11DeviceContext* ctx, const FrameParams& params, const AirPass& air) {
    if (air.volume >= 0) draw_volume(ctx, params, static_cast<std::size_t>(air.volume), false);
    else draw_motes(ctx, params, air.first, air.count, nullptr, 1.0f);
}

void Renderer::draw_volume(ID3D11DeviceContext* ctx, const FrameParams& params, std::size_t index, bool depth) {
    if (!put_volume(ctx, params, index)) return;
    begin_glow_passes(ctx);
    ctx->RSSetState(rs_nocull_.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    if (depth) {
        ctx->OMSetRenderTargets(0, nullptr, dsv_.Get());
        ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
    } else {
        // 深度はシェーダが読んで、後ろの物の手前までを足す
        ID3D11RenderTargetView* rtv = msaa_ > 1 ? color_ms_rtv_.Get() : resolved_rtv_.Get();
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->OMSetBlendState(blend_premultiplied_.Get(), nullptr, 0xffffffff);
    }
    const VolumeCells& v = volume_cells_[index];
    ID3D11Buffer* cb = volume_cb_.Get();
    ctx->VSSetConstantBuffers(kVolumeCb, 1, &cb);
    ctx->PSSetConstantBuffers(kVolumeCb, 1, &cb);
    ID3D11SamplerState* samplers[2] = {linear_wrap_.Get(), linear_clamp_.Get()};
    ctx->PSSetSamplers(kVolumeSampler, 2, samplers);
    ID3D11ShaderResourceView* srvs[kVolumeSrvs] = {v.value.Get(), v.lit.Get(), volume_pattern_srv_.Get()};
    if (!depth) {
        if (ray_) {
            srvs[5] = ray_targets_[0].srv.Get();
            srvs[6] = ray_targets_[1].srv.Get();
        } else {
            srvs[msaa_ > 1 ? 4 : 3] = depth_srv_.Get();
        }
    }
    ctx->PSSetShaderResources(kVolumeSrvFirst, kVolumeSrvs, srvs);
    bind_fog(ctx);
    ctx->VSSetShader(volume_vs_.Get(), nullptr, 0);
    ctx->PSSetShader(depth ? volume_depth_ps_.Get() : volume_ps_.Get(), nullptr, 0);
    ctx->Draw(4, 0);
    unbind_fog(ctx);
    ID3D11ShaderResourceView* none[kVolumeSrvs] = {};
    ctx->PSSetShaderResources(kVolumeSrvFirst, kVolumeSrvs, none);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(ds_off_.Get(), 0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (depth) ctx->OMSetRenderTargets(0, nullptr, nullptr);
}

// ---- 空気中の浮遊物 (M2-56。docs/m2-volume.md) ----

bool Renderer::draws_motes(const FrameParams& params) { return !params.motes.empty() && !params.mote_looks.empty() && params.view_mode == 0; }

bool Renderer::ensure_motes(const FrameParams& params, RenderReport& report) {
    HRESULT hr = S_OK;
    if (!motes_cs_) {
        if (device_->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) {
            report.motes_error = L"Direct3D 11 に対応した GPU が要ります";
            return false;
        }
        if (!params.wait_crystal && !motes_shaders_ready()) {
            report.motes_pending = true;
            return false;
        }
        const std::shared_ptr<const MotesBlobs> b = motes_blobs_future().get();
        if (!b->error.empty()) {
            report.motes_error = b->error;
            return false;
        }
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cb.ByteWidth = sizeof(MotesConstants);
        hr = device_->CreateBuffer(&cb, nullptr, motes_cb_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = device_->CreateVertexShader(b->vs->GetBufferPointer(), b->vs->GetBufferSize(), nullptr, motes_vs_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(b->ps->GetBufferPointer(), b->ps->GetBufferSize(), nullptr, motes_ps_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(b->alpha_ps->GetBufferPointer(), b->alpha_ps->GetBufferSize(), nullptr, motes_alpha_ps_.ReleaseAndGetAddressOf());
        // 色だけ・不透明度だけ・不透明度だけ (大きいほうを残す)
        D3D11_BLEND_DESC bd{};
        D3D11_RENDER_TARGET_BLEND_DESC& rt = bd.RenderTarget[0];
        rt.BlendEnable = TRUE;
        rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;
        rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
        if (SUCCEEDED(hr)) hr = device_->CreateBlendState(&bd, blend_motes_[0].ReleaseAndGetAddressOf());
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALPHA;
        if (SUCCEEDED(hr)) hr = device_->CreateBlendState(&bd, blend_motes_[1].ReleaseAndGetAddressOf());
        rt.BlendOpAlpha = D3D11_BLEND_OP_MAX;
        if (SUCCEEDED(hr)) hr = device_->CreateBlendState(&bd, blend_motes_[2].ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->cs->GetBufferPointer(), b->cs->GetBufferSize(), nullptr, &motes_cs_);
    }
    // 粒の数は毎フレーム少し変わるので、余裕を持たせて作り直しを減らす
    const auto room = [](std::size_t want) { return std::bit_ceil(std::max<std::size_t>(want, 1024)); };
    const auto upload_buffer = [&](std::size_t count, UINT stride, ComPtr<ID3D11Buffer>& buffer, ComPtr<ID3D11ShaderResourceView>& srv) {
        buffer.Reset();
        srv.Reset();
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = static_cast<UINT>(count) * stride;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = stride;
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&bd, nullptr, &buffer);
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(buffer.Get(), nullptr, &srv);
        report.resources_recreated = true;
    };
    if (SUCCEEDED(hr) && motes_room_ < params.motes.size()) {
        const std::size_t count = room(params.motes.size());
        upload_buffer(count, sizeof(MoteDot), motes_dots_, motes_dots_srv_);
        motes_lit_srv_.Reset();
        motes_lit_uav_.Reset();
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = static_cast<UINT>(count) * 8;
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        ComPtr<ID3D11Buffer> lit;
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&bd, nullptr, &lit);
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = kColorFormat;
        sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        sv.Buffer.NumElements = static_cast<UINT>(count);
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(lit.Get(), &sv, &motes_lit_srv_);
        D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};
        uv.Format = kColorFormat;
        uv.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        uv.Buffer.NumElements = static_cast<UINT>(count);
        if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(lit.Get(), &uv, &motes_lit_uav_);
        motes_room_ = SUCCEEDED(hr) ? count : 0;
    }
    if (SUCCEEDED(hr) && motes_looks_room_ < params.mote_looks.size()) {
        const std::size_t count = std::bit_ceil(std::max<std::size_t>(params.mote_looks.size(), 8));
        upload_buffer(count, sizeof(MoteLook), motes_looks_, motes_looks_srv_);
        motes_looks_room_ = SUCCEEDED(hr) ? count : 0;
    }
    if (FAILED(hr)) {
        report.motes_error = hr_text(L"浮遊物の準備に失敗", hr);
        release_motes();
        return false;
    }
    return true;
}

void Renderer::release_motes() {
    motes_dots_.Reset();
    motes_dots_srv_.Reset();
    motes_lit_srv_.Reset();
    motes_lit_uav_.Reset();
    motes_room_ = 0;
    motes_ready_ = false;
}

void Renderer::build_motes(ID3D11DeviceContext* ctx, const FrameParams& params, bool shadows, RenderReport& report) {
    if (!bind_air_lights(ctx, params, shadows)) return;
    MotesConstants c{};
    c.eye[0] = params.eye.x;
    c.eye[1] = params.eye.y;
    c.eye[2] = params.eye.z;
    c.exposure = params.exposure;
    c.count = static_cast<std::uint32_t>(params.motes.size());
    const auto fill = [&](ID3D11Buffer* buffer, const void* data, std::size_t bytes) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
        std::memcpy(mapped.pData, data, bytes);
        ctx->Unmap(buffer, 0);
        return true;
    };
    if (fill(motes_cb_.Get(), &c, sizeof(c)) && fill(motes_dots_.Get(), params.motes.data(), params.motes.size() * sizeof(MoteDot)) &&
        fill(motes_looks_.Get(), params.mote_looks.data(), params.mote_looks.size() * sizeof(MoteLook))) {
        bind_fog(ctx, true);
        ID3D11Buffer* cb = motes_cb_.Get();
        ctx->CSSetConstantBuffers(kMotesCb, 1, &cb);
        ID3D11ShaderResourceView* srvs[3] = {motes_dots_srv_.Get(), nullptr, motes_looks_srv_.Get()};
        ctx->CSSetShaderResources(kMotesSrvFirst, 3, srvs);
        ID3D11UnorderedAccessView* uav = motes_lit_uav_.Get();
        ctx->CSSetUnorderedAccessViews(kMotesUav, 1, &uav, nullptr);
        ctx->CSSetShader(motes_cs_.Get(), nullptr, 0);
        ctx->Dispatch((c.count + 63) / 64, 1, 1);
        uav = nullptr;
        ctx->CSSetUnorderedAccessViews(kMotesUav, 1, &uav, nullptr);
        srvs[0] = srvs[2] = nullptr;
        ctx->CSSetShaderResources(kMotesSrvFirst, 3, srvs);
        unbind_fog(ctx, true);
        motes_ready_ = true;
        report.motes = static_cast<int>(c.count);
    }
    unbind_air_lights(ctx);
}

void Renderer::draw_motes(ID3D11DeviceContext* ctx, const FrameParams& params, std::uint32_t first, std::uint32_t count, const DofLensView* view,
                          float max_alpha) {
    const auto& m = params.view_proj.m;
    const Vec3 across{m[0][0], m[0][1], m[0][2]}, down{m[1][0], m[1][1], m[1][2]}, z{m[2][0], m[2][1], m[2][2]}, w{m[3][0], m[3][1], m[3][2]};
    MotesConstants c{};
    copy_matrix(c.view_proj, params.view_proj);
    c.wide[0] = length(across);
    c.wide[1] = length(down);
    c.px[0] = 2.0f * static_cast<float>(ssaa_) / static_cast<float>(width_);
    c.px[1] = 2.0f * static_cast<float>(ssaa_) / static_cast<float>(height_);
    if (lens_) {
        c.lens_at[0] = lens_->at.x;
        c.lens_at[1] = lens_->at.y;
        c.jitter[0] = lens_->jitter.x;
        c.jitter[1] = lens_->jitter.y;
    }
    c.blur = view ? view->size : 1.0f;
    c.scale = static_cast<float>(ssaa_);
    // 深度 → 奥行き (put_volume と同じ)
    c.depth_a = dot(z, w) / std::max(dot(w, w), 1e-20f);
    c.depth_b = m[2][3] - c.depth_a * m[3][3];
    // ぼけの形。高品質の 1 回分は、レンズの区切りの形 (縁の明るさは、足すときの重みに入っている)
    c.edges = view ? dof_edges(*view) : dof_edges(params.dof.shape);
    c.area = dof_edges_radius(c.edges);
    c.rim = view ? 0.0f : std::clamp(params.dof.shape.rim, -1.0f, 1.0f);
    c.samples = static_cast<std::uint32_t>(msaa_);
    c.first = first;
    c.count = count;
    c.max_alpha = max_alpha;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(motes_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memcpy(mapped.pData, &c, sizeof(c));
    ctx->Unmap(motes_cb_.Get(), 0);

    begin_glow_passes(ctx);
    ctx->RSSetState(rs_nocull_.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    // 深度はシェーダが読んで、物に近い所をなめらかに消す。ぼかした後の絵は MSAA でない
    ID3D11RenderTargetView* rtv = msaa_ > 1 && !motes_late_ ? color_ms_rtv_.Get() : resolved_rtv_.Get();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ID3D11Buffer* cb = motes_cb_.Get();
    ctx->VSSetConstantBuffers(kMotesCb, 1, &cb);
    ctx->PSSetConstantBuffers(kMotesCb, 1, &cb);
    ID3D11ShaderResourceView* from[kMotesVsSrvs] = {motes_dots_srv_.Get(), motes_lit_srv_.Get()};
    ctx->VSSetShaderResources(kMotesSrvFirst, kMotesVsSrvs, from);
    ID3D11ShaderResourceView* depth[2] = {msaa_ > 1 ? nullptr : depth_srv_.Get(), msaa_ > 1 ? depth_srv_.Get() : nullptr};
    ctx->PSSetShaderResources(kMotesSrvFirst + 3, 2, depth);
    ctx->VSSetShader(motes_vs_.Get(), nullptr, 0);
    // 色と不透明度は互いに影響しないので、全部の粒を 2 回描いても、1 粒ずつ重ねたのと同じになる
    ctx->OMSetBlendState(blend_motes_[0].Get(), nullptr, 0xffffffff);
    ctx->PSSetShader(motes_ps_.Get(), nullptr, 0);
    ctx->Draw(count * 6, 0);
    ctx->OMSetBlendState(blend_motes_[max_alpha > 1.0f ? 2 : 1].Get(), nullptr, 0xffffffff);
    ctx->PSSetShader(motes_alpha_ps_.Get(), nullptr, 0);
    ctx->Draw(count * 6, 0);
    from[0] = from[1] = depth[0] = depth[1] = nullptr;
    ctx->VSSetShaderResources(kMotesSrvFirst, kMotesVsSrvs, from);
    ctx->PSSetShaderResources(kMotesSrvFirst + 3, 2, depth);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
}

// ---- クリスタルを通ったライトの光 (M2-37。集光模様と色の付いた影。docs/m2-crystal.md) ----

bool Renderer::ensure_caustics(int size, int count, std::wstring& error) {
    HRESULT hr = S_OK;
    if (!photon_cs_) {
        const std::shared_ptr<const CrystalBlobs> b = crystal_blobs_future().get();  // ensure_crystal の後なので、もうできている
        if (!b->caustic_error.empty()) {
            error = b->caustic_error;
            return false;
        }
        hr = device_->CreateVertexShader(b->splat_vs->GetBufferPointer(), b->splat_vs->GetBufferSize(), nullptr, &splat_vs_);
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(b->splat_ps->GetBufferPointer(), b->splat_ps->GetBufferSize(), nullptr, &splat_ps_);
        D3D11_BUFFER_DESC bd{};
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        bd.ByteWidth = sizeof(PhotonConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&bd, nullptr, &photons_cb_);
        bd.ByteWidth = sizeof(CausticsConstants);
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&bd, nullptr, &caustics_cb_);
        bd = {};
        bd.ByteWidth = kSplatStride * kSplatRoom;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = kSplatStride;
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&bd, nullptr, &splats_);
        if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(splats_.Get(), nullptr, &splats_uav_);
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(splats_.Get(), nullptr, &splats_srv_);
        bd = {};
        bd.ByteWidth = 16;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS | D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&bd, nullptr, &splat_args_);
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
        ud.Format = DXGI_FORMAT_R32_TYPELESS;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = 4;
        ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(splat_args_.Get(), &ud, &splat_args_uav_);
        if (SUCCEEDED(hr)) hr = device_->CreateComputeShader(b->photon_cs->GetBufferPointer(), b->photon_cs->GetBufferSize(), nullptr, &photon_cs_);
    }
    if (SUCCEEDED(hr) && (caustic_size_ != size || static_cast<int>(caustic_rtv_.size()) < count)) {
        caustic_key_.clear();
        caustic_rtv_.clear();
        caustic_dsv_.clear();
        // 小さな値を何千回も足すので、半精度では足した分が丸めで消える (明るい所が暗く、描くたびに少し違う絵になる)
        constexpr UINT need = D3D11_FORMAT_SUPPORT_RENDER_TARGET | D3D11_FORMAT_SUPPORT_BLENDABLE | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE;
        UINT support = 0;
        const bool full = SUCCEEDED(device_->CheckFormatSupport(DXGI_FORMAT_R32G32B32A32_FLOAT, &support)) && (support & need) == need;  // 混ぜられない GPU だけ半精度
        const DXGI_FORMAT format = full ? DXGI_FORMAT_R32G32B32A32_FLOAT : kColorFormat;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = static_cast<UINT>(size);
        td.MipLevels = 1;
        td.ArraySize = static_cast<UINT>(count);
        td.SampleDesc.Count = 1;
        td.Format = format;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        hr = device_->CreateTexture2D(&td, nullptr, &caustic_map_);
        td.Format = DXGI_FORMAT_R32_TYPELESS;
        td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        if (SUCCEEDED(hr)) hr = device_->CreateTexture2D(&td, nullptr, &caustic_depth_);
        // 1 枚でも配列として読む (シェーダは Texture2DArray)
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        sv.Texture2DArray.MipLevels = 1;
        sv.Texture2DArray.ArraySize = static_cast<UINT>(count);
        sv.Format = format;
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(caustic_map_.Get(), &sv, &caustic_map_srv_);
        sv.Format = DXGI_FORMAT_R32_FLOAT;
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(caustic_depth_.Get(), &sv, &caustic_depth_srv_);
        for (int i = 0; SUCCEEDED(hr) && i < count; ++i) {
            D3D11_RENDER_TARGET_VIEW_DESC rd{};
            rd.Format = format;
            rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
            rd.Texture2DArray.FirstArraySlice = static_cast<UINT>(i);
            rd.Texture2DArray.ArraySize = 1;
            hr = device_->CreateRenderTargetView(caustic_map_.Get(), &rd, &caustic_rtv_.emplace_back());
            D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
            dd.Format = kDepthFormat;
            dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
            dd.Texture2DArray.FirstArraySlice = static_cast<UINT>(i);
            dd.Texture2DArray.ArraySize = 1;
            if (SUCCEEDED(hr)) hr = device_->CreateDepthStencilView(caustic_depth_.Get(), &dd, &caustic_dsv_.emplace_back());
        }
        caustic_size_ = size;
    }
    if (FAILED(hr)) {
        error = hr_text(L"クリスタルを通った光の絵の準備に失敗", hr);
        release_caustics();
        return false;
    }
    return true;
}

void Renderer::release_caustics() {
    photon_cs_.Reset();
    splat_vs_.Reset();
    splat_ps_.Reset();
    photons_cb_.Reset();
    caustics_cb_.Reset();
    splats_.Reset();
    splats_uav_.Reset();
    splats_srv_.Reset();
    splat_args_.Reset();
    splat_args_uav_.Reset();
    caustic_map_.Reset();
    caustic_map_srv_.Reset();
    caustic_depth_.Reset();
    caustic_depth_srv_.Reset();
    caustic_rtv_.clear();
    caustic_dsv_.clear();
    caustic_size_ = 0;
    caustic_key_.clear();
    caustics_ready_ = false;
}

// ライトから見た、ガラスでない面の奥行き (光を止める物と、影だけの物)
void Renderer::draw_caustic_depth(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const std::vector<MeshBuffer*>& buffers,
                                  const std::vector<ItemPlan>& plans, const FrameParams& params, std::size_t index) {
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, caustic_dsv_[index].Get());
    ctx->ClearDepthStencilView(caustic_dsv_[index].Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
    ctx->OMSetDepthStencilState(ds_test_.Get(), 0);
    ctx->RSSetState(rs_shadow_.Get());
    ctx->IASetInputLayout(layout_.Get());
    ctx->PSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer* cb = shadow_pass_cb_.Get();
    ctx->VSSetConstantBuffers(0, 1, &cb);
    ctx->PSSetConstantBuffers(0, 1, &cb);
    const Mat4& view_proj = params.caustics[index].frame.view_proj;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const DrawItem& item = items[i];
        const MeshBuffer* mb = buffers[i];
        const ItemPlan& plan = plans[i];
        if (!mb || (item.shadow_slices == 0 && !item.shadow_only)) continue;
        ShadowPassConstants sc{};
        copy_matrix(sc.slice_world_view_proj, view_proj * item.world);
        put_deforms(item, sc.deforms, sc.deform_count, sc.deform_eps);
        put_deform_space(item, sc.deform_space, sc.deform_in_group);
        sc.proj_inv_planar = item.projection.inv_planar;
        sc.proj_inv_box = item.projection.inv_box;
        sc.proj_center[0] = item.projection.center.x;
        sc.proj_center[1] = item.projection.center.y;
        sc.proj_center[2] = item.projection.center.z;
        sc.copy_count = bind_copies(ctx, item, view_proj * item.world);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(shadow_pass_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) continue;
        std::memcpy(mapped.pData, &sc, sizeof(sc));
        ctx->Unmap(shadow_pass_cb_.Get(), 0);
        // 影の絵 (draw_shadow_maps) と同じ描き方で、ガラスの範囲だけを除く
        const auto set_mask = [&](const SegmentState& state) {
            const bool mask = state.clip && bind_textures(ctx, state.textures, params);
            ctx->VSSetShader(mask ? shadow_mask_vs_.Get() : shadow_vs_.Get(), nullptr, 0);
            ctx->PSSetShader(mask ? shadow_mask_ps_.Get() : nullptr, nullptr, 0);
        };
        set_mask(SegmentState{});
        if (!plan.refract && !plan.any_hidden && !plan.any_clip) {
            draw_mesh(ctx, *mb, std::numeric_limits<UINT>::max());
            continue;
        }
        bind_mesh(ctx, *mb);
        for (const DrawSegment& seg : plan.segments) {
            if (seg.state.refract) continue;
            set_mask(seg.state);
            draw_segment(ctx, *mb, seg);
        }
        const UINT total = mb->ib ? mb->index_count : mb->count;
        if (plan.limit >= total) continue;
        if (plan.letters_by_slot) {  // 半透明の文字
            ctx->IASetIndexBuffer(mb->letters_ib.Get(), DXGI_FORMAT_R32_UINT, 0);
            for (std::size_t k = 0; k < mb->letters_start.size(); ++k) {
                for_letter_groups(*mb, plan, k, [&](UINT first, UINT n, const SegmentState& state) {
                    if (state.refract) return;
                    set_mask(state);
                    draw(ctx, n, first, true);
                });
            }
        } else if (!plan.refract) {
            set_mask(SegmentState{});
            draw(ctx, total - plan.limit, plan.limit, false);
        }
    }
    copies_ = 1;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
}

void Renderer::draw_caustics(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const std::vector<MeshBuffer*>& buffers,
                             const std::vector<ItemPlan>& plans, const FrameParams& params, std::span<const std::byte> effects, RenderReport& report) {
    const std::size_t count = std::min(params.caustics.size(), kMaxCaustics);
    const CausticQuality q = caustic_quality(params.crystal, params.crystal_moving, static_cast<int>(count));
    if (!ensure_caustics(q.map, static_cast<int>(count), report.caustic_error)) return;
    const auto size = static_cast<float>(q.map);
    std::vector<PhotonConstants> photons;
    CausticsConstants views{};
    const bool floors = std::any_of(items.begin(), items.end(), [](const DrawItem& it) { return it.shadow_only; });
    for (std::size_t i = 0; i < count; ++i) {
        const SceneCaustics& c = params.caustics[i];
        const CausticFrame& f = c.frame;
        const auto light = static_cast<std::size_t>(std::clamp(c.light, 0, kMaxSceneLights - 1));
        if (light >= params.lights.size()) return;
        const auto put3 = [](float (&out)[3], Vec3 v) {
            out[0] = v.x;
            out[1] = v.y;
            out[2] = v.z;
        };
        PhotonConstants& p = photons.emplace_back();
        put3(p.origin, f.origin);
        put3(p.dir, f.dir);
        put3(p.right, f.right);
        put3(p.up, f.up);
        p.ortho = f.ortho ? 1u : 0u;
        p.light = static_cast<std::uint32_t>(light);
        p.rays = static_cast<std::uint32_t>(q.rays);
        p.least = q.least;
        copy_matrix(p.view_proj, f.view_proj);
        const CausticGrid grid = caustic_grid(f, q.photons);
        p.grid[0] = static_cast<std::uint32_t>(grid.x);
        p.grid[1] = static_cast<std::uint32_t>(grid.y);
        p.lo[0] = f.lo.x;
        p.lo[1] = f.lo.y;
        p.cell[0] = (f.hi.x - f.lo.x) / static_cast<float>(std::max(grid.x, 1));
        p.cell[1] = (f.hi.y - f.lo.y) / static_cast<float>(std::max(grid.y, 1));
        p.size = size;
        p.slice = static_cast<std::uint32_t>(i);
        p.room = kSplatRoom;
        p.radius = std::max(params.lights[light].source_radius, 0.0f);
        p.near_z = f.near_z;
        p.far_z = f.far_z;
        p.texel = 2.0f * std::max(length(f.right), length(f.up)) / size;
        p.floors = floors ? 1u : 0u;
        CausticsConstants::View& v = views.views[i];
        copy_matrix(v.mat, f.view_proj);
        v.texel = p.texel;
        v.strength = std::isfinite(c.strength) ? std::max(c.strength, 0.0f) : 1.0f;
        v.ortho = p.ortho;
        views.of[light] = static_cast<std::uint32_t>(i + 1);
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(caustics_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memcpy(mapped.pData, &views, sizeof(views));
    ctx->Unmap(caustics_cb_.Get(), 0);

    // 同じ場面なら、前の絵のまま使う (カメラだけ動く・環境や強さを調整しているとき)
    std::vector<unsigned char> key;
    const auto add_bytes = [&key](const void* data, std::size_t bytes) {
        const auto* b = static_cast<const unsigned char*>(data);
        key.insert(key.end(), b, b + bytes);
    };
    add_bytes(photons.data(), photons.size() * sizeof(PhotonConstants));
    for (std::size_t i = 0; i < count; ++i) {
        // 絵の値は届く光の割合なので、ライトの色・強さ・減衰・影の暗さは変わってもよい
        SceneLight shape = params.lights[photons[i].light];
        const int profile = shape.profile;
        shape.radiance = {};
        shape.falloff = shape.profile = shape.shadow_first = 0;
        shape.radius = shape.falloff_distance = shape.shadow_darkness = 0.0f;
        const GpuLight light = to_gpu(shape);
        add_bytes(&light, sizeof(light));
        if (profile >= 0 && profile < static_cast<int>(params.light_profiles.size())) {
            add_bytes(&params.light_profiles[static_cast<std::size_t>(profile)].id, sizeof(std::uint64_t));
        }
    }
    bool reusable = true;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const DrawItem& item = items[i];
        if (!buffers[i]) continue;
        // 画像で切り抜く範囲がある物は、画像で光の通り方が変わるので使い回さない
        if (plans[i].any_clip) reusable = false;
        const std::uint32_t flags = (item.shadow_slices != 0 ? 1u : 0u) | (item.shadow_only ? 2u : 0u) | (item.text_effects ? 4u : 0u);
        ShadowPassConstants shape{};
        copy_matrix(shape.slice_world_view_proj, item.world);
        put_deforms(item, shape.deforms, shape.deform_count, shape.deform_eps);
        put_deform_space(item, shape.deform_space, shape.deform_in_group);
        add_bytes(&buffers[i]->serial, sizeof(buffers[i]->serial));
        add_bytes(&flags, sizeof(flags));
        add_bytes(&shape, sizeof(shape));
        const std::uint64_t copies = item.copies ? item.copies->serial : 0;
        add_bytes(&copies, sizeof(copies));
    }
    add_bytes(ray_materials_.data(), ray_materials_.size());
    add_bytes(effects.data(), effects.size());
    report.caustics = static_cast<int>(count);
    caustics_ready_ = true;
    if (reusable && key == caustic_key_) return;
    caustic_key_ = reusable ? std::move(key) : std::vector<unsigned char>{};
    report.caustics_drawn = static_cast<int>(count);

    ID3D11ShaderResourceView* no_srvs[kCausticSrvs] = {};
    ctx->PSSetShaderResources(kCausticSrvFirst, kCausticSrvs, no_srvs);  // 書き込む前に外す
    const D3D11_VIEWPORT vp{0.0f, 0.0f, size, size, 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    for (std::size_t i = 0; i < count; ++i) draw_caustic_depth(ctx, items, buffers, plans, params, i);

    // 束を飛ばし、落ちた点を絵に足す
    ctx->OMSetBlendState(blend_additive_.Get(), nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(ds_off_.Get(), 0);
    ctx->RSSetState(rs_post_.Get());
    ctx->IASetInputLayout(nullptr);
    ctx->VSSetShader(splat_vs_.Get(), nullptr, 0);
    ctx->PSSetShader(splat_ps_.Get(), nullptr, 0);
    ctx->CSSetShader(photon_cs_.Get(), nullptr, 0);
    ID3D11Buffer* scene_cb = crystal_scene_cb_.Get();
    ctx->CSSetConstantBuffers(0, 1, &scene_cb);
    ID3D11Buffer* photons_cb = photons_cb_.Get();
    ctx->CSSetConstantBuffers(kPhotonsCb, 1, &photons_cb);
    ctx->VSSetConstantBuffers(kPhotonsCb, 1, &photons_cb);
    ID3D11SamplerState* samplers[3] = {env_sampler_.Get(), nullptr, point_clamp_.Get()};
    ctx->CSSetSamplers(0, 3, samplers);
    ID3D11ShaderResourceView* profiles = params.light_profiles.empty() ? nullptr : profile_srv_.Get();
    ctx->CSSetShaderResources(kProfileSrv, 1, &profiles);
    ray_scene_.bind_compute(ctx);
    ID3D11ShaderResourceView* depth = caustic_depth_srv_.Get();
    ctx->CSSetShaderResources(kCausticSrvFirst + 1, 1, &depth);
    for (std::size_t i = 0; i < count; ++i) {
        PhotonConstants& p = photons[i];
        const float none[4] = {};
        ctx->ClearRenderTargetView(caustic_rtv_[i].Get(), none);
        ID3D11RenderTargetView* rtv = caustic_rtv_[i].Get();
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        const UINT total = p.grid[0] * p.grid[1];
        for (UINT first = 0; first < total; first += kPhotonBatch) {
            p.first = first;
            p.count = std::min(total - first, kPhotonBatch);
            if (FAILED(ctx->Map(photons_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) break;
            std::memcpy(mapped.pData, &p, sizeof(p));
            ctx->Unmap(photons_cb_.Get(), 0);
            const UINT args[4] = {0, 1, 0, 0};
            ctx->UpdateSubresource(splat_args_.Get(), 0, nullptr, args, 0, 0);
            ID3D11UnorderedAccessView* uavs[2] = {splats_uav_.Get(), splat_args_uav_.Get()};
            const UINT keep[2] = {static_cast<UINT>(-1), static_cast<UINT>(-1)};
            ctx->CSSetUnorderedAccessViews(0, 2, uavs, keep);
            ctx->Dispatch((p.count + kPhotonGroup - 1) / kPhotonGroup, 1, 1);
            uavs[0] = uavs[1] = nullptr;
            ctx->CSSetUnorderedAccessViews(0, 2, uavs, keep);
            ID3D11ShaderResourceView* points = splats_srv_.Get();
            ctx->VSSetShaderResources(kSplatSrv, 1, &points);
            ctx->DrawInstancedIndirect(splat_args_.Get(), 0);
            points = nullptr;
            ctx->VSSetShaderResources(kSplatSrv, 1, &points);
            if (total > kPhotonBatch) ctx->Flush();  // 1 度に渡す仕事が長くなりすぎないように
        }
    }
    ctx->CSSetShader(nullptr, nullptr, 0);
    ID3D11ShaderResourceView* none[1 + kRaySrvs] = {};
    ctx->CSSetShaderResources(kProfileSrv, 1 + kRaySrvs, none);
    ctx->CSSetShaderResources(kCausticSrvFirst + 1, 1, none);
    ID3D11RenderTargetView* no_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
}

void Renderer::wait_for_gpu(ID3D11DeviceContext* ctx, ID3D11Query* query) const {
    const auto start = std::chrono::steady_clock::now();
    while (ctx->GetData(query, nullptr, 0, 0) == S_FALSE) {  // GPU が止められたときは失敗が返るので抜ける
        Sleep(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(2) ? 0 : 1);
    }
}

bool Renderer::render(ID3D11Texture2D* target, const std::vector<DrawItem>& items, const FrameParams& params,
                      RenderReport& report) {
    report = RenderReport{};
    const auto t_start = std::chrono::steady_clock::now();
    if (!target) {
        report.error = L"get_image_texture2d() が null";
        return false;
    }
    target->GetDesc(&report.target_desc);
    if (report.target_desc.Width == 0 || report.target_desc.Height == 0 || report.target_desc.Width > kMaxSize ||
        report.target_desc.Height > kMaxSize) {
        report.error = L"object 画像の大きさが範囲外";
        return false;
    }

    ComPtr<ID3D11Device> device;
    target->GetDevice(&device);
    if (!ensure_device(device.Get(), report)) return false;
    // 高品質の縮小: 内部は出力の ssaa 倍で描く (view_proj も呼び出し側がその大きさで作っている)
    ssaa_ = supersample_scale(params.ssaa, static_cast<int>(report.target_desc.Width),
                              static_cast<int>(report.target_desc.Height), static_cast<int>(kMaxSize));
    report.ssaa_used = ssaa_;
    // 使わなくなった写しの並びを捨てる (値が動いている間は毎フレーム新しい並びになる)
    ++copy_tick_;
    std::erase_if(copy_buffers_, [this](const auto& b) { return b.second.last_used + kCopyKeepRenders < copy_tick_; });
    std::erase_if(picked_copies_, [this](const PickedCopies& p) { return p.buffer.last_used + kCopyKeepRenders < copy_tick_; });
    copies_in_view_ = 0;
    if (ray_traced(params) || traces_crystals(params) || traces_reflections(params)) {
        ray_idle_ = 0;
    } else if ((ray_targets_[0].tex || crystal_light_.tex || reflect_work_.tex) && ++ray_idle_ > kRayKeepRenders) {
        ray_targets_ = {};
        ray_queues_ = RayQueues{};
        ray_first_ = BloomLevel{};
        ray_stop_ = {};
        ray_scene_ = RayScene{};
        release_crystal();
        release_reflection();
    }
    if (draws_fog(params)) {
        fog_idle_ = 0;
    } else if (fog_uav_[0] && ++fog_idle_ > kRayKeepRenders) {
        release_fog();
    }
    if (draws_volumes(params)) {
        volume_idle_ = 0;
    } else if (!volume_cells_.empty() && ++volume_idle_ > kRayKeepRenders) {
        release_volumes();
    }
    if (draws_motes(params)) {
        motes_idle_ = 0;
    } else if (motes_room_ > 0 && ++motes_idle_ > kRayKeepRenders) {
        release_motes();
    }
    if (ray_traced(params) && !ensure_ray_shaders(report.ray_error)) {  // 使えなければ今までの描き方で描く
        FrameParams plain = params;
        plain.ray_passes = 0;
        const std::wstring why = std::move(report.ray_error);
        const bool drawn = render(target, items, plain, report);
        report.ray_error = why;
        return drawn;
    }
    // 重ねる MSAA は内部の大きさが大きいぶん下げる (GPU メモリを使いすぎない)。レイトレーシングは描くたびに縁をずらすので要らない
    const int msaa = ray_traced(params) ? 1
                                        : supersample_msaa(params.msaa, ssaa_, static_cast<int>(report.target_desc.Width),
                                                           static_cast<int>(report.target_desc.Height));
    if (!ensure_targets(report.target_desc.Width * static_cast<UINT>(ssaa_), report.target_desc.Height * static_cast<UINT>(ssaa_),
                        msaa, report)) {
        return false;
    }
    {
        const auto te = std::chrono::steady_clock::now();
        if (!ensure_environment(params.environment ? *params.environment : default_environment(), report)) return false;
        ensure_sky(params);
        if (report.env_upload_ms >= 0.0)
            report.env_upload_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - te).count();
    }
    if (!ensure_light_profiles(params.light_profiles, report)) return false;

    ComPtr<ID3D11DeviceContext> ctx;
    device->GetImmediateContext(&ctx);
    ComPtr<ID3D11DeviceContext1> ctx1;
    ctx.As(&ctx1);

    StateSnapshot before;
    before.capture(ctx.Get());

    bool ok = false;
    if (params.guard == StateGuard::Swap && ctx1 && state_) {
        report.guard_used = StateGuard::Swap;
        ComPtr<ID3DDeviceContextState> host_state;
        ctx1->SwapDeviceContextState(state_.Get(), &host_state);
        ok = draw_scene(ctx.Get(), target, items, params, report);
        ctx->ClearState();  // 自前の状態に本体のリソースを残さない (ClearState は今の=自前の状態だけを消す)
        ctx1->SwapDeviceContextState(host_state.Get(), nullptr);
    } else {
        report.guard_used = StateGuard::Manual;
        ManualStateBackup backup(ctx.Get());
        ok = draw_scene(ctx.Get(), target, items, params, report);
    }

    StateSnapshot after;
    after.capture(ctx.Get());
    report.state_diff = before.diff(after);
    report.state_unchanged = report.state_diff.empty();

    if (ok && report.ray_passes > 0) {
        // 長い仕事なので、Windows に GPU を止められていないかを見る (止められると本体の描画も止まる。理由をログに残す)
        if (const HRESULT hr = device->GetDeviceRemovedReason(); FAILED(hr)) {
            report.error = hr_text(L"レイトレーシングの途中で GPU が止まりました", hr);
            ok = false;
        }
    }
    const auto t_submitted = std::chrono::steady_clock::now();
    report.copies_in_view = copies_in_view_;
    report.submit_ms = std::chrono::duration<double, std::milli>(t_submitted - t_start).count();
    if (ok && params.measure_gpu) {
        // GPU の完了を待つ (最大 500ms。レイトレーシングは長くかかるので 2 分)。検証用なので待つ。本番では次のフレームで読むなど待たない形にする
        const auto limit = std::chrono::milliseconds(report.ray_passes > 0 ? 120000 : 500);
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
        const auto start = std::chrono::steady_clock::now();
        HRESULT hr = S_FALSE;
        while ((hr = ctx->GetData(q_disjoint_.Get(), &disjoint, sizeof(disjoint), 0)) == S_FALSE) {
            if (std::chrono::steady_clock::now() - start > limit) break;
            Sleep(report.ray_passes > 0 ? 1 : 0);
        }
        UINT64 t0 = 0, t1 = 0;
        if (hr == S_OK && !disjoint.Disjoint && disjoint.Frequency > 0 &&
            ctx->GetData(q_begin_.Get(), &t0, sizeof(t0), 0) == S_OK &&
            ctx->GetData(q_end_.Get(), &t1, sizeof(t1), 0) == S_OK && t1 >= t0) {
            const double to_ms = 1000.0 / static_cast<double>(disjoint.Frequency);
            report.gpu_ms = static_cast<double>(t1 - t0) * to_ms;
            UINT64 at[3] = {};
            bool timed = report.ray_passes > 1;
            for (std::size_t i = 0; timed && i < ray_times_.size(); ++i) timed = ctx->GetData(ray_times_[i].Get(), &at[i], sizeof(at[i]), 0) == S_OK;
            if (timed && at[1] >= at[0] && at[2] >= at[1]) {
                report.ray_surface_ms = static_cast<double>(at[1] - at[0]) * to_ms;
                report.ray_trace_ms = static_cast<double>(at[2] - at[1]) * to_ms;
            }
        }
        report.wait_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_submitted).count();
    }
    report.ok = ok;
    return ok;
}

}  // namespace text3d::win
