#include "text3d/layout.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

namespace {

constexpr char32_t kReplacement = 0xFFFD;
constexpr int kTabWidth = 4;

bool is_high_surrogate(char16_t c) { return c >= 0xD800 && c <= 0xDBFF; }
bool is_low_surrogate(char16_t c) { return c >= 0xDC00 && c <= 0xDFFF; }
bool is_ignored_control(char32_t c) { return (c < 0x20 && c != U'\t' && c != U'\n' && c != U'\r') || c == 0x7F; }

float finite_or_zero(float v) { return std::isfinite(v) ? v : 0.0f; }

}  // namespace

std::u32string utf16_to_utf32(std::u16string_view text) {
    std::u32string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char16_t c = text[i];
        if (is_high_surrogate(c)) {
            if (i + 1 < text.size() && is_low_surrogate(text[i + 1])) {
                const char32_t hi = static_cast<char32_t>(c - 0xD800);
                const char32_t lo = static_cast<char32_t>(text[i + 1] - 0xDC00);
                out.push_back(0x10000 + (hi << 10) + lo);
                ++i;
            } else {
                out.push_back(kReplacement);
            }
        } else if (is_low_surrogate(c)) {
            out.push_back(kReplacement);
        } else {
            out.push_back(c);
        }
    }
    return out;
}

TextLayout layout_text(std::u32string_view text, const FontMetrics& metrics, const LayoutParams& params,
                       const std::function<float(char32_t)>& advance) {
    struct Line {
        std::size_t first = 0;  // glyphs の範囲
        std::size_t last = 0;
        float width = 0.0f;
    };
    TextLayout layout;
    std::vector<Line> lines(1);
    const float spacing = finite_or_zero(params.letter_spacing);
    float pen = 0.0f;

    auto end_line = [&]() {
        Line& line = lines.back();
        line.last = layout.glyphs.size();
        // 字間は文字と文字の間にだけ入れる (行末の分は幅に含めない)
        line.width = line.last > line.first ? pen - spacing : 0.0f;
        lines.push_back({layout.glyphs.size(), layout.glyphs.size(), 0.0f});
        pen = 0.0f;
    };

    for (std::size_t i = 0; i < text.size(); ++i) {
        const char32_t c = text[i];
        if (c == U'\r') {
            if (i + 1 < text.size() && text[i + 1] == U'\n') ++i;
            end_line();
            continue;
        }
        if (c == U'\n') {
            end_line();
            continue;
        }
        if (is_ignored_control(c)) continue;
        float adv = 0.0f;
        if (c == U'\t') {
            adv = finite_or_zero(advance(U' ')) * static_cast<float>(kTabWidth);
        } else {
            adv = finite_or_zero(advance(c));
            layout.glyphs.push_back({i, c, {pen, 0.0f}});
        }
        pen += adv + spacing;
    }
    // 最終行を閉じる (end_line は次の行を足すので、足した空行を取り除く)
    end_line();
    lines.pop_back();

    const float ascent = finite_or_zero(metrics.ascent);
    const float descent = finite_or_zero(metrics.descent);
    const float line_advance = ascent + descent + finite_or_zero(metrics.line_gap) + finite_or_zero(params.line_spacing);
    layout.line_count = static_cast<int>(lines.size());
    for (const auto& line : lines) layout.width = std::max(layout.width, line.width);
    layout.height = line_advance * static_cast<float>(lines.size() - 1) + ascent + descent;

    // 外接矩形の中心を原点に置く
    const float top = -layout.height * 0.5f;
    for (std::size_t li = 0; li < lines.size(); ++li) {
        const Line& line = lines[li];
        float x0 = -layout.width * 0.5f;
        if (params.align == Align::Center) {
            x0 = -line.width * 0.5f;
        } else if (params.align == Align::Right) {
            x0 = layout.width * 0.5f - line.width;
        }
        const float baseline = top + ascent + line_advance * static_cast<float>(li);
        for (std::size_t g = line.first; g < line.last; ++g) {
            layout.glyphs[g].origin.x += x0;
            layout.glyphs[g].origin.y = baseline;
        }
    }
    return layout;
}

}  // namespace text3d
