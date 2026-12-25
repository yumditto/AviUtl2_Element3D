// 変形 1 つ (S6-5。core の scene3d::DeformOp)。scene.hlsl と shadow.hlsl が #include する。
// apply_deform は core の scene3d::apply_deform (core/src/scene3d/deform.cpp)、deform_noise は text3d::vector_noise
// (core/src/noise.cpp) を写したもの。式を変えるときは両方をそろえる
//
// type: 0 曲げ, 1 ねじり, 2 先細り, 3 波打ち, 4 ノイズ。
// ノイズ (M2-28) では axis = 軸ごとの強さ (px)、u = 模様をずらす量、hi = 細かさ、base = 種類 (0 なめらか、1 とがり)、
// freq = 1 / 模様の大きさ、phase = 変化
struct Deform {
    float3 axis;   uint type;
    float3 u;      float lo;
    float3 v;      float hi;
    float3 center; float base;
    float length;  float amount; float freq; float phase;
};

// 格子の番号 → ばらばらの 96 ビット (pcg3d)
uint3 noise_hash(uint3 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return v;
}
// 32 ビットから -1〜1 の値を 3 つ
float3 noise_gradient(uint h) {
    return float3(uint3(h, h >> 10u, h >> 20u) & 1023u) * (2.0 / 1023.0) - 1.0;
}

// 1 段。a = (cos 変化, sin 変化)、a2 = 2 倍の速さで変わる角のもの
float3 noise_octave(float3 p, uint seed, float2 a, float2 a2) {
    float3 cell = floor(p);
    float3 f = p - cell;
    float3 w = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    uint3 base = uint3(int3(cell));
    base.z += seed;
    float3 sum = 0.0;
    [loop] for (uint k = 0u; k < 8u; ++k) {
        uint3 o = uint3(k & 1u, (k >> 1u) & 1u, k >> 2u);
        uint3 h = noise_hash(base + o);
        float3 d = f - float3(o);
        float3 gz = noise_gradient(h.z);
        float4 g = float4(dot(noise_gradient(h.x), d), dot(noise_gradient(h.y), d), dot(gz, d), dot(gz.yzx, d));
        // 変化: 角ごとに、2 つの向きの間を 1 周か 2 周する (どちらへ回るかも角ごと)
        float2 r = (h.x & 0x40000000u) != 0u ? a2 : a;
        if ((h.x & 0x80000000u) != 0u) r.y = -r.y;
        float3 s = o != 0u ? w : 1.0 - w;
        sum += float3(r.x * g.x + r.y * g.y, r.x * g.y - r.y * g.x, r.x * g.z + r.y * g.w) * (s.x * s.y * s.z);
    }
    return sum;
}

// 尾根 (とがり)
float3 noise_ridge(float3 n) { return 1.4 * (0.3 - sqrt(n * n + 0.004)); }

float3 deform_noise(Deform d, float3 p) {
    float2 a;
    sincos(d.phase, a.y, a.x);
    float2 a2 = float2(a.x * a.x - a.y * a.y, 2.0 * a.x * a.y);
    float3 q = p * d.freq - d.u;
    float3 sum = 0.0;
    float amp = 1.0;
    uint count = uint(d.hi);
    [loop] for (uint i = 0u; i < count; ++i) {
        float3 n = noise_octave(q, i * 1013u, a, a2) * 1.8;
        if (d.base > 0.5) n = noise_ridge(n) * float3(1.0, -1.0, -1.0);
        sum += n * amp;
        amp *= 0.5;
        q = q * 2.0 + float3(0.37, 0.71, 0.53);
    }
    return d.axis * sum;
}

// 曲げの内側が弧の中心を越えて裏返らないようにする (M2-42)
float bend_inner(float w, float k) {
    float s = 1.0 - k * w;
    if (s < 0.1) w = (1.0 - 0.01 / (0.2 - s)) / k;
    return w;
}

float3 apply_deform(Deform d, float3 p) {
    float3 q = p - d.center;
    float t = dot(q, d.axis);
    if (d.type == 0u) {
        float w0 = dot(q, d.u);
        float w = bend_inner(w0, d.amount / d.length);
        float dd = t - d.base;
        float dc = clamp(dd, d.lo - d.base, d.hi - d.base);
        float th = d.amount * dc / d.length;
        float sn = sin(th), cs = cos(th);
        float s = 1.0, vv = 0.5 * th;  // sin(θ)/θ と (1 - cos θ)/θ (θ が小さいときは級数)
        if (abs(th) > 1e-4) { s = sn / th; vv = (1.0 - cs) / th; }
        float e = dd - dc;  // 範囲の外: 端の向きにまっすぐ
        float along = d.base + dc * s - w * sn + e * cs;
        float w2 = dc * vv + w * cs + e * sn;
        p += d.axis * (along - t) + d.u * (w2 - w0);
    } else if (d.type == 1u) {
        float th = d.amount * (t - d.base) / d.length;
        float sn = sin(th), cs = cos(th);
        float pu = dot(q, d.u), pv = dot(q, d.v);
        p += d.u * (pu * cs - pv * sn - pu) + d.v * (pu * sn + pv * cs - pv);
    } else if (d.type == 2u) {
        float s = max(1.0 - d.amount * abs(t - d.base) / d.length, 0.0);
        float pu = dot(q, d.u), pv = dot(q, d.v);
        p += (d.u * pu + d.v * pv) * (s - 1.0);
    } else if (d.type == 3u) {
        p += d.u * (d.amount * sin(d.freq * (t - d.base) + d.phase));
    } else {
        p += deform_noise(d, p);
    }
    return p;
}
