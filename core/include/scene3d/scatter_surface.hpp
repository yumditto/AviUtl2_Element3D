#pragma once
// 3Dシーン core: 散布でほかのオブジェクトの表面に置く (M2-50)
//
// 場所の選び方: 置くオブジェクトの三角形を面積の順に並べた表から、「種・写しの番号」で決まる 1 点を選ぶ。
//   - 表は変形する前の形で作り、選んだ所だけを変形する。置くオブジェクトを動かす・回す・曲げても、写しは同じ所に付いていく
//     (形そのものが変わると、並びも変わる)
//   - 面の向き・間隔に合わない番号は飛ばす (ほかの写しは動かない)
//
// 座標: 計算は「置く座標」= 置くオブジェクトのピボットが原点で、位置と回転を除いた (拡大率は掛けた) 座標でする。
// 置くオブジェクトを動かしても回しても、選び直さずに行列を掛け直すだけで済む。間隔・面からの高さ・密度の px は、
// 置くオブジェクトと散らす物の一番近い共通の親 (無ければワールド) の大きさで測る。
//
// 写しの向き: 形を「立てた向き」(上が -y) にそろえてから、面に垂直な向きへ最小の回転で起こす。面に沿った向き (回り方) は
// 置くオブジェクトの向きに付いていく。散らす物自身の拡大率と回転は使い、位置と、親の回転は使わない。
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/deform.hpp"
#include "scene3d/scatter.hpp"
#include "scene3d/scene.hpp"
#include "scene3d/shape.hpp"
#include "text3d/camera.hpp"
#include "text3d/copies.hpp"

namespace scene3d {

const char* surface_facing_label(SurfaceFacing facing);     // すべて・上・正面
const char* surface_contact_label(SurfaceContact contact);  // 底・背面・ピボット

// host の写しを target の表面に置けるか。形のあるもの・くり抜き・合体のグループ・ふつうのグループ (中の形全部) に置ける。
// 自分・自分の中のもの・自分と組み合わせている形・散布してあるもの (写しの上には置けない) は使えない。
// host も一緒に散らすグループの中のもの (散らす木の、幹に置く葉など) は使える (M2-51)
bool can_scatter_on(const Scene& scene, const Object& host, const Object& target, const SceneIds* ids = nullptr);
// host の散布の設定 s が指す、置けるオブジェクト。無い・置けないなら null (元の 1 つだけを描く)
const Object* scatter_surface_object(const Scene& scene, const Object& host, const ScatterSettings& s, const SceneIds* ids = nullptr);
// 置けるオブジェクトの id (一覧の順)
std::vector<std::string> scatter_surface_choices(const Scene& scene, const Object& host);
// どれかの散布が表面を使っているオブジェクトの id (オンの段だけ)。隠していても形が要る
std::vector<std::string_view> scatter_surface_ids(const Scene& scene);

// 置く面 1 つ分
struct SurfacePiece {
    std::shared_ptr<const BuiltShape> shape;
    text3d::Mat4 to;    // 形の座標 → 置く座標
    DrawDeform deform;  // 描くときに掛ける変形
};

// 表面に置くために、シーンから集めた値
struct SurfaceRequest {
    std::vector<SurfacePiece> pieces;
    std::optional<text3d::Mat4> carry;  // 置く座標 → 散らす物のピボットの座標 (px)。拡大率 0 で見えないなら無い
    text3d::Mat3 posed;        // ピボットの座標 (px) → 立てた向き (上が -y。散らす物の回転・拡大率と、散布の「回転」を掛けたもの)。所の向きの前に掛ける
    text3d::Vec3 up{0.0f, -1.0f, 0.0f};     // ワールドの上 (置く座標)
    text3d::Vec3 front{0.0f, 0.0f, -1.0f};  // 置くオブジェクトの正面 (置く座標)
};
// target は scatter_surface_object の結果。形がまだ無いものは入れない。host の形は見ない
std::shared_ptr<const SurfaceRequest> make_surface_request(const Scene& scene, const Object& host, const ScatterSettings& s,
                                                           const Object& target, const ShapeLookup& shape_of, const SceneIds* ids = nullptr);
// 置く面全部を囲む外接直方体 (散らす物のピボットの座標)。面が無ければ nullopt
std::optional<text3d::Bounds> surface_bounds(const SurfaceRequest& r);

// 写しを置く所 (置く座標)。r.carry は使わない
std::vector<CopySpot> surface_spots(const ScatterSettings& s, const SurfaceRequest& r);
// 同じく、散らす物のピボットの座標へ移したもの。置く座標での並びは作り置く
std::vector<CopySpot> carried_surface_spots(const ScatterSettings& s, const SurfaceRequest& r);

}  // namespace scene3d
