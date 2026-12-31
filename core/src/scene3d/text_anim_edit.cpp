#include "scene3d/text_anim_edit.hpp"

#include <algorithm>
#include <string>
#include <unordered_set>
#include <utility>

namespace scene3d {

namespace {

// 当てはまる文字アニメを、そのキー・コントロールの結び付けごと消す。消した数を返す
template <class Match>
int erase_animators(Scene& scene, const Match& match) {
    std::unordered_set<std::string> gone;
    std::erase_if(scene.text_animators, [&](const TextAnimator& a) {
        if (!match(a)) return false;
        gone.insert(a.id);
        return true;
    });
    if (gone.empty()) return 0;
    const auto owned = [&](const std::string& target) { return gone.contains(target.substr(0, target.find('.'))); };
    std::erase_if(scene.animation, [&](const Track& t) { return owned(t.target); });
    for (Control& c : scene.controls) {
        std::erase_if(c.bindings, [&](const ControlBinding& b) { return owned(b.target); });
    }
    return static_cast<int>(gone.size());
}

}  // namespace

std::vector<std::size_t> text_animators_of(const Scene& scene, std::string_view object) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < scene.text_animators.size(); ++i) {
        if (scene.text_animators[i].object == object) out.push_back(i);
    }
    return out;
}

TextAnimatorTable text_animator_table(const Scene& scene) {
    TextAnimatorTable out;
    for (std::size_t i = 0; i < scene.text_animators.size(); ++i) out[scene.text_animators[i].object].push_back(i);
    return out;
}

bool move_text_animator(Scene& scene, std::string_view object, std::size_t from, std::size_t to) {
    const std::vector<std::size_t> own = text_animators_of(scene, object);
    if (from >= own.size() || to >= own.size()) return false;
    // 自分の文字のものが入っている場所の中だけで、隣と入れ替えていく
    for (std::size_t i = from; i != to;) {
        const std::size_t next = i < to ? i + 1 : i - 1;
        std::swap(scene.text_animators[own[i]], scene.text_animators[own[next]]);
        i = next;
    }
    return true;
}

int remove_text_animators_of(Scene& scene, std::string_view object) {
    return erase_animators(scene, [&](const TextAnimator& a) { return a.object == object; });
}

int prune_text_animators(Scene& scene) {
    std::unordered_set<std::string_view> texts;
    for (const Object& o : scene.objects) {
        if (o.type == ObjectType::Text) texts.insert(o.id);
    }
    return erase_animators(scene, [&](const TextAnimator& a) { return !texts.contains(a.object); });
}

}  // namespace scene3d
