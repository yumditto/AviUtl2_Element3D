#include "text3d/environment.hpp"

#include <atomic>
#include <sstream>

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "image_shrink.hpp"
#include "text3d/atmosphere.hpp"
#include "text3d/parallel.hpp"

namespace text3d {

namespace {

constexpr float kPi = 3.14159265358979f;

float smoothstep(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

Vec3 lerp(Vec3 a, Vec3 b, float t) { return a + (b - a) * t; }

// 長方形のソフトボックス: 方位 az と高さ up (どちらも -1〜1) の範囲を、ぼかし w で切り抜く
float soft_rect(float az, float up, float az0, float az1, float up0, float up1, float w) {
    return smoothstep(az0 - w, az0 + w, az) * (1.0f - smoothstep(az1 - w, az1 + w, az)) *
           smoothstep(up0 - w, up0 + w, up) * (1.0f - smoothstep(up1 - w, up1 + w, up));
}

// Hammersley 点列 (van der Corput 数列)
float radical_inverse(std::uint32_t bits) {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return static_cast<float>(bits) * 2.3283064365386963e-10f;
}

// N を z 軸とした局所座標系の 2 軸
void tangent_frame(Vec3 n, Vec3& t, Vec3& b) {
    const Vec3 up = std::fabs(n.z) < 0.999f ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
    t = normalize(cross(up, n));
    b = cross(n, t);
}

struct LobeSample {
    Vec3 h;     // 局所座標の半ベクトル (z = 法線)
    float mip;  // 読むピラミッドのレベル
};

}  // namespace

Vec3 EnvImage::sample_uv(float u, float v) const {
    if (texels.empty()) return {};
    const float fx = u * static_cast<float>(width) - 0.5f;
    const float fy = std::clamp(v * static_cast<float>(height) - 0.5f, 0.0f, static_cast<float>(height - 1));
    const float x0f = std::floor(fx);
    const float y0f = std::floor(fy);
    const float tx = fx - x0f;
    const float ty = fy - y0f;
    auto wrap = [this](int x) { return ((x % width) + width) % width; };
    const int x0 = wrap(static_cast<int>(x0f));
    const int x1 = wrap(static_cast<int>(x0f) + 1);
    const int y0 = static_cast<int>(y0f);
    const int y1 = std::min(y0 + 1, height - 1);
    const Vec3 top = lerp(at(x0, y0), at(x1, y0), tx);
    const Vec3 bottom = lerp(at(x0, y1), at(x1, y1), tx);
    return lerp(top, bottom, ty);
}

Vec3 EnvImage::sample(Vec3 dir) const {
    const Vec2 uv = direction_to_equirect(dir);
    return sample_uv(uv.x, uv.y);
}

Vec2 direction_to_equirect(Vec3 dir) {
    const Vec3 d = normalize(dir);
    const float up = std::clamp(-d.y, -1.0f, 1.0f);
    const float az = std::atan2(d.x, -d.z);  // 0 = 視点の方向、+ = 右
    return {az / (2.0f * kPi) + 0.5f, std::acos(up) / kPi};
}

Vec3 equirect_to_direction(float u, float v) {
    const float az = (u - 0.5f) * 2.0f * kPi;
    const float th = v * kPi;
    const float r = std::sin(th);
    return {r * std::sin(az), -std::cos(th), -r * std::cos(az)};
}

Vec3 rotate_environment_direction(Vec3 d, float degrees) {
    const float rad = degrees_to_radians(degrees);
    const float s = std::sin(rad);
    const float c = std::cos(rad);
    return {c * d.x + s * d.z, d.y, -s * d.x + c * d.z};
}

namespace {
float luminance(Vec3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }
}  // namespace

EnvAdjust sanitized(const EnvAdjust& a) {
    const auto number = [](float v, float fallback, float lo, float hi) { return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback; };
    EnvAdjust o;
    o.tilt_x = std::isfinite(a.tilt_x) ? a.tilt_x : 0.0f;
    o.tilt_z = std::isfinite(a.tilt_z) ? a.tilt_z : 0.0f;
    o.reflection = number(a.reflection, 1.0f, 0.0f, 100.0f);
    o.diffuse = number(a.diffuse, 1.0f, 0.0f, 100.0f);
    o.tint = {number(a.tint.x, 1.0f, 0.0f, 100.0f), number(a.tint.y, 1.0f, 0.0f, 100.0f), number(a.tint.z, 1.0f, 0.0f, 100.0f)};
    o.saturation = number(a.saturation, 1.0f, 0.0f, 10.0f);
    o.contrast = number(a.contrast, 1.0f, 0.0f, 10.0f);
    return o;
}

Mat3 environment_tilt(const EnvAdjust& a) { return transpose(rotation_xyz(a.tilt_x, 0.0f, a.tilt_z)); }

Vec3 environment_direction(Vec3 dir, float rotation_deg, const EnvAdjust& a) {
    const Vec3 d = rotate_environment_direction(dir, rotation_deg);
    return a.tilts() ? environment_tilt(a) * d : d;
}

Vec3 environment_world_direction(Vec3 dir, float rotation_deg, const EnvAdjust& a) {
    return rotate_environment_direction(a.tilts() ? transpose(environment_tilt(a)) * dir : dir, -rotation_deg);
}

Vec3 adjust_environment_color(Vec3 c, const EnvAdjust& a, float average) {
    if (!a.colors()) return c;
    const float ratio = std::max(luminance(c), 1e-4f) / std::max(average, 1e-4f);
    c = c * std::min(std::pow(ratio, a.contrast - 1.0f), kEnvContrastGain);
    const float l = luminance(c);
    c = lerp(Vec3{l, l, l}, c, a.saturation);
    return {std::max(c.x, 0.0f) * a.tint.x, std::max(c.y, 0.0f) * a.tint.y, std::max(c.z, 0.0f) * a.tint.z};
}

bool view_rays(const Mat4& view_proj, float env_rotation_deg, const EnvAdjust& adjust, ViewRays& out) {
    // クリップ座標の x・y・w の行 (平行移動は向きに関係しない) を a・b・c とすると、(a·d, b·d, c·d) = (x, y, 1) になる d
    // = [a b c] の逆行列 × (x, y, 1)。逆行列の列は外積で求まる
    const auto row = [&](int r) { return Vec3{view_proj.m[r][0], view_proj.m[r][1], view_proj.m[r][2]}; };
    const Vec3 a = row(0), b = row(1), c = row(3);
    const float det = dot(a, cross(b, c));
    if (!std::isfinite(det) || std::abs(det) < 1e-20f) return false;
    const float k = 1.0f / det;
    const auto turned = [&](Vec3 v) { return environment_direction(v * k, env_rotation_deg, adjust); };
    out.right = turned(cross(b, c));
    out.down = turned(cross(c, a)) * -1.0f;  // クリップ座標は上が正
    out.center = turned(cross(a, b));
    return true;
}

Vec3 studio_radiance(Vec3 dir) {
    const Vec3 d = normalize(dir);
    const float up = -d.y;                           // +1 = 真上
    const float az = std::atan2(d.x, -d.z) / kPi;  // 0 = 視点の方向、±1 = 奥
    const float w = 0.015f;

    // 空: 地平線から上へ暗くなるグラデーションに、横長の明るい帯を 2 本重ねる。
    // 平らな前面や上を向いた面に、明るい帯と暗いすき間が交互に映り込む (クロームらしい縞)
    Vec3 sky = lerp(Vec3{0.80f, 0.74f, 0.66f}, Vec3{0.05f, 0.055f, 0.07f}, smoothstep(0.0f, 0.30f, up));
    sky = sky + Vec3{2.2f, 2.15f, 2.05f} * soft_rect(0.0f, up, -1.0f, 1.0f, 0.12f, 0.24f, 0.02f);
    sky = sky + Vec3{1.2f, 1.2f, 1.25f} * soft_rect(0.0f, up, -1.0f, 1.0f, 0.38f, 0.50f, 0.03f);
    // 地面: 地平線のすぐ下は暗い帯、少し下で明るい床、さらに下でまた暗くなる
    const float g = -up;
    const Vec3 ground = Vec3{0.012f, 0.011f, 0.010f} +
                        Vec3{0.40f, 0.36f, 0.31f} * (smoothstep(0.10f, 0.28f, g) * (1.0f - smoothstep(0.45f, 0.95f, g)));
    Vec3 col = lerp(ground, sky, smoothstep(-w, w, up));

    // 真上の大きなソフトボックス
    col = col + Vec3{1, 1, 1} * (5.0f * smoothstep(0.80f - w, 0.80f + w, up));
    // 左右の縦長ストリップライト (側面とベベルに鋭い線を入れる)
    col = col + Vec3{1, 1, 1} * (9.0f * soft_rect(az, up, -0.58f, -0.50f, -0.30f, 0.80f, w));
    col = col + Vec3{1, 1, 1} * (9.0f * soft_rect(az, up, 0.50f, 0.58f, -0.30f, 0.80f, w));
    // 斜め上手前の小さなソフトボックス (ベベルの角に光の点を作る)
    col = col + Vec3{1, 1, 1} * (6.0f * soft_rect(az, up, -0.30f, -0.18f, 0.35f, 0.55f, w));
    // 奥の弱い逆光
    col = col + Vec3{0.9f, 0.95f, 1.0f} * (1.5f * soft_rect(std::fabs(az), up, 0.80f, 1.1f, 0.0f, 0.45f, w + 0.1f));
    // 全体の明るさ: 露出 1.0・ACES のトーンマップで、金が白飛びせず色が残る程度にそろえる
    return col * 0.45f;
}

EnvImage make_studio_environment(int width) {
    EnvImage img;
    img.width = std::max(2, width & ~1);
    img.height = img.width / 2;
    img.texels.resize(static_cast<size_t>(img.width) * static_cast<size_t>(img.height));
    for (int y = 0; y < img.height; ++y) {
        for (int x = 0; x < img.width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(img.width);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(img.height);
            img.texels[static_cast<size_t>(y) * static_cast<size_t>(img.width) + static_cast<size_t>(x)] =
                studio_radiance(equirect_to_direction(u, v));
        }
    }
    return img;
}

namespace {

// 地平線から上が暗くなる空、床、天井のソフトボックスなどを、色を変えて組み合わせる
Vec3 warm_radiance(Vec3 dir) {
    // スタジオの光を琥珀色に、床を赤茶に寄せる
    const Vec3 s = studio_radiance(dir);
    const float up = -normalize(dir).y;
    const Vec3 tint = lerp(Vec3{1.0f, 0.62f, 0.32f}, Vec3{1.0f, 0.82f, 0.55f}, smoothstep(-0.2f, 0.6f, up));
    return Vec3{s.x * tint.x, s.y * tint.y, s.z * tint.z} * 1.15f;
}

Vec3 neon_radiance(Vec3 dir) {
    const Vec3 d = normalize(dir);
    const float up = -d.y;
    const float az = std::atan2(d.x, -d.z) / kPi;
    const float w = 0.012f;
    // ほぼ黒の部屋。床に少しだけ反射
    Vec3 col = lerp(Vec3{0.010f, 0.006f, 0.016f}, Vec3{0.004f, 0.004f, 0.010f}, smoothstep(-0.2f, 0.5f, up));
    const Vec3 pink{3.2f, 0.35f, 1.6f}, cyan{0.25f, 2.4f, 3.2f}, purple{1.6f, 0.4f, 3.4f}, white{2.5f, 2.4f, 2.6f};
    // 横のネオン管 (上下に 3 本)
    col = col + pink * soft_rect(0.0f, up, -1.0f, 1.0f, 0.18f, 0.23f, w);
    col = col + cyan * soft_rect(0.0f, up, -1.0f, 1.0f, 0.42f, 0.46f, w);
    col = col + purple * soft_rect(0.0f, up, -1.0f, 1.0f, -0.12f, -0.08f, w);
    // 縦のネオン管 (左右)
    col = col + cyan * soft_rect(az, up, -0.56f, -0.52f, -0.35f, 0.75f, w);
    col = col + pink * soft_rect(az, up, 0.52f, 0.56f, -0.35f, 0.75f, w);
    col = col + purple * soft_rect(az, up, -0.22f, -0.19f, 0.0f, 0.6f, w);
    col = col + cyan * soft_rect(az, up, 0.19f, 0.22f, 0.0f, 0.6f, w);
    // 天井の白い照明
    col = col + white * smoothstep(0.86f - w, 0.86f + w, up);
    return col * 0.45f;
}

Vec3 sky_radiance(Vec3 dir) {
    const Vec3 d = normalize(dir);
    const float up = -d.y;
    const float w = 0.01f;
    const Vec3 horizon{1.10f, 1.05f, 1.00f}, zenith{0.18f, 0.38f, 0.95f};
    Vec3 sky = lerp(horizon, zenith, std::pow(std::clamp(up, 0.0f, 1.0f), 0.45f));
    // 太陽 (右上手前) と、そのまわりの明るいにじみ
    const Vec3 sun_dir = normalize(Vec3{0.55f, -0.62f, -0.55f});
    const float c = dot(d, sun_dir);
    sky = sky + Vec3{60.0f, 55.0f, 46.0f} * smoothstep(0.9990f, 0.9996f, c) + Vec3{1.2f, 1.0f, 0.7f} * std::pow(std::max(c, 0.0f), 32.0f);
    // 地面: 茶色、地平線の近くは明るい
    const float g = -up;
    const Vec3 ground = lerp(Vec3{0.32f, 0.27f, 0.20f}, Vec3{0.10f, 0.08f, 0.06f}, smoothstep(0.0f, 0.6f, g));
    return lerp(ground, sky, smoothstep(-w, w, up)) * 0.45f;
}

Vec3 dark_radiance(Vec3 dir) {
    const Vec3 d = normalize(dir);
    const float up = -d.y;
    const float az = std::atan2(d.x, -d.z) / kPi;
    const float w = 0.008f;
    Vec3 col{0.004f, 0.004f, 0.005f};
    const Vec3 white{12.0f, 12.0f, 12.5f};
    // 細い白い線 (横 2 本・縦 2 本・天井 1 つ)
    col = col + white * soft_rect(0.0f, up, -1.0f, 1.0f, 0.30f, 0.33f, w);
    col = col + white * 0.5f * soft_rect(0.0f, up, -1.0f, 1.0f, -0.05f, -0.03f, w);
    col = col + white * soft_rect(az, up, -0.47f, -0.45f, -0.2f, 0.8f, w);
    col = col + white * soft_rect(az, up, 0.45f, 0.47f, -0.2f, 0.8f, w);
    col = col + white * 0.6f * smoothstep(0.92f - w, 0.92f + w, up);
    return col * 0.45f;
}

}  // namespace

Vec3 preset_radiance(EnvPreset preset, Vec3 dir) {
    switch (preset) {
        case EnvPreset::Warm:
            return warm_radiance(dir);
        case EnvPreset::Neon:
            return neon_radiance(dir);
        case EnvPreset::Sky:
            return sky_radiance(dir);
        case EnvPreset::Dark:
            return dark_radiance(dir);
        case EnvPreset::Atmosphere: {
            static const AtmosphereSky sky{Atmosphere{}};
            return sky.radiance(normalize(dir));
        }
        case EnvPreset::Studio:
        case EnvPreset::Count:
            break;
    }
    return studio_radiance(dir);
}

EnvImage make_preset_environment(EnvPreset preset, int width) {
    if (preset == EnvPreset::Atmosphere) return make_atmosphere_environment({}, width);  // 太陽の円盤も描く
    EnvImage img;
    img.width = std::max(2, width & ~1);
    img.height = img.width / 2;
    img.texels.resize(static_cast<size_t>(img.width) * static_cast<size_t>(img.height));
    for (int y = 0; y < img.height; ++y) {
        for (int x = 0; x < img.width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(img.width);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(img.height);
            img.texels[static_cast<size_t>(y) * static_cast<size_t>(img.width) + static_cast<size_t>(x)] =
                preset_radiance(preset, equirect_to_direction(u, v));
        }
    }
    return img;
}

namespace {

Vec3 rgbe_to_float(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t e) {
    if (e == 0) return {};
    const float f = std::ldexp(1.0f, static_cast<int>(e) - (128 + 8));
    return {(static_cast<float>(r) + 0.5f) * f, (static_cast<float>(g) + 0.5f) * f, (static_cast<float>(b) + 0.5f) * f};
}

bool fail(std::string* error, const char* what) {
    if (error) *error = what;
    return false;
}

}  // namespace

bool parse_radiance_hdr(const std::vector<std::uint8_t>& bytes, EnvImage& out, std::string* error, int shrink_width) {
    out = EnvImage{};
    size_t pos = 0;
    auto read_line = [&](std::string& line) {
        line.clear();
        while (pos < bytes.size() && bytes[pos] != '\n') line.push_back(static_cast<char>(bytes[pos++]));
        if (pos >= bytes.size()) return false;
        ++pos;
        return true;
    };
    std::string line;
    if (!read_line(line) || line.rfind("#?", 0) != 0) return fail(error, "Radiance HDR の見出し (#?) がない");
    bool rgbe = false;
    while (true) {
        if (!read_line(line)) return fail(error, "見出しが途中で終わっている");
        if (line.empty()) break;
        if (line.rfind("FORMAT=", 0) == 0) {
            if (line != "FORMAT=32-bit_rle_rgbe") return fail(error, "RGBE 以外の形式 (XYZE など) は読めない");
            rgbe = true;
        }
    }
    (void)rgbe;  // FORMAT 行がないファイルもあるので、なければ RGBE とみなす
    if (!read_line(line)) return fail(error, "大きさの行がない");
    int w = 0, h = 0;
    {
        // "-Y 高さ +X 幅" (sscanf は MSVC で非推奨の警告になるので、ストリームで読む)
        std::istringstream in(line);
        std::string ys, xs;
        if (!(in >> ys >> h >> xs >> w) || ys != "-Y" || xs != "+X") {
            return fail(error, "向きが -Y +X 以外の HDR は読めない");
        }
    }
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768) return fail(error, "大きさがおかしい");
    const int shrink = shrink_factor(w, h, shrink_width);
    out.width = w / shrink;
    out.height = h / shrink;
    out.texels.resize(static_cast<size_t>(out.width) * static_cast<size_t>(out.height));
    std::vector<std::uint8_t> scan(static_cast<size_t>(w) * 4);
    std::vector<Vec3> row(shrink > 1 ? static_cast<size_t>(w) : 0);
    for (int y = 0; y < out.height * shrink; ++y) {
        if (pos + 4 > bytes.size()) return fail(error, "画素が途中で終わっている");
        const bool rle = w >= 8 && w < 32768 && bytes[pos] == 2 && bytes[pos + 1] == 2 && (bytes[pos + 2] & 0x80) == 0 &&
                         ((bytes[pos + 2] << 8) | bytes[pos + 3]) == w;
        if (rle) {
            pos += 4;
            for (int ch = 0; ch < 4; ++ch) {
                int x = 0;
                while (x < w) {
                    if (pos >= bytes.size()) return fail(error, "画素が途中で終わっている");
                    int count = bytes[pos++];
                    if (count > 128) {
                        count -= 128;
                        if (count > w - x || pos >= bytes.size()) return fail(error, "RLE の長さがおかしい");
                        const std::uint8_t v = bytes[pos++];
                        for (int k = 0; k < count; ++k) scan[static_cast<size_t>(x++) * 4 + static_cast<size_t>(ch)] = v;
                    } else {
                        if (count == 0 || count > w - x || pos + static_cast<size_t>(count) > bytes.size()) {
                            return fail(error, "RLE の長さがおかしい");
                        }
                        for (int k = 0; k < count; ++k) scan[static_cast<size_t>(x++) * 4 + static_cast<size_t>(ch)] = bytes[pos++];
                    }
                }
            }
        } else {
            // 平らな形式 (古い RLE は扱わない)
            if (pos + scan.size() > bytes.size()) return fail(error, "画素が途中で終わっている");
            std::copy(bytes.begin() + static_cast<std::ptrdiff_t>(pos), bytes.begin() + static_cast<std::ptrdiff_t>(pos + scan.size()),
                      scan.begin());
            pos += scan.size();
        }
        Vec3* const dst = out.texels.data() + static_cast<size_t>(y / shrink) * static_cast<size_t>(out.width);
        Vec3* const line_out = shrink > 1 ? row.data() : dst;
        for (int x = 0; x < w; ++x) {
            const size_t i = static_cast<size_t>(x) * 4;
            line_out[x] = rgbe_to_float(scan[i], scan[i + 1], scan[i + 2], scan[i + 3]);
        }
        if (shrink > 1) add_shrunk_row(dst, out.width, row.data(), shrink);
    }
    return true;
}

EnvImage environment_from_srgb8(const std::uint8_t* rgba, int width, int height, int stride_bytes) {
    EnvImage img;
    if (!rgba || width <= 0 || height <= 0) return img;
    float lut[256];
    for (int i = 0; i < 256; ++i) {
        const float c = static_cast<float>(i) / 255.0f;
        lut[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }
    img.width = width;
    img.height = height;
    img.texels.resize(static_cast<size_t>(width) * static_cast<size_t>(height));
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* row = rgba + static_cast<std::ptrdiff_t>(y) * stride_bytes;
        for (int x = 0; x < width; ++x) {
            img.texels[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] = {
                lut[row[x * 4 + 0]], lut[row[x * 4 + 1]], lut[row[x * 4 + 2]]};
        }
    }
    return img;
}

void expand_ldr_highlights(EnvImage& img, float gain) {
    if (gain <= 0.0f) return;
    for (Vec3& t : img.texels) {
        const float m = std::max(t.x, std::max(t.y, t.z));
        const float k = smoothstep(0.6f, 1.0f, m);
        t = t * (1.0f + gain * k * k);
    }
}

EnvImage resample_equirect(const EnvImage& src, int width) {
    EnvImage out;
    if (src.empty()) return out;
    const int w = std::max(2, width & ~1);
    // 縮めるときは、2 倍を超える分を先に半分ずつ縮めてから読む (ちらつき・取りこぼしを減らす)
    EnvImage cur = src;
    while (cur.width >= 2 * w && cur.height >= 2) cur = downsample(cur);
    out.width = w;
    out.height = w / 2;
    out.texels.resize(static_cast<size_t>(out.width) * static_cast<size_t>(out.height));
    for (int y = 0; y < out.height; ++y) {
        for (int x = 0; x < out.width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(out.width);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(out.height);
            out.texels[static_cast<size_t>(y) * static_cast<size_t>(out.width) + static_cast<size_t>(x)] = cur.sample_uv(u, v);
        }
    }
    return out;
}

bool limit_peak(EnvImage& img, float peak) {
    bool changed = false;
    for (Vec3& c : img.texels) {
        const float p = std::max(c.x, std::max(c.y, c.z));
        if (!(p > peak)) continue;
        c = c * (peak / p);
        changed = true;
    }
    return changed;
}

EnvImage downsample(const EnvImage& src) {
    EnvImage dst;
    dst.width = std::max(1, src.width / 2);
    dst.height = std::max(1, src.height / 2);
    dst.texels.resize(static_cast<size_t>(dst.width) * static_cast<size_t>(dst.height));
    for (int y = 0; y < dst.height; ++y) {
        const int y0 = std::min(2 * y, src.height - 1);
        const int y1 = std::min(2 * y + 1, src.height - 1);
        for (int x = 0; x < dst.width; ++x) {
            const int x0 = std::min(2 * x, src.width - 1);
            const int x1 = std::min(2 * x + 1, src.width - 1);
            dst.texels[static_cast<size_t>(y) * static_cast<size_t>(dst.width) + static_cast<size_t>(x)] =
                (src.at(x0, y0) + src.at(x1, y0) + src.at(x0, y1) + src.at(x1, y1)) * 0.25f;
        }
    }
    return dst;
}

float EnvMips::level_for_roughness(float roughness) const {
    if (levels.size() < 2) return 0.0f;
    return std::clamp(roughness, 0.0f, 1.0f) * static_cast<float>(levels.size() - 1);
}

Vec3 EnvMips::sample(Vec3 dir, float roughness) const {
    if (levels.empty()) return {};
    const Vec2 uv = direction_to_equirect(dir);
    const float lv = level_for_roughness(roughness);
    const int l0 = static_cast<int>(std::floor(lv));
    const int l1 = std::min(l0 + 1, static_cast<int>(levels.size()) - 1);
    const float t = lv - static_cast<float>(l0);
    const Vec3 a = levels[static_cast<size_t>(l0)].sample_uv(uv.x, uv.y);
    if (t <= 0.0f || l1 == l0) return a;
    return lerp(a, levels[static_cast<size_t>(l1)].sample_uv(uv.x, uv.y), t);
}

Vec2 equirect_gradient(Vec3 dir, Vec3 d) {
    const float h = dir.x * dir.x + dir.z * dir.z;  // 水平の長さの 2 乗 (真上・真下で 0)
    const float inv = 1.0f / std::sqrt(std::max(h, 1e-6f));
    return {(dir.x * d.z - dir.z * d.x) * inv * std::min(inv, 4.0f) / (2.0f * kPi), d.y * inv / kPi};
}

Vec3 EnvMips::sample(Vec3 dir, float roughness, const EnvFootprint& footprint) const {
    const float lv = level_for_roughness(roughness);
    if (levels.empty() || lv >= 1.0f) return sample(dir, roughness);
    const auto mirror = [this](float u, float v, float mip) {
        mip = std::clamp(mip, 0.0f, static_cast<float>(mirror_mips.size()));
        const auto at = [this](int i) -> const EnvImage& { return i == 0 ? levels[0] : mirror_mips[static_cast<size_t>(i) - 1]; };
        const int m0 = static_cast<int>(mip);
        const float t = mip - static_cast<float>(m0);
        const Vec3 a = at(m0).sample_uv(u, v);
        return t > 0.0f ? lerp(a, at(m0 + 1).sample_uv(u, v), t) : a;
    };
    // GPU の異方性フィルタと同じ考え方: 長い方に沿って何点か読み、短い方の幅で縮めた段を選ぶ
    const Vec2 uv = direction_to_equirect(dir);
    const Vec2 gx = equirect_gradient(dir, footprint.dx), gy = equirect_gradient(dir, footprint.dy);
    const auto texels = [this](Vec2 g) {
        return std::hypot(g.x * static_cast<float>(levels[0].width), g.y * static_cast<float>(levels[0].height));
    };
    const float lx = texels(gx), ly = texels(gy);
    const Vec2 along = lx > ly ? gx : gy;
    const float longer = std::max(lx, ly), shorter = std::min(lx, ly);
    const int taps =
        longer <= 1.0f ? 1 : static_cast<int>(std::clamp(std::ceil(longer / std::max(shorter, 1.0f)), 1.0f, static_cast<float>(kEnvAnisotropy)));
    const float mip = std::log2(std::max(longer / static_cast<float>(taps), 1.0f));
    Vec3 sum{};
    for (int i = 0; i < taps; ++i) {
        const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(taps) - 0.5f;
        sum = sum + mirror(uv.x + along.x * t, uv.y + along.y * t, mip);
    }
    const Vec3 sharp = sum * (1.0f / static_cast<float>(taps));
    if (levels.size() < 2 || lv <= 0.0f) return sharp;
    return lerp(sharp, levels[1].sample_uv(uv.x, uv.y), lv);
}

namespace {
// バイリニアで引き伸ばす (sample_uv を並べて読むのと同じ)
EnvImage stretched(const EnvImage& src, int width, int height) {
    EnvImage out;
    out.width = width;
    out.height = height;
    out.texels.resize(static_cast<size_t>(width) * static_cast<size_t>(height));
    struct Column {
        size_t a, b;
        float t;
    };
    std::vector<Column> columns(static_cast<size_t>(width));
    for (int x = 0; x < width; ++x) {
        const float u = (static_cast<float>(x) + 0.5f) * static_cast<float>(src.width) / static_cast<float>(width) - 0.5f;
        const int a = static_cast<int>(std::floor(u));
        columns[static_cast<size_t>(x)] = {static_cast<size_t>((a + src.width) % src.width), static_cast<size_t>((a + 1) % src.width),
                                           u - static_cast<float>(a)};
    }
    parallel_for(static_cast<size_t>(height), [&](size_t y) {
        const float v = (static_cast<float>(y) + 0.5f) * static_cast<float>(src.height) / static_cast<float>(height) - 0.5f;
        const int a = static_cast<int>(std::floor(v));
        const auto row = [&src](int r) {
            return &src.texels[static_cast<size_t>(std::clamp(r, 0, src.height - 1)) * static_cast<size_t>(src.width)];
        };
        const Vec3 *top = row(a), *bottom = row(a + 1);
        Vec3* to = &out.texels[y * static_cast<size_t>(width)];
        for (const Column& c : columns) *to++ = lerp(lerp(top[c.a], top[c.b], c.t), lerp(bottom[c.a], bottom[c.b], c.t), v - static_cast<float>(a));
    });
    return out;
}
}  // namespace

EnvMips prefilter_environment(const EnvImage& src, int levels, int samples, int soft_width) {
    EnvMips out;
    if (src.empty()) return out;
    static std::atomic<std::uint64_t> next_id{1};
    out.id = next_id.fetch_add(1);
    levels = std::max(2, levels);
    while (levels > 2 && ((src.width >> (levels - 1)) < 4 || (src.width % (1 << (levels - 1))) != 0)) --levels;
    samples = std::max(1, samples);

    // 読み出し用のピラミッド (サンプルが粗いほど縮小した画像から読み、ちらつきを抑える)
    std::vector<EnvImage> pyramid{src};
    while (pyramid.back().width > 4 && pyramid.back().height > 2) pyramid.push_back(downsample(pyramid.back()));
    auto read_pyramid = [&pyramid](float u, float v, float mip) {
        mip = std::clamp(mip, 0.0f, static_cast<float>(pyramid.size() - 1));
        const int m0 = static_cast<int>(std::floor(mip));
        const int m1 = std::min(m0 + 1, static_cast<int>(pyramid.size()) - 1);
        const float t = mip - static_cast<float>(m0);
        const Vec3 a = pyramid[static_cast<size_t>(m0)].sample_uv(u, v);
        if (t <= 0.0f || m1 == m0) return a;
        return lerp(a, pyramid[static_cast<size_t>(m1)].sample_uv(u, v), t);
    };
    const float texel_solid_angle = 4.0f * kPi / (static_cast<float>(src.width) * static_cast<float>(src.height));

    out.levels.reserve(static_cast<size_t>(levels));
    out.levels.push_back(src);
    for (int level = 1; level < levels; ++level) {
        const float roughness = static_cast<float>(level) / static_cast<float>(levels - 1);
        const float a = std::max(roughness * roughness, 0.002f);

        // 局所座標での GGX サンプル (法線 = 視線 = 反射 の近似) と読むレベル
        std::vector<LobeSample> lobe;
        // 鋭いレベルは画素が多くローブが狭いので、少ないサンプルで足りる (読むレベルを上げてちらつきを抑える)
        const int count = std::max(8, std::min(samples, samples * level / 3));
        lobe.reserve(static_cast<size_t>(count));
        for (int i = 0; i < count; ++i) {
            const float e1 = (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
            const float e2 = radical_inverse(static_cast<std::uint32_t>(i));
            const float phi = 2.0f * kPi * e2;
            const float cos_t = std::sqrt((1.0f - e1) / (1.0f + (a * a - 1.0f) * e1));
            const float sin_t = std::sqrt(std::max(0.0f, 1.0f - cos_t * cos_t));
            const Vec3 h{sin_t * std::cos(phi), sin_t * std::sin(phi), cos_t};
            // pdf (反射方向の立体角あたり) = D(h) * cos / (4 * cos) = D / 4
            const float a2 = a * a;
            const float dd = cos_t * cos_t * (a2 - 1.0f) + 1.0f;
            const float pdf = a2 / (kPi * dd * dd) * 0.25f;
            const float sample_solid_angle = 1.0f / (static_cast<float>(count) * pdf + 1e-6f);
            lobe.push_back({h, std::max(0.0f, 0.5f * std::log2(sample_solid_angle / texel_solid_angle) + 1.0f)});
        }

        EnvImage img;
        img.width = src.width >> level;
        if (soft_width > 0) img.width = std::min(img.width, std::max(32, soft_width >> (level - 1)));
        img.height = std::max(1, img.width * src.height / src.width);
        img.texels.resize(static_cast<size_t>(img.width) * static_cast<size_t>(img.height));
        parallel_for(static_cast<size_t>(img.height), [&](size_t row) {  // 行ごとに独立
            const int y = static_cast<int>(row);
            for (int x = 0; x < img.width; ++x) {
                const Vec3 n = equirect_to_direction((static_cast<float>(x) + 0.5f) / static_cast<float>(img.width),
                                                     (static_cast<float>(y) + 0.5f) / static_cast<float>(img.height));
                Vec3 t, b;
                tangent_frame(n, t, b);
                Vec3 sum{};
                float weight = 0.0f;
                for (const LobeSample& s : lobe) {
                    const Vec3 h = t * s.h.x + b * s.h.y + n * s.h.z;
                    const float n_dot_h = s.h.z;
                    const Vec3 l = h * (2.0f * n_dot_h) - n;
                    const float n_dot_l = dot(n, l);
                    if (n_dot_l <= 0.0f) continue;
                    const Vec2 uv = direction_to_equirect(l);
                    sum = sum + read_pyramid(uv.x, uv.y, s.mip) * n_dot_l;
                    weight += n_dot_l;
                }
                img.texels[static_cast<size_t>(y) * static_cast<size_t>(img.width) + static_cast<size_t>(x)] =
                    weight > 0.0f ? sum * (1.0f / weight) : Vec3{};
            }
        });
        out.levels.push_back(img.width == src.width >> level ? std::move(img) : stretched(img, src.width >> level, std::max(1, src.height >> level)));
    }
    // 鏡の縮小版。太陽のように桁外れに明るい点は、広い範囲の平均まで真っ白にして球の縁などに白い点を散らすので、先に抑える
    pyramid.erase(pyramid.begin());  // 元の大きさは levels[0]
    if (EnvImage limited = src; limit_peak(limited, kMirrorMipPeak)) {
        for (EnvImage& mip : pyramid) limited = mip = downsample(limited);
    }
    out.mirror_mips = std::move(pyramid);
    // 全方向の平均: 一番ぼかした段を、上下の端ほど狭い分を割り引いて足す
    const EnvImage& soft = out.levels.back();
    double total = 0.0, area = 0.0;
    for (int y = 0; y < soft.height; ++y) {
        const double w = std::sin((y + 0.5) / soft.height * static_cast<double>(kPi));
        for (int x = 0; x < soft.width; ++x) total += w * static_cast<double>(luminance(soft.at(x, y)));
        area += w * soft.width;
    }
    out.average = area > 0.0 ? static_cast<float>(total / area) : 1.0f;
    return out;
}

Vec3 environment_mean(const EnvMips& env, const EnvAdjust& adjust) {
    if (env.empty()) return {};
    const EnvImage& soft = env.levels.back();
    Vec3 sum;
    float area = 0.0f;
    for (int y = 0; y < soft.height; ++y) {
        const float w = std::sin((static_cast<float>(y) + 0.5f) / static_cast<float>(soft.height) * kPi);
        for (int x = 0; x < soft.width; ++x) sum = sum + adjust_environment_color(soft.at(x, y), adjust, env.average) * w;
        area += w * static_cast<float>(soft.width);
    }
    return area > 0.0f ? sum * (1.0f / area) : Vec3{};
}

}  // namespace text3d
