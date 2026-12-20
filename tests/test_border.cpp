#include <doctest.h>

#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <tuple>

#include "test_helpers.hpp"
#include "text3d/border.hpp"

using namespace text3d;
using namespace text3d::test;

namespace {

double region_area(const std::vector<Contour>& r) {
    double a = 0.0;
    for (const auto& c : r) a += static_cast<double>(signed_area(c));
    return a;
}

TriangleList all_triangles(const ExtrudedGlyph& g) {
    TriangleList t = g.walls;
    t.insert(t.end(), g.caps.begin(), g.caps.end());
    return t;
}

// 対になる逆向きの辺が無い辺 (開いた縁) の z の集合 (0.001 単位に丸める)
std::set<long> open_edge_z(const TriangleList& t) {
    using Key = std::tuple<float, float, float>;
    auto key = [](Vec3 p) { return Key{p.x, p.y, p.z}; };
    std::map<std::pair<Key, Key>, int> edges;
    for (size_t i = 0; i < t.size(); i += 3) {
        for (size_t k = 0; k < 3; ++k) ++edges[{key(t[i + k].pos), key(t[i + (k + 1) % 3].pos)}];
    }
    std::set<long> zs;
    for (const auto& [e, count] : edges) {
        if (edges.count({e.second, e.first}) != 0) continue;
        zs.insert(std::lround(std::get<2>(e.first) * 1000.0f));
        zs.insert(std::lround(std::get<2>(e.second) * 1000.0f));
    }
    return zs;
}

// 10x10 の正方形の文字。奥行き 10 (z = -5〜5)、前面に幅 1・深さ 2 の平らなベベル
BorderBase square_base(bool bevel) {
    ExtrudeParams ep;
    ep.depth = 10.0f;
    if (bevel) ep.bevel = {BevelSides::Front, BevelProfile::Flat, 1.0f, 2.0f, 1};
    BorderBase base;
    base.boundaries = {square(0, 0, 10)};
    base.z = extrude_z_range(ep, bevel);
    return base;
}

}  // namespace

TEST_CASE("offset_region: 角の形ごとの面積と向き") {
    const std::vector<Contour> sq = {square(0, 0, 10)};
    const auto round = offset_region(sq, 2.0f, BorderJoin::Round);
    REQUIRE(round.size() == 1);
    CHECK(signed_area(round[0]) > 0.0f);
    // 100 + 周囲 40 x 2 + 半径 2 の円
    CHECK(region_area(round) == doctest::Approx(180.0 + 4.0 * std::numbers::pi).epsilon(0.005));

    const auto miter = offset_region(sq, 2.0f, BorderJoin::Miter);
    CHECK(region_area(miter) == doctest::Approx(196.0).epsilon(0.001));

    const auto square_join = offset_region(sq, 2.0f, BorderJoin::Square);
    CHECK(region_area(square_join) < region_area(miter));
    CHECK(region_area(square_join) > 180.0);

    // 縮める (負の距離) こともできる
    CHECK(region_area(offset_region(sq, -1.0f, BorderJoin::Miter)) == doctest::Approx(64.0).epsilon(0.001));
}

TEST_CASE("offset_region: 穴は狭まり、近い文字はつながる") {
    // 30x30 に 10x10 の穴。2 広げると穴は 6x6
    const std::vector<Contour> ring = {square(0, 0, 30), reversed(square(10, 10, 10))};
    const auto r = offset_region(ring, 2.0f, BorderJoin::Miter);
    REQUIRE(r.size() == 2);
    int holes = 0;
    for (const auto& c : r) holes += signed_area(c) < 0.0f ? 1 : 0;
    CHECK(holes == 1);
    CHECK(region_area(r) == doctest::Approx(34.0 * 34.0 - 36.0).epsilon(0.001));

    // 間が 1 の 2 つの正方形は、0.5 以上広げると 1 つになる
    const std::vector<Contour> two = {square(0, 0, 10), square(11, 0, 10)};
    CHECK(offset_region(two, 0.0f, BorderJoin::Round).size() == 2);
    CHECK(offset_region(two, 1.0f, BorderJoin::Miter).size() == 1);

    // 重なった輪郭は 0 でも合わさる
    const std::vector<Contour> overlap = {square(0, 0, 10), square(5, 0, 10)};
    const auto merged = offset_region(overlap, 0.0f, BorderJoin::Round);
    REQUIRE(merged.size() == 1);
    CHECK(region_area(merged) == doctest::Approx(150.0));

    CHECK(offset_region({}, 2.0f, BorderJoin::Round).empty());
}

TEST_CASE("subtract_region: 輪の面積") {
    const auto ring = subtract_region({square(-2, -2, 14)}, {square(0, 0, 10)});
    CHECK(region_area(ring) == doctest::Approx(96.0).epsilon(0.001));
    CHECK(region_area(subtract_region({square(0, 0, 10)}, {})) == doctest::Approx(100.0));
    CHECK(subtract_region({}, {square(0, 0, 10)}).empty());
}

TEST_CASE("build_borders: 内側の立体より奥にある縁は閉じた立体") {
    BorderParams p;
    BorderLayerParams lp;
    lp.width = 2.0f;
    lp.thickness = 4.0f;
    lp.step_back = 12.0f;  // 文字 (z = -5〜5) より奥: 前面 7, 背面 11
    lp.join = BorderJoin::Miter;
    p.layers = {lp};
    const auto layers = build_borders(square_base(false), p);
    REQUIRE(layers.size() == 1);
    const auto& l = layers[0];
    CHECK(l.layer == 1);
    CHECK(l.z.front == doctest::Approx(7.0f));
    CHECK(l.z.back == doctest::Approx(11.0f));
    const TriangleList t = all_triangles(l.mesh);
    check_triangle_winding(t);
    CHECK(is_closed_manifold(t));
    CHECK(signed_volume(t) == doctest::Approx(-196.0 * 4.0).epsilon(0.001));
    for (const auto& v : t) CHECK(v.face.layer == 1);
}

TEST_CASE("build_borders: 前面は見える輪だけ、内側のベベルの溝は壁でふさぐ") {
    BorderParams p;
    BorderLayerParams lp;
    lp.width = 2.0f;
    lp.step_back = 1.0f;  // 文字の前面 -5 から 1 奥 = -4 (文字のベベルの深さ 2 より浅い)
    lp.join = BorderJoin::Miter;
    p.layers = {lp};
    const BorderBase base = square_base(true);
    const auto layers = build_borders(base, p);
    REQUIRE(layers.size() == 1);
    const auto& l = layers[0];
    CHECK(l.z.front == doctest::Approx(-4.0f));
    CHECK(l.z.back == doctest::Approx(6.0f));  // 厚み 0 = 文字の奥行き 10

    const TriangleList t = all_triangles(l.mesh);
    check_triangle_winding(t);
    // 前面は輪 (14x14 - 10x10)、背面は文字より奥なので全面
    CHECK(cap_area(l.mesh.caps, -4.0f) == doctest::Approx(96.0).epsilon(0.001));
    CHECK(cap_area(l.mesh.caps, 6.0f) == doctest::Approx(196.0).epsilon(0.001));

    // 溝の壁: z = -4〜-3 (文字の側面の始まり) で、内側 (文字の中心) を向く
    bool has_groove = false;
    const TriangleList& w = l.mesh.walls;
    for (size_t i = 0; i < w.size(); i += 3) {
        if (w[i].face.group != FaceGroup::Side) continue;
        const Vec3 m = (w[i].pos + w[i + 1].pos + w[i + 2].pos) * (1.0f / 3.0f);
        if (m.x > 0.0f && m.x < 10.0f && std::abs(m.y) < 0.01f) {
            // 文字の上辺 (y = 0) にある壁: 法線は +y (文字の内側) を向く
            has_groove = true;
            CHECK(w[i].normal.y > 0.9f);
            CHECK(m.z > -4.0f);
            CHECK(m.z < -3.0f);
        }
    }
    CHECK(has_groove);
    // 開いた縁は、溝の壁の底 (文字の側面の始まり z = -3) だけ
    CHECK(open_edge_z(t) == std::set<long>{-3000});
}

TEST_CASE("build_borders: 前面がそろっても文字の前面と重ならない") {
    BorderParams p;
    BorderLayerParams lp;
    lp.width = 3.0f;
    lp.step_back = 0.0f;
    p.layers = {lp};
    const auto layers = build_borders(square_base(false), p);
    REQUIRE(layers.size() == 1);
    // 文字の中 (5, 5) を覆う前面の三角形が無い
    for (size_t i = 0; i < layers[0].mesh.caps.size(); i += 3) {
        const auto& c = layers[0].mesh.caps;
        if (c[i].normal.z > -0.5f) continue;
        const Vec3 m = (c[i].pos + c[i + 1].pos + c[i + 2].pos) * (1.0f / 3.0f);
        CHECK_FALSE((m.x > 0.01f && m.x < 9.99f && m.y > 0.01f && m.y < 9.99f));
    }
}

TEST_CASE("build_borders: 複数の縁は内側から順に広がり、奥へずれる") {
    BorderParams p;
    for (int i = 0; i < kMaxBorderLayers + 2; ++i) {
        BorderLayerParams lp;
        lp.width = (i == 1) ? 0.0f : 2.0f;  // 2 番目は太さ 0 で飛ばす
        lp.step_back = 1.5f;
        lp.join = BorderJoin::Miter;
        lp.bevel = {BevelSides::Front, BevelProfile::Round, 1.0f, 1.0f, 3};
        p.layers.push_back(lp);
    }
    const auto layers = build_borders(square_base(true), p);
    // kMaxBorderLayers + 2 本のうち kMaxBorderLayers (8) 本まで、太さ 0 の 1 本を除く
    REQUIRE(layers.size() == static_cast<std::size_t>(kMaxBorderLayers - 1));
    CHECK(layers[0].layer == 1);
    CHECK(layers[1].layer == 3);
    CHECK(layers.back().layer == kMaxBorderLayers);
    float prev_front = -5.0f;
    double prev_area = 100.0;
    for (const auto& l : layers) {
        CHECK(l.z.front == doctest::Approx(prev_front + 1.5f));
        const double a = region_area(l.footprint);
        CHECK(a > prev_area);
        prev_front = l.z.front;
        prev_area = a;
        check_triangle_winding(all_triangles(l.mesh));
        bool has_bevel = false;
        for (const auto& v : l.mesh.walls) {
            CHECK(v.face.layer == l.layer);
            has_bevel = has_bevel || v.face.group == FaceGroup::FrontBevel;
        }
        CHECK(has_bevel);
    }
    // 外側ほど広い: 最後の縁は 10 + 2 × (本数) × 2 角
    const double side = 10.0 + 2.0 * static_cast<double>(layers.size()) * 2.0;
    CHECK(prev_area == doctest::Approx(side * side).epsilon(0.001));
}

TEST_CASE("build_borders: 丸い角の縁は文字から太さの合計で広げ、内側をはみ出さず、点が増えすぎない") {
    // 横長 (x と y を入れ替えて処理される) の土台: 離れた 3 つの正方形
    BorderBase base;
    for (int k = 0; k < 3; ++k) base.boundaries.push_back(square(static_cast<float>(k) * 40.0f, 0, 20));
    base.z = {-5.0f, 5.0f, -5.0f, 5.0f, 0.0f, false, false};
    BorderParams p;
    for (const float w : {6.0f, 0.05f, 5.0f, 4.0f}) {  // 2 本目は細い (内側と合わせる)
        BorderLayerParams lp;
        lp.width = w;
        lp.join = BorderJoin::Round;
        lp.bevel = {BevelSides::Front, BevelProfile::Round, 1.0f, 1.0f, 3};
        p.layers.push_back(lp);
    }
    const auto layers = build_borders(base, p);
    REQUIRE(layers.size() == 4);
    const std::vector<Contour> merged = offset_region(base.boundaries, 0.0f, BorderJoin::Round);
    std::vector<Contour> inner = merged;
    float total = 0.0f;
    const float widths[] = {6.0f, 0.05f, 5.0f, 4.0f};
    for (size_t i = 0; i < layers.size(); ++i) {
        total += widths[i];
        const auto& fp = layers[i].footprint;
        // 内側の外形はこの縁の外形からはみ出さない
        CHECK(region_area(subtract_region(inner, fp)) < 1e-3);
        // 外形は文字から太さの合計だけ広げたもの (面積は 正方形 + 周 × 太さ + π 太さ² に近い)
        const double expected = 3.0 * (400.0 + 80.0 * total + std::numbers::pi * total * total);
        if (total < 10.0f) CHECK(region_area(fp) == doctest::Approx(expected).epsilon(0.002));
        // 点の数は 1 本目とほぼ同じ (広げ直すたびに丸い角の点が増えない)
        size_t points = 0;
        for (const auto& c : fp) points += c.size();
        size_t first = 0;
        for (const auto& c : layers[0].footprint) first += c.size();
        CHECK(points < first * 2);
        inner = fp;
    }
}

TEST_CASE("build_borders: 縁なし・空の土台・不正な値") {
    CHECK(build_borders(square_base(false), {}).empty());
    BorderParams p;
    p.layers = {BorderLayerParams{}};
    CHECK(build_borders(BorderBase{}, p).empty());
    p.layers[0].width = std::nanf("");
    CHECK(build_borders(square_base(false), p).empty());
    p.layers[0].width = 2.0f;
    p.layers[0].step_back = -5.0f;  // 負は 0
    const auto layers = build_borders(square_base(false), p);
    REQUIRE(layers.size() == 1);
    CHECK(layers[0].z.front == doctest::Approx(-5.0f));
}

TEST_CASE("build_borders: 側面の段は帯を外へ出す・内へ下げた閉じた立体") {
    BorderParams p;
    BorderLayerParams lp;
    lp.width = 2.0f;
    lp.thickness = 4.0f;
    lp.step_back = 12.0f;  // 前面 7, 背面 11 → 帯 1 本 (幅 2) は z = 8〜10
    lp.join = BorderJoin::Miter;
    lp.steps = {1, 2.0f, 1.0f};
    p.layers = {lp};
    BorderBuildCache cache;
    const auto out = build_borders(square_base(false), p, &cache);
    REQUIRE(out.size() == 1);
    TriangleList t = all_triangles(out[0].mesh);
    check_triangle_winding(t);
    CHECK(is_closed_manifold(t));
    // 14x14x4 に、16x16 の帯 (厚み 2) の出っ張り
    CHECK(signed_volume(t) == doctest::Approx(-(196.0 * 4.0 + (256.0 - 196.0) * 2.0)).epsilon(0.001));
    int band = 0, plain = 0;
    for (const auto& v : t) {
        if (v.face.group != FaceGroup::Side) continue;
        if (v.face.segment == kSideSegmentStepBand) {
            ++band;
        } else {
            CHECK(v.face.segment == kSideSegmentPlain);
            CHECK((v.pos.z <= 8.0001f || v.pos.z >= 9.9999f));  // ふつうの側面は帯の外だけ
            ++plain;
        }
    }
    CHECK(band > 0);
    CHECK(plain > 0);

    // 内へ下げる: 12x12 の帯。上下の面は縁の壁の印
    p.layers[0].steps.height = -1.0f;
    t = all_triangles(build_borders(square_base(false), p, &cache)[0].mesh);
    CHECK(cache.rebuilt_3d == 1);
    check_triangle_winding(t);
    CHECK(is_closed_manifold(t));
    CHECK(signed_volume(t) == doctest::Approx(-(196.0 * 4.0 - (196.0 - 144.0) * 2.0)).epsilon(0.001));
    bool wall = false;
    for (const auto& v : t) wall |= v.face.group == FaceGroup::Side && v.face.segment == kSideSegmentStepWall;
    CHECK(wall);

    // 高さ 0 なら段なし (今までと同じ形)
    p.layers[0].steps.height = 0.0f;
    t = all_triangles(build_borders(square_base(false), p, &cache)[0].mesh);
    CHECK(signed_volume(t) == doctest::Approx(-196.0 * 4.0).epsilon(0.001));
    for (const auto& v : t) CHECK(v.face.segment == 0);
}

TEST_CASE("build_borders: 縁の前後のベベル (M2-8 背面もベベル) は閉じた立体で、背面が細くなる") {
    BorderParams p;
    BorderLayerParams lp;
    lp.width = 2.0f;
    lp.thickness = 4.0f;
    lp.step_back = 12.0f;  // 文字より奥: 前面 7, 背面 11 (閉じた立体)
    lp.join = BorderJoin::Miter;
    lp.bevel = {BevelSides::Both, BevelProfile::Flat, 1.0f, 1.0f, 1};
    p.layers = {lp};
    const auto layers = build_borders(square_base(false), p);
    REQUIRE(layers.size() == 1);
    const auto& l = layers[0];
    CHECK(l.z.front_bevel);
    CHECK(l.z.back_bevel);
    const TriangleList t = all_triangles(l.mesh);
    check_triangle_winding(t);
    CHECK(is_closed_manifold(t));
    int front_bevel = 0, back_bevel = 0;
    for (const auto& v : t) {
        if (v.face.group == FaceGroup::FrontBevel) ++front_bevel;
        if (v.face.group == FaceGroup::BackBevel) ++back_bevel;
    }
    CHECK(front_bevel > 0);
    CHECK(back_bevel == front_bevel);
    // 前面・背面とも 14x14 から 1 ずつ削った 12x12
    CHECK(cap_area(l.mesh.caps, l.z.front) == doctest::Approx(144.0).epsilon(0.001));
    CHECK(cap_area(l.mesh.caps, l.z.back) == doctest::Approx(144.0).epsilon(0.001));
}

TEST_CASE("build_borders: 背面のベベルの縁が文字の中に背面を持つときは輪にして、溝を壁でふさぐ") {
    BorderParams p;
    BorderLayerParams lp;
    lp.width = 2.0f;
    lp.thickness = 6.0f;
    lp.step_back = 1.0f;  // 前面 -4, 背面 2 (文字 -5〜5 の中)
    lp.join = BorderJoin::Miter;
    lp.bevel = {BevelSides::Both, BevelProfile::Flat, 1.0f, 1.0f, 1};
    p.layers = {lp};
    const auto layers = build_borders(square_base(false), p);
    REQUIRE(layers.size() == 1);
    const auto& l = layers[0];
    const TriangleList t = all_triangles(l.mesh);
    check_triangle_winding(t);
    // 前面・背面とも、削った 12x12 から文字 10x10 を除いた輪
    CHECK(cap_area(l.mesh.caps, l.z.front) == doctest::Approx(44.0).epsilon(0.001));
    CHECK(cap_area(l.mesh.caps, l.z.back) == doctest::Approx(44.0).epsilon(0.001));
}
