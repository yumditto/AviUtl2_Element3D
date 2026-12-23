#pragma once
// 3Dシーン core: 配布されている PBR テクスチャのセットを、ファイルの名前で質感のスロットに振り分ける
// (M1-5b。docs/m1-material-design.md 6.1・4.9)
//
// 1 つの質感 = 数枚の画像の組 (例 Wood049_2K-JPG_Color.jpg・Wood049_2K-JPG_NormalGL.jpg …)。名前を _ - 空白 . と
// 小文字から大文字への変わり目で語に区切り、後ろから種類の語 (color・nor_gl・rough・arm …) を探す。
// 種類の語より前が同じものを 1 つのセットとみなす。画像の中身は見ない。
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/scene.hpp"

namespace scene3d {

// 画像の種類 (スロットより細かい)
enum class PbrMap {
    BaseColor,
    Metallic,
    Roughness,
    Gloss,       // 光沢 (粗さの逆)
    Packed,      // AO = R・粗さ = G・金属感 = B のまとめ画像 (arm・orm)
    MetalRough,  // 粗さ = G・金属感 = B (glTF。R は使わない)
    NormalGl,    // 法線 (緑が上。名前に向きが無いものもこれ)
    NormalDx,    // 法線 (緑が下)
    Occlusion,
    Emission,
    Opacity,
    Height,      // 高さ (明るいほど高い。M1-11)
    Other,       // 使わない種類 (specular・translucency など)
};

struct PbrName {
    std::string set;     // 種類の語より前 (解像度を除く。例 "Wood049")。空もある
    PbrMap map = PbrMap::Other;
    int resolution = 0;  // 横の画素数の目安 (2K = 2048)。名前に無ければ 0
};
// ファイルの名前 (パスでもよい) を読む。種類の語が無ければ false (out.set は拡張子と解像度を除いた名前)
bool parse_pbr_name(std::string_view file, PbrName& out);

// 1 つのセット。スロットごとに選んだ画像のパス (空ならなし)
struct PbrSet {
    std::string name;  // 質感の名前 (種類の語より前。無ければフォルダの名前)
    std::string base_color, metallic, roughness, gloss, packed, metal_rough, normal, occlusion, emission, opacity, height;
    bool normal_directx = false;
};
// 画像の拡張子か (大文字小文字は区別しない)
bool is_image_file_name(std::string_view file);
// 画像のパス (UTF-8) をフォルダとセットの名前ごとにまとめる。画像でないもの・種類の分からないものは除く。
// 同じ種類が何枚もあれば、向きの分かる OpenGL の法線 → 大きな解像度 → 読める形式の順に 1 枚選ぶ。
// 基本色があるか、2 枚以上あるものだけをセットとみなす。順はパスの順
std::vector<PbrSet> find_pbr_sets(std::span<const std::string> paths);
// picked (選んだ 1 枚) と同じセットを、同じフォルダのファイルから探す。picked に種類の語が無ければ空
std::vector<PbrSet> find_pbr_set_of(std::string_view picked, std::span<const std::string> siblings);

// セットから新しい質感を作って一覧の最後に足す。足した id。project_file はパスを相対にする元 (空なら絶対のまま)。
// 値は画像どおりに見えるもの。金属感の画像が無ければ金属感 0、粗さの画像が無ければ粗さ 0.5、不透明度の画像は切り抜き。
// 金属感・粗さが別々の画像とまとめ画像の両方あれば、別々の画像を使う
std::string add_pbr_set(Scene& scene, const PbrSet& set, std::string_view project_file);

}  // namespace scene3d
