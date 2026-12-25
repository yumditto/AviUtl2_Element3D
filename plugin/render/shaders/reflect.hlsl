// 映り込み (M2-39。docs/m2-reflection.md): 金属・つやのある面に、ほかの物を映す。scene.hlsl が #include する
//   psreflect     (REFLECT_SURFACE) : 映り込む面の位置・向き・粗さを書く (出力の大きさ)
//   csreflect     (REFLECT)         : その面から鏡の向きへ光線を出し、当たった物の色を集める
//   csreflectblur (REFLECT)         : 粗い面の、画素ごとに違う向きを調べた結果をならす
//   psmain        (REFLECT_DRAW)    : 環境の光のうち、物に遮られた分をその色に置き換えて描く
// くじは使わない (粒もちらつきも出ない)。式は core の reflection.cpp を写したもの。変えるときは両方をそろえる。

// w = 使う割合 (1〜1000 の整数) + 粗さ (小数)。1 より小さければ映らない
Texture2D<float4> reflect_position : register(t22);
Texture2D<float4> reflect_normals : register(t23);  // 映り込む面の向き、面の本当の向き (pack_oct)
// 物の色 (露出前) と、環境が遮られた割合。割合が負なら調べていない画素
Texture2D<float4> reflect_seen : register(t24);

#ifdef REFLECT_SURFACE
struct ReflectTargets {
    float4 position : SV_Target0;
    float4 normals : SV_Target1;
};
ReflectTargets psreflect(VSOut i) {
    reflect_share = 0.0;
    reflect_rough = 0.0;
    reflect_n = float3(0.0, 0.0, 1.0);
    float3 ng = normalize(cross(ddy(i.wpos), ddx(i.wpos)));
    psmain(i);
    ReflectTargets o;
    o.position = float4(i.wpos, floor(saturate(reflect_share) * 1000.0 + 0.5) + saturate(reflect_rough) * 0.99);
    o.normals = float4(pack_oct(reflect_n), pack_oct(dot(ng, eye_pos - i.wpos) < 0.0 ? -ng : ng));
    return o;
}
#endif

#ifdef REFLECT_DRAW
// 画素 px に写る点 p (面の向き n) の、物の映り込み。縁の画素では、同じ面を調べた隣の画素のものを使う
float4 object_reflection(float3 p, float3 n, float2 px, float pixel) {
    uint2 size;
    reflect_seen.GetDimensions(size.x, size.y);
    int2 at = int2(px * copy_info.xy * float2(size));
    float4 best = float4(0.0, 0.0, 0.0, 0.0);
    float least = 3.0;
    [loop] for (uint k = 0u; k < 9u; ++k) {
        int2 step = k == 0u ? int2(0, 0) : k == 4u ? int2(-1, -1) : int2(int(k % 3u) - 1, int(k / 3u) - 1);  // 真ん中から
        int3 q = int3(clamp(at + step, 0, int2(size) - 1), 0);
        float4 g = reflect_position.Load(q), c = reflect_seen.Load(q);
        if (g.w < 1.0 || c.a < 0.0) continue;
        float off = abs(dot(g.xyz - p, n)) / pixel + (1.0 - dot(unpack_oct(reflect_normals.Load(q).xy), n)) * 16.0 + (k == 0u ? 0.0 : 0.25);
        if (off < least) {
            least = off;
            best = c;
        }
        if (k == 0u && off < 0.25) break;
    }
    return best;
}
#endif

#ifdef REFLECT
cbuffer Reflect : register(b7) {
    uint2 reflect_origin; uint2 reflect_end;  // 調べる範囲 (px)
    float2 reflect_copy_size; float reflect_copy_pixel; uint reflect_copy_samples;  // 絵の写しの大きさ、奥行き 1 の所の 1 px の幅、MSAA の数
    float reflect_near; float reflect_far;
    float reflect_pixel;      // この絵の、奥行き 1 の所の 1 px の幅
    float reflect_least;      // 映った金属の面が返す割合がこれより大きければ、その先もたどる
    uint reflect_samples;     // 鏡に近い面の、1 画素で調べる向きの数の上限
    uint reflect_enough;      // この数まで見て色がそろっていれば終わる
    uint reflect_rays;        // 1 つの向きに飛ばす光線の上限
    uint reflect_first;       // 何枚目の絵か (被写界深度の高品質。何十枚の平均で、向きを変える)
    uint reflect_lens;        // 1 = レンズの位置をずらして描いている
    uint reflect_rough_samples;  // 粗い面の、1 画素で調べる向きの数
    uint reflect_stride;      // ならす画素の間隔 (csreflectblur)
    uint reflect_pad;
};
Texture2D<float> reflect_depth : register(t20);       // 絵の写し (scene_copy) と同じときの深度
Texture2DMS<float> reflect_depth_ms : register(t21);
Texture2D<float> reflect_width : register(t25);       // 映った物のぼけの大きさ (px)
RWTexture2D<float4> reflect_out : register(u0);
RWTexture2D<float> reflect_width_out : register(u1);

static const float REFLECT_TAIL = 0.9;       // core の kReflectionTail
static const float REFLECT_REST = 0.3;       // たどらない枝を環境の光で済ませるときの、ぼかす広さ (rad)
static const float REFLECT_MIRROR = 0.04;    // core の kReflectionMirror。これよりなめらかな面は、画素ごとに同じ向きだけを調べる (ならさない)

float reflect_scene_z(float2 uv) {  // 写しの深度 → 視点からの奥行き
    int2 px = int2(min(uv * reflect_copy_size, reflect_copy_size - 1.0));
    float d = reflect_copy_samples > 1u ? reflect_depth_ms.Load(px, 0) : reflect_depth.Load(int3(px, 0));
    return reflect_near / max(1.0 - d * (reflect_far - reflect_near) / reflect_far, 1e-7);
}
float2 reflect_uv(float3 p, out float z) {  // 点 p が写しに写る所と、視点からの奥行き
    float4 c = mul(view_proj, float4(p, 1.0));
    z = c.w;
    [branch] if (reflect_lens != 0u) {
        float2 slab = float2(0.0, 0.0);
        [loop] for (uint k = 0u; k < 12u; ++k) {
            if (z >= lens_slabs[k].x && z < lens_slabs[k].y) slab = lens_slabs[k].zw;
        }
        c.xy += (slab.x * z + slab.y) * lens_at + lens_jitter * z;
    }
    return 0.5 + float2(0.5, -0.5) * c.xy / max(z, 1e-3);
}
// 点 p (面の向き ng) が写しの中に見えていれば true と、その色 (露出済み・乗算済み)。width: 光の束の太さ
bool reflect_copy(float3 p, float3 ng, float width, out float4 color) {
    color = float4(0.0, 0.0, 0.0, 0.0);
    float z;
    float2 uv = reflect_uv(p, z);
    if (z <= reflect_near || any(uv < 0.0) || any(uv > 1.0)) return false;
    if (dot(ng, eye_pos - p) < 0.02 * length(eye_pos - p)) return false;  // 視点から見えない側の面
    // 読む広さの中が全部その面か (縁では、隣の物の色が混ざった画素を読まない)。写しの深度から戻した点が、p を通る平らな面に乗っているかを見る
    // (奥行きどうしを比べると、斜めに見た床と、床に近い物の下の縁を見分けられない)
    float pixel = z * reflect_copy_pixel, wide = max(width / pixel, 1.0), allow = z * 0.0005 + pixel * (0.75 + 0.125 * wide);
    float3 right = view_proj[0].xyz, up = view_proj[1].xyz, ahead = view_proj[3].xyz;
    float3 tilt = float3(dot(right, ng) / dot(right, right), dot(up, ng) / dot(up, up), dot(ahead, ng) / dot(ahead, ahead));
    float2 here = (uv - 0.5) * float2(2.0, -2.0) * z;
    [loop] for (uint k = 0u; k < 9u; ++k) {
        float2 at = uv * reflect_copy_size + (float2(k % 3u, k / 3u) - 1.0) * wide;
        at = (floor(clamp(at, 0.0, reflect_copy_size - 1.0)) + 0.5) / reflect_copy_size;
        float depth = reflect_scene_z(at);
        if (abs(dot(tilt, float3((at - 0.5) * float2(2.0, -2.0) * depth - here, depth - z))) > allow) return false;
    }
    color = scene_copy.SampleLevel(env_sampler, clamp(uv, 0.5 / reflect_copy_size, 1.0 - 0.5 / reflect_copy_size), log2(max(wide * 0.7, 1.0)));
    [branch] if (fog_on != 0u) {  // 映った先には霧を掛けない (光線で調べた面と同じに)
        float4 f = fog_at(p);
        color.rgb = max(color.rgb - f.rgb * color.a, 0.0) / max(f.a, FOG_MIN_THROUGH);
    }
    return color.a > 0.5;
}
// 環境の光。spread = 光の束の広がり (rad)
float3 reflect_sky(float3 d, float spread) {
    uint w, h, levels;
    env_mirror.GetDimensions(0u, w, h, levels);
    float2 uv = env_uv(rotate_env(d));
    float wide = smoothstep(0.1, 0.35, spread);
    float3 c = env_mirror.SampleLevel(env_sampler, uv, max(log2(max(spread, 1e-6) * float(w) / (2.0 * PI)), 0.0)).rgb;
    if (wide > 0.0) c = lerp(c, env_map.SampleLevel(env_sampler, uv, max(min(sqrt(spread * 0.25), 1.0) * env_max_level - 1.0, 0.0)).rgb, wide);
    return adjust_env(c) * (env_intensity * env_reflection);
}
// 面が環境を映す割合 (psmain と同じ)
float3 reflect_mirror(float3 f0, float rough, float n_dot_v) {
    n_dot_v = max(n_dot_v, 1e-4);
    float e = max(env_brdf_approx(float3(1.0, 1.0, 1.0), rough, n_dot_v).x, 1e-3);
    return env_brdf_approx(f0, rough, n_dot_v) * (1.0 + f0 * (1.0 / e - 1.0));
}
// 面から外れて反対側へ行く向きを、面の側へ戻す
float3 reflect_side(float3 d, float3 side) {
    float below = dot(d, side);
    return below <= 0.0 ? normalize(d - side * (2.0 * below - 1e-3)) : d;
}
// 隣の画素との差 (1 px あたり)。同じ面が続いている側を使う
void reflect_step(int2 px, int2 step, float3 p, float3 n, float3 ng, out float3 dp, out float3 dn) {
    dp = dn = float3(0.0, 0.0, 0.0);
    float least = 1e30;
    [loop] for (int k = -1; k <= 1; k += 2) {
        int3 q = int3(px + step * k, 0);
        float4 g = reflect_position.Load(q);
        if (g.w < 1.0) continue;
        float3 to = (g.xyz - p) * float(k), turn = (unpack_oct(reflect_normals.Load(q).xy) - n) * float(k);
        float off = abs(dot(to, ng)) + length(to) * 0.01;
        if (dot(turn, turn) < 0.36 && off < least) {
            least = off;
            dp = to;
            dn = turn;
        }
    }
}

// ならすときに見る 16 画素
int2 reflect_tap(int i, bool far) {
    int2 at = int2(i & 3, i >> 2) - 2;
    return far ? at * 4 + 2 : at;
}

[numthreads(8, 8, 1)]
void csreflect(uint3 id : SV_DispatchThreadID) {
    int2 px = int2(id.xy + reflect_origin);
    if (any(uint2(px) >= reflect_end)) return;
    reflect_out[px] = float4(0.0, 0.0, 0.0, -1.0);
    reflect_width_out[px] = 0.0;
    float4 g = reflect_position.Load(int3(px, 0));
    if (g.w < 1.0) return;
    float3 p0 = g.xyz;
    float z0;
    float2 uv0 = reflect_uv(p0, z0);
    float share = floor(g.w) * 0.001, rough = frac(g.w) / 0.99;
    float4 oct = reflect_normals.Load(int3(px, 0));
    float3 n0 = unpack_oct(oct.xy), ng0 = unpack_oct(oct.zw), v0 = normalize(eye_pos - p0);
    // 手前の物に隠れた画素は調べない
    if (reflect_scene_z(uv0) < z0 * 0.999 - z0 * reflect_pixel * 4.0 / max(dot(ng0, v0), 0.05)) return;

    float3 dpx, dpy, dnx, dny;
    reflect_step(px, int2(1, 0), p0, n0, ng0, dpx, dnx);
    reflect_step(px, int2(0, 1), p0, n0, ng0, dpy, dny);
    dpx -= ng0 * dot(dpx, ng0);  // 面に沿ってずらす (丸い面の隣の画素をまっすぐ結ぶと、面の内側に入る)
    dpy -= ng0 * dot(dpy, ng0);
    float turn = max(length(dnx), length(dny));
    bool sharp = rough < REFLECT_MIRROR;
    float alpha = ray_alpha(rough);
    // 後で隣とならせない画素 (細いベベル・小さな丸み) は、隣と同じ向きを多めに調べる (core の reflection_apart)
    float apart = sharp ? 0.0 : saturate(2.0 * rough * rough / (reflect_pixel + 2.0 * turn) - 0.5);
    bool whole = apart <= 0.0;
    uint samples = whole ? reflect_samples : reflect_rough_samples;
    float per = whole ? float(reflect_enough) : float(samples);
    // 画素の中のずらし方・4×4 画素で受け持つ、粗さの広がりの中の位置 (core の reflection_sample)
    float2 own = lerp(float2(0.5, 0.5), (float2(uint2(px.x + 2 * px.y, 2 * px.x + px.y) & 3u) + 0.5) * 0.25, apart);

    float3 sum = float3(0.0, 0.0, 0.0);
    float4 low = float4(1e9, 1e9, 1e9, 1e9), high = float4(0.0, 0.0, 0.0, 0.0);  // 見た向きごとの、色と遮られた割合の幅
    float cover = 0.0, far_sum = 0.0, hits = 0.0;
    // 今調べている向き
    float3 o = p0, d = v0, weight = float3(0.0, 0.0, 0.0), got = float3(0.0, 0.0, 0.0);
    float got_cover = 0.0, width = 0.0, spread = 0.0;
    float4 medium = float4(1.0, 1.0, 1.0, 0.0);
    bool alive = false, inside = false, straight = true;
    uint taken = 0u, rays = 0u;
    [loop] for (uint guard = 0u; guard < 256u; ++guard) {
        [branch] if (!alive) {
            if (taken > 0u) {
                // 粗い面の明るすぎる点は、点々に残るので抑える
                float peak = ray_peak(got) * exposure, limit = sharp ? 1e6 : 8.0;
                got *= limit / max(peak, limit);
                sum += got;
                cover += got_cover;
                float4 c = float4(got * exposure, got_cover);
                c.rgb /= 1.0 + c.rgb;
                low = min(low, c);
                high = max(high, c);
                if (taken >= samples) break;
                if (whole && taken == reflect_enough && max(ray_peak(high.rgb - low.rgb), high.a - low.a) < 0.05) break;
            }
            float i = float(taken + reflect_first);
            float2 shift = reflect_samples > 1u ? frac(0.65 + i * float2(0.7548776662, 0.5698402910)) - 0.5 : float2(0.0, 0.0);
            float2 u = frac(own + i * float2(0.7548776662, 0.5698402910));
            float3 p = p0 + dpx * shift.x + dpy * shift.y;
            float3 n = normalize(n0 + dnx * shift.x + dny * shift.y), v = normalize(eye_pos - p);
            float facing = dot(n, v);
            if (facing < 0.02) n = normalize(n + v * (0.02 - facing));
            if (!sharp) n = ray_ggx_normal(n, v, alpha, float2(u.x, u.y * REFLECT_TAIL));
            d = reflect_side(reflect(-v, n), ng0);
            o = p + ng0 * ray_offset(p);
            weight = float3(1.0, 1.0, 1.0);
            got = float3(0.0, 0.0, 0.0);
            got_cover = 0.0;
            width = z0 * reflect_pixel / sqrt(per);
            spread = (reflect_pixel + 2.0 * turn) / sqrt(per) + (sharp ? 0.0 : 0.5 * alpha / sqrt(float(samples)));
            medium = float4(1.0, 1.0, 1.0, 0.0);
            inside = false;
            straight = true;
            rays = 0u;
            alive = true;
            ++taken;
        }
        RayHit hit;
        hit.t = 0.0;
        hit.instance = RAY_NONE;
        hit.tri = 0u;
        hit.u = hit.v = 0.0;
        [branch] if (rays < reflect_rays) hit = trace_ray(o, d, 0.0, RAY_FAR, false);
        ++rays;
        // 周りへ抜けた: まっすぐ来た分は環境のまま (遮られていない)。曲がった分は、その先の環境の光
        float3 sky_d = d, sky = float3(0.0, 0.0, 0.0);
        float sky_spread = spread;
        [branch] if (hit.instance == RAY_NONE) {
            got_cover = straight ? 1.0 - weight.g : 1.0;
            if (!straight) sky = weight;
            alive = false;
        } else {
            RaySurface s = ray_surface(hit, o, d);
            if (rays == 1u) {
                far_sum += hit.t;
                hits += 1.0;
            }
            float3 v = -d;
            float side = dot(d, s.ng) > 0.0 ? -1.0 : 1.0;
            float3 ng = s.ng * side, n = s.n * side;
            float facing = dot(n, v), offset = ray_offset(s.p);
            // 出た所のすぐそばの面の裏は、光線を出した面そのもの (ずらした分だけ内側から出た): 通り抜ける
            if (rays == 1u && side < 0.0 && hit.t < z0 * reflect_pixel * 2.0) {
                o = s.p + d * offset;
                rays = 0u;
                continue;
            }
            if (facing < 0.02) n = normalize(n + v * (0.02 - facing));
            facing = saturate(dot(n, v));
            if (medium.a > 0.0) weight *= pow(max(medium.rgb, 1e-6), hit.t / ABSORPTION_DISTANCE);
            width += spread * hit.t;
            float metal = saturate(s.m.metallic), rough1 = saturate(s.m.roughness), d0 = dielectric_specular_f0(s.m);
            float enter = saturate(s.m.transmission) * (1.0 - metal);
            float3 f0 = lerp(float3(d0, d0, d0), s.m.base_color, metal), albedo = s.m.base_color * ((1.0 - metal) * (1.0 - saturate(s.m.transmission)));
            float solid = enter > 0.0 ? 1.0 : saturate(s.m.opacity);
            float3 lit = weight * solid, back = lit * reflect_mirror(f0, rough1, facing);
            float bounce_spread = spread + 2.0 * rough1 * rough1;
            float3 bounce = reflect_side(reflect(d, n), ng);

            // 面そのものの色: 絵の写しに見えていればその色 (画像・影・模様もそのまま)、なければ質感の表から
            float4 seen;
            bool shade = !inside;
            [branch] if (!inside && enter <= 0.0 && solid > 0.99 && reflect_copy(s.p, ng, width, seen)) {
                // 環境の映り込みは見る向きで変わるので、視点から見た分を引いて、この光線から見た分 (下の back) に入れ替える
                float3 eye = normalize(s.p - eye_pos);
                float3 there = reflect_mirror(f0, rough1, -dot(n, eye)) * reflect_sky(reflect(eye, n), 2.0 * rough1 * rough1);
                got += lit * max(seen.rgb / (max(exposure, 1e-6) * seen.a) - there, 0.0);
                shade = false;
            }
            [branch] if (shade) {
                float edge = 1.0 - facing;
                float3 c = s.m.emission * (1.0 + s.m.emission_edge * (edge * edge - 1.0)) + albedo * (sample_env_diffuse(n) + ambient);
                [loop] for (uint li = 0u; li < light_count; ++li) {
                    float3 ld, ls;
                    float spec_scale;
                    float3 rad = sample_light(lights[li], s.p, n, v, max(rough1, 0.05), ld, ls, spec_scale);
                    if (ray_peak(rad) <= 0.0) continue;
                    if ((s.flags & RAY_RECEIVES_SHADOW) != 0u) rad *= lerp(1.0, shadow_visibility(lights[li], s.p, n, 0.0) + caustic_light(li, s.p, n), saturate(lights[li].shadow_darkness));
                    c += rad * (albedo * saturate(dot(n, ld)) + ggx_highlight(n, v, ls, f0, max(rough1, 0.05)) * spec_scale);
                }
                got += lit * c;
            }

            // 次にたどる枝を 1 本選ぶ。残りは周りの環境で済ませる
            [branch] if (enter > 0.0) {
                float refr = saturate(s.m.refraction), ior = max(1.0 + (clamp(s.m.ior, 1.0, 4.0) - 1.0) * refr, 1.0);
                float cos_t, f = ray_fresnel(facing, inside ? ior : 1.0 / ior, cos_t);
                float3 through = weight * ((1.0 - f) * (inside ? 1.0 : enter)), mirrored = weight * f;
                bool leave = ray_peak(through) >= ray_peak(mirrored);
                sky = leave ? mirrored : through;
                float3 gone = reflect_side(ray_refract(d, n, inside ? ior : 1.0 / ior, facing, cos_t), -ng);
                sky_d = leave ? bounce : gone;
                sky_spread = REFLECT_REST;
                if (leave) {
                    if (!inside && s.m.thickness <= 0.0) through *= saturate(s.m.base_color);
                    medium = float4(saturate(s.m.base_color), !inside && s.m.thickness > 0.0 ? 1.0 : 0.0);
                    inside = !inside;
                }
                weight = leave ? through : mirrored;
                d = leave ? gone : bounce;
                o = s.p + ng * (leave ? -offset : offset);
                spread += 2.0 * rough1 * rough1;
                straight = false;
            } else if (solid < 0.99) {
                // 半透明: 面の分を足して、まっすぐ進む
                sky = back;
                sky_d = bounce;
                sky_spread = bounce_spread;
                weight *= 1.0 - solid;
                o = s.p + d * offset;
                if (!straight) got_cover = 1.0;
            } else if (!inside && ray_peak(back) > reflect_least && rough1 < 0.5) {
                weight = back;
                d = bounce;
                o = s.p + ng * offset;
                spread = bounce_spread;
                straight = false;
            } else {
                sky = back;
                sky_d = bounce;
                sky_spread = bounce_spread;
                got_cover = 1.0;
                alive = false;
            }
        }
        [branch] if (any(sky > 0.0)) got += sky * reflect_sky(sky_d, sky_spread);
    }
    float scale = share / max(float(taken), 1.0);
    float3 color = sum * scale;
    reflect_out[px] = float4(fit_light(color), cover * scale);
    if (!sharp && hits > 0.0) {
        // core の reflection_blur
        float t = far_sum / hits;
        reflect_width_out[px] = t * rough * rough / max((z0 + t) * reflect_pixel + 2.0 * t * turn, 1e-6);
    }
}

// ならす。reflect_stride 1: 4×4 画素で分け合った向きをまとめる。4: ぼけの大きい所だけ、その結果をさらに広く (約 16×16 画素) ならす
[numthreads(8, 8, 1)]
void csreflectblur(uint3 id : SV_DispatchThreadID) {
    int2 px = int2(id.xy + reflect_origin);
    if (any(uint2(px) >= reflect_end)) return;
    float4 c = reflect_seen.Load(int3(px, 0));
    float4 g = reflect_position.Load(int3(px, 0));
    float rough = frac(g.w) / 0.99;
    [branch] if (c.a >= 0.0 && rough >= REFLECT_MIRROR) {
        bool far = reflect_stride > 1u;
        // 何にも当たらなかった画素は大きさを持たないので、まわりの一番大きいものに合わせる
        float blur = reflect_width.Load(int3(px, 0));
        [loop] for (int j = 0; j < 16; ++j) blur = max(blur, reflect_width.Load(int3(px + reflect_tap(j, far), 0)));
        float use = far ? saturate(blur * 0.2 - 0.8) : saturate(blur * 2.0 - 0.5);
        [branch] if (use > 0.0) {
            float3 n = unpack_oct(reflect_normals.Load(int3(px, 0)).xy);
            float z;
            reflect_uv(g.xyz, z);
            float share = floor(g.w), total = 1.0;
            [loop] for (int k = 0; k < 16; ++k) {
                int2 step = reflect_tap(k, far);
                int3 q = int3(px + step, 0);
                float4 h = reflect_position.Load(q), e = reflect_seen.Load(q);
                if (all(step == 0) || h.w < 1.0 || e.a < 0.0) continue;
                // core の reflection_weight
                float gap = dot(h.xyz - g.xyz, n) / (z * reflect_pixel), wide = far ? length(float2(step)) / (0.4 * blur) : 0.0;
                float turn = length(unpack_oct(reflect_normals.Load(q).xy) - n) / (0.02 + 0.5 * rough * rough);
                float w = exp(-0.5 * (turn * turn + wide * wide) - gap * gap) * use;
                c += e * (share / floor(h.w)) * w;
                total += w;
            }
            c /= total;
        }
    }
    reflect_out[px] = c;
}
#endif
