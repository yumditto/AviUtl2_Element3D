#pragma once
// 3Dシーン core: シーンの中の形ごとの、散布の写し (M2-49〜51)
//
// 1 つの形に掛かる散布は、内側から順に
//   1. 自分か、自分を組み合わせている一番外の形・くり抜き・合体のグループ (stack_root) の散布
//   2. それを囲む、ふつうのグループの散布 (M2-51)
// で、全部を掛け合わせる (葉を散らした木を、さらに散らせる)。グループの写しは、グループの座標での行列を、中の形ごとの座標へ直して使う。
//
// 混ぜるとき (ScatterSettings::mix) は、写しの番号ごとに、グループの直接の子から 1 つを選ぶ。選ばれた子は、グループの中での
// 位置を使わず、自分のピボットを写しの場所へ持っていく (向きと大きさは使う)。
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "scene3d/scatter.hpp"
#include "scene3d/scene.hpp"
#include "text3d/mesh.hpp"

namespace scene3d {

// 混ぜるときに選ばれる、group の直接の子 (一覧の順)。中に形のあるものだけ。隠していても入る (選ばれた所が空く)
std::vector<const Object*> mix_choices(const Scene& scene, const Object& group, const SceneIds* ids = nullptr);

// 散布の「プレビューの数」を 100% に戻す (出力・プリセットの小さな絵のように、写しを全部描くとき。M2-53)
void draw_all_copies(Scene& scene);

// 1 フレームの間、写しを引く。散布を持つ物ごとの値 (置く面・面に付ける所) は 1 回だけ集める。scene・ids が変わらない間だけ使う
class SceneCopies {
public:
    // shape_of: 表面に置く散布 (M2-50) が、置く面と、面に付ける所を求めるのに使う (空なら、表面に置く散布は無いものとする)
    SceneCopies(const Scene& scene, ShapeLookup shape_of, const SceneIds* ids = nullptr);
    ~SceneCopies();
    SceneCopies(const SceneCopies&) = delete;
    SceneCopies& operator=(const SceneCopies&) = delete;

    // object の形 mesh (描く形) の写し: 形の座標で、変形した後・ワールド行列の前に掛ける行列。散布が無ければ null (そのまま 1 つ描く)。
    // stop を渡すと、stop より内側の散布だけ (stop 自身の散布も入れない)。
    // 「プレビューの数」(ScatterSettings::preview) の分だけにする (描くものと、クリックで当てるもの)
    std::shared_ptr<const CopyList> get(const Object& object, const text3d::TextMesh& mesh, const Object* stop = nullptr);
    // 「プレビューの数」を使わずに全部。下の 2 つも、枠や整列の場所がプレビューの数で変わらないように全部
    std::shared_ptr<const CopyList> get_all(const Object& object, const text3d::TextMesh& mesh, const Object* stop = nullptr);
    // 組み合わせた形 (root = 一番外の形かグループ。range: 変形の範囲) の写し。組み合わせる座標の行列
    std::shared_ptr<const CopyList> get_stack(const Object& root, const text3d::Bounds& range, const Object* stop = nullptr);
    // 描いたときの外接直方体 (形の座標。変形・写しを含む)
    text3d::Bounds drawn_bounds(const Object& object, const text3d::TextMesh& mesh, const Object* stop = nullptr);

    // host の散布で置けた数 (混ぜるときは合計。「プレビューの数」を使わない数)。形のあるものは get の後で呼ぶ (後ろの変形の範囲が、形の大きさで決まるため)。散布が無い・表面に置く物が無いなら 0
    std::size_t placed(const Object& host);
    // 直前の get・get_all・get_stack・drawn_bounds で、掛け合わせた数が kMaxNestedCopies を超えたので切ったか
    bool cut() const { return cut_; }

private:
    struct Host;
    const Host& host(const Object& o, const text3d::Bounds* range);
    float lowest(const Object& host, const Object& within, const text3d::Vec3& down, const text3d::Vec3& from);
    std::shared_ptr<const CopyList> find(const Object& object, const text3d::TextMesh& mesh, const Object* stop, bool all);
    std::shared_ptr<const CopyList> collect(const Object& root, const text3d::Mat4& to, const text3d::Bounds& range, const Object* object, const Object* stop, bool all);

    const Scene& scene_;
    ShapeLookup shape_of_;
    const SceneIds* ids_;
    std::unordered_map<const Object*, std::unique_ptr<Host>> hosts_;
    bool cut_ = false;
};

}  // namespace scene3d
