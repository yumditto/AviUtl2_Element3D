// tinyexr の実装を 1 か所でコンパイルする (text3d_core の image_decode.cpp はヘッダだけを使う)
#include <zlib.h>

#define TINYEXR_IMPLEMENTATION
#include "tinyexr.h"
