#pragma once
// 3Dシーン core: エディタの一覧の操作 (図形を足す・複製・コピー・貼り付け・消す) (S4-2)
//
// 図形を足すと金の質感を 1 つ作って付ける。複製は質感を共有する (M1-1。別にするのは枠の「単独にする」、material_edit.hpp)。
// 質感は自動では消さない (使われなくなった質感は一覧の「未使用」に残る)。
// コピーはシーンデータと同じ JSON (1 行) で、オブジェクト・その質感・そのキーだけを入れる (別の 3Dシーンにも貼れる)。
// 貼り付けは質感も新しい id で作る (別のシーンから貼っても同じに見えるように)。
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/scene.hpp"

namespace scene3d {

struct TextLook;  // text_look.hpp

// オブジェクトが指す質感の id (面・縁取り・モデルの質感。空と重なりは除く)
std::vector<std::string> object_material_refs(const Object& o);

// 図形の種類の名前 (一覧・既定の名前)
const char* shape_kind_label(BasicShapeKind kind);

// 図形を足す (金の質感付き)。足したオブジェクトの id
std::string add_shape(Scene& scene, BasicShapeKind kind);

// 押し出しの 2D の形の名前 (一覧・既定の名前。S6-1)
const char* profile_kind_label(ProfileKind kind);
// 押し出しの形ごとの初めの値 (大きさ・頂点の数)
ExtrudeProps default_extrude(ProfileKind kind);
// 押し出しを足す (前面は金の質感、ほかの面は前面と同じ。小さな丸いベベル付き)。足したオブジェクトの id
std::string add_extrude(Scene& scene, ProfileKind kind);

// 回転体を足す (S6-3。断面はつぼの線、表は金の質感)。足したオブジェクトの id
std::string add_revolve(Scene& scene);

// スイープを足す (S6-4。断面は円、レールは S 字の線、表は金の質感)。足したオブジェクトの id
std::string add_sweep(Scene& scene);

// 螺旋を足す (12/22): スイープで、断面は半径 16 の円、レールは半径 160 の円の輪、4 周・1 周で奥へ 80 (バネの形)。
// 足したオブジェクトの id
std::string add_helix(Scene& scene);

// 押し出しの質感の枠 (S6-1): 0 = 前面、1 = ベベル、2 = 側面、3 = 背面、4 + i = 縁取り i。
// 空の id は「前面と同じ」(背面は側面と同じ。frame.cpp の object_materials)。前面 (表) が空なら「なし」= 白 (非金属)
// (scene.hpp の kUnassignedLook)。新しいオブジェクトはどの枠も空 (M2-12)
inline constexpr int kSlotFront = 0, kSlotBevel = 1, kSlotSide = 2, kSlotBack = 3, kSlotBorder = 4;
// 回転体 (S6-3)・スイープ (S6-4) は 0 = 表、2 = 切り口、3 = 裏 (空ならどちらも表と同じ)。
// モデル (M1-1) は kSlotModel + i = ファイルの i 番目の質感。その後ろに追加した質感スロット (M1-7) が続く
inline constexpr int kSlotModel = 64;
static_assert(kSlotBorder + text3d::kMaxBorderLayers <= kSlotModel);
std::string* material_slot(Object& object, int slot);
// 枠の名前 (前面・ベベル・側面・背面 / 回転体・スイープは 表・切り口・裏)。縁取りは空
const char* material_slot_label(const Object& object, int slot);
// 枠の質感をプリセットにする。preset が無ければ「前面と同じ」に戻す (前の質感は消さない。前面は戻さない)。
// 枠の質感をこの枠だけが使っていればその質感の値を変え、ほかの枠・物と共有していれば (または無ければ)、
// そのプリセットの新しい質感を作ってこの枠に付ける (名前は「オブジェクトの名前 + 枠の名前」。ほかの物の見た目は変えない)。
// 色はカラーメタルのときだけ使う (リニア)
void set_slot_material(Scene& scene, Object& object, int slot, std::optional<text3d::MaterialPreset> preset, Vec3 color);

// シーンの文字 (scene_text.hpp) を、見た目 look で足す (M2-82。いくつでも)。足したオブジェクトの id
std::string add_text(Scene& scene, const TextLook& look);
// シーンの文字 id のグラデーションに色を 1 つ足す (一番空いている所の真ん中に、その場所の色で)。もう増やせなければ false
bool add_gradient_stop(Scene& scene, std::string_view id);
// index 番の色を消す (最後の 1 つは消さない)。後ろの色のキーとコントロールは、番号と一緒に前へ詰める
bool remove_gradient_stop(Scene& scene, std::string_view id, int index);

// ダイアログの文字 (_text) をシーンに追加する (先頭に)。もうあれば何もしない (false)
bool add_dialog_text(Scene& scene);

// 図形・押し出し・回転体・スイープの前面 (表) の質感 (無ければ金の質感を作って割り当てる。複製した物と共有していることがある)。
// それ以外は null
Material* shape_material(Scene& scene, Object& object);
// 図形の質感の種類を変える (色はカラーメタルのときだけ使う。sRGB ではなくリニア)。set_slot_material の前面と同じ
void set_shape_material(Scene& scene, Object& object, text3d::MaterialPreset preset, Vec3 color);

// オブジェクトを複製して元のすぐ後ろに置く (キーも。子孫 (グループの中身) と、文字なら掛けている文字アニメ (M2-81) も一緒に)。質感は元と共有する (M1-1)。
// ダイアログの文字 (_text) は複製できない (空を返す)
std::string duplicate_object(Scene& scene, std::string_view id);
// 今の時間 time で 2 つに分ける (M2-5。AE のレイヤーの分割)。元は time まで、すぐ後ろに足すコピー (同じ名前・キー・
// 子・文字アニメも一緒) は time から。time が出す範囲の中 (端を除く) でない・ダイアログの文字・無いなら何もしない (空)。コピーの id
std::string split_object(Scene& scene, std::string_view id, double time);
// 出す範囲の端についていくキー (12/22 ゆむさん): ids とその子孫のキー (target が "<id>." で始まるトラック) のうち、
// 時間 from (± tolerance) にあるものを to へ動かす。端の長さを変えたときに呼ぶ。to (± tolerance) にもうキーがある
// トラックは動かさない。質感のキーは動かさない。文字に掛けている文字アニメのキーは一緒に動かす (M2-81)。動かしたキーの数を返す
int move_edge_keys(Scene& scene, std::span<const std::string> ids, double from, double to, double tolerance);
// 時間でずらす (12/22。AE のレイヤーを時間方向に動かす): ids と、その子孫 (グループの中身。分割と同じく一緒に扱う) の
// 出す範囲 (始め・終わり) とキー (target が "<id>." で始まるトラック。カーニングも) をまとめて delta 秒動かす。
// 文字に掛けている文字アニメは、キーと「始まり」を一緒に動かす (M2-81)。質感のキーは動かさない (ほかの物と共有するため)。始めが 0 より前にならないよう delta を縮める (全部で同じ量)。
// ダイアログの文字 (_text)・無い id は動かさない。動かした量を返す
double slide_objects(Scene& scene, std::span<const std::string> ids, double delta);

// オブジェクトを消す (キー・コントロールの結び付けも)。質感は消さない (使う物が無くなれば一覧の「未使用」に残る。M1-1)。
// ダイアログの文字 (_text) も消せる (描かなくなる。add_dialog_text で戻せる)
bool delete_object(Scene& scene, std::string_view id);

// コピー: ids のオブジェクトと、その質感・キー・文字に掛けている文字アニメを JSON (1 行) にする。ダイアログの文字 (_text) は入れない
std::string copy_objects(const Scene& scene, std::span<const std::string> ids);
// 貼り付け: copy_objects の文字列 (シーンデータでもよい) のオブジェクトを新しい id で足す。足した id (読めなければ空)
std::vector<std::string> paste_objects(Scene& scene, std::string_view text);

}  // namespace scene3d
