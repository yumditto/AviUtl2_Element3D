#include "scene3d/perf_scenes.hpp"

#include <array>
#include <cstddef>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

#include "perf_scene_data.hpp"  // ビルドのときに JSON から作る (core/CMakeLists.txt)
#include "scene3d/animation.hpp"
#include "scene3d/scene_copies.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/scene_text.hpp"

namespace scene3d {

namespace {

struct Entry {
    const char* label;
    std::span<const unsigned char> json;
};

const Entry& entry(PerfScene scene) {
    static const std::array<Entry, kPerfSceneCount> kEntries = {{
        {"文字だけ", perf_scene_data::text},
        {"モデルと影", perf_scene_data::models},
        {"クリスタルと映り込み", perf_scene_data::crystal},
        {"霧と煙", perf_scene_data::fog},
        {"散布1万個", perf_scene_data::scatter},
    }};
    return kEntries.at(static_cast<std::size_t>(scene));
}

}  // namespace

const char* perf_scene_label(PerfScene scene) { return entry(scene).label; }

std::string_view perf_scene_json(PerfScene scene) {
    const std::span<const unsigned char> json = entry(scene).json;
    return {reinterpret_cast<const char*>(json.data()), json.size()};
}

Scene load_perf_scene(PerfScene scene) {
    Scene out;
    const LoadResult r = parse_scene(perf_scene_json(scene), out);
    if (!r.ok) throw std::runtime_error(std::string("計測の場面を読めません (") + perf_scene_label(scene) + "): " + r.error);
    return out;
}

TextLook perf_text_look() {
    using text3d::MaterialPreset;
    TextLook look;
    look.text.string = "JACKPOT";
    look.text.font = "Arial";  // どの Windows にもある
    look.text.size = 230.0f;
    look.text.depth = 80.0f;
    look.text.letter_spacing = 36.0f;
    look.bevel.width = 10.0f;
    look.bevel.depth = 10.0f;
    look.bevel.profile = text3d::BevelProfile::Round;
    look.gradient.enabled = true;
    look.glow.strength = 0.15f;
    look.shine.strength = 1.2f;
    look.shine.duration = static_cast<float>(kPerfFrames / kPerfFps);
    // 遊技文字のような多重の縁取り。内側の 2 本は厚みの分割あり
    struct Layer {
        MaterialPreset material;
        Vec3 color;
        int splits;
    };
    constexpr std::array<Layer, 4> kLayers = {{{MaterialPreset::Gold, {1.0f, 1.0f, 1.0f}, 2},
                                              {MaterialPreset::RedMetal, {1.0f, 1.0f, 1.0f}, 2},
                                              {MaterialPreset::BlackPlastic, {1.0f, 1.0f, 1.0f}, 0},
                                              {MaterialPreset::ColorMetal, {0.02f, 0.05f, 0.3f}, 0}}};
    look.border_count = static_cast<int>(kLayers.size());
    for (std::size_t i = 0; i < kLayers.size(); ++i) {
        BorderLook& b = look.borders[i];
        b.width = 8.0f;
        b.step_back = 8.0f;
        b.bevel = 3.0f;
        b.material = kLayers[i].material;
        b.color = kLayers[i].color;
        b.splits = kLayers[i].splits;
    }
    return look;
}

Scene perf_scene_frame(PerfScene scene, const Scene& base, int frame) {
    const double time = static_cast<double>(frame) / kPerfFps;
    Scene shown = evaluate_frame(base, time, std::span<const float>{});
    if (scene == PerfScene::Text) {
        TextLook look = perf_text_look();
        resolve_shine_time(look, time);
        shown = compose_text_scene(std::move(shown), look);
    }
    compose_scene_texts(shown, time);
    apply_text_animators(base, time, shown);
    draw_all_copies(shown);
    return shown;
}

}  // namespace scene3d
