// 3D配置 (M2-18): 描いた絵の写しから、シーンの形で覆われる画素を消す (host_space_gpu.cpp の make_halo)。
// 深度は使わないので、奥行きの面で切られないように真ん中にする (手前は core で切ってある)
cbuffer Params : register(b0) { row_major float4x4 m; };
float4 vsmain(float3 pos : POSITION) : SV_Position {
    float4 p = mul(m, float4(pos, 1.0));
    p.z = 0.5 * p.w;
    return p;
}
float4 psmain() : SV_Target { return 0.0; }
