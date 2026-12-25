// B方式: 霧と光の筋 (M2-54) の格子を作る計算シェーダ。scene.hlsl が FOG_VOLUME を定義したときに #include する
// (ライトの式 sample_light・影のスライスを使うため)。式は core の fog.cpp を写したもの。変えるときは両方をそろえる
//   csfog    : 升目ごとに、1 区切りの中で散らす光と濃さを求める。調べる奥行きは 4×4 の升目で少しずつずらす
//   csfogsum : 4×4 の升目をならして、手前から順に足す (足す光 S と、奥の光が届く割合 T)
RWTexture3D<float4> fog_out : register(u0);

void fog_hash(inout uint3 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
}
float3 fog_gradient(uint h) { return float3(h & 1023u, (h >> 10) & 1023u, (h >> 20) & 1023u) * (2.0 / 1023.0) - 1.0; }

// ムラ (core の fog_noise)
float fog_mottle(float3 q) {
    float n = 0.0, amp = 1.0;
    [loop] for (uint i = 0u; i < 3u; ++i) {
        float3 b = floor(q), f = q - b;
        float3 w = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
        uint3 cell = uint3(int3(b)) + uint3(0u, 0u, i * 1013u);
        [loop] for (uint k = 0u; k < 8u; ++k) {
            uint3 o = uint3(k & 1u, (k >> 1) & 1u, k >> 2);
            uint3 h = cell + o;
            fog_hash(h);
            float3 d = f - float3(o);
            float v = fog_noise_cos * dot(fog_gradient(h.x), d) + ((h.x >> 31) != 0u ? -fog_noise_sin : fog_noise_sin) * dot(fog_gradient(h.y), d);
            float3 s = o != 0u ? w : 1.0 - w;
            n += amp * v * s.x * s.y * s.z;
        }
        amp *= 0.5;
        q = q * 2.0 + float3(0.37, 0.71, 0.53);
    }
    return clamp(1.0 + 2.6 * n, 0.0, 2.0);
}

float fog_density(float3 p) {
    float d = fog_thick * exp(-fog_fade * max(fog_base - p.y, 0.0));
    [branch] if (fog_noise > 0.0 && d > fog_thick * 0.002) d *= 1.0 + fog_noise * (fog_mottle((p - fog_noise_offset) * fog_noise_scale) - 1.0);
    return d;
}

// 光が届くか。面と違って自分の影は無いので、ずらさずに 1 点だけ調べる。光から見た一番奥より先にも、手前の物の影は続く
float fog_shadow(Light l, float3 p) {
    if (l.shadow_first < 0) return 1.0;
    uint si = uint(l.shadow_first);
    if (l.type == 1u) si += point_face(p - l.position);
    ShadowSlice s = shadow_slices[si];
    if ((s.flags & 2u) != 0u) return 1.0;
    float4 c = mul(s.mat, float4(p, 1.0));
    float w = (s.flags & 1u) != 0u ? 1.0 : c.w;
    if (w <= 1e-4 || c.z < 0.0) return 1.0;
    float2 uv = float2(0.5 + 0.5 * c.x / w, 0.5 - 0.5 * c.y / w);
    if (any(uv < 0.0) || any(uv > 1.0)) return 1.0;
    float lit = shadow_map.SampleCmpLevelZero(shadow_cmp, float3(uv, float(si)), min(c.z / w, 1.0));
    return lerp(1.0, lit, saturate(l.shadow_darkness));
}

// 点 p の粒が、視点へ向けて散らす光。d: 視線の向き (長さ 1)
float3 fog_scatter(float3 p, float3 d) {
    float3 sum = fog_ambient;
    float g = fog_side;
    [loop] for (uint li = 0u; li < light_count; ++li) {
        float gain = fog_gain[li >> 2][li & 3u] * fog_light;
        if (gain <= 0.0) continue;
        Light l = lights[li];
        float3 ld, ls;
        float unused;
        float3 rad = sample_light(l, p, -d, -d, 1.0, ld, ls, unused);
        if (max(rad.r, max(rad.g, rad.b)) <= 1e-5) continue;
        float k = max(1.0 + g * g - 2.0 * g * dot(ld, d), 1e-4);  // core の fog_phase
        sum += rad * (gain * fog_shadow(l, p) * (1.0 - g * g) / (k * sqrt(k)));
    }
    return sum * fog_color;
}

float fog_slice_depth(float w) { return fog_first + FOG_SLICE_SCALE * (exp2(w / fog_log) - 1.0); }

static const uint FOG_ORDER[16] = {0u, 8u, 2u, 10u, 12u, 4u, 14u, 6u, 3u, 11u, 1u, 9u, 15u, 7u, 13u, 5u};

[numthreads(4, 4, 4)]
void csfog(uint3 id : SV_DispatchThreadID) {
    if (any(id >= uint3(fog_cells.xy, fog_cells.z - 1u))) return;
    float2 s = (float2(id.xy) + 0.5) / float2(fog_cells.xy) * 2.0 - 1.0;
    float3 ray = fog_center + fog_right * s.x + fog_down * s.y;
    float len = length(ray);
    float z0 = fog_slice_depth(float(id.z) / fog_slices), z1 = fog_slice_depth((float(id.z) + 1.0) / fog_slices);
    float shift = (float(FOG_ORDER[(id.x & 3u) + 4u * (id.y & 3u)]) + 0.5) / 16.0;
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    [loop] for (uint i = 0u; i < fog_steps; ++i) {
        float z = lerp(z0, z1, (float(i) + shift) / float(fog_steps)), far_off = z * len;
        if (far_off < fog_start || far_off > fog_range) continue;
        float3 p = eye_pos + ray * z;
        float d = fog_density(p);
        [branch] if (d > 0.0) sum += float4(fog_scatter(p, ray / len), 1.0) * d;
    }
    // この区切りを通る間に散らす光の合計と、隠す強さの合計
    fog_out[id] = min(sum * ((z1 - z0) * len / float(fog_steps)), 32768.0);
}

[numthreads(8, 8, 1)]
void csfogsum(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= fog_cells.xy)) return;
    // 升目 id - 2 〜 id + 1 の 4×4 をならす (線形補間の 4 点)。ずらし方が 16 通りそろうので、縞が消える
    float2 texel = 1.0 / float2(fog_cells.xy), at = float2(id.xy) * texel;
    float2 lo = clamp(at - texel, texel * 0.5, 1.0 - texel * 0.5), hi = clamp(at + texel, texel * 0.5, 1.0 - texel * 0.5);
    float3 light = float3(0.0, 0.0, 0.0);
    float through = 1.0;
    fog_out[uint3(id.xy, 0u)] = float4(light, through);
    [loop] for (uint k = 0u; k + 1u < fog_cells.z; ++k) {
        float w = (float(k) + 0.5) / float(fog_cells.z);
        float4 c = 0.25 * (fog_volume.SampleLevel(env_sampler, float3(lo.x, lo.y, w), 0.0) + fog_volume.SampleLevel(env_sampler, float3(hi.x, lo.y, w), 0.0) +
                           fog_volume.SampleLevel(env_sampler, float3(lo.x, hi.y, w), 0.0) + fog_volume.SampleLevel(env_sampler, float3(hi.x, hi.y, w), 0.0));
        // core の fog_step (light = c.rgb / c.a)
        float t = exp(-c.a);
        light += c.rgb * (through * (c.a > 1e-4 ? (1.0 - t) / c.a : 1.0));
        through *= t;
        fog_out[uint3(id.xy, k + 1u)] = float4(fit_light(light * exposure), through);
    }
}
