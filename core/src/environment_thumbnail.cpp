#include "text3d/environment_thumbnail.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "text3d/pbr.hpp"

namespace text3d {

namespace {

// 描画 (EnvMips::average を中心にしたコントラスト) と同じ色の調節
void adjust_colors(EnvImage& env, const EnvAdjust& adjust) {
    double total = 0.0, area = 0.0;
    for (int y = 0; y < env.height; ++y) {
        const double w = std::sin((y + 0.5) / env.height * 3.14159265358979);
        for (int x = 0; x < env.width; ++x) {
            const Vec3 c = env.at(x, y);
            total += w * (0.2126 * c.x + 0.7152 * c.y + 0.0722 * c.z);
        }
        area += w * env.width;
    }
    const float average = area > 0.0 ? static_cast<float>(total / area) : 1.0f;
    for (Vec3& t : env.texels) t = adjust_environment_color(t, adjust, average);
}

}  // namespace

Rgba8Image environment_thumbnail(const EnvImage& image, int width, const EnvAdjust& adjust) {
    Rgba8Image out;
    EnvImage env = resample_equirect(image, width);
    if (env.empty()) return out;
    if (adjust.colors()) adjust_colors(env, adjust);
    double sum = 0.0;
    for (const Vec3& t : env.texels) sum += std::log(1e-4 + 0.2126 * t.x + 0.7152 * t.y + 0.0722 * t.z);
    const auto average = static_cast<float>(std::exp(sum / static_cast<double>(env.texels.size())));
    // 暗い景色 (黒バック・夜) は暗いまま見せる: 明るくするのは 2 倍まで
    const float scale = std::min(0.3f / std::max(average, 1e-4f), 2.0f);
    out.width = env.width;
    out.height = env.height;
    out.pixels.reserve(env.texels.size() * 4);
    // 一番明るい色の成分で縮める (成分ごとに縮めると、明るい色のライトが白っぽくなる)
    for (const Vec3& t : env.texels) {
        const float peak = std::max({t.x, t.y, t.z, 0.0f}) * scale;
        for (const float v : {t.x, t.y, t.z}) {
            const float x = std::max(v, 0.0f) * scale / (1.0f + peak);
            out.pixels.push_back(static_cast<std::uint8_t>(std::lround(std::clamp(linear_to_srgb(x), 0.0f, 1.0f) * 255.0f)));
        }
        out.pixels.push_back(255);
    }
    return out;
}

}  // namespace text3d
