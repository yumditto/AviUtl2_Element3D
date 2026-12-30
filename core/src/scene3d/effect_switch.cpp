#include "scene3d/effect_switch.hpp"

#include <cstddef>

#include "scene3d/keyframe_edit.hpp"

namespace scene3d {

namespace {

struct Entry {
    const char* label;
    const char* target;
    float visible;  // 強さが 0% のままオンにしたときに入れる強さ (%)
};
// 初めの強さ (仮): ブルームは縁が柔らかく光るくらい、グリントは筋が見えるくらい、すき間の陰りは付け根の暗さが分かるくらい
constexpr Entry kEntries[kSceneEffectCount] = {
    {"ブルーム", "effects.bloom.intensity", 40.0f},
    {"グリント", "effects.glint.intensity", 100.0f},
    {"すき間の陰り", "effects.ao.strength", 60.0f},
    {"霧", "fog.density", 30.0f},
};
const Entry& entry(SceneEffect e) { return kEntries[static_cast<std::size_t>(e)]; }

bool enabled(const Scene& s, SceneEffect e) {
    switch (e) {
        case SceneEffect::Bloom: return s.effects.bloom.enabled;
        case SceneEffect::Glint: return s.effects.glint.enabled;
        case SceneEffect::AmbientOcclusion: return s.effects.ao.enabled;
        case SceneEffect::Fog: break;
    }
    return s.fog.enabled;
}
void set_enabled(Scene& s, SceneEffect e, bool on) {
    switch (e) {
        case SceneEffect::Bloom: s.effects.bloom.enabled = on; return;
        case SceneEffect::Glint: s.effects.glint.enabled = on; return;
        case SceneEffect::AmbientOcclusion: s.effects.ao.enabled = on; return;
        case SceneEffect::Fog: s.fog.enabled = on; return;
    }
}

void set_strength(Scene& s, SceneEffect e, float percent) {
    switch (e) {
        case SceneEffect::Bloom: s.effects.bloom.intensity = percent / 100.0f; return;
        case SceneEffect::Glint: s.effects.glint.intensity = percent / 100.0f; return;
        case SceneEffect::AmbientOcclusion: s.effects.ao.strength = percent / 100.0f; return;
        case SceneEffect::Fog: s.fog.density = percent; return;
    }
}

// 強さが時間・本体の値で動くか
bool strength_driven(const Scene& s, SceneEffect e) {
    const Track* track = find_track(s, entry(e).target);
    return (track && !track->keys.empty()) || is_control_bound(s, entry(e).target, 0);
}

}  // namespace

const char* effect_label(SceneEffect effect) { return entry(effect).label; }
const char* effect_strength_target(SceneEffect effect) { return entry(effect).target; }

float effect_strength(const Scene& s, SceneEffect effect) {
    switch (effect) {
        case SceneEffect::Bloom: return s.effects.bloom.intensity * 100.0f;
        case SceneEffect::Glint: return s.effects.glint.intensity * 100.0f;
        case SceneEffect::AmbientOcclusion: return s.effects.ao.strength * 100.0f;
        case SceneEffect::Fog: break;
    }
    return s.fog.density;
}

bool effect_on(const Scene& scene, SceneEffect effect) {
    return enabled(scene, effect) && (effect_strength(scene, effect) > 0.0f || strength_driven(scene, effect));
}

void set_effect_on(Scene& scene, SceneEffect effect, bool on) {
    set_enabled(scene, effect, on);
    if (on && !(effect_strength(scene, effect) > 0.0f) && !strength_driven(scene, effect)) set_strength(scene, effect, entry(effect).visible);
}

Effects active_effects(const Effects& effects) {
    Effects out = effects;
    if (!out.bloom.enabled) out.bloom.intensity = 0.0f;
    if (!out.glint.enabled) out.glint.intensity = 0.0f;
    if (!out.ao.enabled) out.ao.strength = 0.0f;
    return out;
}

}  // namespace scene3d
