// ライトの影 (S4-6): ライトから見た奥行きだけを描く (vsshadow。ピクセルシェーダなし)
// 行列はワールド → スライスのクリップ (core の scene3d::ShadowSlice::view_proj × オブジェクトのワールド行列)
// 変形 (S6-5。core の scene3d::DeformOp)。type: 0 曲げ, 1 ねじり, 2 先細り, 3 波打ち。
// deform_point は core の scene3d::deform_point (core/src/scene3d/deform.cpp) を写したもの。式を変えるときは両方をそろえる
// (scene.hlsl と shadow.hlsl の両方にある)
struct Deform {
    float3 axis;   uint type;
    float3 u;      float lo;
    float3 v;      float hi;
    float3 center; float base;
    float length;  float amount; float freq; float phase;
};

cbuffer ShadowPass : register(b0) {
    row_major float4x4 slice_world_view_proj;
    Deform deforms[4];  // 変形 (S6-5。scene.hlsl と同じ)
    uint deform_count;   float deform_eps;
    // 切り抜きの影 (M1-5): 平面・三面投影の範囲 (scene.hlsl と同じ)
    float proj_inv_planar; float proj_inv_box;
    float3 proj_center;
    uint deform_in_group;  // くり抜き・合体のグループの変形 (M2-17。scene.hlsl と同じ)
    float4 deform_to[3];
    float4 deform_from[3];
};

float3 deform_point(float3 p) {
    for (uint k = 0u; k < deform_count; ++k) {
        Deform d = deforms[k];
        float3 q = p - d.center;
        float t = dot(q, d.axis);
        if (d.type == 0u) {
            float w = dot(q, d.u);
            float dd = t - d.base;
            float dc = clamp(dd, d.lo - d.base, d.hi - d.base);
            float th = d.amount * dc / d.length;
            float sn = sin(th), cs = cos(th);
            float s = 1.0, vv = 0.5 * th;  // sin(θ)/θ と (1 - cos θ)/θ (θ が小さいときは級数)
            if (abs(th) > 1e-4) { s = sn / th; vv = (1.0 - cs) / th; }
            float e = dd - dc;  // 範囲の外: 端の向きにまっすぐ
            float along = d.base + dc * s - w * sn + e * cs;
            float w2 = dc * vv + w * cs + e * sn;
            p += d.axis * (along - t) + d.u * (w2 - w);
        } else if (d.type == 1u) {
            float th = d.amount * (t - d.base) / d.length;
            float sn = sin(th), cs = cos(th);
            float pu = dot(q, d.u), pv = dot(q, d.v);
            p += d.u * (pu * cs - pv * sn - pu) + d.v * (pu * sn + pv * cs - pv);
        } else if (d.type == 2u) {
            float s = max(1.0 - d.amount * abs(t - d.base) / d.length, 0.0);
            float pu = dot(q, d.u), pv = dot(q, d.v);
            p += (d.u * pu + d.v * pv) * (s - 1.0);
        } else {
            p += d.u * (d.amount * sin(d.freq * (t - d.base) + d.phase));
        }
    }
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

float4 vsshadow(float3 pos : POSITION) : SV_Position {
    return mul(slice_world_view_proj, float4(deformed(pos), 1.0));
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

MaskOut vsshadowmask(MaskIn i) {
    MaskOut o;
    o.pos = mul(slice_world_view_proj, float4(deformed(i.pos), 1.0));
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
