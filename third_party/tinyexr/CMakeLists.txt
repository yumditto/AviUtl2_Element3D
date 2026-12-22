# tinyexr 1.0.13 (BSD-3-Clause)。OpenEXR (.exr) の画像を読む。サードパーティなので警告設定は付けない
add_library(scene3d_tinyexr STATIC tinyexr.cc)
target_include_directories(scene3d_tinyexr SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(scene3d_tinyexr PROPERTIES POSITION_INDEPENDENT_CODE ON)
# 展開は miniz ではなく同梱の zlib で行う。大きな HDRI のために、行の束ごとに CPU のコアに分けて展開する
target_compile_definitions(scene3d_tinyexr PRIVATE TINYEXR_USE_MINIZ=0 TINYEXR_USE_THREAD=1 TINYEXR_USE_OPENMP=0)
find_package(Threads REQUIRED)
target_link_libraries(scene3d_tinyexr PRIVATE scene3d_zlib Threads::Threads)
if(MSVC)
  target_compile_options(scene3d_tinyexr PRIVATE /w)
  target_compile_definitions(scene3d_tinyexr PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(scene3d_tinyexr PRIVATE -w)
endif()
