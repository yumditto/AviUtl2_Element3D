# 見た目のテスト (S4 の WARP 画像比較。docs/s4-warp.md): 代表的なシーンを WARP で描き、基準画像と比べる実行ファイル。
# 描く部品はプラグインと同じもの (scene_renderer など) を使う。CI の Windows ジョブで実行する
set(_scene3d_dir ${PROJECT_SOURCE_DIR}/plugin/scene3d)
add_executable(scene3d_render_test
  main.cpp
  image_io.cpp
  scenes.cpp
  grid_overlay.cpp
  text_items_check.cpp
  ${_scene3d_dir}/common.cpp
  ${_scene3d_dir}/glyph_factory.cpp
  ${_scene3d_dir}/height_images.cpp
  ${_scene3d_dir}/perf_run.cpp
  ${_scene3d_dir}/picture_keeper.cpp
  ${_scene3d_dir}/plugin_state.cpp
  ${_scene3d_dir}/scene_renderer.cpp
  ${_scene3d_dir}/text_items.cpp
  ${_scene3d_dir}/view_backdrop.cpp
  ${_scene3d_dir}/view_grid_gpu.cpp
)
scene3d_set_build_id(${_scene3d_dir}/perf_run.cpp)
target_include_directories(scene3d_render_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${_scene3d_dir})
# 基準画像・モデルのファイルの既定の場所 (ソースのフォルダ)
target_compile_definitions(scene3d_render_test PRIVATE SCENE3D_RENDER_TEST_DIR=L"${CMAKE_CURRENT_SOURCE_DIR}")
# shell32: CommandLineToArgvW、version: WARP の DLL の版、dxgi: アダプタの名前、comdlg32: common.cpp のファイル選択
# scene3d_imgui: エディタの視点のグリッドとプレビューの背景の見た目のテスト (view_grid・view_backdrop) で、エディタと同じ ImGui の描き方を使う
target_link_libraries(scene3d_render_test PRIVATE aviutl2_sdk scene3d::core scene3d_render scene3d_imgui shell32 version dxgi comdlg32 ole32)
scene3d_configure_target(scene3d_render_test)
if(MINGW)
  target_link_options(scene3d_render_test PRIVATE -static -static-libgcc -static-libstdc++)
endif()
