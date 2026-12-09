#include "plugin_state.hpp"

#include <cmath>

#include "common.hpp"
#include "scene3d/scene_io.hpp"

namespace scene3d::plugin {

PluginState& state() {
    static PluginState s;
    return s;
}

Settings settings_from_edit_info(const EDIT_INFO& info) {
    Settings s;
    if (info.width > 0) s.width = info.width;
    if (info.height > 0) s.height = info.height;
    if (info.rate > 0 && info.scale > 0) s.fps = static_cast<double>(info.rate) / static_cast<double>(info.scale);
    return s;
}

bool create_scene_file(const std::wstring& path, const Settings& settings) {
    const Scene scene = make_default_scene(settings);
    return write_file_atomic(path, write_scene(scene));
}

}  // namespace scene3d::plugin
