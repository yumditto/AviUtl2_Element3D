#include "plugin_state.hpp"

#include <cmath>
#include <map>
#include <mutex>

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

namespace {
struct LookEntry {
    TextLook look;
    std::string key;  // 比べるための文字列 (変わったときだけ version を増やす)
    std::uint64_t version = 0;
};
std::mutex g_look_mutex;
std::map<OBJECT_HANDLE, LookEntry> g_looks;
std::uint64_t g_look_version = 0;
struct TimeEntry {
    ObjectTime time;
    std::uint64_t version = 0;
};
std::map<OBJECT_HANDLE, TimeEntry> g_times;

std::string look_key(const TextLook& look) {
    // 形の鍵 + 質感の値。シーンファイルに書く形で並べる (同じ値なら同じ文字列)
    Scene s = compose_text_scene(Scene{}, look);
    return write_scene(s);
}
}  // namespace

void publish_text_look(OBJECT_HANDLE object, const TextLook& look) {
    if (!object) return;
    std::string key = look_key(look);
    const std::lock_guard lock(g_look_mutex);
    LookEntry& e = g_looks[object];
    if (e.version != 0 && e.key == key) return;
    e.look = look;
    e.key = std::move(key);
    e.version = ++g_look_version;
}

bool find_text_look(OBJECT_HANDLE object, TextLook& out, std::uint64_t& version) {
    const std::lock_guard lock(g_look_mutex);
    const auto it = g_looks.find(object);
    if (it == g_looks.end()) return false;
    out = it->second.look;
    version = it->second.version;
    return true;
}

void forget_text_look(OBJECT_HANDLE object) {
    const std::lock_guard lock(g_look_mutex);
    g_looks.erase(object);
    g_times.erase(object);
}

void publish_object_time(OBJECT_HANDLE object, const ObjectTime& time) {
    if (!object) return;
    const std::lock_guard lock(g_look_mutex);
    TimeEntry& e = g_times[object];
    if (e.version != 0 && e.time == time) return;
    e.time = time;
    e.version = ++g_look_version;
}

bool find_object_time(OBJECT_HANDLE object, ObjectTime& out, std::uint64_t& version) {
    const std::lock_guard lock(g_look_mutex);
    const auto it = g_times.find(object);
    if (it == g_times.end()) return false;
    out = it->second.time;
    version = it->second.version;
    return true;
}

Scene scene_from_item_data(const char* data, const Settings& fallback, std::string& error) {
    error.clear();
    if (!data || !*data) return make_default_stage(fallback);
    Scene s;
    const LoadResult r = parse_scene(data, s);
    if (!r.ok) {
        error = r.error;
        return make_default_stage(fallback);
    }
    return s;
}

}  // namespace scene3d::plugin
