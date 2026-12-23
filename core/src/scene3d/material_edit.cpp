#include "scene3d/material_edit.hpp"

#include <algorithm>
#include <charconv>
#include <map>
#include <set>

#include "scene3d/hierarchy.hpp"
#include "scene3d/model.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "text3d/extrude.hpp"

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
    if (preset) apply_preset_values(m, *preset);
    m.name = std::move(name);
    return add_material(scene, std::move(m));
}

std::string add_material(Scene& scene, Material values) {
    values.id = make_unique_id(scene, "m");
    if (values.name.empty()) values.name = "質感";
    scene.materials.push_back(std::move(values));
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

bool accepts_materials(const Object& o) {
    switch (o.type) {
        case ObjectType::Shape:
        case ObjectType::Extrude:
        case ObjectType::Revolve:
        case ObjectType::Sweep:
        case ObjectType::Text:  // ダイアログの文字も (M1-10)
            return true;
        case ObjectType::Model:
            return !o.model.materials.empty();
        default:
            return false;  // ライト・カメラ・グループ
    }
}

std::vector<int> material_slots_of(const Object& o) {
    std::vector<int> out;
    if (!accepts_materials(o)) return out;
    switch (o.type) {
        case ObjectType::Shape:
            out = {kSlotFront};
            break;
        case ObjectType::Revolve:
        case ObjectType::Sweep:
            out = {kSlotFront, kSlotBack, kSlotSide};
            break;
        case ObjectType::Extrude:
        case ObjectType::Text:
            out = {kSlotFront, kSlotBevel, kSlotSide, kSlotBack};
            for (std::size_t i = 0; i < o.borders.size(); ++i) out.push_back(kSlotBorder + static_cast<int>(i));
            break;
        case ObjectType::Model:
            for (std::size_t i = 0; i < o.model.slot_count(); ++i) out.push_back(kSlotModel + static_cast<int>(i));
            break;
        default:
            break;
    }
    return out;
}

int material_slot_at(const Object& o, text3d::FaceId face, std::uint32_t glyph_material) {
    if (!accepts_materials(o)) return -1;
    switch (o.type) {
        case ObjectType::Shape:
            return kSlotFront;  // 図形は全部の面が前面の質感
        case ObjectType::Revolve:
        case ObjectType::Sweep:
            // 表 = Front、裏 = Back、切り口 = Side (revolve.cpp・sweep.cpp)
            if (face.group == text3d::FaceGroup::Back) return kSlotBack;
            if (face.group == text3d::FaceGroup::Side) return kSlotSide;
            return kSlotFront;
        case ObjectType::Extrude:
        case ObjectType::Text: {
            if (face.layer > 0) {
                const std::size_t border = face.layer - 1u;
                return border < o.borders.size() ? kSlotBorder + static_cast<int>(border) : -1;
            }
            switch (face.group) {
                case text3d::FaceGroup::Front: return kSlotFront;
                case text3d::FaceGroup::FrontBevel:
                case text3d::FaceGroup::BackBevel: return kSlotBevel;
                case text3d::FaceGroup::Side: return kSlotSide;
                case text3d::FaceGroup::Back: return kSlotBack;
            }
            return kSlotFront;
        }
        case ObjectType::Model: {
            // 塊の質感の番号 (glTF・OBJ)、無ければ面の枠 (SVG。model_material_face)
            const int index = glyph_material != text3d::kNoGlyphMaterial ? static_cast<int>(glyph_material)
                                                                        : model_material_index(face);
            return index >= 0 && index < static_cast<int>(o.model.slot_count()) ? kSlotModel + index : -1;
        }
        default:
            return -1;
    }
}

std::string drop_material(Scene& scene, Object& object, std::span<const int> slots, std::string_view id_view,
                          const Material* make) {
    if (!accepts_materials(object)) return {};
    // 割り当てられる枠があるか先に見る (無いのに新しい質感だけ作らない)
    std::vector<int> usable;
    for (const int slot : slots) {
        if (material_slot(object, slot)) usable.push_back(slot);
    }
    if (usable.empty()) return {};
    std::string id(id_view);
    if (make) {
        id = add_material(scene, *make);
    } else if (id.empty() || index_of_material(scene, id) >= scene.materials.size()) {
        return {};
    }
    for (const int slot : usable) assign_slot_material(scene, object, slot, id);
    return id;
}

void replace_material_values(Material& m, const Material& values) {
    std::string id = std::move(m.id), name = std::move(m.name);
    m = values;
    m.id = std::move(id);
    m.name = std::move(name);
}

std::string set_slot_values(Scene& scene, Object& object, int slot, const Material& values) {
    std::string* ref = material_slot(object, slot);
    if (!ref) return {};
    if (const std::size_t i = index_of_material(scene, *ref); i < scene.materials.size() && !is_reserved_material(*ref)) {
        const auto counts = material_use_counts(scene);
        if (const auto it = counts.find(*ref); it != counts.end() && it->second <= 1) {
            replace_material_values(scene.materials[i], values);
            return *ref;
        }
    }
    *ref = add_material(scene, values);
    return *ref;
}

std::vector<std::string> material_targets(const Scene& scene, std::span<const std::string> ids) {
    std::vector<std::string> out;
    for (std::string& id : with_descendants(scene, ids)) {
        const Object* o = find_object(scene, id);
        if (o && accepts_materials(*o) && !is_locked(scene, *o)) out.push_back(std::move(id));
    }
    return out;
}

std::string assign_material_to_objects(Scene& scene, std::span<const std::string> ids, std::string_view id_view,
                                       const Material* make) {
    const std::vector<std::string> found = material_targets(scene, ids);
    const std::set<std::string, std::less<>> targets(found.begin(), found.end());
    std::string id(id_view);
    if (targets.empty()) return {};
    if (make) {
        id = add_material(scene, *make);
    } else if (id.empty() || index_of_material(scene, id) >= scene.materials.size()) {
        return {};
    }
    for (Object& o : scene.objects) {
        if (!targets.count(o.id)) continue;
        for (const int slot : material_slots_of(o)) assign_slot_material(scene, o, slot, id);
    }
    return id;
}

bool follow_opacity(Material& m, float before) {
    if (m.alpha_mode != AlphaMode::Opaque || !(before >= 1.0f) || !(m.opacity < 1.0f)) return false;
    m.alpha_mode = AlphaMode::Blend;
    return true;
}

void set_texture_file(Material& m, TextureKind kind, AssetPath file) {
    TextureSlot& slot = m.texture(kind);
    if (file.empty()) {
        slot = TextureSlot{};
        return;
    }
    const bool added = slot.file.empty();
    slot.file = std::move(file);
    slot.enabled = true;
    if (!added) return;
    switch (kind) {
        case TextureKind::BaseColor:
            m.base_color = {1.0f, 1.0f, 1.0f};
            break;
        case TextureKind::Metallic:
            m.metallic = 1.0f;
            break;
        case TextureKind::Roughness:
            m.roughness = 1.0f;
            break;
        case TextureKind::MetallicRoughness:
            m.metallic = m.roughness = 1.0f;
            break;
        case TextureKind::Emission:
            if (m.emission.x <= 0.0f && m.emission.y <= 0.0f && m.emission.z <= 0.0f) m.emission = {1.0f, 1.0f, 1.0f};
            break;
        case TextureKind::Opacity:
            if (m.alpha_mode == AlphaMode::Opaque) {
                m.alpha_mode = AlphaMode::Blend;
                m.opacity = 1.0f;
            }
            break;
        case TextureKind::Normal:
        case TextureKind::Occlusion:
        case TextureKind::Height:
            break;
    }
}

int copy_texture_uv(Material& m, TextureKind from) {
    const TextureSlot src = m.texture(from);
    int n = 0;
    for (std::size_t i = 0; i < m.textures.size(); ++i) {
        TextureSlot& t = m.textures[i];
        if (i == static_cast<std::size_t>(from) || t.file.empty()) continue;
        t.scale_x = src.scale_x;
        t.scale_y = src.scale_y;
        t.offset_x = src.offset_x;
        t.offset_y = src.offset_y;
        t.rotation = src.rotation;
        t.wrap = src.wrap;
        ++n;
    }
    return n;
}

std::vector<AssetPath> scene_textures(const Scene& scene) {
    std::vector<AssetPath> out;
    for (const Material& m : scene.materials) {
        for (const TextureSlot& t : m.textures) {
            if (!t.file.empty() && std::find(out.begin(), out.end(), t.file) == out.end()) out.push_back(t.file);
        }
    }
    return out;
}

std::string add_model_slot(Object& object, std::string material) {
    if (object.type != ObjectType::Model) return {};
    // 番号は今あるもの (割り当てが指すものも) の最大 + 1。変形の id (next_deformer_id) と同じ
    int top = 0;
    const auto see = [&](std::string_view id) {
        int n = 0;
        if (id.size() < 2 || id.front() != 's') return;
        const auto r = std::from_chars(id.data() + 1, id.data() + id.size(), n);
        if (r.ec == std::errc{} && r.ptr == id.data() + id.size()) top = std::max(top, n);
    };
    for (const ModelSlot& s : object.model.slots) see(s.id);
    for (const ModelMeshSlot& m : object.model.meshes) see(m.slot);
    object.model.slots.push_back({"s" + std::to_string(top + 1), std::move(material)});
    return object.model.slots.back().id;
}

bool remove_model_slot(Object& object, std::string_view slot_view) {
    const std::string slot(slot_view);  // 消す相手の中を指していることがある
    if (std::erase_if(object.model.slots, [&](const ModelSlot& s) { return s.id == slot; }) == 0) return false;
    std::erase_if(object.model.meshes, [&](const ModelMeshSlot& m) { return m.slot == slot; });
    return true;
}

bool assign_mesh_slot(Object& object, std::span<const std::string> meshes, std::string_view slot_view) {
    if (object.type != ObjectType::Model) return false;
    const std::string slot(slot_view);
    if (!slot.empty() && model_slot_index(object.model, slot) < 0) return false;
    const std::set<std::string, std::less<>> names(meshes.begin(), meshes.end());
    std::erase_if(object.model.meshes, [&](const ModelMeshSlot& m) { return names.count(m.mesh) > 0; });
    if (slot.empty()) return true;
    for (const std::string& name : names) object.model.meshes.push_back({name, slot});
    return true;
}

std::string assign_mesh_material(Scene& scene, Object& object, std::span<const std::string> meshes, std::string_view material) {
    if (object.type != ObjectType::Model || meshes.empty() || material.empty()) return {};
    if (index_of_material(scene, material) >= scene.materials.size()) return {};
    ModelProps& mp = object.model;
    std::string slot;
    for (const ModelSlot& s : mp.slots) {
        if (s.material == material) {
            slot = s.id;
            break;
        }
    }
    if (slot.empty()) {
        // 選んだメッシュがみな同じスロットで、ほかのメッシュが使っていなければ、そのスロットの質感を替える
        const std::string current(mesh_slot(object, meshes.front()));
        const std::set<std::string, std::less<>> names(meshes.begin(), meshes.end());
        std::size_t inside = 0, outside = 0;  // そのスロットを使う、選んだメッシュ・選んでいないメッシュの数
        for (const ModelMeshSlot& m : mp.meshes) {
            if (m.slot == current) ++(names.count(m.mesh) ? inside : outside);
        }
        const bool own = !current.empty() && inside == names.size() && outside == 0;
        if (own) {
            mp.slots[static_cast<std::size_t>(model_slot_index(mp, current))].material = std::string(material);
            return current;
        }
        slot = add_model_slot(object, std::string(material));
    }
    assign_mesh_slot(object, meshes, slot);
    return slot;
}

std::string_view mesh_slot(const Object& object, std::string_view mesh) {
    for (const ModelMeshSlot& m : object.model.meshes) {
        if (m.mesh == mesh && model_slot_index(object.model, m.slot) >= 0) return m.slot;
    }
    return {};
}

void prune_mesh_slots(Object& object, std::span<const std::string> file_meshes) {
    const std::set<std::string_view> names(file_meshes.begin(), file_meshes.end());
    std::erase_if(object.model.meshes, [&](const ModelMeshSlot& m) { return !names.count(m.mesh); });
}

}  // namespace scene3d
