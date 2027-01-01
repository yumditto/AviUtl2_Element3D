#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <ostream>

#include "test_helpers.hpp"
#include "text3d/pieces.hpp"
#include "text3d/text_animator.hpp"
#include "text3d/text_mesh.hpp"

using namespace text3d;
using namespace text3d::test;

namespace {

constexpr float kEm = 100.0f;

Contour box(float x, float y, float w, float h) { return {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}}; }

Outline shape(std::vector<Contour> c) {
    Outline o;
    o.contours = std::move(c);
    return o;
}

// 「三」= 横の線 3 本 (左端は 下・上・真ん中 の順)、「回」= 枠と中の枠、「i」= 棒と点、「八」= 高さの同じ 2 本
Outline letter_outline(char32_t c) {
    switch (c) {
        case U'三': return shape({box(10, -80, 80, 10), box(20, -50, 60, 10), box(5, -20, 90, 10)});
        case U'回': return shape({box(0, -90, 90, 90), reversed(box(10, -80, 70, 70)), box(25, -65, 40, 40), reversed(box(35, -55, 20, 20))});
        case U'i': return shape({box(0, -60, 10, 60), box(0, -80, 10, 10)});
        case U'八': return shape({box(0, -50, 20, 50), box(23, -50, 20, 50)});
        case U'十': return shape({box(0, -50, 90, 10), box(40, -90, 10, 90)});  // 重なった画
        case U'一': return shape({box(0, -50, 90, 10)});
        default: return {};
    }
}

class Glyphs : public GlyphSource {
public:
    explicit Glyphs(float scale = 1.0f) : scale_(scale) {}
    FontMetrics metrics() override { return {90.0f * scale_, 10.0f * scale_, 0.0f}; }
    const GlyphData& glyph(char32_t c) override {
        data_ = {kEm * scale_, letter_outline(c)};
        for (Contour& k : data_.outline.contours) {
            for (Vec2& p : k) p = p * scale_;
        }
        return data_;
    }

private:
    float scale_;
    GlyphData data_;
};

std::shared_ptr<const PieceTable> table_of(std::u32string_view text, float gap = 0.0f) {
    auto t = std::make_shared<PieceTable>();
    for (std::size_t i = 0; i < text.size(); ++i) {
        auto glyph = std::make_shared<GlyphPieces>(split_glyph(letter_outline(text[i]), kEm));
        if (glyph->pieces.empty()) continue;
        LetterPieces l;
        l.text_index = i;
        l.glyph = glyph;
        set_groups(l, near_groups(*glyph, gap));
        t->letters.push_back(std::move(l));
    }
    count_pieces(*t);
    return t;
}

int pieces_in(char32_t c) { return static_cast<int>(split_glyph(letter_outline(c), kEm).pieces.size()); }

TextMeshParams bordered(float bevel = 6.0f) {
    TextMeshParams p;
    p.extrude.depth = 40.0f;
    p.extrude.bevel = {BevelSides::Front, BevelProfile::Round, 4.0f, bevel, 4, BevelNotch::Round};
    BorderLayerParams b;
    b.width = 6.0f;
    b.step_back = 2.0f;
    b.bevel = {BevelSides::Front, BevelProfile::Round, 2.0f, 2.0f, 2, BevelNotch::Round};
    p.borders.layers = {b, b};
    return p;
}

double cap_area(const TriangleList& caps, FaceGroup group) {
    double a = 0.0;
    for (std::size_t i = 0; i + 2 < caps.size(); i += 3) {
        if (caps[i].face.group != group || caps[i].face.layer != 0) continue;
        const Vec3 u = caps[i + 1].pos - caps[i].pos, v = caps[i + 2].pos - caps[i].pos;
        a += std::abs(static_cast<double>(u.x * v.y - u.y * v.x)) * 0.5;
    }
    return a;
}

}  // namespace

TEST_CASE("パーツ: つながっていない部分ごとに分かれ、穴は囲む塊に入る") {
    CHECK(pieces_in(U'三') == 3);
    CHECK(pieces_in(U'回') == 2);
    CHECK(pieces_in(U'i') == 2);
    CHECK(pieces_in(U'十') == 1);
    const GlyphPieces g = split_glyph(letter_outline(U'回'), kEm);
    REQUIRE(g.pieces.size() == 2);
    CHECK(g.pieces[0].contours.size() == 2);  // 枠と穴
    CHECK(g.pieces[1].contours.size() == 2);  // 中の枠は、別の塊
    CHECK(g.pieces[0].area == doctest::Approx(0.81f - 0.49f));
    CHECK(inside(g.pieces[0], {0.05f, -0.5f}));
    CHECK_FALSE(inside(g.pieces[0], {0.15f, -0.5f}));  // 穴
    CHECK(piece_at(g.pieces, {0.3f, -0.5f}) == 1);
    CHECK(piece_at(g.pieces, {0.45f, -0.45f}) == 1);  // 中の穴は、近い方
}

TEST_CASE("パーツ: 点だけで触れている所は別のパーツ・ごみは近いパーツに入る") {
    const std::vector<Contour> touching{{{0, 0}, {10, 0}, {10, 10}, {20, 10}, {20, 20}, {10, 20}, {10, 10}, {0, 10}}};
    CHECK(find_pieces(touching).size() == 2);
    const std::vector<Contour> dust{box(0, 0, 50, 50), box(52, 0, 0.1f, 0.1f), box(80, 0, 20, 20)};
    CHECK(find_pieces(dust).size() == 3);
    const std::vector<Piece> kept = find_pieces(dust, 0.1f);
    REQUIRE(kept.size() == 2);
    CHECK(kept[0].contours.size() == 2);
    CHECK(kept[1].contours.size() == 1);
}

TEST_CASE("パーツ: すき間の狭いものと、手で決めた組をまとめる") {
    const GlyphPieces g = split_glyph(letter_outline(U'八'), kEm);
    REQUIRE(g.pieces.size() == 2);
    CHECK(piece_gap(g.pieces[0], g.pieces[1], 1.0f) == doctest::Approx(0.03f));
    CHECK(near_groups(g, 0.0f) == std::vector<int>{0, 1});
    CHECK(near_groups(g, 0.02f) == std::vector<int>{0, 1});
    CHECK(near_groups(g, 0.03f) == std::vector<int>{0, 0});
    LetterPieces l;
    l.glyph = std::make_shared<GlyphPieces>(split_glyph(letter_outline(U'三'), kEm));
    set_groups(l, {5, 2, 5});
    CHECK(l.group_of == std::vector<int>{0, 1, 0});
    REQUIRE(l.groups.size() == 2);
    CHECK(l.groups[0].area == doctest::Approx(0.08f + 0.09f));
    set_groups(l, {0, 0});  // 数が合わなければ、まとめない
    CHECK(l.groups.size() == 3);
}

TEST_CASE("パーツ: 順番 (文字の中・文字どうし・始めから)") {
    const auto t = table_of(U"三 i回");  // 3・2・2
    REQUIRE(t->total == 7);
    CHECK(t->most == 3);
    CHECK(t->find(1) == nullptr);
    REQUIRE(t->find(2) != nullptr);
    CHECK(t->find(2)->first == 3);
    PieceRule rule;
    rule.on = true;
    const auto ranks = [&](AnimOrder order) { return piece_ranks(*t, order, 1, rule).ranks; };
    // 「三」は上から 1・2・3 の番号。左から見ると 3・1・2
    CHECK(ranks(AnimOrder::Forward) == std::vector<int>{1, 2, 0, 3, 4, 5, 6});
    rule.order = PieceOrder::Top;
    CHECK(ranks(AnimOrder::Forward) == std::vector<int>{0, 1, 2, 3, 4, 5, 6});
    CHECK(ranks(AnimOrder::Reverse) == std::vector<int>{4, 5, 6, 2, 3, 0, 1});  // 文字は後ろから、中は上から
    CHECK(ranks(AnimOrder::CenterOut) == std::vector<int>{2, 3, 4, 0, 1, 5, 6});
    rule.order = PieceOrder::Large;
    CHECK(ranks(AnimOrder::Forward) == std::vector<int>{1, 2, 0, 4, 3, 5, 6});
    rule.order = PieceOrder::Random;
    std::vector<int> mixed = ranks(AnimOrder::Forward);
    CHECK(*std::max_element(mixed.begin(), mixed.begin() + 3) == 2);  // 文字の中だけで混ざる
    mixed = ranks(AnimOrder::Random);
    CHECK(mixed == ranks(AnimOrder::Random));
    std::sort(mixed.begin(), mixed.end());
    CHECK(mixed == std::vector<int>{0, 1, 2, 3, 4, 5, 6});
    rule.order = PieceOrder::Top;
    rule.restart = true;
    const PieceRanks again = piece_ranks(*t, AnimOrder::Reverse, 1, rule);
    CHECK(again.ranks == std::vector<int>{0, 1, 2, 0, 1, 0, 1});
    CHECK(again.count == 3);
    rule.numbered = true;  // ゆらぎは、いつも通し番号
    CHECK(piece_ranks(*t, AnimOrder::Reverse, 1, rule).ranks == std::vector<int>{0, 1, 2, 3, 4, 5, 6});
}

TEST_CASE("パーツ: 文字列から分けた文字は、元の文字列と同じ順番で動く") {
    const std::u32string text = U"三i回一八三";
    const auto whole = table_of(text);
    for (const AnimOrder order : {AnimOrder::Forward, AnimOrder::Reverse, AnimOrder::Random, AnimOrder::CenterOut, AnimOrder::OutsideIn}) {
        for (const PieceOrder inner : {PieceOrder::Left, PieceOrder::Random}) {
            for (const bool restart : {false, true}) {
                PieceRule rule;
                rule.on = true;
                rule.order = inner;
                rule.restart = restart;
                const PieceRanks all = piece_ranks(*whole, order, 7, rule);
                for (std::size_t i = 0; i < text.size(); ++i) {
                    const auto alone = table_of(text.substr(i, 1));
                    const PiecePlace place = piece_place(*whole, i);
                    const PieceRanks one = piece_ranks(*alone, order, 7, rule, &place, static_cast<int>(i));
                    CHECK(one.count == all.count);
                    const auto from = all.ranks.begin() + whole->letters[i].first;
                    CHECK(one.ranks == std::vector<int>(from, from + alone->total));
                }
            }
        }
    }
}

TEST_CASE("パーツごとの形: 三角形も効果の範囲も、分けないときと同じ") {
    Glyphs fonts;
    TextMeshParams p = bordered();
    p.borders.layers.clear();
    const std::u32string text = U"三回";
    const TextMesh off = build_text_mesh(text, fonts, p);
    p.pieces.table = table_of(text);
    TextMeshCache cache;
    for (int round = 0; round < 2; ++round) {  // 2 回目は作り置きから
        const TextMesh on = build_text_mesh(text, fonts, p, &cache);
        REQUIRE(on.glyphs.size() == 5);
        CHECK(on.triangle_count == off.triangle_count);
        CHECK(on.letters_bounds.min.x == off.letters_bounds.min.x);
        CHECK(on.letters_bounds.max.y == off.letters_bounds.max.y);
        std::vector<int> pieces;
        for (const ExtrudedGlyph& g : on.glyphs) pieces.push_back(g.piece);
        CHECK(pieces == std::vector<int>{0, 1, 2, 0, 1});
        CHECK(on.glyphs[3].text_index == 1);
        CHECK(on.glyphs[0].letter_center.y == off.glyphs[0].center.y);
        CHECK(on.glyphs[0].center.y < on.glyphs[1].center.y);
        // 文字の矩形 (グラデーションの「文字ごと」) は文字のもの
        CHECK(on.glyphs[1].caps.front().glyph_lo_y == off.glyphs[0].caps.front().glyph_lo_y);
        CHECK(on.glyphs[1].caps.front().glyph_hi_x == off.glyphs[0].caps.front().glyph_hi_x);
        for (const FaceGroup group : {FaceGroup::Front, FaceGroup::Back}) {
            double sum = 0.0;
            for (std::size_t i = 0; i < 3; ++i) sum += cap_area(on.glyphs[i].caps, group);
            CHECK(sum == doctest::Approx(cap_area(off.glyphs[0].caps, group)));
        }
        // どのパーツも、閉じた立体
        for (const ExtrudedGlyph& g : on.glyphs) {
            TriangleList all = g.walls;
            all.insert(all.end(), g.caps.begin(), g.caps.end());
            CHECK(signed_volume(all) < 0.0);
        }
    }
}

TEST_CASE("パーツごとの縁取り: 重なる相手とは違う奥行き・隣のベベルの角より奥へ下げる") {
    Glyphs fonts;
    TextMeshParams p = bordered();
    p.borders_per_glyph = true;
    const TextMesh off = build_text_mesh(U"八", fonts, p);
    p.pieces.table = table_of(U"八");
    const TextMesh on = build_text_mesh(U"八", fonts, p);
    REQUIRE(on.glyphs.size() == 2);
    const auto front = [](const ExtrudedGlyph& g, int layer) {
        float z = 1e9f;
        for (const MeshVertex& v : g.caps) {
            if (v.face.layer == layer && v.face.group == FaceGroup::Front) z = std::min(z, v.pos.z);
        }
        return z;
    };
    for (const int layer : {1, 2}) CHECK(front(on.glyphs[1], layer) - front(on.glyphs[0], layer) == doctest::Approx(piece_border_shift(piece_border_step(1, false))));
    CHECK(front(on.glyphs[0], 1) == doctest::Approx(front(off.glyphs[0], 1)));
    // 左のパーツの縁 1 は、右のパーツの字 (x = 23〜43) の所では、ベベルの裾 (前面から 6 px) より奥
    const MeshVertex& box = off.glyphs[0].caps.front();
    const float left = box.glyph_lo_x;
    for (const MeshVertex& v : on.glyphs[0].caps) {
        if (v.face.layer == 1 && v.pos.x > left + 23.01f && v.pos.y > box.glyph_lo_y + 0.01f && v.pos.y < box.glyph_hi_y - 0.01f) CHECK(v.pos.z > -20.0f + 6.0f);
    }
    // 効果の範囲は、ずらす前の位置で決める
    CHECK(on.side_z[1].x == doctest::Approx(front(on.glyphs[0], 1) + 2.0f));
    CHECK(on.layer_bounds[2].max.x == doctest::Approx(off.layer_bounds[2].max.x).epsilon(0.001));
}

TEST_CASE("文字ごとの縁取り: パーツとは別の 1 つで、最初に動くパーツと一緒に動く") {
    Glyphs fonts;
    TextMeshParams p = bordered();
    const auto table = table_of(U"三i");
    p.pieces = {table, true};
    const TextMesh mesh = build_text_mesh(U"三i", fonts, p);
    std::vector<int> pieces;
    for (const ExtrudedGlyph& g : mesh.glyphs) pieces.push_back(g.piece);
    REQUIRE(pieces == std::vector<int>{0, 1, 2, kLetterBorder, 0, 1, kLetterBorder});
    for (const MeshVertex& v : mesh.glyphs[0].caps) CHECK(v.face.layer == 0);
    for (const MeshVertex& v : mesh.glyphs[3].caps) CHECK(v.face.layer > 0);
    DelayAnimParams d;
    d.pieces.on = true;
    const auto x = [&](const GlyphPose& g) { return g.offset.x; };
    std::vector<GlyphPose> poses = delay_glyph_poses(mesh, U"三i", d, 1.0, [](double t) {
        AnimTransform tr;
        tr.position.x = static_cast<float>(t);
        return tr;
    });
    REQUIRE(poses.size() == 7);
    CHECK(x(poses[2]) == doctest::Approx(1.0f));   // 左端が一番左の、下の線から
    CHECK(x(poses[0]) == doctest::Approx(0.95f));
    CHECK(x(poses[1]) == doctest::Approx(0.9f));
    CHECK(x(poses[3]) == doctest::Approx(1.0f));
    CHECK(x(poses[6]) == doctest::Approx(0.85f));
    d.pieces.border_last = true;
    poses = delay_glyph_poses(mesh, U"三i", d, 1.0, [](double t) {
        AnimTransform tr;
        tr.position.x = static_cast<float>(t);
        return tr;
    });
    CHECK(x(poses[3]) == doctest::Approx(0.9f));
}

TEST_CASE("パーツの動き: 単位が文字のときだけパーツごと・中心は選べる・範囲の割合") {
    Glyphs fonts;
    TextMeshParams p = bordered();
    p.borders.layers.clear();
    p.pieces.table = table_of(U"三一");
    const TextMesh mesh = build_text_mesh(U"三一", fonts, p);
    REQUIRE(mesh.glyphs.size() == 4);
    TextAnimParams a;
    a.pieces.on = true;
    a.unit = AnimUnit::Words;
    a.transform.rotation_deg.z = 90.0f;
    CHECK(text_glyph_poses(mesh, U"三一", a, 0.5f)[0].anchor.y == mesh.glyphs[0].letter_center.y);
    a.unit = AnimUnit::Characters;
    CHECK(text_glyph_poses(mesh, U"三一", a, 0.5f)[0].anchor.y == mesh.glyphs[0].center.y);
    a.pieces.letter_pivot = true;
    CHECK(text_glyph_poses(mesh, U"三一", a, 0.5f)[0].anchor.y == mesh.glyphs[0].letter_center.y);
    // 文字分解で分けた形でも、文字ごとの動きは文字ごと
    a.pieces = {};
    const std::vector<GlyphPose> letters = text_glyph_poses(mesh, U"三一", a, 0.3f);
    CHECK(letters[0].linear.m[0][0] == letters[2].linear.m[0][0]);
    CHECK(letters[0].linear.m[0][0] != letters[3].linear.m[0][0]);
    RangeSelector r;
    r.pieces.on = r.pieces.restart = true;
    r.pieces.order = PieceOrder::Top;
    r.end = 1.0f / 3.0f;
    r.transform.position.x = 30.0f;
    const std::vector<GlyphPose> range = range_glyph_poses(mesh, U"三一", r);
    CHECK(range[0].offset.x == doctest::Approx(30.0f));
    CHECK(range[1].offset.x == doctest::Approx(0.0f));
    CHECK(range[3].offset.x == doctest::Approx(10.0f));  // 1 つだけの文字は、1/3 だけ入っている
}

TEST_CASE("パーツごとの縁取り: 段 0 の縁と、どの縁の側面も、分けないときと同じ頂点") {
    Glyphs fonts;
    for (const std::u32string text : {U"一三", U"一八", U"一i"}) {  // 2 文字目 = 奇数番目 (縁取りが 0.25 px 奥)
        TextMeshParams p = bordered();
        p.borders_per_glyph = true;
        p.borders.layers.pop_back();
        const TextMesh off = build_text_mesh(text, fonts, p);
        p.pieces.table = table_of(text);
        const TextMesh on = build_text_mesh(text, fonts, p);
        // 外から見える面 (側面とベベルの裾) の頂点が、分けないときの形にもあること。縁が重なって隠れる所 (隣の縁の中) は除く
        std::vector<MeshVertex> old;
        for (const ExtrudedGlyph& g : off.glyphs) old.insert(old.end(), g.walls.begin(), g.walls.end());
        std::size_t checked = 0, moved = 0;
        for (std::size_t i = 0; i < on.glyphs.size(); ++i) {
            for (const MeshVertex& v : on.glyphs[i].walls) {
                if (v.face.layer == 0 || v.face.segment == kSideSegmentInnerWall || v.face.group != FaceGroup::Side) continue;
                bool hidden = false;
                for (std::size_t k = 0; k < on.glyphs.size() && !hidden; ++k) {
                    if (k == i || on.glyphs[k].text_index != on.glyphs[i].text_index) continue;
                    const Bounds b = compute_bounds(on.glyphs[k].walls);
                    hidden = v.pos.x > b.min.x - 0.01f && v.pos.x < b.max.x + 0.01f && v.pos.y > b.min.y - 0.01f && v.pos.y < b.max.y + 0.01f;
                }
                if (hidden) continue;
                ++checked;
                // ベベルの無い背面につながる所だけは、重なる縁どうしの背面をずらした分 (0.5 px まで) 短い
                moved += std::none_of(old.begin(), old.end(), [&](const MeshVertex& o) {
                    const Vec3 d = o.pos - v.pos;
                    const float dz = v.pos.z > 0.0f ? 0.8f : 0.005f;
                    return std::abs(d.x) < 0.005f && std::abs(d.y) < 0.005f && std::abs(d.z) < dz && length(o.normal - v.normal) < 0.002f;
                }) ? 1 : 0;
            }
        }
        CHECK(checked > 100);
        CHECK(moved == 0);
        CHECK(on.bounds.max.z == doctest::Approx(off.bounds.max.z));
    }
}

TEST_CASE("パーツごとの縁取り: 隣の縁の中を通るベベルは、前面と同じ高さの板でふさぐ") {
    Glyphs fonts;
    TextMeshParams p = bordered();
    p.borders_per_glyph = true;
    p.borders.layers.pop_back();
    const auto front_area = [](const TextMesh& m) {
        std::vector<double> area;
        for (const ExtrudedGlyph& g : m.glyphs) {
            double a = 0.0;
            for (std::size_t i = 0; i + 2 < g.caps.size(); i += 3) {
                if (g.caps[i].face.layer != 1 || g.caps[i].face.group != FaceGroup::Front) continue;
                const Vec3 u = g.caps[i + 1].pos - g.caps[i].pos, v = g.caps[i + 2].pos - g.caps[i].pos;
                a += std::abs(u.x * v.y - u.y * v.x) * 0.5;
            }
            area.push_back(a);
        }
        return area;
    };
    p.pieces.table = table_of(U"八");
    const std::vector<double> bevel = front_area(build_text_mesh(U"八", fonts, p));
    REQUIRE(bevel.size() == 2);
    // 左右の棒 (20 x 50、縁 6 px、ベベル 2 px) の、向かい合う縁の長さ 50 px 分は、ベベルの 2 px 幅も前面になる
    const double alone = (20.0 + 8.0) * (50.0 + 8.0) - 20.0 * 50.0;  // 隣が無いときの前面 (角の丸みは数えない)
    for (const double a : bevel) CHECK(a > alone - 14.0 + 2.0 * 45.0 - 20.0 * 3.0);
}
