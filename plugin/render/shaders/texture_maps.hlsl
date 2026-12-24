// 質感のテクスチャ (M1-5)。scene.hlsl の TEXTURES の版と shadow.hlsl の切り抜きの影が #include する
//
// 式は core の text3d/texture_map.*・text3d/parallax.* (高さ) を写したもの。変えるときは両方をそろえる。
// スロットの順は core の TextureKind: 0 基本色, 1 金属感, 2 粗さ, 3 金属感・粗さ, 4 法線, 5 AO, 6 発光, 7 不透明度, 8 高さ
struct TexSlot {
    float3 u; float strength;  // 画像の座標の行列 (core の UvMatrix) と強さ
    float3 v; uint mode;       // bit 0-1 = チャンネル、bit 2 = 裏返す、bit 3 = 高さで形を彫ってある (視差なし。M2-29)
};
cbuffer Textures : register(b3) {
    TexSlot tex_slots[9];
    uint tex_bits;        // 使っているスロットのビット
    uint tex_alpha_mode;  // 0 不透明 (画像の不透明度を使わない), 1 切り抜き, 2 半透明
    float tex_opacity;    // 質感の不透明度
    float tex_cutoff;     // 切り抜きのしきい値
    uint tex_projection;  // 質感の投影 (影の切り抜きで使う)
    uint3 tex_pad;
    float2 tex_height_range;  // 高さの画像の値の範囲 (反転の後。x 一番低い, y 一番高い = 面。M1-11)
    float2 tex_height_size;   // 高さの画像の大きさ (px)
};
Texture2D<float4> tex_maps[9] : register(t4);
SamplerState tex_samplers[9] : register(s3);  // スロットごとの貼り方 (繰り返し・鏡・端で止める)

// 画像の座標と、その画面の微分。三面投影の軸の境目では座標が飛ぶので、微分は貼る軸を決めてから rest の微分で作る
struct TexCoord { float2 at; float2 dx; float2 dy; };

// 三面投影の座標の向き (core の projected_uv と同じ。scene.hlsl の material_uv も)
float2 box_axes(float3 p, float3 n) {
    float3 a = abs(n);
    if (a.x > a.y && a.x > a.z) return float2(n.x < 0.0 ? -p.z : p.z, p.y);
    if (a.y > a.z) return float2(p.x, n.y < 0.0 ? -p.z : p.z);
    return float2(n.z < 0.0 ? p.x : -p.x, p.y);
}

// q: rest - 投影の範囲の中心
TexCoord texture_coord(uint projection, float2 uv, float3 q, float inv_planar, float inv_box) {
    TexCoord c;
    c.at = uv;
    c.dx = ddx(uv);
    c.dy = ddy(uv);
    float3 qx = ddx(q), qy = ddy(q);
    if (projection == 1u) {
        c.at = 0.5 + q.xy * inv_planar;
        c.dx = qx.xy * inv_planar;
        c.dy = qy.xy * inv_planar;
    } else if (projection == 2u) {
        float3 n = cross(qy, qx);  // 面の向き (右 × 下 = 奥 なので、下 × 右 = 外向き)
        c.at = 0.5 + box_axes(q, n) * inv_box;
        c.dx = box_axes(qx, n) * inv_box;
        c.dy = box_axes(qy, n) * inv_box;
    }
    return c;
}

// スロットの行列を掛ける (core の transform_uv)
TexCoord slot_coord(uint k, TexCoord c) {
    float3 u = tex_slots[k].u, v = tex_slots[k].v;
    TexCoord o;
    o.at = float2(dot(u, float3(c.at, 1.0)), dot(v, float3(c.at, 1.0)));
    o.dx = float2(dot(u.xy, c.dx), dot(v.xy, c.dx));
    o.dy = float2(dot(u.xy, c.dy), dot(v.xy, c.dy));
    return o;
}

bool tex_on(uint k) { return ((tex_bits >> k) & 1u) != 0u; }

// 使うチャンネルの値 (裏返しの後、強さの前)
float texture_channel(uint k, float4 t) {
    uint mode = tex_slots[k].mode;
    uint ch = mode & 3u;
    float x = ch == 1u ? t.g : ch == 2u ? t.b : ch == 3u ? t.a : t.r;
    if ((mode & 4u) != 0u) x = 1.0 - x;
    return x;
}

// データの画像の 1 つの値 (core の texture_scalar)
float texture_scalar(uint k, float4 t) { return lerp(1.0, texture_channel(k, t), tex_slots[k].strength); }

float4 sample_slot(uint k, Texture2D<float4> t, SamplerState s, TexCoord c) {
    TexCoord o = slot_coord(k, c);
    return t.SampleGrad(s, o.at, o.dx, o.dy);
}
#define TEX_SAMPLE(k, c) sample_slot(k, tex_maps[k], tex_samplers[k], c)

// 画像の不透明度 (基本色の画像のα × 不透明度の画像)。base_alpha: 基本色の画像のαに強さを掛けたもの
float texture_opacity(TexCoord c, float base_alpha) {
    float a = base_alpha;
    [branch] if (tex_on(7u)) a *= texture_scalar(7u, TEX_SAMPLE(7, c));
    return a;
}

// 法線マップ (core の mapped_normal)。N: 視点側へ向けた法線、P: ワールドの位置
float3 mapped_normal(float3 N, float3 P, TexCoord c) {
    float3 px = ddx(P), py = ddy(P);
    [branch] if (!tex_on(4u)) return N;
    TexCoord o = slot_coord(4u, c);
    float3 t = tex_maps[4].SampleGrad(tex_samplers[4], o.at, o.dx, o.dy).rgb * 2.0 - 1.0;
    float3 a = cross(py, N), b = cross(N, px);
    float sg = dot(px, a) < 0.0 ? -1.0 : 1.0;
    float3 tu = (a * o.dx.x + b * o.dy.x) * sg;
    float3 tv = (a * o.dx.y + b * o.dy.y) * sg;
    float len2 = max(dot(tu, tu), dot(tv, tv));
    if (!(len2 > 0.0)) return N;  // 画像の座標が変わらない面 (UV なし)
    float k = tex_slots[4].strength / sqrt(len2);
    float y = (tex_slots[4].mode & 4u) != 0u ? t.g : -t.g;  // 緑が上 = v が減る向き
    float3 r = tu * (t.r * k) + tv * (y * k) + N * max(t.b, 0.0);
    float len = length(r);
    return len > 1e-6 ? r / len : N;
}

// ---- 高さの画像 (M1-11。core の text3d/parallax.*) ----
static const float PARALLAX_MAX_STEPS = 48.0;   // core の kParallaxMaxSteps
static const float PARALLAX_FADE_COS = 0.3;     // core の kParallaxFadeCos
static const float PARALLAX_MIN_PIXELS = 0.25;  // core の kParallaxMinPixels

// 画像の u・v が、面の上を 1 px 動いたときに変わる速さ (core の uv_gradient)。座標が変わらない面なら false
bool uv_gradient(float3 n, float3 px, float3 py, float2 uvx, float2 uvy, out float3 gu, out float3 gv) {
    float3 a = cross(py, n), b = cross(n, px);
    float det = dot(px, a);
    float inv = abs(det) > 1e-12 ? 1.0 / det : 0.0;
    gu = (a * uvx.x + b * uvy.x) * inv;
    gv = (a * uvx.y + b * uvy.y) * inv;
    return length(cross(gu, gv)) > 1e-16;
}

float sample_height(float2 uv, float lod) {
    return saturate(texture_channel(8u, tex_maps[8].SampleLevel(tex_samplers[8], uv, lod)));
}
// 1 画素が映す範囲に合うミップの段 (縦横の平均)
float height_lod(TexCoord o) {
    float area = abs(o.dx.x * o.dy.y - o.dx.y * o.dy.x) * tex_height_size.x * tex_height_size.y;
    return 0.5 * log2(max(area, 1.0));
}

// 視線が高さの面に当たる所まで、画像の座標をずらす (core の parallax_shift)。n: 視点側へ向けた法線、v: 視点への向き
TexCoord parallax_coord(float3 n, float3 v, float3 px, float3 py, TexCoord c) {
    [branch] if (tex_on(8u) && (tex_slots[8].mode & 8u) == 0u) {
        TexCoord o = slot_coord(8u, c);
        float3 gu, gv;
        float span = tex_height_range.y - tex_height_range.x;
        bool valid = uv_gradient(n, px, py, o.dx, o.dy, gu, gv);
        float depth = valid ? tex_slots[8].strength / sqrt(length(cross(gu, gv))) : 0.0;  // core の height_depth
        float nv = max(dot(n, v), 1e-4);
        float reach = depth * span * min(1.0 / nv, nv / (PARALLAX_FADE_COS * PARALLAX_FADE_COS));  // 一番深い所まで進んだときの、面に沿ったずれ (px) = reach × 面に沿った視線
        float pixel = sqrt(abs(dot(cross(px, py), n)) * nv);
        float pixels = reach * length(v - n * dot(n, v)) * nv / max(pixel, 1e-12);
        [branch] if (span > 1e-4 && pixels > PARALLAX_MIN_PIXELS) {
            float2 full = float2(dot(gu, v), dot(gv, v)) * -reach;
            float lod = height_lod(o);
            float steps = min(ceil(pixels) + 2.0, PARALLAX_MAX_STEPS);
            float inv_span = 1.0 / span;
            float t0 = 0.0, f0 = (tex_height_range.y - sample_height(o.at, lod)) * inv_span;
            float t1 = 1.0, f1 = 0.0;
            [branch] if (f0 > 0.0) {
                [loop] for (float k = 1.0; k <= steps; k += 1.0) {
                    float t = k / steps;
                    float f = (tex_height_range.y - sample_height(o.at + full * t, lod)) * inv_span - t;
                    if (f <= 0.0) {
                        t1 = t;
                        f1 = f;
                        break;
                    }
                    t0 = t;
                    f0 = f;
                }
                // 挟んだ所を直線で補う
                [loop] for (int r = 0; r < 2; ++r) {
                    float t = t0 + (t1 - t0) * (f0 / max(f0 - f1, 1e-6));
                    float f = (tex_height_range.y - sample_height(o.at + full * t, lod)) * inv_span - t;
                    if (f > 0.0) {
                        t0 = t;
                        f0 = f;
                    } else {
                        t1 = t;
                        f1 = f;
                    }
                }
                // スロットごとの行列を掛ける前の座標でずらす (ほかの画像も同じだけ動く)
                float3 bu, bv;
                uv_gradient(n, px, py, c.dx, c.dy, bu, bv);
                c.at -= float2(dot(bu, v), dot(bv, v)) * (reach * (t0 + (t1 - t0) * (f0 / max(f0 - f1, 1e-6))));
            }
        }
    }
    return c;
}

// 高さの傾きから作る法線 (core の height_normal)。c: ずらした後の座標
float3 height_normal(float3 n, float3 px, float3 py, TexCoord c) {
    TexCoord o = slot_coord(8u, c);
    float3 gu, gv;
    if (!uv_gradient(n, px, py, o.dx, o.dy, gu, gv)) return n;
    float depth = tex_slots[8].strength / sqrt(length(cross(gu, gv)));
    float lod = height_lod(o);
    float2 e = exp2(lod) / max(tex_height_size, 1.0);
    float du = (sample_height(o.at + float2(e.x, 0.0), lod) - sample_height(o.at - float2(e.x, 0.0), lod)) / (2.0 * e.x);
    float dv = (sample_height(o.at + float2(0.0, e.y), lod) - sample_height(o.at - float2(0.0, e.y), lod)) / (2.0 * e.y);
    float3 r = n - (gu * du + gv * dv) * depth;
    float len = length(r);
    return len > 1e-6 ? r / len : n;
}

// ---- 高さの画像で形を彫った面 (M2-29。core の carved_side・visible_normal) ----
static const float CARVED_MIN_COS = 0.15;   // core の kCarvedMinCos
static const float CARVED_GRAZE_COS = 0.02;  // core の kCarvedGrazeCos

bool carved() { return tex_on(8u) && (tex_slots[8].mode & 8u) != 0u; }

// 彫る前の面の法線 n を、見えている側へ向ける。彫った山は、元の面が向こうを向いた所 (輪郭の先) でも見えるので、
// 視線でなく、見えている三角形の向きと比べる (視線と比べると、輪郭の線を境に陰影が裏返る)
float3 carved_side(float3 n, float3 v, float3 px, float3 py) {
    float3 g = cross(px, py);
    float side = dot(n, g) * (dot(g, v) < 0.0 ? -1.0 : 1.0);
    return side < -0.5 * length(g) ? -n : n;
}

// 見えている点なのに視点と反対を向いた法線 n を、彫った形の法線 h の側へ起こす
float3 visible_normal(float3 n, float3 h, float3 v) {
    float nv = dot(n, v), hv = dot(h, v), want = min(hv, CARVED_MIN_COS);
    if (nv < want) {
        n = normalize(lerp(n, h, (want - nv) / max(hv - nv, 1e-4)));
        nv = dot(n, v);
    }
    return nv < CARVED_GRAZE_COS ? normalize(n + v * (CARVED_GRAZE_COS - nv)) : n;
}
