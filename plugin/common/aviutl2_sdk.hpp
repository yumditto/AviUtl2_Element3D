#pragma once
// AviUtl2 SDK ヘッダを正しい順序で include するためのラッパー (3Dtext から引き継ぎ)
// SDK ヘッダは LPCWSTR / BYTE / int64_t / std::size_t を自前で include せずに使うため、先に用意する
// (SDK サンプルの CMakeLists は /FIstdint.h で同じことをしている)
#include <cstddef>
#include <cstdint>

#include <windows.h>

#include "config2.h"
#include "filter2.h"
#include "logger2.h"
#include "plugin2.h"  // EDIT_SECTION / EDIT_HANDLE / HOST_APP_TABLE
