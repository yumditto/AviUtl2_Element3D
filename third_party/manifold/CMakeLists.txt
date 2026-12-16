# Manifold 3.5.5 (Apache License 2.0)。立体どうしのくり抜き・合体 (S6-6)。サードパーティなので警告設定は付けない
# 並列 (TBB)・2D (CrossSection、Clipper2 を使う)・デバッグの出力は使わない
add_library(scene3d_manifold STATIC
  src/boolean3.cpp
  src/boolean_result.cpp
  src/constructors.cpp
  src/csg_tree.cpp
  src/edge_op.cpp
  src/execution_impl.cpp
  src/face_op.cpp
  src/impl.cpp
  src/manifold.cpp
  src/minkowski.cpp
  src/polygon.cpp
  src/properties.cpp
  src/quickhull.cpp
  src/sdf.cpp
  src/smoothing.cpp
  src/sort.cpp
  src/subdivision.cpp
  src/tree2d.cpp
)
target_include_directories(scene3d_manifold SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(scene3d_manifold PUBLIC cxx_std_17)
target_compile_definitions(scene3d_manifold PUBLIC MANIFOLD_PAR=-1 MANIFOLD_NO_IOSTREAM MANIFOLD_NO_FILESYSTEM)
set_target_properties(scene3d_manifold PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
  target_compile_options(scene3d_manifold PRIVATE /w /bigobj)
  target_compile_definitions(scene3d_manifold PRIVATE _USE_MATH_DEFINES NOMINMAX)
else()
  target_compile_options(scene3d_manifold PRIVATE -w)
endif()
