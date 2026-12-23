#pragma once
// 3Dシーン プラグイン: 本体の 3D 空間へ置く描き方の GPU 側 (M2-18。計算は core の host_space.hpp)
//
// - read_matrix: 本体がポリゴンを描いた直後に残っている、頂点シェーダの行列を読む (SDK に行列を読む関数が無いため。12/23 実機で確認)
// - make_halo: 描いた絵から、形で覆われる画素を消した絵 (形の外の縁・発光だけ) を作る。
//   本体と同じ頂点・行列で描いて消すので、形と板のどちらにも出ない画素・両方に出る画素ができない
#include <d3d11.h>

#include <string>
#include <vector>

#include "scene3d/host_space.hpp"
#include "text3d/camera.hpp"

namespace scene3d::plugin::host_space_gpu {

struct HostMatrix {
    bool ok = false;
    text3d::Mat4 matrix;           // 渡した頂点の座標 → クリップ座標
    bool vertices_read = false;    // 本体が渡した頂点を読めた (下の object が分かる)
    text3d::Mat4 object;           // 本体が頂点を渡す前に掛けた行列 (掛けていなければ単位行列)
    std::wstring note;             // 読めなかった理由・分かったこと (ログ用)
    double ms = 0.0;               // 読むのに待った時間
};
// 行列を読むために先に描く、見えない三角形 (面積 0) の頂点: 原点と X・Y・Z の向きの点。本体が頂点を動かしていれば、
// 読み戻した点の位置から分かる
inline constexpr float kProbeLength = 100.0f;
inline constexpr int kProbeVertices = 9;
std::vector<HostVertex> probe_vertices();
HostMatrix read_matrix(ID3D11DeviceContext* ctx);

// image と同じ大きさ・形式の halo に、triangles (行列 matrix) で覆われない所だけを写す。失敗したら error
bool make_halo(ID3D11Texture2D* image, ID3D11Texture2D* halo, const std::vector<HostVertex>& triangles,
               const text3d::Mat4& matrix, std::wstring& error);
void reset();

}  // namespace scene3d::plugin::host_space_gpu
