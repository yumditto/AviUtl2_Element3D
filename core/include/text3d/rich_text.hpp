#pragma once
// 3Dテキスト コア: 文字列の中の制御文字 (AviUtl のテキストと同じ書き方) を読む
//
//   <s大きさ,フォント,BI>  ここから後ろの文字の大きさ (px)・フォント・太字 (B)・斜体 (I)。<s> で元に戻す。
//                          空の欄は元のまま (例: <s,メイリオ> はフォントだけ変える)
//   <pX,Y,Z>               ここから後ろの文字を元の位置から (X, Y, Z) ずらす (y は下、z は奥が +)。
//                          + を付けた欄は今のずれに足す (+-30 で 30 戻す)。- だけの欄は負のずれそのもの。
//                          <p> で戻す (AviUtl は描く位置そのものを指定するが、3D の文字列では並べた位置からのずれにする)
//   <#…> <r…> <w…> <c…> <?…?>  色・表示速度・待ち・消去・スクリプト。今は文字として出さないだけ (効果なし)
// 上のどれにも当たらない < は普通の文字として残す。
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace text3d {

struct RichStyle {
    float size = 0.0f;  // px。0 なら既定 (オブジェクトの大きさ)
    std::string font;   // UTF-8。空なら既定
    bool bold = false;
    bool italic = false;
    bool operator==(const RichStyle&) const = default;
};

// index の文字から後ろのずれを変える
struct PenMove {
    std::size_t index = 0;
    float value[3]{0.0f, 0.0f, 0.0f};
    bool set[3]{false, false, false};       // その欄を書いた
    bool relative[3]{false, false, false};  // + 付き (今のずれに足す)
    bool reset = false;                     // <p> (ずれを 0 に)
};

struct RichText {
    std::u32string text;                   // 制御文字を除いた文字列
    std::vector<std::uint16_t> style_of;   // text と同じ長さ。styles の番号
    std::vector<RichStyle> styles{RichStyle{}};  // [0] = 既定 (タグなし)
    std::vector<PenMove> moves;            // index の小さい順
    bool plain() const { return styles.size() == 1 && moves.empty(); }
};

// コードポイント列 → UTF-8
std::string utf32_to_utf8(std::u32string_view s);

RichText parse_control_tags(std::u32string_view source);

// moves を文字ごとのずれ (text と同じ長さ) にする
struct Offset3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};
std::vector<Offset3> pen_offsets(const RichText& rich);

}  // namespace text3d
