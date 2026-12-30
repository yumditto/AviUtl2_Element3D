// 右の設定: シーンのタブの表と、何も選んでいないときの「概要」 (M2-67。docs/code-map.md)
#include "editor_internal.hpp"

#include <cmath>
#include <cstdio>

namespace scene3d::plugin::editor {

namespace {

constexpr SceneRow kSceneTabs[] = {
    {"概要", "", ui::Icon::Overview, Selection::None},
    {"視点", "してん view", ui::Icon::ViewFrame, Selection::Camera},
    {"ライティング", "照明 しょうめい 光 ひかり lighting", ui::Icon::LightSun, Selection::Lighting},
    {"環境", "かんきょう 背景 はいけい 空 そら HDRI environment", ui::Icon::Globe, Selection::Environment},
    {"霧", "きり フォグ fog", ui::Icon::Fog, Selection::Fog},
    {"効果", "こうか エフェクト ブルーム effect bloom", ui::Icon::Effect, Selection::Effects},
    {"コントロール", "control", ui::Icon::General, Selection::Controls},
    {"設定", "せってい 品質 ひんしつ 出力 しゅつりょく settings", ui::Icon::Sliders, Selection::Settings},
};

}  // namespace

std::span<const SceneRow> scene_tabs() { return kSceneTabs; }
std::span<const SceneRow> scene_rows() { return scene_tabs().subspan(1); }

std::string scene_summary() {
    const Settings& s = g.eval.settings;
    char text[96];
    std::snprintf(text, sizeof(text), "%d × %d・%g fps・%g 秒", s.width, s.height, std::round(s.fps * 100.0) / 100.0, std::round(s.duration * 100.0) / 100.0);
    return text;
}

// 環境と効果のまとめ。細かい設定は、それぞれのタブに置く
void draw_scene_overview() {
    if (ui::section("環境##overview")) draw_environment_basics(g.eval.environment, true);
    if (!ui::section("効果##overview")) return;
    static constexpr SceneEffect kOrder[] = {SceneEffect::Bloom, SceneEffect::AmbientOcclusion, SceneEffect::Glint, SceneEffect::Fog};
    static_assert(std::size(kOrder) == kSceneEffectCount);
    for (const SceneEffect e : kOrder) {
        bool on = effect_on(g.eval, e);
        const std::string value = on ? percent_summary(effect_strength(g.eval, e) / 100.0f) : std::string{};
        const ui::SwitchRow row = ui::switch_row(effect_label(e), value.c_str(), &on, "押すと、細かい設定のタブを開きます");
        if (row.toggled.changed) set_effect_on(g.eval, e, on);
        track(row.toggled);
        if (row.opened) {
            select_scene(e == SceneEffect::Fog ? Selection::Fog : Selection::Effects);
            g.reveal_effect = e;
        }
    }
}

}  // namespace scene3d::plugin::editor
