#pragma once
// glTF・GLB に埋め込まれた画像の取り出し (M1-9)。中身 (PNG・JPG のバイト列) を返すだけで、画素には直さない
#include <cstdint>
#include <string>
#include <vector>

namespace scene3d {

// path (UTF-8) のモデルの images[index] の中身。別のファイルの画像 (uri がファイル名) は対象外。
// GLB・.bin の中の画像は、ファイル全体ではなくその範囲だけを読む (大きなモデルで何枚も読むため)。
// 失敗したら false と理由
bool read_gltf_image(const std::string& path, int index, std::vector<std::uint8_t>& out, std::string& error);

}  // namespace scene3d
