// 質感のテクスチャ (M1-5)。scene.hlsl の TEXTURES の版と shadow.hlsl の切り抜きの影が #include する
//
// 式は core の text3d/texture_map.* を写したもの。変えるときは両方をそろえる。
// スロットの順は core の TextureKind: 0 基本色, 1 金属感, 2 粗さ, 3 金属感・粗さ, 4 法線, 5 AO, 6 発光, 7 不透明度
struct TexSlot {
    float3 u; float strength;  // 画像の座標の行列 (core の UvMatrix) と強さ
    float3 v; uint mode;       // bit 0-1 = チャンネル、bit 2 = 裏返す
};
cbuffer Textures : register(b3) {
    TexSlot tex_slots[8];
    uint tex_bits;        // 使っているスロットのビット
    uint tex_alpha_mode;  // 0 不透明 (画像の不透明度を使わない), 1 切り抜き, 2 半透明
    float tex_opacity;    // 質感の不透明度
    float tex_cutoff;     // 切り抜きのしきい値
    uint tex_projection;  // 質感の投影 (影の切り抜きで使う)
    uint3 tex_pad;
};
Texture2D<float4> tex_maps[8] : register(t4);
SamplerState tex_samplers[8] : register(s3);  // スロットごとの貼り方 (繰り返し・鏡・端で止める)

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

// データの画像の 1 つの値 (core の texture_scalar)
float texture_scalar(uint k, float4 t) {
    uint mode = tex_slots[k].mode;
    uint ch = mode & 3u;
    float x = ch == 1u ? t.g : ch == 2u ? t.b : ch == 3u ? t.a : t.r;
    if ((mode & 4u) != 0u) x = 1.0 - x;
    return lerp(1.0, x, tex_slots[k].strength);
}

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
