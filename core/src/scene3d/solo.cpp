#include "scene3d/solo.hpp"

#include <algorithm>
#include <string_view>

#include "scene3d/hierarchy.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/shape.hpp"

namespace scene3d {

namespace {

constexpr int kMaxDepth = 64;  // 親子の深さ (輪になった壊れたシーンで止まらないように)

bool draws(const Object& o) { return o.type != ObjectType::Empty && o.type != ObjectType::Light && o.type != ObjectType::Camera; }

// child が parent のくり抜き・合体に入っている形か。隠した形や切った段も、相手のうちに入れる (目を開けても組が変わらないように)
bool combined(const Object& parent, const Object& child) {
    return (is_boolean_group(parent) && has_shape(child)) || (can_combine(parent) && can_combine(child) && boolean_step_of(parent, child.id) >= 0);
}

// scene.objects の番号で親をたどる表 (1 フレームに 1 回作る。オブジェクトの数に比例)
struct Tree {
    SceneIds ids;
    std::vector<std::size_t> parent;  // 親の番号 (無ければ SceneIds::npos)
    explicit Tree(const Scene& scene) : ids(scene), parent(scene.objects.size(), SceneIds::npos) {
        for (std::size_t i = 0; i < parent.size(); ++i) {
            if (!scene.objects[i].parent.empty()) parent[i] = ids.object(scene.objects[i].parent);
        }
    }
    // list に入っている物
    std::vector<char> marks(std::span<const std::string> list) const {
        std::vector<char> out(parent.size(), 0);
        for (const std::string& id : list) {
            if (const std::size_t i = ids.object(id); i != SceneIds::npos) out[i] = 1;
        }
        return out;
    }
    // from から上へたどって、印の付いた物があるか (from 自身も)
    bool under(const std::vector<char>& mark, std::size_t from) const {
        for (int depth = 0; depth < kMaxDepth && from != SceneIds::npos; ++depth, from = parent[from]) {
            if (mark[from]) return true;
        }
        return false;
    }
};

}  // namespace

std::optional<Solo> start_solo(const Scene& scene, std::span<const std::string> picked) {
    const Tree tree(scene);
    const std::vector<char> mark = tree.marks(picked);
    std::vector<const Object*> all;  // 選んだ物とその子
    for (std::size_t i = 0; i < scene.objects.size(); ++i) {
        if (tree.under(mark, i)) all.push_back(&scene.objects[i]);
    }
    Solo solo;
    if (std::none_of(all.begin(), all.end(), [](const Object* o) { return draws(*o); })) {
        if (std::none_of(all.begin(), all.end(), [](const Object* o) { return o->type == ObjectType::Light; })) return std::nullopt;
        solo.lights = true;
    }
    for (const Object* o : all) {
        if (draws(*o) || o->type == ObjectType::Empty || (solo.lights && o->type == ObjectType::Light)) solo.ids.push_back(o->id);
    }
    for (const Object& o : scene.objects) solo.known.insert(o.id);
    return solo;
}

bool follow_solo(Solo& solo, const Scene& scene) {
    std::vector<const Object*> added;
    for (const Object& o : scene.objects) {
        if (!solo.known.contains(o.id)) added.push_back(&o);
    }
    for (const Object* o : added) {
        if (solo.lights ? o->type != ObjectType::Light : o->type != ObjectType::Empty && !draws(*o)) continue;
        const bool wraps = o->type == ObjectType::Empty && std::any_of(scene.objects.begin(), scene.objects.end(), [&](const Object& c) {
            return c.parent == o->id && solo.known.contains(c.id);
        });
        if (!wraps) solo.ids.push_back(o->id);
    }
    for (const Object* o : added) solo.known.insert(o->id);
    const std::unordered_set<std::string_view> left(solo.ids.begin(), solo.ids.end());
    return std::any_of(scene.objects.begin(), scene.objects.end(), [&](const Object& o) { return left.contains(o.id); });
}

std::vector<char> solo_hidden(const Solo& solo, const Scene& scene) {
    const std::size_t n = scene.objects.size();
    std::vector<char> hidden(n, 0);
    const Tree tree(scene);
    const std::vector<std::size_t>& parent = tree.parent;
    constexpr std::size_t npos = SceneIds::npos;
    // 選んだ物とその子
    const std::vector<char> mark = tree.marks(solo.ids);
    std::vector<char> shown(n, 0);
    for (std::size_t i = 0; i < n; ++i) shown[i] = tree.under(mark, i);
    if (solo.lights) {
        for (std::size_t i = 0; i < n; ++i) hidden[i] = scene.objects[i].type == ObjectType::Light && !shown[i];
        return hidden;
    }
    // くり抜き・合体の相手: 組み合わせの一番外の形が同じ物は、どれかが出ていれば全部出す
    std::vector<std::size_t> outer(n);
    std::vector<char> used(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        std::size_t cur = i;
        for (int depth = 0; depth < kMaxDepth && parent[cur] != npos && combined(scene.objects[parent[cur]], scene.objects[cur]); ++depth) cur = parent[cur];
        outer[i] = cur;
        if (shown[i]) used[cur] = 1;
    }
    for (std::size_t i = 0; i < n; ++i) {
        const ObjectType type = scene.objects[i].type;
        if (type == ObjectType::Light || type == ObjectType::Camera || used[outer[i]]) shown[i] = 1;
    }
    // 形の無いグループは、中に出ている物があれば隠れにしない (形のある親は、形が出ないので隠れ)
    std::vector<char> holds(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        if (!shown[i]) continue;
        std::size_t cur = parent[i];
        for (int depth = 0; depth < kMaxDepth && cur != npos && !holds[cur]; ++depth, cur = parent[cur]) holds[cur] = 1;
    }
    for (std::size_t i = 0; i < n; ++i) hidden[i] = !shown[i] && !(is_group(scene.objects[i]) && holds[i]);
    return hidden;
}

void apply_solo(const Solo& solo, Scene& shown) {
    const std::vector<char> hidden = solo_hidden(solo, shown);
    for (std::size_t i = 0; i < hidden.size(); ++i) shown.objects[i].solo_hidden = hidden[i] != 0;
    if (solo.lights) shown.environment.atmosphere.sun_light = false;
}

std::vector<std::string> solo_tops(const Solo& solo, const Scene& scene) {
    const Tree tree(scene);
    const std::vector<char> mark = tree.marks(solo.ids);
    std::vector<std::string> out;
    for (const std::string& id : solo.ids) {
        const std::size_t i = tree.ids.object(id);
        if (i != SceneIds::npos && !tree.under(mark, tree.parent[i])) out.push_back(id);
    }
    return out;
}

}  // namespace scene3d
