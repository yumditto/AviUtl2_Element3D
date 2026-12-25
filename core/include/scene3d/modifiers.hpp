#pragma once
// 3Dシーン core: 形のモディファイアの「くり抜き・合体」の段 (M2-46)
//
// Object::deforms (右の設定の「モディファイア」) は、変形と「くり抜き・合体」の段を好きな順に並べたもので、上から順に掛ける。
// くり抜き・合体の段は、このオブジェクトの直接の子を 1 つ指す (Deformer::object)。その子を今までの形から 引く・足す・重なりだけ残す。
//   - 1 つの子は 1 つの段だけで使う (同じ子を指す段が 2 つあれば先のもの)
//   - 隠した子・出す範囲の外の子は「無いもの」として扱う (くり抜き・合体のグループと同じ)
//   - 段がオフなら組み合わせず、その子も描かない
// 描く形は、くり抜き・合体のグループと同じく「入れた形ごとの、残った面」に分ける (shape.hpp の BooleanShapes)。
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
// host (形のあるもの) の、有効で、組み合わせる形が使える段 (上から順)。ids: scene の id の表 (null なら順に探す)
std::vector<BooleanStep> boolean_steps(const Scene& scene, const Object& host, const SceneIds* ids = nullptr);
// host のくり抜き・合体の段のうち、tool を指すもの (オフの段も含む。先のもの)。無ければ -1
int boolean_step_of(const Object& host, std::string_view tool);
// 使えるくり抜き・合体の段が 1 つでもある
bool has_boolean_steps(const Scene& scene, const Object& host, const SceneIds* ids = nullptr);
// 段がオフのために描かない形 (親の、オフの段が指している)
bool is_disabled_tool(const Scene& scene, const Object& object, const SceneIds* ids = nullptr);

// object を組み合わせに使っている親 (くり抜き・合体のグループか、くり抜き・合体の段のある形)。無ければ null
const Object* boolean_host(const Scene& scene, const Object& object, const SceneIds* ids = nullptr);

// object の面が入っている、一番外の組み合わせ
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
// 段の数 (上限は別々: 変形は kMaxDeformers、くり抜き・合体は kMaxBooleanSteps)
int deform_count(const Object& host);
int boolean_step_count(const Object& host);

// host に組み合わせられるほかのオブジェクトの id (一覧の順。形があり、host の中へ移せて、host の段でまだ使っていないもの)
std::vector<std::string> boolean_tool_choices(const Scene& scene, const Object& host);
// tool を host の中 (子) に移して (time の時点の見た目の場所は変えない)、組み合わせる段を一番下に足す。足した段の id (できなければ空で、何も変えない)
std::string add_boolean_object(Scene& scene, std::string_view host, std::string_view tool, BooleanOp op, double time,
                               std::span<const float> controls = {});
// host の中に新しい図形を作って、組み合わせる段を一番下に足す。range: host の形の外接直方体 (オブジェクトの座標)。
// 箱・円柱・円錐は手前から奥へ貫く大きさで真ん中に、ほかは手前の面の真ん中に置く。質感は host の側面 (無ければ前面) と同じ。
// 作った図形の id (厚みの無い図形・上限を超えるなら空)
std::string add_boolean_shape(Scene& scene, std::string_view host, BasicShapeKind kind, BooleanOp op, const text3d::Bounds& range);

// 指す形が無い・直接の子でない・前の段と同じ形を指す段を消す (形を消した・親を変えたとき、読み込んだとき)。消した数
int prune_boolean_steps(Scene& scene);

}  // namespace scene3d
