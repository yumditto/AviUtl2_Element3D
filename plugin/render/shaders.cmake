# シェーダの一覧 (M2-58)。ビルド時の fxc・実行時のコンパイル・CI の確認 (見た目のテストの --shaders) が、全部この一覧を使う。
# 新しいシェーダは、ここに足して load_shader() (shader_code.hpp) で受け取る。一覧に無いものを使うと、見た目のテストが失敗する。

# shaders/ の .hlsl。#include されるだけのものも入れる
set(_shader_files
  scene background post bloom ao dof shadow ray_stop fog_screen
  host_space view_grid  # 3D配置の深度 (host_space_gpu.cpp)・視点のグリッド (view_grid_gpu.cpp)
  enlarge  # 先読みの、縦横半分の絵を広げる (picture_keeper.cpp)
  texture_maps deform copies raytrace crystal reflect caustics fog fog_volume volume motes)

# ファイル|入口|種類|マクロ (名前=値)… の並び。マクロの順は load_shader() に渡す順と同じにする
set(_shader_variants
  # いつも使うもの (起動時に用意する)
  "scene|vsmain|vs_5_0"
  "scene|psmain|ps_5_0"
  "post|vsmain|vs_5_0"
  "post|psmain|ps_5_0"
  "bloom|vsmain|vs_5_0"
  "bloom|psprefilter|ps_5_0"
  "bloom|psdown|ps_5_0"
  "bloom|psup|ps_5_0"
  "bloom|psglintbright|ps_5_0"
  "bloom|psglintrowmax|ps_5_0"
  "bloom|psglintselect|ps_5_0"
  "bloom|psglintstreak|ps_5_0"
  "ao|psao|ps_5_0"
  "ao|psao|ps_5_0|AO_MSAA=1"
  "ao|psaoblur|ps_5_0"
  "ao|psaoblur|ps_5_0|AO_MSAA=1"
  "ao|psaoapply|ps_5_0"
  "dof|psdofsplit|ps_5_0"
  "dof|psdofsplit|ps_5_0|DOF_MSAA=1"
  "dof|psdoffar|ps_5_0"
  "dof|psdoftile|ps_5_0"
  "dof|psdofspread|ps_5_0"
  "dof|psdofnear|ps_5_0"
  "dof|psdofapply|ps_5_0"
  "dof|psdofapply|ps_5_0|DOF_MSAA=1"
  "background|vsmain|vs_5_0"
  "background|psbackground|ps_5_0"
  "shadow|vsshadow|vs_5_0"
  # 質感の画像を読む版 (M1-5)
  "scene|psmain|ps_5_0|TEXTURES=1"
  "shadow|vsshadowmask|vs_5_0|TEXTURES=1"
  "shadow|psshadowmask|ps_5_0|TEXTURES=1"
  # シェーダーの種類 (トゥーンなど) も描く版 (M2-26)
  "scene|psmain|ps_5_0|TEXTURES=1|STYLES=1"
  # 被写界深度の高品質 (M2-25d)
  "scene|vsmain|vs_5_0|LENS=1"
  "dof|psdofadd|ps_5_0"
  "dof|psdofmean|ps_5_0"
  # レイトレーシング (M2-34・M2-36)
  "scene|psrays|ps_5_0|TEXTURES=1|STYLES=1|RAYS=1"
  "scene|csraytrace|cs_5_0|TEXTURES=1|STYLES=1|RAYS=1|RAY_HITS=1"
  "scene|csraylist|cs_5_0|TEXTURES=1|STYLES=1|RAYS=1"
  "scene|psraymix|ps_5_0|TEXTURES=1|STYLES=1|RAYS=1"
  "ray_stop|psraynoise|ps_5_0"
  "ray_stop|psraystop|ps_5_0"
  "ray_stop|psrayhide|ps_5_0"
  "ray_stop|psrayadd|ps_5_0"
  "ray_stop|psraymean|ps_5_0"
  # クリスタルの中を通る光 (M2-35)・通ったライトの光 (M2-37)
  "scene|cscrystal|cs_5_0|CRYSTAL=1"
  "scene|csphotons|cs_5_0|CAUSTICS=1|PHOTONS=1"
  "scene|vssplat|vs_5_0|CAUSTICS=1"
  "scene|pssplat|ps_5_0|CAUSTICS=1"
  # ほかの物の映り込み (M2-39)
  "scene|psreflect|ps_5_0|TEXTURES=1|STYLES=1|REFLECT_SURFACE=1"
  "scene|psmain|ps_5_0|TEXTURES=1|STYLES=1|REFLECT_DRAW=1"
  "scene|csreflect|cs_5_0|REFLECT=1"
  "scene|csreflectblur|cs_5_0|REFLECT=1"
  # 霧と光の筋 (M2-54)
  "scene|csfog|cs_5_0|FOG_VOLUME=1"
  "scene|csfogsum|cs_5_0|FOG_VOLUME=1"
  "fog_screen|psfogback|ps_5_0"
  "fog_screen|psfogray|ps_5_0"
  "ao|psaofog|ps_5_0|AO_FOG=1"
  "ao|psaofog|ps_5_0|AO_FOG=1|AO_MSAA=1"
  # 煙・雲 (M2-55)
  "scene|csvolume|cs_5_0|VOLUME=1"
  "scene|csvolumelight|cs_5_0|VOLUME=1"
  "scene|vsvolume|vs_5_0|VOLUME=1"
  "scene|psvolume|ps_5_0|VOLUME=1"
  "scene|psvolumedepth|ps_5_0|VOLUME=1"
  # 空気中の浮遊物 (M2-56)
  "scene|csmotes|cs_5_0|MOTES=1"
  "scene|vsmotes|vs_5_0|MOTES=1"
  "scene|psmotes|ps_5_0|MOTES=1"
  "scene|psmotesalpha|ps_5_0|MOTES=1"
  # 3D配置の深度 (M2-18)・視点のグリッド (深度が MSAA のときの版と、先読みで残した奥行きの版も)
  "host_space|vsmain|vs_5_0"
  "host_space|psmain|ps_5_0"
  "view_grid|psgrid|ps_5_0"
  "view_grid|psgrid|ps_5_0|GRID_MSAA=1"
  "view_grid|psgrid|ps_5_0|GRID_KEPT=1"
  "view_grid|pskeepdepth|ps_5_0"
  "view_grid|pskeepdepth|ps_5_0|GRID_MSAA=1"
  "enlarge|psenlarge|ps_5_0"
)

# --- .hlsl を C++ の文字列として埋め込む (実行時にコンパイルするとき用) ---
# .hlsl を変えたら再構成される
set(_generated ${CMAKE_CURRENT_BINARY_DIR}/generated)
set(_content "#pragma once\n// 自動生成 (plugin/render/shaders.cmake)。編集しないこと\n#include <string>\n#include <string_view>\n\nnamespace text3d::win::shaders {\n")
string(APPEND _content "template <std::size_t N>\nstd::string join(const std::string_view (&parts)[N]) {\n    std::string s;\n    for (const std::string_view p : parts) s += p;\n    return s;\n}\n")
set(_table "struct File {\n    std::string_view name;\n    const std::string* text;\n};\ninline const File kFiles[] = {\n")
foreach(_name IN LISTS _shader_files)
  set(_src ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${_name}.hlsl)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_src})
  file(READ ${_src} _hlsl)
  # #include しているファイル (下の fxc の依存に使う)
  string(REGEX MATCHALL "#include \"[a-z_]+\\.hlsl\"" _found "${_hlsl}")
  list(TRANSFORM _found REPLACE "#include \"([a-z_]+)\\.hlsl\"" "\\1")
  set(_includes_${_name} ${_found})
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
  string(APPEND _table "    {\"${_name}\", &k_${_name}},\n")
endforeach()
string(APPEND _content "${_table}};\n}  // namespace text3d::win::shaders\n")
file(CONFIGURE OUTPUT ${_generated}/render_shaders.hpp CONTENT "${_content}" @ONLY)

# --- fxc を探す ---
set(SCENE3D_PRECOMPILE_SHADERS AUTO CACHE STRING
  "シェーダを fxc でコンパイルして埋め込む (AUTO: MSVC で fxc が見つかれば / ON: 見つからなければエラー / OFF: 実行時にコンパイルする)")
set_property(CACHE SCENE3D_PRECOMPILE_SHADERS PROPERTY STRINGS AUTO ON OFF)
set(_precompile FALSE)
if(NOT SCENE3D_PRECOMPILE_SHADERS STREQUAL "OFF")
  if(MSVC)
    # ビルドに使う版の Windows SDK → 開発者用の窓の環境変数 → 入っている中で一番新しい版
    set(_kits "ProgramFiles(x86)")
    set(_kits "$ENV{${_kits}}/Windows Kits/10/bin")
    file(TO_CMAKE_PATH "${_kits}" _kits)
    file(GLOB _kit_dirs "${_kits}/10.*")
    list(SORT _kit_dirs COMPARE NATURAL ORDER DESCENDING)
    list(TRANSFORM _kit_dirs APPEND "/x64")
    file(TO_CMAKE_PATH "$ENV{WindowsSdkVerBinPath}" _sdk_bin)
    find_program(SCENE3D_FXC fxc HINTS "${_kits}/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64" "${_sdk_bin}/x64" ${_kit_dirs}
      DOC "Windows SDK の fxc.exe")
  endif()
  if(SCENE3D_FXC)  # MinGW でも、-DSCENE3D_FXC=… で渡せば使う
    set(_precompile TRUE)
  elseif(SCENE3D_PRECOMPILE_SHADERS STREQUAL "ON")
    message(FATAL_ERROR "fxc が見つかりません。Windows SDK を入れるか、-DSCENE3D_FXC=<fxc.exe> で場所を渡してください")
  endif()
endif()

# name から #include をたどった .hlsl の全部
function(_scene3d_shader_sources name out)
  set(_all ${name})
  set(_todo ${name})
  while(_todo)
    list(POP_FRONT _todo _one)
    foreach(_inc IN LISTS _includes_${_one})
      if(NOT _inc IN_LIST _all)
        list(APPEND _all ${_inc})
        list(APPEND _todo ${_inc})
      endif()
    endforeach()
  endwhile()
  list(TRANSFORM _all REPLACE "(.+)" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/\\1.hlsl")
  set(${out} ${_all} PARENT_SCOPE)
endfunction()

# --- 一覧の表 (shader_table.hpp) と、fxc の中間コードのリソース ---
set(_table "#pragma once\n// 自動生成 (plugin/render/shaders.cmake)。編集しないこと\n#include \"shader_code.hpp\"\n\nnamespace text3d::win::shaders {\n")
string(APPEND _table "inline constexpr ShaderVariant kVariants[] = {\n    // ファイル・入口・種類・マクロ・リソースの番号\n")
set(_rc "// 自動生成 (plugin/render/shaders.cmake)。編集しないこと\n")
set(_objects "")
set(_id 100)
foreach(_variant IN LISTS _shader_variants)
  string(REPLACE "|" ";" _parts "${_variant}")
  list(POP_FRONT _parts _file _entry _target)
  math(EXPR _id "${_id} + 1")
  list(JOIN _parts " " _defines)
  string(APPEND _table "    {\"${_file}\", \"${_entry}\", \"${_target}\", \"${_defines}\", ${_id}},\n")
  if(_precompile)
    list(TRANSFORM _parts REPLACE "=.*" "" OUTPUT_VARIABLE _suffix)
    list(JOIN _suffix "." _suffix)
    string(JOIN "." _object ${_file} ${_entry} ${_suffix} cso)
    set(_object ${CMAKE_CURRENT_BINARY_DIR}/shaders/${_object})
    set(_macros "")
    foreach(_define IN LISTS _parts)
      list(APPEND _macros /D ${_define})
    endforeach()
    _scene3d_shader_sources(${_file} _sources)
    add_custom_command(OUTPUT ${_object}
      COMMAND ${SCENE3D_FXC} /nologo /O3 ${_macros} /E ${_entry} /T ${_target} /Fo ${_object} ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${_file}.hlsl
      DEPENDS ${_sources}
      COMMENT "fxc ${_file}.${_entry} ${_defines}"
      VERBATIM)
    list(APPEND _objects ${_object})
    string(APPEND _rc "${_id} SCENE3D_SHADER \"${_object}\"\n")
  endif()
endforeach()
string(APPEND _table "};\n")
if(_precompile)
  string(APPEND _table "inline constexpr bool kBuiltIn = true;  // fxc の中間コードをリソースに入れてある\n")
else()
  string(APPEND _table "inline constexpr bool kBuiltIn = false;  // 実行時にコンパイルする\n")
endif()
string(APPEND _table "}  // namespace text3d::win::shaders\n")
file(CONFIGURE OUTPUT ${_generated}/shader_table.hpp CONTENT "${_table}" @ONLY)

if(_precompile)
  message(STATUS "シェーダ: ビルド時に作って埋め込む (${SCENE3D_FXC})")
  file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/shaders)
  file(CONFIGURE OUTPUT ${_generated}/shader_data.rc CONTENT "${_rc}" @ONLY)
  set_source_files_properties(${_generated}/shader_data.rc PROPERTIES OBJECT_DEPENDS "${_objects}")
  # 静的ライブラリの中のリソースはリンクで落ちるので、オブジェクトのまま使う側 (.aux2・見た目のテスト) へ渡す
  add_library(scene3d_shader_data OBJECT ${_generated}/shader_data.rc ${_objects})
  set_target_properties(scene3d_shader_data PROPERTIES LINKER_LANGUAGE CXX)
else()
  message(STATUS "シェーダ: 実行時にコンパイルする (fxc を使わない)")
endif()
