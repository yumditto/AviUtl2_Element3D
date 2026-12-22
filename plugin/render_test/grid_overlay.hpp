#pragma once
// 見た目のテスト: エディタの視点のグリッドを、描いた絵に重ねる (12/22。物の奥の線が隠れるかを確かめる)
//
// エディタと同じ部品 (view_grid_gpu の描き方とシェーダ、ImGui の DX11 の描き方) で、描いた絵の上へ直接描く。
#include <d3d11.h>

#include <string>

#include "scene3d/scene.hpp"
#include "scene_renderer.hpp"

namespace scene3d::render_test {

// target: renderer で scene を描いた後の絵 (描く先にできること)。失敗したら error に理由
bool overlay_view_grid(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* target,
                       const plugin::SceneRenderer& renderer, const Scene& scene, std::string& error);

}  // namespace scene3d::render_test
