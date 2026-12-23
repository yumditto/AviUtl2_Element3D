// B方式: 被写界深度 (DOF)。式は core の depth_of_field.cpp を写したもの。変えるときは両方をそろえる。
//   psdofcolor : 色を factor × factor の平均で縮小 (乗算済みα)
//   psdofcoc   : 深度から、縮小の画素ごとのぼけの半径 (x、縮小の画素) と一番手前の奥行き (y、何もないなら EMPTY_Z)
//   psdofdilate: 「その画素まで届くぼけ」の最大 (dir = 横 / 縦)
//   psdofgather: 円盤の輪の点を重みで集める
//   psdoftent  : 3×3 のテント
//   psdofapply : 元の大きさで、元の画像 (コピー) とぼかした画像を切り替える
// DOF_MSAA を定義すると深度を Texture2DMS の 0 番の標本から読む。全画面三角形 1 枚 (Draw(3))
#ifdef DOF_MSAA
Texture2DMS<float> depth_tex : register(t1);
float load_depth(int2 p) { return depth_tex.Load(p, 0); }
#else
Texture2D<float> depth_tex : register(t1);
float load_depth(int2 p) { return depth_tex.Load(int3(p, 0)); }
#endif
Texture2D<float4> tex0 : register(t0);
Texture2D<float4> tex2 : register(t2);
Texture2D<float4> tex3 : register(t3);
SamplerState linear_clamp : register(s0);

#define EMPTY_Z 1e30
#define MAX_RINGS 8

cbuffer Dof : register(b0) {
    float2 full_size;   // 内部の大きさ (px)
    float2 small_size;  // 縮小した大きさ
    float near_z;
    float far_z;
    float focus_z;      // 視点からピントまでの距離
    float blur;         // 一番ぼけた所の半径 (出力の px、0〜上限)
    float focus_range;
    float falloff;
    float px_scale;     // 出力の 1px が内部の何画素か
    uint factor;        // 縮小の倍率
    float2 dir;         // 広げの向き (1,0) / (0,1)
    int reach;          // 広げで調べる範囲 (縮小の画素)
    uint backdrop;      // 1 = 環境を背景に描いてある: 何もない所も一番奥の物としてぼかす (M2-20)
};

float4 vsmain(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float view_z(float d) { return near_z / max(1.0 - d * (far_z - near_z) / far_z, 1e-7); }

// core の dof_coc (出力の px)
float coc_of(float z) {
    float dz = abs(z - focus_z) - 0.5 * max(focus_range, 0.0);
    if (blur <= 0.0 || dz <= 0.0) return 0.0;
    float t = falloff > 0.0 ? saturate(dz / falloff) : 1.0;
    return blur * t;
}

float4 psdofcolor(float4 pos : SV_Position) : SV_Target {
    int2 base = int2(pos.xy) * (int)factor;
    int2 isize = int2(full_size);
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float n = 0.0;
    [loop] for (int j = 0; j < (int)factor; ++j) {
        [loop] for (int i = 0; i < (int)factor; ++i) {
            int2 q = base + int2(i, j);
            if (q.x < isize.x && q.y < isize.y) {
                sum += tex0.Load(int3(q, 0));
                n += 1.0;
            }
        }
    }
    return sum / max(n, 1.0);
}

float4 psdofcoc(float4 pos : SV_Position) : SV_Target {
    int2 base = int2(pos.xy) * (int)factor;
    int2 isize = int2(full_size);
    float c = 0.0;
    float zz = EMPTY_Z;
    [loop] for (int j = 0; j < (int)factor; ++j) {
        [loop] for (int i = 0; i < (int)factor; ++i) {
            int2 q = base + int2(i, j);
            if (q.x < isize.x && q.y < isize.y) {
                float d = load_depth(q);
                if (d < 1.0 || backdrop != 0u) {
                    float z = view_z(d);
                    c = max(c, coc_of(z) * px_scale / (float)factor);
                    zz = min(zz, z);
                }
            }
        }
    }
    return float4(c, zz, 0.0, 0.0);
}

float4 psdofdilate(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    int2 isize = int2(small_size);
    int2 stp = int2(dir);
    float m = 0.0;
    [loop] for (int d = -reach; d <= reach; ++d) {
        int2 q = p + stp * d;
        if (all(q >= 0) && all(q < isize)) {
            float c = tex0.Load(int3(q, 0)).x;
            if (c >= (float)abs(d)) m = max(m, c);
        }
    }
    return float4(m, 0.0, 0.0, 0.0);
}

// t0 = 縮小した色、t2 = ぼけの半径と奥行き、t3 = 広げた半径
float4 psdofgather(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    int2 isize = int2(small_size);
    float4 own = tex0.Load(int3(p, 0));
    float r = tex3.Load(int3(p, 0)).x;
    if (r < 0.5) return own;
    float2 cz = tex2.Load(int3(p, 0)).xy;
    bool covered = cz.y < EMPTY_Z;
    float rc = covered ? cz.x : r;
    float4 sum = own;
    float wsum = 1.0;
    int rings = clamp((int)ceil(r * 0.5), 1, MAX_RINGS);
    [loop] for (int ring = 1; ring <= rings; ++ring) {
        float len = ((float)ring - 0.5) / (float)rings;
        float d = r * len;
        int n = 8 * ring;
        float offset = (ring & 1) ? 0.5 : 0.0;
        [loop] for (int j = 0; j < n; ++j) {
            float a = 6.28318530717959 * ((float)j + offset) / (float)n;
            float2 o = float2(cos(a), sin(a)) * len * r;
            int2 q = int2(floor((float2)p + 0.5 + o));
            float w;
            if (all(q >= 0) && all(q < isize)) {
                float2 qs = tex2.Load(int3(q, 0)).xy;
                if (qs.y < EMPTY_Z) {
                    w = qs.y <= cz.y ? saturate(qs.x - d + 1.0) : saturate(min(qs.x, rc) - d + 1.0);
                    sum += tex0.Load(int3(q, 0)) * w;
                } else {
                    w = saturate(rc - d + 1.0);
                }
            } else {
                // 画像の外: 何もない (透明)。背景があるときは外にも景色が続くので数えない (数えると端が暗くなる)
                w = backdrop == 0u ? saturate(rc - d + 1.0) : 0.0;
            }
            wsum += w;
        }
    }
    return sum / wsum;
}

float4 psdoftent(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    int2 last = int2(small_size) - 1;
    float4 s = float4(0.0, 0.0, 0.0, 0.0);
    [unroll] for (int j = -1; j <= 1; ++j) {
        [unroll] for (int i = -1; i <= 1; ++i) {
            float w = (float)((2 - abs(i)) * (2 - abs(j))) / 16.0;
            s += tex0.Load(int3(clamp(p + int2(i, j), int2(0, 0), last), 0)) * w;
        }
    }
    return s;
}

// t0 = 元の画像のコピー、t2 = ぼかした画像 (縮小)、t3 = 広げた半径 (縮小)
float4 psdofapply(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    float4 sharp = tex0.Load(int3(p, 0));
    float d = load_depth(p);
    float r_eff;
    if (d < 1.0 || backdrop != 0u) {
        r_eff = coc_of(view_z(d)) * px_scale / (float)factor;
    } else {
        r_eff = tex3.Load(int3(p / (int)factor, 0)).x;
    }
    float s = smoothstep(0.0, 1.0, saturate(r_eff - 0.5));
    if (s <= 0.0) return sharp;
    float2 uv = ((float2)p + 0.5) / (small_size * (float)factor);
    float4 b = tex2.SampleLevel(linear_clamp, uv, 0);
    return lerp(sharp, b, s);
}
