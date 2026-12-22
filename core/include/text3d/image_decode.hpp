#pragma once
// 3Dシーン M1-5b: 画像ファイルの中身 (バイト列) を読む。Windows の標準の部品 (WIC) が読めない形式だけ
//
// - OpenEXR (.exr): 環境の HDRI と、質感のデータの画像。展開は tinyexr (third_party/tinyexr)
// - TGA (.tga): 質感の画像
// Radiance HDR (.hdr) は environment.hpp の parse_radiance_hdr。ファイルを開く所と WIC は plugin/render の image_file
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "text3d/environment.hpp"
#include "text3d/image_mips.hpp"

namespace text3d {

// EXR を読む (リニアの HDR 値)。1 パートの平らな画像 (走査線・タイル) だけ。αは読まない。
// 色は R・G・B。無ければ「層の名前.R」など最初の層、色が 1 つだけ (Y など) なら白黒とみなす。
// 負の値と NaN は 0、大きすぎる値と無限大は半精度の一番大きな値 (65504) にする。
// shrink_width: 0 でなければ、横がこの値を下回らない範囲で 1/2・1/4… に縮めながら読む (大きな HDRI のメモリと時間を減らす)。
// 失敗したら false と error (日本語の理由)。DWAA / DWAB で圧縮したものは読めない
bool parse_exr(std::span<const std::uint8_t> bytes, EnvImage& out, std::string* error = nullptr, int shrink_width = 0);

// TGA を読む: フルカラー (15・16・24・32 ビット)・白黒 (8・16 ビット)・パレット、それぞれ RLE も。上下左右の向きは直す。
// 32 ビットでαが全部 0 のものは、αを使っていないとみなして不透明にする。失敗したら false と error (日本語の理由)
bool parse_tga(std::span<const std::uint8_t> bytes, Rgba8Image& out, std::string* error = nullptr);

}  // namespace text3d
