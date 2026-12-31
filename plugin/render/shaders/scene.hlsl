// B方式: メッシュを描くシェーダ (vsmain / psmain, シェーダモデル 5.0)
//
// 座標は core と同じ x右/y下/z奥 (ワールド = 3Dテキストのオブジェクト座標)。「上」は -y。
// 色の計算はリニアで行い、最後の変換パス (post.hlsl) でトーンマップとガンマをかける。
//
// 明るさの式は core の shade_surface() (core/src/lighting.cpp) を写したもの。式を変えるときは両方をそろえる。
// ライト 1 つの届く光 (sample_light) は core の scene3d::sample_light (core/src/scene3d/light.cpp) を写したもの。
// ライトの影 (shadow_visibility) は core の scene3d::shadow_visibility (core/src/scene3d/shadow.cpp) を写したもの。
// 環境マップは core の prefilter_environment() で作った正距円筒図法の HDR 画像で、
// env_map のミップ i が粗さ (i + 1) / env_max_level に対応する。粗さ 0 は env_mirror (core/include/text3d/environment.hpp)。
//
// TEXTURES を定義すると、質感の画像 (M1-5) を読む版になる。画像の無い質感は定義しない版で描く
// (見た目も速さも前と同じ。切り抜きの clip があると GPU が奥の画素を先に捨てられないので分ける)。
// STYLES も定義すると、シェーダーの種類 (M2-26。トゥーンなど) も描く版になる。式は core の surface_shader.cpp を写したもの。
// 標準だけの物は今までの版で描く (コンパイルの時間も描く速さも変えない)
// RAYS も定義すると、レイトレーシング (M2-34) で最初に見える面を描く版になる: 周りから来る光は足さずに、返す割合だけを
// 求める (光は raytrace.hlsl が光線で集める)。ライトの影も、影のスライスでなく光線で調べる
// REFLECT_SURFACE・REFLECT_DRAW も定義すると、映り込み (M2-39。reflect.hlsl) の版になる: 映り込む面を書くだけ・
// 環境の光のうち物に遮られた分を、映った物の色に置き換えて描く
// FOG_VOLUME を定義すると、霧 (M2-54) の格子を作る版 (fog_volume.hlsl) になる
// VOLUME を定義すると、煙・雲 (M2-55) を描く版 (volume.hlsl) になる
// MOTES を定義すると、空気中の浮遊物 (M2-56) を描く版 (motes.hlsl) になる
struct Material {
    float3 base_color;  float metallic;
    float roughness;    float3 emission;  // 発光 (リニア HDR。core の PbrMaterial::emission)
    // クリスタル (core の PbrMaterial::transmission / ior / dispersion / see_through)
    float transmission; float ior;     float dispersion; float see_through;
    // M1-2: 出力のαの倍率 (core の material_alpha。不透明 1、半透明は不透明度)・スペキュラー (非金属の F0 の倍率)・屈折の強さ
    float opacity;      float specular; float refraction; uint projection;  // projection: 画像の貼り方 (0 UV, 1 平面, 2 三面投影。M1-4)
    float thickness;    float emission_edge;  // 厚み (px。core の volume_absorption。M1-6)・フレネルの発光 (M1-8)
    float iridescence;  float film_thickness;  // 虹色の強さ・膜の厚さ (nm。core の iridescent_f0。M1-9)
};

// シェーダーの種類 (core の ShaderType)・種類の色と値 (core の PbrMaterial::shader_color・shader_params。M2-26)。
// STYLES の版だけが読む。Material に入れないのは、標準の版を遅くしないため
struct Style {
    float3 color; uint type;
    float4 params;
};

// 傷や模様 (core の SurfacePattern)。type 0 ならなし。scale は文字の座標の px、angle は度
struct Pattern {
    uint type;    uint mask;    float strength; float scale;
    float3 color; float angle;
};

// ライト (core の scene3d::ShadeLight)。type: 0 ディレクショナル, 1 ポイント, 2 スポット, 3 エリア。
// flags: bit 0 = エリアが円、bit 8〜15 = 減衰 (0 なし, 1 なめらか, 2 逆 2 乗)、bit 16〜 = 配光の番号 + 1 (0 なら使わない。M2-23)
// half_right・half_up: エリアは面の中心から右端・上端まで。配光を使うポイント・スポットは右・上の向き (長さ 1)
// 影: shadow_first = 最初のスライス (-1 なら影なし。ポイントは続く 6 枚)、暗さ (0〜1)、光る所の半径 (ディレクショナルは tan)
struct Light {
    float3 radiance;   uint type;
    float3 position;   uint flags;
    float3 forward;    float radius;
    float3 half_right; float falloff_distance;
    float3 half_up;    float cos_outer;
    float cos_inner;   int shadow_first;  float shadow_darkness; float source_radius;
};

// 変形 (S6-5。struct Deform と apply_deform)
#include "deform.hlsl"
// 写し (散布 M2-49)
#include "copies.hlsl"

cbuffer Scene : register(b0) {
    row_major float4x4 world_view_proj;
    row_major float4x4 world;
    float3 eye_pos;      float exposure;
    float env_rotation;  float env_intensity; uint view_mode; uint light_count;
    float env_max_level; float3 ambient;  // 環境光の合計 (拡散に足す)
    Light lights[32];  // core の scene3d::kMaxLights
    // 縁の番号 (0 = 文字, 1〜8 = 縁取り) * 4 + 面 (0 前面, 1 ベベル, 2 側面, 3 背面)。core の mesh_material_slot
    Material materials[36];
    // item_flags: bit 0 影を受ける、bit 1 影だけ、bit 2 レンズの位置をずらして描いている、bit 8〜15 最初の奥行きの区切り、bit 16〜23 区切りの数
    // copy_count: 写しの数 (copies.hlsl。0 なら写しでなく 1 つ)
    uint item_flags;     uint copy_count;     uint2 item_pad;
    // 変形 (S6-5)。上から順に掛ける。deform_eps: 法線を求めるときにずらす距離
    Deform deforms[8];
    uint deform_count;   float deform_eps;
    // 平面・三面投影の範囲 (core の ProjectionFrame。M1-4)
    float proj_inv_planar; float proj_inv_box;
    float3 proj_center;
    uint deform_in_group;  // くり抜き・合体のグループの変形 (M2-17): deform_to で移した座標で変形し、deform_from で戻す
    float4 deform_to[3];
    float4 deform_from[3];
    // 後ろの物の屈折 (M1-6)
    row_major float4x4 view_proj;
    float4 copy_info;  // xy: 1 / 写しの大きさ、z: 一番粗いミップの段、w: 写しの幅
    // 環境の詳しい調節 (core の EnvAdjust。M2-21)
    float4 env_tilt[3];    // 傾きの行列の行 (core の environment_tilt)
    float3 env_tint;       float env_saturation;
    float env_contrast;    float env_inv_average; float env_reflection; float env_diffuse;
    uint env_flags;        uint3 env_pad;  // bit 0 傾きあり、bit 1 色の調節あり
    float4 frame_info;     // 出力の枠 (M2-66): xy 左上 (px)、z 1 / 高さ、w 幅。エディタの視点のほかは、絵の全体
};

// 文字の質感の効果 1 組 (M2-79。core の TextEffectParams。docs/m3-text.md)。文字でない物は全部 0 (効果なし)。
// 表 (StructuredBuffer) の 1 つは 2048 バイトまでなので、文字ごとの質感だけを分けてある。どちらも 16 バイトの境目に揃える
struct TextEffects {
    // シャイン (core/include/text3d/shine.hpp)。shine_strength 0 ならなし
    float2 shine_dir;     float shine_center;   float shine_width;
    float3 shine_color;   float shine_softness;
    float shine_strength; uint shine_mask;      float2 shine_pad;
    Pattern patterns[4];  // core の kMaxSurfacePatterns
    // 多色グラデーション (core/include/text3d/gradient.hpp)。grad_count 0 ならなし
    float4 grad_stops[8];   // rgb = 色 (リニア), a = 位置 (0〜1)。位置の小さい順
    float2 grad_dir;      uint grad_count;  uint grad_mask;
    float4 grad_whole;    // 「文字列全体」の範囲 (lo.xy, hi.xy)
    uint grad_blend;      uint grad_range;  float2 grad_pad;  // 0 掛ける / 1 置き換える、0 全体 / 1 文字ごと
    // 虹色の映り込み (core/include/text3d/iridescence.hpp)。iri_strength 0 ならなし
    float iri_strength;   float iri_thickness; float iri_variation; float iri_scale;
    uint iri_mask;        float3 iri_pad;
    // 文字本体の発光 (core/include/text3d/text_glow.hpp)。glow_strength 0 ならなし。点滅は CPU で掛けてある
    float3 glow_color;    float glow_strength;
    uint glow_mask;       uint glow_mode;      float2 glow_pad;  // 0 指定の色 / 1 面の色
    // 側面の溝 (core/include/text3d/side_groove.hpp)。[縁の番号 (0 = 文字, 1〜4 = 縁取り。5 本目からは 4 と同じ)]
    uint4 groove_info[5];    // 本数 (0 ならなし), 当てる面のビット, 底まで切るか, 底の質感が 1 つ内側と同じか
    float4 groove_shape[5];  // 幅, 深さ, 暗さ, -
    float4 groove_range[5];  // 縁ごとの側面の奥行きの範囲 (z0, z1)。core の TextMesh::side_z
    Material groove_mats[5]; // 底まで切った溝の底の質感 (1 つ内側と同じでないとき)
    // 縁取りごとのグラデーション ([i] = 縁取り i + 1)。縁取りの面では文字のグラデーションより優先する
    float4 bgrad_stops[32];  // [縁取り * 8 + k]。rgb = 色, a = 位置
    float4 bgrad_box[4];     // 範囲 = 縁取りの外接矩形 (lo.xy, hi.xy)
    float4 bgrad_dir[4];     // 向き (xy)
    uint4 bgrad_info[4];     // 色の数 (0 ならなし), 当てる面のビット, 0 掛ける / 1 置き換える, 発光の強さ (asfloat)
};
// 文字ごとの質感 (core/include/text3d/letter_material.hpp)
struct LetterEffects {
    Material mats[12];  // [(番号 - 1) * 4 + 面 (0 前面, 1 ベベル, 2 側面, 3 背面)]
    uint4 flags;        // x: 文字のグラデーションも掛けるか (ビット 番号 - 1)
    uint4 ids[32];      // 文字列での位置ごとの番号 (0 = 変えない)。4 ビットずつ、1 つの uint に 8 文字
};
// FX・LETTER_FX = 今の面に当てる組。物を描く版は、描く物の組 (b11) が 1 つ置いてある。
// 光線の先を調べる版は、当たった物ごとに違うので、使う組を全部並べた表を番号で引く (effect_set は raytrace.hlsl の ray_surface が決める)
#if defined(CRYSTAL) || defined(CAUSTICS) || defined(REFLECT) || defined(RAY_HITS)
#define EFFECT_TABLE
StructuredBuffer<TextEffects> effect_table : register(t37);
StructuredBuffer<LetterEffects> letter_table : register(t38);
static uint effect_set;
#define FX effect_table[effect_set]
#define LETTER_FX letter_table[effect_set]
#else
cbuffer ItemEffects : register(b11) {
    TextEffects item_effects;
    LetterEffects item_letters;
};
#define FX item_effects
#define LETTER_FX item_letters
#endif

// ライトの影のスライス (core の scene3d::ShadowSlice)。flags: bit 0 正射影、bit 1 何も写らない (影なし)
struct ShadowSlice {
    row_major float4x4 mat;  // ワールド → スライスのクリップ
    float near_z; float far_z; float scale; uint flags;  // scale: 正射影は幅、透視は 2 × tan(画角の半分)
};
cbuffer Shadows : register(b1) {
    ShadowSlice shadow_slices[48];  // core の 影を落とすライト 8 個 × 6 面
    float4 shadow_info;             // x: 縦横 (px)、y: 1 / 縦横
};

// 範囲ごとの質感 (M1-2。読み込んだモデルの 37 個目以降の質感)。range_use 0 なら頂点の面の枠 (materials[]) の値
cbuffer Range : register(b2) {
    Material range_mat;
    uint range_use;
    uint range_refract;  // 1 = 後ろの絵の写し (scene_copy) を読み、混ぜた結果をそのまま書く (M1-6)、2 = 中を通る光は crystal_light を読む (M2-35)
    uint range_reflect;  // 映り込み (M2-39。REFLECT_DRAW の版だけが読む): 1 = 物の色を足す、2 = 物が映る画素だけを描き直す
    uint range_pad;
    Style range_style;
};

#if defined(LENS) || defined(REFLECT)
// 被写界深度の高品質 (M2-25d): レンズの位置をずらした投影 (core の dof_lens_slabs・dof_lens_views)。
// 奥行きの区切りごとに 1 回ずつ描き (インスタンス)、区切りの外は切り落とす
cbuffer Lens : register(b5) {
    float4 lens_slabs[12];  // 奥行きの範囲 (x〜y)、ぼけの半径 = z + w ÷ 奥行き (出力の px)
    float2 lens_at;         // レンズの位置 (半径 1 px あたりの、クリップ座標のずれ)
    float2 lens_jitter;     // 縁をなめらかにするずれ (クリップ座標)
};
#endif

#ifdef STYLES
cbuffer Styles : register(b4) {  // Material の配列と同じ並び
    Style styles[36];
    Style groove_styles[5];
    Style letter_styles[12];
};
#endif

Texture2D<float4> env_map : register(t0);
SamplerState env_sampler : register(s0);  // 線形補間、U は折り返し、V は端で止める
Texture2D<float4> env_mirror : register(t3);     // 鏡 (粗さ 0) の環境。ミップはふつうの縮小 (core の EnvMips::mirror_mips)
SamplerState mirror_sampler : register(s12);     // 異方性フィルタ (core の kEnvAnisotropy)、U は折り返し、V は端で止める
Texture2DArray<float> shadow_map : register(t1);
SamplerComparisonState shadow_cmp : register(s1);  // 比べて 2×2 を線形補間 (LESS_EQUAL、端で止める)
SamplerState shadow_point : register(s2);          // 遮る物を探す (Gather、端で止める)
Texture2DArray<float> light_profiles : register(t13);  // 配光 (IES。core の LightProfile::table。横 = まわりの角度、縦 = 中心からの角度)
Texture2D<float4> crystal_light : register(t19);  // クリスタルの中を通る光 (crystal.hlsl の結果。M2-35)
Texture2D<float4> scene_copy : register(t2);  // ここまでに描いた絵の写し (乗算済み・露出済み、ミップ付き。M1-6)

// クリスタルを通ったライトの光 (M2-37。core の caustics.hpp): ライトから見た絵。値 = 届いた光 ÷ 何も遮らないときの光
struct CausticView {
    row_major float4x4 mat;  // ワールド → 絵のクリップ
    float texel;             // 1 px の幅 (透視は奥行き 1 あたり)
    float strength;          // 光の強さ (ライトの「集光模様」)
    uint ortho; uint pad;
};
cbuffer Caustics : register(b8) {
    CausticView caustic_views[8];  // core の scene3d::kMaxShadowLights
    uint4 caustic_of[8];           // ライトの番号 → caustic_views の番号 + 1 (0 なら無し)
};
Texture2DArray<float4> caustic_map : register(t26);
Texture2DArray<float> caustic_depth : register(t27);  // ライトから見て初めの、ガラスでない面の奥行き

// 霧 (M2-54)
#include "fog.hlsl"

#ifdef TEXTURES
#include "texture_maps.hlsl"
#endif

#ifdef RAYS
// 最初に見える面が、周りから来る光をどれだけ返すか (psmain が求め、raytrace.hlsl の psrays が絵に書く)
struct RayLobes {
    float3 reflected;  // 鏡の向きから来る光に掛ける色と、映り込む面の向き・粗さ
    float3 reflect_n;
    float reflect_rough;
    float3 diffused;   // まわりじゅうから来る光に掛ける色と、その面の向き
    float3 base_n;
    float rough;
    float through;     // 屈折して中へ入る割合
    Material glass;    // 中へ入った先の質感
};
static RayLobes ray_lobes;
static float3 ray_ng;   // 面の本当の向き (視点側)
static uint ray_pixel;  // 画素ごとのくじの種
float ray_light_visibility(Light l, float3 p);  // ライトの光が届くか (1 か 0)
float ray_lottery(uint use);                    // くじ (0 以上 1 未満)。use: 使い道ごとの番号
#endif

#if defined(REFLECT_SURFACE) || defined(REFLECT_DRAW)
static float reflect_share, reflect_rough;  // 映り込みを使う割合と、映り込む面の粗さ・向き (psmain が求める)
static float3 reflect_n;
float4 object_reflection(float3 p, float3 n, float2 px, float pixel);
#endif

struct VSIn {
    float3 pos  : POSITION;
    float3 nrm  : NORMAL;
    uint   face : FACEID;
    float3 rest : RESTPOS;      // 文字アニメで動かす前の位置
    float4 gbox : GLYPHBOX;     // 文字の外接矩形 (lo.xy, hi.xy)
    uint letter : LETTER;       // 文字列での位置 (文字ごとの質感)
    float2 uv   : TEXCOORD;     // 画像の座標 (M1-4。u 右・v 下、0〜1 が 1 枚)
};

struct VSOut {
    float4 pos  : SV_Position;
    float3 wpos : WORLDPOS;
    float3 opos : OBJPOS;  // 文字の座標 (回転前)。シャインの帯・模様を測る
    float3 onrm : OBJNORMAL;  // 文字の座標の法線 (回転前)。模様で傾けてから world で回す
    float3 nrm  : NORMAL;
    nointerpolation uint face : FACEID;
    float3 rest : RESTPOS;
    nointerpolation float4 gbox : GLYPHBOX;
    nointerpolation uint letter : LETTER;
    nointerpolation uint copy : COPY;  // 写しの番号
    float2 uv   : TEXCOORD;
#ifdef LENS
    float2 clip : SV_ClipDistance;
#endif
};

// 重ねた変形 (core の scene3d::deform_point と同じ)
float3 deform_point(float3 p) {
    for (uint k = 0u; k < deform_count; ++k) p = apply_deform(deforms[k], p);
    return p;
}

// 変形した点 p0 と法線 (2 つの接線を変形して外積。core の deform_normal と同じ)。
// 3 点を繰り返しで計算する (並べて書くと、変形の式が 3 回展開されてコンパイルが 2 倍かかる)
float3 deform_normal(float3 p, float3 n, out float3 p0) {
    float3 ref = abs(n.x) < 0.9 ? float3(1.0, 0.0, 0.0) : float3(0.0, 1.0, 0.0);
    float3 t1 = normalize(cross(n, ref));
    float3 t2 = cross(n, t1);
    p0 = 0.0;
    float3 a = 0.0, b = 0.0;
    [loop] for (uint k = 0u; k < 3u; ++k) {
        float3 q = deform_point(p + (k == 1u ? t1 * deform_eps : k == 2u ? t2 * deform_eps : 0.0));
        if (k == 0u) p0 = q;
        else if (k == 1u) a = q - p0;
        else b = q - p0;
    }
    float3 c = cross(a, b);
    float len = length(c);
    return len > 1e-12 ? c / len : n;
}

// くり抜き・合体のグループの変形 (M2-17): 形の座標 ↔ 変形する座標
float3 to_deform_space(float3 p) {
    float4 q = float4(p, 1.0);
    return deform_in_group != 0u ? float3(dot(deform_to[0], q), dot(deform_to[1], q), dot(deform_to[2], q)) : p;
}
float3 from_deform_space(float3 p) {
    float4 q = float4(p, 1.0);
    return deform_in_group != 0u ? float3(dot(deform_from[0], q), dot(deform_from[1], q), dot(deform_from[2], q)) : p;
}

VSOut vsmain(VSIn i, uint instance : SV_InstanceID) {
    VSOut o;
    // 描く番号 = 写しの番号 × 奥行きの区切りの数 + 区切り (混ぜて重ねる写しを、区切りごとでなく写しごとに奥から重ねる)
#ifdef LENS
    uint slabs = max((item_flags >> 16) & 255u, 1u);
    uint copy = instance / slabs;
#else
    uint copy = instance;
#endif
    float3 pos = i.pos, nrm = i.nrm;
    if (deform_count > 0u) {
        float3 p = to_deform_space(i.pos), n = i.nrm;
        // 法線は面に垂直なまま移す (行列 A で移した点の法線は、A の逆行列を転置したもので移る)
        if (deform_in_group != 0u) n = deform_from[0].xyz * n.x + deform_from[1].xyz * n.y + deform_from[2].xyz * n.z;
        nrm = deform_normal(p, normalize(n), pos);
        if (deform_in_group != 0u) nrm = normalize(deform_to[0].xyz * nrm.x + deform_to[1].xyz * nrm.y + deform_to[2].xyz * nrm.z);
        pos = from_deform_space(pos);
    }
    float3 object_nrm = nrm;
    [branch] if (copy_count > 0u) {
        pos = copy_point(copy, pos);
        nrm = normalize(copy_normal(copy, nrm));
    }
    o.pos  = mul(world_view_proj, float4(pos, 1.0));
#ifdef LENS
    float4 slab = lens_slabs[min(((item_flags >> 8) & 255u) + instance % slabs, 11u)];
    o.clip = float2(o.pos.w - slab.x, slab.y - o.pos.w);
    o.pos.xy += (slab.z * o.pos.w + slab.w) * lens_at + lens_jitter * o.pos.w;
#endif
    o.wpos = mul(world, float4(pos, 1.0)).xyz;
    o.opos = i.pos;  // シャイン・模様は変形する前の位置で (形に貼り付く)
    o.onrm = object_nrm;
    o.nrm  = mul((float3x3)world, nrm);
    o.face = i.face;
    o.rest = i.rest;
    o.gbox = i.gbox;
    o.letter = i.letter;
    o.copy = copy;
    o.uv = i.uv;
    return o;
}

// 形の座標の法線を、写しと world で回す
float3 to_world_normal(float3 n, uint copy) {
    [branch] if (copy_count > 0u) n = copy_normal(copy, n);
    return normalize(mul((float3x3)world, n));
}

static const float PI = 3.14159265;

// 材質の番号 → 面を選ぶビットの番号 (core の effect_slot と同じ。5 本目以降の縁取りは 4 本目と同じビット)
uint effect_slot(uint slot) { return min(slot / 4u, 4u) * 4u + (slot % 4u); }
bool slot_on(uint mask, uint slot) { return ((mask >> effect_slot(slot)) & 1u) != 0u; }

// FaceGroup → 材質の番号 (core の face_material_slot と同じ)
uint material_slot(uint group) {
    if (group == 1 || group == 3) return 1;  // 前面側・背面側のベベル
    if (group == 2) return 2;                // 側面
    if (group == 4) return 3;                // 背面
    return 0;                                // 前面
}

// 頂点の face (group | segment << 8 | layer << 16) → 材質の番号 (core の mesh_material_slot と同じ)
uint mesh_material_slot(uint face) {
    uint layer = min((face >> 16) & 0xff, 8u);
    return layer * 4 + material_slot(face & 0xff);
}

// 環境の回転 (縦軸まわり、core の rotate_environment_direction と同じ) と傾き (core の environment_direction)
float3 rotate_env(float3 d) {
    float s = sin(env_rotation), c = cos(env_rotation);
    d = float3(c * d.x + s * d.z, d.y, -s * d.x + c * d.z);
    [branch] if ((env_flags & 1u) != 0u) d = float3(dot(env_tilt[0].xyz, d), dot(env_tilt[1].xyz, d), dot(env_tilt[2].xyz, d));
    return d;
}

// 向き → 正距円筒図法の座標 (core の direction_to_equirect と同じ)
float2 env_uv(float3 d) {
    d = normalize(d);
    float up = clamp(-d.y, -1.0, 1.0);
    float az = (d.x == 0.0 && d.z == 0.0) ? 0.0 : atan2(d.x, -d.z);  // 真上・真下は atan2(0, 0) = NaN になる
    return float2(az / (2.0 * PI) + 0.5, acos(up) / PI);
}

// 読んだ景色の コントラスト → 彩度 → 色 (core の adjust_environment_color。background.hlsl にも同じものがある)
float3 adjust_env(float3 c) {
    [branch] if ((env_flags & 2u) != 0u) {
        const float3 w = float3(0.2126, 0.7152, 0.0722);
        c *= min(pow(max(dot(c, w), 1e-4) * env_inv_average, env_contrast - 1.0), 16.0);
        c = max(lerp(dot(c, w).xxx, c, env_saturation), 0.0) * env_tint;
    }
    return c;
}

// 描く先 (16 ビット浮動小数点) に入る明るさにする: 数でない値は 0、上限を超える色は 3 色を同じ割合で下げる。
// 上限は、半透明の面が何枚か重なって足されても無限大 (65504 の上) にならない大きさ (background.hlsl と同じ)
static const float LIGHT_MAX = 8192.0;
float3 fit_light(float3 c) {
    c = min(max(c, 0.0), 1e30);
    return c * (LIGHT_MAX / max(max(c.r, max(c.g, c.b)), LIGHT_MAX));
}

// 一番ぼかした環境 (拡散の周りの光)
float3 sample_env_diffuse(float3 d) {
    return adjust_env(env_map.SampleLevel(env_sampler, env_uv(rotate_env(d)), env_max_level - 1.0).rgb) * (env_intensity * env_diffuse);
}

// 向き d が dd だけ変わるときの env_uv の変化 (core の equirect_gradient)
float2 env_uv_gradient(float3 d, float3 dd) {
    float inv = rsqrt(max(d.x * d.x + d.z * d.z, 1e-6));
    return float2((d.x * dd.z - d.z * dd.x) * inv * min(inv, 4.0) / (2.0 * PI), dd.y * inv / PI);
}

// 映り込み・屈折用: 鏡の段は、1 画素が映す範囲 (dx・dy = 隣の画素との向きの差) をならして読む (小さな鏡面のちらつき対策。
// core の EnvMips::sample の footprint 付き)。env_map は粗さ 1 段目からなので、段は 1 つずれる
float3 sample_env_footprint(float3 d, float3 dx, float3 dy, float rough) {
    d = normalize(rotate_env(d));
    float2 uv = env_uv(d);
    float lv = saturate(rough) * env_max_level;
    float3 c = env_map.SampleLevel(env_sampler, uv, max(lv - 1.0, 0.0)).rgb;
    [branch] if (lv < 1.0) {
        float2 gx = env_uv_gradient(d, rotate_env(dx)), gy = env_uv_gradient(d, rotate_env(dy));
        c = lerp(env_mirror.SampleGrad(mirror_sampler, uv, gx, gy).rgb, c, lv);
    }
    return adjust_env(c) * env_intensity;
}

// Karis の環境 BRDF 近似 (core の env_brdf_approx と同じ)
float3 env_brdf_approx(float3 f0, float rough, float n_dot_v) {
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = rough * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * n_dot_v)) * r.x + r.y;
    float2 ab = float2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

float ggx_distribution(float n_dot_h, float rough) {
    float a = max(rough * rough, 0.002);
    float a2 = a * a;
    float d = n_dot_h * n_dot_h * (a2 - 1.0) + 1.0;
    return a2 / (PI * d * d);
}

float3 face_debug_color(uint face) {
    uint group = face & 0xff;
    uint seg = (face >> 8) & 0xff;
    float3 c[5] = { float3(1, 1, 1), float3(1, 0.6, 0.1), float3(0.2, 0.5, 1), float3(0.2, 0.9, 0.3), float3(0.8, 0.2, 0.8) };
    uint layer = (face >> 16) & 0xff;
    float shade = (1.0 - 0.08 * (seg % 4)) * (1.0 - 0.15 * min(layer, 4u));
    return c[min(group, 4u)] * shade;
}

// face の上位 8 ビット = 透明度 (0 = 不透明, 255 = 透明)。文字アニメの不透明度 (renderer_meshes.cpp の to_gpu_vertices)
float face_alpha(uint face) {
    return 1.0 - float((face >> 24) & 0xff) / 255.0;
}

// シャインの帯の明るさ (core の shine_profile と同じ)
float3 shine_light(float3 p, uint slot) {
    if (FX.shine_strength <= 0.0 || !slot_on(FX.shine_mask, slot)) return float3(0, 0, 0);
    float half_w = max(FX.shine_width, 0.0) * 0.5;
    if (half_w <= 0.0) return float3(0, 0, 0);
    float d = abs(dot(p.xy, FX.shine_dir) - FX.shine_center);
    float inner = half_w * (1.0 - saturate(FX.shine_softness));
    float t = saturate((d - inner) / max(half_w - inner, 1e-3));
    return FX.shine_color * (FX.shine_strength * (1.0 - t * t * (3.0 - 2.0 * t)));
}

// ---- クリスタル (core の dielectric_f0 / transmission_terms / shade_surface と同じ) ----
static const float REFRACTION_BOOST = 3.0;   // core の kRefractionBoost
static const float CRYSTAL_BEND_START = 0.12;  // core の kCrystalBendStart
static const float CRYSTAL_BEND_FULL = 0.35;   // core の kCrystalBendFull
static const float ABSORPTION_DISTANCE = 100.0;  // core の kAbsorptionDistance
static const float VOLUME_FULL = 20.0;           // core の kVolumeFull

float dielectric_f0(float ior) {
    float i = clamp(ior, 1.0, 4.0);
    float r = (i - 1.0) / (i + 1.0);
    return r * r;
}

// 質感の非金属の F0 (core の dielectric_specular_f0。スペキュラーを掛けて 1 まで)
float dielectric_specular_f0(Material m) { return min(dielectric_f0(m.ior) * m.specular, 1.0); }

// 表面から中へ屈折する向き (core の refract_into)。V は表面から視点へ
float3 refract_into(float3 V, float3 N, float eta) {
    float cos_i = dot(N, V);
    float k = 1.0 - eta * eta * (1.0 - cos_i * cos_i);
    if (k < 0.0) return -V;
    return normalize(-V * eta + N * (eta * cos_i - sqrt(k)));
}

// 厚みの吸収 (core の volume_absorption)
float3 volume_absorption(Material m, float3 N, float3 V) {
    float eta = 1.0 / clamp(m.ior, 1.0, 4.0);
    float n_dot_v = saturate(dot(N, V));
    float cos_t = sqrt(max(1.0 - eta * eta * (1.0 - n_dot_v * n_dot_v), 0.0));
    return pow(saturate(m.base_color), m.thickness / (ABSORPTION_DISTANCE * max(cos_t, 0.1)));
}

// rgb = 屈折した環境に掛ける色 (core の TransmissionTerms::env_color)、a = 出力のα (覆う割合)。
// cov: 屈折した先にシーンの物がある割合、scene_color: その色に掛ける色 (M1-6)
float4 transmission_terms(Material m, float3 N, float3 V, float cov, out float3 scene_color) {
    scene_color = float3(0.0, 0.0, 0.0);
    float trans = saturate(m.transmission) * (1.0 - saturate(m.metallic));
    if (trans <= 0.0) return float4(0.0, 0.0, 0.0, 1.0);
    float ior = clamp(m.ior, 1.0, 4.0);
    float f0 = dielectric_specular_f0(m);
    float fresnel = f0 + (1.0 - f0) * pow(1.0 - saturate(dot(N, V)), 5.0);
    float bend = length(refract_into(V, N, 1.0 / ior) + V) * m.refraction;
    float b = saturate((bend - CRYSTAL_BEND_START) / (CRYSTAL_BEND_FULL - CRYSTAL_BEND_START));
    float see = saturate(m.see_through) * (1.0 - b * b * (3.0 - 2.0 * b));
    float passed = trans * (1.0 - fresnel);  // pass は HLSL の予約語
    float see_scene = lerp(see, saturate(m.see_through), saturate(m.thickness / VOLUME_FULL));
    float w = passed * (1.0 - see * (1.0 - cov) - see_scene * cov), s = passed * see * (1.0 - cov);
    float3 k = float3(w, w, w);
    if (m.thickness > 0.0) {
        // 後ろの映像は一番吸収される色の割合だけ透かし、ほかの色の残りは環境の光で補う (αは色ごとに変えられない)
        float3 a = volume_absorption(m, N, V);
        float through = min(a.r, min(a.g, a.b));
        k = a * w + (a - through) * s;
        s *= through;
        scene_color = a * (passed * see_scene);
    }
    return float4(m.base_color * k, 1.0 - s);
}

// refraction: 屈折の強さ (0 = まっすぐ透ける。core の shade_surface と同じ)
// 中へ屈折した向き (core の refracted_direction)
float3 refracted_direction(float3 V, float3 N, float ior, float refraction) {
    float3 t0 = refract_into(V, N, 1.0 / max(ior, 1.0));
    return normalize(-V + (t0 + V) * (REFRACTION_BOOST * refraction));
}

float3 crystal_through(float3 V, float3 N, float ior, float rough, float refraction, float3 dx, float3 dy) {
    return sample_env_footprint(refracted_direction(V, N, ior, refraction), dx, dy, rough);
}

// 今の画素が、レンズの位置をずらした分だけ動いた量 (写しの座標。M2-25d)。抜ける点も同じだけ動くとみなす
static float2 lens_shift = float2(0.0, 0.0);

// 光が形を抜ける点 (core の refraction_exit) の画面の位置で、後ろの絵の写しを読む (M1-6)。lod: core の refraction_level。
// 粗いときはミップの四角い升目が見えないよう、升目の半分ずらした 4 点をならす
float4 scene_behind(float3 P, float3 V, float3 N, Material m, float ior, float lod) {
    float4 c = mul(view_proj, float4(P + refracted_direction(V, N, ior, m.refraction) * m.thickness, 1.0));
    float2 uv = 0.5 + float2(0.5, -0.5) * c.xy / max(c.w, 1e-3) + lens_shift;
    float2 e = copy_info.xy * (0.5 * exp2(lod)) * saturate(lod);
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    [loop] for (uint k = 0u; k < 4u; ++k) {
        float2 at = uv + e * float2((k & 1u) != 0u ? 1.0 : -1.0, (k & 2u) != 0u ? 1.0 : -1.0);
        sum += scene_copy.SampleLevel(env_sampler, clamp(at, copy_info.xy * 0.5, 1.0 - copy_info.xy * 0.5), lod);
    }
    return sum * 0.25;
}

// クリスタルの中を通ってこの画素から出てくる光 (M2-35)。縁の画素は真ん中が外れていることがあるので、隣の写っている画素を使う
float4 crystal_seen(float2 px) {
    float2 size;
    crystal_light.GetDimensions(size.x, size.y);
    int2 at = int2(px * copy_info.xy * size);
    float4 c = crystal_light.Load(int3(at, 0));
    [loop] for (uint k = 0u; k < 8u && c.a < 0.0; ++k) {
        int2 step = int2(int(k % 3u) - 1, int(k / 3u) - 1);
        if (k == 4u) step = int2(1, 1);
        c = crystal_light.Load(int3(clamp(at + step, 0, int2(size) - 1), 0));
    }
    return c.a < 0.0 ? float4(0.0, 0.0, 0.0, 0.0) : c;
}

// ---- 傷や模様 (core/src/surface_pattern.cpp と同じ式。変えるときは両方をそろえる) ----
static const float RELIEF_BUMP = 0.35;    // core の kReliefBump
static const float RELIEF_ROUGH = 0.3;    // core の kReliefRough
static const float GRADIENT_STEP = 0.03;  // core の kGradientStep

float smooth01(float e0, float e1, float x) {
    float t = saturate((x - e0) / (e1 - e0));
    return t * t * (3.0 - 2.0 * t);
}

// core の pattern_hash と同じ整数ハッシュ (0〜1)
float pattern_hash(int x, int y, uint seed) {
    uint h = asuint(x) * 1973u + asuint(y) * 9277u + seed * 26699u + 0x68E31DA4u;
    h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
    h = (h ^ (h >> 12)) * 0x297A2D39u;
    h ^= h >> 15;
    return float(h & 0xffffu) / 65535.0;
}

float value_noise(float x, float y, uint seed) {
    float fx = floor(x), fy = floor(y);
    int ix = int(fx), iy = int(fy);
    float tx = x - fx, ty = y - fy;
    tx = tx * tx * (3.0 - 2.0 * tx);
    ty = ty * ty * (3.0 - 2.0 * ty);
    float a = pattern_hash(ix, iy, seed), b = pattern_hash(ix + 1, iy, seed);
    float c = pattern_hash(ix, iy + 1, seed), d = pattern_hash(ix + 1, iy + 1, seed);
    return (a + (b - a) * tx) + ((c + (d - c) * tx) - (a + (b - a) * tx)) * ty;
}

float segment_distance(float2 p, float2 a, float2 b) {
    float2 ab = b - a;
    float len2 = dot(ab, ab);
    float t = len2 > 0.0 ? saturate(dot(p - a, ab) / len2) : 0.0;
    return length(p - (a + ab * t));
}

// core の pattern_value と同じ (1 ヘアライン 2 傷 3 梨地 4 縞 5 市松 6 水玉 7 六角)
float pattern_value(uint type, float u, float v) {
    if (type == 1) {
        return value_noise(u * 0.02, v, 1u) * 0.5 + value_noise(u * 0.04 + 17.0, v * 3.1, 2u) * 0.3 +
               value_noise(u * 0.08 + 31.0, v * 7.3, 10u) * 0.2;
    }
    if (type == 2) {
        int cx = int(floor(u)), cy = int(floor(v));
        float groove = 0.0;
        [loop] for (int dy = -1; dy <= 1; ++dy) {
            [loop] for (int dx = -1; dx <= 1; ++dx) {
                int kx = cx + dx, ky = cy + dy;
                [unroll] for (uint j = 0; j < 2u; ++j) {
                    uint sd = j * 16u;
                    if (pattern_hash(kx, ky, 7u + sd) >= 0.3) {  // 0.3 未満は傷のないマス
                        float2 mid = float2(float(kx) + pattern_hash(kx, ky, 3u + sd), float(ky) + pattern_hash(kx, ky, 4u + sd));
                        float ang = pattern_hash(kx, ky, 5u + sd) * PI;
                        float reach = 0.3 + 0.8 * pattern_hash(kx, ky, 6u + sd);  // half は HLSL の型名
                        float depth = 0.35 + 0.65 * pattern_hash(kx, ky, 11u + sd);
                        float wid = 0.025 + 0.025 * pattern_hash(kx, ky, 12u + sd);
                        float2 e = float2(cos(ang), sin(ang)) * reach;
                        float d = segment_distance(float2(u, v), mid - e, mid + e);
                        groove = max(groove, (1.0 - smooth01(0.0, wid, d)) * depth);
                    }
                }
            }
        }
        return 1.0 - groove;
    }
    if (type == 3) return value_noise(u, v, 8u) * 0.6 + value_noise(u * 2.3 + 5.0, v * 2.3 + 9.0, 9u) * 0.4;
    if (type == 4) return smooth01(-0.15, 0.15, sin(2.0 * PI * u));
    if (type == 5) return smooth01(-0.08, 0.08, sin(PI * u) * sin(PI * v));
    if (type == 6) {
        float2 q = frac(float2(u, v)) - 0.5;
        return 1.0 - smooth01(0.26, 0.3, length(q));
    }
    if (type == 7) {
        const float sq3 = 1.7320508;
        float2 a = float2(frac(u) - 0.5, frac(v / sq3) * sq3 - sq3 * 0.5);
        float2 b = float2(frac(u + 0.5) - 0.5, frac(v / sq3 + 0.5) * sq3 - sq3 * 0.5);
        if (dot(a, a) > dot(b, b)) a = b;
        float2 q = abs(a);
        float hd = max(q.x, (q.x + sq3 * q.y) * 0.5);
        return smooth01(0.42, 0.47, hd);
    }
    return 0.0;
}

bool pattern_is_relief(uint type) { return type >= 1 && type <= 3; }

// core の apply_surface_patterns と同じ。N (文字の座標の法線、単位) と材質の色・粗さを書き換える
void apply_patterns(uint slot, float3 p, inout float3 N, inout Material m) {
    float3 n0 = N;
    // [loop]: 展開すると pattern_value (種類の分岐ごと) が 4 つ × 5 回分コードに並び、
    // 起動時の D3DCompile が倍以上遅くなる (置いてから出るまでの待ち)。cbuffer の配列は添字で読める
    [loop] for (uint k = 0; k < 4u; ++k) {
        Pattern pt = FX.patterns[k];
        bool hit = pt.type != 0 && pt.type <= 7 && pt.strength > 0.0 && slot_on(pt.mask, slot);
        if (hit) {
            float strength = saturate(pt.strength);
            float scale = max(pt.scale, 0.1);
            float3 ta = float3(1, 0, 0), tb = float3(0, 1, 0);
            if (slot % 4 == 2) {
                if (abs(n0.x) > abs(n0.y)) ta = float3(0, 0, 1);
                else tb = float3(0, 0, 1);
            }
            float pa = dot(p, ta), pb = dot(p, tb);
            float ang = pt.angle * PI / 180.0;
            float c = cos(ang), s = sin(ang);
            float u = (pa * c + pb * s) / scale;
            float v = (-pa * s + pb * c) / scale;
            // 高さと、凹凸なら傾き用の前後 4 点。pattern_value を 1 か所だけで呼ぶ (コードを小さく)
            bool relief = pattern_is_relief(pt.type);
            float e = GRADIENT_STEP;
            float h = 0.0, gu = 0.0, gv = 0.0;
            [loop] for (uint q = 0; q < (relief ? 5u : 1u); ++q) {
                float2 off = q == 0u ? float2(0, 0) : q == 1u ? float2(e, 0) : q == 2u ? float2(-e, 0)
                           : q == 3u ? float2(0, e) : float2(0, -e);
                float val = pattern_value(pt.type, u + off.x, v + off.y);
                if (q == 0u) h = val;
                else if (q == 1u) gu = val;
                else if (q == 2u) gu -= val;
                else if (q == 3u) gv = val;
                else gv -= val;
            }
            if (relief) {
                gu /= 2.0 * e;
                gv /= 2.0 * e;
                float3 du = ta * c + tb * s;
                float3 dv = ta * -s + tb * c;
                float3 bent = N - (du * gu + dv * gv) * (RELIEF_BUMP * strength);
                float len = length(bent);
                if (len > 1e-6) N = bent / len;
                m.roughness = saturate(m.roughness + (1.0 - h) * RELIEF_ROUGH * strength);
            } else {
                m.base_color = lerp(m.base_color, pt.color, h * strength);
            }
        }
    }
}

// ---- 多色グラデーション (core/src/gradient.cpp と同じ式) ----
// 色の並び stops[base + 0..n-1] の位置 t の色。文字は grad_stops、縁取りは bgrad_stops
float4 gradient_stop(bool border, uint index) { return border ? FX.bgrad_stops[index] : FX.grad_stops[index & 7u]; }

float3 sample_gradient(bool border, uint base, uint count, float t) {
    uint n = min(count, 8u);
    float4 first = gradient_stop(border, base);
    float3 c = first.rgb;
    if (t > first.a) {
        [unroll] for (uint k = 1; k < 8u; ++k) {
            if (k < n) {
                float4 a = gradient_stop(border, base + k - 1);
                float4 b = gradient_stop(border, base + k);
                if (t > a.a) {
                    float span = b.a - a.a;
                    float f = span > 1e-6 ? saturate((t - a.a) / span) : 1.0;
                    c = lerp(a.rgb, b.rgb, f);
                }
            }
        }
    }
    return c;
}

float gradient_position(float2 p, float2 dir, float4 box) {
    float2 xs = float2(box.x, box.z) * dir.x;
    float2 ys = float2(box.y, box.w) * dir.y;
    float lo = min(xs.x, xs.y) + min(ys.x, ys.y);
    float hi = max(xs.x, xs.y) + max(ys.x, ys.y);
    float span = hi - lo;
    return span > 1e-6 ? saturate((dot(p, dir) - lo) / span) : 0.5;
}

// core の apply_gradients: 縁取りの面は、その縁取り自身のグラデーションがあればそれ、なければ文字のもの
void apply_gradient(uint slot, float3 rest, float4 gbox, inout Material m) {
    uint layer = effect_slot(slot) / 4u;
    if (layer >= 1u && layer <= 4u) {
        uint4 info = FX.bgrad_info[layer - 1u];
        if (info.x != 0u && slot_on(info.y, slot)) {
            float t = gradient_position(rest.xy, FX.bgrad_dir[layer - 1u].xy, FX.bgrad_box[layer - 1u]);
            float3 bc = sample_gradient(true, (layer - 1u) * 8u, info.x, t);
            m.base_color = info.z == 1u ? bc : m.base_color * bc;
            // 発光する縁取りはグラデーションの色で光る (core の apply_gradients と同じ)
            float glow = asfloat(info.w);
            if (glow > 0.0) m.emission = info.z == 1u ? bc * glow : m.emission * bc;
            return;
        }
    }
    if (FX.grad_count == 0 || !slot_on(FX.grad_mask, slot)) return;
    float t = gradient_position(rest.xy, FX.grad_dir, FX.grad_range == 1 ? gbox : FX.grad_whole);
    float3 c = sample_gradient(false, 0u, FX.grad_count, t);
    m.base_color = FX.grad_blend == 1 ? c : m.base_color * c;
}

// ---- 虹色の映り込み (core の thin_film_reflectance / iridescence_noise と同じ式) ----
static const float FILM_IOR = 1.8;             // core の kFilmIor
static const float FILM_BASE_AMPLITUDE = 0.7;  // core の kFilmBaseAmplitude
static const float FILM_SATURATION = 1.4;      // core の kFilmSaturation

float film_airy(float r12, float r23, float cp) {
    float num = r12 * r12 + r23 * r23 + 2.0 * r12 * r23 * cp;
    float den = 1.0 + r12 * r12 * r23 * r23 + 2.0 * r12 * r23 * cp;
    return num / max(den, 1e-6);
}

float3 thin_film_reflectance(float cos_i, float thickness_nm, float3 base_f0) {
    float c = saturate(cos_i);
    float n2 = FILM_IOR;
    float sin2_t = (1.0 - c * c) / (n2 * n2);
    float cos_t = sqrt(max(1.0 - sin2_t, 0.0));
    float rs = (c - n2 * cos_t) / (c + n2 * cos_t);
    float rp = (cos_t - n2 * c) / (cos_t + n2 * c);
    float r23 = -FILM_BASE_AMPLITUDE;
    float d = max(thickness_nm, 0.0);
    float3 lambda = float3(650.0, 532.0, 450.0);
    float3 outc = float3(0.0, 0.0, 0.0);
    [unroll] for (uint k = 0; k < 3u; ++k) {
        float cp = cos(4.0 * PI * n2 * d * cos_t / lambda[k]);
        outc[k] = 0.5 * (film_airy(rs, r23, cp) + film_airy(rp, r23, cp));
    }
    float mean = (outc.x + outc.y + outc.z) / 3.0;
    float target = (base_f0.x + base_f0.y + base_f0.z) / 3.0;
    float kk = mean > 1e-6 ? target / mean : 0.0;
    float3 gray = float3(target, target, target);
    return saturate(gray + (outc * kk - gray) * FILM_SATURATION);
}

float iridescence_noise(float3 rest, float scale) {
    float sc = max(scale, 1.0);
    float u = rest.x / sc, v = rest.y / sc;
    float n = value_noise(u, v, 21u) * 0.65 + value_noise(u * 2.1 + 3.0, v * 2.1 + 7.0, 22u) * 0.35;
    return n * 2.0 - 1.0;
}

// 文字本体の発光 (core の apply_text_glow と同じ)。グラデーション・模様の後の色で光る
void apply_text_glow(uint slot, inout Material m) {
    if (FX.glow_strength > 0.0 && slot_on(FX.glow_mask, slot)) {
        m.emission += (FX.glow_mode == 1u ? m.base_color : FX.glow_color) * FX.glow_strength;
    }
}

// 側面の溝 (core の side_groove_shade / apply_side_groove と同じ)。on (回転前の法線) を傾け、光に掛ける倍率を返す。
// inlay = 1 なら溝の底 (底まで切ったとき。別の質感を使う)
bool groove_on(uint slot) {
    uint4 info = FX.groove_info[min(slot / 4u, 4u)];
    return info.x != 0u && slot_on(info.y, slot);
}
float apply_side_groove(uint slot, float z, inout float3 on, out float inlay) {
    inlay = 0.0;
    uint l = min(slot / 4u, 4u);
    uint4 info = FX.groove_info[l];
    float4 shape = FX.groove_shape[l];
    if (info.x == 0u || !slot_on(info.y, slot)) return 1.0;
    float2 range = FX.groove_range[l].xy;
    int n = (int)min(info.x, 8u);
    if (!(range.y > range.x) || !(shape.x > 0.0)) return 1.0;
    float spacing = (range.y - range.x) / (float)(n + 1);
    float k = clamp(round((z - range.x) / spacing), 1.0, (float)n);
    float zc = range.x + k * spacing;
    float hw = min(shape.x * 0.5, spacing * 0.5);
    float u = (z - zc) / hw;
    if (!(abs(u) < 1.0)) return 1.0;
    float h, dh_du;
    if (info.z != 0u) {
        // 底まで切る: 平らな底 (別の質感) と、両端の壁 (core の kGrooveCutWall = 0.3)
        const float wall = 0.3;
        float a = abs(u);
        if (a <= 1.0 - wall) { inlay = 1.0; return 1.0; }
        float t = (a - (1.0 - wall)) / wall;
        h = 0.5 + 0.5 * cos(PI * t);
        dh_du = -0.5 * PI * sin(PI * t) * (u < 0.0 ? -1.0 : 1.0) / wall;
    } else {
        h = 0.5 + 0.5 * cos(PI * u);
        dh_du = -0.5 * PI * sin(PI * u);
    }
    float tilt = shape.y * dh_du / hw;
    if (tilt != 0.0) on = normalize(float3(on.x, on.y, on.z + tilt));
    return 1.0 - saturate(shape.z) * h;
}

// 底まで切った溝の底・段の帯の質感: 1 つ内側の縁の側面か、指定の質感。戻り値 = グラデーション・発光を借りる面
// (1 つ内側と同じならその側面。core の groove_inner_slot)。指定の質感なら slot のまま
uint groove_inlay(uint slot, inout Material m) {
    uint l = min(slot / 4u, 4u);
    if (FX.groove_info[l].w != 0u && slot >= 4u) {
        m = materials[slot - 4u];
        return slot - 4u;
    }
    m = FX.groove_mats[l];
    return slot;
}

// 文字ごとの質感の番号 (core の letter_material_id)。文字そのもの (layer 0) だけ、0 = 変えない
uint letter_material_id(uint face, uint letter) {
    if (((face >> 16) & 0xff) != 0u || letter >= 1024u) return 0u;
    uint4 w4 = LETTER_FX.ids[letter >> 5];
    uint c = (letter >> 3) & 3u;
    uint word = c == 0u ? w4.x : (c == 1u ? w4.y : (c == 2u ? w4.z : w4.w));
    return min((word >> ((letter & 7u) * 4u)) & 0xfu, 3u);
}

// ---- ライト (core の scene3d::light_falloff / sample_light と同じ) ----
float light_falloff(Light l, float d) {
    uint mode = (l.flags >> 8) & 0xffu;
    if (l.type == 0u || mode == 0u || d <= l.radius) return 1.0;
    if (mode == 1u) {
        if (l.falloff_distance <= 0.0) return 0.0;
        return 1.0 - smoothstep(0.0, 1.0, (d - l.radius) / l.falloff_distance);
    }
    float r = max(l.radius, 1.0);
    return (r * r) / max(d * d, r * r);
}

// 面 (エリア) の上で、平面上の点 q に一番近い点
float3 clamp_to_area(Light l, float3 q) {
    float3 d = q - l.position;
    float x = dot(d, l.half_right) / max(dot(l.half_right, l.half_right), 1e-6);
    float y = dot(d, l.half_up) / max(dot(l.half_up, l.half_up), 1e-6);
    if ((l.flags & 1u) != 0u) {
        float len = sqrt(x * x + y * y);
        if (len > 1.0) { x /= len; y /= len; }
    } else {
        x = clamp(x, -1.0, 1.0);
        y = clamp(y, -1.0, 1.0);
    }
    return l.position + l.half_right * x + l.half_up * y;
}

// 光の進む向き d への配光の割合 (core の LightProfile::sample)
float light_profile(Light l, float3 d) {
    float2 a = float2(dot(l.half_right, d), dot(l.half_up, d));
    float phi = dot(a, a) > 1e-12 ? atan2(a.y, a.x) : 0.0;
    float theta = acos(clamp(dot(l.forward, d), -1.0, 1.0));
    return light_profiles.SampleLevel(env_sampler, float3(phi / (2.0 * PI), theta / PI, float((l.flags >> 16) - 1u)), 0.0);
}

// ライトがその点に届ける光。Ld: 拡散の向き、Ls: ハイライトの向き (表面から光へ)、spec_scale: ハイライトの補正
float3 sample_light(Light l, float3 P, float3 N, float3 V, float rough, out float3 Ld, out float3 Ls, out float spec_scale) {
    Ld = -l.forward;
    Ls = Ld;
    spec_scale = 1.0;
    if (l.type == 0u) return l.radiance;  // ディレクショナル
    if (l.type <= 2u) {                   // ポイント・スポット
        float3 to = l.position - P;
        float dist = length(to);
        if (dist <= 1e-4) return float3(0, 0, 0);
        float3 dir = to / dist;
        float k = light_falloff(l, dist);
        if (l.type == 2u) {
            float c = dot(l.forward, -dir);
            k *= l.cos_inner > l.cos_outer ? smoothstep(l.cos_outer, l.cos_inner, c) : (c >= l.cos_outer ? 1.0 : 0.0);
        }
        [branch] if ((l.flags >> 16) != 0u) k *= light_profile(l, -dir);
        Ld = dir;
        Ls = dir;
        return l.radiance * k;
    }
    // エリア: 前だけを照らす。ハイライトは映り込みの向きに一番近い面の点 (representative point)
    float front = dot(P - l.position, l.forward);
    if (front <= 0.0) return float3(0, 0, 0);
    float3 near_pt = clamp_to_area(l, P - l.forward * front);
    float3 to_near = near_pt - P;
    float dist = max(length(to_near), 1e-4);
    float3 dir_near = to_near / dist;
    Ld = normalize(dir_near + normalize(l.position - P));
    float facing = max(dot(l.forward, -dir_near), 0.0);
    float3 R = 2.0 * dot(N, V) * N - V;
    float denom = dot(R, l.forward);
    float3 spec_pt = near_pt;
    if (denom < -1e-4) {
        float t = dot(l.position - P, l.forward) / denom;
        if (t > 0.0) spec_pt = clamp_to_area(l, P + R * t);
    }
    float3 to_spec = spec_pt - P;
    float spec_dist = max(length(to_spec), 1e-4);
    Ls = to_spec / spec_dist;
    float area_radius = sqrt(length(l.half_right) * length(l.half_up) * ((l.flags & 1u) != 0u ? 1.0 : 4.0 / PI));
    float a = max(rough * rough, 0.002);
    float a2 = min(a + area_radius / (2.0 * spec_dist), 1.0);
    spec_scale = (a / a2) * (a / a2);
    return l.radiance * (light_falloff(l, dist) * facing);
}

// ---- ライトの影 (core の scene3d::shadow_visibility と同じ) ----
// 遮る物を探す点・ぼかす点: 最小、最大、半径 1 画素あたりの数 (core の kShadowSearchTaps…・kShadowSoftTaps…)
static const float3 SHADOW_SEARCH_TAPS = float3(16.0, 32.0, 0.25);
static const float3 SHADOW_SOFT_TAPS = float3(24.0, 96.0, 2.0);
static const float SHADOW_MIN_RADIUS_TEXELS = 1.5;
static const float SHADOW_MAX_RADIUS = 0.25;
static const float SHADOW_CONE = 0.5;        // core の kShadowCone
static const float SHADOW_CONE_SLOPE = 1.1;  // core の kShadowConeSlope

uint point_face(float3 d) {
    float3 a = abs(d);
    if (a.x >= a.y && a.x >= a.z) return d.x >= 0.0 ? 0u : 1u;
    if (a.y >= a.z) return d.y >= 0.0 ? 2u : 3u;
    return d.z >= 0.0 ? 4u : 5u;
}

// Vogel の円盤 (黄金角で並べた点)
float2 vogel(int i, int n, float rotation) {
    float r = sqrt((float(i) + 0.5) / float(n));
    float a = float(i) * 2.39996323 + rotation * 2.0 * PI;
    float s, c;
    sincos(a, s, c);
    return float2(c, s) * r;
}

// 画素ごとに変える回転 (interleaved gradient noise。core の shadow_noise)
float shadow_noise(float2 px) { return frac(52.9829189 * frac(dot(px, float2(0.06711056, 0.00583715)))); }

// 5×5 画素の三角の重み (core の compare_tent)
float shadow_tent(float2 uv, float slice, float ref) {
    float2 p = uv * shadow_info.x;
    float2 b = floor(p + 0.5);
    float2 s = p + 0.5 - b;
    b -= 0.5;
    float2 w0 = 4.0 - 3.0 * s, w2 = 1.0 + 3.0 * s;
    float3 wx = float3(w0.x, 7.0, w2.x), wy = float3(w0.y, 7.0, w2.y);
    float2 o0 = (3.0 - 2.0 * s) / w0 - 2.0, o1 = (3.0 + s) / 7.0, o2 = s / w2 + 2.0;
    float3 u = (b.x + float3(o0.x, o1.x, o2.x)) * shadow_info.y, v = (b.y + float3(o0.y, o1.y, o2.y)) * shadow_info.y;
    float sum = 0.0;
    [loop] for (uint k = 0u; k < 9u; ++k) {
        uint i = k % 3u, j = k / 3u;
        sum += wx[i] * wy[j] * shadow_map.SampleCmpLevelZero(shadow_cmp, float3(u[i], v[j], slice), ref);
    }
    return sum / 144.0;
}

// 点 P・法線 N (長さ 1) でライトの光が届く割合 (0 = 影、1 = 届く)。暗さはまだ掛けていない
float shadow_visibility(Light l, float3 P, float3 N, float noise) {
    if (l.shadow_first < 0) return 1.0;
    uint si = uint(l.shadow_first);
    float3 L = l.type == 0u ? -l.forward : normalize(l.position - P);
    if (l.type == 1u) si += point_face(P - l.position);
    ShadowSlice s = shadow_slices[si];
    if ((s.flags & 2u) != 0u) return 1.0;
    float cos_t = dot(N, L);
    if (cos_t <= 0.0) return 1.0;  // 光の方を向いていない
    float tan_t = min(sqrt(max(1.0 - cos_t * cos_t, 0.0)) / max(cos_t, 1e-3), 10.0);
    bool ortho = (s.flags & 1u) != 0u;
    float4 ch = mul(s.mat, float4(P, 1.0));
    float z_here = ortho ? s.near_z + ch.z * (s.far_z - s.near_z) : ch.w;
    if (!ortho && z_here <= 1e-4) return 1.0;
    float res = shadow_info.x;
    float px_world = (ortho ? s.scale : z_here * s.scale) / res;
    // 自分の影を避ける: 法線の向きと光の向きへ少しずらして調べる
    float3 base = P + N * px_world + L * (px_world * (1.0 + tan_t));
    float4 c = mul(s.mat, float4(base, 1.0));
    float w = ortho ? 1.0 : c.w;
    if (w <= 1e-6) return 1.0;
    float2 uv = float2(0.5 + 0.5 * c.x / w, 0.5 - 0.5 * c.y / w);
    float depth = c.z / w;
    if (depth > 1.0 || depth < 0.0 || any(uv < 0.0) || any(uv > 1.0)) return 1.0;
    float zr = ortho ? s.near_z + depth * (s.far_z - s.near_z) : w;
    float min_r = SHADOW_MIN_RADIUS_TEXELS * shadow_info.y;
    float pen = 0.0, cone = 0.0;
    if (l.source_radius > 0.0) {
        // 1. 遮る物を探す。点は中心ほど細かく置く
        float search = ortho ? l.source_radius * (zr - s.near_z) / s.scale
                             : l.source_radius * (zr - s.near_z) / (zr * s.near_z * s.scale);
        search = clamp(search, min_r, SHADOW_MAX_RADIUS);
        // 横に d 離れた所で光を遮る物の、保存する値の上限 = 受ける所 − d × cone
        float opening = clamp(l.source_radius / (ortho ? 1.0 : zr) * tan_t * SHADOW_CONE_SLOPE, SHADOW_CONE, 1.0);
        cone = opening * s.scale / l.source_radius * (ortho ? 1.0 : s.far_z * s.near_z) / (s.far_z - s.near_z);
        int search_taps = int(clamp(search * res * SHADOW_SEARCH_TAPS.z, SHADOW_SEARCH_TAPS.x, SHADOW_SEARCH_TAPS.y));
        float sum = 0.0;
        float count = 0.0;
        [loop] for (int k = 0; k < search_taps; ++k) {
            float t = (float(k) + 0.5) / float(search_taps);  // 中心からの距離 (0〜1)
            float2 at = vogel(k, search_taps, noise) * sqrt(t) * search;
            float4 d = shadow_map.GatherRed(shadow_point, float3(uv + at, float(si)));
            float4 hit = (float4)(d < depth - cone * t * search);
            float4 lin = ortho ? s.near_z + d * (s.far_z - s.near_z)
                               : s.far_z * s.near_z / max(s.far_z - d * (s.far_z - s.near_z), 1e-6);
            sum += dot(hit, lin);
            count += dot(hit, 1.0);
        }
        if (count == 0.0) return 1.0;
        float zb = sum / count;
        // 2. ぼけの幅 = 光る所の大きさ × (受ける所 − 遮る物) ÷ 遮る物
        pen = ortho ? (zr - zb) * l.source_radius / s.scale : l.source_radius * (zr - zb) / (max(zb, 1e-3) * zr * s.scale);
    }
    if (pen <= min_r) return shadow_tent(uv, float(si), depth);
    float radius = min(pen, SHADOW_MAX_RADIUS);
    int taps = int(clamp(radius * res * SHADOW_SOFT_TAPS.z, SHADOW_SOFT_TAPS.x, SHADOW_SOFT_TAPS.y));
    float lit = 0.0;
    [loop] for (int i = 0; i < taps; ++i) {
        float r = radius * sqrt((float(i) + 0.5) / float(taps));
        lit += shadow_map.SampleCmpLevelZero(shadow_cmp, float3(uv + vogel(i, taps, noise) * radius, float(si)), depth - cone * r);
    }
    return lit / float(taps);
}

// クリスタルを通ってその点に届く、li 番目のライトの光の割合 (M2-37)。shadow_visibility に足す
float3 caustic_light(uint li, float3 P, float3 N) {
    uint k = caustic_of[li >> 2][li & 3u];
    [branch] if (k == 0u) return float3(0.0, 0.0, 0.0);
    CausticView v = caustic_views[k - 1u];
    float3 L = lights[li].type == 0u ? -lights[li].forward : normalize(lights[li].position - P);
    float cos_t = dot(N, L);
    float4 c = mul(v.mat, float4(P, 1.0));
    float2 uv = float2(0.5 + 0.5 * c.x / c.w, 0.5 - 0.5 * c.y / c.w);
    if (cos_t <= 0.0 || c.w <= 1e-4 || any(uv < 0.0) || any(uv > 1.0)) return float3(0.0, 0.0, 0.0);
    // ふつうの物の陰には届かない。自分の影を避けるために、法線の向きと光の向きへ少しずらして調べる
    float tan_t = min(sqrt(max(1.0 - cos_t * cos_t, 0.0)) / max(cos_t, 1e-3), 10.0);
    float px = v.texel * (v.ortho != 0u ? 1.0 : c.w);
    float4 b = mul(v.mat, float4(P + N * px + L * (px * (1.0 + tan_t)), 1.0));
    float lit = caustic_depth.SampleCmpLevelZero(shadow_cmp, float3(0.5 + 0.5 * b.x / b.w, 0.5 - 0.5 * b.y / b.w, float(k - 1u)), b.z / b.w);
    return caustic_map.SampleLevel(env_sampler, float3(uv, float(k - 1u)), 0.0).rgb * (v.strength * lit);
}

// 影の暗さを掛けた、li 番目のライトの光が届く割合 (影を受けないものは 1)。glass: ガラスの面 (集光模様は受けない)
float3 light_shadow(uint li, float3 P, float3 N, float noise, bool glass) {
    Light l = lights[li];
    if ((item_flags & 1u) == 0u || l.shadow_first < 0) return float3(1.0, 1.0, 1.0);
#ifdef RAYS
    float3 seen = ray_light_visibility(l, P);  // レイトレーシングには、集光模様はまだ入れていない
#else
    float3 seen = shadow_visibility(l, P, N, noise);
    [branch] if (!glass) seen += caustic_light(li, P, N);
#endif
    return lerp(float3(1.0, 1.0, 1.0), seen, saturate(l.shadow_darkness));
}

// GGX ハイライト (遮蔽項は 1/4 で近似)。L: 表面から光へ (長さ 1)
float3 ggx_highlight(float3 N, float3 V, float3 L, float3 f0, float rough) {
    float n_dot_l = saturate(dot(N, L));
    if (n_dot_l <= 0.0) return float3(0, 0, 0);
    float3 H = normalize(L + V);
    float n_dot_h = saturate(dot(N, H));
    float v_dot_h = saturate(dot(V, H));
    float3 F = f0 + (1.0 - f0) * pow(1.0 - v_dot_h, 5.0);
    float D = min(ggx_distribution(n_dot_h, rough), 1000.0);
    return F * (D * 0.25 * n_dot_l);
}

#ifdef STYLES
// ---- シェーダーの種類 (M2-26・27。core の surface_shader.cpp と同じ式) ----
#define SHADER_CLEARCOAT 1u  // core の ShaderType の番号
#define SHADER_HAIRLINE 2u
#define SHADER_GLITTER 3u
#define SHADER_VELVET 4u
#define SHADER_SUBSURFACE 5u
#define SHADER_FRESNEL 6u
#define SHADER_TOON 7u
#define SHADER_HALFTONE 8u
#define SHADER_FLAT 9u
#define TOON_HIGHLIGHT_START 2.5  // core の kToonHighlightStart

float luminance_of(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

// 光の色 (一番明るい色を 1 にしたもの)。光が無ければ白
float3 light_tint(float3 l) { return (l + 1e-3) / (max(l.r, max(l.g, l.b)) + 1e-3); }

float toon_level(float x, float steps, float blur) {
    float last = max(steps, 2.0) - 1.0;
    float y = max(x, 0.0) * last;
    float w = clamp(blur, 1e-4, 1.0) * 0.5;
    float edge = max(floor(y + 0.5), 1.0);
    return min(edge - 1.0 + smoothstep(edge - w, edge + w, y), last) / last;
}

float toon_highlight(float mirror_luminance, float blur) {
    float w = clamp(blur, 1e-4, 1.0) * 0.5;
    return smoothstep(1.0 - w, 1.0 + w, mirror_luminance / TOON_HIGHLIGHT_START);
}

// footprint: 隣の画素との明るさの差 (x: 段を決める光、y: 映り込み)。段の境目を 1 画素の幅でならす (core には無い)
float3 toon_color(Style st, float3 base_color, float3 light, float3 mirror, float2 footprint) {
    float scale = 1.0 / max(st.params.y, 1e-3);
    float blur = st.params.z;
    float level = toon_level(luminance_of(light) * scale, st.params.x, max(blur, footprint.x * scale * (st.params.x - 1.0)));
    float3 color = base_color * light_tint(light) * lerp(st.color, float3(1, 1, 1), level);
    float shine = toon_highlight(luminance_of(mirror), max(blur, footprint.y / TOON_HIGHLIGHT_START)) * saturate(st.params.w);
    return lerp(color, light_tint(mirror), shine);
}

float velvet_inverse_alpha(float roughness) {
    float r = 0.3 + 0.7 * saturate(roughness);
    return 1.0 / (r * r);
}

float velvet_lobe(float n_dot_l, float n_dot_v, float n_dot_h, float roughness) {
    float inv = velvet_inverse_alpha(roughness);
    float sin_h = sqrt(max(1.0 - n_dot_h * n_dot_h, 1e-8));
    float d = (2.0 + inv) * pow(sin_h, inv) * 0.5;
    return n_dot_l > 0.0 ? d * n_dot_l / (4.0 * (n_dot_l + n_dot_v - n_dot_l * n_dot_v)) : 0.0;
}

float velvet_albedo(float n_dot_v, float roughness) {
    float r = saturate(roughness), nv = saturate(n_dot_v);
    float a = 0.32 + (-1.74 + 1.0 * r) * r;
    float b = -0.51 + (1.63 - 1.7 * r) * r;
    float c = -3.74 + (4.11 - 1.29 * r) * r;
    return min(exp(a + b * sqrt(nv) + c * nv), 1.0);
}

// ---- クリアコート ----
static const float COAT_F0 = 0.04;  // core の kCoatF0

float coat_reflectance(Style st, float n_dot_v) {
    return saturate(st.params.x) * (COAT_F0 + (1.0 - COAT_F0) * pow(1.0 - saturate(n_dot_v), 5.0));
}

float3 coat_tint(Style st, float n_dot_v) {
    float nv = saturate(n_dot_v);
    return pow(max(saturate(st.color), 1e-4), saturate(st.params.x) / sqrt(1.0 - (1.0 - nv * nv) / 2.25));
}

// ---- 動かす前の座標 → ワールドの向き ----
// 動かす前の位置 (rest) とワールドの位置の、画面の微分から求めた 1 次の対応。文字アニメ・変形・親の回転を全部含む
struct RestFrame {
    float3 gx, gy, n;     // 動かす前の向きを、画面の右・下・面の裏表の成分に分ける
    float3 wx, wy, wn;    // その成分のワールドの向き
};
RestFrame rest_frame(float3 rx, float3 ry, float3 wx, float3 wy) {
    RestFrame f;
    float3 c = cross(ry, rx), w = cross(wy, wx);
    float len = max(length(c), 1e-20), wlen = max(length(w), 1e-20);
    f.n = c / len;
    f.gx = cross(f.n, ry) / len;
    f.gy = cross(rx, f.n) / len;
    f.wx = wx;
    f.wy = wy;
    f.wn = w / wlen * sqrt(wlen / len);  // 面に沿う拡大率を裏表にも使う
    return f;
}
float3 rest_to_world(RestFrame f, float3 d) { return f.wx * dot(f.gx, d) + f.wy * dot(f.gy, d) + f.wn * dot(f.n, d); }
float3 rest_normal(RestFrame f, float3 N) { return normalize(f.gx * dot(f.wx, N) + f.gy * dot(f.wy, N) + f.n * dot(f.wn, N)); }

// ---- ヘアライン ----
static const int HAIRLINE_TAPS = 16;      // core の kHairlineTaps
static const float HAIRLINE_SIDE = 0.2;  // core の kHairlineSide

// 筋の向き (core の hairline_frame の along)。n・p は動かす前の座標 (縦の軸の円は、y と z を入れ替えて渡し、結果も入れ替える)
float3 hairline_along(float3 n, float3 p, float angle, bool circular) {
    float s, c;
    sincos(angle, s, c);
    if (abs(n.z) < HAIRLINE_SIDE) {
        float3 around = normalize(float3(-n.y, n.x, 0.0));  // 輪郭に沿う向き
        float3 axis = circular ? around : around * c + float3(0.0, 0.0, s);
        return normalize(axis - n * dot(axis, n));
    }
    // 筋の間を分ける向き (直線 = 筋に直角な向き、円 = 中心から離れる向き)。筋はこの向きと法線の両方に直角
    float r = length(p.xy);
    float3 apart = circular && r > 1e-4 ? float3(p.xy / r, 0.0) : float3(-s, c, 0.0);
    return normalize(cross(apart, n)) * (n.z < 0.0 ? -1.0 : 1.0);
}

float hairline_alpha(float alpha, float anisotropy) {
    float s = saturate(anisotropy);
    return alpha + (1.0 - alpha) * s * s;
}

float anisotropic_ggx(float h_along, float h_across, float n_dot_h, float a_along, float a_across) {
    float x = h_along / a_along, y = h_across / a_across;
    float d = x * x + y * y + n_dot_h * n_dot_h;
    return 1.0 / (PI * a_along * a_across * d * d);
}

float hairline_tap(int k, float a_across) {
    float u = (2.0 * float(k) + 1.0) / float(HAIRLINE_TAPS) - 1.0;
    return a_across * u / sqrt(1.0 - u * u);
}

float hairline_tap_roughness(float alpha, float a_across) {
    float step_size = 1.5 * (a_across - alpha) / float(HAIRLINE_TAPS);
    return sqrt(sqrt(alpha * alpha + step_size * step_size));
}

float area_highlight_scale(float specular_scale, float rough, float alpha) {
    float a = max(rough * rough, 0.002);
    float size = a / sqrt(clamp(specular_scale, 1e-8, 1.0)) - a;
    float k = alpha / min(alpha + size, 1.0);
    return min(k * k, 1.0);
}

// 筋の濃淡 (-1〜1。GPU だけ)。t: 筋に直角な座標、s: 筋に沿う座標 (筋の太さ = 1)。1 画素に筋が何本も入るほど遠ければ平らに
float hairline_streak(float s, float t, float pixel) {
    float v = value_noise(t, s * 0.02, 1u) * 0.6 + value_noise(t * 2.7 + 17.0, s * 0.035 + 31.0, 2u) * 0.4;
    return (v * 2.0 - 1.0) * (1.0 - smoothstep(0.5, 2.0, pixel));
}

// ---- ラメ (粒は GPU だけ。core は粒の平均) ----
static const float GLITTER_ROUGHNESS = 0.2;      // core の kGlitterRoughness
static const float GLITTER_FAR_ROUGHNESS = 0.7;  // core の kGlitterFarRoughness

float glitter_coverage(float density) {
    float empty = 1.0 - 0.395 * saturate(density);
    return 0.6 * (1.0 - empty * empty);
}

float3 glitter_hash(int3 c, uint seed) {
    return float3(pattern_hash(c.x + c.z * 131, c.y, seed), pattern_hash(c.x + c.z * 131, c.y, seed + 1u),
                  pattern_hash(c.x + c.z * 131, c.y, seed + 2u));
}

// 粒 1 つ。p: 動かす前の位置 ÷ 粒の間隔、n: 動かす前の法線、pixel: 1 画素の幅。
// 戻り値 xyz = 粒の向きのずれ (-1〜1)、w = 粒が覆う割合
float4 glitter_flake(float3 p, float3 n, float density, float pixel) {
    float4 best = float4(0.0, 0.0, 0.0, 0.0);
    [loop] for (uint layer = 0; layer < 2u; ++layer) {
        float3 q = p + float3(0.37, 0.19, 0.43) * (1.0 + 1.7 * float(layer));  // 面が格子の境に乗らないようにずらす
        float3 cell = floor(q);
        int3 c = int3(cell);
        uint seed = 41u + layer * 16u;
        float3 where = glitter_hash(c, seed);
        float3 more = glitter_hash(c, seed + 3u);
        float radius = 0.25 + 0.2 * more.x;
        float3 d = q - cell - 0.5 - (where - 0.5) * (1.0 - 2.0 * radius);
        d -= n * dot(d, n);  // 面の奥行きの向きは見ない (どの高さの面でも同じ量にする)
        float cover = more.y < density ? saturate((radius - length(d)) / max(pixel, 1e-4) + 0.5) : 0.0;
        if (cover > best.w) best = float4(glitter_hash(c, seed + 6u) * 2.0 - 1.0, cover);
    }
    return best;
}

// ---- サブサーフェス ----
static const float THROUGH_BEND = 0.3;  // core の kThroughBend

float3 subsurface_light(Style st, float n_dot_l, float v_dot_through, float3 shadow) {
    float3 w = saturate(st.params.y) * saturate(st.color);
    float3 wrapped = max(n_dot_l + w, 0.0) / ((1.0 + w) * (1.0 + w));
    float through = st.params.z * pow(max(v_dot_through, 1e-6), 3.0);
    float3 reach = 1.0 + (shadow - 1.0) * saturate(n_dot_l * 4.0);
    return (lerp(saturate(n_dot_l).xxx, wrapped, saturate(st.params.x)) + max(st.color, 0.0) * through) * reach;
}

// ---- ハーフトーン ----
float halftone_ink(float pattern_height, float darkness, float width) {
    float w = clamp(width, 1e-4, 1.0) * 0.5;
    float d = saturate(darkness) - 0.5;
    float level = 0.5 + d * (0.62 + 1.52 * d * d);
    float edge = -w + level * (1.0 + 2.0 * w);
    return 1.0 - smoothstep(edge - w, edge + w, 1.0 - pattern_height);
}

// px: 出力の枠の中の位置。点の間隔は枠の高さ 1080 のときの px (解像度を変えても同じ見た目)
float3 halftone_color(Style st, float3 base_color, float3 light, float3 mirror, float2 px, float highlight_step) {
    float cell = max(st.params.x / (1080.0 * frame_info.z), 3.0);
    float s, c;
    sincos(st.params.y, s, c);
    float2 q = float2(px.x * c + px.y * s, -px.x * s + px.y * c) / cell;
    float height = 0.5 + 0.25 * (cos(2.0 * PI * q.x) + cos(2.0 * PI * q.y));
    float ink = halftone_ink(height, 1.0 - luminance_of(light) / max(st.params.z, 1e-3), 2.2 / cell);
    float3 color = base_color * light_tint(light) * lerp(float3(1, 1, 1), st.color, ink);
    float shine = toon_highlight(luminance_of(mirror), max(0.05, highlight_step / TOON_HIGHLIGHT_START)) * saturate(st.params.w);
    return lerp(color, light_tint(mirror), shine);
}
#endif

// 画像の座標 (core の projected_uv と同じ式。M1-4)。面の向きは、動かす・変形する前の位置の画面の微分から求める
// (文字アニメ・変形で回っても、貼る軸が変わらない)
float2 material_uv(uint projection, float2 uv, float3 rest) {
    if (projection == 0u) return uv;
    float3 q = rest - proj_center;
    if (projection == 1u) return 0.5 + q.xy * proj_inv_planar;
    float3 n = cross(ddy(rest), ddx(rest));  // 右 × 下 = 奥 なので、下 × 右 = 外向き
    float3 p = q * proj_inv_box;
    float3 a = abs(n);
    if (a.x > a.y && a.x > a.z) return 0.5 + float2(n.x < 0.0 ? -p.z : p.z, p.y);
    if (a.y > a.z) return 0.5 + float2(p.x, n.y < 0.0 ? -p.z : p.z);
    return 0.5 + float2(n.z < 0.0 ? p.x : -p.x, p.y);
}

// UV チェッカー (M1-4。view_mode 3): 画像 1 枚を 8×8 の市松にし、色で向きを出す (右ほど赤、下ほど緑、左上が青)。
// 細かくて見えない所は平均の明るさにする (画素の幅 w で市松をならす)
float3 uv_checker(float2 uv, float n_dot_v) {
    float2 q = uv * 8.0;
    float2 w = max(fwidth(q), 1e-4);
    float2 tri = abs(frac((q - 0.5 * w) * 0.5) - 0.5) - abs(frac((q + 0.5 * w) * 0.5) - 0.5);
    float2 s = 2.0 * tri / w;
    float k = 0.5 - 0.5 * s.x * s.y;
    float2 f = frac(uv);
    float3 tint = float3(0.15 + 0.85 * f.x, 0.15 + 0.85 * f.y, 0.15 + 0.85 * (1.0 - f.x) * (1.0 - f.y));
    return tint * lerp(0.35, 1.0, k) * (0.3 + 0.7 * n_dot_v);
}

#if defined(REFLECT_SURFACE) || defined(REFLECT_DRAW)
// 映り込みを使う割合 (core の reflection_share)
float reflection_share(float reflected, float diffuse, float rough) {
    return smooth01(0.5, 1.0, reflected / (0.012 + 0.25 * rough * rough + 0.1 * diffuse)) * (1.0 - smooth01(0.55, 0.8, rough));
}
#endif

// 乗算済みαで出す (半透明の文字は ONE, INV_SRC_ALPHA で重ねる。post.hlsl で割り戻す)
float4 psmain(VSOut i) : SV_Target {
    uint slot = mesh_material_slot(i.face);
    uint lid = letter_material_id(i.face, i.letter);
    Material m = materials[slot];  // 構造体は ? : で選べない (fxc X3020)
    if (range_use != 0u) m = range_mat;  // 範囲ごとの質感 (37 個目以降のモデルの質感)
    if (lid != 0u) m = LETTER_FX.mats[(lid - 1u) * 4u + (slot & 3u)];
#ifdef STYLES
    Style st = styles[slot];
    if (range_use != 0u) st = range_style;
    if (lid != 0u) st = letter_styles[(lid - 1u) * 4u + (slot & 3u)];
#endif
    float3 N = normalize(i.nrm);
#ifdef TEXTURES
    // 質感の画像 (core の apply_texture_maps)。文字ごとの質感・溝の底 (別の質感) には掛けない
    TexCoord tc = texture_coord(m.projection, i.uv, i.rest - proj_center, proj_inv_planar, proj_inv_box);
    bool own = lid == 0u && !((i.face & 0xffu) == 2u && ((i.face >> 8) & 0xffu) == 1u);
    float occlusion = 1.0;
    float3 dpx = ddx(i.wpos), dpy = ddy(i.wpos);
    if (own) {
        // 高さの画像 (M1-11): 見る向きに合わせて、全部の画像の座標をずらす
        float3 view = normalize(eye_pos - i.wpos);
        tc = parallax_coord(dot(N, view) < 0.0 ? -N : N, view, dpx, dpy, tc);
        float ta = 1.0;
        [branch] if (tex_on(0u)) {
            float4 t = lerp(float4(1, 1, 1, 1), TEX_SAMPLE(0, tc), tex_slots[0].strength);
            m.base_color *= t.rgb;
            ta = t.a;
        }
        [branch] if (tex_on(1u)) m.metallic *= texture_scalar(1u, TEX_SAMPLE(1, tc));
        [branch] if (tex_on(2u)) m.roughness *= texture_scalar(2u, TEX_SAMPLE(2, tc));
        [branch] if (tex_on(3u)) {
            float4 t = lerp(float4(1, 1, 1, 1), TEX_SAMPLE(3, tc), tex_slots[3].strength);
            m.metallic *= t.b;
            m.roughness *= t.g;
        }
        [branch] if (tex_on(5u)) occlusion = saturate(texture_scalar(5u, TEX_SAMPLE(5, tc)));
        [branch] if (tex_on(6u)) m.emission *= lerp(float3(1, 1, 1), TEX_SAMPLE(6, tc).rgb, tex_slots[6].strength);
        if (tex_alpha_mode != 0u) {
            ta = texture_opacity(tc, ta);
            if (tex_alpha_mode == 1u) {
                clip(tex_opacity * ta - tex_cutoff);  // 切り抜き
            } else {
                clip(ta - 1.0 / 512.0);  // 全部透ける画素は深度も書かない (後ろの面が消えないように)
                m.opacity *= ta;
            }
        }
    }
#endif
    // 側面の部品の印 (core の kSideSegment*): 0 ふつうの側面、1 段の帯 (底の質感)、2 下げた帯の壁、3 縁取りの溝の壁
    uint side_seg = (i.face & 0xffu) == 2u ? (i.face >> 8) & 0xffu : 0u;
    bool grooved = view_mode == 0 && side_seg == 0u && groove_on(slot);
    float3 on = normalize(i.onrm);
    float groove_occ = 1.0, inlay = 0.0;
    if (grooved) groove_occ = apply_side_groove(slot, i.rest.z, on, inlay);
#ifdef TEXTURES
    own = own && inlay <= 0.5;
#endif
    // 底まで切った溝の底・段の帯 (形で作ってあるので溝の陰影なし): 底の質感。
    // 「1 つ内側と同じ」なら、グラデーションと発光も内側の縁のもの (M2-19)
    bool bottom = side_seg == 1u || inlay > 0.5;
    uint paint = slot;
    if (bottom) paint = groove_inlay(slot, m);
#ifdef STYLES
    if (bottom) {  // 質感と同じ所から
        if (paint != slot) st = styles[paint];
        else st = groove_styles[min(slot / 4u, 4u)];
    }
#endif
    // 多色グラデーション (動かす前の位置で決める)。文字ごとの質感の文字は「グラデーションも掛ける」ときだけ。
    // 質感を指定した底には掛けない
    bool painted = bottom ? paint != slot : lid == 0u || ((LETTER_FX.flags.x >> (lid - 1u)) & 1u) != 0u;
    if (painted) apply_gradient(paint, i.rest, i.gbox, m);
#ifdef STYLES
    float3 smooth_on = on;  // 模様・法線の画像で傾ける前 (クリアコートの膜は平ら)
#endif
    bool patterned = (FX.patterns[0].type | FX.patterns[1].type | FX.patterns[2].type | FX.patterns[3].type) != 0u;
    if (view_mode == 0 && (patterned || grooved)) {
        // 傷や模様・側面の溝: 動かす前の位置で法線・色・粗さを変え、法線を world で回す
        apply_patterns(slot, i.rest, on, m);
        N = to_world_normal(on, i.copy);
    }
    apply_text_glow(paint, m);  // 文字本体の発光
    // 虹色の映り込み: 膜の強さと厚さ (色は下で見る角度から決める)。質感の値を、文字の効果があれば置き換える
    float iri = saturate(m.iridescence), film = m.film_thickness;
    if (FX.iri_strength > 0.0 && slot_on(FX.iri_mask, slot)) {
        iri = min(FX.iri_strength, 1.0);
        film = max(FX.iri_thickness, 0.0) * (1.0 + saturate(FX.iri_variation) * iridescence_noise(i.rest, FX.iri_scale));
    }
    float3 V = normalize(eye_pos - i.wpos);
    float3 facing = dot(N, V) < 0.0 ? -N : N;  // 裏面カリングを切ったとき用 (両面)
#ifdef TEXTURES
    bool cut = carved();  // 高さの画像で形を彫ってある (M2-29)
    if (cut) facing = carved_side(N, V, dpx, dpy);
#endif
    N = facing;
#ifdef TEXTURES
    float3 face_n = N;  // 画像で傾ける前の法線 (影を調べる・裏側の面を照らさない)
    if (own) {
        // 法線の画像。無ければ高さの画像の傾きから作る。彫った形では、高さの傾きが本当の面の向き
        float3 bumped = mapped_normal(N, i.wpos, tc), raised = N;
        [branch] if (tex_on(8u) && (cut || !tex_on(4u))) raised = height_normal(N, dpx, dpy, tc);
        if (!tex_on(4u)) bumped = raised;
        if (cut) {
            face_n = raised;
            bumped = visible_normal(bumped, raised, V);
        }
        N = bumped;
    }
#endif
    float alpha = face_alpha(i.face);

    if (view_mode == 1) return float4(N * 0.5 + 0.5, 1.0) * alpha;          // 法線 (検証用)
    if (view_mode == 2) return float4(face_debug_color(i.face), 1.0) * alpha;  // 面の種類 (検証用)
    if (view_mode == 3) {  // UV (エディタ・検証用)
        float2 uv = material_uv(m.projection, i.uv, i.rest);
        return float4(uv_checker(uv, saturate(dot(N, V))), 1.0) * alpha;
    }
    float2 frame_px = i.pos.xy - frame_info.xy;  // 出力の枠の中の位置
    float noise = shadow_noise(frame_px);

    float rough = saturate(m.roughness);
    float metal = saturate(m.metallic);
#ifdef STYLES
    // 動かす前の位置に貼り付く種類: ヘアライン (筋の向きと濃淡)・ラメ (粒の向きと覆う割合)
    bool hair = st.type == SHADER_HAIRLINE, coat = st.type == SHADER_CLEARCOAT, glitter = st.type == SHADER_GLITTER;
    float a_along = max(rough * rough, 0.002), a_across = a_along;
    float3 along = float3(1, 0, 0), across = float3(0, 1, 0), layer_n = N;
    float streak = 1.0, layer_rough = saturate(st.params.y), layer_cover = 0.0;
    float3 rest_dx = ddx(i.rest), rest_dy = ddy(i.rest);
    [branch] if (hair) {
        RestFrame rf = rest_frame(rest_dx, rest_dy, dpx, dpy);
        a_across = hairline_alpha(a_along, st.params.x);
        float3 rn = rest_normal(rf, N), rp = i.rest - proj_center;
        bool circular = st.color.r > 0.5, upright = st.color.r > 1.5;  // core の HairlineShape
        if (upright) {
            rn = rn.xzy;
            rp = rp.xzy;
            rest_dx = rest_dx.xzy;
            rest_dy = rest_dy.xzy;
        }
        float3 rest_along = hairline_along(rn, rp, st.params.y, circular);
        along = rest_to_world(rf, upright ? rest_along.xzy : rest_along);
        along = normalize(along - N * dot(along, N));
        across = cross(N, along);
        // 筋の座標。正面は画面の横と縦、側面は輪郭の向き (横か縦の近い方) と奥行き
        float s, c;
        sincos(st.params.y, s, c);
        bool front = abs(rn.z) >= HAIRLINE_SIDE, wide = abs(rn.x) <= abs(rn.y);
        float2 at = front ? rp.xy : float2(wide ? rp.x : rp.y, rp.z);
        float2 at_dx = front ? rest_dx.xy : float2(wide ? rest_dx.x : rest_dx.y, rest_dx.z);
        float2 at_dy = front ? rest_dy.xy : float2(wide ? rest_dy.x : rest_dy.y, rest_dy.z);
        float2 line_at = float2(dot(at, float2(c, s)), dot(at, float2(-s, c)));
        float pixel = length(float2(dot(at_dx, float2(-s, c)), dot(at_dy, float2(-s, c))));
        if (front) line_at.x += rp.z;  // 奥まで続く面で、同じ濃淡が並ばないように
        if (circular && front) {
            line_at = float2(0.0, length(at));
            pixel = max(length(at_dx), length(at_dy));
        }
        float size = st.params.w;
        float mark = hairline_streak(line_at.x / size, line_at.y / size, pixel / size) * saturate(st.params.z);
        N = normalize(N + across * (mark * 0.15));
        streak = 1.0 + mark * 0.6;
    }
    [branch] if (glitter) {
        RestFrame rf = rest_frame(rest_dx, rest_dy, dpx, dpy);
        float pixel = max(length(rest_dx), length(rest_dy)) / st.params.y;
        float far = smoothstep(0.3, 0.8, pixel);  // 粒が画素より小さくなったら平均にする (ちらつき対策)
        float4 flake = glitter_flake((i.rest - proj_center) / st.params.y, rest_normal(rf, N), saturate(st.params.x), pixel);
        float3 lean = rest_to_world(rf, flake.xyz);
        lean *= length(flake.xyz) / max(length(lean), 1e-6);
        layer_n = normalize(N + lean * (saturate(st.params.w) * (1.0 - far)));
        layer_rough = lerp(GLITTER_ROUGHNESS, GLITTER_FAR_ROUGHNESS, far);
        layer_cover = lerp(flake.w, glitter_coverage(st.params.x), far);
    }
    if (coat) {
        layer_n = to_world_normal(smooth_on, i.copy);
#ifdef TEXTURES
        if (cut) layer_n = visible_normal(carved_side(layer_n, V, dpx, dpy), face_n, V);
#endif
        if (dot(layer_n, V) < 0.0) layer_n = -layer_n;
    }
    bool layered = coat || glitter;
#endif
    float n_dot_v = max(dot(N, V), 1e-4);
    float3 R = reflect(-V, N);
    float d0 = dielectric_specular_f0(m);
    float3 f0 = lerp(float3(d0, d0, d0), m.base_color, metal);
    if (iri > 0.0) f0 = lerp(f0, thin_film_reflectance(n_dot_v, film, f0), iri);  // core の iridescent_f0
#ifdef STYLES
    bool halftone = st.type == SHADER_HALFTONE, toon = st.type == SHADER_TOON || halftone;
    bool velvet = st.type == SHADER_VELVET, scatter = st.type == SHADER_SUBSURFACE;
    if (toon) f0 = float3(1, 1, 1);  // 映り込みの光をそのまま集めて、下で段に分ける
#endif

    // 映り込み (split-sum) + 多重散乱の補正
#ifdef STYLES
    float brdf_rough = hair ? pow(a_along * a_across, 0.25) : rough;
    float3 brdf = env_brdf_approx(f0, brdf_rough, n_dot_v);
    float e = max(env_brdf_approx(float3(1, 1, 1), brdf_rough, n_dot_v).x, 1e-3);
#else
    float3 brdf = env_brdf_approx(f0, rough, n_dot_v);
    float e = max(env_brdf_approx(float3(1, 1, 1), rough, n_dot_v).x, 1e-3);
#endif
    float3 comp = 1.0 + f0 * (1.0 / e - 1.0);
#if defined(REFLECT_SURFACE) || defined(REFLECT_DRAW)
    {
        // どの面の向きへ、ほかの物をどれだけ映すか (core の reflects_objects・reflection_share)。クリアコートは強く映る方の層
        float3 back = brdf * comp;
        float under = max(back.r, max(back.g, back.b)), over = 0.0;
        if (coat) {
            float coat_v = max(dot(layer_n, V), 1e-4);
            over = env_brdf_approx(float3(COAT_F0, COAT_F0, COAT_F0), layer_rough, coat_v).x * saturate(st.params.x);
            under *= 1.0 - coat_reflectance(st, coat_v);
        }
        float under_seen = reflection_share(under, luminance_of(m.base_color) * (1.0 - metal) * (1.0 - saturate(m.transmission)), brdf_rough);
        float over_seen = reflection_share(over, under, layer_rough);
        bool top = over_seen * over > under_seen * under;
        reflect_share = top ? over_seen : under_seen;
        reflect_rough = top ? layer_rough : brdf_rough;
        reflect_n = top ? layer_n : N;
        // 段に分ける種類・光を使わない種類・影だけの床には映さない。中を通る光を追うクリスタルは crystal.hlsl が足す
        if (toon || velvet || st.type == SHADER_FLAT || (item_flags & 2u) != 0u || alpha * m.opacity < 0.002 ||
            (range_refract == 2u && m.transmission > 0.0 && metal < 1.0)) reflect_share = 0.0;
    }
#endif
#ifdef REFLECT_SURFACE
    return float4(0.0, 0.0, 0.0, 0.0);
#else
    float env_gain = env_reflection;
#ifdef REFLECT_DRAW
    float4 objects = float4(0.0, 0.0, 0.0, 0.0);
    float object_pixel = max(max(length(ddx(i.wpos)), length(ddy(i.wpos))), 1e-6);
    [branch] if (range_reflect != 0u && reflect_share > 0.0) objects = object_reflection(i.wpos, reflect_n, i.pos.xy, object_pixel);
    env_gain = 1.0;
#endif
#ifdef STYLES
    // 環境を読む所を 1 か所にする (シェーダのコンパイルの時間を延ばさないため)。ふつうは 1 回、
    // ヘアラインは伸びる向きへ法線を振って何回か、重ねる層 (膜・粒) があれば最後にその分
    float3 env_dx = ddx(R), env_dy = ddy(R);
    int env_taps = hair ? HAIRLINE_TAPS : 1;
    float env_rough = hair ? hairline_tap_roughness(a_along, a_across) : rough;
    float3 env_sum = float3(0, 0, 0), layer = float3(0, 0, 0);
    float env_weight = 1e-4;
#ifdef RAYS
    // 段に分ける種類・光を使わない種類は、周りの光を今までどおり環境から読む (光の強さを平均してから分けるため)
    bool traced = !toon && st.type != SHADER_FLAT;
    [loop] for (int tap = 0; tap < (traced ? 0 : 1); ++tap) {
#else
    [loop] for (int tap = 0; tap < env_taps + (layered ? 1 : 0); ++tap) {
#endif
        bool upper = tap >= env_taps;
        float3 h = upper ? layer_n : hair ? normalize(N + across * hairline_tap(tap, a_across)) : N;
        float3 dir = reflect(-V, h);
        float3 seen = sample_env_footprint(dir, env_dx, env_dy, upper ? layer_rough : env_rough);
#ifdef REFLECT_DRAW
        seen *= env_reflection;
        if (!upper || coat) seen = seen * (1.0 - objects.a) + objects.rgb;
#endif
        float w = hair ? max(dot(N, dir), 0.0) : 1.0;
        if (upper) layer = seen;
        else {
            env_sum += seen * w;
            env_weight += w;
        }
    }
    float3 color = env_sum * (env_gain * streak / (hair ? env_weight : 1.0)) * brdf * comp;
    float3 layer_f0 = coat ? float3(COAT_F0, COAT_F0, COAT_F0) : st.color * st.params.z;
#ifdef REFLECT_DRAW
    if (range_reflect == 2u) clip(objects.a - 1e-4);  // 物の映らない画素は、もう描いてある (環境を読んだ後に: 隣との差が要る)
#endif
    layer *= env_gain * occlusion * env_brdf_approx(layer_f0, layer_rough, max(dot(layer_n, V), 1e-4));
#ifdef RAYS
    float3 ray_layer = float3(0.0, 0.0, 0.0);  // 重ねる層が返す割合
    if (layered) ray_layer = occlusion * env_brdf_approx(layer_f0, layer_rough, max(dot(layer_n, V), 1e-4));
    if (traced && !velvet) ray_lobes.reflected = brdf * comp * (streak * occlusion);
#endif
#else
    float3 color = sample_env_footprint(R, ddx(R), ddy(R), rough) * env_reflection * brdf * comp;
#endif
#ifdef TEXTURES
    color *= occlusion;  // AO は周りから来る光だけを減らす
#endif

    // ライト: GGX ハイライト + 拡散 (core の shade_surface と同じ)
    float3 direct = float3(0, 0, 0);
#ifdef STYLES
    if (velvet) color = float3(0, 0, 0);  // ベルベットの面は映り込まない
    float3 fuzz = float3(0, 0, 0);        // 毛足に当たる光
#endif
    // 影だけ (影だけの床。Element 3D の Matte Shadow): 自分は見えず、ライトの光が影で減った割合をαで出す (色は黒)。
    // 割合はライトごとの届く光 (明るさ × 面への当たり方) で重み付けする。影を調べる所を 1 か所にする
    // (シェーダのコンパイルの時間を延ばさないため)
    // 集光模様と影の色は、床の基本色に当たった光として足す (後ろの色は分からないので、αだけでは明るくできない。M2-37)
#ifndef RAYS
    // 視点からこの面までの霧 (レイトレーシングは、光線で集めた光を足した後で掛ける。fog_screen.hlsl)
    float4 fog = float4(0.0, 0.0, 0.0, 1.0);
    [branch] if (fog_on != 0u) fog = fog_at(i.wpos);
#endif
    bool matte = (item_flags & 2u) != 0u, glass = m.transmission > 0.0 && metal < 1.0;
    float lost = 0.0, total = 0.0;
    float3 colored = float3(0.0, 0.0, 0.0);
    [loop] for (uint li = 0; li < light_count; ++li) {
        float3 Ld, Ls;
        float spec_scale;
        float3 rad = sample_light(lights[li], i.wpos, N, V, rough, Ld, Ls, spec_scale);
        if (max(rad.r, max(rad.g, rad.b)) <= 0.0) continue;
#ifdef TEXTURES
        float3 k = light_shadow(li, i.wpos, face_n, noise, glass);
#ifdef STYLES
        if (scatter) {
            direct += rad * subsurface_light(st, dot(N, Ld), -dot(V, normalize(Ld + N * THROUGH_BEND)), k);
        }
#endif
        if (tex_on(4u) || tex_on(8u)) k *= saturate(dot(face_n, Ld) * 10.0);  // 法線マップで傾いても、光に背を向けた面は照らさない
#else
        float3 k = light_shadow(li, i.wpos, N, noise, glass);  // ライトの影 (S4-6)。暗さを掛けた届く割合
#endif
        if (matte) {
            float wgt = dot(rad, float3(0.2126, 0.7152, 0.0722)) * saturate(dot(N, Ld));
            float least = saturate(min(k.r, min(k.g, k.b)));
            total += wgt;
            lost += wgt * (1.0 - least);
            colored += rad * (saturate(dot(N, Ld)) * (k - least));
            continue;
        }
        rad *= k;
        if (max(rad.r, max(rad.g, rad.b)) <= 0.0) continue;
#ifdef STYLES
        [branch] if (velvet) fuzz += rad * velvet_lobe(dot(N, Ld), n_dot_v, dot(N, normalize(Ld + V)), st.params.y);
        else if (hair) {
            float3 H = normalize(Ls + V);
            float D = min(anisotropic_ggx(dot(along, H), dot(across, H), saturate(dot(N, H)), a_along, a_across), 1000.0);
            float3 F = f0 + (1.0 - f0) * pow(1.0 - saturate(dot(V, H)), 5.0);
            color += F * rad * (D * 0.25 * saturate(dot(N, Ls)) * streak *
                                sqrt(spec_scale * area_highlight_scale(spec_scale, rough, a_across)));
        }
        else color += ggx_highlight(N, V, Ls, f0, rough) * rad * spec_scale;
        [branch] if (layered) {
            layer += ggx_highlight(layer_n, V, Ls, layer_f0, layer_rough) * rad *
                     area_highlight_scale(spec_scale, rough, max(layer_rough * layer_rough, 0.002));
        }
#else
        color += ggx_highlight(N, V, Ls, f0, rough) * rad * spec_scale;
#endif
#ifdef STYLES
        if (scatter) continue;  // 影を掛ける前に足した
#endif
        direct += rad * saturate(dot(N, Ld));
    }
    if (matte) {
        float4 cast = float4(fit_light(colored * m.base_color * exposure), total > 0.0 ? saturate(lost / total) : 0.0) * alpha;
#ifndef RAYS
        cast = fog_over(fog, cast);
#endif
        return cast;
    }

    // 拡散 (非金属のみ)。周囲の光は一番ぼかしたレベルで近似する
    float3 diff = m.base_color * ((1.0 - metal) * (1.0 - saturate(m.transmission)));
#if defined(STYLES)
#ifdef RAYS
    float3 around = float3(0.0, 0.0, 0.0);
    if (!traced) around = sample_env_diffuse(N) + ambient;
#else
    float3 around = sample_env_diffuse(N) + ambient;
#endif
    if (scatter) around += sample_env_diffuse(-N) * max(st.color, 0.0) * (0.5 * st.params.z);  // 裏からの環境の光
    around *= occlusion;
    float3 lit = around + direct;
    // トゥーン: 非金属は拡散の光、金属は映り込みの光で段を決める
    float3 toon_light = lerp(lit, color, metal);
    float2 footprint = fwidth(float2(luminance_of(toon_light), luminance_of(color)));
    if (toon) {
        color = halftone ? halftone_color(st, m.base_color, toon_light, color, frame_px, footprint.y)
                         : toon_color(st, m.base_color, toon_light, color, footprint);
        diff = float3(0, 0, 0);
    } else if (velvet) {
        float albedo = velvet_albedo(n_dot_v, st.params.y);
        color = st.color * (around * albedo + fuzz) * st.params.x;
        diff *= 1.0 - saturate(max(st.color.r, max(st.color.g, st.color.b)) * st.params.x * albedo);
    } else if (st.type == SHADER_FLAT) {
        color = m.base_color;
        diff = float3(0, 0, 0);
    }
    color += diff * lit;
#ifdef RAYS
    if (traced) ray_lobes.diffused = diff * occlusion;
    if (velvet) ray_lobes.diffused += st.color * (velvet_albedo(n_dot_v, st.params.y) * st.params.x * occlusion);
#endif
#elif defined(TEXTURES)
    color += diff * ((sample_env_diffuse(N) + ambient) * occlusion + direct);
#else
    color += diff * (sample_env_diffuse(N) + ambient + direct);
#endif
    // クリスタル: 屈折した向きの環境 (赤・緑・青で屈折率をずらす)。透けて見える分はαを下げる
    // 厚みのある質感は、後ろに描いた物も曲げて見せる (写しは露出を掛けた後の色なので、最後に足す)
    float4 behind = float4(0.0, 0.0, 0.0, 0.0);
    bool volume = range_refract == 1u && m.thickness > 0.0 && m.transmission > 0.0 && metal < 1.0;
    bool crystal = range_refract == 2u && m.transmission > 0.0 && metal < 1.0;
    [branch] if (volume) {
        if ((item_flags & 4u) != 0u) {
            float4 c = mul(view_proj, float4(i.wpos, 1.0));
            lens_shift = i.pos.xy * copy_info.xy - (0.5 + float2(0.5, -0.5) * c.xy / max(c.w, 1e-3));
        }
        float ior = clamp(m.ior, 1.0, 4.0);
        float disp = clamp(m.dispersion, 0.0, 0.5);
        float lod = min(log2(max(frame_info.w, 1.0)) * rough * saturate(ior * 2.0 - 2.0) * saturate(m.thickness / VOLUME_FULL), copy_info.z);
        float4 br = scene_behind(i.wpos, V, N, m, ior - disp, lod);
        float4 bg = scene_behind(i.wpos, V, N, m, ior, lod);
        float4 bb = scene_behind(i.wpos, V, N, m, ior + disp, lod);
        behind = float4(br.r, bg.g, bb.b, saturate((br.a + bg.a + bb.a) / 3.0));
#ifndef RAYS
        if (fog_on != 0u) behind = fog_remove(fog, behind);  // 面より手前の霧は、最後にまとめて掛ける
#endif
    }
    // 屈折した向きの、隣の画素との差 (分散の 3 色で同じものを使う。微分は分岐の外で取る)
    float3 through = refracted_direction(V, N, clamp(m.ior, 1.0, 4.0), m.refraction);
    float3 tdx = ddx(through), tdy = ddy(through);
    float3 scene_color;
    float4 tt = transmission_terms(m, N, V, behind.a, scene_color);
    [branch] if (crystal) {
        behind = crystal_seen(i.pos.xy);
        float enter = saturate(m.transmission) * (1.0 - metal) * (1.0 - (d0 + (1.0 - d0) * pow(1.0 - saturate(dot(N, V)), 5.0)));
        scene_color = float3(enter, enter, enter);
        tt = float4(0.0, 0.0, 0.0, 1.0 - enter * behind.a);
    }
#ifdef RAYS
    if (traced) {
        float in_side = saturate(m.transmission) * (1.0 - metal);
        ray_lobes.through = in_side * (1.0 - (d0 + (1.0 - d0) * pow(1.0 - saturate(dot(N, V)), 5.0)));
        tt = float4(0.0, 0.0, 0.0, 1.0);
    }
#endif
    if (max(tt.r, max(tt.g, tt.b)) > 0.0) {
        float ior = clamp(m.ior, 1.0, 4.0);
        float disp = clamp(m.dispersion, 0.0, 0.5);
        float refr = m.refraction;
        float3 seen = float3(crystal_through(V, N, ior - disp, rough, refr, tdx, tdy).r,
                             crystal_through(V, N, ior, rough, refr, tdx, tdy).g,
                             crystal_through(V, N, ior + disp, rough, refr, tdx, tdy).b);
        color += seen * tt.rgb;
    }
    color *= groove_occ;  // 側面の溝の奥 (光だけ暗くする)
#ifdef RAYS
    float3 ray_keep = groove_occ.xxx;  // 下の面が返す光に、この後で掛かる割合
#endif
#ifdef STYLES
    if (coat) {
        // 膜が返した分だけ下を暗くし、膜の色を掛ける
        float coat_v = max(dot(layer_n, V), 1e-4);
        float3 below = coat_tint(st, coat_v) * (1.0 - coat_reflectance(st, coat_v));
        color = color * below + layer * (saturate(st.params.x) * groove_occ);
        scene_color *= below;
#ifdef RAYS
        ray_keep *= below;
        ray_layer *= saturate(st.params.x) * groove_occ;
#endif
    }
    if (glitter) {
        color = lerp(color, layer * groove_occ, layer_cover);
        tt.a = lerp(tt.a, 1.0, layer_cover);
        scene_color *= 1.0 - layer_cover;
#ifdef RAYS
        ray_keep *= 1.0 - layer_cover;
        ray_layer *= groove_occ * layer_cover;
#endif
    }
    if (st.type == SHADER_FRESNEL) {
        // 輪郭の色を重ねる。輪郭は透けない (core の fresnel_rim・surface_coverage)
        float rim = saturate(st.params.x) * pow(max(1.0 - saturate(n_dot_v), 1e-6), max(st.params.y, 0.01));
        color = lerp(color, st.color, rim);
        tt.a = lerp(tt.a, 1.0, rim);
        scene_color *= 1.0 - rim;
#ifdef RAYS
        ray_keep *= 1.0 - rim;
#endif
    }
#endif
    // 発光 (core の edge_emission: 輪郭ほど強くする割合。0 ならどこも同じ)
    float edge = 1.0 - saturate(n_dot_v);
    color += m.emission * (1.0 + m.emission_edge * (edge * edge - 1.0));
    color += shine_light(i.opos, slot);  // シャイン
    // 乗算済み: 透けて見える分は色を足していないので、αだけ下げる。半透明の質感は不透明度を色とαに掛ける (M1-2)
    float shown = alpha * m.opacity;
    float4 result = float4(fit_light(color * exposure), tt.a);
#ifdef RAYS
    // 半透明は混ぜずに、不透明度のくじに当たった回だけ描く (何十回も平均すると同じ割合になる)。
    // 文字の不透明度は文字ごとに同じくじ (文字全体を 1 枚の板のように薄くする)、質感の不透明度は表の面と裏の面で別のくじ
    clip(alpha - ray_lottery(1000u + env_pad.x * 64u + i.letter * 4096u + i.copy * 0x9e3779b1u) - 1e-6);
    clip(m.opacity - ray_lottery(2000u + env_pad.x * 64u + i.copy * 0x9e3779b1u + (dot(i.nrm, V) < 0.0 ? 32u : 0u) + (slot & 31u)) - 1e-6);
    ray_lobes.reflected *= ray_keep;
    ray_lobes.diffused *= ray_keep;
    ray_lobes.through *= ray_keep.g;
    ray_lobes.reflect_n = hair ? normalize(N + across * hairline_tap(int(ray_lottery(3u) * float(HAIRLINE_TAPS)), a_across)) : N;
    ray_lobes.reflect_rough = env_rough;
    ray_lobes.base_n = N;
    ray_lobes.rough = rough;
    ray_lobes.glass = m;
    if (layered) {
        // 下の面の映り込みと重ねる層は、返す割合に比例したくじで片方だけを追う
        float under = max(ray_lobes.reflected.r, max(ray_lobes.reflected.g, ray_lobes.reflected.b));
        float over = max(ray_layer.r, max(ray_layer.g, ray_layer.b));
        bool upper = ray_lottery(4u) * (under + over) < over;
        ray_lobes.reflected = upper ? ray_layer * ((under + over) / max(over, 1e-6)) : ray_lobes.reflected * ((under + over) / max(under, 1e-6));
        if (upper) {
            ray_lobes.reflect_n = layer_n;
            ray_lobes.reflect_rough = layer_rough;
        }
    }
    return result;
#else
    if (range_refract == 0u) return fog_over(fog, result * shown);
    // 写しを読む範囲は混ぜずに上書きする。厚みのある面の後ろの物は曲げて足したので、まっすぐの絵は薄くする分だけ残す
    float4 straight = scene_copy.Load(int3(i.pos.xy, 0));
    result.rgb += behind.rgb * scene_color;
    if (volume || crystal) {  // 後ろの絵ごと置き換えるので、後ろが透ける分にも霧を掛ける
        if (fog_on != 0u) result = fog_cover(fog, result);
        return result * shown + straight * (1.0 - shown);
    }
    return fog_over(fog, result * shown) + straight * (1.0 - result.a * shown);
#endif  // RAYS
#endif  // REFLECT_SURFACE
}

#if defined(RAYS) || defined(CRYSTAL) || defined(REFLECT) || defined(REFLECT_SURFACE) || defined(REFLECT_DRAW) || defined(CAUSTICS)
#include "raytrace.hlsl"
#endif
#ifdef CAUSTICS
#include "caustics.hlsl"
#endif
#if defined(FOG_VOLUME) || defined(VOLUME) || defined(MOTES)
#include "fog_volume.hlsl"
#endif
#ifdef VOLUME
#include "volume.hlsl"
#endif
#ifdef MOTES
#include "motes.hlsl"
#endif
#ifdef CRYSTAL
#include "crystal.hlsl"
#endif
#if defined(REFLECT) || defined(REFLECT_SURFACE) || defined(REFLECT_DRAW)
#include "reflect.hlsl"
#endif
