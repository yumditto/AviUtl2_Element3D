// B方式: 霧と光の筋 (M2-54。docs/m2-volume.md)。立体の格子を引く側。scene.hlsl・ao.hlsl・fog_screen.hlsl が #include する
//
// 格子 fog_volume の 1 点 = 視点からその区切りの手前の端までの霧が足す光 S (rgb。露出済み) と、奥の光が届く割合 T (a)。
// 横と縦は画面 (被写界深度でレンズの位置をずらしたときも、真ん中の視点の画面)、奥行きは core の fog_slice_coord の区切り。
// 格子は fog_volume.hlsl が 1 フレームに 1 回だけ作る。cbuffer を置かなければ fog_on = 0 で、霧は掛からない。
// 式は core の fog.cpp を写したもの。変えるときは両方をそろえる。env_sampler (線形補間) を先に宣言しておくこと
cbuffer Fog : register(b9) {
    row_major float4x4 fog_view_proj;  // ワールド → 真ん中の視点のクリップ
    float fog_first; float fog_log; float fog_slices; uint fog_on;  // 初めの奥行き、1 / log2(1 + 幅 / FOG_SLICE_SCALE)、区切りの数 (fog_cells.z - 1)
    // ここから下は fog_volume.hlsl と fog_screen.hlsl だけが読む
    float3 fog_center;  float fog_thick;    // 画素の向き (正面の向きに 1 進む長さ。core の view_rays)、濃さ (1 px あたり)
    float3 fog_right;   float fog_start;
    float3 fog_down;    float fog_range;
    float3 fog_color;   float fog_side;     // 散らす光に掛ける色、散らす向きの偏り
    float3 fog_ambient; float fog_light;
    float fog_base;     float fog_fade;     // 高さ: 基準の Y、3 / 薄くなる高さ (0 なら使わない)
    float fog_noise;    float fog_noise_scale;
    float3 fog_noise_offset; float fog_noise_cos;
    uint3 fog_cells;    float fog_noise_sin;
    uint fog_steps;     float2 fog_pixel;   float fog_pad;  // fog_pixel: 1 / 描く先の大きさ
    float4 fog_gain[8]; // ライトごとの強さ
};
Texture3D<float4> fog_volume : register(t29);

static const float FOG_SLICE_SCALE = 700.0;         // core の kFogSliceScale
static const float FOG_MIN_THROUGH = 1.0 / 256.0;  // core の kFogMinThrough
static const float FOG_FAR = 1e9;

// 画面の位置 uv・奥行き z までの霧
// 奥行きの向きは 3 次の B スプラインで読む (線形補間だと、斜めの面に区切りの縞が見える)。4 点の重みを、線形補間 2 回にまとめる
float4 fog_lookup(float2 uv, float z) {
    float w = saturate(log2(1.0 + max(z - fog_first, 0.0) / FOG_SLICE_SCALE) * fog_log) * fog_slices;
    // 格子の点 i は画面の i / 数 の所の値 (fog_volume.hlsl の csfogsum)
    float2 texel = 1.0 / float2(fog_cells.xy), at = clamp(uv + texel * 0.5, texel * 0.5, 1.0 - texel * 0.5);
    float i = floor(w), f = w - i, g = 1.0 - f;
    float w0 = g * g * g / 6.0, w3 = f * f * f / 6.0, w1 = 2.0 / 3.0 - f * f * (1.0 - 0.5 * f), w2 = 1.0 - w0 - w1 - w3;
    float depth = 1.0 / float(fog_cells.z);
    float4 c = fog_volume.SampleLevel(env_sampler, float3(at, (i - 0.5 + w1 / (w0 + w1)) * depth), 0.0) * (w0 + w1) +
               fog_volume.SampleLevel(env_sampler, float3(at, (i + 1.5 + w3 / (w2 + w3)) * depth), 0.0) * (w2 + w3);
    return lerp(float4(0.0, 0.0, 0.0, 1.0), c, min(w, 1.0));
}

// 点 p までの霧
float4 fog_at(float3 p) {
    float4 c = mul(fog_view_proj, float4(p, 1.0));
    return fog_lookup(0.5 + float2(0.5, -0.5) * c.xy / max(c.w, 1e-3), c.w);
}

// core の fog_over・fog_cover・fog_remove
float4 fog_over(float4 f, float4 c) { return float4(c.rgb * f.a + f.rgb * c.a, c.a); }
float4 fog_cover(float4 f, float4 c) { return float4(c.rgb * f.a + f.rgb, 1.0 - f.a * (1.0 - c.a)); }
float4 fog_remove(float4 f, float4 c) {
    float inverse = 1.0 / max(f.a, FOG_MIN_THROUGH);
    return float4(max((c.rgb - f.rgb) * inverse, 0.0), saturate(1.0 - (1.0 - c.a) * inverse));
}
