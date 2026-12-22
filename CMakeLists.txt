cmake_minimum_required(VERSION 3.21)
# 製品名は未定 (設計たたき台では仮称「3Dシーン」)。CMake 上の名前は scene3d とする
project(scene3d VERSION 0.0.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 本体へ配布するDLLがVC++再頒布パッケージに依存しないよう、MSVCでは静的ランタイムにする
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(SCENE3D_BUILD_TESTS "core の単体テストをビルドする" ${PROJECT_IS_TOP_LEVEL})
option(SCENE3D_WARNINGS_AS_ERRORS "警告をエラーとして扱う (CI用)" OFF)
if(WIN32)
  set(_scene3d_plugins_default ON)
else()
  set(_scene3d_plugins_default OFF)
endif()
option(SCENE3D_BUILD_PLUGINS "AviUtl2 プラグイン層をビルドする (Windows / MinGW クロスのみ)" ${_scene3d_plugins_default})

include(cmake/CompileOptions.cmake)

add_subdirectory(third_party/libtess2)
add_subdirectory(third_party/clipper2)
add_subdirectory(third_party/cgltf)
add_subdirectory(third_party/nanosvg)
add_subdirectory(third_party/manifold)
add_subdirectory(third_party/zlib)
add_subdirectory(third_party/tinyexr)
add_subdirectory(core)

if(SCENE3D_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(SCENE3D_BUILD_PLUGINS)
  if(NOT WIN32)
    message(FATAL_ERROR "SCENE3D_BUILD_PLUGINS は Windows ターゲットでのみ有効です")
  endif()
  add_subdirectory(plugin)
endif()
