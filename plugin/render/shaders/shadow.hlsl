// ライトの影 (S4-6): ライトから見た奥行きだけを描く (vsshadow。ピクセルシェーダなし)
// 行列はワールド → スライスのクリップ (core の scene3d::ShadowSlice::view_proj × オブジェクトのワールド行列)
cbuffer ShadowPass : register(b0) {
    row_major float4x4 slice_world_view_proj;
};

float4 vsshadow(float3 pos : POSITION) : SV_Position {
    return mul(slice_world_view_proj, float4(pos, 1.0));
}
