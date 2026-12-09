// 固定した版の AviUtl2 SDK ヘッダと core を同じ翻訳単位で include し、
// Windows のコンパイラ設定で衝突 (マクロ・警告) が無いかを CI で確かめるだけのファイル
#include "aviutl2_sdk.hpp"
#include "text3d/math.hpp"
#include "text3d/text_mesh.hpp"

namespace scene3d::sdk_check {

// SDK が公開する型が見えていることだけを確かめる (挙動は持たない)
[[maybe_unused]] HOST_APP_TABLE* host_table = nullptr;
[[maybe_unused]] EDIT_HANDLE* edit_handle = nullptr;
[[maybe_unused]] LOG_HANDLE* log_handle = nullptr;
[[maybe_unused]] CONFIG_HANDLE* config_handle = nullptr;

}  // namespace scene3d::sdk_check
