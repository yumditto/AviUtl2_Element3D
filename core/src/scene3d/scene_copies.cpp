#include "scene3d/scene_copies.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <string_view>
#include <unordered_set>
#include <utility>

#include "scatter_internal.hpp"
#include "scene3d/deform.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/scatter_surface.hpp"
#include "scene3d/shape.hpp"

namespace scene3d {

using namespace scatter_detail;
using text3d::Bounds;
using text3d::Mat3;
using text3d::Mat4;
using text3d::MeshVertex;
using text3d::TextMesh;
using text3d::Vec3;

namespace {

constexpr int kMaxDepth = 64;

Vec3 row_of(const Mat3& m, int i) { return {m.m[i][0], m.m[i][1], m.m[i][2]}; }

// 平面の式 dot(row, p) + base。形の座標へ移していく
struct Height {
    Vec3 row;
    float base = 0.0f;
    float at(const Vec3& p) const { return dot(row, p) + base; }
    Height through(const Mat4& m) const {  // m を掛ける前の座標での式
        const auto column = [&](int j) { return row.x * m.m[0][j] + row.y * m.m[1][j] + row.z * m.m[2][j]; };
        return {{column(0), column(1), column(2)}, column(3) + base};
    }
    float most(const Bounds& b) const {
        return row.x * (row.x > 0.0f ? b.max.x : b.min.x) + row.y * (row.y > 0.0f ? b.max.y : b.min.y) + row.z * (row.z > 0.0f ? b.max.z : b.min.z) + base;
    }
};

// 形の、down の式が一番大きい所の値
float farthest(const TextMesh& mesh, const DrawDeform& deform, const Height& down) {
    float most = -std::numeric_limits<float>::infinity();
    for (const auto* glyphs : {&mesh.glyphs, &mesh.borders}) {
        for (const text3d::ExtrudedGlyph& g : *glyphs) {
            for (const text3d::TriangleList* list : {&g.walls, &g.caps}) {
                if (deform.empty()) {
                    for (const MeshVertex& v : *list) most = std::max(most, down.at(v.pos));
                } else {
                    text3d::TriangleList moved = *list;
                    deform.move(moved);
                    for (const MeshVertex& v : moved) most = std::max(most, down.at(v.pos));
                }
            }
        }
    }
    return most;
}

}  // namespace

std::vector<const Object*> mix_choices(const Scene& scene, const Object& group, const SceneIds* ids) {
    std::unordered_set<const Object*> with_shape;
    for (const Object& o : scene.objects) {
        if (!has_shape(o)) continue;
        const Object* cur = &o;
        for (int depth = 0; cur && depth < kMaxDepth; ++depth, cur = parent_of(scene, *cur, ids)) {
            if (cur->parent != group.id) continue;
            with_shape.insert(cur);
            break;
        }
    }
    std::vector<const Object*> out;
    for (const Object& o : scene.objects) {
        if (with_shape.contains(&o)) out.push_back(&o);
    }
    return out;
}

void draw_all_copies(Scene& scene) {
    for (Object& o : scene.objects) {
        for (Deformer& d : o.deforms) d.scatter.preview = 100.0f;
    }
}

// 散布を持つ物 1 つ分
struct SceneCopies::Host {
    // 写しの所へ持っていく、ひとまとまり
    struct Part {
        Vec3 anchor;
        float lowest = 0.0f;
        float from = 0.0f, below = 1.0f;
    };
    std::shared_ptr<const SpotList> spots;  // 無ければ散布しない
    float preview = 100.0f;  // ScatterSettings::preview
    Mat3 posed;
    int seed = 1;
    bool mix = false;
    Part whole;
    std::unordered_map<std::string_view, Part> parts;  // 混ぜるとき: グループの直接の子ごと
};

SceneCopies::SceneCopies(const Scene& scene, ShapeLookup shape_of, const SceneIds* ids) : scene_(scene), shape_of_(std::move(shape_of)), ids_(ids) {}
SceneCopies::~SceneCopies() = default;

// host の中の within (host 自身か、混ぜるときの直接の子) の形で、向き down (host のピボットの座標) に一番遠い所の、点 from からの長さ
float SceneCopies::lowest(const Object& host, const Object& within, const Vec3& down, const Vec3& from) {
    const bool group = is_plain_group(host);
    struct Part {
        std::shared_ptr<const BuiltShape> shape;
        std::shared_ptr<const CopyList> copies;
        DrawDeform deform;
        Height height;
    };
    std::vector<Part> parts;
    std::string key;
    const float unit = draw_unit(host);
    for (const Object& o : scene_.objects) {
        if (!has_shape(o)) continue;
        Part p;
        Mat4 to;  // 形の座標 → host のピボットの座標
        if (group) {
            // 出す範囲の外のものは数える (出入りで、ほかの物の高さが変わらないように)
            if (o.id != within.id && !is_inside(scene_, within, o, ids_)) continue;
            bool hidden = is_disabled_tool(scene_, o, ids_);
            const Object* cur = &o;
            for (int depth = 0; cur && cur->id != host.id && depth < kMaxDepth; ++depth, cur = parent_of(scene_, *cur, ids_)) hidden = hidden || !cur->visible;
            if (hidden) continue;
            to = with_unit(matrix_to(scene_, o, &host, ids_), draw_unit(o));
        } else {
            const StackRoot root = stack_root(scene_, o, ids_);
            if (o.id != host.id && !(root.object && root.object->id == host.id)) continue;
            if (root.object) to = root.to;
            for (int i = 0; i < 3; ++i) {
                for (float& v : to.m[i]) v *= unit;
            }
        }
        p.shape = shape_of_(o);
        if (!p.shape || !p.shape->mesh || p.shape->mesh->empty()) continue;
        p.height = Height{down, -dot(down, from)}.through(to);
        p.deform = draw_deform(scene_, o, *p.shape->mesh, ids_);
        if (group) p.copies = get_all(o, *p.shape->mesh, &host);  // 中の散布 (プレビューでも、付ける高さは出力と同じにする)
        append_raw(key, p.shape->version);
        append_vec(key, p.height.row);
        append_raw(key, p.height.base);
        append_ops(key, p.deform.ops);
        if (p.deform.in_group) append_mat(key, p.deform.to);
        append_raw(key, p.copies ? p.copies->serial : std::uint64_t{0});
        parts.push_back(std::move(p));
    }
    static Recent<float> recent(64);
    if (const auto found = recent.find(key)) return *found;
    float most = -std::numeric_limits<float>::infinity();
    for (const Part& p : parts) {
        if (!p.copies) {
            most = std::max(most, farthest(*p.shape->mesh, p.deform, p.height));
            continue;
        }
        const Bounds box = p.deform.shape_box(p.shape->mesh->bounds);  // 写しは、外接直方体で
        for (const CopyMatrix& c : p.copies->items) most = std::max(most, p.height.through(text3d::to_mat4(c)).most(box));
    }
    if (!std::isfinite(most)) most = 0.0f;
    recent.put(std::move(key), most);
    return most;
}

const SceneCopies::Host& SceneCopies::host(const Object& o, const Bounds* range) {
    if (const auto it = hosts_.find(&o); it != hosts_.end()) return *it->second;
    auto h = std::make_unique<Host>();
    const auto keep = [&]() -> const Host& { return *(hosts_[&o] = std::move(h)); };
    const Deformer* step = can_scatter(o) ? scatter_step(o) : nullptr;
    if (!step) return keep();
    const ScatterSettings& s = step->scatter;
    SpotRequest r;
    r.settings = s;
    r.center = finite_or(o.transform.pivot, {});
    // ほかのオブジェクトの表面に置く (M2-50)。置けるオブジェクトが無ければ、元の 1 つだけを描く
    if (s.on_surface()) {
        const Object* target = shape_of_ ? scatter_surface_object(scene_, o, s, ids_) : nullptr;
        if (!target) return keep();
        r.surface = make_surface_request(scene_, o, s, *target, shape_of_, ids_);
        h->posed = r.surface->posed;
    }
    const std::span<const Deformer> after = std::span<const Deformer>(o.deforms).subspan(static_cast<std::size_t>(step - o.deforms.data()) + 1);
    if (!after.empty()) {
        // 後ろの変形の範囲: 散らす範囲 (表面なら置く面を囲む箱) を、変形する前の形の分だけ広げた箱 (種や数を変えても動かない)。
        // ふつうのグループでは広げない (中の物を動かしても、曲げの中心がずれないように)
        const auto half = [](float v) { return std::isfinite(v) ? std::max(v, 0.0f) * 0.5f : 0.0f; };
        const float unit = draw_unit(o);
        Bounds field;
        if (r.surface) {
            const Vec3 size = range ? (range->max - range->min) * (unit * 0.5f) : Vec3{};
            const Bounds b = surface_bounds(*r.surface).value_or(Bounds{r.center, r.center});
            field = {b.min - size, b.max + size};
        } else {
            const Vec3 around{half(s.size.x), half(s.size.y), half(s.size.z)};
            field = range ? Bounds{range->min * unit - around, range->max * unit + around} : Bounds{r.center - around, r.center + around};
        }
        r.ops = resolve_deforms(after, field);
        r.eps = deform_epsilon(r.ops, deform_range(after, field));
    }
    h->spots = make_spots(r);
    h->preview = s.preview;
    h->seed = s.seed;
    h->mix = s.mix && is_plain_group(o);
    const auto low = [&](const Object& within, const Vec3& anchor) {
        return r.surface && s.contact != SurfaceContact::Pivot ? lowest(o, within, row_of(h->posed, 1), anchor) : 0.0f;
    };
    if (!h->mix) {
        h->whole = {r.center, low(o, r.center), 0.0f, 1.0f};
        return keep();
    }
    const std::vector<const Object*> choices = mix_choices(scene_, o, ids_);
    double total = 0.0, sum = 0.0;
    const auto weight = [&](const Object* c) { return static_cast<double>(std::max(finite_or(s.weight(c->id), 0.0f), 0.0f)); };
    for (const Object* c : choices) total += weight(c);
    for (const Object* c : choices) {
        const double from = total > 0.0 ? sum / total : 1.0;
        sum += weight(c);
        const Vec3 anchor = finite_or(c->transform.position, {});  // 子のピボットの、グループの中での場所
        h->parts[c->id] = {anchor, low(*c, anchor), static_cast<float>(from), total > 0.0 ? static_cast<float>(sum / total) : 1.0f};
    }
    return keep();
}

std::shared_ptr<const CopyList> SceneCopies::collect(const Object& root, const Mat4& to, const Bounds& range, const Object* object, const Object* stop, bool all) {
    cut_ = false;
    if (stop && (stop->id == root.id || is_inside(scene_, root, *stop, ids_))) return nullptr;
    bool cut = false;  // host() の中でも、中の散布を引く
    const auto shown = [all](const Host& h, std::shared_ptr<const CopyList> list) {
        const std::size_t count = all ? list->items.size() : preview_copy_count(h.preview, list->items.size());
        return first_copies(std::move(list), count);
    };
    std::shared_ptr<const CopyList> out;
    if (!is_plain_group(root)) {
        const Host& h = host(root, &range);
        if (h.spots) {
            Mat4 px = to;
            const float unit = draw_unit(root);
            for (int i = 0; i < 3; ++i) {
                for (float& v : px.m[i]) v *= unit;
            }
            out = shown(h, place_copies(*h.spots, {px, h.whole.anchor, h.posed, h.whole.lowest, h.seed, 0.0f, 1.0f}));
        }
    }
    // 囲んでいるふつうのグループ
    const Object* child = &root;
    const Object* cur = parent_of(scene_, root, ids_);
    for (int depth = 0; cur && !(stop && cur->id == stop->id) && depth < kMaxDepth; ++depth, child = cur, cur = parent_of(scene_, *cur, ids_)) {
        if (!is_plain_group(*cur) || !scatter_step(*cur)) continue;
        const Host& h = host(*cur, nullptr);
        if (!h.spots) continue;
        const Host::Part* part = &h.whole;
        if (h.mix) {
            const auto it = h.parts.find(child->id);
            if (it == h.parts.end()) continue;
            part = &it->second;
        }
        const Mat4 px = object ? with_unit(matrix_to(scene_, *object, cur, ids_), draw_unit(*object))
                               : with_unit(matrix_to(scene_, root, cur, ids_), draw_unit(root));
        const std::shared_ptr<const CopyList> list = shown(h, place_copies(*h.spots, {px, part->anchor, h.posed, part->lowest, h.seed, part->from, part->below}));
        if (!out) {
            out = list;
            continue;
        }
        cut = cut || list->items.size() * out->items.size() > kMaxNestedCopies;
        out = nest_copies(*list, *out, kMaxNestedCopies);
    }
    cut_ = cut;
    return out;
}

std::shared_ptr<const CopyList> SceneCopies::find(const Object& object, const TextMesh& mesh, const Object* stop, bool all) {
    const StackRoot root = stack_root(scene_, object, ids_);
    if (!root.object) return collect(object, {}, mesh.bounds, &object, stop, all);
    return collect(*root.object, root.to, mesh.group_bounds ? *mesh.group_bounds : mesh.bounds, &object, stop, all);
}

std::shared_ptr<const CopyList> SceneCopies::get(const Object& object, const TextMesh& mesh, const Object* stop) { return find(object, mesh, stop, false); }

std::shared_ptr<const CopyList> SceneCopies::get_all(const Object& object, const TextMesh& mesh, const Object* stop) { return find(object, mesh, stop, true); }

std::shared_ptr<const CopyList> SceneCopies::get_stack(const Object& root, const Bounds& range, const Object* stop) {
    return collect(root, {}, range, nullptr, stop, true);
}

Bounds SceneCopies::drawn_bounds(const Object& object, const TextMesh& mesh, const Object* stop) {
    const Bounds box = draw_deform(scene_, object, mesh, ids_).shape_box(mesh.bounds);
    const std::shared_ptr<const CopyList> copies = get_all(object, mesh, stop);
    return copies ? copies_bounds(*copies, box) : box;
}

std::size_t SceneCopies::placed(const Object& o) {
    const Host& h = host(o, nullptr);
    return h.spots ? h.spots->items.size() : 0;
}

}  // namespace scene3d
