# AviUtl2 プラグイン層 (Windows 専用)。ロジックは core に置き、ここは薄く保つ

set(SCENE3D_SDK_INCLUDE_DIR ${PROJECT_SOURCE_DIR}/third_party/aviutl2_sdk_mirror/include/aviutl2_sdk)
if(NOT EXISTS ${SCENE3D_SDK_INCLUDE_DIR}/filter2.h)
  message(FATAL_ERROR "AviUtl2 SDK が見つかりません。'git submodule update --init' を実行してください")
endif()

add_library(aviutl2_sdk INTERFACE)
target_include_directories(aviutl2_sdk SYSTEM INTERFACE ${SCENE3D_SDK_INCLUDE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/common)
target_compile_definitions(aviutl2_sdk INTERFACE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)

# プラグイン DLL を作る (suffix: .auf2 = フィルタ, .aux2 = 汎用, .mod2 = スクリプトモジュール)。
# 種別ごとの責務は混ぜない (メディアオブジェクトとエディタ窓は同じ .aux2 に同居させる設計)
function(scene3d_add_plugin target suffix)
  add_library(${target} SHARED ${ARGN})
  set_target_properties(${target} PROPERTIES PREFIX "" SUFFIX ${suffix})
  target_link_libraries(${target} PRIVATE aviutl2_sdk text3d::core)
  scene3d_configure_target(${target})
  if(MINGW)
    # MinGW ランタイム DLL に依存しないよう静的リンク (コンパイル確認用。配布物は MSVC でビルド)
    target_link_options(${target} PRIVATE -static -static-libgcc -static-libstdc++)
  endif()
endfunction()

function(scene3d_add_aux2 target)
  scene3d_add_plugin(${target} ".aux2" ${ARGN})
endfunction()

# 計測の結果に入れる、ビルドを見分ける印 (M2-59)。CI は "PR131-abc1234" のように渡す。無ければ手元の git のコミット
set(SCENE3D_BUILD_ID "" CACHE STRING "プラグインのビルドを見分ける印 (空なら git のコミット)")
if(SCENE3D_BUILD_ID STREQUAL "")
  set(_scene3d_build_id "local")
  find_package(Git QUIET)
  if(Git_FOUND)
    execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse --short=7 HEAD WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
      OUTPUT_VARIABLE _sha OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE _failed)
    if(_failed EQUAL 0)
      set(_scene3d_build_id "local-${_sha}")
    endif()
  endif()
else()
  set(_scene3d_build_id "${SCENE3D_BUILD_ID}")
endif()
# コミットごとに変わる値なので、使うファイルにだけ渡す (全部のファイルを作り直さないように)
function(scene3d_set_build_id file)
  set_property(SOURCE ${file} APPEND PROPERTY COMPILE_DEFINITIONS "SCENE3D_BUILD_ID=\"${_scene3d_build_id}\"")
endfunction()

# 固定した版の SDK ヘッダが今のコンパイラ設定 (/W4 /permissive- /utf-8 /WX) で通るかの確認
add_library(scene3d_sdk_check STATIC sdk_check/sdk_check.cpp)
target_link_libraries(scene3d_sdk_check PRIVATE aviutl2_sdk text3d::core)
scene3d_configure_target(scene3d_sdk_check)

add_subdirectory(${PROJECT_SOURCE_DIR}/third_party/imgui ${CMAKE_CURRENT_BINARY_DIR}/imgui)
add_subdirectory(render)
add_subdirectory(scene3d)
add_subdirectory(render_test)
