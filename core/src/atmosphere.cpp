#include "text3d/atmosphere.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <mutex>
#include <vector>

#include "text3d/parallel.hpp"

namespace text3d {

namespace {

constexpr float kPi = 3.14159265358979f;
// 長さは km
constexpr float kGround = 6360.0f;  // 地球の半径
constexpr float kTop = 100.0f;      // 大気の厚さ
constexpr float kEye = 0.05f;       // 目の高さ
// 地表での 1 km あたりの割合 (赤・緑・青)
constexpr Vec3 kRayleigh{5.802e-3f, 13.558e-3f, 33.1e-3f};
constexpr float kMieScatter = 3.996e-3f, kMieAbsorb = 4.40e-3f;
constexpr Vec3 kOzone{0.650e-3f, 1.881e-3f, 0.085e-3f};
constexpr float kMieG = 0.8f;  // もやが前へ散らす強さ
// 大気の外の太陽の光 (ライトの単位)。晴れた昼に、日なたの白い面がおよそ 1 になるように決めた
constexpr float kSun = 1.35f;
// 空の明るさの倍率。本物の比 (日なたは空の光の約 5 倍) だと日かげが暗すぎるので、空を持ち上げる
constexpr float kSkyGain = 2.3f;
// 円盤の明るさの上限 (太陽の光の倍率)。本物は桁違いに明るいが、映り込みがちらつく
constexpr float kDisc = 60.0f;
// 円盤が届ける光の上限 (太陽の光に対する割合)。光はライトとして別に届くので、大きな円盤ほど暗くして二重に照らさない
constexpr float kDiscShare = 0.25f;
constexpr float kSunRadius = 0.0047f;  // 本物の太陽の見かけの半径 (rad)
constexpr float kSunAzimuth = 39.3f;  // 回転 0 での太陽の方位 (度。手前から左へ)。既定のキーライトと同じ

// 太陽が低いときに明るくする倍率。本物は日の入りから夜までに桁違いに暗くなるので、目が慣れる分だけ持ち上げる
float adapted(float elevation) {
    const float t = std::clamp((10.0f - elevation) / 22.0f, 0.0f, 1.0f), s = t * t * (3.0f - 2.0f * t);
    return 1.0f + 9.0f * s * s;
}

Vec3 lerp(Vec3 a, Vec3 b, float t) { return a + (b - a) * t; }
Vec3 mul(Vec3 a, Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
Vec3 exp3(Vec3 v) { return {std::exp(v.x), std::exp(v.y), std::exp(v.z)}; }
float unit_clamp(float v) { return std::clamp(v, 0.0f, 1.0f); }
float smooth(float a, float b, float x) {
    const float t = unit_clamp((x - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}

struct Medium {
    Vec3 rayleigh;    // 散らばる割合
    float mie = 0.0f;
    Vec3 extinction;  // 減る割合 (散らばる + 吸収)
};
Medium medium_at(const Atmosphere& a, float height) {
    const float h = std::max(height, 0.0f);
    Medium m;
    m.rayleigh = kRayleigh * (std::exp(-h / 8.0f) * a.air);
    const float d = std::exp(-h / 1.2f) * a.dust;
    m.mie = kMieScatter * d;
    const float o = std::max(0.0f, 1.0f - std::abs(h - 25.0f) / 15.0f) * a.ozone;
    m.extinction = m.rayleigh + Vec3{1.0f, 1.0f, 1.0f} * ((kMieScatter + kMieAbsorb) * d) + kOzone * o;
    return m;
}

// 中心からの距離 r・上向きとの cos が mu の線が、半径 to の球を出るまでの長さ
float distance_to_sphere(float r, float mu, float to) {
    return -r * mu + std::sqrt(std::max(r * r * (mu * mu - 1.0f) + to * to, 0.0f));
}
// 高さ h から見た地平線の、上向きとの cos
float horizon_cos(float h) {
    const float s = kGround / (kGround + std::max(h, 0.0f));
    return -std::sqrt(std::max(1.0f - s * s, 0.0f));
}

// 大気の値 (空気・もや・オゾン・地面の色) だけで決まる表。太陽の高さを変えても使い回す
class AirTables {
public:
    explicit AirTables(const Atmosphere& a) : params_(a) {
        transmittance_.resize(kTh * kTm);
        parallel_for(kTh, [&](std::size_t i) {
            const float h = height_of(static_cast<int>(i), kTh);
            for (int j = 0; j < kTm; ++j) {
                const float x = static_cast<float>(j) / static_cast<float>(kTm - 1);
                const float lo = horizon_cos(h);
                transmittance_[i * kTm + static_cast<std::size_t>(j)] = integrate(h, lo + (1.0f - lo) * x * x);
            }
        });
        multi_.resize(kMh * kMm);
        parallel_for(kMh * kMm, [&](std::size_t i) {
            const float h = std::max(height_of(static_cast<int>(i / kMm), kMh), 0.01f);
            multi_[i] = scatter_many(h, -1.0f + 2.0f * static_cast<float>(i % kMm) / static_cast<float>(kMm - 1));
        });
    }
    bool same_air(const Atmosphere& a) const {
        return a.air == params_.air && a.dust == params_.dust && a.ozone == params_.ozone && a.ground.x == params_.ground.x &&
               a.ground.y == params_.ground.y && a.ground.z == params_.ground.z;
    }
    // 高さ h から、上向きとの cos が mu の太陽の光が届く割合。半径 radius (rad) の円盤が地平線に隠れていくほど減り、隠れれば 0
    Vec3 sun(float h, float mu, float radius = kSunRadius) const {
        const float over = mu - horizon_cos(h);
        const float shown = smooth(-radius, radius, over);
        return shown > 0.0f ? through(h, mu) * shown : Vec3{};
    }
    // 上と同じで、円盤が隠れる分は入れない (円盤を描く色)。地平線より下は地平線の値
    Vec3 through(float h, float mu) const {
        const float lo = horizon_cos(h);
        return read(transmittance_, kTh, kTm, h, std::sqrt(unit_clamp((mu - lo) / (1.0f - lo))));
    }
    // 高さ h の点に、2 回目からあとに散らばって届く光 (太陽の光を 1 として。向きによらない)
    Vec3 multi(float h, float mu) const { return read(multi_, kMh, kMm, h, unit_clamp(mu * 0.5f + 0.5f)); }

private:
    static constexpr int kTh = 32, kTm = 96, kMh = 12, kMm = 24;
    static float height_of(int i, int n) {
        const float t = static_cast<float>(i) / static_cast<float>(n - 1);
        return kTop * t * t;
    }
    static Vec3 read(const std::vector<Vec3>& t, int rows, int columns, float h, float x) {
        const float y = std::sqrt(unit_clamp(h / kTop)) * static_cast<float>(rows - 1), u = x * static_cast<float>(columns - 1);
        const int y0 = std::min(static_cast<int>(y), rows - 2), x0 = std::min(static_cast<int>(u), columns - 2);
        const auto at = [&](int r, int c) { return t[static_cast<std::size_t>(r * columns + c)]; };
        const float fx = u - static_cast<float>(x0), fy = y - static_cast<float>(y0);
        return lerp(lerp(at(y0, x0), at(y0, x0 + 1), fx), lerp(at(y0 + 1, x0), at(y0 + 1, x0 + 1), fx), fy);
    }
    Vec3 integrate(float h, float mu) const {
        const float r = kGround + h, length = distance_to_sphere(r, mu, kGround + kTop);
        constexpr int kSteps = 40;
        Vec3 sum{};
        float before = 0.0f;
        for (int k = 1; k <= kSteps; ++k) {
            const float t = static_cast<float>(k) / static_cast<float>(kSteps), end = length * t * t;  // 近くほど細かく
            const float mid = 0.5f * (before + end);
            sum = sum + medium_at(params_, std::sqrt(r * r + mid * mid + 2.0f * r * mu * mid) - kGround).extinction * (end - before);
            before = end;
        }
        return exp3(sum * -1.0f);
    }
    // Hillaire 2020 の式 5〜10: 全方向から来る 2 回目の光 L と、散らばり続ける割合 f から L / (1 - f)
    Vec3 scatter_many(float h, float sun_mu) const {
        constexpr int kDirections = 48, kSteps = 16;
        const float sun_s = std::sqrt(std::max(1.0f - sun_mu * sun_mu, 0.0f)), r = kGround + h;
        Vec3 second{}, again{};
        for (int i = 0; i < kDirections; ++i) {
            // 球の上に均等な点 (黄金角)
            const float mu = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / static_cast<float>(kDirections);
            const float s = std::sqrt(std::max(1.0f - mu * mu, 0.0f)), dir_x = s * std::cos(2.39996323f * static_cast<float>(i));
            const bool hits = mu < horizon_cos(h);
            const float length = hits ? -r * mu - std::sqrt(std::max(r * r * (mu * mu - 1.0f) + kGround * kGround, 0.0f))
                                      : distance_to_sphere(r, mu, kGround + kTop);
            Vec3 passed{1.0f, 1.0f, 1.0f};
            float before = 0.0f;
            const auto sun_cos_at = [&](float t) {
                const float x = dir_x * t, y = r + mu * t, z2 = (s * s - dir_x * dir_x) * t * t;
                const float radius = std::sqrt(x * x + y * y + z2);
                return Vec2{radius - kGround, (x * sun_s + y * sun_mu) / radius};
            };
            for (int k = 1; k <= kSteps; ++k) {
                const float t = static_cast<float>(k) / static_cast<float>(kSteps), end = length * t * t;
                const Vec2 p = sun_cos_at(0.5f * (before + end));
                const Medium m = medium_at(params_, p.x);
                const Vec3 step = exp3(m.extinction * -(end - before));
                const Vec3 scatter = m.rayleigh + Vec3{1.0f, 1.0f, 1.0f} * m.mie;
                const Vec3 light = sun(p.x, p.y);
                const auto add = [&](float sc, float ex, float st, float ps, float li, float& a, float& b) {
                    const float w = ex > 0.0f ? sc * (1.0f - st) / ex * ps : 0.0f;
                    a += w * li / (4.0f * kPi);
                    b += w;
                };
                add(scatter.x, m.extinction.x, step.x, passed.x, light.x, second.x, again.x);
                add(scatter.y, m.extinction.y, step.y, passed.y, light.y, second.y, again.y);
                add(scatter.z, m.extinction.z, step.z, passed.z, light.z, second.z, again.z);
                passed = mul(passed, step);
                before = end;
            }
            if (hits) {
                const Vec2 p = sun_cos_at(length);
                second = second + mul(mul(passed, params_.ground), sun(0.0f, p.y)) * (std::max(p.y, 0.0f) / kPi);
            }
        }
        second = second * (1.0f / kDirections);
        again = again * (1.0f / kDirections);
        const auto endless = [](float l, float f) { return l / std::max(1.0f - f, 0.05f); };
        return {endless(second.x, again.x), endless(second.y, again.y), endless(second.z, again.z)};
    }

    Atmosphere params_;
    std::vector<Vec3> transmittance_, multi_;
};

// 最後に使った表 (太陽の高さのアニメでは同じ表を使う)
std::shared_ptr<const AirTables> air_tables(const Atmosphere& a) {
    static std::mutex mutex;
    static std::shared_ptr<const AirTables> last;
    const std::lock_guard lock(mutex);
    if (!last || !last->same_air(a)) last = std::make_shared<const AirTables>(a);
    return last;
}

float phase_rayleigh(float c) { return 3.0f / (16.0f * kPi) * (1.0f + c * c); }
float phase_mie(float c) {
    constexpr float g = kMieG, g2 = g * g;
    const float d = 1.0f + g2 - 2.0f * g * c;
    return 3.0f / (8.0f * kPi) * (1.0f - g2) * (1.0f + c * c) / ((2.0f + g2) * d * std::sqrt(d));
}

}  // namespace

Atmosphere sanitized(const Atmosphere& a) {
    const auto number = [](float v, float fallback, float lo, float hi) { return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback; };
    const Atmosphere d;
    Atmosphere o;
    o.sun_elevation = number(a.sun_elevation, d.sun_elevation, -90.0f, 90.0f);
    o.sun_size = number(a.sun_size, d.sun_size, 0.0f, 90.0f);
    o.air = number(a.air, 1.0f, 0.0f, 10.0f);
    o.dust = number(a.dust, 1.0f, 0.0f, 100.0f);
    o.ozone = number(a.ozone, 1.0f, 0.0f, 10.0f);
    o.ground = {number(a.ground.x, d.ground.x, 0.0f, 1.0f), number(a.ground.y, d.ground.y, 0.0f, 1.0f), number(a.ground.z, d.ground.z, 0.0f, 1.0f)};
    return o;
}

Vec3 atmosphere_sun_direction(const Atmosphere& a) {
    const float el = degrees_to_radians(sanitized(a).sun_elevation), az = degrees_to_radians(kSunAzimuth);
    return {-std::cos(el) * std::sin(az), -std::sin(el), -std::cos(el) * std::cos(az)};
}

Vec3 atmosphere_sun_light(const Atmosphere& in) {
    const Atmosphere a = sanitized(in);
    const float radius = std::max(degrees_to_radians(a.sun_size) * 0.5f, kSunRadius);
    return air_tables(a)->sun(kEye, std::sin(degrees_to_radians(a.sun_elevation)), radius) * (kSun * adapted(a.sun_elevation));
}

AtmosphereSky::AtmosphereSky(const Atmosphere& in) {
    static std::atomic<std::uint64_t> next_id{1};
    id_ = next_id.fetch_add(1);
    const Atmosphere params = sanitized(in);
    const std::shared_ptr<const AirTables> air = air_tables(params);
    const float strength = kSun * adapted(params.sun_elevation);
    Drawing& d = drawing_;
    d.sun = atmosphere_sun_direction(params);
    d.sun_side = {-std::sin(degrees_to_radians(kSunAzimuth)), -std::cos(degrees_to_radians(kSunAzimuth))};
    d.gain = strength * kPi * kSkyGain;  // 太陽の光 (照度) = 明るさの単位 × π
    const float sun_el = degrees_to_radians(params.sun_elevation);
    if (const float radius = degrees_to_radians(params.sun_size) * 0.5f; radius > 0.0f) {
        const float solid_angle = 2.0f * kPi * (1.0f - std::cos(radius));
        d.disc = air->through(kEye, std::sin(sun_el)) * (strength * std::min(kDisc, kDiscShare * kPi / std::max(solid_angle, 1e-6f)));
        d.disc_radius = 2.0f * std::sin(radius * 0.5f);
    }
    const float sun_up = std::sin(sun_el), sun_side = std::cos(sun_el);
    table_.resize(static_cast<std::size_t>(kRows * kColumns));
    constexpr float r = kGround + kEye;
    parallel_for(static_cast<std::size_t>(kRows), [&](std::size_t row) {
        const float v = static_cast<float>(row) / static_cast<float>(kRows - 1);
        const float el = v * v * kPi * 0.5f, up = std::sin(el), side = std::cos(el);
        const float length = distance_to_sphere(r, up, kGround + kTop);
        for (int c = 0; c < kColumns; ++c) {
            const float az = static_cast<float>(c) / static_cast<float>(kColumns - 1) * kPi, along = std::cos(az) * side;
            Entry e{};
            Vec3 passed{1.0f, 1.0f, 1.0f};
            float before = 0.0f;
            constexpr int kSteps = 32;
            for (int k = 1; k <= kSteps; ++k) {
                const float t = static_cast<float>(k) / static_cast<float>(kSteps), end = length * t * t;
                const float mid = 0.5f * (before + end);
                const float radius = std::sqrt(r * r + mid * mid + 2.0f * r * up * mid), h = radius - kGround;
                const float mu = (along * mid * sun_side + (r + up * mid) * sun_up) / radius;
                const Medium m = medium_at(params, h);
                const Vec3 step = exp3(m.extinction * -(end - before));
                const Vec3 light = air->sun(h, mu), many = air->multi(h, mu);
                const auto add = [&](float ray, float ex, float st, float ps, float li, float mu_many, float& er, float& em, float& eu) {
                    const float w = ex > 0.0f ? (1.0f - st) / ex * ps : 0.0f;
                    er += w * ray * li;
                    em += w * m.mie * li;
                    eu += w * (ray + m.mie) * mu_many;
                };
                add(m.rayleigh.x, m.extinction.x, step.x, passed.x, light.x, many.x, e.rayleigh.x, e.mie.x, e.multi.x);
                add(m.rayleigh.y, m.extinction.y, step.y, passed.y, light.y, many.y, e.rayleigh.y, e.mie.y, e.multi.y);
                add(m.rayleigh.z, m.extinction.z, step.z, passed.z, light.z, many.z, e.rayleigh.z, e.mie.z, e.multi.z);
                passed = mul(passed, step);
                before = end;
            }
            table_[row * static_cast<std::size_t>(kColumns) + static_cast<std::size_t>(c)] = e;
        }
    });
    // 地面: 太陽の光 + 空全体から届く光
    Vec3 sky_light{};
    constexpr int kUp = 12, kAround = 24;
    for (int i = 0; i < kUp; ++i) {
        // 水平な面への重み (cos) が均等になる高さ
        const float up = std::sqrt((static_cast<float>(i) + 0.5f) / static_cast<float>(kUp)), side = std::sqrt(1.0f - up * up);
        for (int k = 0; k < kAround; ++k) {
            const float az = (static_cast<float>(k) + 0.5f) / static_cast<float>(kAround) * 2.0f * kPi;
            sky_light = sky_light + radiance({side * std::sin(az), -up, -side * std::cos(az)});
        }
    }
    sky_light = sky_light * (1.0f / static_cast<float>(kUp * kAround));  // = 照度 / π
    d.ground = mul(params.ground, atmosphere_sun_light(params) * std::max(sun_up, 0.0f) + sky_light);
    d.haze = medium_at(params, 0.0f).extinction * kEye;
}

AtmosphereSky::Row AtmosphereSky::row(float elevation) const {
    const float y = std::sqrt(unit_clamp(elevation / (kPi * 0.5f))) * static_cast<float>(kRows - 1);
    const int y0 = std::min(static_cast<int>(y), kRows - 2);
    const float f = y - static_cast<float>(y0);
    Row out;
    for (int c = 0; c < kColumns; ++c) {
        const Entry &a = table_[static_cast<std::size_t>(y0 * kColumns + c)], &b = table_[static_cast<std::size_t>((y0 + 1) * kColumns + c)];
        out[static_cast<std::size_t>(c)] = {lerp(a.rayleigh, b.rayleigh, f), lerp(a.mie, b.mie, f), lerp(a.multi, b.multi, f)};
    }
    return out;
}

float AtmosphereSky::azimuth(Vec3 dir) const {
    if (dir.x == 0.0f && dir.z == 0.0f) return 0.0f;
    const Vec2 s = drawing_.sun_side;
    return std::atan2(std::abs(dir.x * s.y - dir.z * s.x), dir.x * s.x + dir.z * s.y);
}

Vec3 AtmosphereSky::sky(const Row& row, float azimuth, float cos_sun) const {
    const float x = unit_clamp(azimuth / kPi) * static_cast<float>(kColumns - 1);
    const int x0 = std::min(static_cast<int>(x), kColumns - 2);
    const float f = x - static_cast<float>(x0);
    const Entry &a = row[static_cast<std::size_t>(x0)], &b = row[static_cast<std::size_t>(x0 + 1)];
    return (lerp(a.rayleigh, b.rayleigh, f) * phase_rayleigh(cos_sun) + lerp(a.mie, b.mie, f) * phase_mie(cos_sun) +
            lerp(a.multi, b.multi, f)) * drawing_.gain;
}

// 地面は遠いほど (地平線に近いほど) 地平線の空の色にかすむ。down: 向きの下向きの成分
Vec3 AtmosphereSky::ground(Vec3 horizon, float down) const {
    const Vec3 seen = exp3(drawing_.haze * (-1.0f / std::max(down, 1e-4f)));
    return mul(drawing_.ground, seen) + mul(horizon, Vec3{1.0f, 1.0f, 1.0f} - seen);
}

Vec3 AtmosphereSky::radiance(Vec3 dir) const {
    const float az = azimuth(dir);
    const Vec3 sun = drawing_.sun;
    if (dir.y <= 0.0f) return sky(row(std::atan2(-dir.y, std::hypot(dir.x, dir.z))), az, std::clamp(dot(dir, sun), -1.0f, 1.0f));
    // 真横を見たときの太陽との角度
    return ground(sky(row(0.0f), az, std::cos(az) * std::hypot(sun.x, sun.z)), dir.y);
}

float AtmosphereSky::disc_cover(float pixel) const {
    const float r = drawing_.disc_radius / std::max(drawing_.disc_radius, pixel * 0.5f);
    return r * r;
}

float AtmosphereSky::disc_edge(float away, float pixel) const {
    const float half = std::max(drawing_.disc_radius, pixel * 0.5f);
    return 1.0f - smooth(half - pixel * 0.5f, half + pixel * 0.5f, away);
}

Vec3 AtmosphereSky::pixel(Vec3 dir, float pixel, float scale) const {
    pixel = std::max(pixel, 1e-6f);
    scale = std::max(scale, 1e-3f);
    const Vec3 sky = radiance(dir);
    const float shown = disc_edge(length(dir - drawing_.sun), pixel) * unit_clamp(0.5f - dir.y / pixel);
    if (shown <= 0.0f) return sky;
    // 明るさを 0〜1 に縮めてから混ぜて戻す (1 画素の中の円盤の割合 = 画面に出る明るさの割合)
    const auto peak = [](Vec3 c) { return std::max({c.x, c.y, c.z}); };
    const auto fit = [&](Vec3 c) { return c * (scale / (1.0f + peak(c) * scale)); };
    const Vec3 mixed = lerp(fit(sky), fit(sky + drawing_.disc * disc_cover(pixel)), shown);
    return mixed * (1.0f / ((1.0f - peak(mixed)) * scale));
}

EnvImage AtmosphereSky::image(int width) const {
    EnvImage img;
    img.width = std::max(2, width & ~1);
    img.height = img.width / 2;
    img.texels.resize(static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height));
    const float texel = 2.0f * kPi / static_cast<float>(img.width);
    const Vec3 sun = drawing_.sun;
    const float sun_side = std::hypot(sun.x, sun.z), sun_up = -sun.y;
    std::vector<float> azimuths(static_cast<std::size_t>(img.width));
    std::vector<Vec3> horizon(azimuths.size());
    const Row level = row(0.0f);
    for (std::size_t x = 0; x < azimuths.size(); ++x) {
        azimuths[x] = azimuth(equirect_to_direction((static_cast<float>(x) + 0.5f) / static_cast<float>(img.width), 0.5f));
        horizon[x] = sky(level, azimuths[x], std::cos(azimuths[x]) * sun_side);
    }
    // 円盤の縁 (向きの差の長さ) を cos にしたもの
    const float edge = std::max(drawing_.disc_radius, texel * 0.5f) + texel * 0.5f;
    const float disc_cos = drawing_.disc_radius > 0.0f ? 1.0f - 0.5f * edge * edge : 2.0f;
    const Vec3 disc = drawing_.disc * disc_cover(texel);
    parallel_for(static_cast<std::size_t>(img.height), [&](std::size_t y) {
        const float elevation = (0.5f - (static_cast<float>(y) + 0.5f) / static_cast<float>(img.height)) * kPi;
        Vec3* out = &img.texels[y * static_cast<std::size_t>(img.width)];
        if (elevation < 0.0f) {
            for (std::size_t x = 0; x < azimuths.size(); ++x) out[x] = ground(horizon[x], -std::sin(elevation));
            return;
        }
        const Row at = row(elevation);
        const float up = std::sin(elevation) * sun_up, side = std::cos(elevation) * sun_side;
        for (std::size_t x = 0; x < azimuths.size(); ++x) {
            const float c = std::clamp(up + side * std::cos(azimuths[x]), -1.0f, 1.0f);
            out[x] = sky(at, azimuths[x], c);
            if (c > disc_cos) out[x] = out[x] + disc * disc_edge(std::sqrt(2.0f - 2.0f * c), texel);
        }
    });
    return img;
}

EnvImage make_atmosphere_environment(const Atmosphere& a, int width) { return AtmosphereSky(a).image(width); }

AtmosphereEnvironment::AtmosphereEnvironment(const Atmosphere& a) : sky(a), mips(prefilter_environment(sky.image(1024), 6, 64, 128)) {}

std::shared_ptr<const AtmosphereEnvironment> shared_atmosphere_environment(const Atmosphere& in) {
    struct Entry {
        Atmosphere params;
        std::shared_ptr<const AtmosphereEnvironment> env;
    };
    static std::mutex mutex;
    static std::vector<Entry> recent;  // 後ろほど新しい
    const Atmosphere a = sanitized(in);
    const std::lock_guard lock(mutex);
    const auto found = std::find_if(recent.begin(), recent.end(), [&](const Entry& e) { return e.params == a; });
    if (found != recent.end()) {
        std::rotate(found, found + 1, recent.end());
    } else {
        auto env = std::make_shared<const AtmosphereEnvironment>(a);
        if (recent.size() >= 4) recent.erase(recent.begin());
        recent.push_back({a, std::move(env)});
    }
    return recent.back().env;
}

}  // namespace text3d
