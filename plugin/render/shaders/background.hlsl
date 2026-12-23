// B方式: 環境 (周りの景色) を背景に描く (vsmain / psbackground)。M2-20
//
// 全画面三角形 1 枚 (頂点バッファなし、Draw(3))。描いてある物の下に敷く (混ぜ方は d3d_renderer.cpp の blend_under_)。
// 画素の向き = center + right * x + down * y (x・y は画面の -1〜1)。CPU で作り、環境の回転・傾きも掛けてある (core の view_rays)。
// くっきり (level 0): 画像のままの細かさ (backdrop) で読む。画面より粗くて拡大になる所は、双 3 次 (Catmull-Rom) で
// 輪郭を保って読む (線形だけだと四角い模様が見え、B スプラインだと余計にぼける)。
// ぼかし: 1 段目までは backdrop の縮小版を、そこから先は粗さと同じ段 (core の EnvMips::sample と同じ) を B スプラインで読む。
// 大気 (sky != 0): 画像を引き伸ばさず、画素ごとに空と太陽を計算する (atmosphere。core の AtmosphereSky::pixel と同じ)。
// env_uv・env_uv_gradient・adjust_env・fit_light は scene.hlsl と同じもの。変えるときは両方をそろえる
static const float PI = 3.14159265358979;

Texture2D<float4> env_map : register(t0);     // ミップ i = 粗さ (i + 1) / max_level
Texture2D<float4> backdrop : register(t1);    // ぼかす前の景色 (縮小版つき)。環境の画像か、無ければ環境の粗さ 0
Texture2D<float4> sky_table : register(t2);   // 大気の表: 行 = 高さ、列 = 太陽からの方位。横に 3 つ (空気・もや・何度も散らばった光)
SamplerState env_sampler : register(s0);
SamplerState backdrop_sampler : register(s1);

cbuffer Background : register(b0) {
    float3 center; float level;    // level: ぼかしの段 (0 = くっきり 〜 max_level)
    float3 right;  float scale;    // 明るさ (環境の明るさ × 背景の明るさ × 露出)
    float3 down;   float opacity;
    float2 size;                   // 描く大きさ (px)
    float inv_average; float contrast;  // 色の調節 (core の EnvAdjust。M2-21)。colors 0 なら掛けない
    float3 tint;   float saturation;
    uint colors;   uint sky; float2 sun_side;  // sun_side: 太陽の方位 (x, z)。ここから下は大気 (core の AtmosphereSky::Drawing)
    float3 sun;    float sky_gain;
    float3 disc;   float disc_radius;
    float3 ground; float pad0;
    float3 haze;   float pad1;
};

float4 vsmain(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 1.0, 1.0);
}

float2 env_uv(float3 d) {
    d = normalize(d);
    float up = clamp(-d.y, -1.0, 1.0);
    float az = (d.x == 0.0 && d.z == 0.0) ? 0.0 : atan2(d.x, -d.z);
    return float2(az / (2.0 * PI) + 0.5, acos(up) / PI);
}

float2 env_uv_gradient(float3 d, float3 dd) {
    float inv = rsqrt(max(d.x * d.x + d.z * d.z, 1e-6));
    return float2((d.x * dd.z - d.z * dd.x) * inv * min(inv, 4.0) / (2.0 * PI), dd.y * inv / PI);
}

float3 adjust_env(float3 c) {
    [branch] if (colors != 0u) {
        const float3 w = float3(0.2126, 0.7152, 0.0722);
        c *= min(pow(max(dot(c, w), 1e-4) * inv_average, contrast - 1.0), 16.0);
        c = max(lerp(dot(c, w).xxx, c, saturation), 0.0) * tint;
    }
    return c;
}

static const float LIGHT_MAX = 8192.0;
float3 fit_light(float3 c) {
    c = min(max(c, 0.0), 1e30);
    return c * (LIGHT_MAX / max(max(c.r, max(c.g, c.b)), LIGHT_MAX));
}

float peak(float3 c) { return max(c.r, max(c.g, c.b)); }

// 双 3 次 Catmull-Rom (16 画素)。桁外れに明るい太陽に引きずられないよう、画面に出る明るさ (k 倍) を 0〜1 に縮めてから混ぜ、
// 輪郭に黒や白の縁が付かないよう、まわりの 4 画素の範囲に収める
float3 sharp_cubic(float2 uv, float k) {
    float w, h;
    backdrop.GetDimensions(w, h);
    float2 p = uv * float2(w, h) - 0.5;
    int2 base = int2(floor(p));
    float2 f = p - floor(p);
    float2 f2 = f * f, f3 = f2 * f;
    float2 wt[4] = {f2 - 0.5 * (f3 + f), 1.5 * f3 - 2.5 * f2 + 1.0, 2.0 * f2 + 0.5 * f - 1.5 * f3, 0.5 * (f3 - f2)};
    int iw = (int)w, ih = (int)h;
    float3 sum = float3(0.0, 0.0, 0.0), lo = float3(1.0, 1.0, 1.0), hi = sum;
    [loop] for (int j = 0; j < 4; ++j) {
        int y = clamp(base.y + j - 1, 0, ih - 1);
        [loop] for (int i = 0; i < 4; ++i) {
            int x = (base.x + i - 1 + iw) % iw;
            float3 t = max(backdrop.Load(int3(x, y, 0)).rgb, 0.0) * k;
            t /= 1.0 + peak(t);
            sum += t * (wt[i].x * wt[j].y);
            if ((i == 1 || i == 2) && (j == 1 || j == 2)) {
                lo = min(lo, t);
                hi = max(hi, t);
            }
        }
    }
    sum = min(clamp(sum, lo, hi), 0.9999);
    return sum / ((1.0 - peak(sum)) * k);
}

// 双 3 次 B スプライン (線形の 4 点で 16 画素)
float3 bicubic(Texture2D<float4> t, float2 uv, uint mip) {
    float w, h, n;
    t.GetDimensions(mip, w, h, n);
    float2 dim = float2(w, h);
    float2 p = uv * dim - 0.5;
    float2 f = frac(p);
    p -= f;
    float2 f2 = f * f, f3 = f2 * f;
    float2 w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0;
    float2 w1 = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0;
    float2 w2 = (1.0 + 3.0 * f + 3.0 * f2 - 3.0 * f3) / 6.0;
    float2 w3 = f3 / 6.0;
    float2 g0 = w0 + w1, g1 = w2 + w3;
    float2 a = (p - 0.5 + w1 / g0) / dim, b = (p + 1.5 + w3 / g1) / dim;
    float lod = (float)mip;
    return (t.SampleLevel(env_sampler, float2(a.x, a.y), lod).rgb * g0.x + t.SampleLevel(env_sampler, float2(b.x, a.y), lod).rgb * g1.x) * g0.y +
           (t.SampleLevel(env_sampler, float2(a.x, b.y), lod).rgb * g0.x + t.SampleLevel(env_sampler, float2(b.x, b.y), lod).rgb * g1.x) * g1.y;
}

static const float2 SKY_SIZE = float2(33.0, 48.0);  // core の AtmosphereSky の kColumns・kRows

// 大気の空 (地平線より上)。elevation・az: 高さと、太陽からの方位 (0〜π)、c: 太陽との角度の cos
float3 sky_light(float elevation, float az, float c) {
    float2 p = float2(saturate(az / PI), sqrt(saturate(elevation / (0.5 * PI)))) * (SKY_SIZE - 1.0);
    int2 i = int2(min(p, SKY_SIZE - 2.0));
    float2 f = p - float2(i);
    float g = 1.64 - 1.6 * c;  // もやが前へ散らす強さ 0.8 (1 + 0.8² - 2 * 0.8 * c)
    float3 phase = float3(3.0 / (16.0 * PI) * (1.0 + c * c), 3.0 / (8.0 * PI) * 0.36 * (1.0 + c * c) / (2.64 * g * sqrt(g)), 1.0);
    float3 sum = float3(0.0, 0.0, 0.0);
    [unroll] for (int k = 0; k < 3; ++k) {
        int3 at = int3(i.x + k * (int)SKY_SIZE.x, i.y, 0);
        float3 top = lerp(sky_table.Load(at).rgb, sky_table.Load(at + int3(1, 0, 0)).rgb, f.x);
        float3 bottom = lerp(sky_table.Load(at + int3(0, 1, 0)).rgb, sky_table.Load(at + int3(1, 1, 0)).rgb, f.x);
        sum += lerp(top, bottom, f.y) * phase[k];
    }
    return sum * sky_gain;
}

float3 to_unit(float3 c, float k) { return c * (k / (1.0 + peak(c) * k)); }  // 画面に出る明るさ (k 倍) を 0〜1 に縮める

// 大気の空・地面・太陽の円盤。d: 景色の向き (長さ 1)、pixel: 1 画素の広さ (rad)、k: 画面に出すときに掛ける明るさ
float3 atmosphere(float3 d, float pixel, float k) {
    float level = length(d.xz);
    float az = level > 0.0 ? atan2(abs(d.x * sun_side.y - d.z * sun_side.x), dot(d.xz, sun_side)) : 0.0;
    float3 c;
    [branch] if (d.y <= 0.0) {
        c = sky_light(atan2(-d.y, level), az, clamp(dot(d, sun), -1.0, 1.0));
    } else {
        // 地面は遠いほど、地平線の空の色にかすむ
        float3 seen = exp(-haze / max(d.y, 1e-4));
        c = lerp(sky_light(0.0, az, cos(az) * length(sun.xz)), ground, seen);
    }
    float edge = max(disc_radius, pixel * 0.5);
    float shown = (1.0 - smoothstep(edge - pixel * 0.5, edge + pixel * 0.5, length(d - sun))) * saturate(0.5 - d.y / pixel);
    [branch] if (shown > 0.0) {
        // 1 画素より小さい円盤は、覆う広さの分だけ暗くする。縁は、円盤が桁外れに明るくてもギザギザに見えないよう、画面に出る明るさでならす
        float cover = disc_radius / edge;
        float3 mixed = lerp(to_unit(c, k), to_unit(c + disc * (cover * cover), k), shown);
        c = mixed / ((1.0 - peak(mixed)) * k);
    }
    return c;
}

float4 psbackground(float4 pos : SV_Position) : SV_Target {
    float2 s = pos.xy / size * 2.0 - 1.0;
    float3 ray = center + right * s.x + down * s.y;
    float inv = rsqrt(dot(ray, ray));
    float3 d = ray * inv;
    // 隣の画素との向きの差 (正規化の微分)
    float3 rx = right * (2.0 / size.x), ry = down * (2.0 / size.y);
    float3 dx = (rx - d * dot(d, rx)) * inv, dy = (ry - d * dot(d, ry)) * inv;
    float2 uv = env_uv(d);
    float w, h, mips;
    backdrop.GetDimensions(0, w, h, mips);
    float2 gx = env_uv_gradient(d, dx), gy = env_uv_gradient(d, dy);
    float zoom = log2(max(max(max(abs(gx.x), abs(gy.x)) * w, max(abs(gx.y), abs(gy.y)) * h), 1e-6));  // 1 画素が画像の 2^zoom 画素
    float3 c = float3(0.0, 0.0, 0.0);
    [branch] if (level < 0.125 && sky != 0u) {
        c = atmosphere(d, max(max(length(dx), length(dy)), 1e-6), max(scale, 1e-3));
    } else if (level < 0.125) {
        c = backdrop.SampleGrad(backdrop_sampler, uv, gx, gy).rgb;
        [branch] if (zoom < 0.0) c = lerp(c, sharp_cubic(uv, max(scale, 1e-3)), saturate(-3.0 * zoom));
    }
    [branch] if (level > 0.0 && level < 1.0) {
        // 横 64 画素の縮小版まで少しずつ粗くする (そこで 1 段目のぼけとほぼ同じになる)
        float lod = clamp(max(zoom, level * log2(w / 64.0)), 0.0, mips - 1.0);
        uint lo = (uint)lod;
        float3 r = lerp(bicubic(backdrop, uv, lo), bicubic(backdrop, uv, min(lo + 1u, (uint)mips - 1u)), lod - (float)lo);
        c = lerp(c, r, saturate(level * 8.0));
    }
    [branch] if (level > 0.5) {
        float lv = max(level - 1.0, 0.0);
        uint lo = (uint)lv;
        float3 r = bicubic(env_map, uv, lo);
        float f = lv - (float)lo;
        [branch] if (f > 0.0) r = lerp(r, bicubic(env_map, uv, lo + 1u), f);
        c = lerp(c, r, saturate(level * 2.0 - 1.0));
    }
    return float4(fit_light(adjust_env(max(c, 0.0)) * scale) * opacity, opacity);
}
