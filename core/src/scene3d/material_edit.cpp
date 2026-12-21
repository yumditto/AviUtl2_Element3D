#include "scene3d/material_edit.hpp"

#include <algorithm>
#include <map>
#include <set>

#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"

namespace scene3d {

namespace {

std::string_view owner_of(std::string_view target) { return target.substr(0, target.find('.')); }

std::size_t index_of_material(const Scene& scene, std::string_view id) {
    for (std::size_t i = 0; i < scene.materials.size(); ++i) {
        if (scene.materials[i].id == id) return i;
    }
    return scene.materials.size();
}

// 質感のキーとコントロールの結び付けを消す
void erase_material_targets(Scene& scene, const std::set<std::string, std::less<>>& ids) {
    std::erase_if(scene.animation, [&](const Track& t) { return ids.count(owner_of(t.target)) > 0; });
    for (Control& c : scene.controls) {
        std::erase_if(c.bindings, [&](const ControlBinding& b) { return ids.count(owner_of(b.target)) > 0; });
    }
}

// 質感 (とキー・結び付け) を消し、指していた枠を空にする
void erase_materials(Scene& scene, const std::set<std::string, std::less<>>& ids) {
    if (ids.empty()) return;
    for (Object& o : scene.objects) {
        for_each_material_ref(o, [&](std::string& ref) {
            if (ids.count(ref)) ref.clear();
        });
    }
    std::erase_if(scene.materials, [&](const Material& m) { return ids.count(m.id) > 0; });
    erase_material_targets(scene, ids);
}

// from のキーを to へ写す (宛先の前半だけを付け替える)
void copy_material_tracks(Scene& scene, std::string_view from, const std::string& to) {
    const std::size_t n = scene.animation.size();  // 足したものは見ない
    for (std::size_t i = 0; i < n; ++i) {
        if (owner_of(scene.animation[i].target) != from) continue;
        Track copy = scene.animation[i];
        copy.target = to + copy.target.substr(from.size());
        scene.animation.push_back(std::move(copy));
    }
}

}  // namespace

std::unordered_map<std::string, int> material_use_counts(const Scene& scene) {
    std::unordered_map<std::string, int> counts;
    for (const Material& m : scene.materials) counts.emplace(m.id, 0);
    for (const Object& o : scene.objects) {
        for_each_material_ref(o, [&](const std::string& ref) {
            if (ref.empty()) return;
            if (const auto it = counts.find(ref); it != counts.end()) ++it->second;
        });
    }
    return counts;
}

std::vector<std::string> unused_materials(const Scene& scene) {
    const std::unordered_map<std::string, int> counts = material_use_counts(scene);
    std::vector<std::string> out;
    for (const Material& m : scene.materials) {
        if (is_reserved_material(m.id)) continue;
        if (const auto it = counts.find(m.id); it != counts.end() && it->second == 0) out.push_back(m.id);
    }
    return out;
}

std::string add_material(Scene& scene, std::string name, std::optional<text3d::MaterialPreset> preset) {
    Material m;
    m.id = make_unique_id(scene, "m");
    if (preset) apply_preset_values(m, *preset);
    m.name = name.empty() ? std::string("質感") : std::move(name);
    scene.materials.push_back(std::move(m));
    return scene.materials.back().id;
}

std::string duplicate_material(Scene& scene, std::string_view id_view) {
    const std::string id(id_view);  // 足すと id_view の指す先が動くことがある
    const std::size_t i = index_of_material(scene, id);
    if (i >= scene.materials.size()) return {};
    Material copy = scene.materials[i];
    copy.id = make_unique_id(scene, "m");
    copy.name += " のコピー";
    const std::string copy_id = copy.id;
    scene.materials.insert(scene.materials.begin() + static_cast<std::ptrdiff_t>(i) + 1, std::move(copy));
    copy_material_tracks(scene, id, copy_id);
    return copy_id;
}

bool delete_material(Scene& scene, std::string_view id) {
    if (is_reserved_material(id) || index_of_material(scene, id) >= scene.materials.size()) return false;
    erase_materials(scene, {std::string(id)});
    return true;
}

int remove_unused_materials(Scene& scene) {
    const std::vector<std::string> unused = unused_materials(scene);
    erase_materials(scene, std::set<std::string, std::less<>>(unused.begin(), unused.end()));
    return static_cast<int>(unused.size());
}

bool rename_material(Scene& scene, std::string_view id, std::string name) {
    const std::size_t i = index_of_material(scene, id);
    if (i >= scene.materials.size()) return false;
    scene.materials[i].name = std::move(name);
    return true;
}

bool move_material(Scene& scene, std::string_view id, int to) {
    const std::size_t from = index_of_material(scene, id);
    if (from >= scene.materials.size()) return false;
    const std::size_t last = scene.materials.size() - 1;
    const std::size_t dest = to < 0 ? 0 : std::min(static_cast<std::size_t>(to), last);
    if (dest == from) return true;
    Material m = std::move(scene.materials[from]);
    scene.materials.erase(scene.materials.begin() + static_cast<std::ptrdiff_t>(from));
    scene.materials.insert(scene.materials.begin() + static_cast<std::ptrdiff_t>(dest), std::move(m));
    return true;
}

std::string copy_materials(const Scene& scene, std::span<const std::string> ids) {
    Scene clip;
    clip.settings = scene.settings;
    std::set<std::string, std::less<>> owners;
    for (const Material& m : scene.materials) {
        if (std::find(ids.begin(), ids.end(), m.id) == ids.end()) continue;
        clip.materials.push_back(m);
        owners.insert(m.id);
    }
    for (const Track& t : scene.animation) {
        if (owners.count(owner_of(t.target))) clip.animation.push_back(t);
    }
    return write_scene_compact(clip);
}

std::vector<std::string> paste_materials(Scene& scene, std::string_view text) {
    Scene clip;
    if (!parse_scene(text, clip).ok) return {};
    std::map<std::string, std::string, std::less<>> ids;  // コピー元の id → 新しい id
    std::vector<std::string> added;
    for (Material& m : clip.materials) {
        const std::string from = m.id;
        m.id = make_unique_id(scene, "m");
        ids[from] = m.id;
        added.push_back(m.id);
        scene.materials.push_back(std::move(m));
    }
    for (const Track& t : clip.animation) {
        const std::string_view owner = owner_of(t.target);
        const auto it = ids.find(owner);
        if (it == ids.end()) continue;
        Track copy = t;
        copy.target = it->second + t.target.substr(owner.size());
        scene.animation.push_back(std::move(copy));
    }
    return added;
}

bool assign_slot_material(Scene& scene, Object& object, int slot, std::string_view id) {
    std::string* ref = material_slot(object, slot);
    if (!ref) return false;
    if (!id.empty() && index_of_material(scene, id) >= scene.materials.size()) return false;
    *ref = std::string(id);
    return true;
}

std::string make_slot_material_unique(Scene& scene, Object& object, int slot) {
    std::string* ref = material_slot(object, slot);
    if (!ref || ref->empty()) return {};
    const std::string copy = duplicate_material(scene, *ref);
    if (copy.empty()) return {};
    *ref = copy;
    return copy;
}

}  // namespace scene3d
