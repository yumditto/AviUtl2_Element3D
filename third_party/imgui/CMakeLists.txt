# Dear ImGui v1.93.1 (MIT, https://github.com/ocornut/imgui コミット 1ddd7ee) を改変なしで同梱。
# エディタ窓 (Win32 + D3D11) だけで使う。demo・他のバックエンドは入れていない
add_library(scene3d_imgui STATIC
  imgui.cpp
  imgui_draw.cpp
  imgui_tables.cpp
  imgui_widgets.cpp
  imgui_stdlib.cpp
  backends/imgui_impl_win32.cpp
  backends/imgui_impl_dx11.cpp
)
target_include_directories(scene3d_imgui SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/backends)
# デモの窓は使わない。MinGW でも日本語入力 (IME) の候補窓の位置合わせを有効にする (既定では MSVC だけ有効)
target_compile_definitions(scene3d_imgui PUBLIC IMGUI_DISABLE_DEMO_WINDOWS IMGUI_ENABLE_WIN32_DEFAULT_IME_FUNCTIONS
                                                UNICODE _UNICODE NOMINMAX)
target_link_libraries(scene3d_imgui PUBLIC d3d11 d3dcompiler dxgi imm32 dwmapi gdi32)
