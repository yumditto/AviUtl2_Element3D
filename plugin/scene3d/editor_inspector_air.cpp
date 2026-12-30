// 右の設定: 煙・雲と浮遊物 (docs/code-map.md)
#include "editor_internal.hpp"

#include "scene3d/keyframe_edit.hpp"

namespace scene3d::plugin::editor {

// 煙・雲 (M2-55。docs/m2-volume.md)
void draw_volume_sections(Object& o, ObjectTab tab) {
    static const VolumeProps kDef;
    VolumeProps& v = o.volume;
    const std::string id = o.id + ".volume.";
    const ui::Num rate = ui::Num{0.5f, 0.0f, 1000.0f, "%.0f", "%"}.use(0.0f, 200.0f);
    if (tab == ObjectTab::Place && ui::section("範囲")) {
        static const char* const kShapes[] = {volume_shape_label(text3d::VolumeShape::Box), volume_shape_label(text3d::VolumeShape::Sphere),
                                              volume_shape_label(text3d::VolumeShape::Cylinder)};
        combo_enum("形", "煙や雲が出る範囲の形。円柱は縦向きです", &v.shape, kShapes, static_cast<int>(std::size(kShapes)));
        vec3_key("大きさ", "範囲の幅・高さ・奥行き (px)", &v.size, {1.0f, 1.0f, 100000.0f, "%.0f"}, kDef.size, id + "size");
        num_key("縁のぼかし", "範囲の端に向かって薄くします。0% で範囲の形がそのまま出ます", &v.edge, {0.5f, 0.0f, 100.0f, "%.0f", "%"}, kDef.edge, id + "edge");
    }
    if (tab != ObjectTab::Look) return;
    if (ui::section("色・濃さ")) {
        srgb_key("色", "煙や雲の粒の色。照らす光の色に掛かります", &v.color, id + "color");
        num_key("濃さ", "一番濃い所を 100px 進む間に隠れる割合", &v.density, {0.2f, 0.0f, 100.0f, "%.1f", "%"}, kDef.density, id + "density");
    }
    if (ui::section("ムラ##volume")) {
        num_key("強さ##mottle", "濃い所と薄い所を作ります。0% で一様、100% で輪郭のはっきりした塊になります", &v.noise, {0.5f, 0.0f, 100.0f, "%.0f", "%"}, kDef.noise, id + "noise");
        const bool mottled = v.noise > 0.0f;
        const auto help = [mottled](const char* text) { return unless(mottled, "ムラの「強さ」が 0% より大きいときに使います", text); };
        ui::begin_disabled(!mottled);
        num_key("大きさ##mottle", help("一番大きい塊の大きさ"), &v.noise_size, ui::Num{1.0f, 10.0f, 100000.0f, "%.0f", "px"}.use(0.0f, 500.0f), kDef.noise_size, id + "noise_size");
        int_num("細かさ", help("塊に重ねる、小さな凹凸の段の数。多いほど輪郭が細かくなり、少し重くなります"), &v.detail, 0.03f, 1, text3d::kVolumeMaxDetail, "段", kDef.detail, {0, text3d::kVolumeMaxDetail});
        num_key("もこもこ", help("0% で筋のような煙、100% で丸い塊が集まった雲の形になります"), &v.puff, {0.5f, 0.0f, 100.0f, "%.0f", "%"}, kDef.puff, id + "puff");
        vec3_key("流れ", help("ムラが動く向きと、1 秒に進む距離 (px/秒)。Y が － で上へ流れます。範囲は動きません"), &v.noise_speed, {0.5f, 0.0f, 0.0f, "%.0f"}, kDef.noise_speed, id + "noise_speed");
        num_key("変化", help("その場で形が変わる速さ。360° で元の形に戻ります"), &v.noise_change, {0.2f, -3600.0f, 3600.0f, "%.0f", "°/秒"}, kDef.noise_change, id + "noise_change");
        ui::end_disabled();
    }
    if (ui::section("光##volume")) {
        num_key("ライトの光", "ライトが煙や雲を照らす強さ", &v.light, rate, kDef.light, id + "light");
        num_key("向きの偏り", "＋ ほど、光源の方を見たときに明るくなり、縁が光ります。0% でどの向きから見ても同じ", &v.anisotropy, {0.5f, -95.0f, 95.0f, "%.0f", "%"}, kDef.anisotropy, id + "anisotropy");
        num_key("自分の影", "光が中で弱まる強さ。上げるほど、光の当たらない側が暗くなって立体感が出ます", &v.shadow, rate, kDef.shadow, id + "shadow");
        num_key("周りの光", "環境と環境光が照らす強さ", &v.ambient, rate, kDef.ambient, id + "ambient");
        num_key("発光", "光がなくても光らせる強さ。濃い所ほど明るくなります", &v.glow, rate, kDef.glow, id + "glow");
        const bool glows = v.glow > 0.0f || find_track(g.scene, id + "glow");
        ui::begin_disabled(!glows);
        srgb_key("発光の色", unless(glows, "「発光」が 0% より大きいときに使います", "光らせる色"), &v.glow_color, id + "glow_color");
        ui::end_disabled();
    }
}

// 空気中の浮遊物 (M2-56。docs/m2-volume.md)
void draw_motes_sections(Object& o, ObjectTab tab) {
    static const MotesProps kDef;
    MotesProps& m = o.motes;
    const std::string id = o.id + ".motes.";
    const ui::Num rate = ui::Num{0.5f, 0.0f, 10000.0f, "%.0f", "%"}.use(0.0f, 2000.0f), percent{0.5f, 0.0f, 100.0f, "%.0f", "%"};
    if (tab == ObjectTab::Place && ui::section("範囲")) {
        static const char* const kShapes[] = {volume_shape_label(text3d::VolumeShape::Box), volume_shape_label(text3d::VolumeShape::Sphere),
                                              volume_shape_label(text3d::VolumeShape::Cylinder)};
        combo_enum("形", "粒が漂う範囲の形。円柱は縦向きです", &m.shape, kShapes, static_cast<int>(std::size(kShapes)));
        vec3_key("大きさ", "範囲の幅・高さ・奥行き (px)。流れて端に着いた粒は、反対側から入り直します", &m.size, {1.0f, 1.0f, 100000.0f, "%.0f"}, kDef.size, id + "size");
        num_key("縁のぼかし", "範囲の端に向かって粒を薄くします。流れる粒が端で急に出たり消えたりしません", &m.edge, percent, kDef.edge, id + "edge");
    }
    if (tab != ObjectTab::Look) return;
    if (ui::section("粒")) {
        num_key("数", "範囲に漂う粒の数。増やしても、前からある粒は動きません", &m.count, ui::Num{2.0f, 0.0f, static_cast<float>(text3d::kMaxMotes), "%.0f", "個"}.use(0.0f, 5000.0f), kDef.count, id + "count");
        num_key("大きさ##mote", "粒の直径。画面で 1px より小さくなる粒は、ちらつかないように 1px に広げて薄くします", &m.mote_size, ui::Num{0.05f, 0.0f, 10000.0f, "%.1f", "px"}.use(0.0f, 20.0f), kDef.mote_size, id + "mote_size");
        num_key("大きさのばらつき", "粒ごとの大きさの違い。100% で 0〜2 倍", &m.size_random, percent, kDef.size_random, id + "size_random");
        srgb_key("色", "粒の色。照らす光の色に掛かります", &m.color, id + "color");
        num_key("不透明度", "後ろを隠す割合。小さなほこりは下げて「ライトの光」を上げると、光の当たった粒だけが見えます", &m.opacity, percent, kDef.opacity, id + "opacity");
        num_key("ぼかし", "粒の縁のやわらかさ。0% で縁のはっきりした丸になります", &m.soft, percent, kDef.soft, id + "soft");
        int_num("乱数", "並び方を変える番号", &m.seed, 0.2f, 1, 100000, nullptr, kDef.seed);
    }
    if (ui::section("動き##motes")) {
        vec3_key("流れ", "粒が動く向きと、1 秒に進む距離 (px/秒)。Y が ＋ で下へ、－ で上へ流れます。範囲は動きません", &m.flow, {0.5f, 0.0f, 0.0f, "%.0f"}, kDef.flow, id + "flow");
        num_key("流れのばらつき", "粒ごとの速さの違い。100% で 0〜2 倍", &m.flow_random, percent, kDef.flow_random, id + "flow_random");
        num_key("ゆらぎ", "粒がふらふら揺れる幅", &m.sway, ui::Num{0.5f, 0.0f, 10000.0f, "%.0f", "px"}.use(0.0f, 200.0f), kDef.sway, id + "sway");
        ui::begin_disabled(!(m.sway > 0.0f));
        num_key("ゆらぎの速さ", unless(m.sway > 0.0f, "「ゆらぎ」が 0px より大きいときに使います", "揺れる速さ。およそ 360° で 1 往復します"), &m.sway_speed, {0.5f, -36000.0f, 36000.0f, "%.0f", "°/秒"}, kDef.sway_speed, id + "sway_speed");
        ui::end_disabled();
        num_key("またたき", "粒ごとに明るくなったり消えたりします。100% で消えるまで暗くなります", &m.twinkle, percent, kDef.twinkle, id + "twinkle");
        ui::begin_disabled(!(m.twinkle > 0.0f));
        num_key("またたきの速さ", unless(m.twinkle > 0.0f, "「またたき」が 0% より大きいときに使います", "明るさが変わる速さ。およそ 360° で 1 回またたきます"), &m.twinkle_speed, {0.5f, -36000.0f, 36000.0f, "%.0f", "°/秒"}, kDef.twinkle_speed, id + "twinkle_speed");
        ui::end_disabled();
    }
    if (ui::section("光##motes")) {
        num_key("ライトの光", "ライトが粒を照らす強さ。物の影に入った粒は暗くなります", &m.light, rate, kDef.light, id + "light");
        num_key("向きの偏り", "＋ ほど、光源の方を見たときに明るくなります。0% でどの向きから見ても同じ", &m.anisotropy, {0.5f, -95.0f, 95.0f, "%.0f", "%"}, kDef.anisotropy, id + "anisotropy");
        num_key("周りの光", "環境と環境光が照らす強さ", &m.ambient, rate, kDef.ambient, id + "ambient");
        num_key("発光", "光がなくても光らせる強さ", &m.glow, rate, kDef.glow, id + "glow");
        const bool glows = m.glow > 0.0f || find_track(g.scene, id + "glow");
        ui::begin_disabled(!glows);
        srgb_key("発光の色", unless(glows, "「発光」が 0% より大きいときに使います", "光らせる色"), &m.glow_color, id + "glow_color");
        ui::end_disabled();
    }
}

}  // namespace scene3d::plugin::editor
