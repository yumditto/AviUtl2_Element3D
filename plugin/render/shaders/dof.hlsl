// B方式: 被写界深度 (DOF)。式は core の depth_of_field.cpp を写したもの。変えるときは両方をそろえる。
//   psdofsplit : 縮小して、奥の層・手前の層・ピントの合った所に分ける (この後ミップを作る)
//   psdoffar   : 奥のぼけと、手前の物を除いた絵 (この後ミップを作る)
//   psdoftile  : 手前のぼけの半径の、タイルごとの最大
//   psdofspread: タイルの半径を、届く範囲へ広げる (dir = 横 / 縦)
//   psdofnear  : 手前のぼけの色と、後ろを隠す割合
//   psdofapply : 元の大きさで、元の画像 → 奥のぼけ → 手前のぼけ の順に重ねる
//   psdofadd   : 高品質: 1 枚分の絵を、重みを掛けて足す (重みは混ぜ方の側で掛ける)
//   psdofmean  : 高品質: 足し終わった絵を書き戻す
// DOF_MSAA を定義すると深度を Texture2DMS から読む。全画面三角形 1 枚 (Draw(3))
#ifdef DOF_MSAA
Texture2DMS<float> depth_tex : register(t1);
// 縁の画素は色が混ざっているので、一番手前の標本の物とみなす。奥の物とみなすと、手前の物の色が奥の絵に点々と残り、
// ピントの合った縁のなめらかさも失われる
float load_depth(int2 p) {
    uint w, h, samples;
    depth_tex.GetDimensions(w, h, samples);
    float d = 1.0;
    [loop] for (uint i = 0; i < samples; ++i) d = min(d, depth_tex.Load(p, i));
    return d;
}
#else
Texture2D<float> depth_tex : register(t1);
float load_depth(int2 p) { return depth_tex.Load(int3(p, 0)); }
#endif
// 層: 色 × 重み と、x = 重み・y = 重み × 明るさ ÷ 半径・z = 重み × 明るさ (明るさで重み付けする理由は core の Layer)
Texture2D<float4> image_tex : register(t0);   // 元の画像のコピー
// 数でない値 (NaN) は 0 にする (1 画素あるだけで、縮めた絵を通して広い範囲が黒くなる)
float4 load_image(int2 p) { return min(max(image_tex.Load(int3(p, 0)), 0.0), 65504.0); }
Texture2D<float4> far_color : register(t2);
Texture2D<float4> far_data : register(t3);
Texture2D<float4> near_color : register(t4);
Texture2D<float4> near_data : register(t5);
Texture2D<float4> focus_tex : register(t6);   // ピントの合った所の色 × 割合
Texture2D<float4> far_blur : register(t7);
Texture2D<float4> rest_color : register(t8);  // 手前の物を除いた絵
Texture2D<float2> rest_weight : register(t9);  // x = 重み・y = 手前の物に隠れていない割合
Texture2D<float> tile_tex : register(t10);
Texture2D<float4> near_blur : register(t11);
Texture2D<float> near_cover : register(t12);
SamplerState linear_clamp : register(s0);

#define TILE 8
#define MIPS 7
#define EPSILON 1e-4
#define FOCUS_FILL 0.25  // core の kFocusFill
#define HIDDEN_SAME 0.05  // core の kHiddenSame
#define MAX_LIGHT 1024.0  // core の kMaxLight・kSolidLight・kEmptyLight
#define SOLID_LIGHT 0.1
#define EMPTY_LIGHT 0.005
#define POINTS 312       // 円盤の点の数 (core の kDofPoints)

cbuffer Dof : register(b0) {
    float2 full_size;   // 内部の大きさ (px)
    float2 small_size;  // 縮小した大きさ (端数あり。ここで折り返す)
    float2 layer_size;  // 層の大きさ (small_size を切り上げたもの)
    float near_z;
    float far_z;
    float focus_z;      // 視点からピントまでの距離
    float blur;         // ぼけの半径の上限 (出力の px。手前の倍率を掛ける前)
    float focus_range;
    float falloff;
    float to_small;     // 出力の 1px が縮小の何画素か
    uint factor;        // 縮小の倍率
    float2 dir;         // 広げの向き (1,0) / (0,1)
    int span;           // 広げで調べる範囲 (タイル)
    uint backdrop;      // 1 = 環境を背景に描いてある: 何もない所も一番奥の物としてぼかす (M2-20)
    float lens;         // 0 より大きければレンズの式 (core の DofParams::lens)
    float near_scale;   // ピントより手前の半径に掛ける
    float limit;        // 掛けた後の半径の上限 (出力の px)
    float empty_radius; // 何もない所の半径 (出力の px)
    float rim;          // 縁の明るさ (-1〜1)
    int max_rings;      // 円盤の輪の数の上限 (描画品質)
    float sharp;        // ぼけた絵へ切り替わる半径 (縮小の画素): sharp までは元の絵、sharp + soft からぼけた絵
    float soft;
    float max_alpha;    // 強い光が広がった所の不透明度を、明るさのどこまで上げるか
    uint favor_small;   // 1 = 縮小の 1 画素の中で、小さくぼける画素ほど重く数える
};

// ぼけの形 (core の dof_shape_points): xy = 輪の半径 1 あたりの点の位置、z = 受け持つ面積の倍率
cbuffer DofKernel : register(b1) {
    float4 kernel[POINTS];
};

float4 vsmain(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float view_z(float d) { return near_z / max(1.0 - d * (far_z - near_z) / far_z, 1e-7); }

// ぼけの半径 (縮小の画素)。手前は負
float radius_of(float d) {
    if (d >= 1.0 && backdrop == 0u) return empty_radius * to_small;  // 何もない所は、一番奥の透明な物
    float z = view_z(d);
    float dz = abs(z - focus_z) - 0.5 * max(focus_range, 0.0);
    if (blur <= 0.0 || dz <= 0.0) return 0.0;
    bool nearer = z < focus_z;
    float c;
    if (lens > 0.0) {
        c = min(lens * dz / (z * (nearer ? z + dz : z - dz)), blur);  // z ± dz = ピントの範囲の端
    } else {
        c = blur * (falloff > 0.0 ? saturate(dz / falloff) : 1.0);
    }
    if (nearer) c *= near_scale;
    c = min(c, limit) * to_small;
    return nearer ? -c : c;
}

float blur_weight(float radius) { return smoothstep(0.0, 1.0, saturate((radius - sharp) / soft)); }
float layer_radius(float4 data) { return data.x > EPSILON ? data.z / data.y : 0.0; }
float2 mirror(float2 p) {
    p = abs(p);
    return clamp(p > small_size ? 2.0 * small_size - p : p, 0.0, small_size);
}

// ---- 縮小して分ける ----
struct Split {
    float4 far_color : SV_Target0;
    float4 far_data : SV_Target1;
    float4 near_color : SV_Target2;
    float4 near_data : SV_Target3;
    float4 focus : SV_Target4;
};

// 縮小の 1 画素に入る、1 つの層の画素 (core の Part)。小さくぼける画素ほど重く数える
struct Part {
    float4 color;
    float weight, density, inverse, light;
};
void add_part(inout Part p, float4 c, float t, float radius) {
    if (t <= 0.0) return;
    float d = favor_small != 0u ? t / (radius * radius) : t;
    p.color += c * d;
    p.weight += t;
    p.density += d;
    float l = d * (min(max(c.r, max(c.g, c.b)), MAX_LIGHT) + SOLID_LIGHT * c.a + EMPTY_LIGHT);
    p.inverse += l / radius;
    p.light += l;
}

Split psdofsplit(float4 pos : SV_Position) {
    int2 base = int2(pos.xy) * (int)factor;
    int2 isize = int2(full_size);
    Part far_part = (Part)0;
    Part near_part = (Part)0;
    float4 in_focus = 0.0;
    [loop] for (int j = 0; j < (int)factor; ++j) {
        [loop] for (int i = 0; i < (int)factor; ++i) {
            int2 q = base + int2(i, j);
            q = q < isize ? q : max(2 * isize - 1 - q, 0);
            float4 c = load_image(q);
            float r = radius_of(load_depth(q));
            float t = blur_weight(abs(r));
            if (r < 0.0) add_part(near_part, c, t, -r);
            else add_part(far_part, c, t, r);
            in_focus += c * (1.0 - t);
        }
    }
    float inv = 1.0 / (float)(factor * factor);
    Split o = (Split)0;
    if (far_part.weight > 0.0) {
        float s = far_part.weight * inv / far_part.density;
        o.far_color = far_part.color * s;
        o.far_data = float4(far_part.weight * inv, far_part.inverse * s, far_part.light * s, 0.0);
    }
    if (near_part.weight > 0.0) {
        float s = near_part.weight * inv / near_part.density;
        o.near_color = near_part.color * s;
        o.near_data = float4(near_part.weight * inv, near_part.inverse * s, near_part.light * s, 0.0);
    }
    o.focus = in_focus * inv;
    return o;
}

// ---- 円盤を集める (core の gather) ----
struct Gathered {
    float4 front, own;
    float front_cover, own_cover;
    float4 behind;  // own のうち、自分より奥の物 (奥の層だけ)
    float behind_cover;
    float blocked;  // 自分のぼけの円盤のうち、自分より手前の物が占める割合 (手前の層だけ)
};

// 輪のうち、半径 r のぼけの円盤が届く割合 ÷ 円盤の面積 × 縁の明るさ (core の dof_rim_profile)
float disc_weight(float r, float inner2, float outer2) {
    float u0 = inner2 / (r * r), u1 = min(outer2 / (r * r), 1.0);
    float sum = u0 + u1;
    return max(u1 - u0, 0.0) * (1.0 + rim * ((rim > 0.0 ? sum * (u0 * u0 + u1 * u1) : sum) - 1.0));
}

// p = 縮小の画素の座標、own = この画素の半径 (この層に無ければ 0)。奥の層は形を裏返して集める (理由は core の gather)
Gathered gather(Texture2D<float4> colors, Texture2D<float4> datas, float2 p, float reach, float own, bool near_layer) {
    Gathered g = (Gathered)0;
    int rings = clamp((int)ceil(reach), 2, max_rings);
    [loop] for (int ring = 1; ring <= rings; ++ring) {
        float t0 = (float)(ring - 1) / (float)rings, t1 = (float)ring / (float)rings;
        float inner = t0 * sqrt(t0) * reach, outer = t1 * sqrt(t1) * reach;
        float inner2 = inner * inner, outer2 = outer * outer;
        float d = sqrt(0.5 * (inner2 + outer2)) * (near_layer ? 1.0 : -1.0);
        int points = 4 * ring;
        int first = 2 * ring * (ring - 1);
        float level = log2(max(outer - inner, 1.0));
        [loop] for (int j = 0; j < points; ++j) {
            float3 k = kernel[first + j].xyz;
            float2 uv = mirror(p + k.xy * d) / layer_size;
            float4 data = datas.SampleLevel(linear_clamp, uv, level);
            float radius = layer_radius(data);
            if (radius <= 0.0) continue;
            float margin = 0.2 * max(own, 1.0);
            float front = near_layer ? (own > 0.0 ? saturate((radius - own) / margin - 0.5) : 1.0)
                                     : saturate((own - radius) / margin - 0.5);
            float area = k.z / (float)points;
            float wf = front * disc_weight(radius, inner2, outer2) * area;
            // 自分より奥の物は、自分のぼけの円盤を通してだけ見える (奥の層は半径が大きい物、手前の層は半径が小さい物が奥)
            float wo = (1.0 - front) * disc_weight(near_layer ? max(radius, own) : min(radius, own), inner2, outer2) * area;
            if (near_layer && own > 0.0) g.blocked += data.x * front * disc_weight(own, inner2, outer2) * area;
            float4 color = colors.SampleLevel(linear_clamp, uv, level);
            // 縁を通して見える奥の物は、その物の半径でぼけた色 (粗い段) で見る
            float coarse = near_layer ? 0.0 : log2(max((radius - own) * 0.5, 1.0));
            if (coarse > level) {
                float4 beyond = datas.SampleLevel(linear_clamp, uv, coarse);
                // 自分と同じ近さの物の光が粗い段に入っていたら使わない (光の円の真ん中が明るくなる)
                float behind = saturate((layer_radius(beyond) - own) / (radius - own) * 2.0 - 1.0);
                if (beyond.x > EPSILON) color = lerp(color, colors.SampleLevel(linear_clamp, uv, coarse) * (data.x / beyond.x), behind);
            }
            g.front += color * wf;
            g.front_cover += data.x * wf;
            g.own += color * wo;
            g.own_cover += data.x * wo;
            float wb = near_layer ? 0.0 : wo * saturate((radius - own) / margin - 0.5);
            g.behind += color * wb;
            g.behind_cover += data.x * wb;
        }
    }
    return g;
}

// 強い光が広がった所は、不透明度を明るさまで上げる (何もない所の上で光が消えないように)
float4 light_alpha(float4 c) { return float4(c.rgb, max(c.a, min(max(c.r, max(c.g, c.b)), max_alpha))); }

// ---- 奥のぼけ ----
struct Far {
    float4 blur : SV_Target0;
    float4 rest : SV_Target1;
    float2 rest_weight : SV_Target2;
};

Far psdoffar(float4 pos : SV_Position) {
    int3 texel = int3(pos.xy, 0);
    float own = 0.0;
    [loop] for (int l = 0; l < 3 && own <= 0.0; ++l) {
        own = layer_radius(far_data.SampleLevel(linear_clamp, pos.xy / layer_size, (float)l));
    }
    float4 result = 0.0;
    if (own > 0.0) {
        // 円盤の中に色が全く無ければ集めない (何もない所は多い)
        float level = log2(max(own, 1.0));
        float any_color = 0.0;
        [loop] for (int k = 0; k < 9; ++k) {
            float2 o = float2((float)(k % 3) - 1.0, (float)(k / 3) - 1.0) * own;
            any_color += far_color.SampleLevel(linear_clamp, mirror(pos.xy + o) / layer_size, level).a;
        }
        if (any_color > 0.0) {
            Gathered g = gather(far_color, far_data, pos.xy, own, own, false);
            float fc = min(g.front_cover, 1.0);
            if (g.own_cover > EPSILON) {
                // 隠れていて分からない所は、見えている一番奥の物と同じとみなす (理由は core)
                float4 fill = (g.own * HIDDEN_SAME + g.behind * (1.0 - HIDDEN_SAME)) /
                              (g.behind_cover + HIDDEN_SAME * (g.own_cover - g.behind_cover));
                float seen = min(g.own_cover, 1.0);
                result = g.front * (fc / max(g.front_cover, EPSILON)) + (g.own * (seen / g.own_cover) + fill * (1.0 - seen)) * (1.0 - fc);
            } else if (g.front_cover > EPSILON) {
                result = g.front / g.front_cover;
            }
        }
    }
    result = light_alpha(result);
    float far_share = far_data.Load(texel).x;
    float near_share = near_data.Load(texel).x;
    // 隠れた所を埋める絵: 奥にある物の方がありそうなので、ピントの合った所は軽く数える
    float focus_share = max(1.0 - far_share - near_share, 0.0);
    Far o;
    o.blur = result;
    o.rest = focus_tex.Load(texel) * FOCUS_FILL + result * far_share;
    o.rest_weight = float2(focus_share * FOCUS_FILL + far_share, 1.0 - near_share);
    return o;
}

// ---- 手前のぼけ ----
float psdoftile(float4 pos : SV_Position) : SV_Target {
    int2 base = int2(pos.xy) * TILE;
    float m = 0.0;
    [loop] for (int j = 0; j < TILE; ++j) {
        [loop] for (int i = 0; i < TILE; ++i) {
            m = max(m, layer_radius(near_data.Load(int3(base + int2(i, j), 0))));
        }
    }
    return m;
}

float psdofspread(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    float m = 0.0;
    [loop] for (int d = -span; d <= span; ++d) {
        float r = tile_tex.Load(int3(p + int2(dir) * d, 0));  // 外は 0
        if (r > 0.0 && r + 1.0 >= (float)((abs(d) - 1) * TILE)) m = max(m, r);
    }
    return m;
}

struct Near {
    float4 color : SV_Target0;
    float cover : SV_Target1;
};

Near psdofnear(float4 pos : SV_Position) {
    int2 p = int2(pos.xy);
    Near o = (Near)0;
    // 元の大きさで双線形に読むので、縮小した大きさの 1 画素外まで作る (作らないと、画像の右端・下端で手前のぼけが薄くなる)
    int2 last = int2(ceil(small_size)) - 1;
    if (any(p > last + 1)) return o;
    float reach = tile_tex.Load(int3(min(p, last) / TILE, 0));
    if (reach <= 0.0) return o;
    Gathered g = gather(near_color, near_data, pos.xy, reach, layer_radius(near_data.Load(int3(p, 0))), true);
    // 手前の物に隠れて見えない分は、見えている所と同じとみなす (引き伸ばす)
    float fs = 1.0 / max(g.front_cover, 1.0);
    float os = 1.0 / max(max(g.own_cover, 1.0 - g.blocked), EPSILON);
    float open = 1.0 - g.front_cover * fs;
    o.color = light_alpha(g.front * fs + g.own * (os * open));
    o.cover = g.front_cover * fs + g.own_cover * os * open;
    return o;
}

// ---- 重ねる ----
float4 psdofapply(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    float4 base = load_image(p);
    float r = radius_of(load_depth(p));
    float t = blur_weight(abs(r));
    float2 uv = pos.xy / (layer_size * (float)factor);
    float cover = near_cover.SampleLevel(linear_clamp, uv, 0);
    // 手前の物が自分の所を覆い切れず、裏が見えている割合 (理由は core)
    float bare = r < 0.0 ? saturate((t - cover) / max(1.0 - cover, EPSILON)) : 0.0;
    if (t > 0.0 && r > 0.0) {
        base = lerp(base, far_blur.SampleLevel(linear_clamp, uv, 0), t);
    } else if (bare > 0.0) {
        // 手前のぼけた物の裏: 細かい段から順に、見つかった分だけ重ねる
        float4 fill = 0.0;
        float have = 0.0;
        [loop] for (int l = 0; l < MIPS && have < 0.99; ++l) {
            float2 w = rest_weight.SampleLevel(linear_clamp, uv, (float)l);
            if (w.x <= EPSILON) continue;
            float add = w.y * (1.0 - have);
            fill += rest_color.SampleLevel(linear_clamp, uv, (float)l) * (add / w.x);
            have += add;
        }
        if (have > EPSILON) fill /= have;
        base = lerp(base, fill, bare);
    }
    float4 o = near_blur.SampleLevel(linear_clamp, uv, 0) + base * (1.0 - cover);
    return float4(o.rgb, min(o.a, max_alpha));
}

// ---- 高品質 (M2-25d): 何十枚もの平均 ----
float4 psdofadd(float4 pos : SV_Position) : SV_Target { return load_image(int2(pos.xy)); }
float4 psdofmean(float4 pos : SV_Position) : SV_Target {
    float4 c = load_image(int2(pos.xy));
    return float4(c.rgb, min(c.a, 1.0));
}
