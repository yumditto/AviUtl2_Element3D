#include "text_items.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cwchar>

#include "common.hpp"

namespace scene3d::plugin {

namespace {

using text3d::Align;
using text3d::BevelProfile;
using text3d::BevelQuality;
using text3d::BevelSides;
using text3d::BorderJoin;
using text3d::MaterialPreset;

FILTER_ITEM_SELECT::ITEM align_list[] = {
    {L"左揃え", static_cast<int>(Align::Left)},
    {L"中央揃え", static_cast<int>(Align::Center)},
    {L"右揃え", static_cast<int>(Align::Right)},
    {nullptr, 0},
};
// ベベルの形。ダイアログの値は enum の番号ではなく、段数が効く形を 0〜、効かない形 (形で段が決まる) を
// kNoSegmentsValue〜 にする。「ベベルの段数」を 1 つの非表示の条件 (値 > kNoSegmentsValue - 1) で隠すため
// (同じ項目に非表示の条件を複数付けたときの動きが SDK のヘッダから分からないので、1 つで済むようにする)
constexpr int kNoSegmentsValue = 100;
struct ProfileEntry {
    const wchar_t* name;
    BevelProfile profile;
    int value;
};
constexpr ProfileEntry kProfiles[] = {
    {L"丸み", BevelProfile::Round, 0},
    {L"くぼみ", BevelProfile::Concave, 1},
    {L"階段", BevelProfile::Step, 2},
    {L"S字", BevelProfile::Ogee, 3},
    {L"玉縁", BevelProfile::Bead, 4},
    {L"平ら", BevelProfile::Flat, kNoSegmentsValue},
    {L"二段面取り", BevelProfile::Double, kNoSegmentsValue + 1},
    {L"溝", BevelProfile::Groove, kNoSegmentsValue + 2},
};
static_assert(std::size(kProfiles) == static_cast<std::size_t>(text3d::kBevelProfileCount), "BevelProfile と合わせる");
FILTER_ITEM_SELECT::ITEM bevel_profile_list[] = {
    {kProfiles[0].name, kProfiles[0].value}, {kProfiles[1].name, kProfiles[1].value},
    {kProfiles[2].name, kProfiles[2].value}, {kProfiles[3].name, kProfiles[3].value},
    {kProfiles[4].name, kProfiles[4].value}, {kProfiles[5].name, kProfiles[5].value},
    {kProfiles[6].name, kProfiles[6].value}, {kProfiles[7].name, kProfiles[7].value},
    {nullptr, 0},
};
FILTER_ITEM_SELECT::ITEM bevel_sides_list[] = {
    {L"前面のみ", static_cast<int>(BevelSides::Front)},
    {L"前後", static_cast<int>(BevelSides::Both)},
    {nullptr, 0},
};
// くびれ (「3」「8」の真ん中のような深く凹んだ角)。縁取りのベベルにも同じものを使う
FILTER_ITEM_SELECT::ITEM bevel_notch_list[] = {
    {L"円弧", static_cast<int>(text3d::BevelNotch::Round)},
    {L"角", static_cast<int>(text3d::BevelNotch::Sharp)},
    {nullptr, 0},
};
FILTER_ITEM_SELECT::ITEM bevel_quality_list[] = {
    {L"標準", static_cast<int>(BevelQuality::Standard)},
    {L"高", static_cast<int>(BevelQuality::High)},
    {L"最高", static_cast<int>(BevelQuality::Highest)},
    {nullptr, 0},
};
FILTER_ITEM_SELECT::ITEM material_list[] = {
    {L"金", static_cast<int>(MaterialPreset::Gold)},
    {L"銀", static_cast<int>(MaterialPreset::Silver)},
    {L"銅", static_cast<int>(MaterialPreset::Copper)},
    {L"クローム", static_cast<int>(MaterialPreset::Chrome)},
    {L"赤メタ", static_cast<int>(MaterialPreset::RedMetal)},
    {L"青メタ", static_cast<int>(MaterialPreset::BlueMetal)},
    {L"緑メタ", static_cast<int>(MaterialPreset::GreenMetal)},
    {L"ピンクゴールド", static_cast<int>(MaterialPreset::PinkGold)},
    {L"白 (非金属)", static_cast<int>(MaterialPreset::WhitePlastic)},
    {L"黒 (非金属)", static_cast<int>(MaterialPreset::BlackPlastic)},
    {L"クリスタル", static_cast<int>(MaterialPreset::Crystal)},
    {L"ダイヤ", static_cast<int>(MaterialPreset::Diamond)},
    {nullptr, 0},
};
FILTER_ITEM_SELECT::ITEM border_count_list[] = {
    {L"なし", 0}, {L"1本", 1}, {L"2本", 2}, {L"3本", 3}, {L"4本", 4},
    {L"5本", 5},  {L"6本", 6}, {L"7本", 7}, {L"8本", 8}, {nullptr, 0},
};
static_assert(std::size(border_count_list) == text3d::kMaxBorderLayers + 2, "縁取りの最大数と合わせる");
FILTER_ITEM_SELECT::ITEM border_join_list[] = {
    {L"丸い", static_cast<int>(BorderJoin::Round)},
    {L"とがった", static_cast<int>(BorderJoin::Miter)},
    {L"平ら", static_cast<int>(BorderJoin::Square)},
    {nullptr, 0},
};

constexpr wchar_t kItemBorderCount[] = L"縁取りの数";

auto text_item = FILTER_ITEM_TEXT(L"テキスト", L"3D");
auto font_item = FILTER_ITEM_FONT(L"フォント", L"MS UI Gothic");
auto size_item = FILTER_ITEM_TRACK(L"サイズ", 200.0, 1.0, 2000.0, 0.1);
auto letter_spacing_item = FILTER_ITEM_TRACK(L"字間", 0.0, -500.0, 500.0, 0.1);
auto line_spacing_item = FILTER_ITEM_TRACK(L"行間", 0.0, -500.0, 500.0, 0.1);
auto align_item = FILTER_ITEM_SELECT(L"揃え", static_cast<int>(Align::Center), align_list);

auto group_shape = FILTER_ITEM_GROUP(L"形");
auto depth_item = FILTER_ITEM_TRACK(L"奥行き", 40.0, 0.0, 2000.0, 0.1);
auto bevel_profile_item = FILTER_ITEM_SELECT(kItemBevelProfile, 0, bevel_profile_list);
auto bevel_sides_item = FILTER_ITEM_SELECT(L"ベベルの向き", static_cast<int>(BevelSides::Front), bevel_sides_list);
auto bevel_notch_item = FILTER_ITEM_SELECT(kItemBevelNotch, static_cast<int>(text3d::BevelNotch::Round), bevel_notch_list);
auto bevel_width_item = FILTER_ITEM_TRACK(L"ベベルの幅", 6.0, 0.0, 200.0, 0.1);
auto bevel_depth_item = FILTER_ITEM_TRACK(L"ベベルの深さ", 6.0, 0.0, 1000.0, 0.1);
auto bevel_segments_item =
    FILTER_ITEM_TRACK(L"ベベルの段数", 0.0, 0.0, static_cast<double>(text3d::kMaxBevelSegments), 1.0, L"自動");
// 既定は最高 (12/09 ゆむさん: 最高しか使わない)
auto bevel_quality_item = FILTER_ITEM_SELECT(L"ベベルの精度", static_cast<int>(BevelQuality::Highest), bevel_quality_list);
// 段数は、段数が効く形のときだけ出す
auto bevel_segments_hide = FILTER_ITEM_HIDE_RULE(L"ベベルの段数", kItemBevelProfile, FILTER_ITEM_HIDE_RULE::OPERATOR::GREATER,
                                                 kNoSegmentsValue - 1);

auto group_material = FILTER_ITEM_GROUP(L"質感");
// 前面・ベベル・側面で 1 つ (12/09 ゆむさんの要望で統合)
auto material_item = FILTER_ITEM_SELECT(kItemMaterial, static_cast<int>(MaterialPreset::Gold), material_list);
auto roughness_item = FILTER_ITEM_TRACK(L"粗さの倍率(%)", 100.0, 0.0, 400.0, 1.0);

auto group_border = FILTER_ITEM_GROUP(L"縁取り");
auto border_count_item = FILTER_ITEM_SELECT(kItemBorderCount, 1, border_count_list);
auto border_join_item = FILTER_ITEM_SELECT(L"縁取りの角", static_cast<int>(BorderJoin::Round), border_join_list);

// 縁取り 1 本分。設定名は「縁取りN::太さ」の形 (画面には「太さ」と出る)。
// 本体の設定項目は数を増やせないので、最大 4 本を用意して「縁取りの数」より後ろを隠す (3Dtext と同じ)
struct BorderItems {
    static constexpr int kItems = 8;
    std::wstring prefix;
    std::array<std::wstring, kItems> names;
    FILTER_ITEM_GROUP group;
    FILTER_ITEM_TRACK width;
    FILTER_ITEM_TRACK step_back;
    FILTER_ITEM_TRACK thickness;
    FILTER_ITEM_TRACK bevel;
    FILTER_ITEM_SELECT bevel_profile;
    FILTER_ITEM_SELECT material;
    FILTER_ITEM_COLOR color;
    FILTER_ITEM_TRACK glow;  // 発光 (%): 色 × この割合の明るさで光る。ブルームでにじむ
    FILTER_ITEM_HIDE_RULE hide_group;
    // 項目も 1 つずつ隠す (グループを隠しても中の項目が残ったため。3Dtext 12/07)
    std::array<FILTER_ITEM_HIDE_RULE, kItems> hide_items;

    BorderItems(int n, double default_width, MaterialPreset default_material, int default_color)
        : prefix(L"縁取り" + std::to_wstring(n)),
          names{prefix + L"::太さ",   prefix + L"::奥ずらし", prefix + L"::厚み", prefix + L"::ベベル",
                prefix + L"::ベベルの形", prefix + L"::質感", prefix + L"::色",   prefix + L"::発光(%)"},
          group(prefix.c_str()),
          width(names[0].c_str(), default_width, 0.0, 200.0, 0.1),
          step_back(names[1].c_str(), 2.0, 0.0, 500.0, 0.1),
          thickness(names[2].c_str(), 0.0, 0.0, 2000.0, 0.1, L"文字と同じ"),
          bevel(names[3].c_str(), 2.0, 0.0, 100.0, 0.1, L"なし"),
          bevel_profile(names[4].c_str(), 0, bevel_profile_list),
          material(names[5].c_str(), static_cast<int>(default_material), material_list),
          color(names[6].c_str(), default_color),
          glow(names[7].c_str(), 0.0, 0.0, 1000.0, 0.1),
          hide_group(prefix.c_str(), kItemBorderCount, FILTER_ITEM_HIDE_RULE::OPERATOR::LESS, n),
          hide_items{hide(n, 0), hide(n, 1), hide(n, 2), hide(n, 3), hide(n, 4), hide(n, 5), hide(n, 6), hide(n, 7)} {}
    BorderItems(const BorderItems&) = delete;
    BorderItems& operator=(const BorderItems&) = delete;

private:
    FILTER_ITEM_HIDE_RULE hide(int n, int i) const {
        return FILTER_ITEM_HIDE_RULE(names[static_cast<std::size_t>(i)].c_str(), kItemBorderCount,
                                     FILTER_ITEM_HIDE_RULE::OPERATOR::LESS, n);
    }
};
// 既定は遊技文字の定番に寄せた 黒 → 紫 → 緑 → 黒 (3Dtext と同じ)。5 本目からは 銀 → 黒 → 金 → 黒
BorderItems border_items[text3d::kMaxBorderLayers] = {
    {1, 8.0, MaterialPreset::BlackPlastic, 0xffffff}, {2, 6.0, MaterialPreset::Silver, 0xa040ff},
    {3, 6.0, MaterialPreset::GreenMetal, 0xffffff},   {4, 6.0, MaterialPreset::BlackPlastic, 0xffffff},
    {5, 6.0, MaterialPreset::Silver, 0xffffff},       {6, 6.0, MaterialPreset::BlackPlastic, 0xffffff},
    {7, 6.0, MaterialPreset::Gold, 0xffffff},         {8, 6.0, MaterialPreset::BlackPlastic, 0xffffff},
};
static_assert(text3d::kMaxBorderLayers == 8, "border_items と border_count_list の数を合わせる");

// 配置: 3D の中での文字の位置と向き (本体の「標準描画」の X/Y/回転は描いた画像に掛かる)
auto group_place = FILTER_ITEM_GROUP(L"文字の配置");
auto pos_x_item = FILTER_ITEM_TRACK(L"文字のX", 0.0, -100000.0, 100000.0, 0.1);
auto pos_y_item = FILTER_ITEM_TRACK(L"文字のY", 0.0, -100000.0, 100000.0, 0.1);
auto pos_z_item = FILTER_ITEM_TRACK(L"文字のZ", 0.0, -100000.0, 100000.0, 0.1);
auto rot_x_item = FILTER_ITEM_TRACK(L"X軸回転", 0.0, -3600.0, 3600.0, 0.01);
auto rot_y_item = FILTER_ITEM_TRACK(L"Y軸回転", 0.0, -3600.0, 3600.0, 0.01);
auto rot_z_item = FILTER_ITEM_TRACK(L"Z軸回転", 0.0, -3600.0, 3600.0, 0.01);
auto scale_item = FILTER_ITEM_TRACK(L"文字の拡大率(%)", 100.0, 0.0, 10000.0, 0.01);
auto group_end = FILTER_ITEM_GROUP(L"");

Vec3 color_to_linear(const FILTER_ITEM_COLOR& item) {
    const auto& v = item.value;
    return text3d::srgb_to_linear(
        Vec3{static_cast<float>(v.r) / 255.0f, static_cast<float>(v.g) / 255.0f, static_cast<float>(v.b) / 255.0f});
}

BevelProfile profile_of(int value) {
    for (const ProfileEntry& e : kProfiles) {
        if (e.value == value) return e.profile;
    }
    return BevelProfile::Round;
}

template <class E>
E enum_of(int value, int count, E fallback) {
    return value >= 0 && value < count ? static_cast<E>(value) : fallback;
}

float f(double v) { return static_cast<float>(v); }

std::vector<SelectChoice> choices(const FILTER_ITEM_SELECT::ITEM* list) {
    std::vector<SelectChoice> out;
    for (const FILTER_ITEM_SELECT::ITEM* it = list; it->name; ++it) out.push_back({to_utf8(it->name), it->value});
    return out;
}

const FILTER_ITEM_SELECT::ITEM* list_of(const wchar_t* item) {
    if (std::wcscmp(item, kItemMaterial) == 0) return material_list;
    if (std::wcscmp(item, kItemBevelProfile) == 0) return bevel_profile_list;
    if (std::wcscmp(item, kItemBevelNotch) == 0) return bevel_notch_list;
    return nullptr;
}

}  // namespace

void append_text_items(std::vector<void*>& items, std::vector<void*>& hide_rules) {
    items.insert(items.end(), {&text_item, &font_item, &size_item, &letter_spacing_item, &line_spacing_item, &align_item});
    items.insert(items.end(), {&group_shape, &depth_item, &bevel_profile_item, &bevel_sides_item, &bevel_width_item,
                               &bevel_depth_item, &bevel_segments_item, &bevel_notch_item, &bevel_quality_item});
    hide_rules.push_back(&bevel_segments_hide);
    items.insert(items.end(), {&group_material, &material_item, &roughness_item});
    items.insert(items.end(), {&group_border, &border_count_item, &border_join_item});
    for (BorderItems& b : border_items) {
        items.insert(items.end(), {&b.group, &b.width, &b.step_back, &b.thickness, &b.bevel, &b.bevel_profile,
                                   &b.material, &b.color, &b.glow});
        hide_rules.push_back(&b.hide_group);
        for (FILTER_ITEM_HIDE_RULE& h : b.hide_items) hide_rules.push_back(&h);
    }
    items.insert(items.end(), {&group_place, &pos_x_item, &pos_y_item, &pos_z_item, &rot_x_item, &rot_y_item,
                               &rot_z_item, &scale_item, &group_end});
}

TextLook text_look_from_items() {
    TextLook look;
    look.text.string = to_utf8(text_item.value ? text_item.value : L"");
    look.text.font = to_utf8(font_item.value ? font_item.value : L"");
    look.text.size = f(size_item.value);
    look.text.letter_spacing = f(letter_spacing_item.value);
    look.text.line_spacing = f(line_spacing_item.value);
    look.text.align = enum_of(align_item.value, 3, Align::Center);
    look.text.depth = f(depth_item.value);

    look.bevel.profile = profile_of(bevel_profile_item.value);
    look.bevel.sides = bevel_sides_item.value == static_cast<int>(BevelSides::Both) ? BevelSides::Both : BevelSides::Front;
    look.bevel.width = f(bevel_width_item.value);
    look.bevel.depth = f(bevel_depth_item.value);
    look.bevel.segments = static_cast<int>(std::lround(bevel_segments_item.value));
    look.bevel.quality =
        enum_of(bevel_quality_item.value, static_cast<int>(BevelQuality::Count), BevelQuality::Highest);
    look.bevel.notch =
        enum_of(bevel_notch_item.value, static_cast<int>(text3d::BevelNotch::Count), text3d::BevelNotch::Round);

    look.face_material = enum_of(material_item.value, text3d::kMaterialPresetCount, MaterialPreset::Gold);
    look.side_material = look.face_material;
    look.roughness_scale = f(roughness_item.value / 100.0);

    look.border_count = std::clamp(border_count_item.value, 0, text3d::kMaxBorderLayers);
    look.border_join = enum_of(border_join_item.value, 3, BorderJoin::Round);
    for (int i = 0; i < text3d::kMaxBorderLayers; ++i) {
        const BorderItems& b = border_items[i];
        BorderLook& out = look.borders[static_cast<std::size_t>(i)];
        out.width = f(b.width.value);
        out.step_back = f(b.step_back.value);
        out.thickness = f(b.thickness.value);
        out.bevel = f(b.bevel.value);
        out.bevel_profile = profile_of(b.bevel_profile.value);
        out.material = enum_of(b.material.value, text3d::kMaterialPresetCount, MaterialPreset::BlackPlastic);
        out.color = color_to_linear(b.color);
        out.glow = f(std::max(b.glow.value, 0.0) / 100.0);
    }

    look.transform.position = {f(pos_x_item.value), f(pos_y_item.value), f(pos_z_item.value)};
    look.transform.rotation = {f(rot_x_item.value), f(rot_y_item.value), f(rot_z_item.value)};
    const float s = f(scale_item.value / 100.0);
    look.transform.scale = {s, s, s};
    return look;
}

std::string select_item_value(const wchar_t* item, int value, const char* current) {
    bool numeric = false;
    if (current && *current) {
        char* end = nullptr;
        std::strtol(current, &end, 10);
        numeric = end && *end == '\0';
    }
    const FILTER_ITEM_SELECT::ITEM* list = list_of(item);
    if (!numeric && list) {
        for (const FILTER_ITEM_SELECT::ITEM* it = list; it->name; ++it) {
            if (it->value == value) return to_utf8(it->name);
        }
    }
    return std::to_string(value);
}

std::vector<SelectChoice> material_choices() { return choices(material_list); }
std::vector<SelectChoice> bevel_profile_choices() { return choices(bevel_profile_list); }

int bevel_profile_dialog_value(text3d::BevelProfile profile) {
    for (const ProfileEntry& e : kProfiles) {
        if (e.profile == profile) return e.value;
    }
    return 0;
}

text3d::BevelProfile bevel_profile_from_dialog(int value) { return profile_of(value); }

std::vector<SelectChoice> bevel_notch_choices() { return choices(bevel_notch_list); }

}  // namespace scene3d::plugin
