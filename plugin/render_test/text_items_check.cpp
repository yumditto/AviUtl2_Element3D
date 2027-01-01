#include "text_items_check.hpp"

#include <algorithm>
#include <cmath>
#include <cwchar>

#include "common.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/scene_text.hpp"
#include "text_items.hpp"

namespace scene3d::render_test {

using namespace plugin;

namespace {

// 質感の「なし」と「白 (非金属)」は同じ質感で、見た目からは「なし」に読む
constexpr int kNone = -1, kWhite = static_cast<int>(kUnassignedLook);
bool has_none(const TextItemInfo& in) {
    return in.kind == ItemKind::Select && std::any_of(in.choices.begin(), in.choices.end(), [](const SelectChoice& c) { return c.value == kNone && c.label == "なし"; });
}

// 項目 i に入れてみる値
std::vector<ItemValue> samples(const TextItemInfo& in, std::size_t i) {
    std::vector<ItemValue> out;
    const auto num = [&](double v) {
        ItemValue x;
        x.num = v;
        out.push_back(std::move(x));
    };
    switch (in.kind) {
        case ItemKind::Track:
            for (const double at : {0.0, 0.31, 0.77, 1.0}) num(std::round((in.lo + (in.hi - in.lo) * at) / in.step) * in.step);
            break;
        case ItemKind::Check: num(0.0), num(1.0); break;
        case ItemKind::Select:
            for (const SelectChoice& c : in.choices) num(c.value);
            break;
        case ItemKind::Color:
            for (const int c : {0x000000, 0xffffff, 0x12c845}) num(c + (c == 0x12c845 ? static_cast<int>(i) : 0));
            break;
        case ItemKind::Text:
        case ItemKind::Font:
            out.resize(2);
            out[0].str = L"項目の確認";
            out[1].str = in.kind == ItemKind::Text ? L"1 行目\n2 行目" : L"Meiryo";
            break;
        case ItemKind::ColorList:
            for (const int count : {1, 3, text3d::kMaxGradientStops}) {
                ItemValue x;
                for (int k = 0; k < count; ++k) x.stops.push_back({0x203040 + 0x0f1a07 * k, (k * 3701) % 10001});
                out.push_back(std::move(x));
            }
            break;
        default: break;
    }
    return out;
}

bool same(const ItemValue& a, const ItemValue& b) { return std::abs(a.num - b.num) < 2e-4 && a.str == b.str && a.stops == b.stops; }

std::string say(const ItemValue& v) { return std::to_string(v.num) + " / " + to_utf8(v.str) + " / 色 " + std::to_string(v.stops.size()); }

// 文字 o のキーを打てる値の全部
struct Property {
    std::string name;
    std::vector<float> value;
};
std::vector<Property> properties_of(const TextLook& look) {
    Scene s;
    Object o;
    o.id = "t";
    o.type = ObjectType::Text;
    set_text_look(o, look);
    s.objects.push_back(std::move(o));
    std::vector<Property> out;
    for (const std::string& name : list_properties(s)) out.push_back({name.substr(2), read_property(s, name)});
    return out;
}

}  // namespace

void prepare_text_items() {
    if (!text_item_infos().empty()) return;
    std::vector<void*> items, hides;
    append_text_items(items, hides);
}

std::vector<std::string> check_text_items() {
    prepare_text_items();
    std::vector<std::string> errors;
    const std::vector<TextItemInfo>& infos = text_item_infos();
    // 全部の項目が効く状態から始める (オン・縁取りと模様は全部)
    TextItemValues base = initial_text_items();
    for (std::size_t i = 0; i < infos.size(); ++i) {
        if (infos[i].anim) continue;
        if (infos[i].kind == ItemKind::Check) base.values[i].num = 1.0;
        if (infos[i].name && (infos[i].label == "縁取りの数" || infos[i].label == "模様の数")) base.values[i].num = infos[i].choices.back().value;
        if (infos[i].label == "種類") base.values[i].num = infos[i].choices.back().value;
        if (infos[i].label == "厚みの分割数") base.values[i].num = 3.0;  // 0 本だと、溝の項目のキーが一覧に並ばない
    }
    const TextLook look = text_look_from_values(base);
    const TextItemValues read = text_item_values_of(look);
    const std::vector<Property> before = properties_of(look);
    bool in_place = false;  // 「文字の配置」は、シーンの文字では「位置・回転・大きさ」
    for (std::size_t i = 0; i < infos.size(); ++i) {
        const TextItemInfo& in = infos[i];
        if (in.kind == ItemKind::Group) in_place = in.label == "文字の配置";
        if (in.anim || in_place || !in.name || in.kind == ItemKind::Group || std::wcscmp(in.name, kItemTextEnabled) == 0) continue;
        const std::string name = to_utf8(in.name);
        if (!same(read.values[i], base.values[i])) errors.push_back(name + ": 初めの値を読み直すと違う (" + say(base.values[i]) + " → " + say(read.values[i]) + ")");
        const std::string& key = text_item_key(i);
        for (const ItemValue& v : samples(in, i)) {
            TextLook changed = look;
            set_text_look_item(changed, i, v);
            // 入れた項目だけが変わり、ダイアログの項目から作った見た目と同じになる
            TextItemValues want = read;
            want.values[i] = v;
            if (has_none(in) && v.num == kWhite) want.values[i].num = kNone;
            const TextItemValues got = text_item_values_of(changed);
            for (std::size_t k = 0; k < infos.size(); ++k) {
                if (same(got.values[k], want.values[k])) continue;
                errors.push_back(name + " に " + say(v) + " を入れると、" + (k == i ? "" : to_utf8(infos[k].name ? infos[k].name : L"?") + " が ") + say(got.values[k]) + " になる");
            }
            if (text_look_key(text_look_from_values(want)) != text_look_key(changed)) errors.push_back(name + " に " + say(v) + " を入れると、ダイアログの文字と見た目が違う");
            // キーの行き先: 変わる値が、その名前の 1 つだけ。キーの無い項目では、キーを打てる値が変わらない
            if (in.kind == ItemKind::Text || in.kind == ItemKind::ColorList || same(v, base.values[i])) continue;
            const std::vector<Property> after = properties_of(changed);
            for (const Property& p : before) {
                const auto at = std::find_if(after.begin(), after.end(), [&](const Property& x) { return x.name == p.name; });
                const bool moved = at != after.end() && at->value != p.value;
                if (moved != (p.name == key)) errors.push_back(name + " のキー: " + p.name + (moved ? " が変わる" : " が変わらない"));
            }
        }
        if (in.kind == ItemKind::Text && key != "text.string") errors.push_back(name + ": キーの名前が違う");
        if (!key.empty() && in.kind != ItemKind::Text && std::none_of(before.begin(), before.end(), [&](const Property& p) { return p.name == key; })) {
            errors.push_back(name + ": キーを打てない名前 " + key);
        }
    }
    return errors;
}

}  // namespace scene3d::render_test
