# Clipper2 2.0.1 (Boost Software License 1.0)。サードパーティなので警告設定は付けない
add_library(text3d_clipper2 STATIC
  src/clipper.engine.cpp
  src/clipper.offset.cpp
  src/clipper.rectclip.cpp
  src/clipper.triangulation.cpp
)
target_include_directories(text3d_clipper2 SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(text3d_clipper2 PUBLIC cxx_std_17)
set_target_properties(text3d_clipper2 PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
  target_compile_options(text3d_clipper2 PRIVATE /w)
else()
  target_compile_options(text3d_clipper2 PRIVATE -w)
endif()
