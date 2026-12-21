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

}  // namespace scene3d
