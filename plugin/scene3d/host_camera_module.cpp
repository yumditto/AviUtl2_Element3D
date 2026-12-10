//----------------------------------------------------------------------------------
//	スクリプトモジュール「scene3d」
//
//	本体のカメラ制御に付けるカメラ効果スクリプト「3Dシーンのカメラ.cam2」が、描画のたびに
//	    obj.module("scene3d").set_camera(obj.scene_id, obj.getinfo("rendering_id"), obj.getoption("camera_param"))
//	を呼ぶ。カメラの値を (シーン, 描画の id) ごとに覚え、同じ描画の中で「3Dシーン」オブジェクトが読む。
//	SDK にカメラ制御の行列を読む関数が無いので、スクリプトの camera_param を使う (camera_param は他のカメラ効果
//	を通った後の値なので、手ぶれなどのカメラ効果も入る)。
//----------------------------------------------------------------------------------
#include "host_camera_module.hpp"

#include <cmath>

#include "common.hpp"
#include "plugin_state.hpp"

namespace scene3d::plugin {

namespace {

float table_float(SCRIPT_MODULE_PARAM* p, int index, const char* key, float fallback) {
    if (!p->get_param_table_double) return fallback;
    const double v = p->get_param_table_double(index, key);
    return std::isfinite(v) ? static_cast<float>(v) : fallback;
}

// set_camera(scene_id, rendering_id, camera_param)
void set_camera(SCRIPT_MODULE_PARAM* p) {
    try {
        if (!p || !p->get_param_num || p->get_param_num() < 3) {
            if (p && p->set_error) p->set_error("set_camera(scene_id, rendering_id, camera_param) の引数が足りません");
            return;
        }
        if (p->get_param_type && p->get_param_type(2) != PARAM_TYPE::TABLE) {
            if (p->set_error) p->set_error("set_camera: 3 つ目は obj.getoption(\"camera_param\") の表を渡してください");
            return;
        }
        const int scene_id = p->get_param_int ? p->get_param_int(0) : 0;
        const double rid = p->get_param_double ? p->get_param_double(1) : -1.0;
        if (!std::isfinite(rid)) return;
        HostCamera c;
        c.eye = {table_float(p, 2, "x", 0.0f), table_float(p, 2, "y", 0.0f), table_float(p, 2, "z", -1024.0f)};
        c.target = {table_float(p, 2, "tx", 0.0f), table_float(p, 2, "ty", 0.0f), table_float(p, 2, "tz", 0.0f)};
        c.up = {table_float(p, 2, "ux", 0.0f), table_float(p, 2, "uy", -1.0f), table_float(p, 2, "uz", 0.0f)};
        c.tilt = table_float(p, 2, "rz", 0.0f);
        c.screen_distance = table_float(p, 2, "d", 1024.0f);
        publish_host_camera(scene_id, static_cast<std::int64_t>(std::llround(rid)), c);
        if (p->push_result_boolean) p->push_result_boolean(true);
    } catch (...) {
        log_warn(L"[scene3d] set_camera で例外が発生しました");
    }
}

SCRIPT_MODULE_FUNCTION g_functions[] = {
    {L"set_camera", set_camera},
    {nullptr, nullptr},
};

SCRIPT_MODULE_TABLE g_table = {
    L"3Dシーン: 本体のカメラを受け取る (3Dシーンのカメラ.cam2 から使う)",
    g_functions,
};

}  // namespace

SCRIPT_MODULE_TABLE* host_camera_module_table() { return &g_table; }

}  // namespace scene3d::plugin
