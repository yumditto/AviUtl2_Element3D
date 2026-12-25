#pragma once
// 3Dシーン core: 質感のサムネイルとプレビュー球のシーン (M1-3。docs/m1-material-design.md 6 章)
//
// 質感 1 つを、正方形の小さなシーン (形 1 つ・カメラ 1 台・既定のキーライト・元のシーンの環境と露出) にする。
// エディタはこれを自分のデバイスで描き、質感の一覧の格子と右の設定のプレビューに出す。
// 鍵 (material_preview_key) が同じなら同じ絵なので、質感が変わったときだけ描き直す (UI_GUIDE 6 章)。
#include <string>
#include <string_view>

#include "scene3d/scene.hpp"

namespace scene3d {

// プレビューの形 (右の設定で選ぶ。サムネイルはいつも自動)
enum class PreviewShape {
    Auto,  // 光が中を通る質感は宝石 (中の光が分かる形)、ほかは球 (M2-44)
    Sphere,
    Box,
    Text,
    Gem,  // ラウンドブリリアントを斜めから
};
inline constexpr int kPreviewShapeCount = 5;
// プレビューのシーンの大きさ (シーンの単位 = px。描く大きさに合わせて写り方は変わらない)
inline constexpr int kPreviewSceneSize = 256;
// 形のオブジェクトの id (質感の id とぶつからないよう _ で始める)
inline constexpr std::string_view kPreviewObjectId = "_preview";

// 自動を、質感に合う形に決める (ほかの形はそのまま)
PreviewShape resolve_preview_shape(PreviewShape shape, const Material& material);

// source の環境・露出で、material を shape に付けたシーン。文字の形は font (空なら既定) で「Aa」。
// クリスタルの中を通る光は、source の品質のプレビューか出力が標準以上ならたどる (render.preview.crystal。どちらも「軽い」なら、
// 視点と同じく表面だけから計算する)
Scene make_material_preview_scene(const Scene& source, const Material& material, PreviewShape shape,
                                  std::string_view font = {});
// 絵が同じかを決める鍵 (プレビューのシーンを 1 行の JSON にしたもの)
std::string material_preview_key(const Scene& preview);

}  // namespace scene3d
