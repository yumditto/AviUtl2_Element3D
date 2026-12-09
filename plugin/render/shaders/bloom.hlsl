// B方式: ブルーム (明るい所が周りににじむ光) の縮小・拡大のシェーダ
// 式は core の bloom.cpp (compute_bloom) を写したもの。変えるときは両方をそろえる。
//   psprefilter: 1/2 に縮小しながら、なめらかなしきい値で明るい所を抜き出す
//   psdown     : 1/2 に縮小 (中心 4 + 斜め 4 方向の 8 タップ)
//   psup       : 2 倍に拡大 (テント 8 タップ) して、同じ大きさの縮小結果と scatter で混ぜる
//   グリント (core の compute_glint):
//   psglintbright: psprefilter と同じ抜き出し + 比べるための値 (明るさ × 画素ごとの乱数) を a に入れる
//   psglintrowmax: 横 ±glint_radius の a の最大
//   psglintselect: 縦 ±glint_radius の最大 (t0 = 横の最大) と比べ、一番明るい点だけ残す (t1 = 抜き出した画像)
//   psglintstreak: 4 タップを streak_step 画素おきに、重み streak_atten^(step*i) で読む (画像の外は 0)
//   影 (core の drop_shadow.cpp):
//   psshadowdown: α を 1/2 に縮める (r に入れる)
//   psshadowblur: r を streak_dir の向きに σ = streak_step のガウスでぼかす (片側 ceil(3σ) タップ、64 まで)
// 全画面三角形 1 枚 (頂点バッファなし、Draw(3))。サンプラは LINEAR + CLAMP (core の sample_bilinear と同じ)
Texture2D<float4> src : register(t0);   // 読む画像 (縮小: 1 段大きい画像、拡大: 1 段小さい拡大結果)
Texture2D<float4> base : register(t1);  // 拡大のときだけ: 同じ大きさの縮小結果
SamplerState linear_clamp : register(s0);
SamplerState border_zero : register(s1);  // 画像の外は 0 (グリントの筋)

cbuffer Bloom : register(b0) {
    float2 src_size;  // 読む画像の大きさ (px)
    float2 dst_size;  // 書く画像の大きさ (px)
    float threshold;
    float knee;
    float scatter;
    float pad;
    float2 streak_dir;   // グリントの筋の向き (単位ベクトル、y 下)
    float streak_step;   // 4^p
    float streak_atten;  // 1 画素あたりの減衰
    float streak_gain;   // 最後のパスで (1 - a)
    int glint_radius;    // 間引きの半径 (画素)
    float2 pad2;
};

float4 vsmain(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float3 tap(float2 uv) { return src.SampleLevel(linear_clamp, uv, 0).rgb; }

float3 downsample(float2 uv) {
    float2 o = 1.0 / src_size;
    float3 s = tap(uv) * 4.0;
    s += tap(uv + float2(-o.x, -o.y));
    s += tap(uv + float2(o.x, -o.y));
    s += tap(uv + float2(-o.x, o.y));
    s += tap(uv + float2(o.x, o.y));
    return s / 8.0;
}

// core の bloom_prefilter と同じ (Unity の Bloom のなめらかなしきい値)
float3 prefilter(float3 c) {
    float br = max(c.r, max(c.g, c.b));
    float k = max(threshold * saturate(knee), 1e-5);
    float rq = clamp(br - threshold + k, 0.0, 2.0 * k);
    rq = rq * rq / (4.0 * k + 1e-5);
    float contrib = max(rq, br - threshold) / max(br, 1e-5);
    return c * contrib;
}

float4 psprefilter(float4 pos : SV_Position) : SV_Target {
    return float4(prefilter(downsample(pos.xy / dst_size)), 0.0);
}

float4 psdown(float4 pos : SV_Position) : SV_Target {
    return float4(downsample(pos.xy / dst_size), 0.0);
}

float4 psup(float4 pos : SV_Position) : SV_Target {
    float2 uv = pos.xy / dst_size;
    float2 h = 0.5 / src_size;
    float3 s = tap(uv + float2(-2.0 * h.x, 0.0));
    s += tap(uv + float2(2.0 * h.x, 0.0));
    s += tap(uv + float2(0.0, -2.0 * h.y));
    s += tap(uv + float2(0.0, 2.0 * h.y));
    s += tap(uv + float2(-h.x, -h.y)) * 2.0;
    s += tap(uv + float2(h.x, -h.y)) * 2.0;
    s += tap(uv + float2(-h.x, h.y)) * 2.0;
    s += tap(uv + float2(h.x, h.y)) * 2.0;
    float3 up = s / 12.0;
    float3 d = base.SampleLevel(linear_clamp, uv, 0).rgb;  // 同じ大きさなので画素の中心をそのまま読む
    return float4(lerp(d, up, scatter), 0.0);
}

// ---- グリント ----

// 画素ごとの乱数 0〜1 (core の glint_hash と同じ整数演算)
float glint_hash(int2 p) {
    uint h = uint(p.x) * 1973u + uint(p.y) * 9277u + 0x68E31DA4u;
    h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
    h = (h ^ (h >> 12)) * 0x297A2D39u;
    h ^= h >> 15;
    return float(h & 0xffffu) / 65535.0;
}

float4 psglintbright(float4 pos : SV_Position) : SV_Target {
    float3 c = prefilter(downsample(pos.xy / dst_size));
    float br = max(c.r, max(c.g, c.b));
    float key = br > 0.0 ? br * (1.0 + 0.05 * glint_hash(int2(pos.xy))) : 0.0;
    return float4(c, key);
}

float key_at(int2 p) {
    int2 size = int2(src_size);
    if (p.x < 0 || p.y < 0 || p.x >= size.x || p.y >= size.y) return 0.0;
    return src.Load(int3(p, 0)).a;
}

float4 psglintrowmax(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    float m = 0.0;
    [loop] for (int d = -glint_radius; d <= glint_radius; ++d) m = max(m, key_at(p + int2(d, 0)));
    return float4(0.0, 0.0, 0.0, m);
}

float4 psglintselect(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    float m = 0.0;
    [loop] for (int d = -glint_radius; d <= glint_radius; ++d) m = max(m, key_at(p + int2(0, d)));
    float4 b = base.Load(int3(p, 0));
    return (b.a > 0.0 && b.a >= m) ? float4(b.rgb, 0.0) : float4(0.0, 0.0, 0.0, 0.0);
}

float4 psglintstreak(float4 pos : SV_Position) : SV_Target {
    float2 uv = pos.xy / dst_size;
    float2 d = streak_dir * streak_step / src_size;
    float4 s = float4(0.0, 0.0, 0.0, 0.0);
    [unroll] for (int i = 0; i < 4; ++i) {
        float w = pow(max(streak_atten, 0.0), streak_step * i) * streak_gain;
        s += src.SampleLevel(border_zero, uv - d * i, 0) * w;
    }
    return s;
}

// ---- 影 (core の shadow_downsample / shadow_blur と同じ) ----

float4 psshadowdown(float4 pos : SV_Position) : SV_Target {
    return float4(src.SampleLevel(linear_clamp, pos.xy / dst_size, 0).a, 0.0, 0.0, 0.0);
}

float4 psshadowblur(float4 pos : SV_Position) : SV_Target {
    float sigma = streak_step;
    int taps = clamp((int)ceil(3.0 * sigma), 1, 64);
    float k = -0.5 / (sigma * sigma);
    int2 p = int2(pos.xy);
    int2 size = int2(src_size);
    int2 d = int2(streak_dir);
    float total = 1.0;
    float s = src.Load(int3(p, 0)).r;
    [loop] for (int i = 1; i <= taps; ++i) {
        float w = exp(k * (float)(i * i));
        int2 a = clamp(p + d * i, int2(0, 0), size - 1);
        int2 b = clamp(p - d * i, int2(0, 0), size - 1);
        s += w * (src.Load(int3(a, 0)).r + src.Load(int3(b, 0)).r);
        total += 2.0 * w;
    }
    return float4(s / total, 0.0, 0.0, 0.0);
}
