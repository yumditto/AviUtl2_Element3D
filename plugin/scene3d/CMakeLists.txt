# 3Dシーン (.aux2): メディアオブジェクト「3Dシーン」とウィンドウ「3Dシーン エディタ」を 1 つの DLL で登録する
scene3d_add_aux2(scene3d
  common.cpp
  editor.cpp
  environment_thumbs.cpp
  glyph_factory.cpp
  height_images.cpp
  material_thumbs.cpp
  host_camera_module.cpp
  host_space_gpu.cpp
  media_object.cpp
  model_thumbs.cpp
  perf_panel.cpp
  perf_run.cpp
  plugin_main.cpp
  plugin_state.cpp
  scene_renderer.cpp
  scene_store.cpp
  text_items.cpp
  ui_theme.cpp
  ui_widgets.cpp
  user_presets.cpp
  view_grid_gpu.cpp
)
# comdlg32: シーン・画像のファイル選択、ole32・uuid: フォルダの選択、shell32: ごみ箱・フォルダを開く
target_link_libraries(scene3d PRIVATE scene3d::core scene3d_render scene3d_imgui comdlg32 ole32 uuid shell32)
scene3d_set_build_id(perf_run.cpp)
