#include <doctest.h>

#include "text3d/layout.hpp"

using namespace text3d;

namespace {

const FontMetrics kMetrics{80.0f, 20.0f, 10.0f};  // 行送り = 110
float advance10(char32_t) { return 10.0f; }

}  // namespace

TEST_CASE("utf16_to_utf32: サロゲートペアと不正なサロゲート") {
    CHECK(utf16_to_utf32(u"Aあ") == U"Aあ");
    CHECK(utf16_to_utf32(u"\U0001F600") == U"\U0001F600");  // 絵文字 (サロゲートペア)
    const char16_t lone_high[] = {u'a', 0xD800, u'b', 0};
    CHECK(utf16_to_utf32(lone_high) == U"a�b");
    const char16_t lone_low[] = {0xDC00, 0};
    CHECK(utf16_to_utf32(lone_low) == U"�");
    const char16_t trailing_high[] = {u'x', 0xDBFF, 0};
    CHECK(utf16_to_utf32(trailing_high) == U"x�");
    CHECK(utf16_to_utf32(u"").empty());
}

TEST_CASE("layout_text: 空文字列") {
    const TextLayout l = layout_text(U"", kMetrics, {}, advance10);
    CHECK(l.glyphs.empty());
    CHECK(l.line_count == 1);
    CHECK(l.width == 0.0f);
}

TEST_CASE("layout_text: 1行・中央揃え・字間") {
    LayoutParams p;
    p.letter_spacing = 5.0f;
    const TextLayout l = layout_text(U"abc", kMetrics, p, advance10);
    REQUIRE(l.glyphs.size() == 3);
    CHECK(l.width == doctest::Approx(40.0f));  // 10*3 + 5*2 (行末の字間は含めない)
    CHECK(l.height == doctest::Approx(100.0f));
    CHECK(l.glyphs[0].origin.x == doctest::Approx(-20.0f));
    CHECK(l.glyphs[1].origin.x == doctest::Approx(-5.0f));
    CHECK(l.glyphs[2].origin.x == doctest::Approx(10.0f));
    // 上端 = -50 → ベースライン = -50 + ascent
    CHECK(l.glyphs[0].origin.y == doctest::Approx(30.0f));
}

TEST_CASE("layout_text: 改行 (\\n, \\r\\n, \\r) と揃え") {
    for (Align a : {Align::Left, Align::Center, Align::Right}) {
        LayoutParams p;
        p.align = a;
        p.line_spacing = 4.0f;
        const TextLayout l = layout_text(U"abcd\r\nab\rx\ny", kMetrics, p, advance10);
        CHECK(l.line_count == 4);
        REQUIRE(l.glyphs.size() == 8);
        CHECK(l.width == doctest::Approx(40.0f));
        CHECK(l.height == doctest::Approx(114.0f * 3 + 100.0f));
        // 2行目 "ab" の先頭
        const GlyphPlacement& a0 = l.glyphs[4];
        CHECK(a0.code_point == U'a');
        if (a == Align::Left) CHECK(a0.origin.x == doctest::Approx(-20.0f));
        if (a == Align::Center) CHECK(a0.origin.x == doctest::Approx(-10.0f));
        if (a == Align::Right) CHECK(a0.origin.x == doctest::Approx(0.0f));
        CHECK(a0.origin.y - l.glyphs[0].origin.y == doctest::Approx(114.0f));
        CHECK(l.glyphs[7].origin.y - l.glyphs[0].origin.y == doctest::Approx(114.0f * 3));
    }
}

TEST_CASE("layout_text: タブは空白4つ分、制御文字は無視、空行も行として数える") {
    LayoutParams p;
    p.align = Align::Left;
    const TextLayout l = layout_text(U"a\tb\x01\x7f\n\nc", kMetrics, p, advance10);
    REQUIRE(l.glyphs.size() == 3);
    CHECK(l.line_count == 3);
    CHECK(l.glyphs[1].code_point == U'b');
    CHECK(l.glyphs[1].origin.x - l.glyphs[0].origin.x == doctest::Approx(50.0f));
    CHECK(l.glyphs[2].origin.y - l.glyphs[0].origin.y == doctest::Approx(220.0f));
    CHECK(l.glyphs[1].text_index == 2);
}
