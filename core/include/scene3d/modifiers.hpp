#pragma once
// 3Dシーン core: モディファイアの「くり抜き・合体」の段 (形 M2-46、くり抜き・合体のグループ M2-47) と「散布」の段 (M2-49)
//
// Object::deforms (右の設定の「モディファイア」) は、変形と「くり抜き・合体」の段を好きな順に並べたもので、上から順に掛ける。
// 段を持てるのも、段の形に使えるのも、形のあるものと くり抜き・合体のグループ (can_combine)。
// くり抜き・合体の段は、このオブジェクトの直接の子を 1 つ指す (Deformer::object)。その子を今までの形から 引く・足す・重なりだけ残す。
//   - 1 つの子は 1 つの段だけで使う (同じ子を指す段が 2 つあれば先のもの)
//   - 隠した子・出す範囲の外の子は「無いもの」として扱う (くり抜き・合体のグループと同じ)
//   - 段がオフなら組み合わせず、その子も描かない
//   - グループでは、段で使う子は、初めの組み合わせ (boolean_operands) には入れない。残りの子を組み合わせた後に、段を上から掛ける
// 描く形は、くり抜き・合体のグループと同じく「入れた形ごとの、残った面」に分ける (shape.hpp の BooleanShapes)。
//
// 散布の段 (scatter.hpp) は、ここまでの形を写しに置きかえる。くり抜き・合体の段より後ろに 1 つだけ置ける。
// 散布より前の変形は形に、後ろの変形は写しの場所と向きに掛ける。ほかの形の組み合わせに使う形の散布は使わない (ただの形として扱う)。
//
// 座標: 段の計算は全部「組み合わせる座標」でする。形のモディファイアでは一番外の形の座標、グループではグループの座標。
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/scene.hpp"
#include "text3d/camera.hpp"

namespace scene3d {

// 使えるくり抜き・合体の段
struct BooleanStep {
    std::size_t index = 0;         // host.deforms の番号
    const Object* tool = nullptr;  // 組み合わせる形
};
// くり抜き・合体の段を持てる・段の形に使えるもの: 形のあるもの (ふつうのグループ・ライト・カメラは使えない) と、くり抜き・合体のグループ
bool can_combine(const Object& object);
// ふつうのグループ (くり抜き・合体でない)
bool is_plain_group(const Object& object);
// 散布を持てるもの: can_combine とふつうのグループ (中の形全部を 1 組にするか、1 つずつ混ぜて並べる。M2-51)。
// ふつうのグループの段は、散布とそれより後ろの変形 (並びを動かす) だけを使う
bool can_scatter(const Object& object);
// host の、有効で、組み合わせる形が使える段 (上から順)。ids: scene の id の表 (null なら順に探す)
std::vector<BooleanStep> boolean_steps(const Scene& scene, const Object& host, const SceneIds* ids = nullptr);
// host のくり抜き・合体の段のうち、tool を指すもの (オフの段も含む。先のもの)。無ければ -1
int boolean_step_of(const Object& host, std::string_view tool);
// 使えるくり抜き・合体の段が 1 つでもある
bool has_boolean_steps(const Scene& scene, const Object& host, const SceneIds* ids = nullptr);
// 段がオフのために描かない形 (親の、オフの段が指している。指しているグループ・形の中の、組み合わせに使う形も)
bool is_disabled_tool(const Scene& scene, const Object& object, const SceneIds* ids = nullptr);

// object を組み合わせに使っている親 (くり抜き・合体のグループか、くり抜き・合体の段のある形)。無ければ null
const Object* boolean_host(const Scene& scene, const Object& object, const SceneIds* ids = nullptr);

// object の面が入っている、一番外の組み合わせ (object がグループなら、その中の形の面が入っているもの)
struct StackRoot {
    const Object* object = nullptr;  // グループか形。組み合わせに入っていなければ null
    text3d::Mat4 to;                 // object の形の座標 → 組み合わせる座標 (自分が一番外なら単位行列)
};
StackRoot stack_root(const Scene& scene, const Object& object, const SceneIds* ids = nullptr);
// 組み合わせる形 (host の直接の子) の形の座標 → host の組み合わせる座標
text3d::Mat4 tool_matrix(const Object& host, const Object& tool);

// host に、直接の子 tool を組み合わせる段を足す (一番下に)。足した段の id。形の無いもの・子でないもの・
// もう段がある・段の数の上限を超えるなら空
std::string add_boolean_step(Scene& scene, std::string_view host, std::string_view tool, BooleanOp op);
// 段の数 (上限は別々: 変形は kMaxDeformers、くり抜き・合体は kMaxBooleanSteps、散布は kMaxScatterSteps)
int deform_count(const Object& host);
int boolean_step_count(const Object& host);
int scatter_step_count(const Object& host);

// 散布の段 (オンのもの)。無ければ null。root: 一番外の形かグループ (stack_root)
const Deformer* scatter_step(const Object& root);
// 形に掛ける変形の範囲 (散布があれば、その前まで)
std::span<const Deformer> shape_deforms(const Object& root);
// 段の番号 index を 1 つ上 (step < 0)・下へ動かせるか (散布はくり抜き・合体より前に置けない。ふつうのグループの変形は、使わなくなるので散布より前へ出せない。後ろへは出せる)
bool can_move_step(const Object& host, std::size_t index, int step);
// 段の番号 from を、動かした後の番号 to へ動かせるか (間の段を 1 つずつ越えたのと同じ。動かないなら false。カードの並べ替え M2-68)
bool can_move_step_to(const Object& host, std::size_t from, std::size_t to);
// 段の番号 from を番号 to へ動かす (間の段は詰める)。動かせないなら false で、何も変えない
bool move_step(Object& host, std::size_t from, std::size_t to);
// 散布の段がくり抜き・合体の段より前にあれば、最後のくり抜き・合体のすぐ後ろへ移す (読み込んだとき)。移したら true
bool order_scatter_step(Object& host);
// 散布の段を一番下に足す。足した段の id (形の無いもの・もうあるなら空)
std::string add_scatter_step(Object& host);

// host に組み合わせられるほかのオブジェクトの id (一覧の順。can_combine で、host の中へ移せて、host の段でまだ使っていないもの。
// グループでは、最後に残った「元」は選べない)
std::vector<std::string> boolean_tool_choices(const Scene& scene, const Object& host);
// tool を host の中 (子) に移して (time の時点の見た目の場所は変えない)、組み合わせる段を一番下に足す。足した段の id (できなければ空で、何も変えない)
std::string add_boolean_object(Scene& scene, std::string_view host, std::string_view tool, BooleanOp op, double time,
                               std::span<const float> controls = {});
// host の中に新しい図形を作って、組み合わせる段を一番下に足す。range: host の形の外接直方体 (オブジェクトの座標)。
// 箱・円柱・円錐は手前から奥へ貫く大きさで真ん中に、ほかは手前の面の真ん中に置く。質感は host (グループなら元の形) の側面 (無ければ前面) と同じ。
// 作った図形の id (厚みの無い図形・上限を超えるなら空)
std::string add_boolean_shape(Scene& scene, std::string_view host, BasicShapeKind kind, BooleanOp op, const text3d::Bounds& range);

// 指す形が無い・直接の子でない・前の段と同じ形を指す段を消す (形を消した・親を変えたとき、読み込んだとき)。消した数
int prune_boolean_steps(Scene& scene);

}  // namespace scene3d
