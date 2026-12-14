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
inline constexpr wchar_t kItemMaterial[] = L"文字の質感";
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

// 今の項目の値 (func_proc_video の中で呼ぶ)
TextLook text_look_from_items();
// 「文字アニメ::時間制御」の今の値 (トラックバーを読めたフレームの基準を確かめるのに使う)
double anim_curve_value();

// 選択項目に書く値: 今の値 current (get_effect_item_value の結果) が数字なら数字、そうでなければ表示名で書く
// (エイリアスの選択項目の書き方を SDK のヘッダから確かめられないため。どちらでも合うようにする)
std::string select_item_value(const wchar_t* item, int value, const char* current);

// 一覧の表示名 (UTF-8)。エディタの選択肢に使う。並びはダイアログと同じ
struct SelectChoice {
    std::string label;
    int value = 0;
};
std::vector<SelectChoice> material_choices();
std::vector<SelectChoice> bevel_profile_choices();  // 値はダイアログの値 (enum の番号ではない)
int bevel_profile_dialog_value(text3d::BevelProfile profile);
text3d::BevelProfile bevel_profile_from_dialog(int value);
std::vector<SelectChoice> bevel_notch_choices();  // 値は text3d::BevelNotch の番号

}  // namespace scene3d::plugin
