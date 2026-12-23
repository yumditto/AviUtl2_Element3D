#pragma once
// 3Dシーン core: 質感の一覧の操作 (M1-1。docs/m1-material-design.md 4.2)
//
// 質感は一覧で明示的に作る・消す。使われなくなっても自動では消さない (一覧に「未使用」と出し、「未使用を削除」で消す)。
// オブジェクトは今までどおり id で質感を指す (FaceMaterialIds・Border::material・ModelProps::materials)。
// 複製したオブジェクトは質感を共有し、別にしたいときは枠の「単独にする」(make_slot_material_unique) を使う。
// _ で始まる id (ダイアログの文字の _text_*) は消さない・未使用にも数えない (ダイアログから毎回作るため)。
#include <concepts>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "scene3d/scene.hpp"

namespace scene3d {

// オブジェクトが質感を指す枠を全部たどる (面・縁取り・モデルの質感。空の枠も渡す)。O は Object か const Object
template <class O, class F>
    requires std::same_as<std::remove_const_t<O>, Object>
void for_each_material_ref(O& o, F&& f) {
    f(o.materials.front);
    f(o.materials.bevel);
    f(o.materials.side);
    f(o.materials.back);
    for (auto& b : o.borders) f(b.material);
    for (auto& id : o.model.materials) f(id);
    for (auto& s : o.model.slots) f(s.material);
}

// ダイアログの文字の質感など、一覧の操作で消さない質感か (_ で始まる id)
inline bool is_reserved_material(std::string_view id) { return !id.empty() && id.front() == '_'; }

// 質感ごとの「指している枠の数」(全部のオブジェクトの全部の枠。同じオブジェクトの 2 つの枠は 2 と数える)。
// 一覧の「使用中 / 未使用」と、枠の「共有」の表示に使う (1 回でシーン全体を数える)
std::unordered_map<std::string, int> material_use_counts(const Scene& scene);
// どの枠も指していない質感 (一覧の順。_ で始まるものは除く)
std::vector<std::string> unused_materials(const Scene& scene);

// 新しい質感を一覧の最後に足す。preset があればその値で作る。名前が空なら「質感」。足した id
std::string add_material(Scene& scene, std::string name, std::optional<text3d::MaterialPreset> preset = std::nullopt);
// values の値と名前の新しい質感を一覧の最後に足す (id は付け直す。プリセットから作るとき)。足した id
std::string add_material(Scene& scene, Material values);
// 質感を複製して元のすぐ後ろに置く (値とキー。キーの宛先は新しい id)。名前は「元の名前 のコピー」。無ければ空
std::string duplicate_material(Scene& scene, std::string_view id);
// 質感を消す。指していた枠は空 (既定の質感・「前面と同じ」) に戻し、キーとコントロールの結び付けも消す。
// _ で始まる id は消さない。消したら true
bool delete_material(Scene& scene, std::string_view id);
// 未使用の質感をすべて消す (キー・結び付けも)。消した数
int remove_unused_materials(Scene& scene);
// 名前を変える。無ければ false
bool rename_material(Scene& scene, std::string_view id, std::string name);
// 一覧の順を変える (to = 移したあとの番号。範囲外は端へ)。描画には影響しない。無ければ false
bool move_material(Scene& scene, std::string_view id, int to);

// コピー: ids の質感とそのキーを JSON (1 行。シーンデータと同じ形) にする
std::string copy_materials(const Scene& scene, std::span<const std::string> ids);
// 貼り付け: copy_materials の文字列 (シーンデータでもよい) の質感を新しい id で一覧の最後に足す (キーも)。
// オブジェクトは貼らない。足した id (読めなければ空)
std::vector<std::string> paste_materials(Scene& scene, std::string_view text);

// 枠の質感を差し替える (id が空なら「前面と同じ」など既定に戻す)。無い id なら false。前の質感は消さない
bool assign_slot_material(Scene& scene, Object& object, int slot, std::string_view id);
// 単独にする: 枠の質感を複製して、その枠だけを新しい質感に付け替える (ほかの物は元の質感のまま)。
// 新しい id (枠が空・質感が無ければ空)
std::string make_slot_material_unique(Scene& scene, Object& object, int slot);

// ---- 質感の窓 (M1-3。docs/m1-material-design.md 6 章) ----

// 一覧の質感を割り当てられる物か (形のあるオブジェクト)。ダイアログの文字 (_text) の縁取りの枠は、シーンデータの項目では
// 割り当てた所までしか無いので、割り当てる前に reserve_text_borders で増やす (M1-10)
bool accepts_materials(const Object& o);
// オブジェクトの質感の枠を全部 (Shift を押しながら落としたとき)。文字・押し出し: 前面・ベベル・側面・背面・縁取り、
// 図形: 前面、回転体・スイープ: 表・裏・切り口、モデル: kSlotModel + i。割り当てられない物は空
std::vector<int> material_slots_of(const Object& o);
// 視点で当たった面 (pick_surface の face・material) の枠。割り当てられなければ -1
int material_slot_at(const Object& o, text3d::FaceId face, std::uint32_t glyph_material);
// 一覧から落とした質感を枠へ割り当てる。make があればその値の新しい質感 (プリセット) を作って割り当てる
// (id は見ない)。無ければ一覧の質感 id を割り当てる。前の質感は消さない。割り当てた質感の id (できなければ空)
std::string drop_material(Scene& scene, Object& object, std::span<const int> slots, std::string_view id,
                          const Material* make = nullptr);
// 質感の値を全部 values にする (画像も。id・名前はそのまま。右の設定の「プリセット」でユーザーのプリセットを選んだとき)
void replace_material_values(Material& m, const Material& values);
// 枠の質感の値を values にする: この枠だけが使っている質感ならその値を変え (id・名前はそのまま)、ほかと共有していれば
// (または空なら) values の新しい質感を作って付ける (set_slot_material のユーザーのプリセット版)。質感の id (無い枠なら空)
std::string set_slot_values(Scene& scene, Object& object, int slot, const Material& values);
// 質感をまとめて割り当てられるオブジェクト (M1-7): ids とその中身 (グループの子孫) のうち、質感を割り当てられて、
// ロックしていないもの
std::vector<std::string> material_targets(const Scene& scene, std::span<const std::string> ids);
// material_targets の全部の枠に割り当てる (drop_material と同じ。make があれば新しい質感を 1 つ作って共有する)。
// 割り当てた質感の id (割り当てる物が無ければ空で、質感も作らない)
std::string assign_material_to_objects(Scene& scene, std::span<const std::string> ids, std::string_view id,
                                       const Material* make = nullptr);
// 不透明度を下げたら半透明にする (M1-2 の仮定。不透明では不透明度を使わないため): 透明の扱いが不透明で、
// 不透明度が before (変える前) の 1 以上から 1 未満になったら半透明にする。変えたら true
bool follow_opacity(Material& m, float before);

// 質感のスロットに画像を入れる (M1-5)。画像の値は質感の値に掛けるので、空のスロットに入れたときは画像どおりに見えるよう、
// 掛ける相手を初めの値にする: 基本色 = 白、金属感・粗さ = 1、発光 = 黒なら白、不透明度 = 1 (透明の扱いが不透明なら半透明に)。
// 入れ替えでは変えない。file が空なら外す (値はそのまま)
void set_texture_file(Material& m, TextureKind kind, AssetPath file);
// スロット from の拡大率・ずらし・回転・貼り方を、画像のあるほかのスロットに写す。写した数
int copy_texture_uv(Material& m, TextureKind from);
// シーンの質感が使っている画像 (重なりなし、見つけた順)。スロットの一覧から選び直すため
std::vector<AssetPath> scene_textures(const Scene& scene);

// ---- モデルのメッシュと質感スロット (M1-7。4.12) ----

// 質感スロットをモデルに足す (material = 付ける質感の id。空なら質感 1 と同じ)。足したスロットの id (モデルでなければ空)
std::string add_model_slot(Object& object, std::string material = {});
// 追加した質感スロットを消す。使っていたメッシュはファイルの質感に戻る。質感は消さない。無ければ false
// (ファイルの質感のスロットは、ファイルの面が番号で指しているので消せない。割り当てを空にする)
bool remove_model_slot(Object& object, std::string_view slot);
// メッシュ (名前) を追加した質感スロットに割り当てる。slot が空ならファイルの質感に戻す。無いスロットなら false
bool assign_mesh_slot(Object& object, std::span<const std::string> meshes, std::string_view slot);
// メッシュに一覧の質感を割り当てる (何個でも一度に)。その質感の付いた追加スロットがあれば使い、
// 選んだメッシュだけが使っているスロットがあればその質感を差し替え、どちらも無ければスロットを足す。
// 使ったスロットの id (質感が無ければ空)
std::string assign_mesh_material(Scene& scene, Object& object, std::span<const std::string> meshes, std::string_view material);
// メッシュが使う追加スロットの id (ファイルの質感のままなら空)
std::string_view mesh_slot(const Object& object, std::string_view mesh);
// ファイルに無いメッシュの割り当てを消す (別のファイルを選んだとき)
void prune_mesh_slots(Object& object, std::span<const std::string> file_meshes);

}  // namespace scene3d
