// B方式: すき間の陰り (SSAO)。式は core の ambient_occlusion.cpp を写したもの。変えるときは両方をそろえる。
//   psao     : 深度から、画素ごとの遮られていない割合 (r)
//   psaoblur : 4×4 のぼかし (奥行きの差が範囲の半分より大きい画素は混ぜない)
//   psaoapply: 色に掛ける倍率 (掛け算の合成で HDR の画像に掛ける。αは変えない)
// AO_MSAA を定義すると深度を Texture2DMS の 0 番の標本から読む。全画面三角形 1 枚 (Draw(3))
#ifdef AO_MSAA
Texture2DMS<float> depth_tex : register(t0);
float load_depth(int2 p) { return depth_tex.Load(p, 0); }
#else
Texture2D<float> depth_tex : register(t0);
float load_depth(int2 p) { return depth_tex.Load(int3(p, 0)); }
#endif
Texture2D<float4> ao_src : register(t1);  // ぼかし・合成で読む AO

cbuffer Ao : register(b0) {
    float2 size;    // 画像の大きさ (px)
    float focal;    // 焦点距離 (px)
    float near_z;
    float far_z;
    float radius;   // 調べる範囲 (文字の座標の px)
    float bias;     // core の ao_bias
    float strength; // 0〜1
};

float4 vsmain(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

uint ao_hash(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

float ao_rand(uint seed) { return (float)(ao_hash(seed) >> 8) * (1.0 / 16777216.0); }

float view_z(float d) { return near_z / max(1.0 - d * (far_z - near_z) / far_z, 1e-7); }

float3 view_pos(int2 p, float d) {
    float z = view_z(d);
    return float3(((float)p.x + 0.5 - 0.5 * size.x) * z / focal, ((float)p.y + 0.5 - 0.5 * size.y) * z / focal, z);
}

float3 kernel_point(int i) {
    uint s = (uint)i * 3u;
    float z = 0.15 + 0.85 * ao_rand(s + 1u);
    float phi = 6.28318530717959 * ao_rand(s + 2u);
    float r = sqrt(max(0.0, 1.0 - z * z));
    float t = ((float)i + 0.5) / 16.0;
    t = 0.1 + 0.9 * t * t;
    return float3(r * cos(phi), r * sin(phi), z) * t;
}

// 左右 (または上下) のうち、奥行きの差が小さい側との差 (+方向)
float3 pick_diff(int2 p, float3 P, int2 step) {
    int2 a = p - step, b = p + step;
    int2 isize = int2(size);
    bool a_ok = all(a >= 0) && all(a < isize) && load_depth(a) < 1.0;
    bool b_ok = all(b >= 0) && all(b < isize) && load_depth(b) < 1.0;
    float3 A = a_ok ? view_pos(a, load_depth(a)) : P;
    float3 B = b_ok ? view_pos(b, load_depth(b)) : P;
    float da = a_ok ? abs(A.z - P.z) : 1e30;
    float db = b_ok ? abs(B.z - P.z) : 1e30;
    if (!a_ok && !b_ok) return float3(0.0, 0.0, 0.0);
    return da <= db ? P - A : B - P;
}

float4 psao(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    float d = load_depth(p);
    if (d >= 1.0) return float4(1.0, 0.0, 0.0, 1.0);
    float3 P = view_pos(p, d);
    float3 n = cross(pick_diff(p, P, int2(1, 0)), pick_diff(p, P, int2(0, 1)));
    if (length(n) < 1e-12) return float4(1.0, 0.0, 0.0, 1.0);
    n = normalize(n);
    if (dot(n, P) > 0.0) n = -n;
    float a = 6.28318530717959 * ao_rand((uint)((p.x & 3) + 4 * (p.y & 3)) + 101u);
    float3 rv = float3(cos(a), sin(a), 0.0);
    float3 t = rv - n * dot(rv, n);
    if (length(t) < 1e-6) t = abs(n.x) < 0.9 ? cross(n, float3(1, 0, 0)) : cross(n, float3(0, 1, 0));
    t = normalize(t);
    float3 b = cross(n, t);
    float occ = 0.0;
    int2 isize = int2(size);
    [loop] for (int i = 0; i < 16; ++i) {
        float3 k = kernel_point(i);
        float3 S = P + (t * k.x + b * k.y + n * k.z) * radius;
        if (S.z <= near_z) continue;
        int2 q = int2(floor(S.x * focal / S.z + 0.5 * size.x), floor(S.y * focal / S.z + 0.5 * size.y));
        if (any(q < 0) || any(q >= isize)) continue;
        float sd = load_depth(q);
        if (sd >= 1.0) continue;
        float scene_z = view_z(sd);
        if (scene_z <= S.z - bias) occ += saturate(radius / max(abs(P.z - scene_z), 1e-4));
    }
    return float4(1.0 - occ / 16.0, 0.0, 0.0, 1.0);
}

float4 psaoblur(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    float c = ao_src.Load(int3(p, 0)).r;
    float d = load_depth(p);
    if (d >= 1.0) return float4(c, 0.0, 0.0, 1.0);
    float zc = view_z(d);
    float limit = 0.5 * max(radius, 1.0);
    int2 isize = int2(size);
    float sum = 0.0, wsum = 0.0;
    [unroll] for (int j = -2; j < 2; ++j) {
        [unroll] for (int i = -2; i < 2; ++i) {
            int2 q = clamp(p + int2(i, j), int2(0, 0), isize - 1);
            float dq = load_depth(q);
            if (dq < 1.0 && abs(view_z(dq) - zc) <= limit) {
                sum += ao_src.Load(int3(q, 0)).r;
                wsum += 1.0;
            }
        }
    }
    return float4(wsum > 0.0 ? sum / wsum : c, 0.0, 0.0, 1.0);
}

#ifdef AO_FOG
// 霧 (M2-54) のある絵に掛ける。暗くするのは面の色だけで、手前の霧が足した光は暗くしない
// (混ぜ方: 色 = 出力 + 色 × 出力のα。色 = T c + S なので、T c f + S = 色 × f + S (1 - f))
SamplerState env_sampler : register(s0);
#include "fog.hlsl"
float4 psaofog(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    float f = 1.0 - saturate(strength) * (1.0 - ao_src.Load(int3(p, 0)).r), d = load_depth(p);
    if (d >= 1.0) return float4(0.0, 0.0, 0.0, 1.0);
    return float4(fog_lookup(pos.xy / size, view_z(d)).rgb * (1.0 - f), f);
}
#endif

// 掛け算の合成 (色 = 色 × 出力、α = α × 1)
float4 psaoapply(float4 pos : SV_Position) : SV_Target {
    float ao = ao_src.Load(int3(int2(pos.xy), 0)).r;
    float f = 1.0 - saturate(strength) * (1.0 - ao);
    return float4(f, f, f, 1.0);
}
