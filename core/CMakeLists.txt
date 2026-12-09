# text3d_core: 3Dtext から引き継いだ Windows 非依存の純粋 C++ ライブラリ (形づくり・質感・後処理の計算)
# ルール: このディレクトリでは <windows.h> や SDK ヘッダを include しない (CI で検査)
add_library(text3d_core STATIC
  src/ambient_occlusion.cpp
  src/bevel.cpp
  src/bloom.cpp
  src/border.cpp
  src/camera.cpp
  src/drop_shadow.cpp
  src/environment.cpp
  src/extrude.cpp
  src/half.cpp
  src/layout.cpp
  src/letter_material.cpp
  src/lighting.cpp
  src/material.cpp
  src/math.cpp
  src/mesh.cpp
  src/outline.cpp
  src/parallel.cpp
  src/pbr.cpp
  src/preset_file.cpp
  src/shine.cpp
  src/supersample.cpp
  src/depth_of_field.cpp
  src/side_groove.cpp
  src/surface_pattern.cpp
  src/gradient.cpp
  src/iridescence.cpp
  src/tessellate.cpp
  src/text_animator.cpp
  src/text_glow.cpp
  src/text_mesh.cpp
)
add_library(text3d::core ALIAS text3d_core)
target_include_directories(text3d_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(text3d_core PUBLIC cxx_std_20)
# libtess2 / Clipper2 は実装の詳細なので公開しない
target_link_libraries(text3d_core PRIVATE text3d_libtess2 text3d_clipper2)
# 形の作成を複数のスレッドで行う (parallel.cpp)
find_package(Threads REQUIRED)
target_link_libraries(text3d_core PUBLIC Threads::Threads)
scene3d_configure_target(text3d_core)
