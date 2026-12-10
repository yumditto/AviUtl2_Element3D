#pragma once
// 3Dシーン プラグイン: スクリプトモジュール「scene3d」(本体のカメラを受け取る)
#include "aviutl2_sdk.hpp"

#include "module2.h"

namespace scene3d::plugin {

// obj.module("scene3d") で呼べる関数の一覧。RegisterPlugin で register_script_module_name に渡す
SCRIPT_MODULE_TABLE* host_camera_module_table();

}  // namespace scene3d::plugin
