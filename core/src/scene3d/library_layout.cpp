#include "scene3d/library_layout.hpp"

#include <algorithm>

namespace scene3d {

LibraryBar layout_library_bar(float width, float left, float gap, const LibraryBarSizes& s) {
    LibraryBar out;
    const bool finds = s.find > 0.0f;
    float edit = s.edit, find = s.find, size = s.size;
    // 今の詰め方で、足りない幅 (0 以下なら入る)
    const auto over = [&] { return left + gap + s.make + gap + edit + (finds && !out.find_below ? gap + find : 0.0f) + gap + size - width; };
    if (over() > 0.0f) {
        out.edit_as_button = true;
        edit = std::min(s.edit_button, s.edit);
    }
    if (finds && over() > 0.0f) find = std::max(find - over(), std::min(s.find_min, s.find));
    if (over() > 0.0f) {
        out.size_short = true;
        size = std::min(s.size_min, s.size);
        if (finds) find = std::clamp(find - over(), std::min(s.find_min, s.find), s.find);  // 空いた分は探す欄へ戻す
    }
    if (finds && over() > 0.0f) {
        // 次の行へ送れば、大きさの名前は入るかもしれない
        out.find_below = true;
        find = std::min(s.find, width);
        size = s.size;
        out.size_short = over() > 0.0f;
        if (out.size_short) size = std::min(s.size_min, s.size);
    }
    out.make = left + gap;
    out.edit = out.make + s.make + gap;
    out.size = std::max(width - size, out.edit + edit + gap);
    out.find_width = find;
    out.find = !finds ? out.size : out.find_below ? 0.0f : out.size - gap - find;
    return out;
}

}  // namespace scene3d
