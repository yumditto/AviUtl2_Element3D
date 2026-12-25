// ライトの影 (S4-6): ライトから見た奥行きだけを描く (vsshadow。ピクセルシェーダなし)
// 行列はワールド → スライスのクリップ (core の scene3d::ShadowSlice::view_proj × オブジェクトのワールド行列)
// 変形 (S6-5。struct Deform と apply_deform)
#include "deform.hlsl"
// 写し (散布 M2-49)
#include "copies.hlsl"

cbuffer ShadowPass : register(b0) {
    row_major float4x4 slice_world_view_proj;
    Deform deforms[8];  // 変形 (S6-5。scene.hlsl と同じ)
    uint deform_count;   float deform_eps;
    // 切り抜きの影 (M1-5): 平面・三面投影の範囲 (scene.hlsl と同じ)
    float proj_inv_planar; float proj_inv_box;
    float3 proj_center;
    uint deform_in_group;  // くり抜き・合体のグループの変形 (M2-17。scene.hlsl と同じ)
    float4 deform_to[3];
    float4 deform_from[3];
    uint copy_count; uint3 copy_pad;  // 写しの数 (0 なら写しでなく 1 つ)
};

// 重ねた変形 (core の scene3d::deform_point と同じ)
float3 deform_point(float3 p) {
    for (uint k = 0u; k < deform_count; ++k) p = apply_deform(deforms[k], p);
    return p;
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

float3 deformed(float3 p) { return from_deform_space(deform_point(to_deform_space(p))); }

float3 placed(float3 p, uint copy) {
    p = deformed(p);
    [branch] if (copy_count > 0u) p = copy_point(copy, p);
    return p;
}

float4 vsshadow(float3 pos : POSITION, uint copy : SV_InstanceID) : SV_Position {
    return mul(slice_world_view_proj, float4(placed(pos, copy), 1.0));
}

// 切り抜き・半透明の画像がある質感の影 (M1-5): 画像の不透明度が足りない画素は影を落とさない
#ifdef TEXTURES
#include "texture_maps.hlsl"

// 入力の並びは scene.hlsl の VSIn と同じにする (同じ InputLayout を使うため)
struct MaskIn {
    float3 pos  : POSITION;
    float3 nrm  : NORMAL;
    uint   face : FACEID;
    float3 rest : RESTPOS;
    float4 gbox : GLYPHBOX;
    uint letter : LETTER;
    float2 uv   : TEXCOORD;
};
struct MaskOut {
    float4 pos  : SV_Position;
    float3 rest : RESTPOS;
    float2 uv   : TEXCOORD;
};

MaskOut vsshadowmask(MaskIn i, uint copy : SV_InstanceID) {
    MaskOut o;
    o.pos = mul(slice_world_view_proj, float4(placed(i.pos, copy), 1.0));
    o.rest = i.rest;
    o.uv = i.uv;
    return o;
}

void psshadowmask(MaskOut i) {
    // 三面投影の軸は rest の画面の微分で決める。ライトの視点の行列はカメラと同じ左右の向き (look_at) なので、
    // ライト側を向いた面では見た目と同じ軸になる
    TexCoord tc = texture_coord(tex_projection, i.uv, i.rest - proj_center, proj_inv_planar, proj_inv_box);
    float ta = 1.0;
    [branch] if (tex_on(0u)) ta = lerp(1.0, TEX_SAMPLE(0, tc).a, tex_slots[0].strength);
    ta = texture_opacity(tc, ta);
    // 切り抜き = 見た目と同じしきい値、半透明 = 画像が半分より透ける所は影を落とさない
    clip(tex_alpha_mode == 1u ? tex_opacity * ta - tex_cutoff : ta - 0.5);
}
#endif
