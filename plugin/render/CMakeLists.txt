# 描画の共通部品 (自前の D3D11)。3Dtext の plugin/bcommon と plugin/text3d/dwrite_glyph_source から移した
# (docs/ported-from-3dtext.md)。メディアオブジェクトとエディタの両方が使う

# シェーダ (.hlsl) は実行時に D3DCompile でコンパイルする。
# ソースを C++ の文字列として埋め込むヘッダを構成時に作る (.hlsl を変えたら再構成される)。
# 文法は CI の Windows ジョブで fxc にかけて確かめる (.github/workflows/ci.yml)
set(_shaders scene background post bloom ao dof shadow texture_maps deform copies raytrace crystal reflect caustics ray_stop fog fog_volume fog_screen volume motes)  # texture_maps・deform・copies・raytrace・crystal・reflect・caustics・fog_volume・volume・motes は scene・shadow が、fog は scene・ao・fog_screen が #include する
set(_shader_header ${CMAKE_CURRENT_BINARY_DIR}/generated/render_shaders.hpp)
set(_content "#pragma once\n// 自動生成 (plugin/render/CMakeLists.txt)。編集しないこと\n#include <string>\n#include <string_view>\n\nnamespace text3d::win::shaders {\n")
string(APPEND _content "template <std::size_t N>\nstd::string join(const std::string_view (&parts)[N]) {\n    std::string s;\n    for (const std::string_view p : parts) s += p;\n    return s;\n}\n")
foreach(_name IN LISTS _shaders)
  set(_src ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${_name}.hlsl)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_src})
  file(READ ${_src} _hlsl)
  # MSVC は 1 つの文字列リテラルを 16380 バイトまで (C2026)、隣り合うリテラルをつないだものも 65535 バイトまで (C1091)
  # しか扱えないので、行の境目で 12000 バイト以下に分けた配列にして、読み込み時につなぐ (長さの上限なし)
  string(APPEND _content "inline constexpr std::string_view k_${_name}_parts[] = {\n")
  while(TRUE)
    string(LENGTH "${_hlsl}" _len)
    if(_len LESS_EQUAL 12000)
      string(APPEND _content "    R\"HLSL(${_hlsl})HLSL\"};\n")
      break()
    endif()
    string(SUBSTRING "${_hlsl}" 0 12000 _head)
    string(FIND "${_head}" "\n" _cut REVERSE)
    if(_cut LESS 0)
      message(FATAL_ERROR "${_src}: 12000 バイトの中に改行がない")
    endif()
    math(EXPR _cut "${_cut} + 1")
    string(SUBSTRING "${_hlsl}" 0 ${_cut} _head)
    string(SUBSTRING "${_hlsl}" ${_cut} -1 _hlsl)
    string(APPEND _content "    R\"HLSL(${_head})HLSL\",\n")
  endwhile()
  string(APPEND _content "inline const std::string k_${_name} = join(k_${_name}_parts);\n")
endforeach()
string(APPEND _content "}  // namespace text3d::win::shaders\n")
file(CONFIGURE OUTPUT ${_shader_header} CONTENT "${_content}" @ONLY)

add_library(scene3d_render STATIC
  d3d_renderer.cpp
  dwrite_glyph_source.cpp
  env_loader.cpp
  image_file.cpp
  ray_scene.cpp
  texture_cache.cpp
)
target_include_directories(scene3d_render
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
  PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
# d3dcompiler_47.dll は Windows 10 以降に標準で入っている。windowscodecs・ole32 は環境の画像 (WIC) 用
target_link_libraries(scene3d_render PUBLIC aviutl2_sdk text3d::core d3d11 d3dcompiler dwrite windowscodecs ole32)
# モデルに埋め込まれた画像の取り出し (M1-9。image_file.cpp)
target_link_libraries(scene3d_render PRIVATE scene3d::core)
scene3d_configure_target(scene3d_render)
