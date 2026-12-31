#pragma once
// 見た目のテスト: エディタの視点のグリッドを、描いた絵に重ねる (12/22。物の奥の線が隠れるかを確かめる)。
// プレビューの背景 (M2-66) は、描いた絵の下に敷く
//
// エディタと同じ部品 (view_grid_gpu の描き方とシェーダ、view_backdrop の敷き方、ImGui の DX11 の描き方) で、描いた絵の上へ直接描く。
#include <d3d11.h>

#include <string>

#include "scene3d/frame.hpp"
#include "scenes.hpp"
#include "view_grid_gpu.hpp"

namespace scene3d::render_test {

// 大きさ width x height の絵で、エディタの視点と同じカメラ (物の大きさは出力の枠の高さで決まる)
FrameCamera overlay_camera(const TestScene& t, int width, int height);

// target: t.scene を描いた後の絵 (描く先にできること)。depth はその絵の深度。t.background があれば下に敷き、t.view_grid ならグリッドを重ねる。
// 失敗したら error に理由
bool overlay_view(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* target, const plugin::view_grid_gpu::GridDepth& depth,
                  const TestScene& t, std::string& error);

}  // namespace scene3d::render_test
