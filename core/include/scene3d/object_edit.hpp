#pragma once
// 3Dシーン core: エディタの一覧の操作 (図形を足す・複製・コピー・貼り付け・消す) (S4-2)
//
// 図形は自分専用の質感を 1 つ持つ (足す・複製・貼り付けのときに質感も作る)。一覧で質感を変えても、ほかの図形は変わらない。
// コピーはシーンデータと同じ JSON (1 行) で、オブジェクト・その質感・そのキーだけを入れる (別の 3Dシーンにも貼れる)。
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/scene.hpp"

namespace scene3d {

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

// 押し出しの質感の枠 (S6-1): 0 = 前面、1 = ベベル、2 = 側面、3 = 背面、4 + i = 縁取り i。
// 空の id は「前面と同じ」(背面は側面と同じ。frame.cpp の object_materials)
inline constexpr int kSlotFront = 0, kSlotBevel = 1, kSlotSide = 2, kSlotBack = 3, kSlotBorder = 4;
// 回転体 (S6-3)・スイープ (S6-4) は 0 = 表、2 = 切り口、3 = 裏 (空ならどちらも表と同じ)
std::string* material_slot(Object& object, int slot);
// 枠の名前 (前面・ベベル・側面・背面 / 回転体・スイープは 表・切り口・裏)。縁取りは空
const char* material_slot_label(const Object& object, int slot);
// 枠の質感を変える。preset が無ければ「前面と同じ」に戻す (その枠だけが使っていた質感は消す。前面はいつも持つ)。
// 枠に自分の質感が無ければ作る (名前は「オブジェクトの名前 + 枠の名前」)。色はカラーメタルのときだけ使う (リニア)
void set_slot_material(Scene& scene, Object& object, int slot, std::optional<text3d::MaterialPreset> preset, Vec3 color);

// ダイアログの文字 (_text) をシーンに追加する (先頭に)。もうあれば何もしない (false)
bool add_dialog_text(Scene& scene);

// 図形・押し出し・回転体・スイープの前面 (表) の質感 (そのオブジェクト専用。無ければ作る)。それ以外は null
Material* shape_material(Scene& scene, Object& object);
// 図形の質感の種類を変える (色はカラーメタルのときだけ使う。sRGB ではなくリニア)
void set_shape_material(Scene& scene, Object& object, text3d::MaterialPreset preset, Vec3 color);

// オブジェクトを複製して元のすぐ後ろに置く (質感とキーも。子孫 (グループの中身) も一緒に)。ダイアログの文字 (_text) は複製できない (空を返す)
std::string duplicate_object(Scene& scene, std::string_view id);

// オブジェクトを消す (キー・コントロールの結び付けも)。使う物が無くなった質感 (とそのキー) も消す。
// ダイアログの文字 (_text) も消せる (描かなくなる。add_dialog_text で戻せる)
bool delete_object(Scene& scene, std::string_view id);

// コピー: ids のオブジェクトと、その質感・キーを JSON (1 行) にする。ダイアログの文字 (_text) は入れない
std::string copy_objects(const Scene& scene, std::span<const std::string> ids);
// 貼り付け: copy_objects の文字列 (シーンデータでもよい) のオブジェクトを新しい id で足す。足した id (読めなければ空)
std::vector<std::string> paste_objects(Scene& scene, std::string_view text);

}  // namespace scene3d
