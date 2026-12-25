#pragma once
// 3Dシーン M2-37: クリスタルを通ったライトの光 (集光模様と色の付いた影。docs/m2-crystal.md)
//
// ライトから格子に並べた光の束を飛ばし、クリスタルの中の屈折・反射をたどって、ガラスでない面に落ちた所へ明るさを足す。
// 束は「隣の束とどれだけ離れているか」(光線の微分) を一緒に運び、落ちた所でその大きさ・形の点として描く。広がれば薄く、
// 集まれば明るくなり、束どうしのすき間も重なりも出ない。くじを使わないので粒が出ない。
//
// 結果の絵 (集光の絵) はライトから見た写真で、値 = 届いた光 ÷ 何も遮らないときの光 (赤・緑・青)。まっすぐ通り抜けた所は
// ガラスの色そのもの (色の付いた影) になる。面を照らすときは「影の割合 + この値」をライトの光に掛ける。
//
// caustics.hlsl はここの式を写したもの。変えるときは両方をそろえる。
#include <array>
#include <cstdint>
#include <functional>
#include <vector>

#include "text3d/bvh.hpp"
#include "text3d/camera.hpp"
#include "text3d/math.hpp"
#include "text3d/outline.hpp"

namespace text3d {

// ---- 品質 ----

struct CausticQuality {
    int photons = 0;      // 格子の束の数のめやす (ライト 1 つ)
    int map = 1024;       // 集光の絵の縦横 (px)
    int rays = 8;         // 束 1 つが面に当たる回数の上限
    float least = 0.1f;   // これより弱い枝はたどらない
};
// level: crystal_light.hpp の kCrystalStandard など。moving: エディタで動かしている途中。frames: 集光の絵を作るライトの数
CausticQuality caustic_quality(int level, bool moving, int frames);

// ---- ライトから見た写真 ----

// 絵の点 (x, y) (−1〜1、上が +) を通る光は、origin + right·x + up·y から dir の向き (ortho)、
// または origin から dir + right·x + up·y の向き (透視。長さは奥行き 1 あたり)
struct CausticFrame {
    Mat4 view_proj;  // ワールド → クリップ (D3D)
    bool ortho = false;
    Vec3 origin, dir, right, up;
    float near_z = 1.0f, far_z = 1000.0f;
    Vec2 lo{-1.0f, -1.0f}, hi{1.0f, 1.0f};  // クリスタルが写る範囲。束はここから飛ばす
};
// view: ワールド → ライトの視点 (x 右・y 下・z 奥)。area_lo〜area_hi: 絵に写す範囲 (ortho は視点の座標、透視は奥行き 1 の面)、
// glass_lo〜glass_hi: そのうちクリスタルが写る範囲
CausticFrame make_caustic_frame(const Mat4& view, Vec3 eye, bool ortho, Vec2 area_lo, Vec2 area_hi, Vec2 glass_lo, Vec2 glass_hi,
                                float near_z, float far_z);
// 束の格子 (横・縦の数)。絵の画素で正方形に近い升にする
struct CausticGrid {
    int x = 0, y = 0;
};
CausticGrid caustic_grid(const CausticFrame& frame, int photons);

// ---- 光の束 ----

struct PhotonBeam {
    Vec3 p, d;                 // 場所・進む向き (長さ 1)
    std::array<Vec3, 3> dp{};  // 隣の束との場所の差。[0]・[1] = 格子の横・縦の隣、[2] = 屈折率のずれ (分散の値) 1 あたり
    std::array<Vec3, 3> dd{};  // 〃 向きの差
    float width = 0.0f;        // ライトの大きさ・面の粗さで広がった半径 (px)
    float spread = 0.0f;       // 進む長さあたりの広がり (rad)
};
// 絵の点 (x, y) から出る束。cell: 升の大きさ (絵の座標)。light_radius: 光る所の半径 (ortho は tan、透視は px)
PhotonBeam emit_photon(const CausticFrame& frame, Vec2 at, Vec2 cell);
// t 進んで、面 (向き face_n) の上へ。差も面の上に落とす
void photon_travel(PhotonBeam& b, float t, Vec3 face_n);
// 三角形の上で場所が dp だけずれたときの、なめらかな法線の変わり方 (dn)。平らな面なら 0
std::array<Vec3, 3> photon_bend(const PhotonBeam& b, const RayInstance& instance, const RayTriangle& triangle, const RayCorners& corners, float u, float v,
                                float side);
// 面 (d と向かい合う法線 n) での反射・屈折。reflected: はね返る割合 (全反射なら 1)
PhotonBeam photon_reflect(const PhotonBeam& in, Vec3 n, const std::array<Vec3, 3>& dn, float roughness);
PhotonBeam photon_refract(const PhotonBeam& in, Vec3 n, const std::array<Vec3, 3>& dn, float ior, float dispersion, bool leaving, float roughness,
                          float& reflected);

// ---- 落ちた所の点 ----

// 絵の画素の座標での点。明るさは kernel(q) = (1 − |q|²)³ の山で、q は点の中心からの位置を axes で割ったもの:
// 位置 = center + (axes[0]·q.x, axes[1]·q.x + axes[2]·q.y)。color は全部足した量が、束の光の量 ÷ 画素 1 つの光の量になる高さ
struct CausticSplat {
    Vec2 center;
    std::array<float, 3> axes{};  // 下三角の行列 (xx, yx, yy)
    Vec3 color;
    Vec2 fan;  // 分散: 屈折率のずれ 1 あたりの、中心のずれ (px)。0 なら分けない
};
inline constexpr float kSplatReach = 1.761f;       // 山の半径 (升の大きさの倍数)。これより大きければ、並べたときのむらは 1% ほど
inline constexpr float kSplatLeast = 1.35f;        // 山の半径の下限 (絵の画素)
inline constexpr float kSplatMost = 48.0f;         // 上限
inline constexpr int kSplatTaps = 6;               // 分散で分ける数 (crystal_light.hpp の kCrystalTaps と同じ)
// 落ちた束を点にする。写らない所なら false。weight: 束の光の色、size: 絵の縦横 (px)
bool caustic_splat(const CausticFrame& frame, const PhotonBeam& b, Vec2 from, Vec2 cell, Vec3 weight, int size, float dispersion, CausticSplat& out);
// 点の、画素の中心 at (px) での明るさ
Vec3 splat_light(const CausticSplat& s, Vec2 at);

// ---- 影だけの床 ----

// 「影だけ」の物は光線で調べる形に入っていないので、ライトから見た奥行きの絵で、束が面に当たる所を探す。
// depth: 絵の座標 (−1〜1、上が +) → 面の奥行き (視点の z。何も無ければ無限大)。当たる所までの長さを返す。無ければ負の値
float meet_depth(const CausticFrame& frame, Vec3 p, Vec3 d, const std::function<float(Vec2)>& depth);

// ---- 全部をたどる (CPU。単体テスト用。シェーダの csphotons と同じ手順) ----

// 当たった面の性質
struct PhotonSurface {
    bool glass = false;
    Vec3 color{1.0f, 1.0f, 1.0f};  // 基本色
    float enter = 1.0f;            // 透過 × (1 − 金属)
    float ior = 1.5f;              // 屈折の強さを掛けた後
    float dispersion = 0.0f;       // 〃
    bool volume = false;           // 通った長さで染まる (厚みが 0 より大きい)。でなければ、入る面で 1 回だけ染まる
    float roughness = 0.0f;
};
struct PhotonScene {
    RaySceneView rays;
    std::span<const RayCorners> corners;
    std::function<PhotonSurface(const RayHit&)> surface;
};
// 束 1 つを、ガラスでない面に落ちるまでたどる。落ちた点を splats に足す
void trace_photon(const PhotonScene& scene, const CausticFrame& frame, Vec2 at, Vec2 cell, float light_radius, const CausticQuality& quality,
                  std::vector<CausticSplat>& splats);
// 格子の束を全部飛ばして集光の絵 (quality.map × quality.map、行は上から) を作る
std::vector<Vec3> render_caustics(const PhotonScene& scene, const CausticFrame& frame, float light_radius, const CausticQuality& quality);

}  // namespace text3d
