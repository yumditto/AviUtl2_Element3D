// レイトレーシング (M2-34。docs/m2-raytracing.md)。scene.hlsl の RAYS の版だけが #include する
//   psrays  : 物を描き、最初に見える面の位置・向き・「どの向きの光をどれだけ返すか」を 8 枚の絵に書く (陰影は psmain と同じ)
//   csraylist・csraytrace : その面へ周りから来る光を、光線で追って集める
//   psraymix : 集めた光と、見えている面の光を足す (全画面三角形 1 枚。結果は乗算済みα・露出済み)
// 同じ絵を何十回も描いて平均する。1 回 (ray_index) ごとに、画素の中の位置・はね返る向き・波長を変える。
//
// 木をたどる手順 (trace_ray) は core の bvh.cpp、くじ・向きの決め方・ガラスの境目の式は core の ray_sampling.cpp を
// 写したもの。変えるときは両方をそろえる。
cbuffer Rays : register(b6) {
    uint ray_index;    // 何回目か (0〜)
    uint ray_mask;     // core の ray_index_mask(回数)
    float ray_share;   // 1 ÷ 回数
    float ray_shift;   // この回の波長の屈折率のずれ (core の ray_spectrum)
    float3 ray_weight; // その波長の色の重み
    float ray_backdrop;       // 背景に敷く環境の不透明度 (0 = 敷かない)
    float ray_backdrop_gain;  // その明るさ
    uint3 ray_pad;
};

struct RayNode {
    float3 lo0; uint link0;
    float3 hi0; uint link1;
    float3 lo1; uint pad0;
    float3 hi1; uint pad1;
};
struct RayTriangle {
    float3 v0; uint face;
    float3 e1; uint letter;
    float3 e2; uint range;
};
struct RayCorners {
    uint3 normal;
    uint3 rest;
    uint2 box;
};
struct RayInstance {
    float4 to_object[3];
    uint node_base; uint triangle_base; uint material_base; uint flags;
};
StructuredBuffer<RayNode> ray_nodes : register(t14);
StructuredBuffer<RayTriangle> ray_triangles : register(t15);
StructuredBuffer<RayCorners> ray_corners : register(t16);
StructuredBuffer<RayInstance> ray_instances : register(t17);
// 物ごとに: 面の枠 36、底まで切った溝の底 5、文字ごとの質感 12、範囲ごとの質感 (renderer_raytrace.cpp の prepare_rays)
StructuredBuffer<Material> ray_materials : register(t18);
#define RAY_GROOVE_MATERIALS 36u
#define RAY_LETTER_MATERIALS 41u
#define RAY_RANGE_MATERIALS 53u

static const float RAY_FAR = 1e30;
#define RAY_NONE 0xffffffffu
#define RAY_CASTS_SHADOW 2u    // core の kRayCastsShadow
#define RAY_RECEIVES_SHADOW 4u  // core の kRayReceivesShadow
#define RAY_EFFECTS_SHIFT 8u    // core の kRayEffectsShift

// ---- くじ (core の ray_hash・ray_seed・ray_random) ----
uint ray_hash(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
uint ray_seed(uint seed, uint v) { return ray_hash(seed ^ (v + 0x9e3779b9u + (seed << 6) + (seed >> 2))); }
uint ray_scramble(uint x, uint seed) {
    x = reversebits(x);
    x += seed;
    x ^= x * 0x6c50b47cu;
    x ^= x * 0xb82f1e52u;
    x ^= x * 0xc7afe638u;
    x ^= x * 0x8d22f6e6u;
    return reversebits(x);
}
float2 ray_random(uint seed) {
    uint index = ray_scramble(ray_index, seed) & ray_mask;
    uint x = reversebits(index), y = 0u, v = 0x80000000u;
    [loop] for (uint i = index; i != 0u; i >>= 1) {
        if ((i & 1u) != 0u) y ^= v;
        v ^= v >> 1;
    }
    return float2(ray_scramble(x, ray_seed(seed, 1u)) >> 8, ray_scramble(y, ray_seed(seed, 2u)) >> 8) * (1.0 / 16777216.0);
}
uint ray_pixel_seed(float2 px) { return ray_hash(uint(px.x) | (uint(px.y) << 16)); }

// ---- 向き (core の ray_frame・sample_cosine・sample_ggx_normal・ggx_reflection_density) ----
void ray_frame(float3 n, out float3 t, out float3 b) {
    float s = n.z < 0.0 ? -1.0 : 1.0;
    float a = -1.0 / (s + n.z), c = n.x * n.y * a;
    t = float3(1.0 + s * n.x * n.x * a, s * c, -s * n.x);
    b = float3(c, s + n.y * n.y * a, -n.y);
}
float2 ray_disc(float2 u) {
    float s, c;
    sincos(2.0 * PI * u.y, s, c);
    return float2(c, s) * sqrt(u.x);
}
float3 ray_cosine(float3 n, float2 u) {
    float3 t, b;
    ray_frame(n, t, b);
    float2 q = ray_disc(u);
    return normalize(t * q.x + b * q.y + n * sqrt(max(1.0 - u.x, 0.0)));
}
static const float RAY_MIRROR = 1e-4;  // alpha がこれより小さければ、ぴったり鏡の向き
float ray_alpha(float rough) { return rough * rough; }
float3 ray_ggx_normal(float3 n, float3 v, float alpha, float2 u) {
    if (alpha < RAY_MIRROR) return n;
    float3 t, b;
    ray_frame(n, t, b);
    float3 l = normalize(float3(dot(v, t) * alpha, dot(v, b) * alpha, max(dot(v, n), 1e-4)));
    float s, c;
    sincos(2.0 * PI * u.x, s, c);
    float z = (1.0 - u.y) * (1.0 + l.z) - l.z;
    float r = sqrt(saturate(1.0 - z * z));
    float3 h = float3((r * c + l.x) * alpha, (r * s + l.y) * alpha, max(z + l.z, 1e-6));
    return normalize(t * h.x + b * h.y + n * h.z);
}
float ray_ggx_density(float n_dot_v, float n_dot_h, float alpha) {
    float a2 = max(alpha, RAY_MIRROR);
    a2 *= a2;
    float h2 = n_dot_h * n_dot_h, d = (1.0 - h2) + h2 * a2;
    return a2 / (PI * d * d) / (2.0 * (n_dot_v + sqrt(a2 + (1.0 - a2) * n_dot_v * n_dot_v)));
}

// ---- ガラスの境目 (core の fresnel_dielectric・refract_ray・ray_ior・glass_absorption) ----
float ray_fresnel(float cos_i, float eta, out float cos_t) {
    float k = 1.0 - eta * eta * (1.0 - cos_i * cos_i);
    cos_t = sqrt(max(k, 0.0));
    float s = (eta * cos_i - cos_t) / max(eta * cos_i + cos_t, 1e-6);
    float p = (cos_i - eta * cos_t) / max(cos_i + eta * cos_t, 1e-6);
    return k <= 0.0 ? 1.0 : 0.5 * (s * s + p * p);
}
float3 ray_refract(float3 d, float3 n, float eta, float cos_i, float cos_t) { return normalize(d * eta + n * (eta * cos_i - cos_t)); }
float ray_ior(Material m) {
    return max(1.0 + (clamp(m.ior, 1.0, 4.0) - 1.0) * saturate(m.refraction) + clamp(m.dispersion, 0.0, 0.5) * ray_shift * saturate(m.refraction), 1.0);
}

// ---- 光線 (core の trace_ray と同じ手順) ----
struct RayHit { float t; uint instance; uint tri; float u; float v; };

float3 ray_inverse(float3 d) {
    float3 a = float3(abs(d.x) < 1e-20 ? 1e-20 : d.x, abs(d.y) < 1e-20 ? 1e-20 : d.y, abs(d.z) < 1e-20 ? 1e-20 : d.z);
    return 1.0 / a;
}
#define RAY_STACK 52        // core の kMeshBvhDepth + kSceneBvhDepth + 2
#define RAY_LEAF 0x80000000u
#define RAY_LEAVE 0xffffffffu
#define RAY_END 0xfffffffeu

static uint ray_root = 0u;  // 木をたどり始める所 (0 = 全部の物、RAY_LEAF | 番号 = その物だけ、写しのある物 (散布) はその写しだけの木の根)

RayHit trace_ray(float3 origin, float3 direction, float t_min, float t_max, bool shadow) {
    uint stack[RAY_STACK];
    stack[0] = RAY_END;
    uint sp = 1u, link = ray_root;
    uint inside = RAY_NONE, node_base = 0u, triangle_base = 0u;
    RayHit best;
    best.t = t_max;
    best.instance = RAY_NONE;
    best.tri = 0u;
    best.u = best.v = 0.0;
    float3 o = origin, d = direction, inv = ray_inverse(direction);
    // 回数の上限は、数でない値などで終わらなくなったときに GPU を止めないため (ふつうは多くて 200 回ほど)
    [loop] for (uint guard = 0u; guard < 4096u && link != RAY_END; ++guard) {
        [branch] if ((link & RAY_LEAF) == 0u) {
            RayNode n = ray_nodes[node_base + link];
            float3 a0 = (n.lo0 - o) * inv, b0 = (n.hi0 - o) * inv, a1 = (n.lo1 - o) * inv, b1 = (n.hi1 - o) * inv;
            float3 n0 = min(a0, b0), f0 = max(a0, b0), n1 = min(a1, b1), f1 = max(a1, b1);
            float t0 = max(max(n0.x, n0.y), max(n0.z, t_min)), t1 = max(max(n1.x, n1.y), max(n1.z, t_min));
            bool h0 = t0 <= min(min(f0.x, f0.y), min(f0.z, best.t)), h1 = t1 <= min(min(f1.x, f1.y), min(f1.z, best.t));
            if (h0 && h1) {  // 近い方を先に
                bool first = t0 <= t1;
                link = first ? n.link0 : n.link1;
                stack[sp] = first ? n.link1 : n.link0;
                ++sp;
            } else if (h0 || h1) {
                link = h0 ? n.link0 : n.link1;
            } else {
                --sp;
                link = stack[sp];
            }
        } else if (link == RAY_LEAVE) {
            inside = RAY_NONE;
            node_base = 0u;
            o = origin;
            d = direction;
            inv = ray_inverse(d);
            --sp;
            link = stack[sp];
        } else if (inside == RAY_NONE) {
            // 物の木の葉 (物 1 つ): 形の座標へ移って、形の木をたどる
            RayInstance i = ray_instances[link & 0x0fffffffu];
            if (shadow && (i.flags & RAY_CASTS_SHADOW) == 0u) {
                --sp;
                link = stack[sp];
            } else {
                inside = link & 0x0fffffffu;
                o = float3(dot(i.to_object[0], float4(origin, 1.0)), dot(i.to_object[1], float4(origin, 1.0)), dot(i.to_object[2], float4(origin, 1.0)));
                d = float3(dot(i.to_object[0].xyz, direction), dot(i.to_object[1].xyz, direction), dot(i.to_object[2].xyz, direction));
                inv = ray_inverse(d);
                node_base = i.node_base;
                triangle_base = i.triangle_base;
                stack[sp] = RAY_LEAVE;
                ++sp;
                link = 0u;
            }
        } else {
            uint first = triangle_base + (link & 0x0fffffffu), count = ((link >> 28) & 7u) + 1u;
            [loop] for (uint k = 0u; k < count; ++k) {
                RayTriangle tri = ray_triangles[first + k];
                float3 p = cross(d, tri.e2);
                float r = 1.0 / dot(tri.e1, p);  // 平行なら無限大になり、下の比べ方で外れる
                float3 s = o - tri.v0;
                float u = dot(s, p) * r;
                float3 q = cross(s, tri.e1);
                float v = dot(d, q) * r;
                float t = dot(tri.e2, q) * r;
                if (u >= 0.0 && v >= 0.0 && u + v <= 1.0 && t > t_min && t < best.t) {
                    best.t = t;
                    best.instance = inside;
                    best.tri = first + k;
                    best.u = u;
                    best.v = v;
                }
            }
            --sp;
            link = shadow && best.instance != RAY_NONE ? RAY_END : stack[sp];
        }
    }
    return best;
}

// 面から光線を出すときに、自分に当たらないように離す距離 (位置の丸めより十分大きく、縁取りどうしのすき間 0.25 px より小さく)
float ray_offset(float3 p) { return 1e-5 * (length(p - eye_pos) + max(abs(p.x), max(abs(p.y), abs(p.z)))) + 1e-4; }

// ライトの光る所のどこか 1 点へ向かう光線
void ray_to_light(Light l, float3 p, float2 u, out float3 d, out float far_t) {
    float3 t, b, to = -l.forward;
    far_t = RAY_FAR;
    if (l.type == 3u) {
        float2 q = (l.flags & 1u) != 0u ? ray_disc(u) : u * 2.0 - 1.0;
        to = l.position + l.half_right * q.x + l.half_up * q.y - p;
    } else {
        if (l.type != 0u) to = l.position - p;
        float2 q = ray_disc(u) * l.source_radius;
        ray_frame(normalize(to), t, b);
        to += t * q.x + b * q.y;
    }
    float len = max(length(to), 1e-6);
    d = to / len;
    if (l.type != 0u) far_t = len * 0.9999;
}

#ifdef RAYS
// 見えている面 p にライトの光が届くか (psmain から呼ぶ)。面の本当の向きから見て裏にあるライトは、なめらかにした法線の分だけの
// わずかな光なので遮られないことにする (曲面の明暗の境目に、三角形の形の影が出ないように)
float ray_light_visibility(Light l, float3 p) {
    float3 d;
    float far_t;
    ray_to_light(l, p, ray_random(ray_seed(ray_pixel, 16u + uint(l.shadow_first))), d, far_t);
    [branch] if (dot(d, ray_ng) <= 0.0) return 1.0;
    return trace_ray(p + ray_ng * ray_offset(p), d, 0.0, far_t, true).instance == RAY_NONE ? 1.0 : 0.0;
}
float ray_lottery(uint use) { return ray_random(ray_seed(ray_pixel, use)).x; }
#endif

// ---- 見えている面を書く ----
float2 pack_oct(float3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    float2 fold = (1.0 - abs(n.yx)) * float2(n.x < 0.0 ? -1.0 : 1.0, n.y < 0.0 ? -1.0 : 1.0);
    return n.z < 0.0 ? fold : n.xy;
}
float3 unpack_oct(float2 p) {
    float3 n = float3(p, 1.0 - abs(p.x) - abs(p.y));
    float t = max(-n.z, 0.0);
    n.xy += float2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
    return normalize(n);
}

#ifdef RAYS
struct RayTargets {
    float4 color : SV_Target0;     // ライトの直接の光・発光 (露出済み) とα
    float4 position : SV_Target1;  // 位置、屈折率
    float4 normals : SV_Target2;   // 映り込む面の向き、面の本当の向き
    float4 reflected : SV_Target3; // 鏡の向きから来る光に掛ける色、粗さ
    float4 diffused : SV_Target4;  // まわりじゅうから来る光に掛ける色、中へ屈折するときの粗さ
    float4 through : SV_Target5;   // 中へ屈折する割合、後ろの透け、厚み、分散するか
    float4 tint : SV_Target6;      // ガラスの色
    float4 base : SV_Target7;      // 拡散する面の向き
};
RayTargets psrays(VSOut i) {
    ray_pixel = ray_pixel_seed(i.pos.xy);
    float3 ng = normalize(cross(ddy(i.wpos), ddx(i.wpos)));
    ray_ng = dot(ng, eye_pos - i.wpos) < 0.0 ? -ng : ng;
    ray_lobes = (RayLobes)0;
    RayTargets o;
    o.color = psmain(i);
    if ((item_flags & 2u) != 0u) ray_lobes = (RayLobes)0;  // 影だけの床は、受けた影の濃さ (α) だけを出す
    o.position = float4(i.wpos, ray_ior(ray_lobes.glass));
    o.normals = float4(pack_oct(ray_lobes.reflect_n), pack_oct(ray_ng));
    o.reflected = float4(ray_lobes.reflected, ray_lobes.reflect_rough);
    o.diffused = float4(ray_lobes.diffused, ray_lobes.rough);
    o.through = float4(ray_lobes.through, ray_lobes.glass.see_through, ray_lobes.glass.thickness, ray_lobes.glass.dispersion > 0.0 ? 1.0 : 0.0);
    o.tint = float4(saturate(ray_lobes.glass.base_color), 0.0);
    o.base = float4(pack_oct(ray_lobes.base_n), 0.0, 0.0);
    return o;
}

#endif

// ---- 光線の先の面 ----
struct RaySurface {
    float3 p;
    float3 n;   // なめらかにした法線 (外向き)
    float3 ng;  // 面の本当の向き (外向き)
    uint flags;
    Material m;
};

float3 ray_unpack_normal(uint bits) { return unpack_oct(float2(bits & 0xffffu, bits >> 16) / 65535.0 * 2.0 - 1.0); }
float2 ray_unpack_half2(uint bits) { return float2(f16tof32(bits & 0xffffu), f16tof32(bits >> 16)); }

RaySurface ray_surface(RayHit hit, float3 o, float3 d) {
    RayInstance inst = ray_instances[hit.instance];
    RayTriangle tri = ray_triangles[hit.tri];
    RayCorners c = ray_corners[hit.tri];
    float w = 1.0 - hit.u - hit.v;
    RaySurface s;
    s.p = o + d * hit.t;
    float3 ng = cross(tri.e2, tri.e1);  // 頂点は表から見て時計回り
    float3 n = ray_unpack_normal(c.normal.x) * w + ray_unpack_normal(c.normal.y) * hit.u + ray_unpack_normal(c.normal.z) * hit.v;
    s.ng = normalize(inst.to_object[0].xyz * ng.x + inst.to_object[1].xyz * ng.y + inst.to_object[2].xyz * ng.z);
    s.n = normalize(inst.to_object[0].xyz * n.x + inst.to_object[1].xyz * n.y + inst.to_object[2].xyz * n.z);
    s.flags = inst.flags;
#ifdef EFFECT_TABLE
    effect_set = inst.flags >> RAY_EFFECTS_SHIFT;  // 当たった文字の効果を使う (FX・LETTER_FX)
#endif
    // 質感。文字のグラデーション・発光・シャインまで (模様・虹色・ふつうの溝・画像の細かさは光線の先では省く)
    uint slot = mesh_material_slot(tri.face), at = slot, paint = slot;
    bool text = (inst.flags & 1u) != 0u, painted = text;
    uint lid = text ? letter_material_id(tri.face, tri.letter) : 0u;
    if (tri.range != 0u) at = RAY_RANGE_MATERIALS + tri.range - 1u;
    if (lid != 0u) {
        at = RAY_LETTER_MATERIALS + (lid - 1u) * 4u + (slot & 3u);
        painted = ((LETTER_FX.flags.x >> (lid - 1u)) & 1u) != 0u;
    }
    if ((tri.face & 0xffu) == 2u && ((tri.face >> 8) & 0xffu) == 1u) {  // 底まで切った溝の底・段の帯 (groove_inlay)
        uint layer = min(slot / 4u, 4u);
        bool inner = text && FX.groove_info[layer].w != 0u && slot >= 4u;
        if (inner) paint = slot - 4u;
        at = inner ? paint : RAY_GROOVE_MATERIALS + layer;
        painted = inner;
    }
    s.m = ray_materials[inst.material_base + at];
    [branch] if (painted) {
        float2 rest = ray_unpack_half2(c.rest.x) * w + ray_unpack_half2(c.rest.y) * hit.u + ray_unpack_half2(c.rest.z) * hit.v;
        apply_gradient(paint, float3(rest, 0.0), float4(ray_unpack_half2(c.box.x), ray_unpack_half2(c.box.y)), s.m);
    }
    if (text) {
        apply_text_glow(paint, s.m);
        float4 p = float4(s.p, 1.0);
        s.m.emission += shine_light(float3(dot(inst.to_object[0], p), dot(inst.to_object[1], p), dot(inst.to_object[2], p)), slot);
    }
    s.m.opacity *= face_alpha(tri.face);
    return s;
}

// 環境の光。spread = 光線 1 本が受け持つ立体角 (その分だけ縮めた絵を読む。core の environment_level)
float3 ray_environment(float3 d, float spread) {
    uint w, h, levels;
    env_mirror.GetDimensions(0u, w, h, levels);
    float texel = 2.0 * PI / float(w);
    float level = max(0.5 * log2(max(spread, 1e-12) / (texel * texel)), 0.0);
    return adjust_env(env_mirror.SampleLevel(env_sampler, env_uv(rotate_env(d)), level).rgb) * env_intensity;
}

float ray_peak(float3 c) { return max(c.r, max(c.g, c.b)); }

// 面に届くライトの光から 1 つを、強さに比例したくじで選ぶ (影の光線を 1 本で済ませるため)。戻り値 = 選んだ光 ÷ 選ばれる割合
float3 ray_pick_light(RaySurface s, float3 n, float3 v, float3 f0, float rough, float3 albedo, float u, out uint picked) {
    picked = RAY_NONE;
    float3 got = float3(0.0, 0.0, 0.0);
    float sum = 0.0;
    [loop] for (uint li = 0u; li < light_count; ++li) {
        float3 ld, ls;
        float spec_scale;
        float3 rad = sample_light(lights[li], s.p, n, v, rough, ld, ls, spec_scale);
        float3 c = rad * (albedo * saturate(dot(n, ld)) + ggx_highlight(n, v, ls, f0, rough) * spec_scale);
        float w = ray_peak(c);
        if (!(w > 0.0)) continue;
        sum += w;
        float share = w / sum;
        if (u < share) {
            picked = li;
            got = c / w;
            u /= share;
        } else {
            u = (u - share) / max(1.0 - share, 1e-6);
        }
    }
    return got * sum;
}

#ifdef RAYS
// ---- 光を集める (M2-36) ----
// 画素ごとに 2 本 (0 = 鏡の向き、1 = 拡散か屈折) の光線を追う。はね返るうちに終わる光線と続く光線が混ざるので、最後まで 1 度に追うと、
// GPU は続く光線を待って遊んでしまう。そこで少し進めるごとに、続きのある光線だけを詰め直す (renderer_raytrace.cpp の trace_rays)
//   csraylist  : 光線を出す画素を並べる
//   csraytrace : 並んだ光線を ray_steps 回ぶん進める。続きがあれば ray_paths に残して、次の並びに入れる
//   psraymix   : 2 本の光を足す
Texture2D<float4> ray_g_color : register(t4);
Texture2D<float4> ray_g_position : register(t5);
Texture2D<float4> ray_g_normals : register(t6);
Texture2D<float4> ray_g_reflected : register(t7);
Texture2D<float4> ray_g_diffused : register(t8);
Texture2D<float4> ray_g_through : register(t9);
Texture2D<float4> ray_g_tint : register(t10);
Texture2D<float4> ray_g_base : register(t11);
StructuredBuffer<uint> ray_list : register(t19);  // 初めは画素 (x | y << 14 | 何本目 << 28)、その後は ray_paths の番号
ByteAddressBuffer ray_list_size : register(t20);  // DispatchIndirect の引数 (0〜11 バイト目) と、並んだ数 (12〜)
// psraymix だけが読む。集めた光 (露出前) と、後ろが透けて見える割合
Texture2D<float4> ray_light0 : register(t5);
Texture2D<float4> ray_light1 : register(t6);

cbuffer RayRound : register(b7) {
    uint4 ray_tile;     // csraylist: 描く所の左上と大きさ (画素)
    uint ray_begin;     // csraytrace: 1 = 並びは画素 (見えている面から光線を出す)
    uint ray_steps;     // 何回ぶん進めるか
    uint ray_capacity;  // ray_paths に入る数
    uint ray_round_pad;
};

#define RAY_GROUP 64u    // renderer_raytrace.cpp の kRayGroup と同じ
#define RAY_REFLECT 0u  // 今の光線の出方: 鏡の向き
#define RAY_DIFFUSE 1u  // 拡散
#define RAY_GLASS 2u    // 屈折
#define RAY_BOUNCES 10u  // 面に当たる回数の上限 (その先は環境の光で済ませる)
#define RAY_STEPS 56u    // 1 本を追う回数 (影の光線も) の上限
static const float RAY_BLUR = 0.5;    // 拡散した先の映り込みの粗さの下限 (小さな明るい点が粒になるのを防ぐ)
static const float RAY_TAIL = 0.9;    // 光沢の裾を切る: 鏡の向きから遠くへ外れる 1 割のくじは使わない (まれに明るい物に当たって粒になる)
static const float RAY_KEEP = 25.0;   // 割合がこの逆数 (4%) を切った光線は、くじで打ち切る
static const float RAY_LIMIT = 12.0;  // 拡散した先の光 1 つの明るさの上限 (露出済み)

// 途中まで追った光線 1 本
struct RayWalk {
    float3 o, d;
    float3 weight;   // 先の光に掛ける色
    float3 total;    // 今までに集めた光
    float spread;    // 受け持つ立体角
    float blur;      // 今までの粗さ (映り込みの下限)
    float4 medium;   // 今通っているガラスの色と、距離で染まるか
    uint kind, bounce, seed;
    bool clear;      // 屈折だけで来た
    bool split;      // 波長を分けた (分散)
    bool alive;
    float see;       // 後ろ (AviUtl2 の下のレイヤー) が透けて見える割合
};

// 次の詰め直しまで置いておく形 (64 バイト)
struct RayPath {
    float3 o; uint pixel;
    float3 d; uint seed;
    float3 weight; float spread;
    uint total_rg, total_b_blur, medium_rg, medium_b_bits;
};
RWTexture2D<float4> ray_light0_out : register(u0);
RWTexture2D<float4> ray_light1_out : register(u1);
RWStructuredBuffer<uint> ray_next : register(u2);
RWByteAddressBuffer ray_next_size : register(u3);
RWStructuredBuffer<RayPath> ray_paths : register(u4);

uint ray_pack2(float a, float b) { return f32tof16(a) | (f32tof16(b) << 16); }

void ray_save(uint at, uint pixel, RayWalk w) {
    RayPath p;
    p.o = w.o;
    p.pixel = pixel;
    p.d = w.d;
    p.seed = w.seed;
    p.weight = w.weight;
    p.spread = w.spread;
    p.total_rg = ray_pack2(w.total.r, w.total.g);
    p.total_b_blur = ray_pack2(w.total.b, w.blur);
    p.medium_rg = ray_pack2(w.medium.r, w.medium.g);
    p.medium_b_bits = f32tof16(w.medium.b) | (w.kind << 16) | (w.bounce << 18) | (w.clear ? 1u << 22 : 0u) | (w.split ? 1u << 23 : 0u) |
                      (w.medium.a > 0.0 ? 1u << 24 : 0u);
    ray_paths[at] = p;
}
RayWalk ray_load(RayPath p) {
    RayWalk w;
    w.o = p.o;
    w.d = p.d;
    w.weight = p.weight;
    w.seed = p.seed;
    w.spread = p.spread;
    float2 total_b_blur = ray_unpack_half2(p.total_b_blur);
    w.total = float3(ray_unpack_half2(p.total_rg), total_b_blur.x);
    w.blur = total_b_blur.y;
    uint bits = p.medium_b_bits;
    w.medium = float4(ray_unpack_half2(p.medium_rg), f16tof32(bits & 0xffffu), float((bits >> 24) & 1u));
    w.kind = (bits >> 16) & 3u;
    w.bounce = (bits >> 18) & 15u;
    w.clear = ((bits >> 22) & 1u) != 0u;
    w.split = ((bits >> 23) & 1u) != 0u;
    w.alive = true;
    w.see = 0.0;
    return w;
}

// 見えている面から出る光線: path 0 = 鏡の向き、1 = 拡散か屈折 (返す割合に比例したくじ)
RayWalk ray_start(int3 at, uint path) {
    float4 g_position = ray_g_position.Load(at), g_normals = ray_g_normals.Load(at), g_reflected = ray_g_reflected.Load(at);
    float4 g_diffused = ray_g_diffused.Load(at), g_through = ray_g_through.Load(at);
    float3 view = normalize(eye_pos - g_position.xyz), face_n = unpack_oct(g_normals.zw);
    float first_offset = ray_offset(g_position.xyz);
    RayWalk w;
    w.seed = ray_seed(ray_pixel_seed(float2(at.xy)), 100u + path);
    float2 u = ray_random(w.seed);
    float wd = ray_peak(g_diffused.rgb), wt = g_through.x;
    bool glass = path == 1u && ray_random(ray_seed(w.seed, 7u)).x * (wd + wt) < wt;
    float rough = path == 0u ? g_reflected.a : g_diffused.a, alpha = ray_alpha(rough);
    float3 n = path == 0u ? unpack_oct(g_normals.xy) : unpack_oct(ray_g_base.Load(at).xy);
    float3 h = ray_ggx_normal(n, view, alpha, float2(u.x, u.y * RAY_TAIL));
    w.total = float3(0.0, 0.0, 0.0);
    w.bounce = 0u;
    w.blur = 0.0;
    w.spread = 0.0;
    w.medium = float4(1.0, 1.0, 1.0, 0.0);
    w.clear = glass;
    w.split = glass && g_through.w > 0.0;
    w.see = 0.0;
    if (glass) {
        float cos_i = saturate(dot(view, h)), cos_t;
        float unused = ray_fresnel(cos_i, 1.0 / g_position.w, cos_t);
        w.d = ray_refract(-view, h, 1.0 / g_position.w, cos_i, cos_t);
        if (dot(w.d, face_n) >= 0.0) w.d = -view;
        w.weight = float3(1.0, 1.0, 1.0) * (wd + wt);
        float3 tint = ray_g_tint.Load(at).rgb;
        if (g_through.z > 0.0) w.medium = float4(tint, 1.0);
        else w.weight *= tint;
        w.kind = RAY_GLASS;
        w.o = g_position.xyz - face_n * first_offset;
    } else {
        if (path == 0u) {
            w.d = reflect(-view, h);
            w.weight = g_reflected.rgb;
            w.spread = ray_share / max(ray_ggx_density(max(dot(n, view), 1e-4), saturate(dot(n, h)), alpha), 1e-6);
            w.blur = rough;
            w.kind = RAY_REFLECT;
        } else {
            w.d = ray_cosine(n, u);
            w.weight = g_diffused.rgb * (wd > 0.0 ? (wd + wt) / wd : 0.0);
            w.spread = ray_share * PI / max(dot(n, w.d), 0.05);
            w.blur = RAY_BLUR;
            w.kind = RAY_DIFFUSE;
        }
        float below = dot(w.d, face_n);
        if (below <= 0.0) w.d -= face_n * (2.0 * below - 1e-3);
        w.d = normalize(w.d);
        w.o = g_position.xyz + face_n * first_offset;
    }
    w.alive = ray_peak(w.weight) > 0.0;
    return w;
}

// 何にも当たらずに抜けた: 環境の光
void ray_leave(int3 at, inout RayWalk w) {
    float3 sky = ray_environment(w.d, w.spread) * (w.split ? ray_weight : float3(1.0, 1.0, 1.0));
    [branch] if (w.kind == RAY_DIFFUSE) {
        w.total += w.weight * (sky * env_diffuse + ambient);
    } else if (w.kind == RAY_REFLECT) {
        w.total += w.weight * sky * env_reflection;
    } else {
        // ガラスを抜けた先: 曲がらずに抜けた所は後ろの映像を透かす (αを下げる)。αは色ごとに変えられないので、
        // 一番染まる色の割合だけ透かし、ほかの色の残りは環境の光で補う (transmission_terms と同じ考え)。
        // 環境を背景に敷いていれば、後ろに見えるものが分かっているので、曲がった先の背景をそのまま見せる
        float bend = length(w.d + normalize(eye_pos - ray_g_position.Load(at).xyz));
        float lost = saturate((bend - CRYSTAL_BEND_START) / (CRYSTAL_BEND_FULL - CRYSTAL_BEND_START));
        float window = w.clear ? saturate(ray_g_through.Load(at).y) : 0.0;
        float straight = window * (1.0 - lost * lost * (3.0 - 2.0 * lost));
        float least = min(w.weight.r, min(w.weight.g, w.weight.b));
        float3 over_empty = sky * (w.weight * (1.0 - straight) + (w.weight - least) * straight);
        float3 over_backdrop = sky * w.weight * lerp(1.0, ray_backdrop_gain, window);
        w.total += lerp(over_empty, over_backdrop, ray_backdrop);
        w.see = straight * least * (1.0 - ray_backdrop);
    }
}

// steps 回ぶん進める (1 回 = 次の面まで。影の光線があればそれも)
void ray_walk(int3 at, inout RayWalk w, uint steps) {
    // 影の光線を調べている間に覚えておく、続きの光線
    bool shadow = false, next_alive = false;
    float3 pending = float3(0.0, 0.0, 0.0), next_o = w.o, next_d = w.d;
    float far_t = 0.0;
    uint done = 0u;
    [loop] for (uint guard = 0u; guard < RAY_STEPS && w.alive && (shadow || done < steps); ++guard) {
        if (!shadow) {
            ++done;
            far_t = w.bounce < RAY_BOUNCES ? RAY_FAR : 0.0;  // 上限まではね返ったら、もう当たらずに環境へ抜ける
        }
        RayHit hit = trace_ray(w.o, w.d, 0.0, far_t, shadow);
        [branch] if (shadow) {
            if (hit.instance == RAY_NONE) w.total += pending;
            shadow = false;
            w.alive = next_alive;
            w.o = next_o;
            w.d = next_d;
            continue;
        }
        [branch] if (hit.instance == RAY_NONE) {
            ray_leave(at, w);
            w.alive = false;
            continue;
        }

        float3 spectrum = w.split ? ray_weight : float3(1.0, 1.0, 1.0);
        RaySurface s = ray_surface(hit, w.o, w.d);
        if (w.medium.a > 0.0) w.weight *= pow(max(w.medium.rgb, 1e-6), hit.t / ABSORPTION_DISTANCE);
        float offset = ray_offset(s.p);
        bool back = dot(w.d, s.ng) > 0.0;  // 裏から当たった (ガラスの中から外へ)
        float3 ng = back ? -s.ng : s.ng, n = back ? -s.n : s.n, v = -w.d;
        w.seed = ray_seed(w.seed, 11u);
        // 半透明: 不透明度のくじに外れたら、そのまま通り抜ける
        if (s.m.opacity < 1.0 && ray_random(ray_seed(w.seed, 1u)).x >= s.m.opacity) {
            w.o = s.p - ng * offset;
            continue;
        }
        float facing = dot(n, v);
        if (facing < 0.02) n = normalize(n + v * (0.02 - facing));  // なめらかにした法線が、光線から見て裏を向く所
        float n_dot_v = max(dot(n, v), 1e-4);

        float edge = 1.0 - saturate(n_dot_v);
        float3 glow = w.weight * spectrum * s.m.emission * (1.0 + s.m.emission_edge * (edge * edge - 1.0));
        float keep = w.blur > 0.0 ? RAY_LIMIT / max(max(ray_peak(glow) * exposure, RAY_LIMIT), 1e-6) : 1.0;
        w.total += glow * keep;

        // 返す割合: 鏡の向き・拡散・屈折
        float rough = max(saturate(s.m.roughness), w.blur), alpha = ray_alpha(rough);
        float metal = saturate(s.m.metallic);
        float trans = saturate(s.m.transmission) * (1.0 - metal);
        float d0 = dielectric_specular_f0(s.m);
        float3 f0 = lerp(float3(d0, d0, d0), s.m.base_color, metal);
        float3 w_reflect = env_brdf_approx(f0, rough, n_dot_v);
        float e = max(env_brdf_approx(float3(1.0, 1.0, 1.0), rough, n_dot_v).x, 1e-3);
        w_reflect *= 1.0 + f0 * (1.0 / e - 1.0);
        float3 w_diffuse = s.m.base_color * ((1.0 - metal) * (1.0 - saturate(s.m.transmission)));
        float w_through = 0.0, eta = 1.0, cos_i = 1.0, cos_t = 1.0;
        float3 h = ray_ggx_normal(n, v, trans > 0.0 ? ray_alpha(saturate(s.m.roughness)) : alpha, ray_random(ray_seed(w.seed, 2u)) * float2(1.0, RAY_TAIL));
        if (trans > 0.0) {
            float ior = ray_ior(s.m);
            eta = back ? ior : 1.0 / ior;
            cos_i = saturate(dot(v, h));
            float f = ray_fresnel(cos_i, eta, cos_t);
            if (back) {
                w_reflect = float3(f, f, f);
                w_diffuse = float3(0.0, 0.0, 0.0);
                w_through = 1.0 - f;
            } else {
                w_through = trans * (1.0 - f);
            }
        }

        // ライトの光 (ガラスの中では見ない)
        bool lit = false;
        float3 to_light = w.d;
        float light_far = RAY_FAR;
        [branch] if (light_count > 0u && !(back && trans > 0.0)) {
            uint li;
            float3 got = w.weight * spectrum * ray_pick_light(s, n, v, f0, rough, w_diffuse, ray_random(ray_seed(w.seed, 3u)).x, li);
            [branch] if (li != RAY_NONE) {
                got *= RAY_LIMIT / max(ray_peak(got) * exposure, RAY_LIMIT);
                Light l = lights[li];
                ray_to_light(l, s.p, ray_random(ray_seed(w.seed, 4u)), to_light, light_far);
                bool hidden = (s.flags & RAY_RECEIVES_SHADOW) != 0u && l.shadow_first >= 0 && dot(to_light, ng) > 0.0;
                float dark = hidden ? saturate(l.shadow_darkness) : 0.0;
                w.total += got * (1.0 - dark);
                pending = got * dark;
                lit = dark > 0.0;
            }
        }

        // 次の向きを、返す割合に比例したくじで選ぶ
        ++w.bounce;
        float pr = ray_peak(w_reflect), pd = ray_peak(w_diffuse), sum = pr + pd + w_through;
        float pick = ray_random(ray_seed(w.seed, 5u)).x * sum;
        next_alive = sum > 0.0;
        if (pick < pr) {
            next_d = reflect(w.d, h);
            w.weight *= w_reflect * (sum / pr);
            w.spread = max(w.spread, ray_share / max(ray_ggx_density(n_dot_v, saturate(dot(n, h)), alpha), 1e-6));
            if (trans <= 0.0) w.blur = max(w.blur, rough);
            w.kind = RAY_REFLECT;
            w.clear = false;
        } else if (pick < pr + w_through) {
            next_d = ray_refract(w.d, h, eta, cos_i, cos_t);
            w.weight *= sum;
            if (!back) {
                if (s.m.thickness <= 0.0) w.weight *= saturate(s.m.base_color);
                if (s.m.dispersion > 0.0) w.split = true;
            }
            w.medium = !back && s.m.thickness > 0.0 ? float4(saturate(s.m.base_color), 1.0) : float4(1.0, 1.0, 1.0, 0.0);
            w.kind = RAY_GLASS;
        } else {
            float2 u = ray_random(ray_seed(w.seed, 6u));
            next_d = ray_cosine(n, u);
            w.weight *= w_diffuse * (sum / max(pd, 1e-6));
            w.spread = max(w.spread, ray_share * PI / max(dot(n, next_d), 0.05));
            w.blur = max(w.blur, RAY_BLUR);
            w.kind = RAY_DIFFUSE;
            w.clear = false;
        }
        // 面の反対側へ行かないようにする (屈折は反対側へ、ほかは同じ側へ)
        float3 side = w.kind == RAY_GLASS ? -ng : ng;
        float below = dot(next_d, side);
        if (below <= 0.0) next_d = normalize(next_d - side * (2.0 * below - 1e-3));
        next_o = s.p + side * offset;
        // 絵にほとんど効かなくなった光線は、くじで打ち切る。残った光線を明るくして補うので、まだ効くうちに切ると粒になる
        // (暗い床は 1 回で 5% ほどになる)
        float survive = ray_peak(w.weight) * RAY_KEEP;
        if (survive < 1.0) {
            if (ray_random(ray_seed(w.seed, 8u)).x >= survive) next_alive = false;
            else w.weight /= survive;
        }
        if (lit) {
            shadow = true;
            w.o = s.p + ng * offset;
            w.d = to_light;
            far_t = light_far;
        } else {
            w.alive = next_alive;
            w.o = next_o;
            w.d = next_d;
        }
    }
}

// 並びに count 個ぶんの場所を取り、初めの番号を返す。room を超えた分は計算しない (DispatchIndirect の数に入れない)
uint ray_reserve(uint count, uint room) {
    uint base;
    ray_next_size.InterlockedAdd(12u, count, base);
    if (count > 0u) ray_next_size.InterlockedMax(0u, (min(base + count, room) + RAY_GROUP - 1u) / RAY_GROUP);
    return base;
}
// 組の中で続きのある光線の数と、その並びの初めの番号 (並びの数え方を組ごとに 1 回で済ませる)
groupshared uint ray_group_count;
groupshared uint ray_group_base;

[numthreads(8, 8, 1)]
void csraylist(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint index : SV_GroupIndex) {
    if (index == 0u) ray_group_count = 0u;
    GroupMemoryBarrierWithGroupSync();
    uint2 px = ray_tile.xy + id.xy;
    uint path = group.z, at = 0u;
    int3 where = int3(px, 0);
    bool use = all(id.xy < ray_tile.zw) && ray_g_color.Load(where).a > 0.0;
    if (use) use = path == 0u ? ray_peak(ray_g_reflected.Load(where).rgb) > 0.0 : ray_peak(ray_g_diffused.Load(where).rgb) + ray_g_through.Load(where).x > 0.0;
    if (use) InterlockedAdd(ray_group_count, 1u, at);
    GroupMemoryBarrierWithGroupSync();
    if (index == 0u) ray_group_base = ray_reserve(ray_group_count, 0xffffffffu - RAY_GROUP);
    GroupMemoryBarrierWithGroupSync();
    if (use) ray_next[ray_group_base + at] = px.x | (px.y << 14) | (path << 28);
}

[numthreads(RAY_GROUP, 1, 1)]
void csraytrace(uint3 id : SV_DispatchThreadID, uint index : SV_GroupIndex) {
    if (index == 0u) ray_group_count = 0u;
    uint item = 0u, pixel = 0u;
    RayWalk w = (RayWalk)0;
    bool use = id.x < (ray_begin != 0u ? ray_list_size.Load(12) : min(ray_list_size.Load(12), ray_capacity));
    [branch] if (use) {
        item = pixel = ray_list[id.x];
        [branch] if (ray_begin != 0u) {
            w = ray_start(int3(pixel & 16383u, (pixel >> 14) & 16383u, 0), pixel >> 28);
        } else {
            RayPath p = ray_paths[item];
            pixel = p.pixel;
            w = ray_load(p);
        }
    }
    int3 at = int3(pixel & 16383u, (pixel >> 14) & 16383u, 0);
    // 2 周目は、ray_paths に入り切らなかった光線を最後まで追う (ふつうは無い)
    [loop] for (uint turn = 0u; turn < 2u; ++turn) {
        ray_walk(at, w, turn == 0u ? ray_steps : RAY_STEPS);
        if (turn == 0u) {
            uint next = 0u;
            GroupMemoryBarrierWithGroupSync();
            if (w.alive) InterlockedAdd(ray_group_count, 1u, next);
            GroupMemoryBarrierWithGroupSync();
            if (index == 0u) ray_group_base = ray_reserve(ray_group_count, ray_capacity);
            GroupMemoryBarrierWithGroupSync();
            next += ray_group_base;
            if (w.alive && next < ray_capacity) {
                uint to = ray_begin != 0u ? next : item;
                ray_save(to, pixel, w);
                ray_next[next] = to;
                w.alive = false;
                use = false;
            }
        }
    }
    if (use) {
        if ((pixel >> 28) == 0u) ray_light0_out[at.xy] = float4(w.total, w.see);
        else ray_light1_out[at.xy] = float4(w.total, w.see);
    }
}

float4 psraymix(float4 pos : SV_Position) : SV_Target {
    int3 at = int3(pos.xy, 0);
    float4 seen = ray_g_color.Load(at);
    [branch] if (!(seen.a > 0.0)) return float4(0.0, 0.0, 0.0, 0.0);
    float4 light = ray_light0.Load(at) + ray_light1.Load(at);
    return float4(fit_light(seen.rgb + fit_light(light.rgb * exposure)), saturate(seen.a - light.a));
}
#endif
