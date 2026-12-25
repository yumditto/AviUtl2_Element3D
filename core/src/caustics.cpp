#include "text3d/caustics.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "text3d/crystal_light.hpp"
#include "text3d/ray_sampling.hpp"

namespace text3d {

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr int kStack = 3;           // 後でたどる枝の数 (caustics.hlsl の PHOTON_STACK)
constexpr float kFadeEdge = 0.1f;   // 絵の端で消していく幅 (絵の座標。caustics.hlsl の CAUSTIC_FADE)
// 分散で分けた点どうしの間隔 (fan × 3 ÷ kSplatTaps) を埋める分: 間隔² ÷ 12 × 10
constexpr float kFanGap = 9.0f / (kSplatTaps * kSplatTaps) * 10.0f / 12.0f;
constexpr float kBendMost = 0.5f;   // 束の幅の中で法線が傾く量の上限
constexpr int kMeetSteps = 6;       // meet_depth で探す回数

float peak(Vec3 c) { return std::max({c.x, c.y, c.z}); }
Vec3 mul(Vec3 a, Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }

// 絵の点を通る光の、奥行き 1 の所での長さ
float ray_length(const CausticFrame& f, Vec2 at) { return length(f.dir + f.right * at.x + f.up * at.y); }

// 面から外れて反対側へ行く向きを、面の側へ戻す
Vec3 keep_side(Vec3 d, Vec3 side) {
    const float below = dot(d, side);
    return below <= 0.0f ? normalize(d - side * (2.0f * below - 1e-3f)) : d;
}

}  // namespace

CausticQuality caustic_quality(int level, bool moving, int frames) {
    CausticQuality q;
    if (level >= kCrystalHigh) {
        q = {1 << 20, 2048, 16, 0.02f};
    } else {
        q = {1 << 17, 1024, 8, 0.06f};
    }
    if (moving) q = {1 << 15, 1024, 6, 0.1f};
    // ライトが多いときは、メモリと重さが増えすぎないように 1 つ分を下げる
    if (frames > 2) {
        q.photons /= 2;
        q.map = std::min(q.map, 1024);
    }
    return q;
}

CausticFrame make_caustic_frame(const Mat4& view, Vec3 eye, bool ortho, Vec2 area_lo, Vec2 area_hi, Vec2 glass_lo, Vec2 glass_hi,
                                float near_z, float far_z) {
    CausticFrame f;
    f.ortho = ortho;
    f.near_z = near_z;
    f.far_z = far_z;
    const float cx = (area_lo.x + area_hi.x) * 0.5f, cy = (area_lo.y + area_hi.y) * 0.5f;
    const float hx = std::max((area_hi.x - area_lo.x) * 0.5f, 1e-6f), hy = std::max((area_hi.y - area_lo.y) * 0.5f, 1e-6f);
    // 視点の座標 → クリップ (y は上下を返す)
    Mat4 proj;
    proj.m[0][0] = 1.0f / hx;
    proj.m[1][1] = -1.0f / hy;
    if (ortho) {
        proj.m[0][3] = -cx / hx;
        proj.m[1][3] = cy / hy;
        proj.m[2][2] = 1.0f / (far_z - near_z);
        proj.m[2][3] = -near_z / (far_z - near_z);
    } else {
        proj.m[0][2] = -cx / hx;
        proj.m[1][2] = cy / hy;
        proj.m[2][2] = far_z / (far_z - near_z);
        proj.m[2][3] = -far_z * near_z / (far_z - near_z);
        proj.m[3][2] = 1.0f;
        proj.m[3][3] = 0.0f;
    }
    f.view_proj = proj * view;
    // 視点の座標の軸 (ワールド)。view は回転と平行移動なので、行がそのまま軸になる
    const auto row = [&](int r) { return Vec3{view.m[r][0], view.m[r][1], view.m[r][2]}; };
    const Vec3 x = row(0), y = row(1), z = row(2);
    f.right = x * hx;
    f.up = -y * hy;
    if (ortho) {
        f.origin = x * (cx - view.m[0][3]) + y * (cy - view.m[1][3]) + z * (near_z - view.m[2][3]);
        f.dir = z;
    } else {
        f.origin = eye;
        f.dir = z + x * cx + y * cy;
    }
    const auto clip_x = [&](float v) { return std::clamp((v - cx) / hx, -1.0f, 1.0f); };
    const auto clip_y = [&](float v) { return std::clamp((cy - v) / hy, -1.0f, 1.0f); };
    f.lo = {clip_x(glass_lo.x), clip_y(glass_hi.y)};
    f.hi = {clip_x(glass_hi.x), clip_y(glass_lo.y)};
    return f;
}

CausticGrid caustic_grid(const CausticFrame& f, int photons) {
    const float w = (f.hi.x - f.lo.x) * length(f.right), h = (f.hi.y - f.lo.y) * length(f.up);
    if (!(w > 0.0f) || !(h > 0.0f) || photons <= 0) return {};
    const float cell = std::sqrt(w * h / static_cast<float>(photons));
    const auto count = [&](float side) { return std::clamp(static_cast<int>(std::lround(side / cell)), 1, 4096); };
    return {count(w), count(h)};
}

PhotonBeam emit_photon(const CausticFrame& f, Vec2 at, Vec2 cell) {
    PhotonBeam b;
    if (f.ortho) {
        b.p = f.origin + f.right * at.x + f.up * at.y;
        b.d = f.dir;
        b.dp = {f.right * cell.x, f.up * cell.y, Vec3{}};
        return b;
    }
    const Vec3 d = f.dir + f.right * at.x + f.up * at.y;
    const float len = length(d);
    b.p = f.origin;
    b.d = d * (1.0f / len);
    const auto turn = [&](Vec3 v) { return (v - b.d * dot(b.d, v)) * (1.0f / len); };
    b.dd = {turn(f.right * cell.x), turn(f.up * cell.y), Vec3{}};
    return b;
}

void photon_travel(PhotonBeam& b, float t, Vec3 face_n) {
    b.p = b.p + b.d * t;
    b.width += b.spread * t;
    float facing = dot(b.d, face_n);
    if (std::fabs(facing) < 0.02f) facing = facing < 0.0f ? -0.02f : 0.02f;
    for (std::size_t k = 0; k < b.dp.size(); ++k) {
        const Vec3 q = b.dp[k] + b.dd[k] * t;
        b.dp[k] = q - b.d * (dot(q, face_n) / facing);
    }
}

std::array<Vec3, 3> photon_bend(const PhotonBeam& b, const RayInstance& instance, const RayTriangle& triangle, const RayCorners& corners, float u, float v,
                                float side) {
    std::array<Vec3, 3> out{};
    const auto row = [&](std::size_t r) { return Vec3{instance.to_object[r][0], instance.to_object[r][1], instance.to_object[r][2]}; };
    const Vec3 rx = row(0), ry = row(1), rz = row(2);
    const Vec3 a = unpack_direction(corners.normal[0]), n1 = unpack_direction(corners.normal[1]) - a, n2 = unpack_direction(corners.normal[2]) - a;
    const auto to_world = [&](Vec3 n) { return rx * n.x + ry * n.y + rz * n.z; };
    const Vec3 n = to_world(a + n1 * u + n2 * v);
    const float len = std::max(length(n), 1e-12f);
    const Vec3 unit = n * (1.0f / len), face = cross(triangle.e1, triangle.e2);
    const float area = std::max(dot(face, face), 1e-20f);
    for (std::size_t k = 0; k < out.size(); ++k) {
        const Vec3 q{dot(rx, b.dp[k]), dot(ry, b.dp[k]), dot(rz, b.dp[k])};
        const float du = dot(cross(q, triangle.e2), face) / area, dv = dot(cross(triangle.e1, q), face) / area;
        const Vec3 turned = to_world(n1 * du + n2 * dv);
        const Vec3 d = (turned - unit * dot(unit, turned)) * (side / len);
        out[k] = d * (kBendMost / std::max(length(d), kBendMost));
    }
    return out;
}

PhotonBeam photon_reflect(const PhotonBeam& in, Vec3 n, const std::array<Vec3, 3>& dn, float roughness) {
    PhotonBeam out = in;
    const float c = dot(in.d, n);
    out.d = in.d - n * (2.0f * c);
    for (std::size_t k = 0; k < dn.size(); ++k) {
        out.dd[k] = in.dd[k] - (dn[k] * c + n * (dot(in.dd[k], n) + dot(in.d, dn[k]))) * 2.0f;
    }
    out.spread = in.spread + 2.0f * roughness * roughness;
    return out;
}

PhotonBeam photon_refract(const PhotonBeam& in, Vec3 n, const std::array<Vec3, 3>& dn, float ior, float dispersion, bool leaving, float roughness,
                          float& reflected) {
    // 屈折した向き = d·eta + n·(eta·cos_i − cos_t)。これを、隣の束との差と、屈折率のずれで微分する (refract_beam の fan と同じ)
    const float eta = leaving ? ior : 1.0f / ior, turn = leaving ? dispersion : -dispersion / (ior * ior);
    const float cos_i = std::clamp(-dot(in.d, n), 0.0f, 1.0f);
    float cos_t = 0.0f;
    reflected = fresnel_dielectric(cos_i, eta, cos_t);
    PhotonBeam out = in;
    out.d = refract_ray(in.d, n, eta, cos_i, cos_t);
    for (std::size_t k = 0; k < dn.size(); ++k) {
        const float de = k == 2 ? turn : 0.0f;
        const float dci = -(dot(in.dd[k], n) + dot(in.d, dn[k]));
        const float dct = -(eta * de * (1.0f - cos_i * cos_i) - eta * eta * cos_i * dci) / std::max(cos_t, 0.05f);
        out.dd[k] = in.d * de + in.dd[k] * eta + dn[k] * (eta * cos_i - cos_t) + n * (de * cos_i + eta * dci - dct);
    }
    out.spread = in.spread * eta + std::fabs(eta * cos_i - cos_t) * roughness * roughness;
    return out;
}

bool caustic_splat(const CausticFrame& f, const PhotonBeam& b, Vec2 from, Vec2 cell, Vec3 weight, int size, float dispersion, CausticSplat& out) {
    const Vec4 c = f.view_proj * Vec4{b.p.x, b.p.y, b.p.z, 1.0f};
    if (!(c.w > 1e-4f)) return false;
    const float x = c.x / c.w, y = c.y / c.w, half = 0.5f * static_cast<float>(size);
    const float inside = std::clamp((1.0f - std::max(std::fabs(x), std::fabs(y))) / kFadeEdge, 0.0f, 1.0f);
    if (inside <= 0.0f) return false;
    out.center = {(1.0f + x) * half, (1.0f - y) * half};
    const auto moved = [&](Vec3 v) {
        const Vec4 q = f.view_proj * Vec4{v.x, v.y, v.z, 0.0f};
        return Vec2{(q.x - x * q.w) / c.w * half, -(q.y - y * q.w) / c.w * half};
    };
    const Vec2 a = moved(b.dp[0]), e = moved(b.dp[1]);
    out.fan = dispersion > 0.0f ? moved(b.dp[2]) : Vec2{};
    const float longest = std::hypot(out.fan.x, out.fan.y);
    if (longest > kSplatMost) out.fan = out.fan * (kSplatMost / longest);
    // 山の広がり (分散行列): 升の形 + ライトの大きさ・粗さのぼけ (円盤の分散 r²/4 = 山の半径² ÷ 10) + 画素の下限 + 分散で分けた間隔
    const float r = kSplatReach * kSplatReach, least = kSplatLeast * kSplatLeast;
    const float bx = b.width * half / (length(f.right) * c.w), by = b.width * half / (length(f.up) * c.w);
    float xx = (a.x * a.x + e.x * e.x) * r + 2.5f * bx * bx + least + out.fan.x * out.fan.x * kFanGap;
    float yy = (a.y * a.y + e.y * e.y) * r + 2.5f * by * by + least + out.fan.y * out.fan.y * kFanGap;
    float xy = (a.x * a.y + e.x * e.y) * r + out.fan.x * out.fan.y * kFanGap;
    if (!std::isfinite(xx + yy + xy)) return false;
    const float shrink = std::min(kSplatMost * kSplatMost / std::max(xx, yy), 1.0f);
    xx *= shrink;
    xy *= shrink;
    yy *= shrink;
    out.axes[0] = std::sqrt(xx);
    out.axes[1] = xy / out.axes[0];
    out.axes[2] = std::sqrt(std::max(yy - out.axes[1] * out.axes[1], least * 0.25f));
    // 束の光の量 ÷ 落ちた所の画素 1 つの光の量。透視では、画素 1 つの受け持つ立体角が端ほど小さい
    float amount = cell.x * cell.y * half * half * inside;
    if (!f.ortho) {
        const float k = ray_length(f, {x, y}) / ray_length(f, from);
        amount *= k * k * k;
    }
    out.color = weight * (amount * 4.0f / (kPi * out.axes[0] * out.axes[2]));
    return true;
}

Vec3 splat_light(const CausticSplat& s, Vec2 at) {
    const auto local = [&](Vec2 v) {
        const float x = v.x / s.axes[0];
        return Vec2{x, (v.y - s.axes[1] * x) / s.axes[2]};
    };
    const auto hill = [](Vec2 q) {
        const float k = std::max(1.0f - q.x * q.x - q.y * q.y, 0.0f);
        return k * k * k;
    };
    const Vec2 q = local(at - s.center);
    if (s.fan.x == 0.0f && s.fan.y == 0.0f) return s.color * hill(q);
    const Vec2 g = local(s.fan);
    Vec3 sum;
    for (int k = 0; k < kSplatTaps; ++k) {
        const float t = (static_cast<float>(k) + 0.5f) / static_cast<float>(kSplatTaps);
        const Vec3 w = crystal_wave(t);
        sum = sum + Vec3{w.x / kCrystalTapSum.x, w.y / kCrystalTapSum.y, w.z / kCrystalTapSum.z} * hill(q - g * crystal_wave_shift(t));
    }
    return mul(s.color, sum);
}

float meet_depth(const CausticFrame& f, Vec3 p, Vec3 d, const std::function<float(Vec2)>& depth) {
    // 束の奥行き − 面の奥行きが 0 になる所を、前の 2 点を結ぶ線で探す。平らな面なら 1〜3 回で当たる
    const float forward = dot(d, f.dir);
    if (forward < 0.05f) return -1.0f;
    const auto over = [&](float t, float& tolerance) {
        const Vec3 at = p + d * t;
        const Vec4 c = f.view_proj * Vec4{at.x, at.y, at.z, 1.0f};
        const Vec2 uv{c.x / c.w, c.y / c.w};
        if (c.w <= 1e-4f || std::fabs(uv.x) > 1.0f || std::fabs(uv.y) > 1.0f) return std::numeric_limits<float>::infinity();
        const float z = f.ortho ? f.near_z + c.z * (f.far_z - f.near_z) : c.w;
        tolerance = z * 2e-4f + 0.05f;
        return z - depth(uv);
    };
    float tolerance = 0.0f, t0 = 0.0f, f0 = over(0.0f, tolerance);
    if (!(f0 < 0.0f) || !std::isfinite(f0)) return -1.0f;
    float t1 = -f0 / forward;
    for (int i = 0; i < kMeetSteps; ++i) {
        const float f1 = over(t1, tolerance);
        if (!std::isfinite(f1)) return -1.0f;
        if (std::fabs(f1) < tolerance) return t1;
        const float slope = (f1 - f0) / (t1 - t0);
        if (!(slope > 1e-4f)) return -1.0f;
        t0 = t1;
        f0 = f1;
        t1 = std::max(t1 - f1 / slope, 0.0f);
        if (t1 == t0) return -1.0f;
    }
    return -1.0f;
}

void trace_photon(const PhotonScene& scene, const CausticFrame& frame, Vec2 at, Vec2 cell, float light_radius, const CausticQuality& quality,
                  std::vector<CausticSplat>& splats) {
    struct Branch {
        PhotonBeam beam;
        Vec3 weight{1.0f, 1.0f, 1.0f};
        Vec3 medium{1.0f, 1.0f, 1.0f};  // 今通っているガラスの、通った長さで染まる色
        bool inside = false;
        float dispersion = 0.0f;
    };
    Branch stack[kStack];
    int waiting = 0;
    Branch now;
    now.beam = emit_photon(frame, at, cell);
    bool passed = false, alive = true;  // passed: ガラスを通ったか
    float start = 0.0f;                 // 前に当たった所より先だけを調べる
    for (int step = 0; step < quality.rays * 2 && (alive || waiting > 0); ++step) {
        if (!alive) {
            now = stack[--waiting];
            alive = true;
        }
        const RayHit hit = trace_ray(scene.rays, now.beam.p + now.beam.d * start, now.beam.d, 0.0f, std::numeric_limits<float>::max());
        if (!hit.hit()) {
            alive = false;
            start = 0.0f;
            continue;
        }
        const RayInstance& instance = scene.rays.instances[hit.instance];
        const RayTriangle& triangle = scene.rays.triangles[hit.triangle];
        const PhotonSurface s = scene.surface(hit);
        const float t = start + hit.t;
        const float offset = 1e-5f * (length(now.beam.p) + t) + 1e-3f;
        if ((instance.flags & kRayCastsShadow) == 0u || !s.glass) {
            // 影を落とさないガラスは無いものとする。影を落とさないふつうの物は、光を受けて、後ろへも通す
            if (!s.glass && passed) {
                PhotonBeam landed = now.beam;
                photon_travel(landed, t, ray_face_normal(instance, triangle));
                CausticSplat splat;
                Vec3 weight = now.weight;
                if (now.inside) weight = mul(weight, glass_absorption(now.medium, t));
                if (caustic_splat(frame, landed, at, cell, weight, quality.map, now.dispersion, splat)) splats.push_back(splat);
            }
            if ((instance.flags & kRayCastsShadow) == 0u) {
                start = t + offset;
            } else {
                alive = false;
                start = 0.0f;
            }
            continue;
        }
        start = 0.0f;
        const Vec3 outward = ray_face_normal(instance, triangle);
        const bool back = passed && dot(now.beam.d, outward) > 0.0f;
        const float side = dot(now.beam.d, outward) > 0.0f ? -1.0f : 1.0f;
        const Vec3 ng = outward * side;
        Vec3 n = ray_smooth_normal(instance, scene.corners[hit.triangle], hit.u, hit.v) * side;
        const float facing = -dot(n, now.beam.d);
        if (facing < 0.02f) n = normalize(n - now.beam.d * (0.02f - facing));
        if (!passed) now.beam.spread = frame.ortho ? light_radius : light_radius / std::max(t, 1.0f);
        const float before = now.beam.width;
        photon_travel(now.beam, t, ng);
        if (!passed) now.beam.width = before;  // ライトからここまでは広がらない
        if (now.inside) now.weight = mul(now.weight, glass_absorption(now.medium, t));
        const std::array<Vec3, 3> dn = photon_bend(now.beam, instance, triangle, scene.corners[hit.triangle], hit.u, hit.v, side);
        float reflected = 0.0f;
        Branch through = now, bounced = now;
        through.beam = photon_refract(now.beam, n, dn, s.ior, s.dispersion, back, s.roughness, reflected);
        through.beam.d = keep_side(through.beam.d, -ng);
        through.beam.p = now.beam.p - ng * offset;
        through.weight = now.weight * (1.0f - reflected);
        through.dispersion = std::max(now.dispersion, s.dispersion);
        through.inside = false;
        if (!back) {
            through.weight = through.weight * s.enter;
            if (s.volume) {
                through.inside = true;
                through.medium = s.color;
            } else {
                through.weight = mul(through.weight, s.color);
            }
        }
        bounced.beam = photon_reflect(now.beam, n, dn, s.roughness);
        bounced.beam.d = keep_side(bounced.beam.d, ng);
        bounced.beam.p = now.beam.p + ng * offset;
        bounced.weight = now.weight * reflected;
        passed = true;
        const bool leave = peak(through.weight) >= peak(bounced.weight);
        const Branch& other = leave ? bounced : through;
        if (peak(other.weight) > quality.least && waiting < kStack) stack[waiting++] = other;
        now = leave ? through : bounced;
        alive = peak(now.weight) > quality.least * 0.5f;
    }
}

std::vector<Vec3> render_caustics(const PhotonScene& scene, const CausticFrame& frame, float light_radius, const CausticQuality& quality) {
    std::vector<Vec3> map(static_cast<std::size_t>(quality.map) * static_cast<std::size_t>(quality.map));
    const CausticGrid grid = caustic_grid(frame, quality.photons);
    if (grid.x <= 0 || grid.y <= 0) return map;
    const Vec2 cell{(frame.hi.x - frame.lo.x) / static_cast<float>(grid.x), (frame.hi.y - frame.lo.y) / static_cast<float>(grid.y)};
    std::vector<CausticSplat> splats;
    for (int j = 0; j < grid.y; ++j) {
        for (int i = 0; i < grid.x; ++i) {
            splats.clear();
            const Vec2 at{frame.lo.x + cell.x * (static_cast<float>(i) + 0.5f), frame.lo.y + cell.y * (static_cast<float>(j) + 0.5f)};
            trace_photon(scene, frame, at, cell, light_radius, quality, splats);
            for (const CausticSplat& s : splats) {
                const float rx = s.axes[0] + 1.5f * std::fabs(s.fan.x), ry = std::hypot(s.axes[1], s.axes[2]) + 1.5f * std::fabs(s.fan.y);
                const auto from = [&](float v) { return std::clamp(static_cast<int>(std::floor(v)), 0, quality.map - 1); };
                for (int y = from(s.center.y - ry); y <= from(s.center.y + ry); ++y) {
                    for (int x = from(s.center.x - rx); x <= from(s.center.x + rx); ++x) {
                        Vec3& px = map[static_cast<std::size_t>(y) * static_cast<std::size_t>(quality.map) + static_cast<std::size_t>(x)];
                        px = px + splat_light(s, {static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f});
                    }
                }
            }
        }
    }
    return map;
}

}  // namespace text3d
