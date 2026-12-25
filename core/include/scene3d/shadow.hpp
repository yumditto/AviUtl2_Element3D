#pragma once
// 3Dシーン core: ライトの影 (S4-6)
//
// 方式はシャドウマップ (Element 3D の Shadow Mapping と同じ考え方)。影を落とすライトごとに、ライトから見た奥行きの画像
// (1 枚 = スライス) を作り、画素ごとに「ライトとの間に物があるか」を調べる。
//   - ディレクショナル: 正射影 1 枚 (影を落とす物の範囲にぴったり合わせる)
//   - スポット・エリア: 透視 1 枚 (光の前、影を落とす物が入る角度に合わせる。エリアは前の半球)
//   - ポイント: 透視 6 枚 (立方体の 6 面。影を落とす物が無い面は作らない)
// 柔らかい影は PCSS (Fernando 2005): 調べる点からライトの方を探して遮る物の平均の奥行きを求め、
// 「光る所の大きさ × (受ける所 − 遮る物) ÷ 遮る物」の幅でぼかす。物に接している所はくっきり、離れるほどぼける。
// 横に離れた所ほど、遮る物は高くないと光を遮れない (調べる点と光る所を結ぶ円錐の外。M2-24)。離れた分だけ比べる奥行きを
// ライトの方へずらし、傾いた面が自分の影で黒ずむのを防ぐ
//
// GPU のシェーダ (plugin/render/shaders/scene.hlsl の shadow_visibility) はここの式を写したもの。式を変えるときは両方をそろえる。
// ここの CPU 版 (render_shadow_depth・shadow_visibility) は単体テストと比較画像の基準。
#include <cstdint>
#include <vector>

#include "scene3d/light.hpp"
#include "text3d/camera.hpp"
#include "text3d/mesh.hpp"

namespace scene3d {

// スライス 1 枚 (ライトから見た奥行きの画像)
struct ShadowSlice {
    text3d::Mat4 view;       // ワールド → ライトの視点 (x 右・y 下・z 奥 = 照らす向き)
    text3d::Mat4 view_proj;  // ワールド → クリップ (D3D: x 右・y 上・深度 0〜1)
    float near_z = 1.0f;
    float far_z = 1000.0f;
    // 正射影: 画像の幅 (ワールド。uv 1 = この幅)。透視: 2 × tan(画角の半分) (奥行き z で幅 z × scale)
    float scale = 1.0f;
    bool ortho = false;
    bool empty = false;  // 影を落とす物が写らない (作らない。調べると「影なし」)
    int light = 0;       // LightRig::lights の番号
    int face = 0;        // ポイントの面 (0 +X, 1 -X, 2 +Y, 3 -Y, 4 +Z, 5 -Z)。ほかは 0
};

struct ShadowPlan {
    int resolution = 2048;              // スライスの縦横 (px)
    std::vector<ShadowSlice> slices;
    std::vector<int> first;             // [ライトの番号] → 最初のスライス (-1 なら影なし)。ポイントは続く 6 枚
    std::vector<std::uint64_t> item_slices;  // [物の番号] → 描くスライス (ビット。64 枚目から先は描かない)
};

// 影を落とす・受ける物 1 つ
struct ShadowItem {
    text3d::Bounds bounds;  // ワールドの外接直方体
    bool casts = true;
    bool receives = true;
    // 厚みの無い平らな物 (床・壁の平面)。面の片側にしか影を落とさないので、向こう側に受ける物が無ければ描かない (M2-24)
    bool flat = false;
    text3d::Vec3 point;   // 面の上の点 (ワールド)
    text3d::Vec3 normal;  // 面の法線 (長さ 1、どちら向きでもよい)
};

// 影の解像度として使える値 (1024・2048・4096)。ほかの値は近い方へ
int shadow_resolution(int requested);

// 影を落とすライトのスライスを決める。影を落とす物が無いライトは影なし。
// 平らな物は、面の向こう側の受ける物に影が落ちる範囲だけをスライスに入れる。大きな床のためにスライスの範囲が広がって、
// 上に置いた物の影が粗くなるのを防ぐ
// in_air: 何も無い所にも影が見えるとき (霧。M2-54)。受ける物が無くてもスライスを作り、平らな物は、スライスの範囲が
// ほかの物だけのときの kShadowAirGrow 倍までなら全体を入れる (それより大きい床・壁は、上と同じ扱い)
ShadowPlan plan_shadows(const LightRig& rig, const std::vector<ShadowItem>& items, int resolution, bool in_air = false);
inline constexpr float kShadowAirGrow = 2.0f;

// 外接直方体 local (オブジェクトの座標) を world で動かした物。どれかの軸の厚みが 0 なら平らな物にする
ShadowItem make_shadow_item(const text3d::Bounds& local, const text3d::Mat4& world);

// 外接直方体 (オブジェクトの座標) を行列で動かした、ワールドの外接直方体
text3d::Bounds transform_bounds(const text3d::Bounds& b, const text3d::Mat4& m);
// 外接直方体がクリップの範囲 (スライスの画像) の外にあるか (8 つの角が全部同じ面の外)
bool outside_clip(const text3d::Mat4& view_proj, const text3d::Bounds& b);

// ポイントライトの面 (ライトから点への向き d の一番大きい成分の軸)
int point_face(text3d::Vec3 d);

// スライスの奥行き (保存する値 0〜1) → ライトからの奥行き (ワールド)
float shadow_linear_depth(const ShadowSlice& s, float stored);

// ---- 調べ方 (CPU 版。シェーダと同じ式) ----
// スライス 1 枚分の奥行きの画像 (resolution × resolution、行は上から。値は 0〜1、何も無い所は 1)
struct ShadowDepthMap {
    int size = 0;
    std::vector<float> depth;
};

// 三角形 (ワールド) をスライスに描いて奥行きの画像にする (テスト・比較画像用。GPU は D3D11 で描く)
void render_shadow_depth(const ShadowSlice& s, const std::vector<text3d::Vec3>& triangles, int size, ShadowDepthMap& out);

// 1 画素ごとに変える回転 (0〜1。シェーダは画面の位置から interleaved gradient noise で作る)
float shadow_noise(float px, float py);

// フィルタ (M2-24)。くっきりした影と、柔らかい影の物に接している所は 5×5 の三角の重み (比べる読み取り 9 回。粒が出ない)。
// 柔らかい影の点は、広くぼかすほど増やして粒を出さない
inline constexpr int kShadowSearchTaps = 16;     // 遮る物を探す (1 つで 4 画素)。いちばん少ないとき
inline constexpr int kShadowSearchTapsMax = 32;  // 〃 いちばん多いとき
inline constexpr float kShadowSearchTapsPerTexel = 0.25f;  // 探す半径 1 画素あたりの点の数
inline constexpr int kShadowSoftTaps = 24;       // ぼかす。いちばん少ないとき
inline constexpr int kShadowSoftTapsMax = 96;    // 〃 いちばん多いとき
inline constexpr float kShadowSoftTapsPerTexel = 2.0f;    // ぼけの半径 1 画素あたりの点の数
inline constexpr float kShadowMinRadiusTexels = 1.5f;  // ぼかしの最小の半径 (画素)。これ以下は 5×5 の三角の重み
inline constexpr float kShadowMaxRadius = 0.25f;       // ぼかしの最大の半径 (画像の幅に対する割合)
// 遮る物とみなす円錐の開き。1 = 光る所の縁まで、小さいほど低い物も遮る物とみなす。ふつうは 0.5 (1 だと、点がまばらな所で
// 影が抜ける)。傾いた面は、自分が遮る物に入らない所 (光る所の大きさ × 傾き × kShadowConeSlope) まで開く
inline constexpr float kShadowCone = 0.5f;
inline constexpr float kShadowConeSlope = 1.1f;

// 点 p (ワールド)・法線 n でライト light (plan.first が -1 でないもの) の光が届く割合 (0 = 影、1 = 届く)。
// 暗さはまだ掛けていない。maps: plan.slices と同じ並び。noise: shadow_noise の値
float shadow_visibility(const ShadowPlan& plan, const std::vector<ShadowDepthMap>& maps, const ShadeLight& light,
                        int light_index, text3d::Vec3 p, text3d::Vec3 n, float noise);

}  // namespace scene3d
