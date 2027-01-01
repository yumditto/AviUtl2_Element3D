// 値の名前 (タイムラインとコントロールの一覧に出す)・イージングの一覧 (docs/code-map.md)
#include "editor_internal.hpp"

#include <cstdlib>
#include <cstring>

#include "scene3d/kerning.hpp"

namespace scene3d::plugin::editor {

namespace {

//---------------------------------------------------------------------
//	プロパティの名前 (タイムライン・コントロールの一覧に出す)
//---------------------------------------------------------------------
const char* const kEaseNames[] = {
    "直線", "止める", "加速", "減速", "加減速", "加速 (強)", "減速 (強)", "加減速 (強)",
    "加速 (なめらか)", "減速 (なめらか)", "加減速 (なめらか)", "少し戻ってから進む", "行き過ぎて戻る",
    "戻って行き過ぎる", "ベジェ曲線", "Elastic", "Bounce",
};
static_assert(std::size(kEaseNames) == static_cast<std::size_t>(Ease::Count), "Ease と合わせる");
// 選べるイージング (12/10 ゆむさん指定の 5 つと順番)。加速・減速は本体の移動と同じ 2 乗。
// ほかの種類は読み込んだキーにあれば名前を出して残す (データとしては今までどおり使える)
// 12/11 要望で Elastic・Bounce を追加 (グラフで形を変えられる)。12/27 指示書 01 で「止める」を最後に追加 (M2-57)
constexpr Ease kEaseMenu[] = {Ease::Linear, Ease::Bezier,  Ease::Elastic,   Ease::Bounce,
                              Ease::InQuad, Ease::OutQuad, Ease::InOutQuad, Ease::Hold};

}  // namespace

std::span<const Ease> ease_menu() { return kEaseMenu; }

const char* ease_label(Ease e) {
    const int i = static_cast<int>(e);
    return i >= 0 && i < static_cast<int>(Ease::Count) ? kEaseNames[i] : "?";
}
// イージングを選ぶ一覧。選んだら true。hold_help: 「止める」の説明 (kHoldKeyHelp か kHoldAnimHelp)
bool ease_menu_items(Ease& ease, const char* hold_help) {
    bool changed = false;
    for (const Ease e : kEaseMenu) {
        if (ui::menu_item(ease_label(e), e == Ease::Hold ? hold_help : nullptr, ease == e) && ease != e) {
            ease = e;
            changed = true;
        }
    }
    return changed;
}

namespace {

// 変形の値の名前 (右の設定と同じ)
std::string deform_value_label(DeformType type, const std::string& field) {
    if (field == "amount") {
        if (type == DeformType::Taper) return "強さ";
        if (type == DeformType::Wave) return "振幅";
        if (type == DeformType::Noise) return "強さ";
        return "角度";
    }
    if (type == DeformType::Noise) {
        if (field == "wavelength") return "大きさ";
        if (field == "phase") return "変化";
        if (field == "axes") return "軸ごとの強さ";
        if (field == "offset") return "ずらし";
    }
    if (type == DeformType::Scatter) {
        if (field == "size") return "範囲";
        if (field == "count") return "数";
        if (field == "density") return "密度";
        if (field == "spacing") return "間隔";
        if (field == "rotation") return "回転";
        if (field == "rotation_random") return "ランダム回転";
        if (field == "scale_min") return "最小の拡大率";
        if (field == "scale_max") return "最大の拡大率";
        if (field == "slope") return "傾きの上限";
        if (field == "align") return "面に沿わせる";
        if (field == "lift") return "面からの高さ";
    }
    if (field == "direction") return "向き";
    if (field == "base") return "基点";
    if (field == "wavelength") return "波長";
    if (field == "phase") return "位相";
    return field;
}

}  // namespace

// 文字の番号の名前 (M2-10): 「3 文字目「C」」。text は制御文字を除いた文字列 (UTF-8)
std::string letter_label(const std::string& text, int index) {
    const std::u32string t = utf8_to_utf32(text);
    std::string out = std::to_string(index + 1) + " 文字目";
    if (index < 0 || static_cast<std::size_t>(index) >= t.size()) return out;
    const char32_t c = t[static_cast<std::size_t>(index)];
    if (c == U' ' || c == U'\u3000' || c == U'\t') return out + " (空白)";
    if (c == U'\n' || c == U'\r') return out + " (改行)";
    return out + "「" + kerning_text(std::u32string_view(&c, 1)) + "」";
}

namespace {

struct Name {
    const char* key;
    const char* label;
};
template <std::size_t N>
std::string label_in(const Name (&names)[N], std::string_view key) {
    for (const Name& n : names) {
        if (key == n.key) return n.label;
    }
    return std::string(key);
}
// 「<番号>.<名前>」の番号 (1 から数える) を外して返す
std::string take_number(std::string_view& name) {
    int n = 0;
    while (!name.empty() && name.front() >= '0' && name.front() <= '9') {
        n = std::min(n * 10 + (name.front() - '0'), 9999);
        name.remove_prefix(1);
    }
    if (!name.empty()) name.remove_prefix(1);
    return std::to_string(n + 1);
}
// 縁取りの値 (borders.<番号>.<名前> の後ろ) と、シーンの文字の見た目 (look.<名前> の後ろ。M2-80)。
// 言葉は、ダイアログの文字の項目 (text_items.cpp) と同じ
std::string border_value_label(std::string_view name) {
    static const Name kNames[] = {
        {"width", "太さ"}, {"step_back", "奥ずらし"}, {"thickness", "厚み"}, {"bevel", "ベベル"}, {"color", "色"}, {"glow", "発光"},
        {"gradient_color", "グラデの色"}, {"gradient_angle", "グラデの角度"}, {"split_width", "分割の幅"}, {"split_depth", "分割の深さ"},
        {"split_color", "分割の底の色"}, {"split_height", "分割の底の高さ"},
    };
    const std::string number = take_number(name);
    return "縁取り" + number + "の" + label_in(kNames, name);
}
std::string text_look_label(std::string_view name) {
    static const Name kNames[] = {
        {"roughness", "粗さの倍率"}, {"color", "質感の色"}, {"gradient.angle", "グラデの角度"}, {"glow.strength", "文字の発光"}, {"glow.color", "発光の色"},
        {"shine.strength", "シャインの強さ"}, {"shine.position", "シャインの位置"}, {"shine.duration", "シャインの流れる時間"}, {"shine.delay", "シャインの開始"},
        {"shine.interval", "シャインの間隔"}, {"shine.angle", "シャインの角度"}, {"shine.width", "シャインの幅"}, {"shine.softness", "シャインのぼかし"},
        {"shine.color", "シャインの色"}, {"anim.duration", "文字アニメの時間"}, {"anim.timing", "文字アニメのタイミング"}, {"anim.overlap", "文字アニメの重なり"},
        {"anim.position", "文字アニメの位置"}, {"anim.rotation", "文字アニメの回転"}, {"anim.scale", "文字アニメの拡大率"},
        {"anim.opacity", "文字アニメの不透明度"}, {"anim.pivot", "文字アニメの中心"},
    };
    static const Name kPattern[] = {{"strength", "強さ"}, {"scale", "大きさ"}, {"angle", "角度"}, {"color", "色"}};
    static const Name kStop[] = {{"color", ""}, {"position", "の位置"}};
    if (constexpr std::string_view kStops = "gradient.stops."; name.starts_with(kStops)) {
        name.remove_prefix(kStops.size());
        const std::string number = take_number(name);
        return "グラデの色" + number + label_in(kStop, name);
    }
    if (constexpr std::string_view kPatterns = "patterns."; name.starts_with(kPatterns)) {
        name.remove_prefix(kPatterns.size());
        const std::string number = take_number(name);
        return "模様" + number + "の" + label_in(kPattern, name);
    }
    return label_in(kNames, name);
}

// 値の名前を「持ち主」(オブジェクト・環境・効果など) と「値」に分ける
void property_label_parts(const Scene& s, const std::string& target, std::string& who_out, std::string& what_out) {
    const std::size_t dot = target.find('.');
    if (dot == std::string::npos) {
        who_out.clear();
        what_out = target;
        return;
    }
    const std::string id = target.substr(0, dot);
    const std::string name = target.substr(dot + 1);
    static const Name kNames[] = {
        {"position", "位置"}, {"target", "注視点"}, {"fov", "画角"}, {"roll", "傾き"}, {"focus", "ピントの距離"}, {"aperture", "ぼけの強さ"},
        {"color", "色"}, {"direction", "向き"}, {"intensity", "強さ"}, {"cone", "広がり"}, {"rotation", "回転"},
        {"light.color", "色"}, {"light.intensity", "強さ"}, {"light.cone", "コーン角"}, {"light.feather", "フェザー"},
        {"light.target", "注視点"}, {"light.width", "幅"}, {"light.height", "高さ"}, {"light.radius", "半径"}, {"light.falloff_distance", "減衰の距離"},
        {"light.shadow_darkness", "影の暗さ"}, {"light.shadow_diffusion", "影の拡散"},
        {"light.caustics", "集光模様"}, {"light.fog", "光の筋"},
        // 煙・雲 (M2-55)
        {"volume.size", "範囲の大きさ"}, {"volume.edge", "縁のぼかし"}, {"volume.color", "色"}, {"volume.density", "濃さ"},
        {"volume.noise", "ムラの強さ"}, {"volume.noise_size", "ムラの大きさ"}, {"volume.puff", "もこもこ"},
        {"volume.noise_speed", "ムラの流れ"}, {"volume.noise_change", "ムラの変化"}, {"volume.light", "ライトの光"},
        {"volume.anisotropy", "向きの偏り"}, {"volume.ambient", "周りの光"}, {"volume.shadow", "自分の影"},
        {"volume.glow_color", "発光の色"}, {"volume.glow", "発光"},
        // 浮遊物 (M2-56)
        {"motes.size", "範囲の大きさ"}, {"motes.edge", "縁のぼかし"}, {"motes.count", "数"}, {"motes.mote_size", "粒の大きさ"},
        {"motes.size_random", "大きさのばらつき"}, {"motes.color", "色"}, {"motes.opacity", "不透明度"}, {"motes.soft", "粒のぼかし"},
        {"motes.flow", "流れ"}, {"motes.flow_random", "流れのばらつき"}, {"motes.sway", "ゆらぎ"}, {"motes.sway_speed", "ゆらぎの速さ"},
        {"motes.twinkle", "またたき"}, {"motes.twinkle_speed", "またたきの速さ"}, {"motes.light", "ライトの光"},
        {"motes.anisotropy", "向きの偏り"}, {"motes.ambient", "周りの光"}, {"motes.glow_color", "発光の色"}, {"motes.glow", "発光"},
        {"scale", "拡大率"}, {"base_color", "色"}, {"emission", "発光"}, {"metallic", "金属感"},
        {"roughness", "粗さ"}, {"exposure", "露出"}, {"bloom.intensity", "ブルームの強さ"},
        {"bloom.threshold", "ブルームのしきい値"}, {"bloom.scatter", "ブルームの広がり"},
        {"glint.intensity", "グリントの強さ"}, {"glint.threshold", "グリントのしきい値"},
        {"glint.angle", "グリントの角度"}, {"glint.length", "グリントの長さ"}, {"glint.spacing", "グリントの間隔"},
        {"ao.strength", "陰りの強さ"}, {"ao.radius", "陰りの範囲"},
        {"focus_range", "ピントの幅"}, {"focus_falloff", "ぼけきるまで"}, {"focus_offset", "ピントのずらし"}, {"pull", "ピント送り"},
        {"pull_focus", "送り先の距離"}, {"f_stop", "絞り"}, {"blur_max", "最大ぼけ半径"}, {"blur_near", "手前のぼけ"},
        {"blade_rotation", "羽根の回転"}, {"blade_round", "羽根の丸み"}, {"bokeh_aspect", "縦横比"}, {"bokeh_rim", "縁の明るさ"},
        {"text.string", "テキスト"}, {"text.size", "サイズ"}, {"text.depth", "奥行き"}, {"text.letter_spacing", "字間"},
        {"text.line_spacing", "行間"}, {"pieces.merge", "近いパーツ"}, {"bevel.width", "ベベルの幅"}, {"bevel.depth", "ベベルの深さ"},
        {"opacity", "不透明度"}, {"pivot", "中心"}, {"delay", "ディレイ"}, {"start", "始まり"}, {"duration", "長さ"},
        {"overlap", "重なり"}, {"bend", "曲げ"}, {"bend_direction", "曲げる向き"}, {"arc_rotate", "送り"},
        {"shape.size", "大きさ"}, {"shape.roundness", "角の丸み"}, {"model.depth", "奥行き"},
        {"shape.gem.table", "テーブル"}, {"shape.gem.crown", "クラウンの高さ"}, {"shape.gem.girdle", "ガードルの厚み"},
        {"shape.quartz.tip", "先の長さ"}, {"shape.quartz.irregular", "不揃い"}, {"shape.quartz.spread", "広がり"},
        {"wiggle_speed", "揺れ / 秒"}, {"wiggle_correlation", "そろい具合"}, {"wiggle_scale", "拡大率の揺れ"},
        {"wave_length", "波長"}, {"scatter_opacity", "不透明度のばらつき"}, {"range_start", "始まり"},
        {"range_end", "終わり"}, {"range_offset", "オフセット"}, {"type_speed", "速さ"},
        {"sweep.start", "始め"}, {"sweep.end", "終わり"}, {"sweep.twist", "ねじり"}, {"sweep.scale", "終わりの大きさ"},
        {"sweep.radius", "半径"}, {"sweep.depth", "奥行き"}, {"sweep.turns", "巻き数"},
        {"sweep.coil_start", "始めの半径"}, {"sweep.coil_start_range", "始めの長さ"},
        {"sweep.coil_end", "終わりの半径"}, {"sweep.coil_end_range", "終わりの長さ"},
        // 質感 (版 5)
        {"specular", "スペキュラー"}, {"ior", "屈折率"}, {"transmission", "透過"}, {"refraction", "屈折"},
        {"dispersion", "分散"}, {"thickness", "厚み"}, {"see_through", "透けて見える割合"},
        {"emission_strength", "発光の強さ"}, {"emission_edge", "フレネル"}, {"normal_scale", "法線の強さ"}, {"height_scale", "高さの強さ"}, {"occlusion", "AO"},
        {"iridescence", "虹色"}, {"film_thickness", "膜の厚さ"}, {"alpha_cutoff", "切り抜きのしきい値"},
        // 質感のシェーダーの種類 (M2-26)
        {"toon.border", "トゥーンのしきい値"}, {"toon.softness", "トゥーンのぼかし"}, {"toon.highlight", "トゥーンのハイライト"},
        {"toon.shadow_color", "トゥーンの影の色"}, {"fresnel.color", "輪郭の色"}, {"fresnel.brightness", "輪郭の明るさ"},
        {"fresnel.strength", "輪郭の強さ"}, {"fresnel.power", "輪郭の鋭さ"}, {"velvet.color", "毛足の色"},
        {"velvet.strength", "毛足の強さ"}, {"velvet.roughness", "毛足の粗さ"},
        {"clearcoat.color", "コートの色"}, {"clearcoat.strength", "コートの強さ"}, {"clearcoat.roughness", "コートの粗さ"},
        {"hairline.anisotropy", "筋の異方性"}, {"hairline.angle", "筋の角度"}, {"hairline.streak", "筋の濃さ"},
        {"hairline.size", "筋の太さ"}, {"glitter.color", "ラメの色"}, {"glitter.density", "ラメの量"},
        {"glitter.size", "ラメの間隔"}, {"glitter.strength", "ラメの明るさ"}, {"glitter.spread", "ラメのばらつき"},
        {"subsurface.color", "散乱の色"}, {"subsurface.strength", "散乱の強さ"}, {"subsurface.spread", "散乱の広さ"},
        {"subsurface.through", "裏からの光"}, {"halftone.color", "網点の色"}, {"halftone.size", "網点の間隔"},
        {"halftone.angle", "網点の角度"}, {"halftone.border", "網点のしきい値"}, {"halftone.highlight", "網点のハイライト"},
    };
    std::string what = name;
    for (const Name& n : kNames) {
        if (name == n.key) what = n.label;
    }
    if (name.starts_with("borders.")) what = border_value_label(std::string_view(name).substr(8));
    if (name.starts_with("look.")) what = text_look_label(std::string_view(name).substr(5));
    std::string who = id;
    if (id == "environment") {
        who = "環境";
        if (name == "intensity") what = "明るさ";
        if (name == "tilt_x") what = "傾き X";
        if (name == "tilt_z") what = "傾き Z";
        if (name == "reflection") what = "映り込みの強さ";
        if (name == "diffuse") what = "拡散の強さ";
        if (name == "saturation") what = "彩度";
        if (name == "contrast") what = "コントラスト";
        if (name == "atmosphere.sun_elevation") what = "太陽の高さ";
        if (name == "atmosphere.sun_size") what = "太陽の大きさ";
        if (name == "atmosphere.sun_intensity") what = "太陽の光の強さ";
        if (name == "atmosphere.air") what = "空気の濃さ";
        if (name == "atmosphere.dust") what = "もやの濃さ";
        if (name == "atmosphere.ozone") what = "オゾンの濃さ";
        if (name == "atmosphere.ground") what = "地面の色";
        if (name == "background.blur") what = "背景のぼかし";
        if (name == "background.brightness") what = "背景の明るさ";
        if (name == "background.opacity") what = "背景の不透明度";
    } else if (id == "fog") {
        who = "霧";
        if (name == "density") what = "濃さ";
        if (name == "start") what = "始まりの距離";
        if (name == "range") what = "終わりの距離";
        if (name == "height_fade") what = "薄くなる高さ";
        if (name == "height_base") what = "基準の高さ";
        if (name == "noise") what = "ムラの強さ";
        if (name == "noise_size") what = "ムラの大きさ";
        if (name == "noise_speed") what = "ムラの流れ";
        if (name == "noise_change") what = "ムラの変化";
        if (name == "light") what = "ライトの光";
        if (name == "anisotropy") what = "向きの偏り";
        if (name == "ambient") what = "周りの光";
        if (name == "glow") what = "発光";
    } else if (id == "effects") {
        who = "効果";
    } else {
        for (const Material& m : s.materials) {
            if (m.id != id) continue;
            who = m.name.empty() ? "質感" : m.name;
            // 右の設定の質感の項目と同じ名前 (M1-3)
            if (name == "base_color") what = "基本色";
            if (name == "emission") what = "発光色";
            // 画像 (M1-5): tex.<スロット>.<名前> → 「基本色の画像のずらし」
            for (int k = 0; k < kTextureKindCount; ++k) {
                const auto kind = static_cast<TextureKind>(k);
                const std::string prefix = "tex." + std::string(texture_key(kind)) + ".";
                if (name.rfind(prefix, 0) != 0) continue;
                const std::string field = name.substr(prefix.size());
                what = std::string(texture_label(kind)) + "の画像の" +
                       (field == "offset" ? "ずらし" : field == "scale" ? "拡大率" : field == "rotation" ? "回転" : "強さ");
            }
        }
        for (const Object& o : s.objects) {
            if (o.id != id) continue;
            who = object_label(o);  // 一覧と同じ名前
            if (name == "pivot") what = "ピボット";
            // 文字ごとのカーニング (M2-10): kern.<id> → 「カーニング (3 文字目「C」)」
            if (name.rfind("kern.", 0) == 0) {
                what = "カーニング";
                for (const LetterKern& l : o.kerning.letters) {
                    if (l.id != name.substr(5)) continue;
                    what += " (" + letter_label(o.kerning.text, l.index) + ")";
                }
            }
            // 変形 (S6-5): deform.<id>.<名前> → 「曲げの角度」(右の設定のカードと同じ名前)
            if (name.rfind("deform.", 0) == 0) {
                const std::size_t d2 = name.find('.', 7);
                const std::string did = name.substr(7, d2 == std::string::npos ? std::string::npos : d2 - 7);
                const std::string field = d2 == std::string::npos ? std::string() : name.substr(d2 + 1);
                for (std::size_t i = 0; i < o.deforms.size(); ++i) {
                    const Deformer& d = o.deforms[i];
                    if (d.id != did) continue;
                    what = deform_value_label(d.type, field);
                    what = deform_name(o, i) + "の" + what;
                }
            }
        }
        for (std::size_t i = 0; i < s.text_animators.size(); ++i) {
            const TextAnimator& a = s.text_animators[i];
            if (a.id != id) continue;
            who = "文字アニメ (" + text_anim_name(s, i) + ")";
            if (name == "wiggle_scale" && a.kind == TextAnimKind::Scatter) what = "拡大率のばらつき";
        }
    }
    who_out = std::move(who);
    what_out = std::move(what);
}

std::string property_label(const Scene& s, const std::string& target) {
    std::string who, what;
    property_label_parts(s, target, who, what);
    // シーンの文字の文字アニメは、どの文字のものかも付ける (「見出し: 波の位置」。モディファイアと同じ形。M2-81)。
    // タイムラインの行は、文字の下に出すので付けない
    const std::string_view owner = std::string_view(target).substr(0, target.find('.'));
    for (std::size_t i = 0; i < s.text_animators.size(); ++i) {
        if (s.text_animators[i].id == owner && s.text_animators[i].object != kTextObjectId) return text_anim_full_name(s, i) + "の" + what;
    }
    return who.empty() ? what : who + ": " + what;
}

}  // namespace

// タイムライン・コントロールの一覧に出す名前 (変わったときだけ作る。UI_GUIDE 6 章)
const std::string& cached_label(const std::string& target) {
    auto it = g.label_cache.find(target);
    if (it == g.label_cache.end()) it = g.label_cache.emplace(target, property_label(g.scene, target)).first;
    return it->second;
}
// タイムラインの行の名前: 値だけ (持ち主の行の下に出すので持ち主は付けない。M2-4)
const std::string& cached_value_label(const std::string& target) {
    const std::string key = "\x01" + target;
    auto it = g.label_cache.find(key);
    if (it == g.label_cache.end()) {
        std::string who, what;
        property_label_parts(g.scene, target, who, what);
        it = g.label_cache.emplace(key, std::move(what)).first;
    }
    return it->second;
}
// タイムラインの持ち主の行の名前 (オブジェクト・環境・効果・質感・文字アニメ)
const std::string& cached_owner_label(const std::string& id) {
    const std::string key = "\x02" + id;
    auto it = g.label_cache.find(key);
    if (it == g.label_cache.end()) {
        std::string who, what;
        property_label_parts(g.scene, id + ".", who, what);
        it = g.label_cache.emplace(key, std::move(who)).first;
    }
    return it->second;
}
// コントロールで動かせる値の一覧
const std::vector<std::string>& cached_targets() {
    if (!g.targets_cached) {
        g.targets_cache = list_properties(g.eval);
        g.targets_cached = true;
    }
    return g.targets_cache;
}

}  // namespace scene3d::plugin::editor
