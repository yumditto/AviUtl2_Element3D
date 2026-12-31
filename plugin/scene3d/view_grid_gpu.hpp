#pragma once
// 3Dシーン エディタ: 視点のグリッドを物の奥行きで隠す (12/22 ゆむさん「物の方が手前なのにグリッドが貫通して見える」)
//
// グリッドは ImGui で視点の絵の上に描く (描画の本体には出さない)。線の頂点の uv に奥行き (クリップ座標の z / w。
// 画面の上で線形なので、頂点の間でそのまま補間してよい) を入れ、専用のピクセルシェーダで、最後に描いた絵の深度
// (SceneRenderer::depth_view) より奥の所を描かない。描画側 (シェーダ・質感) には手を入れない。
//   begin() で「このシェーダに切り替える」コールバックを積み、quad() で線を足し、end() で元に戻すコールバックを積む。
//   深度はコールバックの時 (ImGui を描く時) に取り直すので、その間に視点を描き直しても今の深度を使う。
// シェーダが作れなければ ready() が false (今まで通り ImGui の線で重ねる)。
#include <d3d11.h>

#include <functional>

#include "imgui.h"
#include "d3d_renderer.hpp"
#include "scene3d/frame.hpp"

namespace scene3d::plugin::view_grid_gpu {

// 今出している視点の絵の深度
struct GridDepth {
    text3d::win::DepthView view;
    bool kept = false;  // 先読みで残した奥行き (picture_keeper.hpp)
};
// device: エディタのデバイス。depth: 今出している絵の深度を返す (コールバックの時に呼ぶ)
bool init(ID3D11Device* device, std::function<GridDepth()> depth);
void shutdown();
bool ready();

// pos・size: 視点の絵の場所と大きさ (ImGui の座標)。near_z・far_z: 視点のカメラの近く・遠くの面
void begin(ImDrawList* dl, ImVec2 pos, ImVec2 size, float near_z, float far_z, float line_width);
// 線 1 本 (画面の a → b。depth はクリップ座標の z / w)。幅は begin の line_width + 1 px (縁はなめらかに薄く)
void line(ImDrawList* dl, ImVec2 a, float depth_a, ImVec2 b, float depth_b, ImU32 col);
void end(ImDrawList* dl);

// 床 (y = 0) のグリッドと X・Z の軸を描く (セルの幅は注視点までの距離、真ん中は注視点の下)。
// ready() なら物の奥の線は隠し、そうでなければ ImGui の線で重ねる。line_width: 線の太さ (ImGui の座標の px)。
// dark: 明るい背景の上なので、暗い線にする (M2-66)。エディタの視点と見た目のテスト (view_grid) が同じ描き方を使う
void draw(ImDrawList* dl, ImVec2 pos, ImVec2 size, const FrameCamera& cam, float line_width, bool dark = false);

}  // namespace scene3d::plugin::view_grid_gpu
