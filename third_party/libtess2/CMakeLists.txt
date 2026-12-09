# libtess2 (SGI Free Software License B v2.0)。サードパーティなので警告設定は付けない
add_library(text3d_libtess2 STATIC
  Source/bucketalloc.c
  Source/dict.c
  Source/geom.c
  Source/mesh.c
  Source/priorityq.c
  Source/sweep.c
  Source/tess.c
)
target_include_directories(text3d_libtess2 SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/Include)
target_include_directories(text3d_libtess2 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Source)
set_target_properties(text3d_libtess2 PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
  target_compile_options(text3d_libtess2 PRIVATE /w)
else()
  target_compile_options(text3d_libtess2 PRIVATE -w)
endif()
