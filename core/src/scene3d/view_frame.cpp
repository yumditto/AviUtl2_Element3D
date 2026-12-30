#include "scene3d/view_frame.hpp"

#include <cmath>

namespace scene3d {

ViewFrame layout_view_frame(int area_width, int area_height, int out_width, int out_height, int margin) {
    const int aw = std::max(area_width, 1), ah = std::max(area_height, 1), m = std::max(margin, 0);
    const int w = std::max(aw - m * 2, 1), h = std::max(ah - m * 2, 1);
    const double aspect = static_cast<double>(std::max(out_width, 1)) / static_cast<double>(std::max(out_height, 1));
    ViewFrame v;
    PixelRect& f = v.frame;
    if (static_cast<double>(w) / static_cast<double>(h) > aspect) {
        f.height = h;
        f.width = std::clamp(static_cast<int>(std::floor(static_cast<double>(h) * aspect)), 1, w);
    } else {
        f.width = w;
        f.height = std::clamp(static_cast<int>(std::floor(static_cast<double>(w) / aspect)), 1, h);
    }
    f.x = (aw - f.width) / 2;
    f.y = (ah - f.height) / 2;
    // 枠の外側の幅。区画の端まで届く長さを 刻みの倍数に切り上げ、左右・上下で同じにする
    const auto side = [](int before, int after) {
        const int need = std::max(before, after);
        return (need + kViewFrameStep - 1) / kViewFrameStep * kViewFrameStep;
    };
    const int sx = side(f.x, aw - f.right()), sy = side(f.y, ah - f.bottom());
    v.canvas = {f.x - sx, f.y - sy, f.width + sx * 2, f.height + sy * 2};
    return v;
}

int view_frame_margin(int area_width, int area_height, float most, float ratio) {
    const float side = static_cast<float>(std::max(std::min(area_width, area_height), 0));
    return static_cast<int>(std::floor(std::max(std::min(most, side * ratio), 0.0f)));
}

}  // namespace scene3d
