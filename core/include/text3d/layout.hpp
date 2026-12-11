#pragma once
// 3Dテキスト コア: 文字コードの変換と、文字の配置 (改行・字間・行間・揃え)
//
// フェーズ1の配置は「1文字 = 1グリフ」の単純な横書き。合字・カーニング・双方向テキスト・
// 縦書きは扱わない (DirectWrite のテキスト解析を使う段階で置き換える)。
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "text3d/outline.hpp"

namespace text3d {

// UTF-16 → コードポイント列。不正なサロゲートは U+FFFD に置き換える
std::u32string utf16_to_utf32(std::u16string_view text);

// フォントの縦方向の寸法 (px、すべて正の値)
struct FontMetrics {
    float ascent = 0.0f;    // ベースラインから上端まで
    float descent = 0.0f;   // ベースラインから下端まで
    float line_gap = 0.0f;  // 行と行の間の推奨の余白
};

enum class Align {
    Left = 0,
    Center = 1,
    Right = 2,
};

struct LayoutParams {
    float letter_spacing = 0.0f;  // 文字送りに足す量 (px)
    float line_spacing = 0.0f;    // 行送りに足す量 (px)
    Align align = Align::Center;
};

struct GlyphPlacement {
    std::size_t text_index = 0;  // 入力のコードポイント列での位置
    char32_t code_point = 0;
    Vec2 origin;  // ベースライン左端の位置 (px)
};

struct TextLayout {
    std::vector<GlyphPlacement> glyphs;
    float width = 0.0f;   // 最も長い行の幅
    float height = 0.0f;  // 1行目の上端から最終行の下端まで
    int line_count = 0;
};

// 文字を並べる。全体の外接矩形 (幅 × 高さ) の中心が原点に来るように置く。
// 改行は \n、\r\n、\r。タブは空白 4 文字分。その他の制御文字 (U+0000〜U+001F, U+007F) は無視する
// advance: コードポイントの文字送り (px)
TextLayout layout_text(std::u32string_view text, const FontMetrics& metrics, const LayoutParams& params,
                       const std::function<float(char32_t)>& advance);

// 文字ごとに大きさ・フォントが違うとき (制御文字 <s>)。advance(i, c) は i 番目の文字の文字送り、
// metrics_at(i) はその文字のフォントの寸法 (空なら全部 metrics)。行の高さはその行の文字の寸法の最大 (空行は metrics)
TextLayout layout_text_styled(std::u32string_view text, const FontMetrics& metrics, const LayoutParams& params,
                              const std::function<float(std::size_t, char32_t)>& advance,
                              const std::function<FontMetrics(std::size_t)>& metrics_at);

}  // namespace text3d
