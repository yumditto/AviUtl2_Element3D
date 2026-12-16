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
    uint deform_count;   float deform_eps;  float2 deform_pad;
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

float4 vsshadow(float3 pos : POSITION) : SV_Position {
    return mul(slice_world_view_proj, float4(deform_point(pos), 1.0));
}
