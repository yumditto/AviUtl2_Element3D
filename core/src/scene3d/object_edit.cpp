#include "scene3d/object_edit.hpp"

#include <algorithm>
#include <map>
#include <set>

#include "scene3d/hierarchy.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/text_look.hpp"

namespace scene3d {

namespace {

std::string owner_of(const std::string& target) { return target.substr(0, target.find('.')); }

Material* find_material_mut(Scene& scene, std::string_view id) {
    for (Material& m : scene.materials) {
        if (m.id == id) return &m;
    }
    return nullptr;
}

std::vector<std::string> material_refs(const Object& o) { return object_material_refs(o); }

void remap_materials(Object& o, const std::map<std::string, std::string>& map, const Scene& scene) {
    const auto fix = [&](std::string& id) {
        if (id.empty()) return;
        if (const auto it = map.find(id); it != map.end()) {
            id = it->second;
        } else if (!find_material(scene, id)) {
            id.clear();  // 貼り付け先に無い質感は外す (既定の質感で描く)
        }
    };
    fix(o.materials.front);
    fix(o.materials.bevel);
    fix(o.materials.side);
    fix(o.materials.back);
    for (Border& b : o.borders) fix(b.material);
    for (std::string& id : o.model.materials) fix(id);
}

}  // namespace

std::vector<std::string> object_material_refs(const Object& o) {
    std::vector<std::string> out;
    const auto add = [&](const std::string& id) {
        if (!id.empty() && std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
    };
    add(o.materials.front);
    add(o.materials.bevel);
    add(o.materials.side);
    add(o.materials.back);
    for (const Border& b : o.borders) add(b.material);
    for (const std::string& id : o.model.materials) add(id);
    return out;
}

const char* shape_kind_label(BasicShapeKind kind) {
    switch (kind) {
        case BasicShapeKind::Box: return "立方体";
        case BasicShapeKind::Sphere: return "球";
        case BasicShapeKind::Cylinder: return "円柱";
        case BasicShapeKind::Cone: return "円錐";
        case BasicShapeKind::Plane: return "平面";
        case BasicShapeKind::Torus: return "円環";
    }
    return "図形";
}

std::string add_shape(Scene& scene, BasicShapeKind kind) {
    Object o;
    o.id = make_unique_id(scene, "o");
    o.type = ObjectType::Shape;
    o.name = shape_kind_label(kind);
    o.shape.kind = kind;
    if (kind == BasicShapeKind::Plane) o.shape.size = {300.0f, 300.0f, 0.0f};
    if (kind == BasicShapeKind::Torus) o.shape.size = {240.0f, 240.0f, 60.0f};
    if (kind == BasicShapeKind::Cylinder || kind == BasicShapeKind::Cone) o.shape.size = {160.0f, 240.0f, 160.0f};
    scene.objects.push_back(std::move(o));
    Object& added = scene.objects.back();
    shape_material(scene, added);
    return added.id;
}

bool add_dialog_text(Scene& scene) {
    if (find_object(scene, kTextObjectId)) return false;
    Object text;
    text.id = kTextObjectId;
    text.name = "3Dテキスト";
    text.type = ObjectType::Text;
    scene.objects.insert(scene.objects.begin(), std::move(text));
    return true;
}

Material* shape_material(Scene& scene, Object& object) {
    if (object.type != ObjectType::Shape) return nullptr;
    if (Material* m = find_material_mut(scene, object.materials.front)) return m;
    Material m = make_preset_material(make_unique_id(scene, "m"), text3d::MaterialPreset::Gold, 1.0f, {1.0f, 1.0f, 1.0f});
    m.name = object.name;
    object.materials.front = m.id;
    scene.materials.push_back(std::move(m));
    return &scene.materials.back();
}

void set_shape_material(Scene& scene, Object& object, text3d::MaterialPreset preset, Vec3 color) {
    Material* m = shape_material(scene, object);
    if (!m) return;
    const Vec3 tint = preset == text3d::MaterialPreset::ColorMetal ? color : Vec3{1.0f, 1.0f, 1.0f};
    Material n = make_preset_material(m->id, preset, 1.0f, tint);
    n.name = m->name;
    *m = std::move(n);
}

bool delete_object(Scene& scene, std::string_view id_view) {
    const std::string id(id_view);
    const Object* o = find_object(scene, id);
    if (!o) return false;
    const std::vector<std::string> refs = material_refs(*o);
    if (!remove_object(scene, id)) return false;
    // ほかのオブジェクトが使っていない質感だけ消す (ダイアログの文字の質感は _text が指していなくても残す)
    for (const std::string& mid : refs) {
        if (mid.rfind("_", 0) == 0) continue;
        const bool used = std::any_of(scene.objects.begin(), scene.objects.end(), [&](const Object& other) {
            const std::vector<std::string> r = material_refs(other);
            return std::find(r.begin(), r.end(), mid) != r.end();
        });
        if (used) continue;
        std::erase_if(scene.materials, [&](const Material& m) { return m.id == mid; });
        std::erase_if(scene.animation, [&](const Track& t) { return owner_of(t.target) == mid; });
        for (Control& c : scene.controls) {
            std::erase_if(c.bindings, [&](const ControlBinding& b) { return owner_of(b.target) == mid; });
        }
    }
    return true;
}

std::string copy_objects(const Scene& scene, std::span<const std::string> ids) {
    Scene clip;
    clip.settings = scene.settings;
    std::set<std::string> owners;
    for (const Object& o : scene.objects) {
        if (o.id == kTextObjectId || std::find(ids.begin(), ids.end(), o.id) == ids.end()) continue;
        clip.objects.push_back(o);
        owners.insert(o.id);
        for (const std::string& mid : material_refs(o)) {
            if (owners.count(mid)) continue;
            if (const Material* m = find_material(scene, mid)) {
                clip.materials.push_back(*m);
                owners.insert(mid);
            }
        }
    }
    // 親がコピーに入っていなければ外す (貼り付け先の親は分からない)
    for (Object& o : clip.objects) {
        if (!owners.count(o.parent)) o.parent.clear();
    }
    for (const Track& t : scene.animation) {
        if (owners.count(owner_of(t.target))) clip.animation.push_back(t);
    }
    return write_scene_compact(clip);
}

std::vector<std::string> paste_objects(Scene& scene, std::string_view text) {
    Scene clip;
    if (!parse_scene(text, clip).ok) return {};
    std::map<std::string, std::string> materials;  // コピー元の id → 新しい id
    std::map<std::string, std::string> objects;
    for (const Material& m : clip.materials) {
        // オブジェクトから指されている質感だけ
        const bool used = std::any_of(clip.objects.begin(), clip.objects.end(), [&](const Object& o) {
            const std::vector<std::string> refs = material_refs(o);
            return std::find(refs.begin(), refs.end(), m.id) != refs.end();
        });
        if (!used) continue;
        Material copy = m;
        copy.id = make_unique_id(scene, "m");
        materials[m.id] = copy.id;
        scene.materials.push_back(std::move(copy));
    }
    std::vector<std::string> added;
    for (const Object& o : clip.objects) {
        if (o.id == kTextObjectId || o.id.rfind("_", 0) == 0) continue;
        objects[o.id] = make_unique_id(scene, o.type == ObjectType::Light ? "l" : "o");
    }
    for (const Object& o : clip.objects) {
        const auto it = objects.find(o.id);
        if (it == objects.end()) continue;
        Object copy = o;
        copy.id = it->second;
        if (const auto p = objects.find(copy.parent); p != objects.end()) {
            copy.parent = p->second;
        } else if (!copy.parent.empty() && !find_object(scene, copy.parent)) {
            copy.parent.clear();
        }
        remap_materials(copy, materials, scene);
        scene.objects.push_back(std::move(copy));
        added.push_back(it->second);
    }
    for (const Track& t : clip.animation) {
        const std::string owner = owner_of(t.target);
        std::string to;
        if (const auto a = objects.find(owner); a != objects.end()) to = a->second;
        if (const auto b = materials.find(owner); b != materials.end()) to = b->second;
        if (to.empty()) continue;
        Track copy = t;
        copy.target = to + t.target.substr(owner.size());
        scene.animation.push_back(std::move(copy));
    }
    return added;
}

std::string duplicate_object(Scene& scene, std::string_view id_view) {
    const std::string id(id_view);  // scene.objects が動くと id_view の指す先 (元の id) が消えることがある
    const Object* src = find_object(scene, id);
    if (!src || src->id == kTextObjectId) return {};
    const std::string parent = src->parent;
    const std::string name = src->name;
    // 子孫も一緒に (グループの中身)。コピーの並びはシーンの順なので、元が何番目かを覚えておく
    const std::string root[1] = {src->id};
    std::vector<std::string> ids = with_descendants(scene, root);
    std::erase(ids, std::string(kTextObjectId));  // ダイアログの文字は 1 つだけ (コピーに入らない)
    const std::size_t root_at = static_cast<std::size_t>(std::find(ids.begin(), ids.end(), id) - ids.begin());
    const std::vector<std::string> added = paste_objects(scene, copy_objects(scene, ids));
    if (root_at >= added.size()) return {};
    const std::string copy_id = added[root_at];
    // 元のすぐ後ろへ。親は元と同じ
    auto it = std::find_if(scene.objects.begin(), scene.objects.end(), [&](const Object& o) { return o.id == copy_id; });
    Object moved = std::move(*it);
    scene.objects.erase(it);
    moved.parent = parent;
    moved.name = name + " のコピー";
    const auto at = std::find_if(scene.objects.begin(), scene.objects.end(), [&](const Object& o) { return o.id == id; });
    scene.objects.insert(at == scene.objects.end() ? at : std::next(at), std::move(moved));
    return copy_id;
}

}  // namespace scene3d
