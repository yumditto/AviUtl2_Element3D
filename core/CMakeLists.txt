# text3d_core: 3Dtext から引き継いだ Windows 非依存の純粋 C++ ライブラリ (形づくり・質感・後処理の計算)
# ルール: このディレクトリでは <windows.h> や SDK ヘッダを include しない (CI で検査)
add_library(text3d_core STATIC
  src/ambient_occlusion.cpp
  src/atmosphere.cpp
  src/bevel.cpp
  src/bloom.cpp
  src/border.cpp
  src/builtin_image.cpp
  src/bvh.cpp
  src/camera.cpp
  src/copies.cpp
  src/environment.cpp
  src/extrude.cpp
  src/half.cpp
  src/layout.cpp
  src/letter_material.cpp
  src/lighting.cpp
  src/material.cpp
  src/material_draw.cpp
  src/math.cpp
  src/mesh.cpp
  src/outline.cpp
  src/parallel.cpp
  src/piece_mesh.cpp
  src/pieces.cpp
  src/pbr.cpp
  src/surface_shader.cpp
  src/noise.cpp
  src/fog.cpp
  src/volume.cpp
  src/motes.cpp
  src/preset_file.cpp
  src/ray_sampling.cpp
  src/crystal_light.cpp
  src/reflection.cpp
  src/caustics.cpp
  src/refraction.cpp
  src/rich_text.cpp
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
  src/uv_projection.cpp
  src/texture_map.cpp
  src/parallax.cpp
  src/image_mips.cpp
  src/image_decode.cpp
  src/environment_thumbnail.cpp
)
add_library(text3d::core ALIAS text3d_core)
target_include_directories(text3d_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(text3d_core PUBLIC cxx_std_20)
# libtess2 / Clipper2 は実装の詳細なので公開しない
target_link_libraries(text3d_core PRIVATE text3d_libtess2 text3d_clipper2)
# EXR の画像 (M1-5b) は tinyexr。実装の詳細なので公開しない
target_link_libraries(text3d_core PRIVATE scene3d_tinyexr)
# 形の作成を複数のスレッドで行う (parallel.cpp)
find_package(Threads REQUIRED)
target_link_libraries(text3d_core PUBLIC Threads::Threads)
scene3d_configure_target(text3d_core)

# scene3d_core: 新しく書く 3Dシーンの部品 (シーンのデータ・JSON の読み書き・キーフレームの計算・
# 形の作り置き・描く値の計算・元に戻す)。
# 名前空間 scene3d::、ヘッダは include/scene3d/。text3d_core と同じく Windows 非依存
add_library(scene3d_core STATIC
  src/scene3d/animation.cpp
  src/scene3d/camera_object.cpp
  src/scene3d/frame.cpp
  src/scene3d/history.cpp
  src/scene3d/host_camera.cpp
  src/scene3d/host_space.cpp
  src/scene3d/keyframe_edit.cpp
  src/scene3d/light.cpp
  src/scene3d/light_profile.cpp
  src/scene3d/fog.cpp
  src/scene3d/volume.cpp
  src/scene3d/motes.cpp
  src/scene3d/shadow.cpp
  src/scene3d/light_caustics.cpp
  src/scene3d/json.cpp
  src/scene3d/object_edit.cpp
  src/scene3d/material_edit.cpp
  src/scene3d/material_preset.cpp
  src/scene3d/user_preset.cpp
  src/scene3d/preset_library.cpp
  src/scene3d/preset_places.cpp
  src/scene3d/preset_reader.cpp
  src/scene3d/preset_groups.cpp
  src/scene3d/asset_index.cpp
  src/scene3d/io_thread.cpp
  src/scene3d/thumb_cache.cpp
  src/scene3d/material_preview.cpp
  src/scene3d/model_preview.cpp
  src/scene3d/pbr_set.cpp
  src/scene3d/recent_files.cpp
  src/scene3d/add_catalog.cpp
  src/scene3d/text_search.cpp
  src/scene3d/editor_layout.cpp
  src/scene3d/timeline_layout.cpp
  src/scene3d/play_range.cpp
  src/scene3d/play_ahead.cpp
  src/scene3d/play_cache.cpp
  src/scene3d/picture_key.cpp
  src/scene3d/picture_pack.cpp
  src/scene3d/library_layout.cpp
  src/scene3d/color_pick.cpp
  src/scene3d/inspector_tabs.cpp
  src/scene3d/effect_switch.cpp
  src/scene3d/editor_settings.cpp
  src/scene3d/key_bindings.cpp
  src/scene3d/preview_background.cpp
  src/scene3d/view_frame.cpp
  src/scene3d/view_axes.cpp
  src/scene3d/view_pivot.cpp
  src/scene3d/preview_quality.cpp
  src/scene3d/gizmo.cpp
  src/scene3d/hierarchy.cpp
  src/scene3d/solo.cpp
  src/scene3d/arrange.cpp
  src/scene3d/number_input.cpp
  src/scene3d/asset_path.cpp
  src/scene3d/basic_shape.cpp
  src/scene3d/convex_solid.cpp
  src/scene3d/gem_shape.cpp
  src/scene3d/boolean.cpp
  src/scene3d/modifiers.cpp
  src/scene3d/scatter.cpp
  src/scene3d/scatter_surface.cpp
  src/scene3d/scene_copies.cpp
  src/scene3d/profile.cpp
  src/scene3d/path_union.cpp
  src/scene3d/revolve.cpp
  src/scene3d/sweep.cpp
  src/scene3d/deform.cpp
  src/scene3d/relief.cpp
  src/scene3d/kerning.cpp
  src/scene3d/model.cpp
  src/scene3d/model_gltf.cpp
  src/scene3d/model_image.cpp
  src/scene3d/model_mtl.cpp
  src/scene3d/model_obj.cpp
  src/scene3d/model_svg.cpp
  src/scene3d/scene.cpp
  src/scene3d/scene_io.cpp
  src/scene3d/scene_text.cpp
  src/scene3d/text_anim_edit.cpp
  src/scene3d/text_look.cpp
  src/scene3d/text_pieces.cpp
  src/scene3d/piece_lines.cpp
  src/scene3d/text_split.cpp
  src/scene3d/shape.cpp
  src/scene3d/shape_worker.cpp
  src/scene3d/perf_report.cpp
  src/scene3d/perf_scenes.cpp
)
add_library(scene3d::core ALIAS scene3d_core)
target_include_directories(scene3d_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(scene3d_core PUBLIC cxx_std_20)
target_link_libraries(scene3d_core PUBLIC text3d::core)
# モデルの読み込み (S4-7): glTF は cgltf、SVG は NanoSVG、SVG の線・重なりは Clipper2。どれも実装の詳細なので公開しない
target_link_libraries(scene3d_core PRIVATE scene3d_cgltf scene3d_nanosvg text3d_clipper2)
# くり抜き・合体 (S6-6) は Manifold。実装の詳細なので公開しない
target_link_libraries(scene3d_core PRIVATE scene3d_manifold)
# 小さな絵のファイル (M2-71) は zlib で縮める。実装の詳細なので公開しない
target_link_libraries(scene3d_core PRIVATE scene3d_zlib)
scene3d_configure_target(scene3d_core)
# 重さの計測の場面 (M2-59): 1 場面 1 つの JSON を、文字の並びにして中へ入れる (長い文字列は MSVC で書けないため)
set(_perf_scene_data "// core/src/scene3d/perf_scenes/*.json から CMake が作る\n#pragma once\nnamespace scene3d::perf_scene_data {\n")
foreach(_scene text models crystal fog scatter)
  set(_json ${CMAKE_CURRENT_SOURCE_DIR}/src/scene3d/perf_scenes/${_scene}.json)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_json})
  file(READ ${_json} _hex HEX)
  string(REGEX REPLACE "(..)" "0x\\1," _bytes "${_hex}")
  string(APPEND _perf_scene_data "inline constexpr unsigned char ${_scene}[] = {${_bytes}};\n")
endforeach()
string(APPEND _perf_scene_data "}\n")
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/perf_scene_data.hpp CONTENT "${_perf_scene_data}" @ONLY)
target_include_directories(scene3d_core PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
