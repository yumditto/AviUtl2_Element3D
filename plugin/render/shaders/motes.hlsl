// B方式: 空気中の浮遊物 (ほこり・光の粒・雪。M2-56。docs/m2-volume.md)。scene.hlsl が MOTES を定義したときに #include する
// (ライトの式と影のスライスを使うため)
//   csmotes : 粒ごとに 1 回だけ、その点の粒が視点へ向けて散らす光 (影・霧を入れた後) を求める
//   vsmotes : 粒を、画面を向いた四角にする (頂点バッファなし。6 頂点で 1 粒)
//   psmotes・psmotesalpha : 丸い粒を、色・不透明度の順に描く。被写界深度のぼけは、ぼけた形 (絞りの形) まで広げて、その分だけ薄くする
// 粒の場所・大きさ・並べる順・ぼけの半径は CPU が決める (core の motes.hpp)
struct MoteDot {
    float3 position;
    float radius;  // ワールドの長さ
    float alpha;
    float depth;   // 視点からの奥行き
    float blur;    // ぼけの半径 (出力の px。手前のぼけは負)
    uint look;
};
struct MoteLook {
    float3 color;   float light;
    float3 ambient; float side;  // 散らす向きの偏り
    float3 glow;    float soft;  // 粒のぼかし
};
cbuffer Motes : register(b10) {
    row_major float4x4 mote_view_proj;
    float3 mote_eye;     float mote_exposure;
    float2 mote_wide;    // 奥行き 1 の所の長さ 1 (クリップ座標)
    float2 mote_px;      // 出力の 1 px (クリップ座標)
    float2 mote_lens_at;  // レンズの位置 (ぼけの半径 1 px あたりの、クリップ座標のずれ)
    float2 mote_jitter;
    float mote_blur;     // ぼけの半径に掛ける (レンズの区切りの中の小さなぼけ。全部を 1 度に描くなら 1)
    float mote_scale;    // 出力の 1 px が内部の何画素か
    float mote_depth_a; float mote_depth_b;  // 深度 d → 奥行き b / (d - a)
    float mote_area;     // ぼけの形と同じ面積の円の半径
    float mote_rim;      // 縁の明るさ
    float mote_max_alpha;  // 光る粒の不透明度を、明るさのどこまで上げるか (dof.hlsl の max_alpha と同じ)
    uint mote_samples;     // 深度の 1 画素の点の数
    uint mote_first; uint mote_count; uint2 mote_pad;
    float4 mote_edges[32];  // ぼけの形の、向きごとの縁までの長さ (core の dof_edges)
};
RWBuffer<float4> mote_lit_out : register(u1);
StructuredBuffer<MoteDot> mote_dots : register(t30);
Buffer<float4> mote_lit : register(t31);              // 散らす光 (露出済み) と、粒のぼかし
StructuredBuffer<MoteLook> mote_looks : register(t32);
Texture2D<float> mote_depth : register(t33);
Texture2DMS<float> mote_depth_ms : register(t34);

[numthreads(64, 1, 1)]
void csmotes(uint3 id : SV_DispatchThreadID) {
    if (id.x >= mote_count) return;
    MoteDot dot_ = mote_dots[id.x];
    MoteLook look = mote_looks[dot_.look];
    float3 p = dot_.position, d = normalize(p - mote_eye), sum = look.ambient;
    float g = look.side;
    [loop] for (uint li = 0u; li < light_count && look.light > 0.0; ++li) {
        Light l = lights[li];
        float3 ld, ls;
        float unused;
        float3 rad = sample_light(l, p, -d, -d, 1.0, ld, ls, unused);
        if (max(rad.r, max(rad.g, rad.b)) <= 1e-5) continue;
        float k = max(1.0 + g * g - 2.0 * g * dot(ld, d), 1e-4);  // core の fog_phase
        sum += rad * (look.light * fog_shadow(l, p) * (1.0 - g * g) / (k * sqrt(k)));
    }
    float4 c = float4(fit_light((sum * look.color + look.glow) * mote_exposure), 1.0);
    if (fog_on != 0u) c = fog_over(fog_at(p), c);
    mote_lit_out[id.x] = float4(c.rgb, look.soft);
}

// 縁のぼかし s の丸い粒の、濃さの平均 (真ん中が 1)
float mote_mean(float s) { return 1.0 - s + 0.3 * s * s; }

struct MotePixel {
    float4 pos : SV_Position;
    float2 at : TEXCOORD0;                      // 真ん中からの位置 (内部の画素)
    nointerpolation float4 color : TEXCOORD1;   // 散らす光、濃さ
    nointerpolation float4 shape : TEXCOORD2;   // 粒の半径・ぼけの半径 (手前は負)・縁のぼけの幅 (内部の画素)、縁を明るくする割合
    nointerpolation float2 depth : TEXCOORD3;   // 奥行きと、物に近い所で消える幅
};
MotePixel vsmotes(uint id : SV_VertexID) {
    static const float2 CORNERS[6] = {float2(-1.0, -1.0), float2(1.0, -1.0), float2(-1.0, 1.0), float2(-1.0, 1.0), float2(1.0, -1.0), float2(1.0, 1.0)};
    MotePixel o;
    uint i = mote_first + id / 6u;
    MoteDot m = mote_dots[i];
    float4 lit = mote_lit[i], c = mul(mote_view_proj, float4(m.position, 1.0));
    float2 px = mote_px / mote_scale;                              // 内部の 1 画素 (クリップ座標)
    float r = m.radius * mote_wide.y / (max(c.w, 1e-3) * px.y);    // 内部の画素
    float b = abs(m.blur) * mote_blur * mote_scale;
    // 1 画素より小さい粒は 1 画素に広げて薄くする (動かしてもちらつかない)
    float base = max(r + 0.5, 1.0), whole = base + b * mote_area;
    float edge = max(lit.a * r, 2.0 * min(r, b)) + 1.0;
    float alpha = m.alpha * r * r * mote_mean(lit.a) / (whole * whole * mote_mean(saturate(edge / whole)));
    o.at = CORNERS[id % 6u] * (base + b);
    o.color = float4(lit.rgb, alpha);
    o.shape = float4(base, m.blur < 0.0 ? -b : b, edge, b / (b + r + 1e-6));
    o.depth = float2(c.w, max(m.radius, 1e-3));
    float2 screen = c.xy / max(c.w, 1e-3) + mote_lens_at * m.blur + mote_jitter + o.at * float2(px.x, -px.y);
    // 見えないほど薄い粒は描かない
    o.pos = alpha * max(1.0, max(lit.r, max(lit.g, lit.b))) < 2e-4 ? float4(0.0, 0.0, -1.0, 1.0) : float4(screen, 0.0, 1.0);
    return o;
}

// その画素での粒の、散らす光 (濃さを掛けた後) と濃さ
float4 mote_at(MotePixel i) {
    float far_off = length(i.at);
    // ぼけの形の縁まで。手前のぼけは上下左右が逆になる
    float reach = abs(i.shape.y);
    [branch] if (reach > 0.0 && far_off > 1e-4) {
        float2 q = i.shape.y < 0.0 ? -i.at : i.at;
        float turn = frac(atan2(q.y, q.x) / 6.28318530718 + 1.0) * 128.0;
        uint k0 = uint(turn) & 127u, k1 = (k0 + 1u) & 127u;
        reach *= lerp(mote_edges[k0 >> 2][k0 & 3u], mote_edges[k1 >> 2][k1 & 3u], frac(turn));
    }
    reach += i.shape.x;
    float u = far_off / reach;
    float x = saturate((1.0 - u) / saturate(i.shape.z / reach));
    float cover = x * x * (3.0 - 2.0 * x);
    if (cover <= 0.0) discard;
    if (mote_rim != 0.0) {  // core の dof_rim_profile
        float w = u * u;
        cover *= max(1.0 + i.shape.w * mote_rim * ((mote_rim > 0.0 ? 4.0 * w * w * w : 2.0 * w) - 1.0), 0.0);
    }
    // 後ろの物。近い所はなめらかに消して、面に切られた線が見えないようにする
    int2 at = int2(i.pos.xy);
    uint count = max(mote_samples, 1u);
    float seen = 0.0;
    [loop] for (uint n = 0u; n < count; ++n) {
        float d = mote_samples > 1u ? mote_depth_ms.Load(at, n) : mote_depth.Load(int3(at, 0));
        seen += d < 1.0 ? saturate((mote_depth_b / (d - mote_depth_a) - i.depth.x) / i.depth.y) : 1.0;
    }
    float a = i.color.a * cover * seen / float(count);
    return float4(i.color.rgb * a, saturate(a));
}

// 光る粒は、何もない所の上で光が消えないように、絵の不透明度を明るさまで上げる (dof.hlsl の light_alpha と同じ)。
// 後ろの物を隠す割合は粒の濃さのまま (上げると、光るほど後ろが暗くなる) なので、色と不透明度を別々に描く。
// 1 回で両方出す合成 (デュアルソース) は、Wine ではその後の描画まで壊れたので使わない
float4 psmotes(MotePixel i) : SV_Target { return mote_at(i); }  // 色だけを書く
float4 psmotesalpha(MotePixel i) : SV_Target {                  // 不透明度だけを書く
    float4 c = mote_at(i);
    return float4(0.0, 0.0, 0.0, max(c.a, min(max(c.r, max(c.g, c.b)), mote_max_alpha)));
}
