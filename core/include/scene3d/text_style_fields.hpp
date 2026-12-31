#pragma once
// 文字の見た目 (text_style.hpp) の値の表 (M2-80)。保存・読み込み・キーが、同じ表を回って全部の値を扱う。
// 値を足すときは、構造体と、ここに行を足す (足し忘れは tests/scene3d/test_scene_text.cpp で見つかる)。
//
// f(値の名前, 値) で呼ぶ。名前は JSON の項目と、キーの行き先の後半 (<id>.look.<名前>、縁取りは <id>.borders.<番号>.<名前>)。
// 値は float・Vec3 (どちらもキーを打てる)・bool・int・種類 (キーなし)
#include <string>
#include <string_view>
#include <type_traits>

#include "scene3d/text_style.hpp"

namespace scene3d {

// キーを打てる値か (連続した値)
template <class T>
inline constexpr bool kTextFieldKeyable = std::is_same_v<std::remove_cvref_t<T>, float> || std::is_same_v<std::remove_cvref_t<T>, text3d::Vec3>;

template <class GradientT, class F>
void for_each_gradient_field(GradientT& g, F&& f) {  // 色の点は for_each_stop_field
    f("enabled", g.enabled);
    f("angle", g.angle);
    f("range", g.range);
    f("target", g.target);
    f("blend", g.blend);
}

template <class StopT, class F>
void for_each_stop_field(StopT& s, F&& f) {
    f("color", s.color);
    f("position", s.position);
}

template <class GlowT, class F>
void for_each_glow_field(GlowT& g, F&& f) {
    f("strength", g.strength);
    f("mode", g.mode);
    f("color", g.color);
}

template <class ShineT, class F>
void for_each_shine_field(ShineT& s, F&& f) {
    f("strength", s.strength);
    f("position", s.position);
    f("duration", s.duration);
    f("delay", s.delay);
    f("interval", s.interval);
    f("angle", s.angle);
    f("width", s.width);
    f("softness", s.softness);
    f("color", s.color);
    f("target", s.target);
}

template <class PatternT, class F>
void for_each_pattern_field(PatternT& p, F&& f) {
    f("type", p.type);
    f("target", p.target);
    f("strength", p.strength);
    f("scale", p.scale);
    f("angle", p.angle);
    f("color", p.color);
}

template <class AnimT, class F>
void for_each_anim_field(AnimT& a, F&& f) {  // 時間制御の折れ線 (custom_curve) は、数の並びなので別に扱う
    f("enabled", a.enabled);
    f("duration", a.duration);
    f("timing", a.timing);
    f("unit", a.unit);
    f("order", a.order);
    f("overlap", a.overlap);
    f("easing", a.easing);
    f("seed", a.seed);
    f("position", a.transform.position);
    f("rotation", a.transform.rotation_deg);
    f("scale", a.transform.scale);
    f("opacity", a.transform.opacity);
    f("pivot", a.transform.pivot);
}

// 質感 (まとまりに入らない値)
template <class StyleT, class F>
void for_each_face_field(StyleT& s, F&& f) {
    f("front", s.face_material);
    f("side", s.side_material);
    f("roughness", s.roughness_scale);
    f("color", s.color);
}

template <class BorderT, class F>
void for_each_border_field(BorderT& b, F&& f) {
    f("preset", b.material);
    f("color", b.color);
    f("glow", b.glow);
    f("gradient", b.gradient);
    f("gradient_color", b.gradient_color);
    f("gradient_angle", b.gradient_angle);
    f("splits", b.splits);
    f("split_width", b.split_width);
    f("split_depth", b.split_depth);
    f("split_preset", b.split_material);
    f("split_color", b.split_color);
    f("split_height", b.split_height);
}

// キーを打てる値を全部、f("gradient.stops.0.color", 値) のように、まとまりの名前を付けて呼ぶ。
// 今の設定で絵に出ない物 (オフのグラデーションと文字アニメ、数より後ろの色と模様) は呼ばない (一覧に並べるため)
template <class StyleT, class F>
void for_each_keyable_style_field(StyleT& s, F&& f) {
    const auto under = [&](std::string_view group) {
        return [&f, group](std::string_view name, auto& value) {
            if constexpr (kTextFieldKeyable<decltype(value)>) f(group.empty() ? std::string(name) : std::string(group) + "." + std::string(name), value);
        };
    };
    const auto count = [](int n, std::size_t most) { return n <= 0 ? 0 : n > static_cast<int>(most) ? most : static_cast<std::size_t>(n); };
    for_each_face_field(s, under(""));
    if (s.gradient.enabled) {
        for (std::size_t i = 0; i < count(s.gradient.count, s.gradient.stops.size()); ++i) {
            for_each_stop_field(s.gradient.stops[i], under("gradient.stops." + std::to_string(i)));
        }
        for_each_gradient_field(s.gradient, under("gradient"));
    }
    for_each_glow_field(s.glow, under("glow"));
    for_each_shine_field(s.shine, under("shine"));
    for (std::size_t i = 0; i < count(s.pattern_count, s.patterns.size()); ++i) {
        for_each_pattern_field(s.patterns[i], under("patterns." + std::to_string(i)));
    }
    if (s.anim.enabled) for_each_anim_field(s.anim, under("anim"));
}

// 上の名前 (「gradient.stops.0.color」など) の値を探し、あれば f(値) を呼ぶ。使っていない物の値も探す (キーは残しておくため)
template <class StyleT, class F>
void with_keyable_style_field(StyleT& s, std::string_view name, F&& f) {
    const auto named = [&f](std::string_view want) {
        return [&f, want](std::string_view key, auto& value) {
            if constexpr (kTextFieldKeyable<decltype(value)>) {
                if (key == want) f(value);
            }
        };
    };
    // 「<まとまり>」を外す。「<番号>.」は index に入れる
    const auto take = [&name](std::string_view group) {
        if (!name.starts_with(group)) return false;
        name.remove_prefix(group.size());
        return true;
    };
    const auto take_index = [&name](std::size_t count) -> int {
        std::size_t index = 0, digits = 0;
        while (digits < name.size() && digits < 3 && name[digits] >= '0' && name[digits] <= '9') {
            index = index * 10 + static_cast<std::size_t>(name[digits++] - '0');
        }
        if (digits == 0 || digits >= name.size() || name[digits] != '.' || index >= count) return -1;
        name.remove_prefix(digits + 1);
        return static_cast<int>(index);
    };
    const auto used = [](int n, std::size_t most) { return n <= 0 ? 0 : n > static_cast<int>(most) ? most : static_cast<std::size_t>(n); };
    if (take("gradient.stops.")) {
        if (const int i = take_index(used(s.gradient.count, s.gradient.stops.size())); i >= 0) {
            for_each_stop_field(s.gradient.stops[static_cast<std::size_t>(i)], named(name));
        }
    } else if (take("gradient.")) {
        for_each_gradient_field(s.gradient, named(name));
    } else if (take("glow.")) {
        for_each_glow_field(s.glow, named(name));
    } else if (take("shine.")) {
        for_each_shine_field(s.shine, named(name));
    } else if (take("patterns.")) {
        if (const int i = take_index(used(s.pattern_count, s.patterns.size())); i >= 0) {
            for_each_pattern_field(s.patterns[static_cast<std::size_t>(i)], named(name));
        }
    } else if (take("anim.")) {
        for_each_anim_field(s.anim, named(name));
    } else {
        for_each_face_field(s, named(name));
    }
}

}  // namespace scene3d
