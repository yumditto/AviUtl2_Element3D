#pragma once
// 3Dシーン プラグイン: メディアオブジェクト「3Dシーン」
//
// シーンファイルを指定し、本体の時間をシーンの時間に変えて、その瞬間を描いて本体へ渡す。編集はしない。
// 本体の項目は最小限 (シーンファイル・エディタで開く・時間の指定・コントロール1〜4・カメラ・品質)。
#include "aviutl2_sdk.hpp"

namespace scene3d::plugin {

FILTER_PLUGIN_TABLE* media_object_table();
void media_object_shutdown();

}  // namespace scene3d::plugin
