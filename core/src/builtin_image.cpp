#include "text3d/builtin_image.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "text3d/math.hpp"
#include "text3d/parallel.hpp"

namespace text3d {

namespace {

struct Info {
    std::string_view name;   // builtin: の後ろ
    std::string_view label;
};
constexpr std::array<Info, static_cast<std::size_t>(kBuiltinImageCount)> kInfo = {{
    {"wood_color", "木目 (内蔵)"},
    {"wood_roughness", "木目の粗さ (内蔵)"},
    {"wood_normal", "木目の法線 (内蔵)"},
    {"concrete_color", "コンクリート (内蔵)"},
    {"concrete_roughness", "コンクリートの粗さ (内蔵)"},
    {"concrete_normal", "コンクリートの法線 (内蔵)"},
    {"scanlines", "走査線 (内蔵)"},
}};

float mix(float a, float b, float t) { return a + (b - a) * t; }
float smooth(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }
float ramp(float from, float to, float x) {
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// 格子の点ごとに決まる乱数 (整数だけの計算なので、どのコンピューターでも同じ)
std::uint32_t hash(std::uint32_t x, std::uint32_t y, std::uint32_t seed) {
    std::uint32_t h = seed * 0x9E3779B9u + x * 0x85EBCA6Bu + y * 0xC2B2AE35u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return h;
}
float unit(std::uint32_t h) { return static_cast<float>(h >> 8) * (1.0f / 16777216.0f); }

std::uint32_t wrap(int i, int period) { return static_cast<std::uint32_t>(((i % period) + period) % period); }

// 画像の 1 行 (横 size 画素、縦の場所 v) の値
using Row = std::vector<float>;

// 勾配ノイズ (だいたい -1〜1) の 1 行を weight 倍して row に足す。画像 1 枚に px × py マスで、端でつながる。
// 1 行の中では縦の計算が同じなので、マスごとに 1 回だけ計算する (1 画素ずつ求めるより数倍速い)
void add_noise(Row& row, float v, int px, int py, std::uint32_t seed, float weight) {
    static constexpr float kDir[8][2] = {{1.0f, 0.0f},  {0.7071f, 0.7071f},   {0.0f, 1.0f},  {-0.7071f, 0.7071f},
                                         {-1.0f, 0.0f}, {-0.7071f, -0.7071f}, {0.0f, -1.0f}, {0.7071f, -0.7071f}};
    const std::size_t n = row.size();
    const float y = v * static_cast<float>(py), fy = std::floor(y), ty = y - fy, sy = smooth(ty);
    const std::uint32_t y0 = wrap(static_cast<int>(fy), py), y1 = wrap(static_cast<int>(fy) + 1, py);
    // マスの縦の辺 cx の値 = a + b × (辺からの横の距離)
    const auto edge = [&](int cx, float& a, float& b) {
        const std::uint32_t x = wrap(cx, px);
        const float* d0 = kDir[hash(x, y0, seed) & 7u];
        const float* d1 = kDir[hash(x, y1, seed) & 7u];
        a = mix(d0[1] * ty, d1[1] * (ty - 1.0f), sy);
        b = mix(d0[0], d1[0], sy);
    };
    const float step = static_cast<float>(px) / static_cast<float>(n);
    const float w = 1.5f * weight;
    std::size_t i = 0;
    float a0 = 0.0f, b0 = 0.0f, a1 = 0.0f, b1 = 0.0f;
    edge(0, a1, b1);
    for (int cx = 0; cx < px && i < n; ++cx) {
        a0 = a1;
        b0 = b1;
        edge(cx + 1, a1, b1);
        for (; i < n; ++i) {
            const float t = (static_cast<float>(i) + 0.5f) * step - static_cast<float>(cx);
            if (t >= 1.0f) break;
            row[i] += w * mix(a0 + b0 * t, a1 + b1 * (t - 1.0f), smooth(t));
        }
    }
}
Row noise(std::size_t n, float v, int px, int py, std::uint32_t seed) {
    Row row(n, 0.0f);
    add_noise(row, v, px, py, seed, 1.0f);
    return row;
}
// 細かさを 2 倍ずつ重ねたもの
Row layers(std::size_t n, float v, int px, int py, int count, std::uint32_t seed) {
    Row row(n, 0.0f);
    float weight = 0.5f;
    for (int i = 0; i < count; ++i, weight *= 0.5f) add_noise(row, v, px << i, py << i, seed + static_cast<std::uint32_t>(i), weight);
    return row;
}

struct Pixel {
    Vec3 color{};            // sRGB (0〜1)
    float roughness = 1.0f;
    float height = 0.0f;     // 高さ (画像 1 枚の幅を 1 としたもの)。法線を作る
};

// 木目: 板目の年輪 (横に流れる帯。片側はなだらか、反対側は急に濃くなる) + 繊維のすじ + 導管の短い溝
void wood(float v, std::vector<Pixel>& out) {
    constexpr int kRings = 15;
    const std::size_t n = out.size();
    // 年輪のうねり (ゆるい山形) と、間隔のむら
    Row bend(n, 0.0f);
    add_noise(bend, v, 1, 2, 11, 2.6f);
    add_noise(bend, v, 1, 5, 12, 1.5f);
    add_noise(bend, v, 3, 14, 13, 0.30f);
    add_noise(bend, v, 9, 40, 20, 0.10f);
    Row fibers(n, 0.0f);
    add_noise(fibers, v, 3, 90, 15, 0.40f);
    add_noise(fibers, v, 7, 210, 16, 0.35f);
    add_noise(fibers, v, 16, 420, 21, 0.25f);
    const Row pores = noise(n, v, 18, 300, 17), pore_area = noise(n, v, 3, 9, 18), patches = layers(n, v, 1, 4, 3, 19);
    for (std::size_t x = 0; x < n; ++x) {
        const float ring = v * static_cast<float>(kRings) + bend[x];
        const float index = std::floor(ring), f = ring - index;
        const float tone = unit(hash(wrap(static_cast<int>(index), kRings), 0, 14));  // 年輪ごとの濃さの違い
        const float late = ramp(0.05f, 0.90f, f) * (1.0f - ramp(0.88f, 1.0f, f)) * mix(0.30f, 1.0f, tone);
        // 導管: 細長い溝 (ところどころ)
        const float pore = ramp(0.38f, 0.66f, pores[x]) * ramp(-0.30f, 0.40f, pore_area[x]);
        const float fiber = fibers[x], patch = patches[x];
        const float dark = std::clamp(0.16f + 0.50f * late + 0.34f * fiber + 0.30f * patch + 0.28f * pore, 0.0f, 1.0f);
        const Vec3 light{0.79f, 0.58f, 0.37f}, deep{0.38f, 0.20f, 0.10f};
        out[x].color = light + (deep - light) * dark;
        out[x].roughness = std::clamp(0.48f + 0.16f * fiber + 0.22f * pore + 0.06f * patch - 0.08f * late, 0.0f, 1.0f);
        out[x].height = 0.00040f * fiber - 0.0009f * pore + 0.0003f * late;
    }
}

// 気泡の穴 (cells × cells のマスに、ところどころ 1 つ)
class Pits {
public:
    Pits(int cells, float amount, std::uint32_t seed) : cells_(cells) {
        for (int cy = 0; cy < cells; ++cy) {
            for (int cx = 0; cx < cells; ++cx) {
                const std::uint32_t h = hash(static_cast<std::uint32_t>(cx), static_cast<std::uint32_t>(cy), seed);
                const float size = unit(hash(h, 3, seed));
                const float radius = mix(0.07f, 0.42f, size * size * size * size);  // 小さい穴ほど多い
                pits_.push_back({unit(hash(h, 1, seed)), unit(hash(h, 2, seed)), unit(h) < amount ? radius : 0.0f});
            }
        }
    }
    // 穴の深さ 0〜1
    float depth(float u, float v) const {
        const float x = u * static_cast<float>(cells_), y = v * static_cast<float>(cells_);
        const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
        float deepest = 0.0f;
        for (int cy = iy - 1; cy <= iy + 1; ++cy) {
            for (int cx = ix - 1; cx <= ix + 1; ++cx) {
                const Pit& p = pits_[static_cast<std::size_t>(wrap(cy, cells_)) * static_cast<std::size_t>(cells_) + wrap(cx, cells_)];
                if (p.radius <= 0.0f) continue;
                const float dx = x - static_cast<float>(cx) - p.x, dy = y - static_cast<float>(cy) - p.y;
                const float d2 = dx * dx + dy * dy;
                if (d2 < p.radius * p.radius) deepest = std::max(deepest, 1.0f - ramp(0.30f, 1.0f, std::sqrt(d2) / p.radius));
            }
        }
        return deepest;
    }

private:
    struct Pit {
        float x, y, radius;  // マスの中の場所と半径 (マス 1 つ = 1。0 = 穴なし)
    };
    int cells_;
    std::vector<Pit> pits_;
};

// コンクリート: 大きなむら + 細かいざらつき + 気泡の穴
void concrete(float v, std::vector<Pixel>& out) {
    const std::size_t n = out.size();
    const Row stains = layers(n, v, 2, 2, 4, 31), mottles = layers(n, v, 14, 14, 3, 41);
    Row grains(n, 0.0f);
    add_noise(grains, v, 170, 170, 51, 0.5f);
    add_noise(grains, v, 400, 400, 52, 0.5f);
    // 穴の形を崩す (まん丸にしない)
    Row du(n, 0.0f), dv(n, 0.0f);
    add_noise(du, v, 60, 60, 71, 0.0045f);
    add_noise(du, v, 150, 150, 72, 0.0020f);
    add_noise(dv, v, 60, 60, 73, 0.0045f);
    add_noise(dv, v, 150, 150, 74, 0.0020f);
    static const Pits large_pits(13, 0.30f, 61), small_pits(48, 0.13f, 62);
    for (std::size_t x = 0; x < n; ++x) {
        const float pu = (static_cast<float>(x) + 0.5f) / static_cast<float>(n) + du[x], pv = v + dv[x];
        const float hole = std::max(large_pits.depth(pu, pv), 0.75f * small_pits.depth(pu, pv));
        const float stain = stains[x], mottle = mottles[x], grain = grains[x];
        const float gray = 0.540f + 0.150f * stain + 0.085f * mottle + 0.050f * grain;
        out[x].color = Vec3{gray, gray * 0.988f, gray * 0.962f} * (1.0f - 0.36f * hole);
        out[x].roughness = std::clamp(0.84f + 0.08f * mottle - 0.10f * stain + 0.05f * grain, 0.0f, 1.0f);
        out[x].height = 0.0018f * mottle + 0.00040f * grain - 0.0030f * hole;
    }
}

// ホログラムの走査線: 明るい線と薄い隙間 + 画面を横切る明るさのむら (値は roughness に入れる)
void scanlines(float v, std::vector<Pixel>& out) {
    constexpr float kLines = 40.0f, kTurn = 6.28318531f;
    const float line = 0.5f + 0.5f * std::cos(kTurn * kLines * v);
    const float band = 0.5f + 0.35f * std::sin(kTurn * v) + 0.15f * std::sin(kTurn * 3.0f * v + 1.0f);
    const float value = mix(0.28f, 1.0f, line) * mix(0.72f, 1.0f, band);
    for (Pixel& p : out) p.roughness = value;
}

std::uint8_t to_byte(float v) { return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); }

}  // namespace

std::string builtin_image_path(BuiltinImage image) {
    return std::string(kBuiltinImagePrefix) + std::string(kInfo[static_cast<std::size_t>(image)].name);
}

std::optional<BuiltinImage> find_builtin_image(std::string_view path) {
    if (!is_builtin_image_path(path)) return std::nullopt;
    path.remove_prefix(kBuiltinImagePrefix.size());
    for (std::size_t i = 0; i < kInfo.size(); ++i) {
        if (kInfo[i].name == path) return static_cast<BuiltinImage>(i);
    }
    return std::nullopt;
}

std::string_view builtin_image_label(BuiltinImage image) { return kInfo[static_cast<std::size_t>(image)].label; }

Rgba8Image make_builtin_image(BuiltinImage image, int size) {
    size = std::max(size > 0 ? size : builtin_image_size(image), 2);
    const auto n = static_cast<std::size_t>(size);
    const bool is_wood = image == BuiltinImage::WoodColor || image == BuiltinImage::WoodRoughness || image == BuiltinImage::WoodNormal;
    const bool is_normal = image == BuiltinImage::WoodNormal || image == BuiltinImage::ConcreteNormal;
    const bool is_color = image == BuiltinImage::WoodColor || image == BuiltinImage::ConcreteColor;
    const auto make_row = [&](std::size_t y) {
        std::vector<Pixel> row(n);
        const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
        if (is_wood) {
            wood(v, row);
        } else if (image == BuiltinImage::Scanlines) {
            scanlines(v, row);
        } else {
            concrete(v, row);
        }
        return row;
    };
    Rgba8Image out;
    out.width = out.height = size;
    out.pixels.assign(n * n * 4, 255);
    if (!is_normal) {
        parallel_for(n, [&](std::size_t y) {
            std::uint8_t* row = out.pixels.data() + y * n * 4;
            for (const Pixel& p : make_row(y)) {
                const Vec3 c = is_color ? p.color : Vec3{p.roughness, p.roughness, p.roughness};
                row[0] = to_byte(c.x);
                row[1] = to_byte(c.y);
                row[2] = to_byte(c.z);
                row += 4;
            }
        });
        return out;
    }
    // 法線: 隣の画素との高さの差から (端は反対の端とつながる)。緑は上が明るい (OpenGL 式)
    std::vector<float> height(n * n);
    parallel_for(n, [&](std::size_t y) {
        const std::vector<Pixel> row = make_row(y);
        for (std::size_t x = 0; x < n; ++x) height[y * n + x] = row[x].height;
    });
    parallel_for(n, [&](std::size_t y) {
        std::uint8_t* row = out.pixels.data() + y * n * 4;
        const float* here = height.data() + y * n;
        const float* up = height.data() + (y + n - 1) % n * n;
        const float* down = height.data() + (y + 1) % n * n;
        const float scale = 0.5f * static_cast<float>(size);
        for (std::size_t x = 0; x < n; ++x, row += 4) {
            const float du = (here[(x + 1) % n] - here[(x + n - 1) % n]) * scale, dv = (down[x] - up[x]) * scale;
            const Vec3 normal = normalize(Vec3{-du, dv, 1.0f});
            row[0] = to_byte(normal.x * 0.5f + 0.5f);
            row[1] = to_byte(normal.y * 0.5f + 0.5f);
            row[2] = to_byte(normal.z * 0.5f + 0.5f);
        }
    });
    return out;
}

}  // namespace text3d
