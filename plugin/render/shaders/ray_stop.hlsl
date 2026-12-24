// レイトレーシング: 粒が消えた画素を早く終える (M2-36。docs/m2-raytracing.md の「粒が消えた画素を早く終える」)
//   psraynoise : 今までの平均に、あとどれだけ粒が残っているかの見積もり (表示の色の 0〜255 の段。その 2 乗)
//   psraystop  : 見積もりが小さい画素を終わりにする
//   psrayhide  : 描かない画素の奥行きを一番手前にして、見える面の描画と光線から外す
//   psrayadd   : 続けている画素だけ、今の絵を足す (重みは混ぜ方の側で掛ける)
//   psraymean  : 足した絵を平均に直して書き戻す
// いつ・どこまで見るかは core の ray_checks・ray_noise_limit・ray_noise_masking・ray_noise_scale。頂点シェーダは bloom.hlsl の vsmain (全画面三角形 1 枚)
Texture2D<float4> image_tex : register(t0);  // 足した絵 / 今の絵
Texture2D<float4> first_tex : register(t1);  // 前に見たときの、足した絵
Texture2D<float> stop_tex : register(t2);    // 終えた画素 = 足した重みの逆数、続けている画素 = 0
Texture2D<float2> noise_tex : register(t3);  // x = 見積もりの 2 乗、y = 続けている画素なら 1

cbuffer RayStop : register(b0) {
    float first_inverse;  // 前に見たときまでの重みの逆数
    float rest_inverse;   // その後の重みの逆数
    float noise_scale;    // core の ray_noise_scale
    float noise_limit;    // core の ray_noise_limit
    float all_inverse;    // 今までの重みの逆数
    uint tonemap;         // post.hlsl と同じ
    int2 size;
};

// 数でない値 (NaN) は 0 にする
float4 load_image(int2 p) { return min(max(image_tex.Load(int3(p, 0)), 0.0), 65504.0); }

// 表示の色 (乗算済みα)。式は post.hlsl と同じ
float4 shown(float4 c) {
    float a = min(c.a, 1.0);
    float3 x = c.rgb / max(a, 1e-4);
    x = tonemap != 0u ? saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14)) : saturate(x);
    x = x <= 0.0031308 ? x * 12.92 : 1.055 * pow(max(x, 1e-6), 1.0 / 2.4) - 0.055;
    return float4(x * a, a);
}

float2 psraynoise(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    float4 all = image_tex.Load(int3(p, 0)), first = first_tex.Load(int3(p, 0));
    if (stop_tex.Load(int3(p, 0)) > 0.0 || !(all.a > 0.0)) discard;  // 終えた所と何も無い所は (0, 0) のまま
    float4 d = abs(shown(max(first, 0.0) * first_inverse) - shown(max(all - first, 0.0) * rest_inverse));
    float e = max(max(d.r, d.g), max(d.b, d.a)) * noise_scale * 255.0;
    return float2(e * e, 1.0);
}

float psraystop(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    float before = stop_tex.Load(int3(p, 0));
    if (before > 0.0) return before;
    // 画素 1 つの見積もりは当たり外れが大きいので、まわりの 3 × 3 でならす
    float2 sum = float2(0.0, 0.0);
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) sum += noise_tex.Load(int3(clamp(p + int2(x, y), 0, size - 1), 0));
    }
    // 細かい模様の中の粒は目につかない (core の ray_noise_masking)。模様 = 明るさのばらつき
    float2 light = float2(0.0, 0.0);
    [loop] for (int v = -2; v <= 2; ++v) {
        [loop] for (int u = -2; u <= 2; ++u) {
            int2 q = clamp(p + int2(u, v), 0, size - 1);
            float ended = stop_tex.Load(int3(q, 0));
            float l = dot(shown(max(image_tex.Load(int3(q, 0)), 0.0) * (ended > 0.0 ? ended : all_inverse)).rgb, float3(0.3, 0.59, 0.11)) * 255.0;
            light += float2(l, l * l);
        }
    }
    light /= 25.0;
    float contrast = sqrt(max(light.y - light.x * light.x, 0.0));
    float limit = noise_limit * clamp(1.0 + (contrast - 3.0) * 0.1, 1.0, 3.0);
    return sum.x <= limit * limit * sum.y ? all_inverse : 0.0;
}

void psrayhide(float4 pos : SV_Position) {
    if (!(stop_tex.Load(int3(pos.xy, 0)) > 0.0)) discard;
}

float4 psrayadd(float4 pos : SV_Position) : SV_Target {
    if (stop_tex.Load(int3(pos.xy, 0)) > 0.0) discard;
    return load_image(int2(pos.xy));
}

float4 psraymean(float4 pos : SV_Position) : SV_Target {
    float stop = stop_tex.Load(int3(pos.xy, 0));
    float4 c = load_image(int2(pos.xy)) * (stop > 0.0 ? stop : 1.0);
    return float4(c.rgb, min(c.a, 1.0));
}
