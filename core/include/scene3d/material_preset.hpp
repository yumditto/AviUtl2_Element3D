#pragma once
// 3Dシーン core: 内蔵の質感のプリセット (M1-8。docs/m1-material-design.md 4.13)
//
// 値は text3d::preset_material、木目・コンクリートの画像は text3d の builtin_image (計算で作る)。
// 質感に入れるのは scene.hpp の apply_preset_values。ここは一覧に出す順と名前。
#include <span>
#include <string>
#include <string_view>

#include "scene3d/scene.hpp"

namespace scene3d {

// 画面に出す名前 (「金」など。一覧に出さない昔のプリセットも)
std::string_view preset_label(text3d::MaterialPreset preset);
// プリセットの値の質感 (id は空。名前が空ならプリセットの名前)
Material make_named_preset(text3d::MaterialPreset preset, std::string name = {});
// 一覧に出すプリセット (出す順: 金属 → 金属でない物 → 透明 → 宝石 → 光る物)。
// 赤・青・緑のメタルはカラーメタルに置き換えたので出さない (前のシーンの表示のために名前だけ残す)
std::span<const text3d::MaterialPreset> listed_presets();
// 宝石か (ダイヤと、M2-44 の色の付いた宝石)。メニューで「宝石」にまとめる
bool is_gem_preset(text3d::MaterialPreset preset);

}  // namespace scene3d
