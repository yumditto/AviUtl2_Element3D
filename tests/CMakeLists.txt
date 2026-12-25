# doctest は third_party に版固定で同梱 (v2.5.3, MIT)
add_library(text3d_doctest INTERFACE)
target_include_directories(text3d_doctest SYSTEM INTERFACE ${PROJECT_SOURCE_DIR}/third_party/doctest)

add_executable(text3d_core_tests
  main.cpp
  test_ambient_occlusion.cpp
  test_atmosphere.cpp
  test_bevel.cpp
  test_bloom.cpp
  test_border.cpp
  test_builtin_image.cpp
  test_bvh.cpp
  test_camera.cpp
  test_environment.cpp
  test_extrude.cpp
  test_gradient.cpp
  test_iridescence.cpp
  test_layout.cpp
  test_material_draw.cpp
  test_math.cpp
  test_mesh.cpp
  test_outline.cpp
  test_preset_file.cpp
  test_rich_text.cpp
  test_pbr.cpp
  test_surface_shader.cpp
  test_noise.cpp
  test_fog.cpp
  test_ray_sampling.cpp
  test_crystal_light.cpp
  test_reflection.cpp
  test_caustics.cpp
  test_refraction.cpp
  test_shine.cpp
  test_supersample.cpp
  test_depth_of_field.cpp
  test_side_groove.cpp
  test_letter_material.cpp
  test_surface_pattern.cpp
  test_tessellate.cpp
  test_text_animator.cpp
  test_text_glow.cpp
  test_text_mesh.cpp
  test_uv_projection.cpp
  test_texture_map.cpp
  test_parallax.cpp
  test_image_decode.cpp
)
target_link_libraries(text3d_core_tests PRIVATE text3d::core text3d_doctest)
target_compile_definitions(text3d_core_tests PRIVATE SCENE3D_TEST_ASSETS="${CMAKE_CURRENT_SOURCE_DIR}/assets")
scene3d_configure_target(text3d_core_tests)
add_test(NAME text3d_core_tests COMMAND text3d_core_tests)

# 3Dシーンの部品 (scene3d::) のテスト
add_executable(scene3d_core_tests
  main.cpp
  scene3d/test_animation.cpp
  scene3d/test_basic_shape.cpp
  scene3d/test_boolean.cpp
  scene3d/test_modifiers.cpp
  scene3d/test_scatter.cpp
  scene3d/test_scatter_surface.cpp
  scene3d/test_scatter_group.cpp
  scene3d/test_color_space.cpp
  scene3d/test_frame.cpp
  scene3d/test_frame_cost.cpp
  scene3d/test_history.cpp
  scene3d/test_json.cpp
  scene3d/test_object_edit.cpp
  scene3d/test_material_edit.cpp
  scene3d/test_material_panel.cpp
  scene3d/test_material_preset.cpp
  scene3d/test_user_preset.cpp
  scene3d/test_preset_library.cpp
  scene3d/test_model_presets.cpp
  scene3d/test_material_textures.cpp
  scene3d/test_material_audit.cpp
  scene3d/test_pbr_set.cpp
  scene3d/test_recent_files.cpp
  scene3d/test_object_cut.cpp
  scene3d/test_kerning.cpp
  scene3d/test_profile.cpp
  scene3d/test_profile_path.cpp
  scene3d/test_revolve.cpp
  scene3d/test_sweep.cpp
  scene3d/test_sweep_helix.cpp
  scene3d/test_uv.cpp
  scene3d/test_deform.cpp
  scene3d/test_relief.cpp
  scene3d/test_gizmo.cpp
  scene3d/test_hierarchy.cpp
  scene3d/test_arrange.cpp
  scene3d/test_number_input.cpp
  scene3d/test_keyframe_edit.cpp
  scene3d/test_light.cpp
  scene3d/test_light_caustics.cpp
  scene3d/test_scene_fog.cpp
  scene3d/test_light_profile.cpp
  scene3d/test_model.cpp
  scene3d/test_model_slots.cpp
  scene3d/test_model_textures.cpp
  scene3d/test_model_mtl.cpp
  scene3d/test_shadow.cpp
  scene3d/test_host_camera.cpp
  scene3d/test_host_space.cpp
  scene3d/test_camera_frame.cpp
  scene3d/test_camera_aim.cpp
  scene3d/test_view_grid.cpp
  scene3d/test_scene_io.cpp
  scene3d/test_camera_dof.cpp
  scene3d/test_shape.cpp
  scene3d/test_shape_worker.cpp
  scene3d/test_text_look.cpp
)
target_link_libraries(scene3d_core_tests PRIVATE scene3d::core text3d_doctest)
scene3d_configure_target(scene3d_core_tests)
add_test(NAME scene3d_core_tests COMMAND scene3d_core_tests)
