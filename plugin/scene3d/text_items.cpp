#include "text_items.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <unordered_map>
#include <deque>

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
// 質感「なし」(12/23 ゆむさん。新しい 3Dテキストの初めの値): 白 (非金属) で描く。オブジェクトの質感「なし」と同じ
constexpr int kNoMaterialValue = -1;
FILTER_ITEM_SELECT::ITEM material_list[] = {
    {L"なし", kNoMaterialValue},
    {L"金", static_cast<int>(MaterialPreset::Gold)},
    {L"銀", static_cast<int>(MaterialPreset::Silver)},
    {L"銅", static_cast<int>(MaterialPreset::Copper)},
    {L"クローム", static_cast<int>(MaterialPreset::Chrome)},
    // 赤・青・緑メタの代わり (12/10 ゆむさん)。色は「質感の色」(縁取りは縁取りの「色」)、グラデーションならその色
    {L"カラーメタル", static_cast<int>(MaterialPreset::ColorMetal)},
    {L"ピンクゴールド", static_cast<int>(MaterialPreset::PinkGold)},
    {L"白 (非金属)", static_cast<int>(MaterialPreset::WhitePlastic)},
    {L"黒 (非金属)", static_cast<int>(MaterialPreset::BlackPlastic)},
    {L"クリスタル", static_cast<int>(MaterialPreset::Crystal)},
    {L"ダイヤ", static_cast<int>(MaterialPreset::Diamond)},
    {nullptr, 0},
};
// 縁取りの厚みを分割した溝の底の質感: 先頭は「1つ内側と同じ」(縁取り 1 なら文字の側面)、残りは material_list の「なし」の後と同じ
FILTER_ITEM_SELECT::ITEM split_material_list[] = {
    {L"1つ内側と同じ", -1},
    {L"金", static_cast<int>(MaterialPreset::Gold)},
    {L"銀", static_cast<int>(MaterialPreset::Silver)},
    {L"銅", static_cast<int>(MaterialPreset::Copper)},
    {L"クローム", static_cast<int>(MaterialPreset::Chrome)},
    {L"カラーメタル", static_cast<int>(MaterialPreset::ColorMetal)},
    {L"ピンクゴールド", static_cast<int>(MaterialPreset::PinkGold)},
    {L"白 (非金属)", static_cast<int>(MaterialPreset::WhitePlastic)},
    {L"黒 (非金属)", static_cast<int>(MaterialPreset::BlackPlastic)},
    {L"クリスタル", static_cast<int>(MaterialPreset::Crystal)},
    {L"ダイヤ", static_cast<int>(MaterialPreset::Diamond)},
    {nullptr, 0},
};
static_assert(std::size(split_material_list) == std::size(material_list), "質感の一覧と合わせる");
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
constexpr wchar_t kItemGradient[] = L"グラデーション";
constexpr wchar_t kItemGlowMode[] = L"発光の色の決め方";

FILTER_ITEM_SELECT::ITEM gradient_range_list[] = {
    {L"文字列全体", static_cast<int>(text3d::GradientRange::Whole)},
    {L"文字ごと", static_cast<int>(text3d::GradientRange::PerGlyph)},
    {nullptr, 0},
};
FILTER_ITEM_SELECT::ITEM gradient_target_list[] = {
    {L"前面とベベル", static_cast<int>(text3d::GradientTarget::TextFrontBevel)},
    {L"前面・ベベル・側面", static_cast<int>(text3d::GradientTarget::TextWithSide)},
    {L"側面だけ", static_cast<int>(text3d::GradientTarget::TextSide)},
    {L"縁取りにも", static_cast<int>(text3d::GradientTarget::AllWithSide)},
    {nullptr, 0},
};
FILTER_ITEM_SELECT::ITEM gradient_blend_list[] = {
    {L"置き換える", static_cast<int>(text3d::GradientBlend::Replace)},
    {L"掛ける", static_cast<int>(text3d::GradientBlend::Multiply)},
    {nullptr, 0},
};
FILTER_ITEM_SELECT::ITEM glow_mode_list[] = {
    {L"指定の色", static_cast<int>(text3d::TextGlowColor::Fixed)},
    {L"面の色", static_cast<int>(text3d::TextGlowColor::Surface)},
    {nullptr, 0},
};

// 文字の項目を出すか (いつも隠す。値はエディタが書く)。既定はオフ = 新しいオブジェクトは 3Dテキストなし (版 3 と同じ)。
// 古いプロジェクトはこの項目が無いので、エディタで一度開くまで文字の項目が隠れる
auto text_enabled_item = FILTER_ITEM_CHECK(kItemTextEnabled, false);
auto text_enabled_hide = FILTER_ITEM_HIDE_RULE(kItemTextEnabled, nullptr);  // 条件なし = いつも隠す
// 文字の項目ごとの「3Dテキストがオフなら隠す」(append_text_items で作る。アドレスを変えないよう deque)
std::deque<FILTER_ITEM_HIDE_RULE> text_off_hides;

// 初めの値は、文字だけの何も付いていない状態 (「テキスト」・縁取りなし・ベベルなし・質感なし。12/23 ゆむさん)
auto text_item = FILTER_ITEM_TEXT(L"テキスト", L"テキスト");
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
auto bevel_width_item = FILTER_ITEM_TRACK(L"ベベルの幅", 0.0, 0.0, 200.0, 0.1, L"なし");
auto bevel_depth_item = FILTER_ITEM_TRACK(L"ベベルの深さ", 6.0, 0.0, 1000.0, 0.1);
auto bevel_segments_item =
    FILTER_ITEM_TRACK(L"ベベルの段数", 0.0, 0.0, static_cast<double>(text3d::kMaxBevelSegments), 1.0, L"自動");
// 既定は最高 (12/09 ゆむさん: 最高しか使わない)
auto bevel_quality_item = FILTER_ITEM_SELECT(L"ベベルの精度", static_cast<int>(BevelQuality::Highest), bevel_quality_list);
// 段数は、段数が効く形のときだけ出す
auto bevel_segments_hide = FILTER_ITEM_HIDE_RULE(L"ベベルの段数", kItemBevelProfile, FILTER_ITEM_HIDE_RULE::OPERATOR::GREATER,
                                                 kNoSegmentsValue - 1);

auto group_material = FILTER_ITEM_GROUP(kGroupTextMaterial);
// 前面・ベベル・側面で 1 つ (12/09 ゆむさんの要望で統合)
auto material_item = FILTER_ITEM_SELECT(kItemMaterial, kNoMaterialValue, material_list);
auto material_color_item = FILTER_ITEM_COLOR(kItemMaterialColor, 0xd02020);
// 質感の色は「カラーメタル」のときだけ出す
auto material_color_hide = FILTER_ITEM_HIDE_RULE(kItemMaterialColor, kItemMaterial, FILTER_ITEM_HIDE_RULE::OPERATOR::NOT_EQUAL,
                                                 static_cast<int>(MaterialPreset::ColorMetal));
auto roughness_item = FILTER_ITEM_TRACK(kItemRoughnessScale, 100.0, 0.0, 400.0, 1.0);

// 文字のグラデーション: チェックで項目を出す。色は本体の色リスト (「＋」で 8 色まで増やせる、位置つき。text3d_b と同じ)
auto group_gradient = FILTER_ITEM_GROUP(L"文字のグラデーション", false);
auto gradient_item = FILTER_ITEM_CHECK(kItemGradient, false);
FILTER_ITEM_COLOR_LIST<text3d::kMaxGradientStops> make_gradient_colors_item() {
    FILTER_ITEM_COLOR_LIST<text3d::kMaxGradientStops> item(L"グラデの色", FILTER_ITEM_COLOR_LIST_FLAG::USE_POSITION,
                                                           PIXEL_RGBA::FROM_CODE(0xffd040), PIXEL_RGBA::FROM_CODE(0xf05020),
                                                           PIXEL_RGBA::FROM_CODE(0x9030e0));
    item.value[0].position = 0;
    item.value[1].position = 5000;
    item.value[2].position = 10000;
    return item;
}
auto gradient_colors_item = make_gradient_colors_item();
auto gradient_angle_item = FILTER_ITEM_TRACK(L"グラデの角度", 0.0, -360.0, 360.0, 0.1);
auto gradient_range_item = FILTER_ITEM_SELECT(L"グラデの範囲", 0, gradient_range_list);
auto gradient_target_item = FILTER_ITEM_SELECT(L"グラデを当てる所", 0, gradient_target_list);
auto gradient_blend_item = FILTER_ITEM_SELECT(L"グラデの合わせ方", 0, gradient_blend_list);
auto gradient_hides = std::array{
    FILTER_ITEM_HIDE_RULE(L"グラデの色", kItemGradient, FILTER_ITEM_HIDE_RULE::OPERATOR::EQUAL, 0),
    FILTER_ITEM_HIDE_RULE(L"グラデの角度", kItemGradient, FILTER_ITEM_HIDE_RULE::OPERATOR::EQUAL, 0),
    FILTER_ITEM_HIDE_RULE(L"グラデの範囲", kItemGradient, FILTER_ITEM_HIDE_RULE::OPERATOR::EQUAL, 0),
    FILTER_ITEM_HIDE_RULE(L"グラデを当てる所", kItemGradient, FILTER_ITEM_HIDE_RULE::OPERATOR::EQUAL, 0),
    FILTER_ITEM_HIDE_RULE(L"グラデの合わせ方", kItemGradient, FILTER_ITEM_HIDE_RULE::OPERATOR::EQUAL, 0),
};

// 文字本体の発光。強さが 1 (100%) を超えるとブルームでにじむ
auto group_glow = FILTER_ITEM_GROUP(L"文字の発光", false);
auto glow_item = FILTER_ITEM_TRACK(L"文字の発光(%)", 0.0, 0.0, 1000.0, 0.1);
auto glow_mode_item = FILTER_ITEM_SELECT(kItemGlowMode, static_cast<int>(text3d::TextGlowColor::Surface), glow_mode_list);
auto glow_color_item = FILTER_ITEM_COLOR(L"発光の色", 0xff9e2e);
auto glow_color_hide = FILTER_ITEM_HIDE_RULE(L"発光の色", kItemGlowMode, FILTER_ITEM_HIDE_RULE::OPERATOR::EQUAL,
                                             static_cast<int>(text3d::TextGlowColor::Surface));

// シャイン: 文字の上を流れる光の帯。「流れる時間」が 0 なら「位置」で動かす (トラックバーに移動を付ける)。text3d_b と同じ
FILTER_ITEM_SELECT::ITEM shine_target_list[] = {
    {L"文字の前面とベベル", static_cast<int>(text3d::ShineTarget::TextFrontBevel)},
    {L"文字と縁取りの前面とベベル", static_cast<int>(text3d::ShineTarget::AllFrontBevel)},
    {L"すべての面", static_cast<int>(text3d::ShineTarget::Everything)},
    {nullptr, 0},
};
auto group_shine = FILTER_ITEM_GROUP(L"シャイン", false);
auto shine_strength_item = FILTER_ITEM_TRACK(L"シャイン::強さ(%)", 0.0, 0.0, 2000.0, 0.1, L"なし");
auto shine_position_item = FILTER_ITEM_TRACK(L"シャイン::位置(%)", 50.0, -50.0, 150.0, 0.01);
auto shine_duration_item = FILTER_ITEM_TRACK(L"シャイン::流れる時間(秒)", 0.0, 0.0, 100.0, 0.01, L"位置で指定");
auto shine_delay_item = FILTER_ITEM_TRACK(L"シャイン::開始(秒)", 0.0, 0.0, 1000.0, 0.01);
auto shine_interval_item = FILTER_ITEM_TRACK(L"シャイン::間隔(秒)", 0.0, 0.0, 100.0, 0.01, L"1回だけ");
auto shine_angle_item = FILTER_ITEM_TRACK(L"シャイン::角度", 30.0, -90.0, 90.0, 0.1);
auto shine_width_item = FILTER_ITEM_TRACK(L"シャイン::幅", 60.0, 0.0, 2000.0, 0.1);
auto shine_softness_item = FILTER_ITEM_TRACK(L"シャイン::ぼかし(%)", 60.0, 0.0, 100.0, 0.1);
auto shine_color_item = FILTER_ITEM_COLOR(L"シャイン::色", 0xffffff);
auto shine_target_item =
    FILTER_ITEM_SELECT(L"シャイン::当てる所", static_cast<int>(text3d::ShineTarget::TextFrontBevel), shine_target_list);

// 傷や模様 (core/include/text3d/surface_pattern.hpp)。2 つまで重ねられる。text3d_b と同じ。
//   凹凸 (ヘアライン・傷・梨地) は法線を傾けて質感の映り込みを乱す。柄 (縞・市松・水玉・六角) は質感の色を「色」に近づける
// 模様は「模様の数」で増やす (縁取りと同じ、12/10 ゆむさん)。種類に「なし」は置かない
constexpr wchar_t kItemPatternCount[] = L"模様の数";
FILTER_ITEM_SELECT::ITEM pattern_count_list[] = {
    {L"なし", 0}, {L"1つ", 1}, {L"2つ", 2}, {L"3つ", 3}, {L"4つ", 4}, {nullptr, 0},
};
static_assert(std::size(pattern_count_list) == text3d::kMaxSurfacePatterns + 2, "模様の最大数と合わせる");
FILTER_ITEM_SELECT::ITEM pattern_type_list[] = {
    {L"ヘアライン", static_cast<int>(text3d::PatternType::Hairline)},
    {L"傷", static_cast<int>(text3d::PatternType::Scratch)},  {L"梨地", static_cast<int>(text3d::PatternType::Satin)},
    {L"縞", static_cast<int>(text3d::PatternType::Stripe)},   {L"市松", static_cast<int>(text3d::PatternType::Checker)},
    {L"水玉", static_cast<int>(text3d::PatternType::Dot)},    {L"六角", static_cast<int>(text3d::PatternType::Hex)},
    {nullptr, 0},
};
static_assert(std::size(pattern_type_list) == text3d::kPatternTypeCount, "PatternType (なし以外) と合わせる");
FILTER_ITEM_SELECT::ITEM pattern_target_list[] = {
    {L"文字の前面", static_cast<int>(text3d::PatternTarget::TextFront)},
    {L"文字のベベル", static_cast<int>(text3d::PatternTarget::TextBevel)},
    {L"文字の側面", static_cast<int>(text3d::PatternTarget::TextSide)},
    {L"文字のすべての面", static_cast<int>(text3d::PatternTarget::TextAll)},
    {L"縁取り1", static_cast<int>(text3d::PatternTarget::Border1)},
    {L"縁取り2", static_cast<int>(text3d::PatternTarget::Border2)},
    {L"縁取り3", static_cast<int>(text3d::PatternTarget::Border3)},
    {L"縁取り4", static_cast<int>(text3d::PatternTarget::Border4)},
    {L"すべての縁取り", static_cast<int>(text3d::PatternTarget::BordersAll)},
    {L"文字と縁取りのすべて", static_cast<int>(text3d::PatternTarget::Everything)},
    {nullptr, 0},
};
static_assert(std::size(pattern_target_list) == static_cast<std::size_t>(text3d::PatternTarget::Count) + 1,
              "PatternTarget と合わせる");
auto group_pattern = FILTER_ITEM_GROUP(L"模様", false);
auto pattern_count_item = FILTER_ITEM_SELECT(kItemPatternCount, 0, pattern_count_list);
// 模様 1 つ分。設定名は「模様N::種類」の形。「模様の数」より後ろはグループと項目を隠す
struct PatternItems {
    std::wstring prefix;
    std::array<std::wstring, 6> names;
    FILTER_ITEM_GROUP group;
    FILTER_ITEM_SELECT type;
    FILTER_ITEM_SELECT target;
    FILTER_ITEM_TRACK strength;
    FILTER_ITEM_TRACK scale;
    FILTER_ITEM_TRACK angle;
    FILTER_ITEM_COLOR color;
    FILTER_ITEM_HIDE_RULE hide_group;
    std::array<FILTER_ITEM_HIDE_RULE, 6> hide_items;  // 「模様の数」より後ろなら隠す
    FILTER_ITEM_HIDE_RULE hide_color;  // 色は柄 (縞〜六角) のときだけ見せる
    PatternItems(int n, text3d::PatternType default_type)
        : prefix(L"模様" + std::to_wstring(n)),
          names{prefix + L"::種類", prefix + L"::当てる所", prefix + L"::強さ(%)", prefix + L"::大きさ(px)",
                prefix + L"::角度", prefix + L"::色"},
          group(prefix.c_str(), false),
          type(names[0].c_str(), static_cast<int>(default_type), pattern_type_list),
          target(names[1].c_str(), 0, pattern_target_list),
          strength(names[2].c_str(), 50.0, 0.0, 100.0, 0.1),
          scale(names[3].c_str(), 8.0, 0.1, 500.0, 0.1),
          angle(names[4].c_str(), 0.0, -360.0, 360.0, 0.01),
          color(names[5].c_str(), 0x202020),
          hide_group(prefix.c_str(), kItemPatternCount, FILTER_ITEM_HIDE_RULE::OPERATOR::LESS, n),
          hide_items{hide(n, 0), hide(n, 1), hide(n, 2), hide(n, 3), hide(n, 4), hide(n, 5)},
          hide_color(names[5].c_str(), names[0].c_str(), FILTER_ITEM_HIDE_RULE::OPERATOR::LESS,
                     static_cast<int>(text3d::PatternType::Stripe)) {}
    PatternItems(const PatternItems&) = delete;
    PatternItems& operator=(const PatternItems&) = delete;

private:
    FILTER_ITEM_HIDE_RULE hide(int n, int i) const {
        return FILTER_ITEM_HIDE_RULE(names[static_cast<std::size_t>(i)].c_str(), kItemPatternCount,
                                     FILTER_ITEM_HIDE_RULE::OPERATOR::LESS, n);
    }
};
PatternItems pattern_items[text3d::kMaxSurfacePatterns] = {
    {1, text3d::PatternType::Hairline}, {2, text3d::PatternType::Satin},
    {3, text3d::PatternType::Stripe},   {4, text3d::PatternType::Dot},
};
static_assert(text3d::kMaxSurfacePatterns == 4, "pattern_items と pattern_count_list の数を合わせる");

// 文字アニメ (文字ごとの登場・退場。core/include/text3d/text_animator.hpp)。3Dtext (text3d_b) と同じ項目・既定値。
// オフのときは中の項目を隠す
FILTER_ITEM_SELECT::ITEM anim_unit_list[] = {
    {L"文字", static_cast<int>(text3d::AnimUnit::Characters)},
    {L"文字 (空白を除く)", static_cast<int>(text3d::AnimUnit::CharactersExcludingSpaces)},
    {L"単語", static_cast<int>(text3d::AnimUnit::Words)},
    {L"行", static_cast<int>(text3d::AnimUnit::Lines)},
    {L"全体", static_cast<int>(text3d::AnimUnit::Whole)},
    {nullptr, 0},
};
FILTER_ITEM_SELECT::ITEM anim_order_list[] = {
    {L"先頭から", static_cast<int>(text3d::AnimOrder::Forward)},  {L"末尾から", static_cast<int>(text3d::AnimOrder::Reverse)},
    {L"ランダム", static_cast<int>(text3d::AnimOrder::Random)},    {L"中央から", static_cast<int>(text3d::AnimOrder::CenterOut)},
    {L"外側から", static_cast<int>(text3d::AnimOrder::OutsideIn)}, {nullptr, 0},
};
FILTER_ITEM_SELECT::ITEM anim_easing_list[] = {
    {L"時間制御", static_cast<int>(text3d::Easing::Custom)},
    {L"直線", static_cast<int>(text3d::Easing::Linear)},
    {L"加速", static_cast<int>(text3d::Easing::EaseIn)},
    {L"減速", static_cast<int>(text3d::Easing::EaseOut)},
    {L"加速→減速", static_cast<int>(text3d::Easing::EaseInOut)},
    {L"行き過ぎて戻る", static_cast<int>(text3d::Easing::BackOut)},
    {L"ばね", static_cast<int>(text3d::Easing::ElasticOut)},
    {L"バウンド", static_cast<int>(text3d::Easing::BounceOut)},
    {nullptr, 0},
};
constexpr wchar_t kItemAnimEnable[] = L"文字アニメを使う";
auto group_anim = FILTER_ITEM_GROUP(L"文字アニメ", false);
auto anim_enable_item = FILTER_ITEM_CHECK(kItemAnimEnable, false);
// 時間: 正なら登場 (始まりから)、負なら退場 (終わりに向かって)、0 なら動かさない (FlowType と同じ考え方)。
// 中間点で区間ごとに正・負を変えれば、1 つのオブジェクトで登場と退場ができる
auto anim_duration_item = FILTER_ITEM_TRACK(L"文字アニメ::時間(秒)", 1.0, -100.0, 100.0, 0.01, L"なし");
auto anim_timing_item = FILTER_ITEM_TRACK(L"文字アニメ::タイミング(秒)", 0.0, -100.0, 100.0, 0.01);
auto anim_unit_item = FILTER_ITEM_SELECT(L"文字アニメ::単位", static_cast<int>(text3d::AnimUnit::CharactersExcludingSpaces),
                                         anim_unit_list);
auto anim_order_item = FILTER_ITEM_SELECT(L"文字アニメ::順番", static_cast<int>(text3d::AnimOrder::Forward), anim_order_list);
auto anim_overlap_item = FILTER_ITEM_TRACK(L"文字アニメ::重なり(%)", 60.0, 0.0, 100.0, 0.1);
auto anim_easing_item = FILTER_ITEM_SELECT(L"文字アニメ::カーブ", static_cast<int>(text3d::Easing::Custom), anim_easing_list);
// カーブが「時間制御」のとき、このトラックバーに付けた移動 (0 → 1) の形がカーブになる。移動なしなら直線
auto anim_curve_item = FILTER_ITEM_TRACK(kItemAnimCurve, 0.0, 0.0, 1.0, 0.001);
auto anim_seed_item = FILTER_ITEM_TRACK(L"文字アニメ::乱数", 1.0, 1.0, 10000.0, 1.0);
auto anim_x_item = FILTER_ITEM_TRACK(L"文字アニメ::X", 0.0, -10000.0, 10000.0, 0.1);
auto anim_y_item = FILTER_ITEM_TRACK(L"文字アニメ::Y", 0.0, -10000.0, 10000.0, 0.1);
auto anim_z_item = FILTER_ITEM_TRACK(L"文字アニメ::Z", -300.0, -10000.0, 10000.0, 0.1);
auto anim_rx_item = FILTER_ITEM_TRACK(L"文字アニメ::X軸回転", 0.0, -3600.0, 3600.0, 0.01);
auto anim_ry_item = FILTER_ITEM_TRACK(L"文字アニメ::Y軸回転", 90.0, -3600.0, 3600.0, 0.01);
auto anim_rz_item = FILTER_ITEM_TRACK(L"文字アニメ::Z軸回転", 0.0, -3600.0, 3600.0, 0.01);
auto anim_scale_item = FILTER_ITEM_TRACK(L"文字アニメ::拡大率(%)", 0.0, 0.0, 1000.0, 0.1);
auto anim_opacity_item = FILTER_ITEM_TRACK(L"文字アニメ::不透明度(%)", 100.0, 0.0, 100.0, 0.1);
// 回転・拡大の中心を、文字の中心からずらす量 (px)
auto anim_pivot_x_item = FILTER_ITEM_TRACK(L"文字アニメ::中心X", 0.0, -10000.0, 10000.0, 0.1);
auto anim_pivot_y_item = FILTER_ITEM_TRACK(L"文字アニメ::中心Y", 0.0, -10000.0, 10000.0, 0.1);
auto anim_pivot_z_item = FILTER_ITEM_TRACK(L"文字アニメ::中心Z", 0.0, -10000.0, 10000.0, 0.1);
#define SCENE3D_ANIM_HIDE(NAME) FILTER_ITEM_HIDE_RULE(NAME, kItemAnimEnable, FILTER_ITEM_HIDE_RULE::OPERATOR::EQUAL, 0)
FILTER_ITEM_HIDE_RULE anim_hides[] = {
    SCENE3D_ANIM_HIDE(L"文字アニメ::時間(秒)"),   SCENE3D_ANIM_HIDE(L"文字アニメ::タイミング(秒)"),
    SCENE3D_ANIM_HIDE(L"文字アニメ::単位"),       SCENE3D_ANIM_HIDE(L"文字アニメ::順番"),
    SCENE3D_ANIM_HIDE(L"文字アニメ::重なり(%)"),  SCENE3D_ANIM_HIDE(L"文字アニメ::カーブ"),
    SCENE3D_ANIM_HIDE(kItemAnimCurve),            SCENE3D_ANIM_HIDE(L"文字アニメ::乱数"),
    SCENE3D_ANIM_HIDE(L"文字アニメ::X"),          SCENE3D_ANIM_HIDE(L"文字アニメ::Y"),
    SCENE3D_ANIM_HIDE(L"文字アニメ::Z"),          SCENE3D_ANIM_HIDE(L"文字アニメ::X軸回転"),
    SCENE3D_ANIM_HIDE(L"文字アニメ::Y軸回転"),    SCENE3D_ANIM_HIDE(L"文字アニメ::Z軸回転"),
    SCENE3D_ANIM_HIDE(L"文字アニメ::拡大率(%)"),  SCENE3D_ANIM_HIDE(L"文字アニメ::不透明度(%)"),
    SCENE3D_ANIM_HIDE(L"文字アニメ::中心X"),      SCENE3D_ANIM_HIDE(L"文字アニメ::中心Y"),
    SCENE3D_ANIM_HIDE(L"文字アニメ::中心Z"),
};
#undef SCENE3D_ANIM_HIDE
// 時間制御のトラックバーは「カーブ」が時間制御のときだけ見せる (同じ項目に 2 つ目の条件。どちらかで隠れる)
auto anim_curve_hide = FILTER_ITEM_HIDE_RULE(kItemAnimCurve, L"文字アニメ::カーブ", FILTER_ITEM_HIDE_RULE::OPERATOR::NOT_EQUAL,
                                             static_cast<int>(text3d::Easing::Custom));

auto group_border = FILTER_ITEM_GROUP(L"縁取り");
auto border_count_item = FILTER_ITEM_SELECT(kItemBorderCount, 0, border_count_list);
auto border_join_item = FILTER_ITEM_SELECT(L"縁取りの角", static_cast<int>(BorderJoin::Round), border_join_list);

// 縁取り 1 本分。設定名は「縁取りN::太さ」の形 (画面には「太さ」と出る)。
// 本体の設定項目は数を増やせないので、最大 4 本を用意して「縁取りの数」より後ろを隠す (3Dtext と同じ)
struct BorderItems {
    static constexpr int kItems = 17;
    static constexpr int kBasicItems = 8;  // 1〜8 本目にある項目の数 (残りは 1〜4 本目だけ)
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
    // グラデーション (縁取り 1〜4 だけ): 「色」→「グラデの色」。発光もこの色になる
    FILTER_ITEM_CHECK gradient;
    FILTER_ITEM_COLOR gradient_color;
    FILTER_ITEM_TRACK gradient_angle;
    // 厚みの分割 (縁取り 1〜4 だけ、12/10 ゆむさん): 側面に等間隔の溝。深さ 100% で底まで切り、底に別の質感を見せる
    FILTER_ITEM_TRACK splits;
    FILTER_ITEM_TRACK split_width;
    FILTER_ITEM_TRACK split_depth;
    FILTER_ITEM_SELECT split_material;
    FILTER_ITEM_COLOR split_color;
    // 底まで切ったとき、底の面を外へ出す (+)・内へ下げる (-) 量 (px)。0 以外は形を作り直す (12/10 ゆむさん: 段差)
    FILTER_ITEM_TRACK split_height;
    FILTER_ITEM_HIDE_RULE hide_group;
    // 項目も 1 つずつ隠す (グループを隠しても中の項目が残ったため。3Dtext 12/07)
    std::array<FILTER_ITEM_HIDE_RULE, kItems> hide_items;
    // グラデーションがオフなら色・角度を隠す (縁取りの数の条件と 2 つ付く。どちらかで隠れる想定)
    std::array<FILTER_ITEM_HIDE_RULE, 2> hide_gradient;
    // 底の色は「1つ内側と同じ」なら隠す
    FILTER_ITEM_HIDE_RULE hide_split_color;
    // グラデーション・厚みの分割は効果の数 (kEffectBorderLayers) まで
    bool has_effects() const { return number <= text3d::kEffectBorderLayers; }
    int number;

    BorderItems(int n, double default_width, MaterialPreset default_material, int default_color)
        : prefix(L"縁取り" + std::to_wstring(n)),
          names{prefix + L"::太さ",   prefix + L"::奥ずらし", prefix + L"::厚み", prefix + L"::ベベル",
                prefix + L"::ベベルの形", prefix + L"::質感", prefix + L"::色",   prefix + L"::発光(%)",
                prefix + L"::グラデーション", prefix + L"::グラデの色", prefix + L"::グラデの角度",
                prefix + L"::厚みの分割数", prefix + L"::分割の幅", prefix + L"::分割の深さ(%)",
                prefix + L"::分割の底の質感", prefix + L"::分割の底の色", prefix + L"::分割の底の高さ"},
          group(prefix.c_str()),
          width(names[0].c_str(), default_width, 0.0, 200.0, 0.1),
          step_back(names[1].c_str(), 2.0, 0.0, 500.0, 0.1),
          thickness(names[2].c_str(), 0.0, 0.0, 2000.0, 0.1, L"文字と同じ"),
          bevel(names[3].c_str(), 2.0, 0.0, 100.0, 0.1, L"なし"),
          bevel_profile(names[4].c_str(), 0, bevel_profile_list),
          material(names[5].c_str(), static_cast<int>(default_material), material_list),
          color(names[6].c_str(), default_color),
          glow(names[7].c_str(), 0.0, 0.0, 1000.0, 0.1),
          gradient(names[8].c_str(), false),
          gradient_color(names[9].c_str(), 0x4080ff),
          gradient_angle(names[10].c_str(), 0.0, -360.0, 360.0, 0.1),
          splits(names[11].c_str(), 0.0, 0.0, static_cast<double>(text3d::kMaxSideGrooves), 1.0, L"なし"),
          split_width(names[12].c_str(), 4.0, 0.0, 200.0, 0.1),
          split_depth(names[13].c_str(), 50.0, 0.0, 100.0, 0.1),
          split_material(names[14].c_str(), -1, split_material_list),
          split_color(names[15].c_str(), 0xffffff),
          split_height(names[16].c_str(), 0.0, -static_cast<double>(kMaxSplitHeight), static_cast<double>(kMaxSplitHeight), 0.1),
          hide_group(prefix.c_str(), kItemBorderCount, FILTER_ITEM_HIDE_RULE::OPERATOR::LESS, n),
          hide_items{hide(n, 0), hide(n, 1), hide(n, 2), hide(n, 3), hide(n, 4), hide(n, 5),
                     hide(n, 6), hide(n, 7), hide(n, 8), hide(n, 9), hide(n, 10), hide(n, 11),
                     hide(n, 12), hide(n, 13), hide(n, 14), hide(n, 15), hide(n, 16)},
          hide_gradient{FILTER_ITEM_HIDE_RULE(names[9].c_str(), names[8].c_str(), FILTER_ITEM_HIDE_RULE::OPERATOR::EQUAL, 0),
                        FILTER_ITEM_HIDE_RULE(names[10].c_str(), names[8].c_str(), FILTER_ITEM_HIDE_RULE::OPERATOR::EQUAL, 0)},
          hide_split_color(names[15].c_str(), names[14].c_str(), FILTER_ITEM_HIDE_RULE::OPERATOR::LESS, 0),
          number(n) {}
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
    {3, 6.0, MaterialPreset::ColorMetal, 0x5ee873},   {4, 6.0, MaterialPreset::BlackPlastic, 0xffffff},
    {5, 6.0, MaterialPreset::Silver, 0xffffff},       {6, 6.0, MaterialPreset::BlackPlastic, 0xffffff},
    {7, 6.0, MaterialPreset::Gold, 0xffffff},         {8, 6.0, MaterialPreset::BlackPlastic, 0xffffff},
};
static_assert(text3d::kMaxBorderLayers == 8, "border_items と border_count_list の数を合わせる");

// 配置: 3D の中での文字の位置と向き (本体の「標準描画」の X/Y/回転は描いた画像に掛かる)
auto group_place = FILTER_ITEM_GROUP(L"文字の配置");
auto pos_x_item = FILTER_ITEM_TRACK(kItemTextX, 0.0, -100000.0, 100000.0, 0.1);
auto pos_y_item = FILTER_ITEM_TRACK(kItemTextY, 0.0, -100000.0, 100000.0, 0.1);
auto pos_z_item = FILTER_ITEM_TRACK(kItemTextZ, 0.0, -100000.0, 100000.0, 0.1);
auto rot_x_item = FILTER_ITEM_TRACK(kItemTextRotX, 0.0, -3600.0, 3600.0, 0.01);
auto rot_y_item = FILTER_ITEM_TRACK(kItemTextRotY, 0.0, -3600.0, 3600.0, 0.01);
auto rot_z_item = FILTER_ITEM_TRACK(kItemTextRotZ, 0.0, -3600.0, 3600.0, 0.01);
auto scale_item = FILTER_ITEM_TRACK(kItemTextScale, 100.0, 0.0, 10000.0, 0.01);
auto group_end = FILTER_ITEM_GROUP(L"");

// 0xRRGGBB → リニア
Vec3 color_to_linear(int code) {
    return text3d::srgb_to_linear(Vec3{static_cast<float>((code >> 16) & 0xff) / 255.0f,
                                       static_cast<float>((code >> 8) & 0xff) / 255.0f,
                                       static_cast<float>(code & 0xff) / 255.0f});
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

namespace {
//---------------------------------------------------------------------
//	項目の表 (エディタで設定する項目)。append_text_items で一度だけ作る
//---------------------------------------------------------------------
using GradientColorsItem = FILTER_ITEM_COLOR_LIST<text3d::kMaxGradientStops>;
// どの項目の構造体も先頭が type・name の並び (filter2.h)
struct ItemHead {
    LPCWSTR type;
    LPCWSTR name;
};
struct HideRule {
    std::size_t target = 0;
    int condition = -1;  // 条件の項目の番号。-1 = いつも隠す
    FILTER_ITEM_HIDE_RULE::OPERATOR op = FILTER_ITEM_HIDE_RULE::OPERATOR::EQUAL;
    int value = 0;
};
std::vector<TextItemInfo> g_infos;
std::vector<void*> g_item_ptrs;  // g_infos と同じ並び
std::unordered_map<const void*, std::size_t> g_item_index;
std::vector<HideRule> g_hide_rules;

ItemKind kind_of(const wchar_t* type) {
    if (!type) return ItemKind::Other;
    if (std::wcscmp(type, L"track2") == 0 || std::wcscmp(type, L"track") == 0) return ItemKind::Track;
    if (std::wcscmp(type, L"check") == 0) return ItemKind::Check;
    if (std::wcscmp(type, L"select") == 0) return ItemKind::Select;
    if (std::wcscmp(type, L"color") == 0) return ItemKind::Color;
    if (std::wcscmp(type, L"colorlist") == 0) return ItemKind::ColorList;
    if (std::wcscmp(type, L"text") == 0) return ItemKind::Text;
    if (std::wcscmp(type, L"font") == 0) return ItemKind::Font;
    if (std::wcscmp(type, L"group") == 0) return ItemKind::Group;
    return ItemKind::Other;
}

// 項目の今の値 (フィルタの呼び出しの中で読む)
ItemValue live_value(ItemKind kind, const void* p) {
    ItemValue v;
    switch (kind) {
        case ItemKind::Track: v.num = static_cast<const FILTER_ITEM_TRACK*>(p)->value; break;
        case ItemKind::Check: v.num = static_cast<const FILTER_ITEM_CHECK*>(p)->value ? 1.0 : 0.0; break;
        case ItemKind::Select: v.num = static_cast<const FILTER_ITEM_SELECT*>(p)->value; break;
        case ItemKind::Color: v.num = static_cast<const FILTER_ITEM_COLOR*>(p)->value.code & 0xffffff; break;
        case ItemKind::Text: {
            const LPCWSTR t = static_cast<const FILTER_ITEM_TEXT*>(p)->value;
            v.str = t ? t : L"";
            break;
        }
        case ItemKind::Font: {
            const LPCWSTR t = static_cast<const FILTER_ITEM_FONT*>(p)->value;
            v.str = t ? t : L"";
            break;
        }
        case ItemKind::ColorList: {
            const auto* list = static_cast<const GradientColorsItem*>(p);
            for (int i = 0; i < std::clamp(list->num, 0, text3d::kMaxGradientStops); ++i) {
                const PIXEL_RGBA& c = list->value[i].color;
                v.stops.push_back({(c.r << 16) | (c.g << 8) | c.b, static_cast<int>(list->value[i].position)});
            }
            break;
        }
        default: break;
    }
    return v;
}

// 「縁取り1::幅(px)」→ 名前「幅」・単位「px」
void split_label(const std::wstring& name, std::string& label, std::string& unit) {
    std::wstring l = name;
    if (const std::size_t sep = l.rfind(L"::"); sep != std::wstring::npos) l = l.substr(sep + 2);
    if (!l.empty() && l.back() == L')') {
        if (const std::size_t open = l.rfind(L'('); open != std::wstring::npos) {
            const std::wstring u = l.substr(open + 1, l.size() - open - 2);
            if (u == L"%" || u == L"px" || u == L"秒") {
                unit = to_utf8(u);
                l = l.substr(0, open);
            }
        }
    }
    label = to_utf8(l);
    if (unit.empty() && (l.find(L"回転") != std::wstring::npos || l.find(L"角度") != std::wstring::npos)) unit = "°";
}

void build_item_table(const std::vector<void*>& items, std::size_t first, const std::vector<void*>& rules,
                      std::size_t first_rule) {
    g_infos.clear();
    g_item_ptrs.clear();
    g_item_index.clear();
    g_hide_rules.clear();
    bool in_anim = false;
    for (std::size_t i = first; i < items.size(); ++i) {
        const auto* head = static_cast<const ItemHead*>(items[i]);
        TextItemInfo info;
        info.name = head->name;
        info.kind = kind_of(head->type);
        if (info.kind == ItemKind::Group) {
            in_anim = info.name && std::wcscmp(info.name, L"文字アニメ") == 0;
            info.group_open = static_cast<const FILTER_ITEM_GROUP*>(items[i])->default_visible;
            info.label = to_utf8(info.name ? info.name : L"");
        } else if (info.name) {
            split_label(info.name, info.label, info.unit);
        }
        info.anim = in_anim;
        if (info.kind == ItemKind::Track) {
            const auto* t = static_cast<const FILTER_ITEM_TRACK*>(items[i]);
            info.lo = t->s;
            info.hi = t->e;
            info.step = t->step;
            if (t->zero_display) info.zero_display = to_utf8(t->zero_display);
        } else if (info.kind == ItemKind::Select) {
            info.choices = choices(static_cast<const FILTER_ITEM_SELECT*>(items[i])->list);
        }
        info.initial = live_value(info.kind, items[i]);  // 呼ばれるのは本体が値を入れる前 = 初めの値
        g_item_index[items[i]] = g_infos.size();
        g_item_ptrs.push_back(items[i]);
        g_infos.push_back(std::move(info));
    }
    const auto index_of = [](const wchar_t* name) -> int {
        if (!name) return -1;
        for (std::size_t i = 0; i < g_infos.size(); ++i) {
            if (g_infos[i].name && std::wcscmp(g_infos[i].name, name) == 0) return static_cast<int>(i);
        }
        return -2;  // 見つからない (文字の項目以外を条件にしている)
    };
    for (std::size_t i = first_rule; i < rules.size(); ++i) {
        const auto* r = static_cast<const FILTER_ITEM_HIDE_RULE*>(rules[i]);
        const int target = index_of(r->name);
        const int cond = index_of(r->condition_name);
        if (target < 0 || cond == -2) continue;
        g_hide_rules.push_back({static_cast<std::size_t>(target), cond, r->condition_operator, r->condition_value});
    }
}

// 項目の値の読み方 (build_look に渡す)。LiveValues = 今の項目、SnapshotValues = 写し
struct LiveValues {
    double val(const FILTER_ITEM_TRACK& i) const { return i.value; }
    bool val(const FILTER_ITEM_CHECK& i) const { return i.value; }
    int val(const FILTER_ITEM_SELECT& i) const { return i.value; }
    int color(const FILTER_ITEM_COLOR& i) const { return i.value.code & 0xffffff; }
    const wchar_t* str(const FILTER_ITEM_TEXT& i) const { return i.value ? i.value : L""; }
    const wchar_t* str(const FILTER_ITEM_FONT& i) const { return i.value ? i.value : L""; }
    std::vector<GradientStopValue> stops(const GradientColorsItem& i) const {
        return live_value(ItemKind::ColorList, &i).stops;
    }
};
struct SnapshotValues {
    const TextItemValues& values;
    const ItemValue* find(const void* item) const {
        const auto it = g_item_index.find(item);
        if (it == g_item_index.end() || it->second >= values.values.size()) return nullptr;
        return &values.values[it->second];
    }
    // 写しに無ければ初めの値 (表は append_text_items で作ってあるので、ふつうは無いことはない)
    const ItemValue& get(const void* item) const {
        if (const ItemValue* v = find(item)) return *v;
        static const ItemValue none;
        const auto it = g_item_index.find(item);
        return it != g_item_index.end() ? g_infos[it->second].initial : none;
    }
    double val(const FILTER_ITEM_TRACK& i) const { return get(&i).num; }
    bool val(const FILTER_ITEM_CHECK& i) const { return get(&i).num != 0.0; }
    int val(const FILTER_ITEM_SELECT& i) const { return static_cast<int>(std::lround(get(&i).num)); }
    int color(const FILTER_ITEM_COLOR& i) const { return static_cast<int>(std::lround(get(&i).num)); }
    const wchar_t* str(const FILTER_ITEM_TEXT& i) const { return get(&i).str.c_str(); }
    const wchar_t* str(const FILTER_ITEM_FONT& i) const { return get(&i).str.c_str(); }
    std::vector<GradientStopValue> stops(const GradientColorsItem& i) const { return get(&i).stops; }
};
}  // namespace

void append_text_items(std::vector<void*>& items, std::vector<void*>& hide_rules) {
    const std::size_t first_item = items.size();
    const std::size_t first_rule = hide_rules.size();
    items.push_back(&text_enabled_item);
    hide_rules.push_back(&text_enabled_hide);
    const std::size_t first = items.size();
    items.insert(items.end(), {&text_item, &font_item, &size_item, &letter_spacing_item, &line_spacing_item, &align_item});
    items.insert(items.end(), {&group_shape, &depth_item, &bevel_profile_item, &bevel_sides_item, &bevel_width_item,
                               &bevel_depth_item, &bevel_segments_item, &bevel_notch_item, &bevel_quality_item});
    hide_rules.push_back(&bevel_segments_hide);
    items.insert(items.end(), {&group_material, &material_item, &material_color_item, &roughness_item});
    hide_rules.push_back(&material_color_hide);
    items.insert(items.end(), {&group_gradient, &gradient_item, &gradient_colors_item, &gradient_angle_item,
                               &gradient_range_item, &gradient_target_item, &gradient_blend_item});
    for (FILTER_ITEM_HIDE_RULE& h : gradient_hides) hide_rules.push_back(&h);
    items.insert(items.end(), {&group_glow, &glow_item, &glow_mode_item, &glow_color_item});
    hide_rules.push_back(&glow_color_hide);
    items.insert(items.end(), {&group_shine, &shine_strength_item, &shine_position_item, &shine_duration_item,
                               &shine_delay_item, &shine_interval_item, &shine_angle_item, &shine_width_item,
                               &shine_softness_item, &shine_color_item, &shine_target_item});
    items.insert(items.end(), {&group_pattern, &pattern_count_item});
    for (PatternItems& p : pattern_items) {
        items.insert(items.end(), {&p.group, &p.type, &p.target, &p.strength, &p.scale, &p.angle, &p.color});
        hide_rules.push_back(&p.hide_group);
        for (FILTER_ITEM_HIDE_RULE& h : p.hide_items) hide_rules.push_back(&h);
        hide_rules.push_back(&p.hide_color);
    }
    items.insert(items.end(), {&group_border, &border_count_item, &border_join_item});
    for (BorderItems& b : border_items) {
        items.insert(items.end(), {&b.group, &b.width, &b.step_back, &b.thickness, &b.bevel, &b.bevel_profile,
                                   &b.material, &b.color, &b.glow});
        hide_rules.push_back(&b.hide_group);
        for (int i = 0; i < BorderItems::kBasicItems; ++i) hide_rules.push_back(&b.hide_items[static_cast<std::size_t>(i)]);
        if (b.has_effects()) {
            items.insert(items.end(), {&b.gradient, &b.gradient_color, &b.gradient_angle, &b.splits, &b.split_width,
                                       &b.split_depth, &b.split_height, &b.split_material, &b.split_color});
            for (int i = BorderItems::kBasicItems; i < BorderItems::kItems; ++i) {
                hide_rules.push_back(&b.hide_items[static_cast<std::size_t>(i)]);
            }
            for (FILTER_ITEM_HIDE_RULE& h : b.hide_gradient) hide_rules.push_back(&h);
            hide_rules.push_back(&b.hide_split_color);
        }
    }
    items.insert(items.end(), {&group_anim, &anim_enable_item, &anim_duration_item, &anim_timing_item, &anim_unit_item,
                               &anim_order_item, &anim_overlap_item, &anim_easing_item, &anim_curve_item, &anim_seed_item,
                               &anim_x_item, &anim_y_item, &anim_z_item, &anim_rx_item, &anim_ry_item, &anim_rz_item,
                               &anim_scale_item, &anim_opacity_item, &anim_pivot_x_item, &anim_pivot_y_item,
                               &anim_pivot_z_item});
    for (FILTER_ITEM_HIDE_RULE& h : anim_hides) hide_rules.push_back(&h);
    hide_rules.push_back(&anim_curve_hide);
    items.insert(items.end(), {&group_place, &pos_x_item, &pos_y_item, &pos_z_item, &rot_x_item, &rot_y_item,
                               &rot_z_item, &scale_item, &group_end});
    // 3Dテキストがオフなら、文字の項目とグループをすべて隠す。どの項目の構造体も先頭が type・name の並び (filter2.h)。
    // 同じ項目に別の条件 (縁取りの数など) もあるときは、どれか 1 つに当てはまれば隠れる想定 (仮定)
    struct ItemHead {
        LPCWSTR type;
        LPCWSTR name;
    };
    text_off_hides.clear();
    for (std::size_t i = first; i < items.size(); ++i) {
        const LPCWSTR name = static_cast<const ItemHead*>(items[i])->name;
        if (!name || !*name) continue;  // グループの終わり (名前なし)
        text_off_hides.emplace_back(name, kItemTextEnabled, FILTER_ITEM_HIDE_RULE::OPERATOR::EQUAL, 0);
    }
    for (FILTER_ITEM_HIDE_RULE& h : text_off_hides) hide_rules.push_back(&h);
    build_item_table(items, first_item, hide_rules, first_rule);
}

double anim_curve_value() { return anim_curve_item.value; }

namespace {

// 質感の項目の値 → プリセット (「なし」なら白 (非金属))
MaterialPreset material_of(int value, MaterialPreset fallback) {
    return value == kNoMaterialValue ? kUnassignedLook : enum_of(value, text3d::kMaterialPresetCount, fallback);
}
// 逆。「なし」と「白 (非金属)」は同じ質感なので、「なし」にする
int material_value(MaterialPreset preset) { return preset == kUnassignedLook ? kNoMaterialValue : static_cast<int>(preset); }

// 0xRRGGBB (リニアの色から)
int color_code(Vec3 linear) {
    const auto byte = [](float v) { return static_cast<int>(std::lround(std::clamp(text3d::linear_to_srgb(v), 0.0f, 1.0f) * 255.0f)); };
    return (byte(linear.x) << 16) | (byte(linear.y) << 8) | byte(linear.z);
}

std::vector<GradientStopValue> stop_values(const TextGradientLook& g) {
    std::vector<GradientStopValue> out;
    for (int i = 0; i < std::clamp(g.count, 0, text3d::kMaxGradientStops); ++i) {
        const text3d::GradientStop& st = g.stops[static_cast<std::size_t>(i)];
        out.push_back({color_code(st.color), static_cast<int>(std::lround(std::clamp(st.position, 0.0f, 1.0f) * 10000.0f))});
    }
    return out;
}

//---------------------------------------------------------------------
//	項目と見た目 (TextLook) の対応
//---------------------------------------------------------------------
// どの項目が見た目のどの値かは、この関数 1 つにだけ書く。io を替えて、項目 → 見た目 (ReadItems)・見た目 → 項目 (WriteItems)・
// キーの行き先 (KeyNames) の 3 つに使う。文字アニメ (ダイアログの文字だけの項目) は、項目 → 見た目だけなので build_look に書く。
// 項目を足すときは、ここにも 1 行足す (足し忘れは、見た目のテストの text_items_check が見つける)
//   text: 文字、number: 数値、percent: % の項目 (値は割合。lowest より下は lowest にする)、whole: 整数、flag: オンとオフ、color: 色、
//   choice: 番号が enum と同じ選択、convert: 番号の付け方が違う選択 (項目 → 値、値 → 項目 の順)、stops: グラデーションの色
template <class IO, class Look>
void link_look(IO& io, Look& look) {
    io.text(text_item, look.text.string, "text.string");
    io.text(font_item, look.text.font);
    io.number(size_item, look.text.size, "text.size");
    io.number(letter_spacing_item, look.text.letter_spacing, "text.letter_spacing");
    io.number(line_spacing_item, look.text.line_spacing, "text.line_spacing");
    io.choice(align_item, look.text.align, 3, Align::Center);

    io.number(depth_item, look.text.depth, "text.depth");
    io.convert(bevel_profile_item, look.bevel.profile, profile_of, bevel_profile_dialog_value);
    io.convert(
        bevel_sides_item, look.bevel.sides,
        [](int v) { return v == static_cast<int>(BevelSides::Both) ? BevelSides::Both : BevelSides::Front; },
        [](BevelSides s) { return static_cast<int>(s == BevelSides::Both ? BevelSides::Both : BevelSides::Front); });
    io.number(bevel_width_item, look.bevel.width, "bevel.width");
    io.number(bevel_depth_item, look.bevel.depth, "bevel.depth");
    io.whole(bevel_segments_item, look.bevel.segments);
    io.choice(bevel_quality_item, look.bevel.quality, static_cast<int>(BevelQuality::Count), BevelQuality::Highest);
    io.choice(bevel_notch_item, look.bevel.notch, static_cast<int>(text3d::BevelNotch::Count), text3d::BevelNotch::Round);

    // 前面・ベベル・側面で 1 つの項目なので、2 つに同じ値を入れる
    const auto material = [](MaterialPreset fallback) { return [fallback](int v) { return material_of(v, fallback); }; };
    io.convert(material_item, look.side_material, material(MaterialPreset::Gold), material_value);
    io.convert(material_item, look.face_material, material(MaterialPreset::Gold), material_value);
    io.percent(roughness_item, look.roughness_scale, "look.roughness");
    io.color(material_color_item, look.color, "look.color");

    io.flag(gradient_item, look.gradient.enabled);
    io.stops(gradient_colors_item, look.gradient);
    io.number(gradient_angle_item, look.gradient.angle, "look.gradient.angle");
    io.choice(gradient_range_item, look.gradient.range, 2, text3d::GradientRange::Whole);
    io.choice(gradient_target_item, look.gradient.target, static_cast<int>(text3d::GradientTarget::Count),
              text3d::GradientTarget::TextFrontBevel);
    io.choice(gradient_blend_item, look.gradient.blend, 2, text3d::GradientBlend::Replace);

    io.percent(glow_item, look.glow.strength, "look.glow.strength", 0.0);
    io.choice(glow_mode_item, look.glow.mode, 2, text3d::TextGlowColor::Surface);
    io.color(glow_color_item, look.glow.color, "look.glow.color");

    io.percent(shine_strength_item, look.shine.strength, "look.shine.strength", 0.0);
    io.percent(shine_position_item, look.shine.position, "look.shine.position");
    io.number(shine_duration_item, look.shine.duration, "look.shine.duration");
    io.number(shine_delay_item, look.shine.delay, "look.shine.delay");
    io.number(shine_interval_item, look.shine.interval, "look.shine.interval");
    io.number(shine_angle_item, look.shine.angle, "look.shine.angle");
    io.number(shine_width_item, look.shine.width, "look.shine.width");
    io.percent(shine_softness_item, look.shine.softness, "look.shine.softness");
    io.color(shine_color_item, look.shine.color, "look.shine.color");
    io.choice(shine_target_item, look.shine.target, 3, text3d::ShineTarget::TextFrontBevel);

    const auto same = [](int v) { return v; };
    io.convert(
        pattern_count_item, look.pattern_count, [](int v) { return std::clamp(v, 0, text3d::kMaxSurfacePatterns); }, same);
    for (std::size_t k = 0; k < look.patterns.size(); ++k) {
        const PatternItems& it = pattern_items[k];
        auto& pl = look.patterns[k];
        const std::string key = "look.patterns." + std::to_string(k) + ".";
        io.choice(it.type, pl.type, text3d::kPatternTypeCount, text3d::PatternType::Hairline);
        io.choice(it.target, pl.target, static_cast<int>(text3d::PatternTarget::Count), text3d::PatternTarget::TextFront);
        io.percent(it.strength, pl.strength, key + "strength");
        io.number(it.scale, pl.scale, key + "scale");
        io.number(it.angle, pl.angle, key + "angle");
        io.color(it.color, pl.color, key + "color");
    }

    io.convert(
        border_count_item, look.border_count, [](int v) { return std::clamp(v, 0, text3d::kMaxBorderLayers); }, same);
    io.choice(border_join_item, look.border_join, 3, BorderJoin::Round);
    for (std::size_t i = 0; i < look.borders.size(); ++i) {
        const BorderItems& b = border_items[i];
        auto& out = look.borders[i];
        const std::string key = "borders." + std::to_string(i) + ".";
        io.number(b.width, out.width, key + "width");
        io.number(b.step_back, out.step_back, key + "step_back");
        io.number(b.thickness, out.thickness, key + "thickness");
        io.number(b.bevel, out.bevel, key + "bevel");
        io.convert(b.bevel_profile, out.bevel_profile, profile_of, bevel_profile_dialog_value);
        // 「文字と同じ」(同じ質感を使う縁取り。シーンの文字だけ) は、項目では選べない。値を選んだら解ける
        io.convert(
            b.material, out.same_as_text, [](int) { return false; }, [](bool on) { return on ? kSameAsTextValue : kNoMaterialValue; });
        if (!out.same_as_text) io.convert(b.material, out.material, material(MaterialPreset::BlackPlastic), material_value);
        io.color(b.color, out.color, key + "color");
        io.percent(b.glow, out.glow, key + "glow", 0.0);
        // グラデーションと厚みの分割は、縁取り 4 まで
        if (!b.has_effects()) continue;
        io.flag(b.gradient, out.gradient);
        io.color(b.gradient_color, out.gradient_color, key + "gradient_color");
        io.number(b.gradient_angle, out.gradient_angle, key + "gradient_angle");
        io.whole(b.splits, out.splits);
        io.number(b.split_width, out.split_width, key + "split_width");
        io.number(b.split_depth, out.split_depth, key + "split_depth");
        io.convert(
            b.split_material, out.split_material,
            [](int v) { return v < 0 ? -1 : static_cast<int>(enum_of(v, text3d::kMaterialPresetCount, MaterialPreset::Gold)); }, same);
        io.color(b.split_color, out.split_color, key + "split_color");
        io.number(b.split_height, out.split_height, key + "split_height");
    }
}

// 項目 → 見た目。only があれば、その項目の値だけを入れる
template <class V>
struct ReadItems {
    const V& v;
    const void* only = nullptr;
    bool wants(const void* item) const { return !only || only == item; }

    template <class Item>
    void text(const Item& item, std::string& out, const std::string& = {}) const {
        if (wants(&item)) out = to_utf8(v.str(item));
    }
    void number(const FILTER_ITEM_TRACK& item, float& out, const std::string&) const {
        if (wants(&item)) out = f(v.val(item));
    }
    void percent(const FILTER_ITEM_TRACK& item, float& out, const std::string&, double lowest = -1e30) const {
        if (wants(&item)) out = f(std::max(v.val(item), lowest) / 100.0);
    }
    void whole(const FILTER_ITEM_TRACK& item, int& out) const {
        if (wants(&item)) out = static_cast<int>(std::lround(v.val(item)));
    }
    void flag(const FILTER_ITEM_CHECK& item, bool& out) const {
        if (wants(&item)) out = v.val(item);
    }
    void color(const FILTER_ITEM_COLOR& item, Vec3& out, const std::string&) const {
        if (wants(&item)) out = color_to_linear(v.color(item));
    }
    template <class E>
    void choice(const FILTER_ITEM_SELECT& item, E& out, int count, E fallback) const {
        if (wants(&item)) out = enum_of(v.val(item), count, fallback);
    }
    template <class T, class From, class To>
    void convert(const FILTER_ITEM_SELECT& item, T& out, const From& from, const To&) const {
        if (wants(&item)) out = from(v.val(item));
    }
    void stops(const GradientColorsItem& item, TextGradientLook& out) const {
        if (!wants(&item)) return;
        // 変わった色だけを入れる (項目の値は 0〜255 の色と 0.01% の位置なので、変えていない色まで丸めない)
        const std::vector<GradientStopValue> was = only ? stop_values(out) : std::vector<GradientStopValue>{};
        const std::vector<GradientStopValue> now = v.stops(item);
        out.count = std::clamp(static_cast<int>(now.size()), 0, text3d::kMaxGradientStops);
        for (std::size_t i = 0; i < static_cast<std::size_t>(out.count); ++i) {
            const bool known = i < was.size();
            if (!known || was[i].code != now[i].code) out.stops[i].color = color_to_linear(now[i].code);
            if (!known || was[i].position != now[i].position) out.stops[i].position = static_cast<float>(now[i].position) / 10000.0f;
        }
    }
};

// 見た目 → 項目
struct WriteItems {
    std::vector<ItemValue>& out;
    ItemValue* at(const void* item) const {
        const auto it = g_item_index.find(item);
        return it != g_item_index.end() && it->second < out.size() ? &out[it->second] : nullptr;
    }
    void put(const void* item, double num) const {
        if (ItemValue* v = at(item)) v->num = num;
    }
    template <class Item>
    void text(const Item& item, const std::string& value, const std::string& = {}) const {
        if (ItemValue* v = at(&item)) v->str = from_utf8(value);
    }
    void number(const FILTER_ITEM_TRACK& item, float value, const std::string&) const { put(&item, value); }
    // 0.6 × 100 が 60.0000024 にならないように、細かい端数は落とす
    void percent(const FILTER_ITEM_TRACK& item, float value, const std::string&, double = 0.0) const {
        put(&item, std::round(static_cast<double>(value) * 1e6) / 1e4);
    }
    void whole(const FILTER_ITEM_TRACK& item, int value) const { put(&item, value); }
    void flag(const FILTER_ITEM_CHECK& item, bool value) const { put(&item, value ? 1.0 : 0.0); }
    void color(const FILTER_ITEM_COLOR& item, Vec3 value, const std::string&) const { put(&item, color_code(value)); }
    template <class E>
    void choice(const FILTER_ITEM_SELECT& item, E value, int, E) const {
        put(&item, static_cast<int>(value));
    }
    template <class T, class From, class To>
    void convert(const FILTER_ITEM_SELECT& item, const T& value, const From&, const To& to) const {
        put(&item, to(value));
    }
    void stops(const GradientColorsItem& item, const TextGradientLook& value) const {
        if (ItemValue* v = at(&item)) v->stops = stop_values(value);
    }
};

// キーを打てる項目の、キーの行き先 (シーンの文字の id の後ろ)
struct KeyNames {
    std::vector<std::string>& out;
    void put(const void* item, const std::string& key) const {
        if (const auto it = g_item_index.find(item); it != g_item_index.end() && it->second < out.size()) out[it->second] = key;
    }
    template <class Item, class T>
    void text(const Item& item, const T&, const std::string& key = {}) const {
        put(&item, key);
    }
    template <class T>
    void number(const FILTER_ITEM_TRACK& item, const T&, const std::string& key) const {
        put(&item, key);
    }
    template <class T>
    void percent(const FILTER_ITEM_TRACK& item, const T&, const std::string& key, double = 0.0) const {
        put(&item, key);
    }
    template <class T>
    void color(const FILTER_ITEM_COLOR& item, const T&, const std::string& key) const {
        put(&item, key);
    }
    template <class T>
    void whole(const FILTER_ITEM_TRACK&, const T&) const {}
    template <class T>
    void flag(const FILTER_ITEM_CHECK&, const T&) const {}
    template <class T, class E>
    void choice(const FILTER_ITEM_SELECT&, const T&, int, E) const {}
    template <class T, class From, class To>
    void convert(const FILTER_ITEM_SELECT&, const T&, const From&, const To&) const {}
    template <class T>
    void stops(const GradientColorsItem&, const T&) const {}
};

template <class V>
TextLook build_look(const V& v) {
    TextLook look;
    ReadItems<V> io{v};
    link_look(io, look);

    TextAnimLook& an = look.anim;
    an.enabled = v.val(anim_enable_item);
    an.duration = f(v.val(anim_duration_item));
    an.timing = f(v.val(anim_timing_item));
    an.unit = enum_of(v.val(anim_unit_item), 5, text3d::AnimUnit::CharactersExcludingSpaces);
    an.order = enum_of(v.val(anim_order_item), 5, text3d::AnimOrder::Forward);
    an.overlap = f(v.val(anim_overlap_item) / 100.0);
    an.easing = enum_of(v.val(anim_easing_item), 8, text3d::Easing::Custom);
    an.seed = static_cast<std::uint32_t>(std::clamp(std::lround(v.val(anim_seed_item)), 1L, 1000000L));
    an.transform.position = {f(v.val(anim_x_item)), f(v.val(anim_y_item)), f(v.val(anim_z_item))};
    an.transform.rotation_deg = {f(v.val(anim_rx_item)), f(v.val(anim_ry_item)), f(v.val(anim_rz_item))};
    const float anim_scale = f(v.val(anim_scale_item) / 100.0);
    an.transform.scale = {anim_scale, anim_scale, anim_scale};
    an.transform.opacity = f(v.val(anim_opacity_item) / 100.0);
    an.transform.pivot = {f(v.val(anim_pivot_x_item)), f(v.val(anim_pivot_y_item)), f(v.val(anim_pivot_z_item))};

    look.transform.position = {f(v.val(pos_x_item)), f(v.val(pos_y_item)), f(v.val(pos_z_item))};
    look.transform.rotation = {f(v.val(rot_x_item)), f(v.val(rot_y_item)), f(v.val(rot_z_item))};
    const float s = f(v.val(scale_item) / 100.0);
    look.transform.scale = {s, s, s};
    return look;
}

}  // namespace

TextLook text_look_from_items() { return build_look(LiveValues{}); }

TextLook text_look_from_values(const TextItemValues& values) { return build_look(SnapshotValues{values}); }

TextItemValues text_item_values_of(const TextLook& look) {
    TextItemValues out = initial_text_items();
    const WriteItems io{out.values};
    link_look(io, look);
    return out;
}

void set_text_look_item(TextLook& look, std::size_t index, const ItemValue& v) {
    if (index >= g_infos.size()) return;
    const int borders = look.border_count, patterns = look.pattern_count;
    // 読むのは 1 つの項目だけなので、ほかの項目は空のままでよい
    TextItemValues values;
    values.values.resize(g_infos.size());
    values.values[index] = v;
    const SnapshotValues from{values};
    ReadItems<SnapshotValues> io{from, g_item_ptrs[index]};
    link_look(io, look);
    // 増えた縁取りと模様は、ダイアログの初めの値から (シーンの文字は、使っていない分の値を持っていない)
    if (look.border_count <= borders && look.pattern_count <= patterns) return;
    static const TextLook initial = text_look_from_values(initial_text_items());
    for (int i = std::max(borders, 0); i < look.border_count; ++i) look.borders[static_cast<std::size_t>(i)] = initial.borders[static_cast<std::size_t>(i)];
    for (int i = std::max(patterns, 0); i < look.pattern_count; ++i) {
        PatternLook& p = look.patterns[static_cast<std::size_t>(i)];
        if (p.type == text3d::PatternType::None) p = initial.patterns[static_cast<std::size_t>(i)];
    }
}

TextItemValues initial_text_items() {
    TextItemValues out;
    out.values.reserve(g_infos.size());
    for (const TextItemInfo& i : g_infos) {
        out.values.push_back(i.initial);
        if (i.name && std::wcscmp(i.name, kItemTextEnabled) == 0) out.values.back().num = 1.0;  // オフだと、文字の項目が全部隠れる
    }
    return out;
}

const std::string& text_item_key(std::size_t index) {
    static const std::vector<std::string> keys = [] {
        std::vector<std::string> out(g_infos.size());
        const KeyNames io{out};
        const TextLook look;
        link_look(io, look);
        return out;
    }();
    static const std::string none;
    return index < keys.size() ? keys[index] : none;
}

const std::vector<TextItemInfo>& text_item_infos() { return g_infos; }

TextItemValues snapshot_text_items() {
    TextItemValues out;
    out.values.reserve(g_infos.size());
    for (std::size_t i = 0; i < g_infos.size(); ++i) out.values.push_back(live_value(g_infos[i].kind, g_item_ptrs[i]));
    return out;
}

std::string text_item_values_key(const TextItemValues& values) {
    std::string out;
    char buf[64];
    for (const ItemValue& v : values.values) {
        std::snprintf(buf, sizeof(buf), "%.9g;", v.num);
        out += buf;
        if (!v.str.empty()) out += to_utf8(v.str) + '\x1f';
        for (const GradientStopValue& st : v.stops) {
            std::snprintf(buf, sizeof(buf), "%x@%d,", st.code, st.position);
            out += buf;
        }
    }
    return out;
}

bool text_item_hidden(std::size_t index, const TextItemValues& values) {
    using Op = FILTER_ITEM_HIDE_RULE::OPERATOR;
    for (const HideRule& r : g_hide_rules) {
        if (r.target != index) continue;
        if (r.condition < 0) return true;
        const auto c = static_cast<std::size_t>(r.condition);
        const ItemValue& cv = c < values.values.size() ? values.values[c] : g_infos[c].initial;
        const int v = g_infos[c].kind == ItemKind::Check ? (cv.num != 0.0 ? 1 : 0) : static_cast<int>(std::lround(cv.num));
        const bool hit = (r.op == Op::EQUAL && v == r.value) || (r.op == Op::NOT_EQUAL && v != r.value) ||
                         (r.op == Op::GREATER && v > r.value) || (r.op == Op::LESS && v < r.value);
        if (hit) return true;
    }
    return false;
}

namespace {
int decimals_of(double step) {
    int d = 0;
    while (d < 4 && std::abs(step * std::pow(10.0, d) - std::round(step * std::pow(10.0, d))) > 1e-9) ++d;
    return d;
}
bool is_hex6(const char* s) {
    if (!s || std::strlen(s) != 6) return false;
    for (const char* p = s; *p; ++p) {
        if (!std::isxdigit(static_cast<unsigned char>(*p))) return false;
    }
    return true;
}
}  // namespace

std::string text_item_value_text(std::size_t index, const ItemValue& v, const char* current) {
    if (index >= g_infos.size()) return {};
    const TextItemInfo& info = g_infos[index];
    char buf[64];
    switch (info.kind) {
        case ItemKind::Track: {
            if (current && std::strchr(current, ',')) return {};  // トラックバーに移動が付いている
            int d = decimals_of(info.step);
            if (current) {
                const char* dot = std::strchr(current, '.');
                d = std::max(d, dot ? static_cast<int>(std::strlen(dot + 1)) : 0);
            }
            std::snprintf(buf, sizeof(buf), "%.*f", std::clamp(d, 0, 4), std::clamp(v.num, info.lo, info.hi));
            return buf;
        }
        case ItemKind::Check: return v.num != 0.0 ? "1" : "0";
        case ItemKind::Select: {
            const int value = static_cast<int>(std::lround(v.num));
            bool numeric = false;
            if (current && *current) {
                char* end = nullptr;
                std::strtol(current, &end, 10);
                numeric = end && *end == '\0';
            }
            if (!numeric) {
                for (const SelectChoice& c : info.choices) {
                    if (c.value == value) return c.label;
                }
            }
            return std::to_string(value);
        }
        case ItemKind::Color: {
            // 書き方は今の値に合わせる (16 進 6 桁だけ。ほかの書き方なら書かない)
            if (!is_hex6(current)) return {};
            bool upper = false;
            for (const char* p = current; *p; ++p) upper = upper || std::isupper(static_cast<unsigned char>(*p));
            std::snprintf(buf, sizeof(buf), upper ? "%06X" : "%06x", static_cast<int>(std::lround(v.num)) & 0xffffff);
            return buf;
        }
        case ItemKind::Text:
        case ItemKind::Font:
            if (v.str.find(L'\n') != std::wstring::npos) return {};  // 複数行の書き方が分からない
            return to_utf8(v.str);
        default: return {};
    }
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

std::vector<SelectChoice> bevel_profile_choices() { return choices(bevel_profile_list); }

int bevel_profile_dialog_value(text3d::BevelProfile profile) {
    for (const ProfileEntry& e : kProfiles) {
        if (e.profile == profile) return e.value;
    }
    return 0;
}

text3d::BevelProfile bevel_profile_from_dialog(int value) { return profile_of(value); }

std::string bevel_profile_label(BevelProfile profile) {
    for (const ProfileEntry& e : kProfiles) {
        if (e.profile == profile) return to_utf8(e.name);
    }
    return {};
}

std::vector<SelectChoice> bevel_notch_choices() { return choices(bevel_notch_list); }

}  // namespace scene3d::plugin
