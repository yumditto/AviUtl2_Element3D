#pragma once
// 3Dテキスト コア: 光線が最初に当たる三角形を速く探す木 (BVH。レイトレーシング。M2-34。docs/m2-raytracing.md)
//
// 木は 2 段にする。
//   - 形の木 (RayMesh): 形 1 つの三角形を、形の座標で。形が変わったときだけ作る
//   - 物の木 (build_bvh を物の外接直方体に): 置いてある物を、ワールドで。毎フレーム作る (物の数だけなので速い)
// 物を動かす・カメラを回すだけなら、形の木は前のものを使い回せる。
//
// 構造体の並びは raytrace.hlsl の StructuredBuffer と同じ。木をたどる手順 (trace_ray) も同じものがシェーダにある。
// 変えるときは両方をそろえる (CPU 側は単体テストと、エディタで物を選ぶような使い道のため)
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include "text3d/camera.hpp"
#include "text3d/math.hpp"
#include "text3d/mesh.hpp"
#include "text3d/outline.hpp"

namespace text3d {

// ---- 木 ----

// 子への番号 (link): 一番上のビットが立っていれば葉で、続く 3 ビット = 三角形 (物) の数 − 1、残り = 最初の番号。
// 立っていなければ節の番号
inline constexpr std::uint32_t kBvhLeaf = 0x80000000u;
inline constexpr int kBvhCountShift = 28;
inline constexpr std::uint32_t kBvhFirstMask = (1u << kBvhCountShift) - 1u;
inline constexpr int kBvhMaxLeaf = 8;  // 葉 1 つに入れられる数の上限 (3 ビット)

// 節 1 つ (64 バイト)。子 2 つの外接直方体を親が持つ (1 回読めば両方を調べられる)
struct BvhNode {
    Vec3 lo0;
    std::uint32_t link0 = kBvhLeaf;
    Vec3 hi0;
    std::uint32_t link1 = kBvhLeaf;
    Vec3 lo1;
    std::uint32_t pad0 = 0;
    Vec3 hi1;
    std::uint32_t pad1 = 0;
};
static_assert(sizeof(BvhNode) == 64);

struct Bvh {
    std::vector<BvhNode> nodes;        // [0] が根。中身が空でも 1 つはある (どの光線も当たらない)
    std::vector<std::uint32_t> order;  // 葉の並びの i 番目 = boxes[order[i]]
    int depth = 0;                     // 根から一番深い葉までの節の数
};
// 深さの上限。シェーダのスタック (raytrace.hlsl の STACK_SIZE) に収めるため、超えそうな所は数で半分に分ける
inline constexpr int kMeshBvhDepth = 32;
inline constexpr int kSceneBvhDepth = 18;  // 写し (散布 M2-49) が何万個あっても入る深さ
// 外接直方体の集まりから木を作る (分け方は表面積の見積もり = SAH。数の多い形はコアに分けて作るが、結果は変わらない)
Bvh build_bvh(std::span<const Bounds> boxes, int leaf_size, int max_depth);

// ---- 形 ----

// 三角形 1 つの、当たりを調べる値 (48 バイト)。face・letter は GPU の頂点と同じ値 (面の種類と透明度・文字列での位置)、
// range = 範囲ごとの質感の番号 + 1 (読み込んだモデル。0 なら face の面の枠)
struct RayTriangle {
    Vec3 v0;
    std::uint32_t face = 0;
    Vec3 e1;  // v1 - v0
    std::uint32_t letter = 0;
    Vec3 e2;  // v2 - v0
    std::uint32_t range = 0;
};
static_assert(sizeof(RayTriangle) == 48);

// 三角形 1 つの、当たった後に読む値 (32 バイト)
struct RayCorners {
    std::array<std::uint32_t, 3> normal{};  // 頂点の法線 (pack_direction)
    std::array<std::uint32_t, 3> rest{};    // 動かす前の位置の xy (pack_half2)。文字のグラデーションに使う
    std::array<std::uint32_t, 2> box{};     // 文字の外接矩形の lo・hi (pack_half2)
};
static_assert(sizeof(RayCorners) == 32);

// 形を作る元の三角形 1 つ (頂点の順は mesh.hpp の規約 = 表から見て時計回り)
struct RaySource {
    std::array<Vec3, 3> position;
    std::array<Vec3, 3> normal;
    std::array<Vec2, 3> rest;
    Vec2 box_lo, box_hi;
    std::uint32_t face = 0;
    std::uint32_t letter = 0;
    std::uint32_t range = 0;
};

struct RayMesh {
    std::vector<BvhNode> nodes;
    std::vector<RayTriangle> triangles;  // 葉の並び
    std::vector<RayCorners> corners;     // triangles と同じ並び
    Bounds bounds;                       // 三角形が無ければ min > max
    bool empty() const { return triangles.empty(); }
};
// count 個の三角形から作る。source(i) は何度も、別々のスレッドから呼ばれる。面積の無い三角形・数でない頂点は除く
RayMesh build_ray_mesh(std::size_t count, const std::function<RaySource(std::size_t)>& source);

// ---- 物 ----

// 置いてある物 1 つ (64 バイト)。node_base・triangle_base = つないだ配列の中での、この物の形の始まり
struct RayInstance {
    std::array<std::array<float, 4>, 3> to_object{};  // ワールド → 形の座標
    std::uint32_t node_base = 0;
    std::uint32_t triangle_base = 0;
    std::uint32_t material_base = 0;  // 質感の表の中での始まり
    std::uint32_t flags = 0;          // kRay〜
};
static_assert(sizeof(RayInstance) == 64);
inline constexpr std::uint32_t kRayTextEffects = 1u;     // 文字の質感の効果 (グラデーションなど) を当てる物
inline constexpr std::uint32_t kRayCastsShadow = 2u;     // 影を落とす
inline constexpr std::uint32_t kRayReceivesShadow = 4u;  // 影を受ける
inline constexpr std::uint32_t kRayEffectsShift = 8u;    // これより上のビット: 文字の質感の効果の組の番号 (M2-79。scene.hlsl の effect_table)

// 行列を入れる。つぶれていて (大きさ 0 など) 逆行列が無ければ false (この物には当たらない)
bool set_instance_transform(RayInstance& instance, const Mat4& world);
// 行列で動かした外接直方体
Bounds transform_bounds(const Mat4& world, const Bounds& b);

// 光線で調べる全部。nodes = 物の木 (top_nodes 個) + 物の形の木をつないだもの
struct RaySceneView {
    std::span<const BvhNode> nodes;
    std::span<const RayTriangle> triangles;
    std::span<const RayInstance> instances;
};

// 当たった所。t: 向きの長さを 1 とした距離 (向きの長さが 1 でなければその倍数)、u・v: v1・v2 の重み
struct RayHit {
    float t = 0.0f;
    std::uint32_t instance = 0xffffffffu;  // 当たらなければ 0xffffffff
    std::uint32_t triangle = 0;            // つないだ配列の中の番号
    float u = 0.0f;
    float v = 0.0f;
    bool hit() const { return instance != 0xffffffffu; }
};
struct RayStats {
    int nodes = 0;      // 調べた節の数
    int triangles = 0;  // 調べた三角形の数
};
// origin から direction へ進み、t_min より先・t_max より手前で最初に当たる所 (表・裏どちらにも当たる)。
// shadow = true なら影を調べる: 影を落とす物 (kRayCastsShadow) だけを見て、最初に見つかった所で終える
RayHit trace_ray(const RaySceneView& scene, Vec3 origin, Vec3 direction, float t_min, float t_max, bool shadow = false,
                 RayStats* stats = nullptr);

// 当たった三角形の、外向きの法線 (ワールド。長さ 1)。頂点の順から
Vec3 ray_face_normal(const RayInstance& instance, const RayTriangle& triangle);
// 頂点の法線をならしたもの (ワールド。長さ 1)
Vec3 ray_smooth_normal(const RayInstance& instance, const RayCorners& corners, float u, float v);

// ---- 詰め方 ----

// 単位ベクトルを 32 ビットに (正八面体に写して 16 ビットずつ。ずれは 0.003 度ほど)
std::uint32_t pack_direction(Vec3 d);
Vec3 unpack_direction(std::uint32_t bits);
// 2 つの数を半精度で 32 ビットに (下 16 ビットが x)
std::uint32_t pack_half2(Vec2 v);
Vec2 unpack_half2(std::uint32_t bits);

}  // namespace text3d
