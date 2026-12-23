#include <doctest.h>

#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

#include "test_helpers.hpp"
#include "text3d/math.hpp"
#include "text3d/parallel.hpp"
#include "text3d/text_mesh.hpp"

using namespace text3d;
using namespace text3d::test;

namespace {

// テスト用の字形: 'O' = 穴あき正方形, '#' = 重なった2つの正方形, ' ' = 空白, '?' = 未対応 (.notdef = 小さな正方形)
class FakeGlyphs : public GlyphSource {
public:
    FontMetrics metrics() override { return {40.0f, 10.0f, 0.0f}; }
    const GlyphData& glyph(char32_t c) override {
        ++calls[c];
        auto it = cache_.find(c);
        if (it != cache_.end()) return it->second;
        GlyphData d;
        d.advance = 40.0f;
        if (c == U'O') {
            d.outline.contours = {square(0, -30, 30), reversed(square(10, -20, 10))};
        } else if (c == U'#') {
            d.outline.contours = {square(0, -30, 20), square(10, -30, 20)};
        } else if (c == U'!') {
            d.outline.contours = {{{0, 0}, {10, 0}, {20, 0}}};  // 面積ゼロ → 分割失敗
        } else if (c != U' ') {
            d.outline.contours = {square(5, -20, 10)};
        }
        return cache_.emplace(c, d).first->second;
    }
    std::map<char32_t, int> calls;

private:
    std::map<char32_t, GlyphData> cache_;
};

TextMeshParams params() {
    TextMeshParams p;
    p.extrude.depth = 20.0f;
    return p;
}

}  // namespace

TEST_CASE("build_text_mesh: 空文字列・空白のみは空のメッシュ") {
    FakeGlyphs src;
    CHECK(build_text_mesh(U"", src, params()).empty());
    const TextMesh m = build_text_mesh(U"  \n ", src, params());
    CHECK(m.empty());
    CHECK(m.bounds.min.x == 0.0f);
    CHECK(m.layout.line_count == 2);
}

TEST_CASE("build_text_mesh: 文字ごとに閉じた立体を作り、全体は中央に置かれる") {
    FakeGlyphs src;
    const TextMesh m = build_text_mesh(U"O#O?", src, params());
    REQUIRE(m.glyphs.size() == 4);
    for (const auto& g : m.glyphs) {
        TriangleList t = g.walls;
        t.insert(t.end(), g.caps.begin(), g.caps.end());
        check_triangle_winding(t);
        CHECK(is_closed_manifold(t));
    }
    // 幅 160 の行が中央揃え → x は -80 から
    CHECK(m.bounds.min.x == doctest::Approx(-80.0f));
    CHECK(m.bounds.min.z == doctest::Approx(-10.0f));
    CHECK(m.bounds.max.z == doctest::Approx(10.0f));
    CHECK(m.failed_glyphs == 0);
    CHECK(m.triangle_count > 0);
}

TEST_CASE("build_text_mesh: 分割できない字形は数えて飛ばす") {
    FakeGlyphs src;
    const TextMesh m = build_text_mesh(U"O!O", src, params());
    CHECK(m.glyphs.size() == 2);
    CHECK(m.failed_glyphs == 1);
}

TEST_CASE("build_text_mesh: ベベル付きでも文字ごとに閉じた立体") {
    FakeGlyphs src;
    TextMeshParams p = params();
    p.extrude.bevel = {BevelSides::Both, BevelProfile::Round, 3.0f, 4.0f, 4};
    const TextMesh m = build_text_mesh(U"O#O?", src, p);
    REQUIRE(m.glyphs.size() == 4);
    for (const auto& g : m.glyphs) {
        TriangleList t = g.walls;
        t.insert(t.end(), g.caps.begin(), g.caps.end());
        check_triangle_winding(t);
        CHECK(is_closed_manifold(t));
        bool has_bevel = false;
        for (const auto& v : g.walls) has_bevel = has_bevel || v.face.group == FaceGroup::FrontBevel;
        CHECK(has_bevel);
    }
    CHECK(m.bounds.min.z == doctest::Approx(-10.0f));
}

TEST_CASE("build_text_mesh: 縁取りは全文字でつながった形で、外側へ広がる") {
    FakeGlyphs src;
    TextMeshParams p = params();
    BorderLayerParams lp;
    lp.width = 6.0f;  // 文字の間 (10px 以上) をつなぐには足りるか: '?' は 5〜15、次の文字は 45〜 → 間 30
    lp.join = BorderJoin::Miter;
    p.borders.layers = {lp, lp};
    const TextMesh plain = build_text_mesh(U"??", src, params());
    const TextMesh m = build_text_mesh(U"??", src, p);
    REQUIRE(m.glyphs.size() == 2);
    REQUIRE(m.borders.size() == 2);
    CHECK(m.bounds.min.x == doctest::Approx(plain.bounds.min.x - 12.0f));
    CHECK(m.bounds.max.x == doctest::Approx(plain.bounds.max.x + 12.0f));
    CHECK(m.bounds.max.z == doctest::Approx(plain.bounds.max.z + 4.0f));  // 奥ずらし 2 x 2
    for (size_t i = 0; i < m.borders.size(); ++i) {
        for (const auto& v : m.borders[i].walls) CHECK(v.face.layer == i + 1);
    }
    for (const auto& v : m.glyphs[0].caps) CHECK(v.face.layer == 0);
    CHECK(concat_triangles(m).size() / 3 == m.triangle_count);
    // 側面の奥行きの範囲 (縁ごと): 側面の頂点の z の最小・最大
    for (int layer = 0; layer <= 2; ++layer) {
        CAPTURE(layer);
        float lo = 1e30f, hi = -1e30f;
        for (const MeshVertex& v : concat_triangles(m)) {
            if (v.face.group != FaceGroup::Side || v.face.layer != layer) continue;
            lo = std::min(lo, v.pos.z);
            hi = std::max(hi, v.pos.z);
        }
        REQUIRE(hi > lo);
        CHECK(m.side_z[static_cast<size_t>(layer)].x == lo);
        CHECK(m.side_z[static_cast<size_t>(layer)].y == hi);
    }
    CHECK(m.side_z[3].x == 0.0f);
    CHECK(m.side_z[3].y == 0.0f);
    // 縁ごとの外接直方体: 文字は letters_bounds、外側の縁取りほど広い
    CHECK(m.layer_bounds[0].min.x == doctest::Approx(m.letters_bounds.min.x));
    CHECK(m.layer_bounds[0].max.y == doctest::Approx(m.letters_bounds.max.y));
    CHECK(m.layer_bounds[1].min.x == doctest::Approx(plain.bounds.min.x - 6.0f));
    CHECK(m.layer_bounds[2].min.x == doctest::Approx(plain.bounds.min.x - 12.0f));
    CHECK(m.layer_bounds[2].max.x == doctest::Approx(m.bounds.max.x));
    CHECK(m.layer_bounds[3].min.x == 0.0f);
    CHECK(m.layer_bounds[3].max.x == 0.0f);
}

TEST_CASE("build_text_mesh: 頂点に文字列での位置 (文字ごとの質感用) を付ける") {
    FakeGlyphs src;
    TextMeshParams p = params();
    BorderLayerParams lp;
    lp.width = 4.0f;
    p.borders.layers = {lp};
    const TextMesh m = build_text_mesh(U"O O", src, p);  // 空白は形が無いので glyphs は 2 つ
    REQUIRE(m.glyphs.size() == 2);
    for (const MeshVertex& v : m.glyphs[0].caps) CHECK(v.letter == 0u);
    for (const MeshVertex& v : m.glyphs[1].walls) CHECK(v.letter == 2u);
    for (const ExtrudedGlyph& b : m.borders) {
        for (const MeshVertex& v : b.caps) CHECK(v.letter == kNoLetter);
    }
}

TEST_CASE("build_text_mesh: 動かす前の位置と文字の外接矩形を頂点に付ける") {
    FakeGlyphs src;
    TextMeshParams p = params();
    BorderLayerParams lp;
    lp.width = 4.0f;
    p.borders.layers = {lp};
    const TextMesh m = build_text_mesh(U"OA", src, p);
    REQUIRE(m.glyphs.size() == 2);
    REQUIRE(!m.borders.empty());
    // 文字ごとの矩形は互いに違い、文字だけの範囲 letters_bounds に収まる
    const MeshVertex& a = m.glyphs[0].caps.front();
    const MeshVertex& b = m.glyphs[1].caps.front();
    CHECK(a.glyph_lo_x < b.glyph_lo_x);
    CHECK(a.glyph_hi_x - a.glyph_lo_x == doctest::Approx(30.0f));  // 'O' は 30px 角
    CHECK(b.glyph_hi_x - b.glyph_lo_x == doctest::Approx(10.0f));  // それ以外は 10px 角
    CHECK(m.letters_bounds.min.x == doctest::Approx(a.glyph_lo_x));
    CHECK(m.letters_bounds.max.x == doctest::Approx(b.glyph_hi_x));
    // 縁取りは文字全体の矩形 (縁取りの外形より内側)
    const MeshVertex& e = m.borders[0].caps.front();
    CHECK(e.glyph_lo_x == doctest::Approx(m.letters_bounds.min.x));
    CHECK(e.glyph_hi_y == doctest::Approx(m.letters_bounds.max.y));
    CHECK(m.bounds.min.x < m.letters_bounds.min.x);
    // rest は作ったときの位置
    for (const auto& g : m.glyphs) {
        for (const MeshVertex& v : g.walls) {
            CHECK(v.rest.x == v.pos.x);
            CHECK(v.rest.z == v.pos.z);
        }
    }
}

namespace {

bool same_vertices(const TriangleList& a, const TriangleList& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const MeshVertex& x = a[i];
        const MeshVertex& y = b[i];
        const bool same = x.pos.x == y.pos.x && x.pos.y == y.pos.y && x.pos.z == y.pos.z && x.normal.x == y.normal.x &&
                          x.normal.y == y.normal.y && x.normal.z == y.normal.z && x.face.group == y.face.group &&
                          x.face.segment == y.face.segment && x.face.layer == y.face.layer &&
                          x.rest.x == y.rest.x &&
                          x.rest.y == y.rest.y && x.rest.z == y.rest.z && x.glyph_lo_x == y.glyph_lo_x &&
                          x.glyph_hi_y == y.glyph_hi_y;
        if (!same) return false;
    }
    return true;
}

}  // namespace

TEST_CASE("build_text_mesh: 作り置きを使っても結果は同じで、変わった部分だけ作り直す") {
    FakeGlyphs src;
    TextMeshParams base = params();
    base.extrude.bevel = {BevelSides::Front, BevelProfile::Round, 3.0f, 3.0f, 4};
    BorderLayerParams lp;
    lp.width = 5.0f;
    lp.bevel = {BevelSides::Front, BevelProfile::Round, 1.5f, 1.5f, 3};
    base.borders.layers = {lp, lp, lp};

    TextMeshCache cache;
    const auto check_same = [&](const TextMeshParams& p, const std::u32string& text) {
        FakeGlyphs fresh_src;
        const TextMesh expected = build_text_mesh(text, fresh_src, p);
        const TextMesh got = build_text_mesh(text, src, p, &cache);
        CHECK(got.triangle_count == expected.triangle_count);
        CHECK(same_vertices(concat_triangles(got), concat_triangles(expected)));
        CHECK(got.borders.size() == expected.borders.size());
    };

    check_same(base, U"O#O?");
    CHECK(cache.rebuilt_shapes == 3);
    CHECK(cache.borders.rebuilt_2d == 3);

    // ベベルの深さ・奥行き: 文字の 2D も縁取りの 2D も作り直さない
    TextMeshParams p = base;
    p.extrude.bevel.depth = 5.0f;
    p.extrude.depth = 26.0f;
    check_same(p, U"O#O?");
    CHECK(cache.rebuilt_shapes == 0);
    CHECK(cache.rebuilt_bevels == 0);
    CHECK(cache.borders.rebuilt_2d == 0);
    CHECK(cache.borders.rebuilt_3d == 3);

    // 文字のベベルの幅: 文字のベベルだけ作り直し、縁取りはそのまま
    p.extrude.bevel.width = 2.0f;
    check_same(p, U"O#O?");
    CHECK(cache.rebuilt_shapes == 0);
    CHECK(cache.rebuilt_bevels == 3);
    CHECK(cache.borders.rebuilt_2d == 0);
    CHECK(cache.borders.rebuilt_3d == 0);

    // 2 本目の縁の太さ: 2 本目と 3 本目だけ
    p.borders.layers[1].width = 7.0f;
    check_same(p, U"O#O?");
    CHECK(cache.rebuilt_bevels == 0);
    CHECK(cache.borders.rebuilt_2d == 2);

    // 3 本目の奥ずらし: 3 本目の 3D だけ
    p.borders.layers[2].step_back = 4.0f;
    check_same(p, U"O#O?");
    CHECK(cache.borders.rebuilt_2d == 0);
    CHECK(cache.borders.rebuilt_3d == 1);

    // 2 本目を無くす → 3 本目は土台が変わるので作り直す。
    // 戻すと 2 本目は残っていた前回のもの、3 本目は土台がまた変わるので作り直す
    p.borders.layers[1].width = 0.0f;
    check_same(p, U"O#O?");
    CHECK(cache.borders.rebuilt_2d == 1);
    p.borders.layers[1].width = 7.0f;
    check_same(p, U"O#O?");
    CHECK(cache.borders.rebuilt_2d == 1);

    // 字間・文字列: 文字の形は使い回し、つながった縁取りは作り直す
    p.layout.letter_spacing = 3.0f;
    check_same(p, U"O#O?");
    CHECK(cache.rebuilt_shapes == 0);
    CHECK(cache.borders.rebuilt_2d == 3);
    check_same(p, U"?O");
    CHECK(cache.rebuilt_shapes == 0);
    CHECK(cache.glyphs.size() == 2);  // 使わなくなった '#' は捨てる

    // 文字ごとの縁取り (文字アニメ用) も同じ
    p.borders_per_glyph = true;
    check_same(p, U"O#O?");
    p.borders.layers[0].width = 3.0f;
    check_same(p, U"O#O?");
    p.extrude.bevel.width = 2.5f;
    check_same(p, U"O#O?");
    CHECK(cache.glyphs.at(U'O').borders.rebuilt_2d == 0);
}

TEST_CASE("parallel_for: すべての添字を 1 回ずつ行い、例外は投げ直す") {
    std::vector<int> hits(1000, 0);
    std::atomic<int> total{0};
    parallel_for(hits.size(), [&](size_t i) {
        hits[i] += 1;
        total += 1;
    });
    CHECK(total.load() == 1000);
    bool all_once = true;
    for (int h : hits) all_once = all_once && h == 1;
    CHECK(all_once);
    parallel_for(0, [](size_t) { FAIL("呼ばれない"); });
    CHECK_THROWS_AS(parallel_for(50, [](size_t i) {
                        if (i == 17) throw std::runtime_error("x");
                    }),
                    std::runtime_error);
}

TEST_CASE("parallel_for: スレッドを作り直さず、入れ子でも別々のスレッドからでも全部行う") {
    // 何度呼んでも、仕事をするスレッドは呼び出し元を含めてコア数まで
    std::mutex mutex;
    std::set<std::thread::id> ids;
    for (int call = 0; call < 200; ++call) {
        parallel_for(16, [&](size_t) {
            const std::lock_guard lock(mutex);
            ids.insert(std::this_thread::get_id());
        });
    }
    CHECK(ids.size() <= std::max(1u, std::thread::hardware_concurrency()));
    // 別々のスレッドから、入れ子で
    std::atomic<int> total{0};
    std::vector<std::thread> callers;
    for (int t = 0; t < 3; ++t) {
        callers.emplace_back([&] {
            for (int call = 0; call < 50; ++call) {
                parallel_for(8, [&](size_t) { parallel_for(8, [&](size_t) { ++total; }); });
            }
        });
    }
    for (std::thread& t : callers) t.join();
    CHECK(total.load() == 3 * 50 * 64);
}
