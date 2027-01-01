#include "scene3d/object_edit.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <type_traits>

#include "scene3d/hierarchy.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/revolve.hpp"
#include "scene3d/sweep.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/scene_text.hpp"
#include "scene3d/text_anim_edit.hpp"
#include "scene3d/text_look.hpp"
#include "scene3d/text_style_fields.hpp"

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
    for (ModelSlot& s : o.model.slots) fix(s.material);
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
    for (const ModelSlot& s : o.model.slots) add(s.material);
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
        case BasicShapeKind::Gem: return "宝石";
        case BasicShapeKind::Quartz: return "水晶";
    }
    return "図形";
}

std::string add_shape(Scene& scene, BasicShapeKind kind) {
    Object o;
    o.id = make_unique_id(scene, "o");
    o.type = ObjectType::Shape;
    o.name = shape_kind_label(kind);
    o.shape.kind = kind;
    o.shape.size = default_shape_size(kind);
    scene.objects.push_back(std::move(o));
    return scene.objects.back().id;
}

const char* profile_kind_label(ProfileKind kind) {
    switch (kind) {
        case ProfileKind::Rectangle: return "長方形";
        case ProfileKind::Ellipse: return "楕円";
        case ProfileKind::Polygon: return "多角形";
        case ProfileKind::Star: return "星";
        case ProfileKind::Heart: return "ハート";
        case ProfileKind::Path: return "パス";
    }
    return "押し出し";
}

ExtrudeProps default_extrude(ProfileKind kind) {
    ExtrudeProps e;
    e.kind = kind;
    switch (kind) {
        case ProfileKind::Rectangle: e.size = {280.0f, 160.0f, 40.0f}; break;
        case ProfileKind::Polygon: e.sides = 6; break;
        case ProfileKind::Heart: e.size = {240.0f, 220.0f, 40.0f}; break;
        case ProfileKind::Path: e.path = default_profile_path(); break;
        default: break;
    }
    return e;
}

std::string add_extrude(Scene& scene, ProfileKind kind) {
    Object o;
    o.id = make_unique_id(scene, "o");
    o.type = ObjectType::Extrude;
    o.name = profile_kind_label(kind);
    o.extrude = default_extrude(kind);
    o.bevel.profile = text3d::BevelProfile::Round;
    o.bevel.sides = text3d::BevelSides::Front;
    o.bevel.width = 4.0f;
    o.bevel.depth = 4.0f;
    scene.objects.push_back(std::move(o));
    return scene.objects.back().id;
}

std::string add_revolve(Scene& scene) {
    Object o;
    o.id = make_unique_id(scene, "o");
    o.type = ObjectType::Revolve;
    o.name = "回転体";
    o.revolve.path = default_revolve_path();
    scene.objects.push_back(std::move(o));
    return scene.objects.back().id;
}

std::string add_sweep(Scene& scene) {
    Object o;
    o.id = make_unique_id(scene, "o");
    o.type = ObjectType::Sweep;
    o.name = "スイープ";
    o.sweep.section = default_sweep_section();
    o.sweep.rail = default_sweep_rail();
    scene.objects.push_back(std::move(o));
    return scene.objects.back().id;
}

std::string add_helix(Scene& scene) {
    const std::string id = add_sweep(scene);
    Object& o = scene.objects.back();
    o.name = "螺旋";
    o.sweep.section_kind = SweepSectionKind::Circle;
    o.sweep.radius = 16.0f;
    o.sweep.rail = sweep_circle_section(160.0f);  // 円の輪 (閉じた 4 点のベジェ)
    o.sweep.turns = 4.0f;
    o.sweep.depth = 80.0f;
    return id;
}

const char* material_slot_label(const Object& object, int slot) {
    if (object.type == ObjectType::Revolve || object.type == ObjectType::Sweep) {
        switch (slot) {
            case kSlotFront: return "表";
            case kSlotSide: return "切り口";
            case kSlotBack: return "裏";
            default: return "";
        }
    }
    switch (slot) {
        case kSlotFront: return "前面";
        case kSlotBevel: return "ベベル";
        case kSlotSide: return "側面";
        case kSlotBack: return "背面";
        default: return "";
    }
}

std::string* material_slot(Object& object, int slot) {
    switch (slot) {
        case kSlotFront: return &object.materials.front;
        case kSlotBevel: return &object.materials.bevel;
        case kSlotSide: return &object.materials.side;
        case kSlotBack: return &object.materials.back;
        default: break;
    }
    if (slot >= kSlotModel) {
        const std::size_t i = static_cast<std::size_t>(slot - kSlotModel);
        const std::size_t files = object.model.materials.size();
        if (i < files) return &object.model.materials[i];
        if (i < object.model.slot_count()) return &object.model.slots[i - files].material;  // 追加したスロット (M1-7)
        return nullptr;
    }
    const int border = slot - kSlotBorder;
    if (border < 0 || border >= static_cast<int>(object.borders.size())) return nullptr;
    return &object.borders[static_cast<std::size_t>(border)].material;
}

void set_slot_material(Scene& scene, Object& object, int slot, std::optional<text3d::MaterialPreset> preset, Vec3 color) {
    std::string* id = material_slot(object, slot);
    if (!id) return;
    if (!preset) {
        if (slot != kSlotFront) id->clear();  // 前の質感は消さない (一覧の「未使用」に残る)
        return;
    }
    const Vec3 tint = *preset == text3d::MaterialPreset::ColorMetal ? color : Vec3{1.0f, 1.0f, 1.0f};
    // この枠だけが使っている質感なら値を変える (共有していればほかの物を変えないよう新しく作る)
    if (Material* m = find_material_mut(scene, *id); m && !is_reserved_material(m->id)) {
        const auto counts = material_use_counts(scene);
        if (const auto it = counts.find(m->id); it != counts.end() && it->second <= 1) {
            // 名前・ユーザーの選んだ画像・投影はそのまま (右の設定の「プリセット」と同じ)
            apply_preset_values(*m, *preset);
            m->base_color = text3d::tinted(resolve_material(*m), tint).base_color;
            return;
        }
    }
    Material m = make_preset_material(make_unique_id(scene, "m"), *preset, 1.0f, tint);
    m.name = object.name + " " +
             (slot >= kSlotModel    ? std::to_string(slot - kSlotModel + 1)
              : slot < kSlotBorder ? std::string(material_slot_label(object, slot))
                                   : "縁取り" + std::to_string(slot - kSlotBorder + 1));
    *id = m.id;
    scene.materials.push_back(std::move(m));
}

std::string add_text(Scene& scene, const TextLook& look) {
    Object o;
    o.id = make_unique_id(scene, "o");
    o.type = ObjectType::Text;
    o.name = "3Dテキスト";
    set_text_look(o, look);
    scene.objects.push_back(std::move(o));
    return scene.objects.back().id;
}

bool add_gradient_stop(Scene& scene, std::string_view id) {
    const auto it = std::find_if(scene.objects.begin(), scene.objects.end(), [&](const Object& o) { return o.id == id && is_scene_text(o); });
    if (it == scene.objects.end()) return false;
    TextGradientLook& g = it->style.gradient;
    const auto count = static_cast<std::size_t>(std::clamp(g.count, 0, text3d::kMaxGradientStops));
    if (count >= g.stops.size()) return false;
    std::vector<text3d::GradientStop> order(g.stops.begin(), g.stops.begin() + static_cast<std::ptrdiff_t>(count));
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.position < b.position; });
    // 一番空いている所の真ん中に、その場所の色で足す (足しただけでは、見た目がほとんど変わらない)
    text3d::GradientStop made = order.empty() ? text3d::GradientStop{{1.0f, 1.0f, 1.0f}, 0.0f} : order.back();
    if (order.size() == 1) made.position = made.position < 0.5f ? 1.0f : 0.0f;
    float widest = 0.0f;
    for (std::size_t i = 0; i + 1 < order.size(); ++i) {
        const float gap = order[i + 1].position - order[i].position;
        if (gap <= widest) continue;
        widest = gap;
        made = {(order[i].color + order[i + 1].color) * 0.5f, (order[i].position + order[i + 1].position) * 0.5f};
    }
    g.stops[count] = made;
    g.count = static_cast<int>(count) + 1;
    return true;
}

bool remove_gradient_stop(Scene& scene, std::string_view id, int index) {
    const auto it = std::find_if(scene.objects.begin(), scene.objects.end(), [&](const Object& o) { return o.id == id && is_scene_text(o); });
    if (it == scene.objects.end()) return false;
    TextGradientLook& g = it->style.gradient;
    const int count = std::clamp(g.count, 0, text3d::kMaxGradientStops);
    if (index < 0 || index >= count || count <= 1) return false;
    std::rotate(g.stops.begin() + index, g.stops.begin() + index + 1, g.stops.begin() + count);
    g.count = count - 1;
    // キーとコントロールは、番号で色を指している: 消した色の物は消し、後ろの色の物は 1 つ前へ
    const std::string prefix = std::string(id) + ".look.gradient.stops.";
    const auto follow = [&](std::string& target) {  // 残すなら true
        if (!target.starts_with(prefix)) return true;
        const std::size_t dot = target.find('.', prefix.size());
        if (dot == std::string::npos) return true;
        const int n = std::atoi(target.c_str() + prefix.size());
        if (n == index) return false;
        if (n > index) target = prefix + std::to_string(n - 1) + target.substr(dot);
        return true;
    };
    std::erase_if(scene.animation, [&](Track& t) { return !follow(t.target); });
    for (Control& c : scene.controls) std::erase_if(c.bindings, [&](ControlBinding& b) { return !follow(b.target); });
    return true;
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
    if (object.type != ObjectType::Shape && object.type != ObjectType::Extrude && object.type != ObjectType::Revolve &&
        object.type != ObjectType::Sweep)
        return nullptr;
    if (Material* m = find_material_mut(scene, object.materials.front)) return m;
    Material m = make_preset_material(make_unique_id(scene, "m"), text3d::MaterialPreset::Gold, 1.0f, {1.0f, 1.0f, 1.0f});
    m.name = object.name;
    object.materials.front = m.id;
    scene.materials.push_back(std::move(m));
    return &scene.materials.back();
}

void set_shape_material(Scene& scene, Object& object, text3d::MaterialPreset preset, Vec3 color) {
    if (!shape_material(scene, object)) return;
    set_slot_material(scene, object, kSlotFront, preset, color);
}

bool delete_object(Scene& scene, std::string_view id) {
    // 質感は消さない (M1-1。使う物が無くなった質感は一覧の「未使用」に残り、「未使用を削除」で消す)
    return remove_object(scene, std::string(id));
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
    for (const TextAnimator& a : scene.text_animators) {  // 写す文字に掛けている文字アニメ (M2-81)
        if (!owners.count(a.object)) continue;
        clip.text_animators.push_back(a);
        owners.insert(a.id);
    }
    for (const Track& t : scene.animation) {
        if (owners.count(owner_of(t.target))) clip.animation.push_back(t);
    }
    return write_scene_compact(clip);
}

namespace {

// 貼り付けの中身。share_materials なら、貼り付け先に同じ id の質感があればそれを使う (複製。質感もキーも写さない)
std::vector<std::string> paste_objects_impl(Scene& scene, std::string_view text, bool share_materials) {
    Scene clip;
    if (!parse_scene(text, clip).ok) return {};
    std::map<std::string, std::string> materials;  // コピー元の id → 新しい id
    std::map<std::string, std::string> objects;
    std::map<std::string, std::string> animators;
    std::set<std::string> referenced;  // オブジェクトから指されている質感
    for (const Object& o : clip.objects) {
        for (const std::string& r : material_refs(o)) referenced.insert(r);
    }
    for (const Material& m : clip.materials) {
        if (!referenced.count(m.id)) continue;
        if (share_materials && find_material(scene, m.id)) continue;  // そのまま同じ質感を指す
        Material copy = m;
        copy.id = make_unique_id(scene, "m");
        materials[m.id] = copy.id;
        scene.materials.push_back(std::move(copy));
    }
    std::vector<std::string> added;
    for (const Object& o : clip.objects) {
        if (o.id == kTextObjectId || o.id.rfind("_", 0) == 0) continue;
        objects[o.id] = make_unique_id(scene, o.type == ObjectType::Light ? "l" : o.type == ObjectType::Camera ? "c" : "o");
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
        for (std::string* ref : {&copy.camera.focus_object, &copy.camera.pull_object}) {  // 一緒に写した物にピントを合わせている
            if (const auto f = objects.find(*ref); f != objects.end()) *ref = f->second;
        }
        for (Deformer& d : copy.deforms) {  // くり抜き・合体の形 (M2-46)
            if (const auto f = objects.find(d.object); d.combines() && f != objects.end()) d.object = f->second;
            // 散布で置くオブジェクト (M2-50): 一緒に写せばその写し、写さなければ同じ物 (貼り付け先に無ければ未選択)
            std::string& on = d.scatter.surface;
            if (const auto f = objects.find(on); f != objects.end()) {
                on = f->second;
            } else if (!find_object(scene, on)) {
                on.clear();
            }
            // グループの中の物を混ぜる割合 (M2-51)。中の物は一緒に写る
            std::vector<MixWeight> weights;
            for (const MixWeight& w : d.scatter.weights) {
                if (const auto f = objects.find(w.object); f != objects.end()) weights.push_back({f->second, w.weight});
            }
            d.scatter.weights = std::move(weights);
        }
        remap_materials(copy, materials, scene);
        scene.objects.push_back(std::move(copy));
        added.push_back(it->second);
    }
    for (const TextAnimator& a : clip.text_animators) {  // 相手を、写した文字へ付け替える (M2-81)
        const auto to = objects.find(a.object);
        if (to == objects.end()) continue;
        TextAnimator copy = a;
        copy.id = make_unique_id(scene, "textanim");
        copy.object = to->second;
        animators[a.id] = copy.id;
        scene.text_animators.push_back(std::move(copy));
    }
    for (const Track& t : clip.animation) {
        const std::string owner = owner_of(t.target);
        std::string to;
        if (const auto a = objects.find(owner); a != objects.end()) to = a->second;
        if (const auto b = materials.find(owner); b != materials.end()) to = b->second;
        if (const auto c = animators.find(owner); c != animators.end()) to = c->second;
        if (to.empty()) continue;
        Track copy = t;
        copy.target = to + t.target.substr(owner.size());
        scene.animation.push_back(std::move(copy));
    }
    prune_boolean_steps(scene);  // 一緒に写さなかった形の段は持たない
    return added;
}

}  // namespace

std::vector<std::string> paste_objects(Scene& scene, std::string_view text) { return paste_objects_impl(scene, text, false); }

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
    const std::vector<std::string> added = paste_objects_impl(scene, copy_objects(scene, ids), true);  // 質感は共有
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
    // 親のくり抜き・合体の段で使う形なら、コピーも同じ組み合わせ方で、すぐ後の段に (M2-46)
    for (Object& host : scene.objects) {
        if (parent.empty() || host.id != parent) continue;
        const int step = boolean_step_of(host, id);
        if (step < 0 || boolean_step_count(host) >= kMaxBooleanSteps) break;
        Deformer d = host.deforms[static_cast<std::size_t>(step)];
        d.id = next_deformer_id(host.deforms);
        d.object = copy_id;
        host.deforms.insert(host.deforms.begin() + step + 1, std::move(d));
        break;
    }
    return copy_id;
}

namespace {

// 分割の時間 time にキーを足す (12/22): 値はその時間の値。time を含む区間のイージングは、ベジェ (中継点なし) なら
// 形を保って 2 つに分け、直線・止める はそのまま。ほかのイージングは前の区間と同じ形を後ろにも使う (動きが少し変わる)
void insert_split_key(Track& tr, double time, double tolerance) {
    if (tr.keys.empty() || find_key(tr, time, tolerance) >= 0) return;
    const bool hold = tr.target.ends_with(kTextStringProperty);  // 文字列のキー (M2-80) は「止める」だけ
    std::vector<float> v;
    if (!sample_track(tr, time, v, hold)) return;
    std::size_t next = 0;
    while (next < tr.keys.size() && tr.keys[next].t < time) ++next;
    Key added;
    added.t = time;
    added.v = v;
    if (hold) {
        added.hold();
        tr.keys.insert(tr.keys.begin() + static_cast<std::ptrdiff_t>(next), std::move(added));
        return;
    }
    if (next == 0 || next == tr.keys.size()) {
        // 最初のキーより前・最後のキーより後: 値は変わらない区間なので、直線のキー
        tr.keys.insert(tr.keys.begin() + static_cast<std::ptrdiff_t>(next), std::move(added));
        return;
    }
    Key& k0 = tr.keys[next - 1];
    const Key& k1 = tr.keys[next];
    static_cast<EaseCurve&>(added) = static_cast<const EaseCurve&>(k0);
    if (k0.ease == Ease::Bezier && k0.curve.empty() && k1.t > k0.t) {
        // 反転は点を 180 度回したベジェと同じ
        float x1 = k0.bezier[0], y1 = k0.bezier[1], x2 = k0.bezier[2], y2 = k0.bezier[3];
        if (k0.reverse) {
            const float rx1 = 1.0f - x2, ry1 = 1.0f - y2, rx2 = 1.0f - x1, ry2 = 1.0f - y1;
            x1 = rx1, y1 = ry1, x2 = rx2, y2 = ry2;
        }
        const double u = (time - k0.t) / (k1.t - k0.t);
        const auto bez = [](double a, double b, double s) {
            const double m = 1.0 - s;
            return 3.0 * m * m * s * a + 3.0 * m * s * s * b + s * s * s;
        };
        // x(s) = u の s (x は単調なので二分法)
        double lo = 0.0, hi = 1.0;
        for (int i = 0; i < 60; ++i) {
            const double mid = (lo + hi) * 0.5;
            (bez(x1, x2, mid) < u ? lo : hi) = mid;
        }
        const double sp = (lo + hi) * 0.5;
        // de Casteljau で s の所で 2 つに
        const auto lerp = [](double a, double b, double t) { return a + (b - a) * t; };
        const double ax = lerp(0.0, x1, sp), ay = lerp(0.0, y1, sp);
        const double bx = lerp(x1, x2, sp), by = lerp(y1, y2, sp);
        const double cx = lerp(x2, 1.0, sp), cy = lerp(y2, 1.0, sp);
        const double dx = lerp(ax, bx, sp), dy = lerp(ay, by, sp);
        const double ex = lerp(bx, cx, sp), ey = lerp(by, cy, sp);
        const double fx = lerp(dx, ex, sp), fy = lerp(dy, ey, sp);  // 分ける点 (= (u, その時の進み具合))
        if (fx > 1e-6 && fx < 1.0 - 1e-6 && std::abs(fy) > 1e-6 && std::abs(1.0 - fy) > 1e-6) {
            k0.reverse = false;
            k0.bezier = {static_cast<float>(ax / fx), static_cast<float>(ay / fy), static_cast<float>(dx / fx),
                         static_cast<float>(dy / fy)};
            added.reverse = false;
            added.bezier = {static_cast<float>((ex - fx) / (1.0 - fx)), static_cast<float>((ey - fy) / (1.0 - fy)),
                            static_cast<float>((cx - fx) / (1.0 - fx)), static_cast<float>((cy - fy) / (1.0 - fy))};
        }
    }
    tr.keys.insert(tr.keys.begin() + static_cast<std::ptrdiff_t>(next), std::move(added));
}

// 分けた文字の、出す範囲の始めと終わりから測る値 (M2-80。シャインの開始・文字アニメのタイミング) を、範囲が変わった分だけずらし、
// 分ける前と同じ時間に動くようにする。name = 「look.」の後ろ
void shift_text_time(Scene& scene, Object& text, std::string_view name, double delta) {
    const float d = static_cast<float>(std::clamp(delta, -1.0e6, 1.0e6));
    with_keyable_style_field(text.style, name, [&](auto& value) {
        if constexpr (std::is_same_v<std::remove_reference_t<decltype(value)>, float>) value += d;
    });
    if (Track* tr = find_track(scene, text.id + ".look." + std::string(name))) {
        for (Key& k : tr->keys) {
            for (float& v : k.v) v += d;
        }
    }
}

// front が time まで、back が time からになる前に呼ぶ。end = 分ける前の終わり (無ければ無限)
void keep_split_text_time(Scene& scene, Object& front, Object& back, double time, double end) {
    if (!is_scene_text(front) || !is_scene_text(back)) return;
    const double passed = time - static_cast<double>(front.time_in);
    shift_text_time(scene, back, "shine.delay", -passed);
    // 文字アニメは、時間が正なら始めから、負なら終わりから測る
    float duration = front.style.anim.duration;
    std::vector<float> v;
    if (const Track* tr = find_track(scene, front.id + ".look.anim.duration"); tr && sample_track(*tr, time, v) && !v.empty()) duration = v.front();
    if (duration >= 0.0f) shift_text_time(scene, back, "anim.timing", -passed);
    else shift_text_time(scene, front, "anim.timing", time - end);
}

// ids に、ids の文字に掛けている文字アニメの id を足す (M2-81)。文字を分ける・端を動かすとき、文字のキーと一緒に扱うもの。
// ダイアログの文字のものは入れない (出す範囲が無い)。ディレイは、遅れた分だけ前の時間のキーを読むので、今の時間でキーを
// 切り分ける (cut) と絵が変わる。そのときは入れず、分けた両方に全部のキーを残す
std::vector<std::string> with_animators(const Scene& scene, std::vector<std::string> ids, bool cut) {
    const std::set<std::string, std::less<>> texts(ids.begin(), ids.end());
    for (const TextAnimator& a : scene.text_animators) {
        if (a.object == kTextObjectId || !texts.contains(a.object) || (cut && a.kind == TextAnimKind::Delay)) continue;
        ids.push_back(a.id);
    }
    return ids;
}

// 文字を時間でずらしたとき (M2-81): その文字に掛けている文字アニメの始まり (シーンの時間) とキーも、同じだけずらす。
// 絶対の時間を値に持つのは登場・退場とタイプライターの「始まり」だけ
void slide_animators(Scene& scene, const std::vector<std::string>& texts, double delta) {
    const std::set<std::string_view> moved(texts.begin(), texts.end());
    std::set<std::string_view> ids, starts;
    for (TextAnimator& a : scene.text_animators) {
        if (!moved.contains(a.object)) continue;
        ids.insert(a.id);
        if (a.kind != TextAnimKind::Entrance && a.kind != TextAnimKind::Typewriter) continue;
        a.start = static_cast<float>(static_cast<double>(a.start) + delta);
        starts.insert(a.id);
    }
    if (ids.empty()) return;
    for (Track& tr : scene.animation) {
        const std::size_t dot = tr.target.find('.');
        const std::string_view owner = std::string_view(tr.target).substr(0, dot);
        if (!ids.contains(owner)) continue;
        const bool is_start = starts.contains(owner) && tr.target.compare(dot, std::string::npos, ".start") == 0;
        for (Key& k : tr.keys) {
            k.t += delta;
            if (!is_start) continue;
            for (float& v : k.v) v = static_cast<float>(static_cast<double>(v) + delta);
        }
    }
}

bool owned_by(const std::string& target, const std::vector<std::string>& ids) {
    return std::any_of(ids.begin(), ids.end(), [&](const std::string& id) {
        return target.size() > id.size() && target.compare(0, id.size(), id) == 0 && target[id.size()] == '.';
    });
}

}  // namespace

std::string split_object(Scene& scene, std::string_view id_view, double time) {
    const std::string id(id_view);
    const Object* src = find_object(scene, id);
    if (!src || src->id == kTextObjectId || !std::isfinite(time)) return {};
    const double in = src->time_in;
    const bool has_out = src->time_out >= 0.0f;
    if (!(time > in + same_time_width(in)) || (has_out && time_reached(time, static_cast<double>(src->time_out)))) return {};
    const std::string name = src->name;
    const float out = src->time_out;
    // 分けた両方の端にキーを置く (12/22 ゆむさん): 動いている値 (キーのあるトラック) に今の時間のキーを足してから複製し、
    // 前は今の時間より後ろ、後ろのコピーは今の時間より前のキーを消す (端の長さを変えると端のキーがついていく)
    const std::vector<std::string> one{id};
    const std::vector<std::string> front_ids = with_animators(scene, with_descendants(scene, one), true);
    for (Track& tr : scene.animation) {
        if (owned_by(tr.target, front_ids)) insert_split_key(tr, time, kSameTime);
    }
    const std::string copy = duplicate_object(scene, id);  // src は動くので、ここからは id で探す
    if (copy.empty()) return {};
    const std::vector<std::string> copy_one{copy};
    const std::vector<std::string> back_ids = with_animators(scene, with_descendants(scene, copy_one), true);
    for (Track& tr : scene.animation) {
        if (owned_by(tr.target, front_ids)) std::erase_if(tr.keys, [&](const Key& k) { return k.t > time + kSameTime; });
        if (owned_by(tr.target, back_ids)) std::erase_if(tr.keys, [&](const Key& k) { return k.t < time - kSameTime; });
    }
    const auto find = [&scene](const std::string& x) -> Object* {
        for (Object& o : scene.objects) {
            if (o.id == x) return &o;
        }
        return nullptr;
    };
    Object* a = find(id);
    Object* b = find(copy);
    if (!a || !b) return {};
    keep_split_text_time(scene, *a, *b, time, in + scene_text_time(*a, scene.settings.duration, in).length);
    a->time_out = static_cast<float>(time);
    b->name = name;
    b->time_in = static_cast<float>(time);
    b->time_out = out;
    return copy;
}

int move_edge_keys(Scene& scene, std::span<const std::string> ids, double from, double to, double tolerance) {
    if (!std::isfinite(from) || !std::isfinite(to) || std::abs(to - from) <= tolerance) return 0;
    std::vector<std::string> prefixes;
    for (const std::string& id : with_animators(scene, with_descendants(scene, ids), false)) {
        if (id != kTextObjectId) prefixes.push_back(id + ".");
    }
    int moved = 0;
    for (Track& tr : scene.animation) {
        const bool owned = std::any_of(prefixes.begin(), prefixes.end(), [&](const std::string& p) { return tr.target.starts_with(p); });
        if (!owned) continue;
        const int at = find_key(tr, from, tolerance);
        if (at < 0 || find_key(tr, to, tolerance) >= 0) continue;
        tr.keys[static_cast<std::size_t>(at)].t = to;
        std::stable_sort(tr.keys.begin(), tr.keys.end(), [](const Key& a, const Key& b) { return a.t < b.t; });
        ++moved;
    }
    return moved;
}

double slide_objects(Scene& scene, std::span<const std::string> ids, double delta) {
    if (!std::isfinite(delta) || delta == 0.0) return 0.0;
    std::vector<std::string> moved;
    for (const std::string& id : with_descendants(scene, ids)) {
        if (id != kTextObjectId && find_object(scene, id)) moved.push_back(id);
    }
    if (moved.empty()) return 0.0;
    // 始めが 0 より前にならないように (始めが 0 のものがあれば前へは動かせない)
    for (const std::string& id : moved) {
        const Object* o = find_object(scene, id);
        delta = std::max(delta, -static_cast<double>(std::max(o->time_in, 0.0f)));
    }
    if (delta == 0.0) return 0.0;
    for (const std::string& id : moved) {
        Object* o = nullptr;
        for (Object& x : scene.objects) {
            if (x.id == id) o = &x;
        }
        if (!o) continue;
        o->time_in = static_cast<float>(std::max(static_cast<double>(o->time_in) + delta, 0.0));
        if (o->time_out >= 0.0f) o->time_out = static_cast<float>(std::max(static_cast<double>(o->time_out) + delta, 0.0));
        const std::string prefix = id + ".";
        for (Track& tr : scene.animation) {
            if (!tr.target.starts_with(prefix)) continue;
            for (Key& k : tr.keys) k.t += delta;
        }
    }
    slide_animators(scene, moved, delta);
    return delta;
}

}  // namespace scene3d
