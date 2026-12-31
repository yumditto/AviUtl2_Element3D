#pragma once
// 3Dシーン core: 描いた絵を劣化なしで詰めてメモリに残す (M2-76 の先読み。方式の比較は docs/m3-operation.md の「PR 4」)
//
// 面ごと (B・G・R・α、奥行きなら下の桁・上の桁) に分け、上か左の画素との差を、16 画素ごとに要るビット数だけで並べる。3D の絵は隣どうしの差が
// 小さく、背景は全部 0 なので、そのまま持つより小さくなる。戻す速さを優先し、可変長の符号や辞書は使わない (SSE2 だけで書ける)。
// 横長の帯に分けて独立に詰めるので、戻すときは CPU のコアに分けられる
#include <cstddef>
#include <cstdint>
#include <vector>

namespace scene3d {

struct PackedPicture {
    int width = 0;
    int height = 0;
    int channels = 0;                 // 1 画素のバイト数。4 = BGRA8、2 = 奥行き (下の桁・上の桁)
    std::vector<std::size_t> bands;   // 帯ごとの bytes の始まり
    std::vector<std::uint8_t> bytes;
    bool empty() const { return bands.empty(); }
    std::size_t memory() const { return bytes.size() + bands.size() * sizeof(std::size_t); }
};

// pixels: 左上から。pitch: 1 行のバイト数。channels は 2 か 4。大きさがおかしければ空。
// 戻した絵は、元の絵と 1 バイトも違わない
PackedPicture pack_picture(const std::uint8_t* pixels, int width, int height, int channels, std::size_t pitch);
void unpack_picture(const PackedPicture& packed, std::uint8_t* pixels, std::size_t pitch);

}  // namespace scene3d
