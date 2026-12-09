#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <set>

#include "test_helpers.hpp"
#include "text3d/bevel.hpp"
#include "text3d/extrude.hpp"
#include "text3d/material.hpp"

using namespace text3d;
using namespace text3d::test;

namespace {

FlatShape shape_of(std::vector<Contour> contours) {
    Outline o;
    o.contours = std::move(contours);
    return tessellate(o);
}

FlatShape square_shape(float size) { return shape_of({square(0, 0, size)}); }

// 正方形の外周と穴 (穴あき文字の代わり)
FlatShape ring_shape() { return shape_of({square(0, 0, 30), reversed(square(10, 10, 10))}); }

FlatShape circle_shape(float radius, int n) {
    Contour c;
    for (int i = 0; i < n; ++i) {
        const float a = static_cast<float>(i) * 2.0f * 3.14159265f / static_cast<float>(n);
        c.push_back({radius * std::cos(a), radius * std::sin(a)});  // y下向きで時計回り
    }
    return shape_of({c});
}

ExtrudeParams bevel_params(float depth, BevelSides sides, BevelProfile profile, float width, float bevel_depth,
                           int segments) {
    ExtrudeParams p;
    p.depth = depth;
    p.bevel.sides = sides;
    p.bevel.profile = profile;
    p.bevel.width = width;
    p.bevel.depth = bevel_depth;
    p.bevel.segments = segments;
    return p;
}

TriangleList all(const ExtrudedGlyph& g) {
    TriangleList t = g.walls;
    t.insert(t.end(), g.caps.begin(), g.caps.end());
    return t;
}

double band_area(const BevelShape& b) {
    double a = 0.0;
    for (size_t i = 0; i < b.band.size(); i += 3) {
        a += 0.5 * static_cast<double>(cross(b.band[i + 1].pos - b.band[i].pos, b.band[i + 2].pos - b.band[i].pos));
    }
    return a;
}

double face_area(const FlatShape& s) {
    double a = 0.0;
    for (size_t i = 0; i < s.cap_indices.size(); i += 3) {
        const Vec2 p0 = s.cap_vertices[s.cap_indices[i]];
        const Vec2 p1 = s.cap_vertices[s.cap_indices[i + 1]];
        const Vec2 p2 = s.cap_vertices[s.cap_indices[i + 2]];
        a += 0.5 * static_cast<double>(cross(p1 - p0, p2 - p0));
    }
    return a;
}

void check_solid(const ExtrudedGlyph& g) {
    const TriangleList t = all(g);
    check_triangle_winding(t);
    CHECK(is_closed_manifold(t));
    for (const auto& v : t) CHECK(length(v.normal) == doctest::Approx(1.0f).epsilon(1e-4));
}

// 正四角錐台の体積
double frustum(double a1, double a2, double h) { return h / 3.0 * (a1 + a2 + std::sqrt(a1 * a2)); }

}  // namespace

TEST_CASE("sample_bevel_profile: 端点・単調性・法線") {
    for (const auto profile : {BevelProfile::Flat, BevelProfile::Round, BevelProfile::Concave}) {
        const auto pts = sample_bevel_profile(profile, 6, 8.0f, 4.0f);
        REQUIRE(pts.size() == 7);
        CHECK(pts.front().inset == 0.0f);
        CHECK(pts.front().rise == 0.0f);
        CHECK(pts.back().inset == 8.0f);
        CHECK(pts.back().rise == 4.0f);
        for (size_t i = 1; i < pts.size(); ++i) {
            CHECK(pts[i].inset > pts[i - 1].inset);
            CHECK(pts[i].rise > pts[i - 1].rise);
        }
        for (const auto& p : pts) {
            CHECK(p.normal_out * p.normal_out + p.normal_up * p.normal_up == doctest::Approx(1.0f));
            CHECK(p.normal_out >= 0.0f);
            CHECK(p.normal_up >= 0.0f);
        }
    }
    // 平ら: 傾きは一定 (幅 8・深さ 4 → 法線は (4, 8) の向き)
    const auto flat = sample_bevel_profile(BevelProfile::Flat, 3, 8.0f, 4.0f);
    for (const auto& p : flat) {
        CHECK(p.normal_out == doctest::Approx(4.0f / std::sqrt(80.0f)));
        CHECK(p.normal_up == doctest::Approx(8.0f / std::sqrt(80.0f)));
    }
    // 丸み: 外周では側面と同じ向き、内側では前面と同じ向き (なめらかにつながる)
    const auto round = sample_bevel_profile(BevelProfile::Round, 4, 5.0f, 5.0f);
    CHECK(round.front().normal_out == doctest::Approx(1.0f));
    CHECK(round.back().normal_up == doctest::Approx(1.0f));
    // くぼみ: 逆
    const auto concave = sample_bevel_profile(BevelProfile::Concave, 4, 5.0f, 5.0f);
    CHECK(concave.front().normal_up == doctest::Approx(1.0f));
    CHECK(concave.back().normal_out == doctest::Approx(1.0f));
    // 段数は 1〜32 に丸め、負の幅・深さは 0
    CHECK(sample_bevel_profile(BevelProfile::Flat, 0, 1, 1).size() == 2);
    CHECK(sample_bevel_profile(BevelProfile::Flat, 100, 1, 1).size() == kMaxBevelSegments + 1);
    const auto zero = sample_bevel_profile(BevelProfile::Round, 2, -1.0f, -1.0f);
    CHECK(zero.back().inset == 0.0f);
    CHECK(zero.back().normal_up == 1.0f);
}

TEST_CASE("sample_bevel_profile: B4d の形 (階段・二段面取り・S字・溝・玉縁)") {
    const BevelProfile shapes[] = {BevelProfile::Step, BevelProfile::Double, BevelProfile::Ogee, BevelProfile::Groove,
                                   BevelProfile::Bead};
    for (const auto profile : shapes) {
        for (const int segments : {1, 3, 8, 40}) {
            CAPTURE(static_cast<int>(profile));
            CAPTURE(segments);
            const auto pts = sample_bevel_profile(profile, segments, 6.0f, 3.0f);
            // 点の数は形と段数だけで決まり、幅・深さを変えても同じ (prepare_bevel は深さ 1 で作る)
            REQUIRE(static_cast<int>(pts.size()) == bevel_profile_point_count(profile, segments));
            CHECK(sample_bevel_profile(profile, segments, 6.0f, 1.0f).size() == pts.size());
            CHECK(pts.size() <= static_cast<size_t>(kMaxBevelSegments) + 1);
            CHECK(pts.front().inset == 0.0f);
            CHECK(pts.front().rise == 0.0f);
            CHECK(pts.back().inset == 6.0f);
            CHECK(pts.back().rise == 3.0f);
            for (size_t i = 1; i < pts.size(); ++i) {
                CHECK(pts[i].inset > pts[i - 1].inset);  // build_bevel_shape の約束
            }
            for (const auto& p : pts) {
                CHECK(p.normal_out * p.normal_out + p.normal_up * p.normal_up == doctest::Approx(1.0f));
                CHECK(p.normal_up >= 0.0f);
            }
        }
    }
    // 階段: 段数は 8 まで。蹴上げ (急) は外向き、踏み面 (ゆるい) は前向きに近い
    CHECK(bevel_profile_point_count(BevelProfile::Step, 3) == 12);
    CHECK(bevel_profile_point_count(BevelProfile::Step, 20) == 2 * 2 * kMaxBevelSteps);
    const auto step = sample_bevel_profile(BevelProfile::Step, 2, 10.0f, 10.0f);
    CHECK(step[0].normal_out > 0.9f);
    CHECK(step[2].normal_up > 0.9f);
    CHECK(step[3].rise == doctest::Approx(5.0f).epsilon(0.02));  // 角の手前の細い帯の分だけ低い
    // 二段面取り: 面ごとの 2 点は同じ法線、外側の面のほうが急 (外向きの成分が大きい)
    const auto dbl = sample_bevel_profile(BevelProfile::Double, 1, 10.0f, 10.0f);
    REQUIRE(dbl.size() == 4);
    CHECK(dbl[0].normal_out == dbl[1].normal_out);
    CHECK(dbl[2].normal_out == dbl[3].normal_out);
    CHECK(dbl[0].normal_out > dbl[2].normal_out);
    // 溝: 溝の外側の壁は内向き (外向きの成分が負)
    const auto groove = sample_bevel_profile(BevelProfile::Groove, 1, 10.0f, 10.0f);
    bool inward = false;
    for (const auto& p : groove) inward = inward || p.normal_out < -0.1f;
    CHECK(inward);
    // S字: 両端はゆるく (前向き)、真ん中は急
    const auto ogee = sample_bevel_profile(BevelProfile::Ogee, 8, 4.0f, 4.0f);
    CHECK(ogee.front().normal_up == doctest::Approx(1.0f));
    CHECK(ogee.back().normal_up == doctest::Approx(1.0f));
    CHECK(ogee[4].normal_out > 0.8f);
}

TEST_CASE("build_bevel_shape: 正方形を内側へずらした帯と面") {
    const BevelShape b = build_bevel_shape(square_shape(30), {0.0f, 5.0f}, 30.0f);
    REQUIRE_FALSE(b.empty());
    CHECK(b.levels == 2);
    CHECK(b.band.size() == b.band_segment.size() * 3);
    CHECK(band_area(b) == doctest::Approx(900.0 - 400.0));
    CHECK(face_area(b.face) == doctest::Approx(400.0));
    for (const auto& c : b.band) {
        // 段 0 は外周 (0 か 30)、段 1 は 5 か 25 に乗る
        const float lo = c.level == 0 ? 0.0f : 5.0f;
        const float hi = c.level == 0 ? 30.0f : 25.0f;
        const bool on_x = c.pos.x == doctest::Approx(lo) || c.pos.x == doctest::Approx(hi);
        const bool on_y = c.pos.y == doctest::Approx(lo) || c.pos.y == doctest::Approx(hi);
        CHECK((on_x || on_y));
        // 90度の角は平均せず、軸方向の法線
        CHECK((std::abs(c.outward.x) == doctest::Approx(1.0f) || std::abs(c.outward.y) == doctest::Approx(1.0f)));
    }
}

TEST_CASE("build_bevel_shape: 平滑化角度が大きいと角の法線は平均する") {
    const BevelShape b = build_bevel_shape(square_shape(30), {0.0f, 5.0f}, 100.0f);
    bool diagonal = false;
    for (const auto& c : b.band) {
        CHECK(length(c.outward) == doctest::Approx(1.0f));
        diagonal = diagonal || std::abs(std::abs(c.outward.x) - 0.7071f) < 1e-3f;
    }
    CHECK(diagonal);
}

TEST_CASE("build_bevel_shape: 正方形の角は外側と内側の角どうしで分かれ、1 枚の三角形の法線はそろう") {
    const BevelShape b = build_bevel_shape(square_shape(30), {0.0f, 3.0f, 6.0f}, 30.0f);
    REQUIRE_FALSE(b.empty());
    // 順に結ぶと、三角形の数は輪郭の頂点数の和 (段ごとに 4 + 4)
    CHECK(b.band.size() / 3 == 16);
    for (size_t i = 0; i < b.band.size(); i += 3) {
        // 角をまたぐ三角形がなければ、どの三角形も 3 頂点とも同じ辺の法線になる
        CHECK(b.band[i].outward.x == doctest::Approx(b.band[i + 1].outward.x));
        CHECK(b.band[i].outward.y == doctest::Approx(b.band[i + 1].outward.y));
        CHECK(b.band[i].outward.x == doctest::Approx(b.band[i + 2].outward.x));
        CHECK(b.band[i].outward.y == doctest::Approx(b.band[i + 2].outward.y));
    }
    CHECK(band_area(b) == doctest::Approx(900.0 - 324.0));
}

TEST_CASE("build_bevel_shape: 曲線の帯は細長い三角形にならない (帯に沿って遠い頂点を結ばない)") {
    // 半径 60 の円 (256 角形)。1 辺は約 1.47。libtess2 だと帯に沿って何十辺も伸びる三角形ができていた
    const BevelShape b = build_bevel_shape(circle_shape(60.0f, 256), {0.0f, 2.0f, 4.0f, 6.0f}, 30.0f);
    REQUIRE_FALSE(b.empty());
    float longest = 0.0f;
    for (size_t i = 0; i < b.band.size(); i += 3) {
        for (size_t k = 0; k < 3; ++k) {
            longest = std::max(longest, length(b.band[i + k].pos - b.band[i + (k + 1) % 3].pos));
        }
    }
    CHECK(longest < 3.0f);  // 辺 1 本 + 段の間 2 の対角線より短い
    // 法線は頂点の位置の向き (円の外向き) にそろう
    for (const auto& c : b.band) {
        const Vec2 radial = c.pos * (1.0f / length(c.pos));
        CHECK(dot(radial, c.outward) > 0.999f);
    }
    CHECK(band_area(b) == doctest::Approx(3.14159 * (60.0 * 60.0 - 54.0 * 54.0)).epsilon(0.01));
}

TEST_CASE("extrude + ベベル: 一部の線が消える形でも、順に結ぶ帯と libtess2 の帯が合わさって閉じた立体") {
    // 太い正方形に細い棒 (太さ 2) が付いた形。幅 1.5 で棒は消え、外側の輪郭 1 本に内側の輪郭 1 本だが形が変わる。
    // 穴のある正方形 (順に結べる) と並べ、1 つの帯の中で両方の作り方が混ざるようにする
    Contour t{{0, 0}, {20, 0}, {20, 9}, {40, 9}, {40, 11}, {20, 11}, {20, 20}, {0, 20}};
    const FlatShape shape = shape_of({t, square(60, 0, 30), reversed(square(70, 10, 10))});
    for (const auto profile : {BevelProfile::Flat, BevelProfile::Round, BevelProfile::Step}) {
        CAPTURE(static_cast<int>(profile));
        const ExtrudedGlyph g = extrude(shape, bevel_params(20, BevelSides::Front, profile, 1.5f, 1.5f, 3));
        check_solid(g);
    }
}

TEST_CASE("build_bevel_shape: 深く凹んだ角は伸ばさず円弧でつなぐ (段の輪郭は元の輪郭から一定の距離)") {
    // 下から細い切れ込みが入った四角 (切れ込みの先 (20, 10) で 170 度ほど曲がる)。角を伸ばす (Miter) と、
    // 「3」「8」の真ん中のくびれのように長い折り目や平らに切った面ができていた (12/09 ゆむさん報告)
    const Contour notch{{0, 0}, {40, 0}, {40, 40}, {22, 40}, {20, 10}, {18, 40}, {0, 40}};
    const BevelShape b = build_bevel_shape(shape_of({notch}), {0.0f, 2.0f, 4.0f}, 30.0f);
    REQUIRE_FALSE(b.empty());
    const float insets[] = {0.0f, 2.0f, 4.0f};
    auto distance_to_outline = [&](Vec2 p) {
        float best = 1e9f;
        for (size_t i = 0; i < notch.size(); ++i) {
            const Vec2 a = notch[i];
            const Vec2 e = notch[(i + 1) % notch.size()] - a;
            const float t = std::clamp(dot(p - a, e) / dot(e, e), 0.0f, 1.0f);
            best = std::min(best, length(p - (a + e * t)));
        }
        return best;
    };
    int around_tip = 0;
    for (const auto& c : b.band) {
        CHECK(distance_to_outline(c.pos) == doctest::Approx(insets[c.level]).epsilon(0.02));
        if (c.level == 2 && length(c.pos - Vec2{20, 10}) < 4.01f) ++around_tip;
    }
    CHECK(around_tip >= 3);  // 切れ込みの先のまわりに円弧の点がある
}

TEST_CASE("build_bevel_shape: くびれを「角」にすると、深く凹んだ角も平らに切らずに伸ばす") {
    // 切れ込みの先 (20, 10) から、二等分線 (真上) に沿って伸びた角ができる。以前は上限 (4 倍) を超えると平らに切って
    // 平らな面ができていた
    const Contour notch{{0, 0}, {40, 0}, {40, 40}, {22, 40}, {20, 10}, {18, 40}, {0, 40}};
    const FlatShape shape = shape_of({notch});
    const BevelShape b = build_bevel_shape(shape, {0.0f, 0.5f}, 30.0f, BevelNotch::Sharp);
    REQUIRE_FALSE(b.empty());
    // 伸ばした角: x = 20、切れ込みの辺 (傾き 2/30) から 0.5 離れる高さ。0.5 / sin(半角) ≈ 7.5
    float tip_y = 1e9f;
    for (const auto& c : b.band) {
        if (c.level == 1 && std::abs(c.pos.x - 20.0f) < 1e-3f) tip_y = std::min(tip_y, c.pos.y);
    }
    const float half = std::atan2(2.0f, 30.0f);
    CHECK(tip_y == doctest::Approx(10.0f - 0.5f / std::sin(half)).epsilon(1e-3));
    for (const auto profile : {BevelProfile::Flat, BevelProfile::Round, BevelProfile::Concave}) {
        ExtrudeParams p = bevel_params(10, BevelSides::Both, profile, 1.5f, 2, 3);
        p.bevel.notch = BevelNotch::Sharp;
        check_solid(extrude(shape, p));
    }
}

TEST_CASE("build_bevel_shape: 浅い凹んだ角 (直角など) は今までどおり角を伸ばす") {
    // L字の凹んだ角 (10, 30)。漢字の画のつなぎ目などは、くっきりした折り目のほうが自然なので円弧にしない
    const BevelShape b = build_bevel_shape(shape_of({{{0, 0}, {10, 0}, {10, 30}, {30, 30}, {30, 40}, {0, 40}}}),
                                           {0.0f, 2.0f}, 30.0f);
    bool miter = false;
    for (const auto& c : b.band) miter = miter || length(c.pos - Vec2{8, 32}) < 1e-3f;
    CHECK(miter);
}

TEST_CASE("build_bevel_shape: 幅 0・空の形・不正な入力は空") {
    CHECK(build_bevel_shape(square_shape(30), {0.0f, 0.0f}, 30.0f).empty());
    CHECK(build_bevel_shape(FlatShape{}, {0.0f, 1.0f}, 30.0f).empty());
    CHECK(build_bevel_shape(square_shape(30), {0.0f}, 30.0f).empty());
    CHECK(build_bevel_shape(square_shape(30), {0.0f, NAN}, 30.0f).empty());
}

TEST_CASE("extrude + ベベル: 前面だけの平らな面取りは閉じた立体で、体積が合う") {
    // 30×30、奥行き 20、幅 5・深さ 5 → 側面の角柱 900×15 + 四角錐台 (900→400, 高さ 5)
    const ExtrudedGlyph g = extrude(square_shape(30), bevel_params(20, BevelSides::Front, BevelProfile::Flat, 5, 5, 1));
    check_solid(g);
    CHECK(signed_volume(all(g)) == doctest::Approx(-(900.0 * 15.0 + frustum(900, 400, 5))).epsilon(1e-4));
    CHECK(cap_area(g.caps, -10.0f) == doctest::Approx(400.0));
    CHECK(cap_area(g.caps, 10.0f) == doctest::Approx(900.0));

    std::set<FaceGroup> groups;
    for (const auto& v : all(g)) {
        groups.insert(v.face.group);
        if (v.face.group == FaceGroup::FrontBevel) {
            // 45度の面取り: 法線は外向きと手前向きが半分ずつ
            CHECK(v.normal.z == doctest::Approx(-0.7071f).epsilon(1e-3));
            CHECK(v.pos.z <= -5.0f + 1e-4f);
            CHECK(v.face.segment == 0);
        }
        if (v.face.group == FaceGroup::Side) {
            CHECK(v.pos.z >= -5.0f - 1e-4f);
            CHECK(v.normal.z == 0.0f);
        }
    }
    CHECK(groups == std::set<FaceGroup>{FaceGroup::Front, FaceGroup::FrontBevel, FaceGroup::Side, FaceGroup::Back});
}

TEST_CASE("extrude + ベベル: 前後両方") {
    const ExtrudedGlyph g = extrude(square_shape(30), bevel_params(20, BevelSides::Both, BevelProfile::Flat, 5, 5, 1));
    check_solid(g);
    CHECK(signed_volume(all(g)) == doctest::Approx(-(900.0 * 10.0 + 2.0 * frustum(900, 400, 5))).epsilon(1e-4));
    CHECK(cap_area(g.caps, 10.0f) == doctest::Approx(400.0));
    bool has_back_bevel = false;
    for (const auto& v : g.walls) {
        if (v.face.group != FaceGroup::BackBevel) continue;
        has_back_bevel = true;
        CHECK(v.normal.z > 0.0f);
        CHECK(v.pos.z >= 5.0f - 1e-4f);
    }
    CHECK(has_back_bevel);
}

TEST_CASE("extrude + ベベル: ベベルの深さは奥行きを超えない") {
    // 前後両方で深さ 50 > 奥行き 20/2 → 各 10 に抑えられ、側面は無くなる
    const ExtrudedGlyph g = extrude(square_shape(30), bevel_params(20, BevelSides::Both, BevelProfile::Flat, 5, 50, 1));
    check_solid(g);
    const Bounds b = compute_bounds(all(g));
    CHECK(b.min.z == doctest::Approx(-10.0f));
    CHECK(b.max.z == doctest::Approx(10.0f));
    for (const auto& v : g.walls) CHECK(v.face.group != FaceGroup::Side);

    // 奥行き 0 でも幅があれば、前面の縁だけ別の面 (平らな枠) になる
    const ExtrudedGlyph flat = extrude(square_shape(30), bevel_params(0, BevelSides::Front, BevelProfile::Flat, 5, 5, 1));
    check_solid(flat);
    for (const auto& v : flat.walls) {
        CHECK(v.face.group == FaceGroup::FrontBevel);
        CHECK(v.normal.z == doctest::Approx(-1.0f));
    }
}

TEST_CASE("extrude + ベベル: 丸み・くぼみ・多段・穴あき") {
    for (const auto profile : {BevelProfile::Round, BevelProfile::Concave, BevelProfile::Flat}) {
        CAPTURE(static_cast<int>(profile));
        const ExtrudeParams p = bevel_params(12, BevelSides::Both, profile, 3, 4, 5);
        const ExtrudedGlyph g = extrude(ring_shape(), p);
        check_solid(g);
        std::set<int> segments;
        for (const auto& v : g.walls) {
            if (v.face.group == FaceGroup::FrontBevel) segments.insert(v.face.segment);
        }
        CHECK(segments == std::set<int>{0, 1, 2, 3, 4});
        // 穴の内側の帯の法線も立体の外 (穴の中心側) を向く
        for (const auto& v : g.walls) {
            const bool near_hole = v.pos.x > 9.0f && v.pos.x < 21.0f && v.pos.y > 9.0f && v.pos.y < 21.0f;
            if (!near_hole || v.face.group == FaceGroup::Side) continue;
            const Vec2 to_center{15.0f - v.pos.x, 15.0f - v.pos.y};
            CHECK(v.normal.x * to_center.x + v.normal.y * to_center.y >= -1e-4f);
        }
    }
}

TEST_CASE("extrude + ベベル: B4d の形も閉じた立体") {
    for (int pi = static_cast<int>(BevelProfile::Step); pi < kBevelProfileCount; ++pi) {
        const auto profile = static_cast<BevelProfile>(pi);
        CAPTURE(pi);
        const ExtrudeParams p = bevel_params(12, BevelSides::Both, profile, 3, 4, 3);
        const ExtrudedGlyph g = extrude(ring_shape(), p);
        check_solid(g);
        bool has_bevel = false;
        for (const auto& v : g.walls) {
            if (v.face.group == FaceGroup::FrontBevel || v.face.group == FaceGroup::BackBevel) has_bevel = true;
        }
        CHECK(has_bevel);
    }
}

TEST_CASE("extrude + ベベル: 丸みは側面・前面と法線がなめらかにつながる") {
    const ExtrudedGlyph g =
        extrude(circle_shape(50, 64), bevel_params(20, BevelSides::Front, BevelProfile::Round, 6, 6, 6));
    check_solid(g);
    for (const auto& v : g.walls) {
        if (v.face.group != FaceGroup::FrontBevel) continue;
        const Vec3 radial = normalize(Vec3{v.pos.x, v.pos.y, 0.0f});
        const float r = length(Vec2{v.pos.x, v.pos.y});
        if (r > 50.0f - 1e-3f) {
            // 外周 (段 0): 側面と同じ半径方向
            CHECK(dot(v.normal, radial) == doctest::Approx(1.0f).epsilon(1e-3));
        } else if (r < 44.0f + 1e-2f) {
            // 最も内側の段: 前面と同じ -z
            CHECK(v.normal.z == doctest::Approx(-1.0f).epsilon(1e-3));
        }
    }
}

TEST_CASE("extrude + ベベル: 線より太い幅でも閉じた立体のまま (途中で平らな山になる)") {
    // 幅 4 の棒に幅 5 のベベル → 2px 内側で輪郭が消える
    const FlatShape bar = shape_of({square(0, 0, 4), {{0, 0}, {40, 0}, {40, 4}, {0, 4}}});
    const ExtrudedGlyph g = extrude(bar, bevel_params(10, BevelSides::Front, BevelProfile::Round, 5, 3, 8));
    check_solid(g);
    CHECK(cap_area(g.caps, -5.0f) == doctest::Approx(0.0));  // 前面は消える
    const Bounds b = compute_bounds(all(g));
    CHECK(b.min.z > -5.0f);  // 山は前面の高さまで届かない
}

TEST_CASE("extrude + ベベル: 幅 0 やなしの指定は押し出しと同じ") {
    const ExtrudedGlyph plain = extrude(ring_shape(), bevel_params(12, BevelSides::None, BevelProfile::Flat, 3, 3, 1));
    const ExtrudedGlyph zero = extrude(ring_shape(), bevel_params(12, BevelSides::Both, BevelProfile::Round, 0, 3, 4));
    CHECK(plain.walls.size() == zero.walls.size());
    CHECK(plain.caps.size() == zero.caps.size());
    for (const auto& v : zero.walls) CHECK(v.face.group == FaceGroup::Side);
}

TEST_CASE("apply_face_colors: 面の種類ごとに色を付ける") {
    const FaceColors colors{{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 0, 1}};
    TriangleList t(5);
    t[0].face = {FaceGroup::Front, 0};
    t[1].face = {FaceGroup::FrontBevel, 2};
    t[2].face = {FaceGroup::Side, 0};
    t[3].face = {FaceGroup::BackBevel, 1};
    t[4].face = {FaceGroup::Back, 0};
    apply_face_colors(t, colors);
    CHECK(t[0].color.r == 1.0f);
    CHECK(t[1].color.g == 1.0f);
    CHECK(t[2].color.b == 1.0f);
    CHECK(t[3].color.g == 1.0f);
    CHECK((t[4].color.r == 1.0f && t[4].color.g == 1.0f));
}

TEST_CASE("extrude + ベベル: 凹んだ角・鋭い角・直線上に点が並ぶ輪郭でも閉じた立体") {
    // L字 (凹んだ角あり)
    const FlatShape l_shape = shape_of({{{0, 0}, {10, 0}, {10, 30}, {30, 30}, {30, 40}, {0, 40}}});
    // 鋭い角の星 (先端は Clipper2 の上限を超えて平らに切れる)
    Contour star;
    for (int i = 0; i < 10; ++i) {
        const float a = static_cast<float>(i) * 3.14159265f / 5.0f;
        const float r = i % 2 == 0 ? 50.0f : 12.0f;
        star.push_back({r * std::cos(a), r * std::sin(a)});
    }
    // 2つの穴の縦の辺が外周の縦の辺と一直線に並ぶ (B の字のような形。直線上の点が T字接合を作っていた)
    const FlatShape b_shape = shape_of({{{0, 0}, {10, 0}, {10, 10}, {10, 20}, {10, 30}, {0, 30}},
                                        reversed(square(3, 3, 4)), reversed(square(3, 20, 4))});
    for (const FlatShape* s : {&l_shape, &b_shape}) {
        for (const auto profile : {BevelProfile::Flat, BevelProfile::Round, BevelProfile::Concave}) {
            check_solid(extrude(*s, bevel_params(10, BevelSides::Both, profile, 1.5f, 2, 3)));
        }
    }
    check_solid(extrude(shape_of({star}), bevel_params(10, BevelSides::Front, BevelProfile::Flat, 3, 3, 1)));
    check_solid(extrude(shape_of({star}), bevel_params(10, BevelSides::Both, BevelProfile::Round, 3, 3, 4)));
}

TEST_CASE("ベベルの精度: 自動の段数と曲線の細かさ") {
    // 丸み: 標準 4 段、高 10 段、最高 15 段 (十分に太いベベル)
    CHECK(auto_bevel_segments(BevelProfile::Round, 20, 20, BevelQuality::Standard, 4) == 4);
    CHECK(auto_bevel_segments(BevelProfile::Round, 20, 20, BevelQuality::High, 4) == 10);
    CHECK(auto_bevel_segments(BevelProfile::Round, 20, 20, BevelQuality::Highest, 4) == 15);
    // S字・玉縁は曲がりが 2 回分
    CHECK(auto_bevel_segments(BevelProfile::Ogee, 20, 20, BevelQuality::High, 4) == 20);
    // 平らは 1 段、角のある形は指定のまま
    CHECK(auto_bevel_segments(BevelProfile::Flat, 20, 20, BevelQuality::Highest, 4) == 1);
    CHECK(auto_bevel_segments(BevelProfile::Step, 20, 20, BevelQuality::Highest, 3) == 3);
    // 細いベベルは 1 段が kMinAutoSegmentLength より短くならない (ただし丸みは 2 段まで、S字は 4 段までは残す)
    CHECK(auto_bevel_segments(BevelProfile::Round, 1, 1, BevelQuality::Highest, 4) == 3);
    CHECK(auto_bevel_segments(BevelProfile::Round, 0.2f, 0.2f, BevelQuality::Highest, 4) == 2);
    CHECK(auto_bevel_segments(BevelProfile::Bead, 0.2f, 0.2f, BevelQuality::Highest, 4) == 4);
    CHECK(auto_bevel_segments(BevelProfile::Round, 1e9f, 1e9f, BevelQuality::Highest, 4) <= kMaxBevelSegments);
    // 曲線の許容誤差は精度が上がるほど小さい
    CHECK(bevel_quality_curve_tolerance(BevelQuality::Standard) == doctest::Approx(0.25f));
    CHECK(bevel_quality_curve_tolerance(BevelQuality::High) < bevel_quality_curve_tolerance(BevelQuality::Standard));
    CHECK(bevel_quality_curve_tolerance(BevelQuality::Highest) < bevel_quality_curve_tolerance(BevelQuality::High));
}
