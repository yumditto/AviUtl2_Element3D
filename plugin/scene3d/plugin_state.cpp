#include "plugin_state.hpp"

#include <array>
#include <atomic>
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

namespace {
std::mutex g_project_mutex;
std::string g_project_file;
}  // namespace

void set_project_file(const std::wstring& path) {
    const std::lock_guard lock(g_project_mutex);
    g_project_file = to_utf8(path);
}

std::string project_file() {
    const std::lock_guard lock(g_project_mutex);
    return g_project_file;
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
    Scene s;
    s.objects.push_back(make_text_object(look));
    s = compose_text_scene(s, look);
    // 質感の効果 (グラデーション・発光など) はシーンの JSON に書かないので、別に足す
    return write_scene(s) + text_effects_key(make_text_effects(look));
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

LinkedCamera linked_camera_from(const Camera& c) {
    LinkedCamera l;
    l.valid = true;
    l.eye[0] = c.position.x;
    l.eye[1] = c.position.y;
    l.eye[2] = c.position.z;
    l.target[0] = c.target.x;
    l.target[1] = c.target.y;
    l.target[2] = c.target.z;
    l.fov = c.fov;
    l.roll = c.roll;
    return l;
}

void apply_linked_camera(const LinkedCamera& l, Camera& c) {
    if (!l.valid) return;
    c.position = {l.eye[0], l.eye[1], l.eye[2]};
    c.target = {l.target[0], l.target[1], l.target[2]};
    c.fov = l.fov;
    c.roll = l.roll;
}

namespace {
struct HostCameraEntry {
    int scene_id = 0;
    std::int64_t rendering_id = -1;
    HostCamera camera;
};
// 最近の描画の分だけ持つ (描画は順に進むので、古いものは要らない)
constexpr std::size_t kHostCameraSlots = 64;
std::mutex g_camera_mutex;
std::array<HostCameraEntry, kHostCameraSlots> g_cameras;
std::size_t g_camera_next = 0;
std::atomic<bool> g_camera_seen{false};
}  // namespace

void publish_host_camera(int scene_id, std::int64_t rendering_id, const HostCamera& camera) {
    g_camera_seen = true;
    const std::lock_guard lock(g_camera_mutex);
    // 同じ描画で 2 回来たら (カメラ効果を 2 つ付けたなど) 後のもので上書きする
    for (HostCameraEntry& e : g_cameras) {
        if (e.rendering_id == rendering_id && e.scene_id == scene_id) {
            e.camera = camera;
            return;
        }
    }
    g_cameras[g_camera_next] = HostCameraEntry{scene_id, rendering_id, camera};
    g_camera_next = (g_camera_next + 1) % kHostCameraSlots;
}

bool find_host_camera(int scene_id, std::int64_t rendering_id, HostCamera& out) {
    const std::lock_guard lock(g_camera_mutex);
    for (const HostCameraEntry& e : g_cameras) {
        if (e.rendering_id == rendering_id && e.scene_id == scene_id) {
            out = e.camera;
            return true;
        }
    }
    return false;
}

bool host_camera_script_seen() { return g_camera_seen; }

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
