#pragma once
// 3Dシーン プラグイン: メディアオブジェクトのダイアログの「文字」の項目
//
// テキスト・形・質感・縁取り・配置を本体のダイアログに置く (トラックバーのスクリプトを使えるように。12/09 ゆむさんの方針)。
// 項目と並びは 3Dtext (plugin/text3d_b) から移した。文字ごとの質感は後で検討 (12/10 ゆむさん)。
#include <string>
#include <vector>

#include "aviutl2_sdk.hpp"
#include "scene3d/text_look.hpp"

namespace scene3d::plugin {

// 文字の項目を出すか (見えないチェック)。エディタで 3Dテキストを追加・削除したときに書き換える。
// オフのときは文字の項目をすべて隠す (12/14 ゆむさん)
inline constexpr wchar_t kItemTextEnabled[] = L"3Dテキスト";
// エディタから書き戻す項目の名前
inline constexpr wchar_t kGroupTextMaterial[] = L"質感";
inline constexpr wchar_t kItemMaterial[] = L"文字の質感";
inline constexpr wchar_t kItemMaterialColor[] = L"質感の色";
inline constexpr wchar_t kItemRoughnessScale[] = L"粗さの倍率(%)";
inline constexpr wchar_t kItemBevelProfile[] = L"ベベルの形";
inline constexpr wchar_t kItemBevelNotch[] = L"ベベルのくびれ";
// 文字の配置 (エディタのギズモ・ピボットで書き戻す)。並びは X・Y・Z・X軸回転・Y軸回転・Z軸回転・拡大率
inline constexpr wchar_t kItemTextX[] = L"文字のX";
inline constexpr wchar_t kItemTextY[] = L"文字のY";
inline constexpr wchar_t kItemTextZ[] = L"文字のZ";
inline constexpr wchar_t kItemTextRotX[] = L"X軸回転";
inline constexpr wchar_t kItemTextRotY[] = L"Y軸回転";
inline constexpr wchar_t kItemTextRotZ[] = L"Z軸回転";
inline constexpr wchar_t kItemTextScale[] = L"文字の拡大率(%)";
inline constexpr const wchar_t* kTextPlaceItems[7] = {kItemTextX,    kItemTextY,    kItemTextZ,    kItemTextRotX,
                                                      kItemTextRotY, kItemTextRotZ, kItemTextScale};
// 文字アニメの「時間制御」のトラックバー (移動の形をカーブにする。get_effect_track_value で読む)
inline constexpr wchar_t kItemAnimCurve[] = L"文字アニメ::時間制御";

// 文字の項目を items に、非表示の条件を hide_rules に足す (非表示の条件は全項目の後ろに置くため分ける)
void append_text_items(std::vector<void*>& items, std::vector<void*>& hide_rules);

// 一覧の表示名 (UTF-8)。エディタの選択肢に使う。並びはダイアログと同じ
struct SelectChoice {
    std::string label;
    int value = 0;
};

// 今の項目の値 (func_proc_video の中で呼ぶ)
TextLook text_look_from_items();

//---------------------------------------------------------------------
//	エディタで設定する文字の項目 (文字アニメ以外。12/14 ゆむさん)
//---------------------------------------------------------------------
// 項目の並び・種類・範囲はダイアログの項目そのものから作る (1 か所で決める)。
// 値は本体が描いたときに写し (snapshot_text_items) をエディタへ渡し、エディタはそれを変えて見た目を作り直し、
// 変え終わったら set_effect_item_value でダイアログへ書く
enum class ItemKind { Group, Track, Check, Select, Color, ColorList, Text, Font, Other };
struct GradientStopValue {
    int code = 0;      // 0xRRGGBB
    int position = 0;  // 0〜10000
    bool operator==(const GradientStopValue&) const = default;
};
struct ItemValue {
    double num = 0.0;  // トラックバー・チェック (0/1)・選択 (値)・色 (0xRRGGBB)
    std::wstring str;  // テキスト・フォント
    std::vector<GradientStopValue> stops;  // 色のリスト
    bool operator==(const ItemValue&) const = default;
};
struct TextItemInfo {
    const wchar_t* name = nullptr;  // ダイアログの設定名
    ItemKind kind = ItemKind::Other;
    std::string label;  // 見せる名前 (「縁取り1::」などの前置きと「(%)」などの単位を除く)
    std::string unit;   // 単位 (%・px・秒・°)
    double lo = 0.0, hi = 0.0, step = 1.0;  // トラックバー
    std::string zero_display;               // トラックバーが 0 のときの表示 (「自動」など)
    std::vector<SelectChoice> choices;      // 選択
    ItemValue initial;                      // 初めの値 (右クリックで戻す)
    bool group_open = true;                 // グループ: 初めに開いておくか
    bool anim = false;                      // 文字アニメの項目 (エディタでは扱わない)
};
struct TextItemValues {
    std::vector<ItemValue> values;  // text_item_infos() と同じ並び
};
const std::vector<TextItemInfo>& text_item_infos();
// 今の項目の値の写し (func_proc_video の中で呼ぶ)
TextItemValues snapshot_text_items();
// 写しから見た目を作る (エディタで値を変えている間の表示)。text_look_from_items と同じ計算
TextLook text_look_from_values(const TextItemValues& values);
//---- シーンの文字 (M2-82): 見た目の値と、同じ項目 ----
// 見た目 → 項目の値 (text_look_from_values の逆)。文字アニメと「文字の配置」の項目は、初めの値のまま
TextItemValues text_item_values_of(const TextLook& look);
// 項目 index の値だけを look に入れる (ほかの値は 1 ビットも変えない。ほかの値にキーがあると、変えたことになるため)。
// 縁取り・模様の数を増やしたら、増えた分はダイアログの初めの値にする
void set_text_look_item(TextLook& look, std::size_t index, const ItemValue& v);
// 全部の項目の初めの値 (新しい文字の値)
TextItemValues initial_text_items();
// 項目 index のキーの行き先 (シーンの文字の id と「.」の後ろ。「text.size」など)。キーを打てない項目なら空。
// グラデーションの色は、色ごとに look.gradient.stops.<番号>.color・position
const std::string& text_item_key(std::size_t index);
// 縁取りの「質感」の値: 文字と同じ質感を使う (シーンの文字だけ。項目の選択肢には無い)
inline constexpr int kSameAsTextValue = -2;

// 比べるための文字列 (同じ値なら同じ文字列)
std::string text_item_values_key(const TextItemValues& values);
// ダイアログの非表示の条件で隠れている項目か (index は text_item_infos の番号)
bool text_item_hidden(std::size_t index, const TextItemValues& values);
// index の項目に v を書くときの文字列 (current は今の値 = get_effect_item_value の結果)。書けない (書き方が分からない) なら空
std::string text_item_value_text(std::size_t index, const ItemValue& v, const char* current);
// 「文字アニメ::時間制御」の今の値 (トラックバーを読めたフレームの基準を確かめるのに使う)
double anim_curve_value();

// 選択項目に書く値: 今の値 current (get_effect_item_value の結果) が数字なら数字、そうでなければ表示名で書く
// (エイリアスの選択項目の書き方を SDK のヘッダから確かめられないため。どちらでも合うようにする)
std::string select_item_value(const wchar_t* item, int value, const char* current);

std::vector<SelectChoice> bevel_profile_choices();  // 値はダイアログの値 (enum の番号ではない)
int bevel_profile_dialog_value(text3d::BevelProfile profile);
std::string bevel_profile_label(text3d::BevelProfile profile);
text3d::BevelProfile bevel_profile_from_dialog(int value);
std::vector<SelectChoice> bevel_notch_choices();  // 値は text3d::BevelNotch の番号

}  // namespace scene3d::plugin
