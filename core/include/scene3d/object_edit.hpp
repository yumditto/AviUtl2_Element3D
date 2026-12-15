#pragma once
// 3Dシーン core: エディタの一覧の操作 (図形を足す・複製・コピー・貼り付け・消す) (S4-2)
//
// 図形は自分専用の質感を 1 つ持つ (足す・複製・貼り付けのときに質感も作る)。一覧で質感を変えても、ほかの図形は変わらない。
// コピーはシーンデータと同じ JSON (1 行) で、オブジェクト・その質感・そのキーだけを入れる (別の 3Dシーンにも貼れる)。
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

// ダイアログの文字 (_text) をシーンに追加する (先頭に)。もうあれば何もしない (false)
bool add_dialog_text(Scene& scene);

// 図形の質感 (その図形専用。無ければ作る)。図形でなければ null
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
