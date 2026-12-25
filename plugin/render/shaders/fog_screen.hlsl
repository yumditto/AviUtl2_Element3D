// B方式: 霧 (M2-54) を画面全体に掛けるシェーダ (全画面三角形 1 枚。頂点シェーダは bloom.hlsl の vsmain)
//   psfogback : 何も無い所の霧。描いた絵の下に敷く (混ぜ方は blend_under_。環境の背景はこの後ろに敷く)
//   psfogray  : レイトレーシングで描いた面に掛ける (混ぜ方: 色 = 出力 × 今のα + 今の色 × 出力のα)
SamplerState env_sampler : register(s0);  // 線形補間 (端の外は読まない)
#include "fog.hlsl"
Texture2D<float4> ray_color : register(t0);     // 最初に見える面があるか (α)
Texture2D<float4> ray_position : register(t1);  // その位置

float4 psfogback(float4 pos : SV_Position) : SV_Target {
    float4 f = fog_lookup(pos.xy * fog_pixel, FOG_FAR);
    return float4(f.rgb, 1.0 - f.a);
}

float4 psfogray(float4 pos : SV_Position) : SV_Target {
    int3 at = int3(pos.xy, 0);
    if (!(ray_color.Load(at).a > 0.0)) return float4(0.0, 0.0, 0.0, 1.0);
    return fog_at(ray_position.Load(at).xyz);
}
