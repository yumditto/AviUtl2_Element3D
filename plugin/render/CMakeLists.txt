# 描画の共通部品 (自前の D3D11)。3Dtext の plugin/bcommon と plugin/text3d/dwrite_glyph_source から移した
# (docs/ported-from-3dtext.md)。メディアオブジェクトとエディタの両方が使う

# シェーダ (.hlsl) は、ビルド時に fxc で中間コードにしてプラグインに埋め込む (M2-58。docs/m3-foundation.md)。
# fxc が無い環境 (MinGW) では、埋め込んだソースを実行時に D3DCompile でコンパイルする。一覧は shaders.cmake
if(POLICY CMP0147)
  cmake_policy(SET CMP0147 NEW)  # Visual Studio でも fxc を並べて動かす (CMake 3.27 以降)
endif()
include(shaders.cmake)

add_library(scene3d_render STATIC
  d3d_renderer.cpp
  dwrite_glyph_source.cpp
  env_loader.cpp
  image_file.cpp
  ray_scene.cpp
  renderer_air.cpp
  renderer_crystal.cpp
  renderer_dof.cpp
  renderer_effects.cpp
  renderer_environment.cpp
  renderer_items.cpp
  renderer_materials.cpp
  renderer_meshes.cpp
  renderer_post.cpp
  renderer_raytrace.cpp
  renderer_reflection.cpp
  renderer_shaders.cpp
  renderer_shadows.cpp
  shader_code.cpp
  texture_cache.cpp
)
target_include_directories(scene3d_render
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
  PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
# d3dcompiler_47.dll は Windows 10 以降に標準で入っている。windowscodecs・ole32 は環境の画像 (WIC) 用
target_link_libraries(scene3d_render PUBLIC aviutl2_sdk text3d::core d3d11 d3dcompiler dwrite windowscodecs ole32)
# モデルに埋め込まれた画像の取り出し (M1-9。image_file.cpp)
target_link_libraries(scene3d_render PRIVATE scene3d::core)
if(TARGET scene3d_shader_data)
  target_link_libraries(scene3d_render INTERFACE $<TARGET_OBJECTS:scene3d_shader_data>)
endif()
scene3d_configure_target(scene3d_render)
