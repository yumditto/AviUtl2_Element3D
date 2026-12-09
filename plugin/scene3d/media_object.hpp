#pragma once
// 3Dシーン プラグイン: メディアオブジェクト「3Dシーン」
//
// ダイアログの文字 (テキスト・形・質感・縁取り・配置) と、見えない項目「シーンデータ」のシーン (カメラ・環境・効果) を、
// 本体の時間をシーンの時間に変えて、その瞬間を描いて本体へ渡す。シーンの編集はエディタが行う。
#include "aviutl2_sdk.hpp"

namespace scene3d::plugin {

FILTER_PLUGIN_TABLE* media_object_table();
void media_object_shutdown();

}  // namespace scene3d::plugin
