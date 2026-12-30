//----------------------------------------------------------------------------------
//	3Dシーン (scene3d.aux2)
//
//	1 つの汎用プラグイン (.aux2) の中で、次の 2 つを登録する (設計たたき台「エディタと本体プラグインの役割分担」)。
//	  - メディアオブジェクト「3Dシーン」(register_filter_plugin): ダイアログの文字とシーンデータを描いて本体へ渡す
//	  - ウィンドウ「3Dシーン エディタ」(register_window_client): シーンを編集してファイルに保存する
//	  - スクリプトモジュール「scene3d」(register_script_module_name): 本体のカメラ制御の値を受け取る
//	同じ DLL なので、エディタが編集中のシーンはメディアオブジェクトがメモリのまま読む (scene_store)。
//----------------------------------------------------------------------------------
#include "aviutl2_sdk.hpp"

#include <thread>

#include "common.hpp"
#include "dwrite_glyph_source.hpp"
#include "editor.hpp"
#include "host_camera_module.hpp"
#include "media_object.hpp"
#include "plugin_state.hpp"
#include "preset_hub.hpp"
#include "scene_renderer.hpp"
#include "shader_code.hpp"
#include "text3d/parallel.hpp"

namespace {

std::thread g_env_warmup;  // 既定の環境マップを先に作っておく (最初の描画で止まらないように)

void on_event(void* param) {
    // イベント通知のスレッドから呼ばれる。エディタの窓のスレッドへ渡す
    scene3d::plugin::editor_on_event(static_cast<EVENT_TYPE>(reinterpret_cast<INT_PTR>(param)));
}

COMMON_PLUGIN_TABLE common_plugin_table = {
    scene3d::plugin::kFilterName,
    scene3d::plugin::kVersionText,
};

}  // namespace

EXTERN_C __declspec(dllexport) void InitializeLogger(LOG_HANDLE* logger) { scene3d::plugin::set_logger(logger); }

// 本体のアプリケーションデータのフォルダ (プリセットのいつもの場所に使う)。InitializePlugin より先に呼ばれる (SDK config2.h。古い本体では呼ばれない)
EXTERN_C __declspec(dllexport) void InitializeConfig(CONFIG_HANDLE* config) {
    scene3d::plugin::init_presets(config && config->app_data_path ? config->app_data_path : L"");
}

EXTERN_C __declspec(dllexport) bool InitializePlugin(DWORD version) {
    if (!scene3d::plugin::presets_initialized()) scene3d::plugin::init_presets({});
    scene3d::plugin::state().dwrite = text3d::win::create_dwrite_factory();
    scene3d::plugin::log_info(scene3d::plugin::format(L"[scene3d] InitializePlugin host_version=%lu",
                                                      static_cast<unsigned long>(version)));
    return true;
}

EXTERN_C __declspec(dllexport) void UninitializePlugin() {
    if (g_env_warmup.joinable()) g_env_warmup.join();
    scene3d::plugin::editor_shutdown();
    scene3d::plugin::media_object_shutdown();
    scene3d::plugin::shutdown_presets();
    scene3d::plugin::state().dwrite.Reset();
    text3d::parallel_shutdown();  // 最後に (上の片付けの中で待つ処理も使うため)
}

EXTERN_C __declspec(dllexport) COMMON_PLUGIN_TABLE* GetCommonPluginTable(void) { return &common_plugin_table; }

EXTERN_C __declspec(dllexport) void RegisterPlugin(HOST_APP_TABLE* host) {
    using namespace scene3d::plugin;
    host->register_filter_plugin(media_object_table());
    if (host->register_script_module_name) {
        host->register_script_module_name(host_camera_module_table(), kScriptModuleName);
    } else {
        log_warn(L"[scene3d] 本体が古く、スクリプトモジュールを登録できません (本体のカメラとの連携は使えません)");
    }
    state().edit = host->create_edit_handle();
    // 外部ファイルの相対パスの基準 (プロジェクトファイルの場所) を覚える
    const auto remember_project = [](PROJECT_FILE* project) {
        const wchar_t* path = project && project->get_project_file_path ? project->get_project_file_path() : nullptr;
        set_project_file(path ? path : L"");
    };
    if (host->register_project_load_handler) host->register_project_load_handler(remember_project);
    if (host->register_project_save_handler) host->register_project_save_handler(remember_project);
    editor_create(host);
    if (host->register_event_listener) {
        for (EVENT_TYPE t : {EVENT_TYPE::UPDATE_OBJECT, EVENT_TYPE::CHANGE_EDIT_FRAME, EVENT_TYPE::CHANGE_FOCUS_OBJECT,
                             EVENT_TYPE::CHANGE_EDIT_STATE}) {
            host->register_event_listener(t, reinterpret_cast<void*>(static_cast<INT_PTR>(t)), on_event);
        }
    }
    try {
        // シェーダの用意も裏で始める (実行時にコンパイルするときは数秒かかる)。最初にオブジェクトを置いたときに待たないように
        log_info(L"[scene3d] シェーダ: " + text3d::win::shader_code_status().note);
        text3d::win::warm_up_shaders();
        g_env_warmup = std::thread([] { warm_up_environment(); });
    } catch (...) {
        // スレッドを作れなければ最初の描画で作る
    }
}
