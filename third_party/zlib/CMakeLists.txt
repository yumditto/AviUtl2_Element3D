# zlib 1.3.2 (zlib License)。EXR (tinyexr) の ZIP・PIZ・PXR24 の展開に使う。サードパーティなので警告設定は付けない
add_library(scene3d_zlib STATIC
  adler32.c
  compress.c
  crc32.c
  deflate.c
  inffast.c
  inflate.c
  inftrees.c
  trees.c
  uncompr.c
  zutil.c
)
target_include_directories(scene3d_zlib SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(scene3d_zlib PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
  target_compile_options(scene3d_zlib PRIVATE /w)
  target_compile_definitions(scene3d_zlib PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(scene3d_zlib PRIVATE -w)
endif()
