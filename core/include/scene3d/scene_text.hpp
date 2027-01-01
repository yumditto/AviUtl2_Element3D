#pragma once
// 3Dシーン core: シーンの文字 (ダイアログの文字 _text 以外の、type が Text のオブジェクト。M2-80、docs/m3-text.md の「PR 2」)
//
// シーンの文字は、ダイアログの文字の項目と同じ値を自分で持つ: 文字列・形・ベベル・縁取りの太さは前からの場所
// (Object の text・bevel・borders)、ほかの見た目は style (TextStyle・BorderStyle)。どれもキーを打てる。
// 描くときは、その値を TextLook に直して (text_look_of)、ダイアログの文字と同じ関数で質感と効果にする。だから、同じ値なら同じ絵になる。
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/scene.hpp"
#include "scene3d/text_look.hpp"

namespace scene3d {

// 描くときに作る質感の id の前半。後ろに <文字の id>_front などが付く。先頭が _ なので、一覧の質感とは重ならない (is_reserved_material)
inline constexpr char kSceneTextMaterialPrefix[] = "_look_";
// 文字列のキーの行き先 (<文字の id>.text.string) の後半
inline constexpr std::string_view kTextStringProperty = ".text.string";

// シーンの文字か (ダイアログの文字は違う)
inline bool is_scene_text(const Object& o) { return o.type == ObjectType::Text && o.id != kTextObjectId; }

//---------------------------------------------------------------------
//	見た目
//---------------------------------------------------------------------
// シーンの文字 → 項目と同じ値。文字列は今の番号のもの。時間で決まる値 (シャインの位置・文字アニメの進み具合) は決めていない
TextLook text_look_of(const Object& text);
// 逆: 項目の値を text に入れる (変換と、見た目の貼り付けに使う)。文字列のキーの一覧は空になる。名前・親・出す範囲・一覧の質感の割り当て
// (面と、残る縁取り)・カーニング・ピボットなど、項目に無い値は変えない
void set_text_look(Object& text, const TextLook& look);
// 同じ。ただし、文字列とそのキーの一覧は変えない (右の設定で、見た目の値を 1 つ変えるとき。M2-82)
void set_text_look_values(Object& text, const TextLook& look);

// シーンの文字の時間: 出す範囲の始めを 0 秒、終わりまでを長さにする。終わりを決めていなければ、シーンの長さまで。
// どちらも決まらなければ長さは無限 (退場の文字アニメは始まらない)
struct TextTime {
    double time = 0.0;
    double length = 0.0;
};
TextTime scene_text_time(const Object& text, double scene_duration, double scene_time);

// その時間のシーン shown (evaluate の結果) の文字を、描ける形にする: 番号の文字列を選び、質感 (shown.materials の後ろに足す) と
// 効果を作る。一覧の質感を割り当てた枠は、そちらを使う。ダイアログの文字は compose_text_scene。もう一度呼んでも同じ結果になる
void compose_scene_texts(Scene& shown, double time);

//---------------------------------------------------------------------
//	文字列のキー (時間で文字が切り替わる)
//---------------------------------------------------------------------
// index 番の文字列 (0 = string、i + 1 = strings[i])。範囲の外は端の番号
const std::string& text_string(const TextShape& text, float index);
// 今の番号の文字列 (書き換える用)。文字列のキーがあるときは、apply_edit が、変わった文字列をその時間のキーにする
std::string& shown_text_string(TextShape& text);
// シーンの文字 id の time (シーン時間) に、文字列のキーを置く (その時間にあれば中身を変える)。同じ文字列は 1 つにまとめ、使わなくなった
// 番号は使い回す。返り値: キーの番号 (-1 = 失敗)
int set_text_string_key(Scene& scene, std::string_view id, double time, std::string_view string, double tolerance);

//---------------------------------------------------------------------
//	フォント
//---------------------------------------------------------------------
// 文字が使うフォントの名前 (制御文字 <s…,フォント> の分と、キーで切り替わる文字列の分も)。重なりと空は除く
void add_text_fonts(const TextShape& text, std::vector<std::string>& fonts);
// シーンの全部の文字の分
std::vector<std::string> scene_text_fonts(const Scene& scene);

}  // namespace scene3d
