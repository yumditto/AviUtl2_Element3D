#include <doctest.h>

#include <map>
#include <memory>

#include "test_helpers.hpp"
#include "text3d/layout.hpp"
#include "text3d/rich_text.hpp"
#include "text3d/text_mesh.hpp"

using namespace text3d;
using namespace text3d::test;

TEST_CASE("制御文字: <s> は大きさ・フォント・太字斜体、<s> で戻す") {
    const RichText r = parse_control_tags(U"a<s32>b<s72,メイリオ,BI>c<s>d<s32>e");
    CHECK(r.text == U"abcde");
    REQUIRE(r.styles.size() == 3);
    CHECK(r.styles[1].size == 32.0f);
    CHECK(r.styles[1].font.empty());
    CHECK(r.styles[2].size == 72.0f);
    CHECK(r.styles[2].font == "メイリオ");
    CHECK(r.styles[2].bold);
    CHECK(r.styles[2].italic);
    // 同じスタイルは同じ番号
    CHECK(r.style_of == std::vector<std::uint16_t>{0, 1, 2, 0, 1});
    CHECK_FALSE(r.plain());
    // 大きさを空にするとフォントだけ
    const RichText f = parse_control_tags(U"<s,游ゴシック>x");
    REQUIRE(f.styles.size() == 2);
    CHECK(f.styles[1].size == 0.0f);
    CHECK(f.styles[1].font == "游ゴシック");
}

TEST_CASE("制御文字: <p> は位置のずれ、+/- は足す、<p> で戻す") {
    const RichText r = parse_control_tags(U"a<p10,20,30>b<p+5,,+-10>c<p>d<p,,40>e<p-7,+-3>f");
    CHECK(r.text == U"abcdef");
    const std::vector<Offset3> o = pen_offsets(r);
    REQUIRE(o.size() == 6);
    CHECK(o[0].x == 0.0f);
    CHECK(o[1].x == 10.0f);
    CHECK(o[1].y == 20.0f);
    CHECK(o[1].z == 30.0f);
    CHECK(o[2].x == 15.0f);  // +5
    CHECK(o[2].y == 20.0f);  // 空欄はそのまま
    CHECK(o[2].z == 20.0f);  // +-10 は今のずれから 10 戻す
    CHECK(o[3].x == 0.0f);
    CHECK(o[3].z == 0.0f);
    CHECK(o[4].x == 0.0f);
    CHECK(o[4].z == 40.0f);
    CHECK(o[5].x == -7.0f);  // - だけは負のずれそのもの
    CHECK(o[5].y == -3.0f);
    CHECK(o[5].z == 40.0f);
}

TEST_CASE("制御文字: 色・速度などは読み飛ばし、知らない < や閉じない < は文字のまま") {
    CHECK(parse_control_tags(U"<#ff0000>a<r20>b<w1>c<c>d<?obj.x=1 > 2?>e").text == U"abcde");
    CHECK(parse_control_tags(U"1<2 かつ 3>2").text == U"1<2 かつ 3>2");
    CHECK(parse_control_tags(U"a<").text == U"a<");
    CHECK(parse_control_tags(U"a<sxyz>b").text == U"a<sxyz>b");  // 大きさが数でない
    CHECK(parse_control_tags(U"a<p1,x>b").text == U"a<p1,x>b");
    const RichText plain = parse_control_tags(U"abc");
    CHECK(plain.plain());
    CHECK(plain.style_of.size() == 3);
}

TEST_CASE("layout_text_styled: 文字ごとの文字送り、行の高さはその行で一番大きい文字") {
    const FontMetrics small{8.0f, 2.0f, 0.0f};
    const FontMetrics big{80.0f, 20.0f, 0.0f};
    // 1 行目: 小 小 大、2 行目: 小 小
    const std::u32string text = U"ab\ncd";
    const std::vector<int> is_big{0, 1, 0, 0, 0};
    const TextLayout l = layout_text_styled(
        text, small, {}, [&](std::size_t i, char32_t) { return is_big[i] ? 100.0f : 10.0f; },
        [&](std::size_t i) { return is_big[i] ? big : small; });
    REQUIRE(l.glyphs.size() == 4);
    CHECK(l.width == doctest::Approx(110.0f));
    // 高さ = (80 + 20) + (8 + 2)
    CHECK(l.height == doctest::Approx(110.0f));
    CHECK(l.glyphs[0].origin.y == doctest::Approx(-55.0f + 80.0f));
    CHECK(l.glyphs[1].origin.x - l.glyphs[0].origin.x == doctest::Approx(10.0f));
    // 2 行目のベースライン = 1 行目のベースライン + 20 + 8
    CHECK(l.glyphs[2].origin.y - l.glyphs[0].origin.y == doctest::Approx(28.0f));
    // ふつうの layout_text と同じ結果 (全部同じ寸法のとき)
    const TextLayout a = layout_text(U"ab\ncd", small, {}, [](char32_t) { return 10.0f; });
    const TextLayout b = layout_text_styled(
        U"ab\ncd", small, {}, [](std::size_t, char32_t) { return 10.0f; }, [&](std::size_t) { return small; });
    REQUIRE(a.glyphs.size() == b.glyphs.size());
    for (std::size_t i = 0; i < a.glyphs.size(); ++i) {
        CHECK(a.glyphs[i].origin.x == doctest::Approx(b.glyphs[i].origin.x));
        CHECK(a.glyphs[i].origin.y == doctest::Approx(b.glyphs[i].origin.y));
    }
    CHECK(a.height == doctest::Approx(b.height));
}

namespace {

// 大きさに比例した正方形の文字
class ScaledGlyphs : public GlyphSource {
public:
    explicit ScaledGlyphs(float s) : s_(s) {}
    FontMetrics metrics() override { return {s_ * 0.8f, s_ * 0.2f, 0.0f}; }
    const GlyphData& glyph(char32_t c) override {
        auto it = cache_.find(c);
        if (it != cache_.end()) return it->second;
        GlyphData d;
        d.advance = s_;
        if (c != U' ') d.outline.contours = {square(0.0f, -s_ * 0.7f, s_ * 0.6f)};
        return cache_.emplace(c, d).first->second;
    }

private:
    float s_;
    std::map<char32_t, GlyphData> cache_;
};

float glyph_width(const ExtrudedGlyph& g) {
    float lo = 1e9f, hi = -1e9f;
    for (const auto& v : g.caps) {
        lo = std::min(lo, v.pos.x);
        hi = std::max(hi, v.pos.x);
    }
    return hi - lo;
}

}  // namespace

TEST_CASE("build_text_mesh: 制御文字の大きさとずれ") {
    ScaledGlyphs main_src(100.0f), big_src(200.0f);
    TextMeshParams p;
    p.extrude.depth = 10.0f;
    TextMeshStyles st;
    st.sources = {&main_src, &big_src};
    st.keys = {0u, 7u};
    st.style_of = {0, 1, 0};
    TextMeshCache cache;
    const TextMesh m = build_text_mesh(U"AAA", main_src, p, &cache, &st);
    REQUIRE(m.glyphs.size() == 3);
    CHECK(glyph_width(m.glyphs[0]) == doctest::Approx(60.0f));
    CHECK(glyph_width(m.glyphs[1]) == doctest::Approx(120.0f));
    CHECK(m.layout.width == doctest::Approx(400.0f));
    CHECK(cache.glyphs.size() == 2);  // 同じ文字でもスタイルごとに別

    // z のずれは文字ごとの縁取りになり、文字と一緒に奥へ
    TextMeshParams pb = p;
    BorderLayerParams lp;
    lp.width = 4.0f;
    pb.borders.layers = {lp};
    TextMeshStyles moved;
    moved.sources = {&main_src};
    moved.keys = {0u};
    moved.offsets = {{}, {5.0f, -3.0f, 50.0f}, {}};
    const TextMesh plain = build_text_mesh(U"AAA", main_src, p, nullptr, nullptr);
    const TextMesh z = build_text_mesh(U"AAA", main_src, pb, nullptr, &moved);
    REQUIRE(z.glyphs.size() == 3);
    CHECK(z.borders.empty());
    CHECK(z.glyphs[1].center.z - z.glyphs[0].center.z == doctest::Approx(50.0f));
    CHECK(z.layout.glyphs[1].origin.x - plain.layout.glyphs[1].origin.x == doctest::Approx(5.0f));
    CHECK(z.layout.glyphs[1].origin.y - plain.layout.glyphs[1].origin.y == doctest::Approx(-3.0f));
}
