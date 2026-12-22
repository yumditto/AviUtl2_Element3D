#include "text3d/environment_thumbnail.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "text3d/pbr.hpp"

namespace text3d {

Rgba8Image environment_thumbnail(const EnvImage& image, int width) {
    Rgba8Image out;
    const EnvImage env = resample_equirect(image, width);
    if (env.empty()) return out;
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
