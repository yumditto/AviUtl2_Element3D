#include "scene3d/preset_places.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "scene3d/asset_path.hpp"
#include "scene3d/recent_files.hpp"

namespace scene3d {

namespace {
constexpr std::size_t kMaxPlaces = 100;  // 設定のファイルが壊れていたとき用
}

const PresetPlace* PresetPlaces::find(std::string_view path) const {
    const auto it = std::find_if(added.begin(), added.end(), [&](const PresetPlace& p) { return same_file_path(p.path, path); });
    return it == added.end() ? nullptr : &*it;
}
PresetPlace* PresetPlaces::find(std::string_view path) { return const_cast<PresetPlace*>(std::as_const(*this).find(path)); }

bool add_preset_place(PresetPlaces& places, PresetPlace place, std::string_view usual) {
    place.path = normalize_path(place.path);
    if (!is_absolute_path(place.path) || places.added.size() >= kMaxPlaces || places.find(place.path)) return false;
    if (!usual.empty() && same_file_path(place.path, usual)) return false;
    place.depth = std::clamp(place.depth, 0, kMaxPlaceDepth);
    places.added.push_back(std::move(place));
    return true;
}

void remove_preset_place(PresetPlaces& places, std::string_view path) {
    const std::string key = path_key(path);  // path が places の中を指していてもよいように先に写す
    if (path_key(places.save_to) == key) places.save_to.clear();
    std::erase_if(places.added, [&](const PresetPlace& p) { return path_key(p.path) == key; });
}

void move_preset_place(PresetPlaces& places, std::size_t from, std::size_t to) {
    std::vector<PresetPlace>& list = places.added;
    if (from >= list.size() || to >= list.size() || from == to) return;
    const auto at = [&](std::size_t i) { return list.begin() + static_cast<std::ptrdiff_t>(i); };
    if (from < to) {
        std::rotate(at(from), at(from + 1), at(to + 1));
    } else {
        std::rotate(at(to), at(from), at(from + 1));
    }
}

json::Value write_preset_places(const PresetPlaces& places) {
    json::Value out{json::Object{}};
    if (!places.usual_on) out.set("usual", false);
    if (!places.save_to.empty()) out.set("save_to", places.save_to);
    if (!places.added.empty()) {
        json::Array list;
        for (const PresetPlace& p : places.added) {
            json::Value v;
            v.set("path", p.path);
            if (!p.folder) v.set("file", true);
            if (!p.on) v.set("on", false);
            if (p.folder && p.depth != kPlaceDepth) v.set("depth", p.depth);
            list.push_back(std::move(v));
        }
        out.set("places", std::move(list));
    }
    return out;
}

PresetPlaces read_preset_places(const json::Value& value) {
    PresetPlaces out;
    if (const json::Value* v = value.find("usual")) out.usual_on = v->as_bool(true);
    if (const json::Value* list = value.find("places")) {
        for (const json::Value& v : list->as_array()) {
            PresetPlace p;
            if (const json::Value* path = v.find("path")) p.path = path->as_string();
            if (const json::Value* file = v.find("file")) p.folder = !file->as_bool();
            if (const json::Value* on = v.find("on")) p.on = on->as_bool(true);
            if (const json::Value* depth = v.find("depth"); depth && std::isfinite(depth->as_number())) {
                p.depth = static_cast<int>(std::clamp(depth->as_number(kPlaceDepth), 0.0, static_cast<double>(kMaxPlaceDepth)));
            }
            add_preset_place(out, std::move(p), {});
        }
    }
    if (const json::Value* v = value.find("save_to")) {
        // 参照先に無い場所・ファイルには保存できない
        if (const PresetPlace* p = out.find(v->as_string()); p && p->folder) out.save_to = p->path;
    }
    return out;
}

}  // namespace scene3d
