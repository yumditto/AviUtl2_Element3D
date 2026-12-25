#pragma once
// 3Dシーン core: 散布 (M2-49)。1 つの形の写しを、範囲の中に大量に並べる
//
// 「散布」はモディファイアの段 (Deformer::scatter)。写しの場所・回転・大きさは「種・写しの番号」だけで決まる
// (乱数を順に引かない) ので、数を増やしても前からある写しは動かず、保存した値から毎回同じ並びになる。
// 形は 1 つのまま、写しごとの行列だけを作る (描くのは GPU のインスタンス描画。形をメモリに並べない)。
//
// 座標: 範囲の真ん中は形のピボット (Transform::pivot)。写しはピボットのまわりに回し・拡大して、範囲の中の点へ置く。
// 「ピボットを底へ」にすると、縦 0 の範囲 (地面) に底がそろって並ぶ。
// ほかのオブジェクトの表面に置くとき (ScatterArea::Surface、M2-50) は scatter_surface.hpp。
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "text3d/camera.hpp"
#include "text3d/copies.hpp"
#include "text3d/math.hpp"

namespace scene3d {

struct DeformOp;
struct Object;
struct BuiltShape;
// シーンのオブジェクトの描く形を引く (ShapeBuilder::get_in_scene と同じ形。まだ無ければ null)
using ShapeLookup = std::function<std::shared_ptr<const BuiltShape>(const Object&)>;
using text3d::CopyList;
using text3d::CopyMatrix;

enum class ScatterArea { Box, Cylinder, Sphere, Surface };  // 直方体・円柱 (縦が軸。縦 0 なら円)・球・オブジェクトの表面
inline constexpr int kScatterAreaCount = 4;
// 表面に置くとき: 置く面の向き。All = 全部、Up = 上 (ワールド) を向いた面、Front = 置くオブジェクトの正面 (手前) を向いた面
enum class SurfaceFacing { All, Up, Front };
inline constexpr int kSurfaceFacingCount = 3;
// 表面に置くとき: 写しのどこを面に付けるか。Bottom = 底 (上が面から離れる向き)、Back = 背面 (正面が面から離れる向き)、
// Pivot = ピボット (上が面から離れる向き。底が埋まる・浮くことがある)
enum class SurfaceContact { Bottom, Back, Pivot };
inline constexpr int kSurfaceContactCount = 3;
inline constexpr int kMaxCopies = 10000;  // 1 つの散布の写しの上限

struct ScatterSettings {
    ScatterArea area = ScatterArea::Box;
    text3d::Vec3 size{800.0f, 400.0f, 800.0f};  // 範囲の横・縦・奥行き (px)。0 の向きには広げない
    bool by_density = false;                    // 数を密度で決める
    float count = 50.0f;                        // 数 (四捨五入)
    float density = 1.0f;                       // 100 px の立方体 (厚みの無い向きは 1 とみなす。表面なら 100 px の正方形) あたりの数
    float spacing = 0.0f;                       // 写しの場所 (ピボット) どうしの、一番近い間隔 (px)。入りきらない分は置かない
    int seed = 1;
    text3d::Vec3 rotation;                              // 全部の写しを同じだけ回す (度)
    text3d::Vec3 rotation_random{0.0f, 180.0f, 0.0f};  // 写しごとに ±この角度 (度) まで
    float scale_min = 80.0f;                            // 写しごとの大きさ (%)
    float scale_max = 120.0f;
    // オブジェクトの表面 (area == Surface) だけ。このときは size を使わない
    std::string surface;                             // 置くオブジェクトの id (形のあるものかグループ)
    SurfaceFacing facing = SurfaceFacing::Up;
    float slope = 60.0f;                             // facing の向きから、この角度 (度) まで傾いた面に置く (All では使わない)
    float align = 100.0f;                            // 面に沿わせる強さ (%)。100 = 面に垂直に立てる、0 = 上 (ワールド) に立てる
    SurfaceContact contact = SurfaceContact::Bottom;
    float lift = 0.0f;                               // 面から離す高さ (px。負で埋める)
    bool on_surface() const { return area == ScatterArea::Surface; }
};
const char* scatter_area_label(ScatterArea area);  // 直方体・円柱・球・オブジェクトの表面

// 置こうとする数 (0〜kMaxCopies)。間隔のために入りきらなければ、できる写しはこれより少ない。
// 表面に密度で置くときは、面の広さで決まるのでここでは分からない (0)
int scatter_target(const ScatterSettings& s);
// 密度で決まる数 (上限を掛ける前)。表面に置くときは 0
double scatter_density_count(const ScatterSettings& s);

// 写しの行列 (ピボット pivot のまわり。px)
std::vector<CopyMatrix> scatter_matrices(const ScatterSettings& s, const text3d::Vec3& pivot);

// 散布より後ろの変形を写しに掛ける: 写しのピボットの場所を動かし、そこでの向きと大きさの変わり方に合わせて回す・拡大する
// (写し 1 つずつの形は曲げない)。eps: 変わり方を求めるときにずらす距離
void deform_copies(std::span<CopyMatrix> copies, std::span<const DeformOp> ops, const text3d::Vec3& pivot, float eps);

struct SurfaceRequest;  // scatter_surface.hpp

// 写し全部を求める値。形の座標 (描く座標) の行列にして返す
struct CopyRequest {
    ScatterSettings settings;
    text3d::Vec3 pivot;
    std::vector<DeformOp> ops;  // 散布より後ろの変形 (ピボットと同じ座標)
    float eps = 1.0f;
    text3d::Mat4 to;            // 形の座標 → ピボットの座標
    std::shared_ptr<const SurfaceRequest> surface;  // オブジェクトの表面に置くとき (area == Surface なら要る)
};
// 同じ値なら前に作った並びを返す (最近の分だけ覚えておく。どのスレッドからでも呼べる)
std::shared_ptr<const CopyList> make_copies(const CopyRequest& request);
// 先頭の count 個だけにした並び (count 以下ならそのまま)。make_copies と同じく、前に作ったものがあれば返す
std::shared_ptr<const CopyList> first_copies(std::shared_ptr<const CopyList> copies, std::size_t count);

}  // namespace scene3d
