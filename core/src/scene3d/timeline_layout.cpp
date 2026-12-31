#include "scene3d/timeline_layout.hpp"

#include <algorithm>

namespace scene3d {

TimelineBar layout_timeline_bar(float width, float left, float center, float keys, float button, float gap) {
    TimelineBar out;
    // 中央は窓の真ん中。まとめたボタンも入らないほど狭ければ左へ寄せる (タブには重ねない)
    out.center = std::max(std::min((width - center) * 0.5f, width - button - gap - center), left + gap);
    const float from = out.center + center + gap, room = std::max(width - from, 0.0f);
    out.keys_as_button = room < keys;
    out.keys_width = std::min(out.keys_as_button ? button : keys, room);
    out.keys = std::max(width - out.keys_width, from);
    return out;
}

float timeline_names_right(float width, float outliner_right, bool outliner_hidden, float without_outliner) {
    return std::min(outliner_hidden ? without_outliner : outliner_right, width * 0.5f);
}

TimeRuler time_ruler(double length, float width, float min_gap) {
    static constexpr TimeRuler kSteps[] = {{0.1, 1}, {0.25, 1}, {0.5, 2},  {1.0, 2},  {2.0, 2},
                                           {5.0, 5}, {10.0, 2}, {30.0, 3}, {60.0, 2}, {300.0, 5}};
    for (const TimeRuler& r : kSteps) {
        if (r.step / std::max(length, 1.0e-9) * static_cast<double>(width) >= static_cast<double>(min_gap)) return r;
    }
    // とても長いシーン: 数字が重ならなくなるまで倍にする
    TimeRuler r = kSteps[sizeof(kSteps) / sizeof(kSteps[0]) - 1];
    while (width > 0.0f && r.step < length && r.step / length * static_cast<double>(width) < static_cast<double>(min_gap)) r.step *= 2.0;
    return r;
}

float centered_label(float x, float w, float lo, float hi) { return std::max(std::min(x - w * 0.5f, hi - w), lo); }

RangeBand range_band(float x0, float x1, float grip) {
    const float inner = std::min(grip, std::max(x1 - x0, 0.0f) / 3.0f);
    return {x0 + inner - grip, x0 + inner, x1 - inner, x1 - inner + grip};
}

}  // namespace scene3d
