#pragma once
// 3Dシーン core: 親子・グループ (S4-4)
//
// 位置・回転・拡大率・ピボットは「親の座標」(ローカル座標) で持つ。親を変える・グループにまとめる・解除する・
// 親を消すときは、見た目の場所 (ワールド) が変わらないように子の値を直す (アニメしている値はキーの時刻ごとに直す)。
// グループ = 形の無いオブジェクト (ObjectType::Empty)。中身を子として持ち、動かすと中身が一緒に動く。
// 一覧の並び (木) と、視点のクリックで何を選ぶかもここで決める (D3D11・ImGui に依存しない)。
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/scene.hpp"
#include "text3d/camera.hpp"
#include "text3d/outline.hpp"

namespace scene3d {

// グループ (形の無いオブジェクト)
bool is_group(const Object& object);

// 行列 (拡大率・回転・移動) の逆。拡大率 0 などで逆が無ければ nullopt
std::optional<text3d::Mat4> inverse_transform(const text3d::Mat4& m);

// ancestor が id の親・親の親… か (自分自身は含めない)
bool is_ancestor(const Scene& scene, std::string_view ancestor, std::string_view id);

// id の親を parent にできるか (parent が空 = 親なし は いつでも可)。自分・自分の子孫・無いオブジェクトは親にできない
bool can_set_parent(const Scene& scene, std::string_view id, std::string_view parent);

// 自分か親のどれかがロック中 (エディタで変えられない)
bool is_locked(const Scene& scene, const Object& object);

// ids とその子孫をすべて (シーンの順)。無い id は入れない
std::vector<std::string> with_descendants(const Scene& scene, std::span<const std::string> ids);

// ids のうち、親・親の親… が ids に入っていないものだけ (並びは ids のまま)。
// 親と子を一緒に動かす・複製すると子が 2 回動く・2 つできるので、一番上のものだけを使う
std::vector<std::string> topmost(const Scene& scene, std::span<const std::string> ids);

// 一覧の行 (木の形)。親の下に子を、同じ親の中はシーンの順に並べる
struct TreeRow {
    std::size_t index = 0;  // scene.objects の番号
    int depth = 0;          // 字下げの段 (0 = 一番上)
    bool has_children = false;
    bool context = false;  // 絞り込みに合わないが、合った物の親なので残した行 (find_tree_rows)
};
// collapsed(id) が true のオブジェクトの子孫は並べない。無い親・輪になった親子は一番上に出す
std::vector<TreeRow> tree_rows(const Scene& scene, const std::function<bool(const std::string&)>& collapsed = {});
// 一覧の検索 (M2-65): match が true の物と、どこにあるか分かるように、その親をたどった物だけの行。閉じた親の中も探す
std::vector<TreeRow> find_tree_rows(const Scene& scene, const std::function<bool(const Object&)>& match);

// 一覧・タイムラインで分けて見せるオブジェクトの種類 (M2-14)
enum class ObjectKind { Solid, Camera, Light, Group, BooleanGroup };  // 立体物 (文字・モデルも)・カメラ・ライト・グループ・くり抜き・合体
ObjectKind object_kind(const Object& object);

// 親子の線 (M2-14)。木の並びの 1 行に描く、祖先 1 つ分の線
struct TreeGuide {
    std::size_t ancestor = 0;  // 祖先の行の番号
    bool joins = false;        // 祖先の直接の子 (この行へ横の線を出す)
    bool continues = false;    // 祖先の子がこの行より下にまだある (縦の線を行の下まで伸ばす)
};
// depths: 木の並びの行の段 (tree_rows の depth)。行ごとの、線を描く祖先 (浅い順)。線が終わった祖先は入れない
std::vector<std::vector<TreeGuide>> tree_guides(std::span<const int> depths);

// 行列 (移動 × 回転 × 拡大 × 移動(-pivot)) を位置・回転・拡大率に分ける (transform_matrix の逆)。pivot はそのまま。
// 回転は同じ向きになる角度の組のうち ref.rotation に一番近いもの (360° 違い・X と Z を 180° 回した組) を選び、
// 拡大率の符号も ref.scale に合わせる。せん断 (拡大率の違う親の中で回したもの) は表せないので一番近い回転にする
Transform decompose_transform(const text3d::Mat4& matrix, text3d::Vec3 pivot, const Transform& ref);

// 親の行列 (親が無ければ単位行列)
text3d::Mat4 parent_world(const Scene& scene, const Object& object);

// id の親を parent に変えたときの、見た目の場所を保つ値 (scene の今の値から。アニメは見ない)。
// scene はその瞬間のシーン (evaluate の結果)。id が無ければ nullopt
std::optional<Transform> transform_in_parent(const Scene& scene, std::string_view id, std::string_view parent);

// from の中の id の見た目の場所 (ワールド) を、to の中で保つ値 (to での id の親の座標)。from・to はその瞬間のシーン。
// 元に戻すで親が変わったとき、ダイアログの文字 (値がシーンの外にある) の見た目を保つのに使う。どちらかに無ければ nullopt
std::optional<Transform> transform_keeping_world(const Scene& from, const Scene& to, std::string_view id);

// 親を変える。time の時点の見た目の場所 (ワールド) は変えない (After Effects・Blender の親子付けと同じ)。
// その後は新しい親の動きに付いていく。アニメしている値 (位置・回転・拡大率のキー) も同じだけ直す
// (回転のキーは角度で補間するので、親の回転で直したときはキーの間が少しずれることがある)。
// controls: evaluate に渡すコントロールの値。親にできなければ false (何も変えない)
bool set_parent_keep_world(Scene& scene, std::string_view id, std::string_view parent, double time,
                           std::span<const float> controls = {});

// 形の無いグループを足す (一番後ろに)。足したグループの id
std::string add_group(Scene& scene);

// ids (topmost にしたもの) を新しいグループにまとめる。グループは中身の共通の親の下 (親が違えば一番上) に置き、
// 原点 (位置・ピボットの置き場所) はワールドの center (time の時点。グループの親の座標に直して持つ)。中身の見た目の場所は変えない。
// グループの id (まとめられなければ空)
std::string group_objects(Scene& scene, std::span<const std::string> ids, text3d::Vec3 center, double time,
                          std::span<const float> controls = {});

// くり抜き・合体 (S6-6): 空のくり抜き・合体のグループを足す (一番後ろに)。足したグループの id
std::string add_boolean_group(Scene& scene);

// ids (topmost にしたもの) を新しいくり抜き・合体のグループにまとめる (group_objects と同じ。中身の見た目の場所は変えない)。
// 一覧の順で 1 つめが元、ほかは op で組み合わせる。グループの id (まとめられなければ空)
std::string make_boolean_group(Scene& scene, std::span<const std::string> ids, BooleanOp op, text3d::Vec3 center,
                               double time, std::span<const float> controls = {});

// 同じ親の中の並び (一覧の順) で、id を 1 つ前 (step < 0) / 後 (step > 0) の兄弟と入れ替える。
// 動かせなければ (端・無い id) false。くり抜き・合体の元を選ぶ (1 つめにする) のに使う
bool move_among_siblings(Scene& scene, std::string_view id, int step);

// 並べ替え (M2-15。タイムラインの名前のドラッグ): ids (topmost にしたもの) を target の前・後ろ (同じ親の中)、または
// target の中 (一番後ろの子) へ、今の並びのまままとめて動かす。親が変わる物は見た目の場所を保つ (set_parent_keep_world)。
// ids に target かその祖先が入っていれば動かさない。何か変わったら true
enum class DropPlace { Before, After, Into };
bool move_objects(Scene& scene, std::span<const std::string> ids, std::string_view target, DropPlace place, double time,
                  std::span<const float> controls = {});

// グループを解除する: 中身 (子) をグループの親へ移し (見た目の場所は変えない)、グループを消す。中身の id。
// グループでなければ何もしない (空)
std::vector<std::string> ungroup(Scene& scene, std::string_view group, double time, std::span<const float> controls = {});

// ids を消す。消さない子は、消さない一番近い親 (無ければ一番上) へ移す (見た目の場所は変えない)。
// 消したものの数
int delete_keep_children(Scene& scene, std::span<const std::string> ids, double time,
                         std::span<const float> controls = {});

// オブジェクトとその子孫 (見えるものだけ) の形の外接直方体 (オブジェクトの座標)。
// bounds_of: 形の外接直方体 (形がまだ無い・形の無いものは null)。何も無ければ nullopt
std::optional<text3d::Bounds> subtree_bounds(const Scene& scene, const Object& object,
                                             const std::function<const text3d::Bounds*(const Object&)>& bounds_of);

// 視点のクリックで選ぶもの。hit: 当たったオブジェクト、active: 今選んでいるもの (無ければ空)。
// グループの中身をクリックすると、一番外のグループを選ぶ。すでにグループの中のものを選んでいれば、そのグループの中で選ぶ。
// deeper (ダブルクリック): 選ぶものがもう選ばれていれば、1 つ内側 (当たったものの方) へ。
// ソロ表示 (M2-73) で隠れた物の入っているグループは選ばず、その中で選ぶ (見えない物まで一緒に動かさないように)
std::string click_target(const Scene& scene, std::string_view hit, std::string_view active, bool deeper);

// 読み込み時の直し: 無い親・輪になった親子の親を外す (輪は、並びで後ろのものの親を外して切る)。直したオブジェクトの id
std::vector<std::string> repair_parents(Scene& scene);

}  // namespace scene3d
