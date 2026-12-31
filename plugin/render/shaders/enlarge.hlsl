// 先読みで小さく描いた絵 (縦横半分。M2-78) を、視点の絵の大きさに広げる (plugin/scene3d/picture_keeper.cpp)。
// 全画面三角形は post.hlsl の vsmain。絵は乗算済みαなので、そのまま線形に補間してよい
Texture2D<float4> picture : register(t1);
SamplerState linear_clamp : register(s0);
cbuffer EnlargeParams : register(b0) {
    float2 to_uv;  // 視点の絵の px → 小さい絵の uv
    float2 pad;
};
float4 psenlarge(float4 pos : SV_Position) : SV_Target { return picture.SampleLevel(linear_clamp, pos.xy * to_uv, 0.0); }
