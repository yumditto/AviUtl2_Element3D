// クリスタルの中を通る光 (M2-35。docs/m2-crystal.md)。scene.hlsl の CRYSTAL の版だけが #include する
//   cscrystal : クリスタル 1 つの写る所を、画素ごとに面へ入り、中の屈折・反射をたどって出ていく光を集める。
//               rgb = 面の内側から視点へ向かう光 (露出済み)、a = 後ろ (下のレイヤー) が透けて見える割合。写らない所は a = -1
// 1 画素に飛ばす光線は 2〜100 本以上と差が大きい。GPU は 32 画素ほどをまとめて進めるので、画素ごとに分けると、多い画素を
// 残りが待つ。そこで、終わった所から次の画素を取りに行く (crystal_next。M2-38)。画素の色は、どこで計算しても同じ。
// くじは使わない (粒が出ない)。枝分かれは、強い方をたどり、弱い方は後回しか、周りの環境で済ませる。
//
// 式は core の crystal_light.cpp を写したもの。変えるときは両方をそろえる。

Texture2D<float> crystal_depth : register(t20);      // 後ろの絵の写し (scene_copy) と同じときの深度
Texture2DMS<float> crystal_depth_ms : register(t21);

cbuffer Crystal : register(b7) {
    // 画面の点 (x, y) (−1〜1、上が +) を通る光線 = origin から dir + right・x + up・y へ (奥行き 1 あたり。core の crystal_view)
    float3 crystal_dir;    uint crystal_root;     // この物だけを調べるときに、木をたどり始める所 (ray_root)
    float3 crystal_right;  uint crystal_samples;  // 1 画素の中を見る回数の上限
    float3 crystal_up;     uint crystal_rays;     // 1 回に飛ばす光線の上限
    float3 crystal_origin; float crystal_least;   // これより弱い枝はたどらず、ぼかした環境の光で済ませる
    float2 crystal_size; float crystal_pixel;     // 絵の大きさ (px)、奥行き 1 の所の 1 px の幅
    float crystal_same;                           // 色がそろっているとみなす差
    float2 crystal_copy_size; float crystal_copy_pixel; uint crystal_copy_samples;  // 後ろの絵の写しの大きさ、1 px の幅、MSAA の数
    float crystal_near; float crystal_far; float crystal_backdrop; float crystal_backdrop_gain;
    float2 crystal_shift; float2 crystal_slide;   // 被写界深度の高品質: 写しの中での画面の位置のずれ = shift + slide ÷ 奥行き
    uint crystal_enough;   // この回数まで見て色がそろっていれば、そこで終わる
    uint crystal_waves;    // 1 = 分散のあるガラスを 1 回ごとに違う波長で見る。0 = 1 回で赤・緑・青の全部を見る
    uint2 crystal_corner;  // 写る所の左上 (px)
    uint2 crystal_area;    // 写る所の大きさ (px)
    uint crystal_end;      // この回に見る画素の番号の終わり
    uint crystal_pad;
};

RWTexture2D<float4> crystal_out : register(u0);
RWByteAddressBuffer crystal_next : register(u1);  // 次に見る画素の番号

#define GLASS_STACK 3
#define GLASS_INSIDE 1u  // ガラスの中
#define GLASS_CLEAR 2u   // 屈折だけで来た
#define GLASS_MIRROR 4u  // 面の映り込み (環境の映り込みは psmain が描くので、それとの差だけを足す)
struct GlassRay {
    float3 o, d, weight;
    float3 fan;    // 屈折率のずれ (分散の値) 1 あたりの、向きの変わり方
    float width, spread;  // 光の束の太さ (px) と、進む長さあたりの広がり (rad)
    float4 medium;  // 今通っているガラスの色と、距離で染まるか
    uint state;
};

static const float GLASS_DISC = 0.07;       // ライトの光る所の見かけの半径の下限 (rad。core の kCrystalLightSize)
static const float GLASS_LIGHT_MAX = 24.0;  // ライトの光る所の明るさの上限 (露出済み)
static const float GLASS_REST = 0.3;        // たどらない枝を環境の光で済ませるときの、ぼかす広さ (rad)
#define GLASS_TAPS 6u                       // core の kCrystalTaps
static const float3 GLASS_TAP_SUM = float3(1.75, 2.0, 1.75);

// 環境の光。spread = 光の束の広がり (rad)。狭い間は、その分だけ縮めた絵を読む (粗さ用にぼかした絵は裾が長く、暗い所まで明るくなる)
float3 glass_sky(float3 d, float spread) {
    uint w, h, levels;
    env_mirror.GetDimensions(0u, w, h, levels);
    float2 uv = env_uv(rotate_env(d));
    float wide = smoothstep(0.1, 0.35, spread);
    float3 c = env_mirror.SampleLevel(env_sampler, uv, max(log2(max(spread, 1e-6) * float(w) / (2.0 * PI)), 0.0)).rgb;
    if (wide > 0.0) c = lerp(c, env_map.SampleLevel(env_sampler, uv, max(min(sqrt(spread * 0.25), 1.0) * env_max_level - 1.0, 0.0)).rgb, wide);
    return adjust_env(c) * env_intensity;
}

float glass_view_z(float2 uv) {  // 写しの深度 → 視点からの奥行き (何も無ければ一番奥)
    int2 px = int2(min(uv * crystal_copy_size, crystal_copy_size - 1.0));
    float d = crystal_copy_samples > 1u ? crystal_depth_ms.Load(px, 0) : crystal_depth.Load(int3(px, 0));
    return crystal_near / max(1.0 - d * (crystal_far - crystal_near) / crystal_far, 1e-7);
}
float2 glass_uv(float3 p, out float z) {  // 点 p が写しに写る所と、視点からの奥行き
    float4 c = mul(view_proj, float4(p, 1.0));
    z = c.w;
    float w = max(c.w, 1e-3);
    return 0.5 + float2(0.5, -0.5) * ((c.xy + crystal_slide) / w + crystal_shift);
}

// 点 p が、写しの中に見えていれば true と、その色 (露出済み・乗算済み)。width: 束の太さ、slope: 面と束の角度の cos
bool glass_copy(float3 p, float width, float slope, float3 fan, out float4 color) {
    color = float4(0.0, 0.0, 0.0, 0.0);
    float z, unused;
    float2 uv = glass_uv(p, z);
    if (z <= crystal_near || any(uv < 0.0) || any(uv > 1.0)) return false;
    float pixel = z * crystal_copy_pixel;
    if (abs(glass_view_z(uv) - z) > z * 0.002 + pixel * 2.0 / max(slope, 0.1)) return false;
    float lod = log2(max(width / pixel, 1.0));
    color = scene_copy.SampleLevel(env_sampler, uv, lod);
    if (dot(fan, fan) > 0.0) {
        color.r = scene_copy.SampleLevel(env_sampler, glass_uv(p - fan, unused), lod).r;
        color.b = scene_copy.SampleLevel(env_sampler, glass_uv(p + fan, unused), lod).b;
    }
    return true;
}

float3 glass_wave(float t) {  // 波長の重み (core の crystal_wave)
    return max(1.0 - abs(t - float3(1.0 / 6.0, 0.5, 5.0 / 6.0)) * 3.0, 0.0);
}

// 面が環境を映す割合 (psmain と同じ)
float3 glass_mirror(float3 f0, float rough, float n_dot_v) {
    n_dot_v = max(n_dot_v, 1e-4);
    float e = max(env_brdf_approx(float3(1.0, 1.0, 1.0), rough, n_dot_v).x, 1e-3);
    return env_brdf_approx(f0, rough, n_dot_v) * (1.0 + f0 * (1.0 / e - 1.0));
}

// 面の丸み (長さあたりの向きの変わり方)
float glass_curve(RayHit hit) {
    RayCorners c = ray_corners[hit.tri];
    float3 a = ray_unpack_normal(c.normal.x), b = ray_unpack_normal(c.normal.y) - a, d = ray_unpack_normal(c.normal.z) - a;
    float3 e1 = ray_triangles[hit.tri].e1, e2 = ray_triangles[hit.tri].e2;
    float bend = max(dot(b, b) / max(dot(e1, e1), 1e-8), dot(d, d) / max(dot(e2, e2), 1e-8));
    return sqrt(bend) * length(ray_instances[hit.instance].to_object[0].xyz);
}

// 面から外れて反対側へ行く向きを、面の側へ戻す
float3 glass_side(float3 d, float3 side) {
    float below = dot(d, side);
    return below <= 0.0 ? normalize(d - side * (2.0 * below - 1e-3)) : d;
}

// 番号 → 写る所の中の画素。8×8 のタイルごとに、近い画素どうしが続くように並べる (core の crystal_pixel)
uint2 crystal_pixel_at(uint i) {
    uint tiles = (crystal_area.x + 7u) / 8u, tile = i / 64u;
    uint2 bits = uint2(i, i >> 1) & 0x15u;
    bits = (bits | bits >> 1) & 0x33u;
    bits = (bits | bits >> 2) & 7u;
    return uint2(tile % tiles, tile / tiles) * 8u + bits;
}

// ガラスの面 (front) から先、at までの霧 (M2-54)。視線の先へまっすぐ進むとみなす。rgb は露出前
float4 glass_fog(float4 front, float4 at) {
    float t = max(front.a, FOG_MIN_THROUGH);
    return float4(max(at.rgb - front.rgb, 0.0) / (t * max(exposure, 1e-6)), saturate(at.a / t));
}

#define CRYSTAL_GROUP 64
[numthreads(CRYSTAL_GROUP, 1, 1)]
void cscrystal() {
    // 今見ている画素
    uint2 px = uint2(0u, 0u);
    bool busy = false;
    float3 total = float3(0.0, 0.0, 0.0), hit_share = float3(0.0, 0.0, 0.0);  // 色と、写った割合 (赤・緑・青ごと)
    float see = 0.0, seen_count = 0.0;
    float3 low = float3(1e9, 1e9, 1e9), high = float3(0.0, 0.0, 0.0);
    // 今見ている 1 回
    float3 got = float3(0.0, 0.0, 0.0), hue = float3(1.0, 1.0, 1.0), view = float3(0.0, 0.0, 1.0);
    float window = 0.0, shift = 0.0, got_see = 0.0;
    bool counted = false, waves = false;
    GlassRay stack[GLASS_STACK];
    GlassRay r = (GlassRay)0;
    uint sp = 0u, rays = 0u, samples = 0u, own = 0u;  // own: 初めに当たった物 (写しならその 1 つ)
    bool alive = false, first = false;
    float4 fog = float4(0.0, 0.0, 0.0, 1.0);  // ガラスの面までの霧

    // 1 回に進むのは光線 1 本。1 画素は多くても crystal_samples × (crystal_rays + GLASS_STACK) 本で終わる
    [loop] for (;;) {
        [branch] if (!alive) {
            [branch] if (sp > 0u) {
                --sp;
                r = stack[sp];
                first = false;
            } else {
                if (busy) {
                    if (counted) {
                        float3 c = got * exposure;
                        total += got * hue;
                        hit_share += hue;
                        see += got_see;
                        seen_count += 1.0;
                        low = min(low, c);
                        high = max(high, c);
                    }
                    if (samples >= crystal_samples || (samples == crystal_enough &&
                        (seen_count == 0.0 || (seen_count == float(samples) && ray_peak((high - low) / (1.0 + high)) < crystal_same)))) {
                        crystal_out[crystal_corner + px] = seen_count > 0.0
                            ? float4(fit_light(max(total * exposure / max(hit_share, 1e-3), 0.0)), saturate(see / seen_count))
                            : float4(0.0, 0.0, 0.0, -1.0);
                        busy = false;
                    }
                }
                if (!busy) {
                    // 次の画素
                    uint i;
                    crystal_next.InterlockedAdd(0u, 1u, i);
                    if (i >= crystal_end) break;
                    px = crystal_pixel_at(i);
                    if (any(px >= crystal_area)) continue;
                    busy = true;
                    total = hit_share = high = float3(0.0, 0.0, 0.0);
                    low = float3(1e9, 1e9, 1e9);
                    see = seen_count = 0.0;
                    samples = 0u;
                }
                // 画素の中の位置と波長 (core の crystal_sample)
                float3 u = crystal_samples > 1u ? frac(float3(0.65, 0.65, 0.5) + float(samples) * float3(0.7548776662, 0.5698402910, 0.6180339887)) : 0.5;
                float2 at = (float2(crystal_corner + px) + u.xy) / crystal_size;
                float3 ray = crystal_dir + crystal_right * (at.x * 2.0 - 1.0) + crystal_up * (1.0 - at.y * 2.0);
                float len = length(ray);
                r.o = crystal_origin;
                r.d = ray / len;
                r.weight = float3(1.0, 1.0, 1.0);
                r.fan = float3(0.0, 0.0, 0.0);
                r.width = 0.0;
                r.spread = crystal_pixel / (len * sqrt(float(crystal_enough)));
                r.medium = float4(1.0, 1.0, 1.0, 0.0);
                r.state = GLASS_CLEAR;
                view = -r.d;
                got = float3(0.0, 0.0, 0.0);
                got_see = 0.0;
                hue = glass_wave(u.z);
                shift = (u.z - 0.5) * 3.0;
                counted = false;
                waves = false;
                rays = 0u;
                first = true;
                ++samples;
            }
            alive = true;
        }
        ray_root = first ? crystal_root : 0u;  // 初めは、この物の面だけを探す
        RayHit hit;
        hit.t = 0.0;
        hit.instance = RAY_NONE;
        hit.tri = 0u;
        hit.u = hit.v = 0.0;
        [branch] if (rays < crystal_rays) hit = trace_ray(r.o, r.d, 0.0, RAY_FAR, false);
        else r.spread += GLASS_REST;
        ++rays;
        bool miss = hit.instance == RAY_NONE;
        if (miss && first) {
            alive = false;
            continue;
        }

        // 当たった面
        RaySurface s = (RaySurface)0;
        bool back = false, glass = false, lit = miss && (r.state & GLASS_MIRROR) == 0u;
        float3 ng = -r.d, n = -r.d, v = -r.d;
        float offset = 0.0, rough = 0.0, metal = 0.0, tilt = 0.0;
        float3 f0 = float3(0.0, 0.0, 0.0), albedo = float3(0.0, 0.0, 0.0), mirror = float3(1.0, 1.0, 1.0);
        // この周で一度だけ足す、環境の光 (たどらない枝)
        float3 rest_d = r.d, rest = float3(0.0, 0.0, 0.0);
        float rest_spread = GLASS_REST;
        [branch] if (!miss) {
            s = ray_surface(hit, r.o, r.d);
            offset = ray_offset(s.p);
            if (first && s.m.opacity <= 0.002) {  // 消えている文字は通り抜ける
                r.o = s.p + r.d * offset;
                continue;
            }
            back = !first && dot(r.d, s.ng) > 0.0;
            float turn_side = dot(r.d, s.ng) > 0.0 ? -1.0 : 1.0;
            ng = s.ng * turn_side;
            n = s.n * turn_side;
            if (r.medium.a > 0.0) r.weight *= pow(max(r.medium.rgb, 1e-6), hit.t / ABSORPTION_DISTANCE);
            r.width += r.spread * hit.t;
            float facing = dot(n, v);
            if (facing < 0.02) n = normalize(n + v * (0.02 - facing));
            metal = saturate(s.m.metallic);
            rough = saturate(s.m.roughness);
            tilt = glass_curve(hit) * r.width;
            glass = s.m.transmission > 0.0 && metal < 1.0;
            if (first) {
                own = hit.instance;
                // 手前の物に隠れた所は見ない
                float z;
                glass_uv(s.p, z);
                if (!glass || glass_view_z((float2(crystal_corner + px) + 0.5) / crystal_size) < z * 0.998 - z * crystal_copy_pixel * 4.0 / max(dot(n, v), 0.1)) {
                    alive = false;
                    continue;
                }
                if (fog_on != 0u) fog = fog_at(s.p);
            }
            float d0 = dielectric_specular_f0(s.m);
            f0 = lerp(float3(d0, d0, d0), s.m.base_color, metal);
            [branch] if (!glass) {
                float4 seen;
                alive = false;
                [branch] if (fog_on != 0u && (r.state & (GLASS_INSIDE | GLASS_MIRROR)) == 0u) {  // ガラスとこの面の間の霧
                    float4 air = glass_fog(fog, fog_at(s.p));
                    got += r.weight * air.rgb;
                    r.weight *= air.a;
                }
                mirror = glass_mirror(f0, max(rough, sqrt(min(r.spread * 0.25, 1.0))), dot(n, v));
                if ((r.state & GLASS_INSIDE) == 0u && glass_copy(s.p, r.width, dot(n, v), waves ? float3(0.0, 0.0, 0.0) : r.fan * hit.t, seen)) {
                    // 後ろの絵の写しに見えていれば、その色 (画像・影・模様もそのまま)。環境の映り込みは見る向きで変わるので、
                    // 視点から見た分を引いて、この光線から見た分 (下の bounced) に入れ替える
                    float3 eye = normalize(s.p - eye_pos);
                    float3 there = glass_mirror(f0, rough, -dot(n, eye)) * glass_sky(reflect(eye, n), 2.0 * rough * rough) * env_reflection;
                    if (fog_on != 0u) seen.rgb = fog_remove(fog_at(s.p), seen).rgb;  // 霧は上でまとめて掛けてある
                    got += r.weight * max(seen.rgb / max(exposure, 1e-6) - there, 0.0);
                    if ((r.state & GLASS_CLEAR) != 0u) got_see += min(r.weight.r, min(r.weight.g, r.weight.b)) * (1.0 - seen.a);
                } else {
                    lit = true;
                    rough = max(rough, sqrt(min(r.spread * 0.25, 1.0)));
                    albedo = s.m.base_color * (1.0 - metal);
                    float edge = 1.0 - saturate(dot(n, v));
                    got += r.weight * (s.m.emission * (1.0 + s.m.emission_edge * (edge * edge - 1.0)) + albedo * (sample_env_diffuse(n) + ambient));
                }
            } else {
                lit = !first && !back;
            }
        }

        [branch] if (miss && fog_on != 0u && (r.state & GLASS_MIRROR) == 0u) {  // 周りへ抜けた: 一番奥までの霧
            float4 air = glass_fog(fog, fog_lookup((float2(crystal_corner + px) + 0.5) / crystal_size, FOG_FAR));
            got += r.weight * air.rgb;
            r.weight *= air.a;
        }

        // ライトの光: 周りへ抜けた光線には光る所が見え、面にはハイライトと拡散が出る
        float fan = miss && !waves ? 3.0 * length(r.fan) : 0.0;
        uint taps = fan > r.spread * 0.5 ? GLASS_TAPS : 1u;
        float spread = max(r.spread, fan / float(taps));
        [branch] if (lit) {
            float3 sum = float3(0.0, 0.0, 0.0), at = miss ? r.o : s.p;
            float size = max(GLASS_DISC, spread), sharp = miss ? sqrt(size * 0.5) : max(rough, 0.05);
            [loop] for (uint li = 0u; li < light_count; ++li) {
                float3 ld, ls;
                float spec_scale;
                float3 rad = sample_light(lights[li], at, n, miss ? n : v, sharp, ld, ls, spec_scale);
                if (ray_peak(rad) <= 0.0) continue;
                [branch] if (miss) {
                    float wide = lights[li].type != 3u ? max(size, lights[li].source_radius) : size;
                    float3 disc = float3(0.0, 0.0, 0.0);
                    [loop] for (uint k = 0u; k < taps; ++k) {
                        float t = (float(k) + 0.5) / float(taps);
                        float3 w = taps > 1u ? glass_wave(t) / GLASS_TAP_SUM : float3(1.0, 1.0, 1.0);
                        float3 to = normalize(r.d + r.fan * ((t - 0.5) * 3.0)) - ls;
                        disc += w * exp(-dot(to, to) / (wide * wide));
                    }
                    sum += rad * disc * (spec_scale / (wide * wide));
                } else {
                    if ((s.flags & RAY_RECEIVES_SHADOW) != 0u) rad *= lerp(1.0, shadow_visibility(lights[li], at, n, 0.0) + caustic_light(li, at, n), saturate(lights[li].shadow_darkness));
                    sum += rad * (albedo * saturate(dot(n, ld)) + ggx_highlight(n, v, ls, f0, sharp) * spec_scale);
                }
            }
            got += r.weight * sum * (GLASS_LIGHT_MAX / max(ray_peak(sum) * exposure, GLASS_LIGHT_MAX));
        }

        [branch] if (miss) {
            // 周りへ抜けた: 環境の光。分散のあるガラスは、波長ごとに少しずつ違う向きを読む
            float3 sky = float3(0.0, 0.0, 0.0);
            [loop] for (uint k = 0u; k < taps; ++k) {
                float t = (float(k) + 0.5) / float(taps);
                float3 w = taps > 1u ? glass_wave(t) / GLASS_TAP_SUM : float3(1.0, 1.0, 1.0);
                sky += w * glass_sky(normalize(r.d + r.fan * ((t - 0.5) * 3.0)), spread);
            }
            if ((r.state & GLASS_MIRROR) != 0u) sky *= env_reflection;
            float bend = length(r.d + view);
            float lost = saturate((bend - CRYSTAL_BEND_START) / (CRYSTAL_BEND_FULL - CRYSTAL_BEND_START));
            float open = (r.state & GLASS_CLEAR) != 0u ? window : 0.0;
            float straight = open * (1.0 - lost * lost * (3.0 - 2.0 * lost));
            float least = min(r.weight.r, min(r.weight.g, r.weight.b));
            float3 over_empty = sky * (r.weight * (1.0 - straight) + (r.weight - least) * straight);
            float3 over_backdrop = sky * r.weight * lerp(1.0, crystal_backdrop_gain, open);
            got += lerp(over_empty, over_backdrop, crystal_backdrop);
            got_see += straight * least * (1.0 - crystal_backdrop);
            alive = false;
            continue;
        }

        GlassRay bounced = r;  // はね返る光
        bounced.d = glass_side(reflect(r.d, n), ng);
        bounced.o = s.p + ng * offset;
        bounced.fan = r.fan - n * (2.0 * dot(r.fan, n));
        bounced.spread = r.spread + 2.0 * (tilt + rough * rough);
        bounced.state = r.state & (GLASS_INSIDE | GLASS_MIRROR);
        [branch] if (!glass) {
            bounced.weight = r.weight * mirror;
            // ガラスの中の金属・地の面は、映り込みもたどる (裏に金を張った宝石のように光る)
            if ((r.state & GLASS_INSIDE) != 0u && ray_peak(bounced.weight) > crystal_least) {
                r = bounced;
                alive = true;
            } else {
                rest = bounced.weight * env_reflection;
                rest_d = bounced.d;
                rest_spread = bounced.spread;
            }
        } else {
            // ガラスの境目
            if (hit.instance != own && s.m.opacity < 1.0) {  // 消えかけのガラスは、曲げ方と色を薄くする
                s.m.refraction *= s.m.opacity;
                s.m.base_color = lerp(float3(1.0, 1.0, 1.0), s.m.base_color, s.m.opacity);
            }
            float disp = clamp(s.m.dispersion, 0.0, 0.5) * saturate(s.m.refraction);
            if (first) waves = crystal_waves != 0u && disp > 0.0;
            float ior = max(1.0 + (clamp(s.m.ior, 1.0, 4.0) - 1.0) * saturate(s.m.refraction) + (waves ? disp * shift : 0.0), 1.0);
            float eta = back ? ior : 1.0 / ior, turn = back ? disp : -disp / (ior * ior);
            float cos_i = saturate(dot(n, v)), cos_t;
            float f = ray_fresnel(cos_i, eta, cos_t);
            GlassRay through = r;  // 屈折して抜ける光
            through.d = glass_side(ray_refract(r.d, n, eta, cos_i, cos_t), -ng);
            through.o = s.p - ng * offset;
            float dci = -dot(r.fan, n);
            float dct = -(eta * turn * (1.0 - cos_i * cos_i) - eta * eta * cos_i * dci) / max(cos_t, 0.05);
            through.fan = r.d * turn + r.fan * eta + n * (turn * cos_i + eta * dci - dct);
            through.spread = r.spread * eta + abs(eta * cos_i - cos_t) * (tilt + rough * rough);
            through.weight = r.weight * (1.0 - f);
            through.medium = float4(1.0, 1.0, 1.0, 0.0);
            through.state = (r.state & (GLASS_CLEAR | GLASS_MIRROR)) | (back ? 0u : GLASS_INSIDE);
            if (!back) {
                if (s.m.thickness <= 0.0) through.weight *= saturate(s.m.base_color);
                else through.medium = float4(saturate(s.m.base_color), 1.0);
            }
            bounced.weight = r.weight * f;
            bool leave = true, keep;
            if (first) {
                // 面そのもの (ハイライト・環境の映り込み) は psmain が描く。ほかの物が映る所だけ、環境との差を足す
                first = false;
                counted = true;
                window = saturate(s.m.see_through);
                if (!waves) hue = float3(1.0, 1.0, 1.0);
                float enter = max(saturate(s.m.transmission) * (1.0 - metal) * (1.0 - f), 0.05);
                bounced.weight = float3(f, f, f) / enter;
                bounced.state = GLASS_MIRROR;
                through.weight = through.weight / max(1.0 - f, 1e-3);
                keep = f > crystal_least;
                if (keep) rest = -bounced.weight * env_reflection;
                rest_d = bounced.d;
                rest_spread = bounced.spread;
            } else {
                leave = ray_peak(through.weight) >= ray_peak(bounced.weight);
                float3 other = leave ? bounced.weight : through.weight;
                keep = ray_peak(other) > crystal_least && sp < GLASS_STACK;
                if (!keep) {
                    rest = other;
                    rest_d = leave ? bounced.d : through.d;
                    rest_spread = GLASS_REST + (leave ? bounced.spread : through.spread);
                }
            }
            if (keep) {
                if (leave) stack[sp] = bounced;
                else stack[sp] = through;
                ++sp;
            }
            if (leave) r = through;
            else r = bounced;
        }
        [branch] if (any(rest != 0.0)) got += rest * glass_sky(rest_d, rest_spread);
    }
}
