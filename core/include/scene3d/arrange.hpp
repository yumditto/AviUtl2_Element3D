#pragma once
// 3Dシーン core: 吸着 (ほかのオブジェクトの角・面に付ける) と整列 (揃える・等間隔) (S4-3)
//
// どちらもオブジェクトの形の外接直方体 (オブジェクトの座標) とワールド行列だけで決める (三角形は調べない)。
// 調べるのはオブジェクト 1 つにつき点 15 個・面 6 枚なので、ドラッグ中に毎回呼んでも軽い。
// 結果は「ワールドで動かす量」。親の座標へ直すのはエディタ (gizmo.hpp の parent_linear の逆)。
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

#include "scene3d/frame.hpp"
#include "text3d/camera.hpp"
#include "text3d/mesh.hpp"
#include "text3d/outline.hpp"

namespace scene3d {

// 形の外接直方体 (オブジェクトの座標) とワールド行列。形の無いものは min = max = ピボットにする
struct Body {
    text3d::Mat4 world;
    text3d::Bounds bounds{};
};

// ワールドの軸に平行な外接直方体 (8 つの角を囲む)
text3d::Bounds world_bounds(const Body& body);

// 吸い付く点 (ワールド): 中心・8 つの角・6 つの面の中心 の 15 個
std::vector<text3d::Vec3> snap_points(const Body& body);

enum class SnapKind { None, Point, Face };
struct SnapResult {
    SnapKind kind = SnapKind::None;
    text3d::Vec3 at{};      // 吸い付いた先 (ワールド。点ならその点、面なら視線が当たった所)
    text3d::Vec3 normal{};  // 面の向き (面のとき。視点の側)
    text3d::Vec3 offset{};  // 動かしている物に足す量 (ワールド)
};

// 動かしている物 moved (今の位置) を、ほかの物 others の角・面に吸い付かせる量。
// - 点: マウス (視点の px) から radius_px 以内に写るほかの物の点があれば、moved の点のうち一番近いものをそこへ合わせる
// - 面: 点が無く、マウスの下にほかの物の面があれば、moved をその面に接するように置く
//   (moved の外接直方体で面の向きに一番奥の角を面の上に。軸が無ければ grab (つかんでいる点) を視線の当たった所へ滑らせる)
// axis: 軸で動かしているとき (ワールド、長さ 1)。その向きにしか動かさない (面が軸とほぼ平行なら吸い付かない)
SnapResult snap_to_bodies(const Body& moved, std::span<const Body> others, const FrameCamera& camera, float width,
                          float height, text3d::Vec2 mouse, float radius_px, text3d::Vec3 grab,
                          const text3d::Vec3* axis = nullptr);

// 揃える: 各物の外接直方体 (ワールド) の axis (0 = X・1 = Y・2 = Z) の 最小・中央・最大 を同じ値にする
enum class AlignEdge { Min, Center, Max };
// 合わせる値は anchor (物の番号) のもの。無ければ全部を囲む範囲のもの。戻り: 物ごとの axis の向きへの移動量
std::vector<float> align_offsets(std::span<const text3d::Bounds> boxes, int axis, AlignEdge edge,
                                 std::optional<std::size_t> anchor = std::nullopt);

// 等間隔: axis の向きに並んだ順 (中心の位置) で、両端の物は動かさずに間の物を並べ直す。3 つ未満なら動かさない
enum class Spacing {
    Centers,  // 中心の間を同じに
    Gaps,     // 隣どうしの隙間 (外接直方体の間) を同じに
};
std::vector<float> distribute_offsets(std::span<const text3d::Bounds> boxes, int axis, Spacing mode);

}  // namespace scene3d
