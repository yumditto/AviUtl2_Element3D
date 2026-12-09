#pragma once
// 3Dテキスト コア: 文字ごとの質感 (「確」だけ赤金、のように一部の文字の質感を変える)
//
// 指定は「文字で指定」(書いた文字と同じ文字すべて) か「何文字目で指定」("1,3-5"。1 始まりで空白・改行は数えない)。
// 変えるのは文字そのもの (FaceId::layer 0) の面だけで、縁取りはそのまま。
// 頂点には文字列での位置 (MeshVertex::letter = ExtrudedGlyph::text_index) が付いていて、
// 位置ごとの番号表 (letter_material_ids) を引いて材質を選ぶ。表は質感を変えても形を作り直さずに作れる。
// B方式のシェーダ (scene.hlsl の letter_material_id) はここの表を定数バッファに詰めたものを引く。
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "text3d/mesh.hpp"
#include "text3d/pbr.hpp"

namespace text3d {

inline constexpr int kMaxLetterMaterials = 3;
// 番号表を作る文字列の長さの上限 (これより後ろの文字は変えない)。GPU の表 (4 ビット × 1024) と合わせる
inline constexpr std::size_t kMaxLetterMaterialLetters = 1024;

enum class LetterSelect : std::uint8_t {
    None = 0,        // 使わない
    Characters = 1,  // spec に書いた文字と同じ文字すべて (空白は無視)
    Positions = 2,   // 何文字目か ("1,3-5"。1 始まり、空白・改行は数えない)
};

struct LetterMaterial {
    LetterSelect select = LetterSelect::None;
    std::u32string spec;
    FaceMaterials materials;  // 文字の 4 面の材質
    bool gradient = false;    // 文字のグラデーションも掛ける (false なら掛けない)
};
using LetterMaterials = std::array<LetterMaterial, kMaxLetterMaterials>;

// 空白・改行として数えない文字 (半角・全角の空白、タブ、改行)
bool is_letter_space(char32_t c);

// "1,3-5" → 何文字目かの範囲 (1 始まり、両端を含む)。区切りは , 、 空白、範囲は - 〜 ～ ー － (全角数字も可)。
// 読めない部分は飛ばす
std::vector<std::array<int, 2>> parse_letter_positions(std::u32string_view spec);

// text の位置ごとの番号 (0 = 変えない、k = letters[k - 1])。後ろの指定ほど優先。
// 長さは min(text.size(), kMaxLetterMaterialLetters)
std::vector<std::uint8_t> letter_material_ids(std::u32string_view text, const LetterMaterials& letters);

// 頂点の材質: 文字そのもの (layer 0) で ids に番号があればその材質、なければ mesh_material
const PbrMaterial& letter_mesh_material(const MeshMaterials& m, const LetterMaterials& letters,
                                        const std::vector<std::uint8_t>& ids, FaceId face, std::uint32_t letter);
// その頂点の番号 (0 = 変えない)
int letter_material_id(const std::vector<std::uint8_t>& ids, FaceId face, std::uint32_t letter);

}  // namespace text3d
