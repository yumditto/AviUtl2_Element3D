// B方式: HDR の描画結果をトーンマップして object 画像へ書き込むシェーダ (vsmain / psmain)
// 全画面三角形 1 枚 (頂点バッファなし、Draw(3))
// 本体の object 画像 (内部形式 HF64 = R16G16B16A16_FLOAT) は乗算済みα・ガンマ済み (sRGB) の値 (docs/s4-color.md)。
// SDK の input2.h / output2.h が HF64 を「乗算済みα」と書き、SDK の例は色の値 (0〜255) をそのまま書く
Texture2D<float4> src : register(t0);
Texture2D<float4> bloom : register(t1);  // ブルームのにじみ (1/2 の大きさ)。bloom_intensity > 0 のときだけ
Texture2D<float4> glint : register(t2);  // グリントの筋 (1/2 の大きさ)。glint_intensity > 0 のときだけ
Texture2D<float4> shadow_mask : register(t3);  // 影: ぼかした α (1/2 の大きさ、r)。shadow_sharp なら使わない
SamplerState linear_clamp : register(s0);
SamplerState border_zero : register(s1);  // 画像の外は 0 (影をずらした先)

cbuffer Post : register(b0) {
    uint tonemap;  // 0 = 切り捨て, 1 = ACES 近似
    uint encode_srgb;  // 1 なら sRGB の曲線でエンコード (core の text3d::linear_to_srgb と同じ)、0 ならリニアのまま
    float bloom_intensity;
    float glint_intensity;
    float2 out_size;  // 内部の大きさ (px) = 出力 × ssaa
    uint ssaa;        // 高品質の縮小の倍率 (ssaa × ssaa 画素を 1 画素にまとめる)
    float pad2;
    // 文字の影 (core/include/text3d/drop_shadow.hpp)。shadow_opacity 0 ならなし
    float3 shadow_color;  float shadow_opacity;  // 表示の色 (トーンマップの後に重ねる)
    float2 shadow_offset; uint shadow_sharp;     float shadow_pad;  // ずらす量 (px、y 下)、1 なら t0 の α を直接読む
};

float4 vsmain(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// 画素ごとの揺らぎ -0.5〜0.5 (interleaved gradient noise, Jimenez 2014)
float dither(float2 p) {
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))) - 0.5;
}

// core の text3d::linear_to_srgb と同じ (0〜1)
float3 linear_to_srgb(float3 c) {
    c = saturate(c);
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
    return float3(c.r <= 0.0031308 ? lo.r : hi.r, c.g <= 0.0031308 ? lo.g : hi.g, c.b <= 0.0031308 ? lo.b : hi.b);
}

float3 aces(float3 x) {
    return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}

// 内部の 1 画素 (ip = 画素の中心) をトーンマップして、乗算済みαの表示の色にする
float4 shade(float2 ip, bool glow) {
    float4 c = src.Load(int3(int2(ip), 0));
    if (glow) {
        // core の apply_glow / bloom_composite と同じ: にじみと筋を足し、その明るさの分だけ不透明度を上げる
        float2 uv = ip / out_size;
        float3 b = float3(0.0, 0.0, 0.0);
        if (bloom_intensity > 0.0) b += bloom.SampleLevel(linear_clamp, uv, 0).rgb * bloom_intensity;
        if (glint_intensity > 0.0) b += glint.SampleLevel(linear_clamp, uv, 0).rgb * glint_intensity;
        float g = saturate(max(b.r, max(b.g, b.b)));
        c = float4(c.rgb + b, c.a + g * (1.0 - c.a));
    }
    float4 o = float4(0.0, 0.0, 0.0, 0.0);
    if (c.a > 0.0) {
        float3 rgb = max(c.rgb / c.a, 0.0);
        rgb = tonemap ? aces(rgb) : saturate(rgb);
        if (encode_srgb != 0u) rgb = linear_to_srgb(rgb);
        o = float4(rgb * c.a, c.a);
    }
    if (shadow_opacity > 0.0) {
        // core の drop_shadow_alpha / drop_shadow_composite と同じ: ずらした所の α を、文字の後ろに影の色で置く
        float2 uv = (ip - shadow_offset) / out_size;
        float s = shadow_sharp != 0u ? src.SampleLevel(border_zero, uv, 0).a : shadow_mask.SampleLevel(border_zero, uv, 0).r;
        float k = saturate(s) * shadow_opacity * (1.0 - o.a);
        o = float4(o.rgb + shadow_color * k, o.a + k);
    }
    return o;
}

// 乗算済みαのまま出力する (本体の画像は乗算済みα: SDK の VERTEX_COLOR のコメント・サンプル case 3)
// 高品質の縮小なら ssaa × ssaa 画素をそれぞれトーンマップしてから平均する (試し描きの --ss と同じ)
float4 psmain(float4 pos : SV_Position) : SV_Target {
    bool glow = bloom_intensity > 0.0 || glint_intensity > 0.0;
    uint k = max(ssaa, 1u);
    float2 base = floor(pos.xy) * (float)k;
    float4 o = float4(0.0, 0.0, 0.0, 0.0);
    [loop] for (uint j = 0; j < k; ++j) {
        [loop] for (uint i = 0; i < k; ++i) o += shade(base + float2((float)i + 0.5, (float)j + 0.5), glow);
    }
    o /= (float)(k * k);
    if (o.a <= 0.0) return float4(0, 0, 0, 0);
    if (glow || shadow_opacity > 0.0) {
        // にじみ・影の薄い所が 8 ビットで段 (輪) にならないよう、1/255 未満の揺らぎを足す (12/08 実機画像で輪が見えた)
        float n = dither(pos.xy) / 255.0;
        o.a = saturate(o.a + n);
        o.rgb = min(max(o.rgb + n, 0.0), o.a);  // 乗算済みα: 色は不透明度を超えない
    }
    return o;
}
