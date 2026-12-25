// B方式: 煙・雲 (M2-55。docs/m2-volume.md)。scene.hlsl が VOLUME を定義したときに #include する (ライトの式と影のスライスを使うため)
//   csvolume      : 物の座標の立体の格子に、切り詰める前の値 (core の volume_value。大きいムラだけ) を書く
//   csvolumelight : もう 1 つの粗い格子に、その点の粒が視点へ向けて散らす光 (自分の影・ほかの物の影を入れた後) を書く
//   vsvolume      : 範囲が写る四角
//   psvolume      : 画素ごとに視線を進み、上の 2 つを引いて足していく
//   psvolumedepth : 奥の 2 割が隠れる所の奥行きを書く (被写界深度が、煙・雲のある所のぼけを決めるため。半分にすると、
//                   ピントの合った雲の薄い縁だけが後ろと一緒にぼけて、輪郭が切れて見える)
// くじ (画素ごとのずらし) は使わない。区切りの間は値が直線で変わるとみなして、割合の平均を式で求める (core の volume_cover_mean)。
// 式は core の volume.cpp を写したもの。変えるときは両方をそろえる
cbuffer Volume : register(b10) {
    row_major float4x4 vol_to_local;  // ワールド → 物の座標 (px。範囲の真ん中が原点)
    row_major float4x4 vol_to_world;
    float4 vol_rect;                        // 写る範囲 (クリップの左・下・右・上)
    float3 vol_eye;     float vol_density;  // 視点、一番濃い所の濃さ (1 px あたり)
    float3 vol_center;  float vol_edge;     // 画素の向き (正面の向きに 1 進む長さ。core の view_rays)
    float3 vol_right;   float vol_noise;
    float3 vol_down;    float vol_noise_scale;
    float3 vol_half;    float vol_puff;
    float3 vol_offset;  float vol_cos;
    float3 vol_color;   float vol_sin;
    float3 vol_ambient; float vol_light;
    float3 vol_glow;    float vol_side;
    uint3 vol_cells;    float vol_shadow;   // 値の格子の升目の数、自分の影の濃さ
    uint3 vol_lit_cells; uint vol_shape;    // 光の格子の升目の数、範囲の形 (core の VolumeShape)
    uint vol_octaves; uint vol_split; uint vol_steps; uint vol_shadow_steps;  // ムラの段の数、そのうち格子に入れた数、視線・光の区切りの数
    float vol_depth_a; float vol_depth_b;  // 深度 d → 奥行き b / (d - a)
    uint vol_samples; float vol_exposure;  // 深度の 1 画素の点の数 (0 = 深度の代わりに位置の絵を読む)
};
RWTexture3D<float> vol_value_out : register(u1);
RWTexture3D<float4> vol_lit_out : register(u2);
Texture3D<float> vol_values : register(t30);
Texture3D<float4> vol_lit : register(t31);
Texture3D<float2> vol_pattern : register(t32);  // 1 段の模様 (core の volume_noise_image)
Texture2D<float> vol_depth : register(t33);
Texture2DMS<float> vol_depth_ms : register(t34);
Texture2D<float4> vol_seen : register(t35);          // レイトレーシング: 最初に見える面があるか (α)
Texture2D<float4> vol_seen_position : register(t36);  // その位置
SamplerState vol_wrap : register(s13);                // 線形補間、繰り返し
SamplerState vol_clamp : register(s14);               // 線形補間、端で止める

static const float VOL_OCTAVE_GAIN = 1.6, VOL_NOISE_GAIN = 1.1, VOL_NOISE_CUT = 0.7, VOL_SHARPEST = 0.15;  // core の volume.cpp
static const float VOL_PATTERN_CELLS = 16.0;                                                              // core の kVolumeNoiseCells

// 範囲の形 (core の volume_body)
float vol_body(float3 p) {
    float3 u = abs(p / vol_half);
    float t = vol_shape == 0u ? max(u.x, max(u.y, u.z)) : vol_shape == 1u ? length(u) : max(length(u.xz), u.y);
    float x = saturate((1.0 - t) / vol_edge);
    return x * x * (3.0 - 2.0 * x);
}

// from 段目から to 段目の手前までのムラ (core の octaves_sum)
float vol_mottle(float3 p, uint from, uint to) {
    float3 q = (p - vol_offset) * vol_noise_scale;
    float sum = 0.0, amp = VOL_NOISE_GAIN;
    [loop] for (uint i = 0u; i < to; ++i) {
        [branch] if (i >= from) {
            float2 c = vol_pattern.SampleLevel(vol_wrap, q / VOL_PATTERN_CELLS, 0.0);
            float n = VOL_OCTAVE_GAIN * (vol_cos * c.x + vol_sin * c.y);
            sum += amp * lerp(n, 0.6 - 2.0 * abs(n), vol_puff);
        }
        amp *= 0.5;
        q = q * 2.0 + float3(0.37, 0.71, 0.53);
    }
    return sum;
}

// 値 → 濃さの割合にする前の、直線で変わる量 (0〜1 に切り詰めると割合)
float vol_level(float value, float body) { return min(value, body) / max(1.0 - vol_noise, VOL_SHARPEST); }
float vol_grid(float3 p) { return vol_values.SampleLevel(vol_clamp, 0.5 + 0.5 * p / vol_half, 0.0); }

// a から b へ直線で変わる間の、割合の平均 (core の volume_cover_mean)
float vol_filled(float x) { return x <= 0.0 ? 0.0 : x < 1.0 ? 0.5 * x * x : x - 0.5; }
float vol_mean(float a, float b) { return abs(b - a) < 1e-3 ? saturate(0.5 * (a + b)) : (vol_filled(b) - vol_filled(a)) / (b - a); }

// 視線が範囲の中を通る所 (core の volume_span)。y <= x なら通らない
void vol_round(float3 o, float3 d, inout float2 span) {
    float a = dot(d, d), b = dot(o, d), c = dot(o, o) - 1.0;
    if (a < 1e-20) {
        if (c >= 0.0) span.y = -1.0;
        return;
    }
    float disc = b * b - a * c;
    if (disc <= 0.0) {
        span.y = -1.0;
        return;
    }
    float root = sqrt(disc);
    span = float2(max(span.x, (-b - root) / a), min(span.y, (-b + root) / a));
}
void vol_slab(float o, float d, inout float2 span) {
    if (abs(d) < 1e-12) {
        if (abs(o) >= 1.0) span.y = -1.0;
        return;
    }
    float a = (-1.0 - o) / d, b = (1.0 - o) / d;
    span = float2(max(span.x, min(a, b)), min(span.y, max(a, b)));
}
float2 vol_span(float3 origin, float3 dir) {
    float3 o = origin / vol_half, d = dir / vol_half;
    float2 span = float2(0.0, 1e30);
    if (vol_shape == 0u) {
        vol_slab(o.x, d.x, span);
        vol_slab(o.y, d.y, span);
        vol_slab(o.z, d.z, span);
    } else if (vol_shape == 1u) {
        vol_round(o, d, span);
    } else {
        vol_slab(o.y, d.y, span);
        vol_round(float3(o.x, 0.0, o.z), float3(d.x, 0.0, d.z), span);
    }
    return span;
}

[numthreads(4, 4, 4)]
void csvolume(uint3 id : SV_DispatchThreadID) {
    if (any(id >= vol_cells)) return;
    float3 p = ((float3(id) + 0.5) / float3(vol_cells) * 2.0 - 1.0) * vol_half;
    float v = vol_body(p);
    if (vol_noise > 0.0) v -= vol_noise * (VOL_NOISE_CUT - vol_mottle(p, 0u, vol_split));
    vol_value_out[id] = v;
}

// 物の座標の点 p から dir (物の座標。長さ = ワールドの 1 px) の方へ longest (ワールドの px) までの、隠す強さの合計。近い所ほど細かく調べる
float vol_block(float3 p, float3 dir, float longest, uint steps) {
    float2 span = vol_span(p, dir);
    float reach = min(span.y, longest);
    if (reach <= 0.0) return 0.0;
    float len = length(dir), sum = 0.0, last = vol_level(vol_grid(p), vol_body(p)), from = 0.0;
    [loop] for (uint i = 1u; i <= steps; ++i) {
        float k = float(i) / float(steps), t = reach * k * k;
        float3 q = p + dir * t;
        float now = vol_level(vol_grid(q), vol_body(q));
        sum += vol_mean(last, now) * (t - from);
        last = now;
        from = t;
    }
    return sum * len * vol_density * vol_shadow;
}

// 影のスライスから、升目の中の 8 点 (どの軸でも 8 段に散らばる) の平均。1 点だけだと、影の縁に升目の段が見える
float vol_shaded(Light l, float3 local) {
    static const float3 AT[8] = {float3(0.0, 3.0, 5.0), float3(1.0, 6.0, 2.0), float3(2.0, 0.0, 7.0), float3(3.0, 5.0, 0.0),
                                 float3(4.0, 2.0, 4.0), float3(5.0, 7.0, 6.0), float3(6.0, 1.0, 1.0), float3(7.0, 4.0, 3.0)};
    if (l.shadow_first < 0) return 1.0;
    float3 cell = 2.0 * vol_half / float3(vol_lit_cells);
    float sum = 0.0;
    [loop] for (uint i = 0u; i < 8u; ++i) sum += fog_shadow(l, mul(vol_to_world, float4(local + cell * ((AT[i] + 0.5) / 8.0 - 0.5), 1.0)).xyz);
    return sum / 8.0;
}

[numthreads(4, 4, 4)]
void csvolumelight(uint3 id : SV_DispatchThreadID) {
    if (any(id >= vol_lit_cells)) return;
    float3 local = ((float3(id) + 0.5) / float3(vol_lit_cells) * 2.0 - 1.0) * vol_half;
    float3 p = mul(vol_to_world, float4(local, 1.0)).xyz;
    float3 d = normalize(p - vol_eye), sum = float3(0.0, 0.0, 0.0);
    [loop] for (uint li = 0u; li < light_count; ++li) {
        Light l = lights[li];
        float3 ld, ls;
        float unused;
        float3 rad = sample_light(l, p, -d, -d, 1.0, ld, ls, unused);
        if (max(rad.r, max(rad.g, rad.b)) <= 1e-5) continue;
        float far_off = l.type == 0u ? 1e30 : length(l.position - p);
        float block = vol_block(local, mul((float3x3)vol_to_local, ld), far_off, vol_shadow_steps);
        // 何度も散らばって中まで届く光は、弱めて広げた光を足してまねる (1 回だけだと、厚い雲の中が真っ黒になる)
        float amount = 0.0, reach = 1.0, part = 1.0, g = vol_side, facing = dot(ld, d);
        [unroll] for (uint m = 0u; m < 3u; ++m) {
            float k = max(1.0 + g * g - 2.0 * g * facing, 1e-4);  // core の fog_phase
            amount += part * exp(-reach * block) * (1.0 - g * g) / (k * sqrt(k));
            reach *= 0.35;
            part *= 0.55;
            g *= 0.5;
        }
        sum += rad * (vol_light * amount * vol_shaded(l, local));
    }
    // 周りの光は、上から届く分だけ弱める (下ほど暗い)
    float above = vol_block(local, mul((float3x3)vol_to_local, float3(0.0, -1.0, 0.0)), 1e30, vol_shadow_steps / 2u);
    sum += vol_ambient * (exp(-above) + 0.6 * exp(-0.3 * above));
    vol_lit_out[id] = float4(fit_light((sum * vol_color + vol_glow) * vol_exposure), 1.0);
}

struct VolumePixel {
    float4 pos : SV_Position;
    float2 screen : TEXCOORD0;
};
VolumePixel vsvolume(uint id : SV_VertexID) {
    VolumePixel o;
    o.screen = float2((id & 1u) != 0u ? vol_rect.z : vol_rect.x, (id & 2u) != 0u ? vol_rect.y : vol_rect.w);
    o.pos = float4(o.screen, 0.0, 1.0);
    return o;
}

// 画素 at の i 番目の点の奥行き (正面の向き)。何も無ければ 1e30
float vol_depth_at(int2 at, uint i, float3 ray) {
    float z = 1e30;
    if (vol_samples == 0u) {
        if (vol_seen.Load(int3(at, 0)).a > 0.0) z = dot(vol_seen_position.Load(int3(at, 0)).xyz - vol_eye, ray) / dot(ray, ray);
    } else {
        float d = vol_samples > 1u ? vol_depth_ms.Load(at, i) : vol_depth.Load(int3(at, 0));
        if (d < 1.0) z = vol_depth_b / (d - vol_depth_a);
    }
    return z;
}

float3 vol_ray(float2 screen) { return vol_center + vol_right * screen.x - vol_down * screen.y; }  // 長さ = 奥行き 1 あたり

float psvolumedepth(VolumePixel input) : SV_Depth {
    float3 ray = vol_ray(input.screen);
    float3 o = mul(vol_to_local, float4(vol_eye, 1.0)).xyz, d = mul((float3x3)vol_to_local, ray);
    float2 span = vol_span(o, d);
    float step_z = (span.y - span.x) / float(vol_steps), sum = 0.0, before = 0.0, z = -1.0;
    if (step_z <= 0.0) discard;
    float most = 0.2231 / (vol_density * length(d) * step_z);  // 2 割が隠れるまでの、割合の合計
    [loop] for (uint k = 1u; k <= vol_steps; ++k) {
        float3 p = o + d * (span.x + step_z * float(k));
        float now = vol_level(vol_grid(p), vol_body(p)), cover = vol_mean(before, now);
        if (sum + cover >= most) {
            z = span.x + step_z * (float(k - 1u) + (most - sum) / cover);
            break;
        }
        sum += cover;
        before = now;
    }
    if (z <= 0.0) discard;
    return saturate(vol_depth_a + vol_depth_b / z);
}

float4 psvolume(VolumePixel input) : SV_Target {
    float3 ray = vol_ray(input.screen);
    float3 o = mul(vol_to_local, float4(vol_eye, 1.0)).xyz, d = mul((float3x3)vol_to_local, ray);
    float2 span = vol_span(o, d);
    // 後ろの物。縁の画素では点ごとに奥行きが違うので、点ごとの色の平均を出す
    int2 at = int2(input.pos.xy);
    uint count = max(vol_samples, 1u);
    float stops[8];
    float first = 1e30, last_stop = 0.0;
    [loop] for (uint i = 0u; i < count; ++i) {
        stops[i] = vol_depth_at(at, i, ray);
        first = min(first, stops[i]);
        last_stop = max(last_stop, stops[i]);
    }
    float finish = min(span.y, last_stop);
    if (finish <= span.x) discard;
    float len = length(d), step_z = (span.y - span.x) / float(vol_steps);
    float3 light = float3(0.0, 0.0, 0.0), light_sum = light;
    float through = 1.0, through_sum = 0.0, reach_sum = 0.0;
    uint left = count;
    float before = 0.0, z0 = span.x;
    float fine_most = vol_noise * VOL_NOISE_GAIN * exp2(1.0 - float(vol_split)) * 1.2;  // 細かいムラが足す量の上限
    [loop] for (uint k = 1u; k <= vol_steps && z0 < finish; ++k) {
        float z1 = span.x + step_z * float(k);
        float3 p = o + d * z1;
        float value = vol_grid(p), body = vol_body(p);
        [branch] if (vol_split < vol_octaves && value + fine_most > 0.0 && body > 0.0) value += vol_noise * vol_mottle(p, vol_split, vol_octaves);
        float now = vol_level(value, body), cover = vol_mean(before, now);
        float block = cover * vol_density * len * step_z;
        float3 lit = float3(0.0, 0.0, 0.0);
        [branch] if (block > 0.0) lit = vol_lit.SampleLevel(vol_clamp, 0.5 + 0.5 * (o + d * (z0 + z1) * 0.5) / vol_half, 0.0).rgb;
        [branch] if (first < z1) {  // この区切りの中で、後ろの物に当たる点がある
            [loop] for (uint j = 0u; j < count; ++j) {
                if (stops[j] < z0 || stops[j] >= z1) continue;
                float t = exp(-block * (stops[j] - z0) / step_z);
                light_sum += light + lit * (through * (1.0 - t));
                through_sum += through * t;
                --left;
            }
        }
        float t1 = exp(-block);
        light += lit * (through * (1.0 - t1));
        reach_sum += 0.5 * (z0 + z1) * through * (1.0 - t1);
        through *= t1;
        before = now;
        z0 = z1;
        if (through < 0.002) break;
    }
    // 入口より手前に物がある点は、煙が見えない
    [loop] for (uint n = 0u; n < count; ++n) {
        if (stops[n] < span.x) {
            through_sum += 1.0;
            --left;
        }
    }
    light_sum += light * float(left);
    through_sum += through * float(left);
    float4 result = float4(light_sum, float(count) - through_sum) / float(count);
    if (result.a <= 0.0) discard;
    if (fog_on != 0u) result = fog_over(fog_at(vol_eye + ray * (reach_sum / max(1.0 - through, 1e-4))), result);
    return result;
}
