#include "scene3d/keyframe_edit.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

#include "scene3d/scene_text.hpp"

namespace scene3d {

Track* find_track(Scene& scene, std::string_view target) {
    for (Track& t : scene.animation) {
        if (t.target == target) return &t;
    }
    return nullptr;
}

const Track* find_track(const Scene& scene, std::string_view target) {
    for (const Track& t : scene.animation) {
        if (t.target == target) return &t;
    }
    return nullptr;
}

static std::vector<float> read_property(const Scene& scene, std::string_view target, const SceneIds* ids) {
    const PropertyRef ref = find_property(const_cast<Scene&>(scene), target, ids);
    std::vector<float> v;
    for (int i = 0; i < ref.info.dims; ++i) v.push_back(*ref.components[static_cast<std::size_t>(i)]);
    return v;
}

int find_key(const Track& track, double time, double tolerance) {
    int best = -1;
    double best_d = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < track.keys.size(); ++i) {
        const double d = std::abs(track.keys[i].t - time);
        if (d <= tolerance && d < best_d) {
            best = static_cast<int>(i);
            best_d = d;
        }
    }
    return best;
}

std::vector<float> read_property(const Scene& scene, std::string_view target) { return read_property(scene, target, nullptr); }

namespace {

void sort_keys(Track& track) {
    std::stable_sort(track.keys.begin(), track.keys.end(), [](const Key& a, const Key& b) { return a.t < b.t; });
}

int index_of_time(const Track& track, double time) {
    for (std::size_t i = 0; i < track.keys.size(); ++i) {
        if (track.keys[i].t == time) return static_cast<int>(i);
    }
    return -1;
}

void write_property(Scene& scene, std::string_view target, std::span<const float> v) {
    PropertyRef ref = find_property(scene, target);
    const int n = std::min(ref.info.dims, static_cast<int>(v.size()));
    for (int i = 0; i < n; ++i) *ref.components[static_cast<std::size_t>(i)] = v[static_cast<std::size_t>(i)];
}

}  // namespace

int set_key(Scene& scene, std::string_view target, double time, std::span<const float> value, double tolerance) {
    const PropertyInfo info = property_info(scene, target);
    if (info.dims == 0 || static_cast<int>(value.size()) != info.dims || !std::isfinite(time)) return -1;
    time = std::max(time, 0.0);
    Track* track = find_track(scene, target);
    if (!track) {
        scene.animation.push_back(Track{std::string(target), {}});
        track = &scene.animation.back();
    }
    const int existing = find_key(*track, time, tolerance);
    if (existing >= 0) {
        track->keys[static_cast<std::size_t>(existing)].v.assign(value.begin(), value.end());
        return existing;
    }
    Key k;
    k.t = time;
    k.v.assign(value.begin(), value.end());
    // 新しいキーのイージングは、その前のキーと同じにする (無ければ直線)。形 (中継点・Elastic・Bounce) と反転も全部写す
    for (const Key& other : track->keys) {
        if (other.t < time) static_cast<EaseCurve&>(k) = other;
    }
    if (info.hold_only) k.hold();  // 文字列 (M2-80)
    track->keys.push_back(std::move(k));
    sort_keys(*track);
    return index_of_time(*track, time);
}

bool remove_key(Scene& scene, std::string_view target, int index) {
    Track* track = find_track(scene, target);
    if (!track || index < 0 || index >= static_cast<int>(track->keys.size())) return false;
    if (track->keys.size() == 1) {
        const std::vector<float> last = track->keys.front().v;
        write_property(scene, target, last);
        std::erase_if(scene.animation, [&](const Track& t) { return t.target == target; });
        return true;
    }
    track->keys.erase(track->keys.begin() + index);
    return true;
}

int move_key(Scene& scene, std::string_view target, int index, double time, double tolerance) {
    Track* track = find_track(scene, target);
    if (!track || index < 0 || index >= static_cast<int>(track->keys.size()) || !std::isfinite(time)) return -1;
    time = std::max(time, 0.0);
    Key moved = track->keys[static_cast<std::size_t>(index)];
    track->keys.erase(track->keys.begin() + index);
    std::erase_if(track->keys, [&](const Key& k) { return std::abs(k.t - time) <= tolerance; });
    moved.t = time;
    track->keys.push_back(std::move(moved));
    sort_keys(*track);
    return index_of_time(*track, time);
}

std::optional<double> previous_key_time(const Scene& scene, double time, double tolerance) {
    std::optional<double> best;
    for (const Track& t : scene.animation) {
        for (const Key& k : t.keys) {
            if (k.t < time - tolerance && (!best || k.t > *best)) best = k.t;
        }
    }
    return best;
}

std::optional<double> next_key_time(const Scene& scene, double time, double tolerance) {
    std::optional<double> best;
    for (const Track& t : scene.animation) {
        for (const Key& k : t.keys) {
            if (k.t > time + tolerance && (!best || k.t < *best)) best = k.t;
        }
    }
    return best;
}

bool is_control_bound(const Scene& scene, std::string_view target, int index) {
    for (const Control& c : scene.controls) {
        for (const ControlBinding& b : c.bindings) {
            if (b.target == target && b.index == index) return true;
        }
    }
    return false;
}

int prune_animation(Scene& scene) {
    int removed = 0;
    removed += static_cast<int>(
        std::erase_if(scene.animation, [&](const Track& t) { return property_info(scene, t.target).dims == 0; }));
    for (Control& c : scene.controls) {
        removed += static_cast<int>(std::erase_if(c.bindings, [&](const ControlBinding& b) {
            const int dims = property_info(scene, b.target).dims;
            return b.index < 0 || b.index >= dims;
        }));
    }
    return removed;
}

Scene apply_edit(const Scene& base, const Scene& before, const Scene& after, double time, double tolerance) {
    Scene result = after;
    result.animation = base.animation;
    for (Object& o : result.objects) o.in_range = true;  // その時間で決めた値 (evaluate がまた決める。M2-5)
    // 値の数が多い (シーンの文字 1 つで 50 ほど) ので、id と行き先は表で探す
    const SceneIds base_ids(base), before_ids(before), after_ids(after), result_ids(result);
    std::unordered_set<std::string_view> tracked, bound;
    for (const Track& t : base.animation) tracked.insert(t.target);
    for (const Control& c : result.controls) {
        for (const ControlBinding& b : c.bindings) bound.insert(b.target);
    }
    std::vector<std::string> targets = list_properties(result);
    {
        // 一覧に並ばない値 (オフのグラデーションの角度など) のキー・コントロールも、同じように扱う
        const std::unordered_set<std::string> listed(targets.begin(), targets.end());
        const auto add = [&](std::string_view target) {
            if (std::string t(target); !listed.contains(t)) targets.push_back(std::move(t));
        };
        for (const std::string_view t : tracked) add(t);
        for (const std::string_view t : bound) {
            if (!tracked.contains(t)) add(t);
        }
    }
    for (const std::string& target : targets) {
        const bool has_track = tracked.contains(target);
        if (!has_track && !bound.contains(target)) continue;
        const std::vector<float> base_v = read_property(base, target, &base_ids);
        const std::vector<float> after_v = read_property(after, target, &after_ids);
        if (has_track) {
            // 画面の値は evaluate の結果なので、元の値に戻してから、変わっていればキーを置く
            if (!base_v.empty()) write_property(result, target, base_v);
            const std::vector<float> before_v = read_property(before, target, &before_ids);
            if (before_v.size() == after_v.size() && before_v != after_v) {
                set_key(result, target, time, after_v, tolerance);
            }
            continue;
        }
        if (base_v.size() != after_v.size()) continue;  // 新しく足したもの
        PropertyRef ref = find_property(result, target, &result_ids);
        for (int i = 0; i < ref.info.dims; ++i) {
            if (is_control_bound(result, target, i)) *ref.components[static_cast<std::size_t>(i)] = base_v[static_cast<std::size_t>(i)];
        }
    }
    // 文字列のキー (M2-82): 番号の文字列を書き換えていたら、元に戻してから、その時間のキーの文字列にする
    // (番号は、ほかのキーと同じ物を使っていることがある)
    for (Object& o : result.objects) {
        if (!is_scene_text(o) || !tracked.contains(o.id + std::string(kTextStringProperty))) continue;
        const Object* was = find_object(base, o.id);
        const Object* from = find_object(before, o.id);
        const Object* to = find_object(after, o.id);
        if (!was || !from || !to || !is_scene_text(*was) || !is_scene_text(*from)) continue;
        const std::string string = text_string(to->text, to->text.string_index);
        const bool edited = string != text_string(from->text, from->text.string_index);
        o.text.string = was->text.string;
        o.text.strings = was->text.strings;
        if (edited) set_text_string_key(result, o.id, time, string, tolerance);
    }
    prune_animation(result);
    return result;
}

std::optional<double> object_time_for_scene_time(TimeMode mode, double scene_t, double offset, double speed_percent,
                                                 double duration, double current_object_time) {
    if (mode == TimeMode::Direct || !std::isfinite(scene_t) || !std::isfinite(offset) || !std::isfinite(speed_percent)) {
        return std::nullopt;
    }
    const double speed = speed_percent / 100.0;
    if (std::abs(speed) < 1e-9) return std::nullopt;
    if (mode == TimeMode::Loop && duration > 0.0) {
        // scene_t + k × duration = offset + ot × speed を満たす ot のうち、今の位置に近い 0 以上のもの
        const double raw_now = offset + current_object_time * speed;
        const double k0 = std::round((raw_now - scene_t) / duration);
        std::optional<double> best;
        for (double k = k0 - 2.0; k <= k0 + 2.0; k += 1.0) {
            const double ot = (scene_t + k * duration - offset) / speed;
            if (ot < -1e-9) continue;
            if (!best || std::abs(ot - current_object_time) < std::abs(*best - current_object_time)) best = ot;
        }
        if (best) return std::max(*best, 0.0);
        return std::nullopt;
    }
    const double ot = (scene_t - offset) / speed;
    if (ot < -1e-9) return std::nullopt;
    return std::max(ot, 0.0);
}

}  // namespace scene3d
