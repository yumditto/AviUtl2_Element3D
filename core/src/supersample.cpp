#include "text3d/supersample.hpp"

#include <algorithm>

namespace text3d {

int supersample_scale(int requested, int width, int height, int max_size) {
    int k = std::clamp(requested, 1, kMaxSupersample);
    const int longest = std::max(width, height);
    if (longest <= 0) return 1;
    while (k > 1 && static_cast<long long>(longest) * k > static_cast<long long>(max_size)) --k;
    return k;
}

int supersample_msaa(int msaa, int scale, int width, int height) {
    if (scale <= 1) return msaa;
    const long long pixels = static_cast<long long>(std::max(width, 1)) * std::max(height, 1) * scale * scale;
    int m = std::max(msaa, 1);
    while (m > 1 && pixels * m > kSupersampleSampleBudget) m /= 2;
    return m;
}

}  // namespace text3d
