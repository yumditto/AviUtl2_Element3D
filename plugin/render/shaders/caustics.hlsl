// クリスタルを通ったライトの光 (M2-37。docs/m2-crystal.md)。scene.hlsl の CAUSTICS の版だけが #include する
//   csphotons : ライトから格子に並べた光の束を飛ばし、クリスタルの中をたどって、ガラスでない面に落ちた所を点の並び (photon_splats) に書く
//   vssplat / pssplat : その点を、ライトから見た絵 (scene.hlsl の caustic_map) に足す
// くじは使わない (粒が出ない)。束は隣の束との差を一緒に運び、落ちた所でその大きさ・形の山として描く。
//
// 式は core の caustics.cpp を写したもの。変えるときは両方をそろえる。

cbuffer Photons : register(b7) {
    // 絵の点 (x, y) (−1〜1、上が +) を通る光 (core の CausticFrame)
    float3 photon_origin; uint photon_ortho;
    float3 photon_dir;    uint photon_light;    // ライトの番号
    float3 photon_right;  uint photon_rays;     // 束 1 つが面に当たる回数の上限
    float3 photon_up;     float photon_least;   // これより弱い枝はたどらない
    row_major float4x4 photon_view_proj;
    float2 photon_lo; float2 photon_cell;       // 束を飛ばす範囲の始まりと、升の大きさ (絵の座標)
    uint2 photon_grid; uint photon_first; uint photon_count;  // 格子の数、今回飛ばす束の始まりと数
    float photon_size; uint photon_slice; uint photon_room; float photon_radius;  // 絵の縦横 (px)、絵の番号、点の並びに入る数、光る所の半径
    float photon_near; float photon_far; float photon_texel; uint photon_floors;   // 絵の奥行きの範囲、1 px の幅 (ortho でなければ奥行き 1 あたり)、影だけの物があるか
};

struct PhotonSplat {
    float2 center;  // 絵の画素の座標
    float3 axes;    // 広がり (下三角の行列の xx, yx, yy)
    float3 color;
    float2 fan;     // 分散で分かれる向き (px)。0 なら分けない
    float2 pad;
};
static const float SPLAT_REACH = 1.761;  // core の kSplatReach
static const float SPLAT_LEAST = 1.35;   // core の kSplatLeast
static const float SPLAT_MOST = 48.0;    // core の kSplatMost
static const float SPLAT_FADE = 0.1;     // core の kFadeEdge
#define SPLAT_TAPS 6u                    // core の kSplatTaps
static const float SPLAT_FAN_GAP = 9.0 / 36.0 * 10.0 / 12.0;  // core の kFanGap
static const float PHOTON_BEND = 0.5;    // core の kBendMost
#define PHOTON_STACK 3                   // core の kStack

struct Photon {
    float3 p, d;
    float3x3 dp, dd;  // 行ごとに、格子の横・縦の隣との差、屈折率のずれ 1 あたりの差
    float width, spread;
    float3 weight;
    float4 medium;  // 今通っているガラスの色と、距離で染まるか
    float disp;
};

float3x3 outer(float3 a, float3 b) { return float3x3(a.x * b, a.y * b, a.z * b); }

void photon_travel(inout Photon b, float t, float3 face_n) {
    b.p += b.d * t;
    b.width += b.spread * t;
    float facing = dot(b.d, face_n);
    if (abs(facing) < 0.02) facing = facing < 0.0 ? -0.02 : 0.02;
    float3x3 q = b.dp + b.dd * t;
    b.dp = q - outer(mul(q, face_n) / facing, b.d);
}

// 三角形の上で場所がずれたときの、なめらかな法線の変わり方 (core の photon_bend)
float3x3 photon_bend(float3x3 dp, RayHit hit, float side) {
    RayInstance inst = ray_instances[hit.instance];
    RayTriangle tri = ray_triangles[hit.tri];
    RayCorners c = ray_corners[hit.tri];
    float3x3 m = float3x3(inst.to_object[0].xyz, inst.to_object[1].xyz, inst.to_object[2].xyz);
    float3 a = ray_unpack_normal(c.normal.x), n1 = ray_unpack_normal(c.normal.y) - a, n2 = ray_unpack_normal(c.normal.z) - a;
    float3 n = mul(a + n1 * hit.u + n2 * hit.v, m);
    float len = max(length(n), 1e-12);
    n /= len;
    float3 face = cross(tri.e1, tri.e2);
    float area = max(dot(face, face), 1e-20);
    float3x3 q = mul(dp, transpose(m));
    float3x3 turned = mul(outer(mul(q, cross(tri.e2, face)) / area, n1) + outer(mul(q, cross(face, tri.e1)) / area, n2), m);
    turned = (turned - outer(mul(turned, n), n)) * (side / len);
    float3 size = float3(length(turned[0]), length(turned[1]), length(turned[2]));
    size = PHOTON_BEND / max(size, PHOTON_BEND);
    return float3x3(turned[0] * size.x, turned[1] * size.y, turned[2] * size.z);
}

float3 photon_side(float3 d, float3 side) {
    float below = dot(d, side);
    return below <= 0.0 ? normalize(d - side * (2.0 * below - 1e-3)) : d;
}

float2 photon_moved(float3 v, float2 at, float w) {  // 場所の差 → 絵の画素の差
    float4 q = mul(photon_view_proj, float4(v, 0.0));
    return float2(q.x - at.x * q.w, at.y * q.w - q.y) * (0.5 * photon_size / w);
}

// ライトがその向き (ライトから外へ) に出す光の割合 (スポットの円錐・配光・エリアの前だけ)
float photon_aim(Light l, float3 d) {
    float k = 1.0;
    if (l.type == 2u) {
        float c = dot(l.forward, d);
        k = l.cos_inner > l.cos_outer ? smoothstep(l.cos_outer, l.cos_inner, c) : (c >= l.cos_outer ? 1.0 : 0.0);
    }
    if (l.type == 3u) k = dot(l.forward, d) > 0.0 ? 1.0 : 0.0;
    [branch] if ((l.flags >> 16) != 0u) k *= light_profile(l, d);
    return k;
}

// 奥行きの絵の値 (0〜1) → 視点の奥行き
float photon_depth(float z) {
    return photon_ortho != 0u ? photon_near + z * (photon_far - photon_near) : photon_far * photon_near / max(photon_far - z * (photon_far - photon_near), 1e-6);
}

// 「影だけ」の物に当たる所 (core の meet_depth)。光線で調べる形に入っていないので、ライトから見た奥行きの絵で探す。無ければ負
#define PHOTON_MEET 6  // core の kMeetSteps
float photon_floor_depth(float2 at) {  // 絵の座標 → 面の奥行き (4 画素を線形補間)。何も無ければ 1e30
    float2 px = float2(0.5 + 0.5 * at.x, 0.5 - 0.5 * at.y) * photon_size;
    float4 z = caustic_depth.GatherRed(shadow_point, float3(px / photon_size, float(photon_slice)));
    if (max(max(z.x, z.y), max(z.z, z.w)) >= 1.0) return 1e30;
    float2 k = frac(px - 0.5);
    return photon_depth(lerp(lerp(z.w, z.z, k.x), lerp(z.x, z.y, k.x), k.y));
}
float photon_over(float3 p, out float tolerance) {
    float4 c = mul(photon_view_proj, float4(p, 1.0));
    float2 at = c.xy / c.w;
    tolerance = 0.0;
    if (c.w <= 1e-4 || abs(at.x) > 1.0 || abs(at.y) > 1.0) return 1e30;
    float z = photon_ortho != 0u ? photon_near + c.z * (photon_far - photon_near) : c.w;
    tolerance = z * 2e-4 + 0.05;
    return z - photon_floor_depth(at);
}
float photon_floor(float3 p, float3 d) {
    float forward = dot(d, photon_dir), tolerance, t0 = 0.0, f0 = photon_over(p, tolerance);
    if (forward < 0.05 || f0 >= 0.0 || f0 < -1e29) return -1.0;
    float t1 = -f0 / forward;
    [loop] for (uint i = 0u; i < PHOTON_MEET; ++i) {
        float f1 = photon_over(p + d * t1, tolerance);
        if (abs(f1) > 1e29) return -1.0;
        if (abs(f1) < tolerance) return t1;
        float slope = (f1 - f0) / (t1 - t0);
        if (!(slope > 1e-4)) return -1.0;
        t0 = t1;
        f0 = f1;
        t1 = max(t1 - f1 / slope, 0.0);
        if (t1 == t0) return -1.0;
    }
    return -1.0;
}
float3 photon_place(float2 at) {  // 絵の座標 → 奥行きの絵に写る面の上の点
    float z = photon_floor_depth(at);
    if (photon_ortho != 0u) return photon_origin + photon_right * at.x + photon_up * at.y + photon_dir * (z - photon_near);
    return photon_origin + (photon_dir + photon_right * at.x + photon_up * at.y) * z;
}
float3 photon_floor_normal(float3 p) {
    float4 c = mul(photon_view_proj, float4(p, 1.0));
    float2 at = c.xy / c.w, side = float2(4.0 / photon_size, 0.0);
    return normalize(cross(photon_place(at + side.xy) - photon_place(at - side.xy), photon_place(at + side.yx) - photon_place(at - side.yx)));
}

// 落ちた束を点にする (core の caustic_splat)。ライトから見て初めのふつうの面でなければ (物の陰など) 描かない
bool photon_splat(Photon b, float2 from, out PhotonSplat s) {
    s = (PhotonSplat)0;
    float4 c = mul(photon_view_proj, float4(b.p, 1.0));
    if (c.w <= 1e-4) return false;
    float2 at = c.xy / c.w;
    float inside = saturate((1.0 - max(abs(at.x), abs(at.y))) / SPLAT_FADE);
    if (inside <= 0.0) return false;
    s.center = float2(1.0 + at.x, 1.0 - at.y) * (0.5 * photon_size);
    // 傾いた面でも、同じ面の中で比べて外れないだけの余裕を見る
    float2 a = photon_moved(b.dp[0], at, c.w), e = photon_moved(b.dp[1], at, c.w);
    float here = photon_ortho != 0u ? photon_near + c.z * (photon_far - photon_near) : c.w;
    float4 seen = caustic_depth.GatherRed(shadow_point, float3(s.center / photon_size, float(photon_slice)));
    float farthest = max(max(seen.x, seen.y), max(seen.z, seen.w));
    float there = photon_depth(farthest);
    if (here > there + photon_texel * (photon_ortho != 0u ? 1.0 : c.w) * 12.0 + here * 1e-4) return false;
    s.fan = b.disp > 0.0 ? photon_moved(b.dp[2], at, c.w) : float2(0.0, 0.0);
    s.fan *= SPLAT_MOST / max(length(s.fan), SPLAT_MOST);
    float r = SPLAT_REACH * SPLAT_REACH, least = SPLAT_LEAST * SPLAT_LEAST;
    float2 blur = b.width * 0.5 * photon_size / (float2(length(photon_right), length(photon_up)) * c.w);
    float2 square = (a * a + e * e) * r + 2.5 * blur * blur + least + s.fan * s.fan * SPLAT_FAN_GAP;
    float xy = (a.x * a.y + e.x * e.y) * r + s.fan.x * s.fan.y * SPLAT_FAN_GAP;
    if (!(square.x + square.y + abs(xy) < 1e30)) return false;
    float shrink = min(SPLAT_MOST * SPLAT_MOST / max(square.x, square.y), 1.0);
    s.axes.x = sqrt(square.x * shrink);
    s.axes.y = xy * shrink / s.axes.x;
    s.axes.z = sqrt(max(square.y * shrink - s.axes.y * s.axes.y, least * 0.25));
    float amount = photon_cell.x * photon_cell.y * 0.25 * photon_size * photon_size * inside;
    Light l = lights[photon_light];
    if (photon_ortho == 0u) {
        float3 out_d = photon_dir + photon_right * from.x + photon_up * from.y, in_d = photon_dir + photon_right * at.x + photon_up * at.y;
        float k = length(in_d) / length(out_d);
        amount *= k * k * k;
        // 面を照らすときに掛かるライトの割合は、落ちた所への向きのもの。出た向きの割合に直す
        amount *= min(photon_aim(l, normalize(out_d)) / max(photon_aim(l, normalize(in_d)), 0.02), 8.0);
    }
    s.color = b.weight * (amount * 4.0 / (PI * s.axes.x * s.axes.z));
    return ray_peak(s.color) > 1e-6;
}

#ifdef PHOTONS
RWStructuredBuffer<PhotonSplat> photon_splats : register(u0);
RWByteAddressBuffer photon_args : register(u1);  // DrawInstancedIndirect の引数 (頂点の数, 1, 0, 0)

[numthreads(64, 1, 1)]
void csphotons(uint3 id : SV_DispatchThreadID) {
    if (id.x >= photon_count) return;
    uint index = photon_first + id.x;
    float2 at = photon_lo + photon_cell * (float2(index % photon_grid.x, index / photon_grid.x) + 0.5);
    Photon b = (Photon)0;
    b.weight = float3(1.0, 1.0, 1.0);
    float3 across = photon_right * photon_cell.x, along = photon_up * photon_cell.y;
    if (photon_ortho != 0u) {
        b.p = photon_origin + photon_right * at.x + photon_up * at.y;
        b.d = photon_dir;
        b.dp = float3x3(across, along, float3(0.0, 0.0, 0.0));
    } else {
        float3 d = photon_dir + photon_right * at.x + photon_up * at.y;
        float len = length(d);
        b.p = photon_origin;
        b.d = d / len;
        b.dd = float3x3((across - b.d * dot(b.d, across)) / len, (along - b.d * dot(b.d, along)) / len, float3(0.0, 0.0, 0.0));
    }
    Photon stack[PHOTON_STACK];
    uint sp = 0u;
    bool passed = false, alive = true;
    float start = 0.0;
    [loop] for (uint step_no = 0u; step_no < photon_rays * 2u; ++step_no) {
        if (!alive) {
            if (sp == 0u) break;
            --sp;
            b = stack[sp];
            alive = true;
        }
        RayHit hit = trace_ray(b.p, b.d, start, RAY_FAR, false);
        bool none = hit.instance == RAY_NONE, land = false, glass = false;
        float t = none ? RAY_FAR : hit.t;
        float offset = 1e-5 * (length(b.p) + (none ? 0.0 : t)) + 1e-3;
        float3 land_n = float3(0.0, 1.0, 0.0);
        RaySurface s = (RaySurface)0;
        [branch] if (photon_floors != 0u && passed && start == 0.0) {
            // 影だけの物に当たるなら、そこへ落としてから、後ろへも通す
            float met = photon_floor(b.p, b.d);
            if (met > 0.0 && met < t - offset * 2.0 - photon_texel * 2.0) {
                land = true;
                t = met;
                land_n = photon_floor_normal(b.p + b.d * met);
            }
        }
        [branch] if (land) {
            start = t + offset;
        } else {
            if (none) {
                alive = false;
                start = 0.0;
                continue;
            }
            s = ray_surface(hit, b.p, b.d);
            if (s.m.opacity <= 0.002) {  // 消えている文字は通り抜ける
                start = t + offset;
                continue;
            }
            bool casts = (s.flags & RAY_CASTS_SHADOW) != 0u, clear = s.m.transmission > 0.0 && s.m.metallic < 1.0;
            glass = casts && clear;
            if (!glass) {
                // 影を落とさないガラスは無いものとする。影を落とさないふつうの物は、光を受けて、後ろへも通す
                land = !clear && passed;
                land_n = s.ng;
                alive = !casts;
                start = casts ? 0.0 : t + offset;
            }
        }
        [branch] if (land) {
            Photon landed = b;
            photon_travel(landed, t, land_n);
            if (b.medium.a > 0.0) landed.weight *= pow(max(b.medium.rgb, 1e-6), t / ABSORPTION_DISTANCE);
            PhotonSplat splat;
            if (photon_splat(landed, at, splat)) {
                uint slot;
                photon_args.InterlockedAdd(0u, 6u, slot);
                slot /= 6u;
                if (slot < photon_room) photon_splats[slot] = splat;
            }
        }
        if (!glass) continue;
        float metal = saturate(s.m.metallic);
        start = 0.0;
        float out_side = dot(b.d, s.ng);
        bool back = passed && out_side > 0.0;
        float side = out_side > 0.0 ? -1.0 : 1.0;
        float3 ng = s.ng * side, n = s.n * side;
        float facing = -dot(n, b.d);
        if (facing < 0.02) n = normalize(n - b.d * (0.02 - facing));
        if (!passed) b.spread = photon_ortho != 0u ? photon_radius : photon_radius / max(hit.t, 1.0);
        float width = b.width;
        photon_travel(b, hit.t, ng);
        if (!passed) b.width = width;  // ライトからここまでは広がらない
        if (b.medium.a > 0.0) b.weight *= pow(max(b.medium.rgb, 1e-6), hit.t / ABSORPTION_DISTANCE);
        float3x3 dn = photon_bend(b.dp, hit, side);
        // 消えかけのガラスは、曲げ方と色を薄くする (crystal.hlsl と同じ)
        float3 tint = lerp(float3(1.0, 1.0, 1.0), saturate(s.m.base_color), s.m.opacity);
        float bent = saturate(s.m.refraction) * s.m.opacity, rough = saturate(s.m.roughness);
        float disp = clamp(s.m.dispersion, 0.0, 0.5) * bent;
        float ior = max(1.0 + (clamp(s.m.ior, 1.0, 4.0) - 1.0) * bent, 1.0);

        // 境目 (core の photon_reflect・photon_refract)
        float eta = back ? ior : 1.0 / ior, turn = back ? disp : -disp / (ior * ior);
        float cos_i = saturate(-dot(b.d, n)), cos_t;
        float f = ray_fresnel(cos_i, eta, cos_t);
        float3 slope = mul(b.dd, n) + mul(dn, b.d);
        Photon through = b, bounced = b;
        through.d = photon_side(ray_refract(b.d, n, eta, cos_i, cos_t), -ng);
        through.p = b.p - ng * offset;
        float3 de = float3(0.0, 0.0, turn), dci = -slope;
        float3 dct = -(eta * de * (1.0 - cos_i * cos_i) - eta * eta * cos_i * dci) / max(cos_t, 0.05);
        through.dd = outer(de, b.d) + b.dd * eta + dn * (eta * cos_i - cos_t) + outer(de * cos_i + eta * dci - dct, n);
        through.spread = b.spread * eta + abs(eta * cos_i - cos_t) * rough * rough;
        through.weight = b.weight * (1.0 - f);
        through.medium = float4(1.0, 1.0, 1.0, 0.0);
        through.disp = max(b.disp, disp);
        if (!back) {
            through.weight *= lerp(1.0, saturate(s.m.transmission) * (1.0 - metal), s.m.opacity);
            if (s.m.thickness > 0.0) through.medium = float4(tint, 1.0);
            else through.weight *= tint;
        }
        bounced.d = photon_side(reflect(b.d, n), ng);
        bounced.p = b.p + ng * offset;
        bounced.dd = b.dd - (dn * dot(b.d, n) + outer(slope, n)) * 2.0;
        bounced.spread = b.spread + 2.0 * rough * rough;
        bounced.weight = b.weight * f;
        passed = true;
        bool leave = ray_peak(through.weight) >= ray_peak(bounced.weight);
        float other = leave ? ray_peak(bounced.weight) : ray_peak(through.weight);
        if (other > photon_least && sp < PHOTON_STACK) {
            if (leave) stack[sp] = bounced;
            else stack[sp] = through;
            ++sp;
        }
        if (leave) b = through;
        else b = bounced;
        alive = ray_peak(b.weight) > photon_least * 0.5;
    }
}
#endif

// ---- 点を描く ----
StructuredBuffer<PhotonSplat> photon_points : register(t24);

struct SplatOut {
    float4 pos : SV_Position;
    float2 q : TEXCOORD0;  // 山の座標 (長さ 1 で 0 になる)
    nointerpolation float3 color : COLOR;
    nointerpolation float2 fan : TEXCOORD1;  // 山の座標での fan
};

float2 splat_local(float3 axes, float2 v) {
    float x = v.x / axes.x;
    return float2(x, (v.y - axes.y * x) / axes.z);
}

SplatOut vssplat(uint id : SV_VertexID) {
    static const float2 corner[6] = {float2(-1, -1), float2(1, -1), float2(-1, 1), float2(-1, 1), float2(1, -1), float2(1, 1)};
    PhotonSplat s = photon_points[id / 6u];
    SplatOut o;
    o.color = s.color;
    o.pos = float4(2.0, 2.0, 0.5, 1.0);
    o.q = o.fan = float2(0.0, 0.0);
    if (s.axes.x <= 0.0 || id / 6u >= photon_room) return o;  // 並びに入りきらなかった分
    o.fan = splat_local(s.axes, s.fan);
    o.q = corner[id % 6u] * (1.0 + 1.25 * abs(o.fan));
    float2 px = s.center + float2(s.axes.x * o.q.x, s.axes.y * o.q.x + s.axes.z * o.q.y);
    o.pos.xy = float2(px.x, photon_size - px.y) * (2.0 / photon_size) - 1.0;
    return o;
}

float4 pssplat(SplatOut i) : SV_Target {
    if (all(i.fan == 0.0)) {
        float k = saturate(1.0 - dot(i.q, i.q));
        return float4(i.color * (k * k * k), 0.0);
    }
    float3 sum = float3(0.0, 0.0, 0.0);
    [loop] for (uint t = 0u; t < SPLAT_TAPS; ++t) {
        float at = (float(t) + 0.5) / float(SPLAT_TAPS);
        float2 q = i.q - i.fan * ((at - 0.5) * 3.0);
        float k = saturate(1.0 - dot(q, q));
        sum += max(1.0 - abs(at - float3(1.0 / 6.0, 0.5, 5.0 / 6.0)) * 3.0, 0.0) / float3(1.75, 2.0, 1.75) * (k * k * k);
    }
    return float4(i.color * sum, 0.0);
}
