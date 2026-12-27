#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>

#include "test_helpers.hpp"
#include "text3d/text_animator.hpp"
#include "text3d/text_mesh.hpp"

using namespace text3d;
using namespace text3d::test;

TEST_CASE("文字アニメ: カーブは 0 → 0、1 → 1") {
    for (int e = 0; e <= static_cast<int>(Easing::BounceOut); ++e) {
        const auto easing = static_cast<Easing>(e);
        CHECK(apply_easing(easing, 0.0f) == doctest::Approx(0.0f).epsilon(1e-4));
        CHECK(apply_easing(easing, 1.0f) == doctest::Approx(1.0f).epsilon(1e-4));
        CHECK(apply_easing(easing, -1.0f) == doctest::Approx(0.0f).epsilon(1e-4));
    }
    CHECK(apply_easing(Easing::EaseOut, 0.5f) > 0.5f);
    CHECK(apply_easing(Easing::EaseIn, 0.5f) < 0.5f);
    // 行き過ぎるカーブは途中で 1 を超える
    float peak = 0.0f;
    for (int i = 0; i <= 100; ++i) peak = std::max(peak, apply_easing(Easing::BackOut, static_cast<float>(i) / 100.0f));
    CHECK(peak > 1.05f);
}

TEST_CASE("文字アニメ: 単位の割り当て (文字・空白除く・単語・行・全体)") {
    const std::u32string text = U"ab cd\r\nef";
    // 並べた文字の位置 (改行は並ばない)
    const std::vector<std::size_t> idx = {0, 1, 2, 3, 4, 7, 8};
    int n = 0;
    CHECK(assign_anim_units(text, idx, AnimUnit::Characters, n) == std::vector<int>{0, 1, 2, 3, 4, 5, 6});
    CHECK(n == 7);
    CHECK(assign_anim_units(text, idx, AnimUnit::CharactersExcludingSpaces, n) == std::vector<int>{0, 1, -1, 2, 3, 4, 5});
    CHECK(n == 6);
    CHECK(assign_anim_units(text, idx, AnimUnit::Words, n) == std::vector<int>{0, 0, -1, 1, 1, 2, 2});
    CHECK(n == 3);
    CHECK(assign_anim_units(text, idx, AnimUnit::Lines, n) == std::vector<int>{0, 0, 0, 0, 0, 1, 1});
    CHECK(n == 2);
    CHECK(assign_anim_units(text, idx, AnimUnit::Whole, n) == std::vector<int>(7, 0));
    CHECK(n == 1);
}

TEST_CASE("文字アニメ: 順番") {
    CHECK(anim_unit_ranks(4, AnimOrder::Forward, 1) == std::vector<int>{0, 1, 2, 3});
    CHECK(anim_unit_ranks(4, AnimOrder::Reverse, 1) == std::vector<int>{3, 2, 1, 0});
    CHECK(anim_unit_ranks(5, AnimOrder::CenterOut, 1) == std::vector<int>{3, 1, 0, 2, 4});
    CHECK(anim_unit_ranks(5, AnimOrder::OutsideIn, 1) == std::vector<int>{0, 2, 4, 3, 1});
    // ランダムは並べ替え (重複なし) で、同じ seed なら同じ
    const auto a = anim_unit_ranks(20, AnimOrder::Random, 7);
    CHECK(a == anim_unit_ranks(20, AnimOrder::Random, 7));
    CHECK(a != anim_unit_ranks(20, AnimOrder::Random, 8));
    CHECK(std::set<int>(a.begin(), a.end()).size() == 20);
    CHECK(anim_unit_ranks(0, AnimOrder::Random, 1).empty());
}

TEST_CASE("文字アニメ: 重みは順番と重なりで決まる") {
    TextAnimParams p;
    p.easing = Easing::Linear;
    p.overlap = 0.0f;  // 1 つずつ順に
    // 4 単位、重なり 0: 各単位は 1/4 ずつ
    CHECK(anim_unit_weight(0, 4, 0.0f, p) == doctest::Approx(1.0f));
    CHECK(anim_unit_weight(0, 4, 0.125f, p) == doctest::Approx(0.5f));
    CHECK(anim_unit_weight(0, 4, 0.25f, p) == doctest::Approx(0.0f));
    CHECK(anim_unit_weight(1, 4, 0.25f, p) == doctest::Approx(1.0f));
    CHECK(anim_unit_weight(3, 4, 1.0f, p) == doctest::Approx(0.0f));
    // 重なり 1: 全単位が同時
    p.overlap = 1.0f;
    CHECK(anim_unit_weight(0, 4, 0.5f, p) == doctest::Approx(0.5f));
    CHECK(anim_unit_weight(3, 4, 0.5f, p) == doctest::Approx(0.5f));
    // 退場は逆
    p.direction = AnimDirection::Out;
    CHECK(anim_unit_weight(2, 4, 0.0f, p) == doctest::Approx(0.0f));
    CHECK(anim_unit_weight(2, 4, 1.0f, p) == doctest::Approx(1.0f));
}

TEST_CASE("文字アニメ: 変形は中心のまわりにかかり、重み 0 では元のまま") {
    AnimTransform tr;
    tr.position = {0, -100, 0};
    tr.rotation_deg = {0, 0, 90};
    tr.scale = {0, 0, 0};
    tr.opacity = 0.0f;
    const Vec3 c{10, 20, 0};
    CHECK(make_glyph_pose(tr, 0.0f, c).identity);

    const GlyphPose half = make_glyph_pose(tr, 0.5f, c);
    CHECK(half.opacity == doctest::Approx(0.5f));
    TriangleList t = {{{12, 20, 0}, {1, 0, 0}, {}, {}}, {{10, 20, 0}, {0, 0, -1}, {}, {}}, {{10, 22, 0}, {0, 1, 0}, {}, {}}};
    apply_glyph_pose(t, half);
    // 中心は位置のずれだけ動く
    CHECK(t[1].pos.x == doctest::Approx(10.0f));
    CHECK(t[1].pos.y == doctest::Approx(-30.0f));
    // (12,20) は 45 度回って半分の大きさ: 中心から (cos45, sin45) * 1
    CHECK(t[0].pos.x == doctest::Approx(10.0f + 0.70710678f));
    CHECK(t[0].pos.y == doctest::Approx(-30.0f + 0.70710678f));
    CHECK(length(t[0].normal) == doctest::Approx(1.0f));
    CHECK(t[2].normal.x == doctest::Approx(-0.70710678f));
}

namespace {

class SquareGlyphs : public GlyphSource {
public:
    FontMetrics metrics() override { return {40.0f, 10.0f, 0.0f}; }
    const GlyphData& glyph(char32_t c) override {
        auto it = cache_.find(c);
        if (it != cache_.end()) return it->second;
        GlyphData d;
        d.advance = 40.0f;
        if (c != U' ') d.outline.contours = {square(5, -30, 30)};
        return cache_.emplace(c, d).first->second;
    }

private:
    std::map<char32_t, GlyphData> cache_;
};

}  // namespace

TEST_CASE("文字アニメ: メッシュの文字ごとに動き、終わると元の形に戻る") {
    SquareGlyphs src;
    TextMeshParams mp;
    mp.extrude.depth = 10.0f;
    const std::u32string text = U"AB C";
    const TextMesh mesh = build_text_mesh(text, src, mp);
    REQUIRE(mesh.glyphs.size() == 3);
    CHECK(mesh.glyphs[2].text_index == 3);

    TextAnimParams p;
    p.unit = AnimUnit::CharactersExcludingSpaces;
    p.overlap = 0.0f;
    p.easing = Easing::Linear;
    p.transform.position = {0, 0, -500};
    // 最後まで進むと元のまま
    CHECK(animate_text_mesh(mesh, text, p, 1.0f).size() == concat_triangles(mesh).size());
    const TriangleList done = animate_text_mesh(mesh, text, p, 1.0f);
    const TriangleList rest = concat_triangles(mesh);
    for (size_t i = 0; i < done.size(); ++i) CHECK(done[i].pos.z == doctest::Approx(rest[i].pos.z));

    // 1/3 進んだ時点: 1 文字目は元の位置、2・3 文字目はまだ手前 (-500)
    std::vector<float> op;
    const TriangleList mid = animate_text_mesh(mesh, text, p, 1.0f / 3.0f, &op);
    REQUIRE(op.size() == 3);
    const size_t n0 = mesh.glyphs[0].walls.size() + mesh.glyphs[0].caps.size();
    CHECK(mid[0].pos.z == doctest::Approx(rest[0].pos.z));
    CHECK(mid[n0].pos.z == doctest::Approx(rest[n0].pos.z - 500.0f));
}

TEST_CASE("文字アニメ: 不透明度で、不透明な文字 → 半透明の文字の順に分ける") {
    SquareGlyphs src;
    TextMeshParams mp;
    mp.extrude.depth = 10.0f;
    const std::u32string text = U"ABC";
    const TextMesh mesh = build_text_mesh(text, src, mp);
    REQUIRE(mesh.glyphs.size() == 3);
    const size_t per_glyph = mesh.glyphs[0].walls.size() + mesh.glyphs[0].caps.size();

    TextAnimParams p;
    p.unit = AnimUnit::Characters;
    p.overlap = 0.0f;
    p.easing = Easing::Linear;
    p.transform.opacity = 0.0f;
    p.transform.position = {0, -100, 0};

    // 終わり: 全部不透明、半透明なし
    const AnimatedTextMesh done = animate_text_mesh_layered(mesh, text, p, 1.0f);
    CHECK(done.translucent.empty());
    CHECK(done.opaque_count == done.triangles.size());
    CHECK(done.triangles.size() == concat_triangles(mesh).size());

    // 1/3 + 半区間: 1 文字目は元のまま、2 文字目は半分 (不透明度 0.5)、3 文字目は不透明度 0 で描かない
    const AnimatedTextMesh mid = animate_text_mesh_layered(mesh, text, p, 0.5f);
    CHECK(mid.opaque_count == per_glyph);
    REQUIRE(mid.translucent.size() == 1);
    const TranslucentGlyph& tg = mid.translucent[0];
    CHECK(tg.first == per_glyph);
    CHECK(tg.count == per_glyph);
    CHECK(tg.opacity == doctest::Approx(0.5f));
    CHECK(mid.triangles.size() == 2 * per_glyph);
    // 中心は動かした後の位置 (y が -100 * 0.5 ずれる)
    CHECK(tg.center.y == doctest::Approx(mesh.glyphs[1].center.y - 50.0f));
    CHECK(tg.center.x == doctest::Approx(mesh.glyphs[1].center.x));
}

TEST_CASE("文字アニメ: 回転の中心を pivot でずらす") {
    AnimTransform tr;
    tr.rotation_deg = {0, 0, 180};
    tr.pivot = {10, 0, 0};
    const GlyphPose pose = make_glyph_pose(tr, 1.0f, {0, 0, 0});
    // 中心 (10,0,0) のまわりに 180 度: 原点は (20,0,0) へ
    TriangleList tris(1);
    tris[0].pos = {0, 0, 0};
    tris[0].normal = {0, 0, -1};
    apply_glyph_pose(tris, pose);
    CHECK(tris[0].pos.x == doctest::Approx(20.0f));
    CHECK(tris[0].pos.y == doctest::Approx(0.0f).epsilon(1e-4));
}

TEST_CASE("build_text_mesh: 縁取りを文字ごとに作ると各文字に含まれ、奇数番目は少し奥") {
    SquareGlyphs src;
    TextMeshParams mp;
    mp.extrude.depth = 10.0f;
    BorderLayerParams lp;
    lp.width = 4.0f;
    mp.borders.layers = {lp};
    mp.borders_per_glyph = true;
    const TextMesh mesh = build_text_mesh(U"AB", src, mp);
    REQUIRE(mesh.glyphs.size() == 2);
    CHECK(mesh.borders.empty());
    float zmax[2] = {-1e9f, -1e9f};
    for (int i = 0; i < 2; ++i) {
        bool has_border = false;
        for (const auto& v : mesh.glyphs[static_cast<size_t>(i)].walls) {
            if (v.face.layer != 1) continue;
            has_border = true;
            zmax[i] = std::max(zmax[i], v.pos.z);
        }
        CHECK(has_border);
    }
    CHECK(zmax[1] - zmax[0] == doctest::Approx(kGlyphBorderParityGap));
    // 中心は文字そのもの (縁取りを除く) の中心
    CHECK(mesh.glyphs[0].center.x == doctest::Approx(-40.0f + 5.0f + 15.0f).epsilon(0.01));
}

TEST_CASE("文字アニメ: 時間制御のカーブ (トラックバーの移動の形)") {
    // 0 → 10 を加速で動かしたような値を、先頭 0・末尾 1 にそろえる
    const std::vector<float> c = normalize_custom_curve({2.0f, 2.5f, 4.0f, 6.5f, 12.0f});
    REQUIRE(c.size() == 5);
    CHECK(c[0] == doctest::Approx(0.0f));
    CHECK(c[2] == doctest::Approx(0.2f));
    CHECK(c[4] == doctest::Approx(1.0f));
    CHECK(normalize_custom_curve({3.0f, 3.0f, 3.0f}).empty());  // 動きなし = 直線
    CHECK(normalize_custom_curve({1.0f}).empty());

    TextAnimParams p;
    p.easing = Easing::Custom;
    p.custom_curve = c;
    CHECK(apply_curve(p, 0.5f) == doctest::Approx(0.2f));
    CHECK(apply_curve(p, 0.625f) == doctest::Approx(0.2f + (0.45f - 0.2f) * 0.5f));
    CHECK(apply_curve(p, 1.0f) == doctest::Approx(1.0f));
    p.custom_curve.clear();
    CHECK(apply_curve(p, 0.3f) == doctest::Approx(0.3f));
    // 逆向き (1 → 0) の移動はカーブも逆
    p.custom_curve = normalize_custom_curve({1.0f, 0.0f});
    CHECK(apply_curve(p, 0.25f) == doctest::Approx(0.25f));
}

TEST_CASE("文字アニメ: 「止める」は 1 つずつ、動き終わる所で一度に切り替わる (M2-57)") {
    TextAnimParams p;
    p.easing = Easing::Hold;
    p.overlap = 0.0f;
    // 4 単位、重なり 0: 1/4 ずつ順に切り替わる。間の値は出ない
    CHECK(anim_unit_weight(0, 4, 0.0f, p) == 1.0f);
    CHECK(anim_unit_weight(0, 4, 0.249f, p) == 1.0f);
    CHECK(anim_unit_weight(0, 4, 0.25f, p) == 0.0f);
    CHECK(anim_unit_weight(1, 4, 0.25f, p) == 1.0f);
    CHECK(anim_unit_weight(1, 4, 0.5f, p) == 0.0f);
    CHECK(anim_unit_weight(3, 4, 0.99f, p) == 1.0f);
    // 退場は逆 (元の位置から、終わりで変形した状態へ)
    p.direction = AnimDirection::Out;
    CHECK(anim_unit_weight(0, 4, 0.249f, p) == 0.0f);
    CHECK(anim_unit_weight(0, 4, 0.25f, p) == 1.0f);
    // 数・重なりがいくつでも、終わりには全部が切り替わっている (割り算の誤差で残らない)
    p.direction = AnimDirection::In;
    for (const float overlap : {0.0f, 0.1f, 0.33f, 0.6f, 0.95f, 1.0f}) {
        p.overlap = overlap;
        int left = 0, between = 0;
        for (const int n : {1, 2, 3, 7, 10, 33, 100, 999}) {
            for (int r = 0; r < n; ++r) {
                if (anim_unit_weight(r, n, 1.0f, p) != 0.0f) ++left;
                const float w = anim_unit_weight(r, n, 0.37f, p);
                if (w != 0.0f && w != 1.0f) ++between;
            }
        }
        CAPTURE(overlap);
        CHECK(left == 0);
        CHECK(between == 0);
    }
    CHECK(apply_easing(Easing::Hold, std::numeric_limits<float>::quiet_NaN()) == 0.0f);
}

TEST_CASE("文字アニメ: 時間の正負で登場・退場") {
    AnimDirection dir{};
    float prog = 0.0f;
    CHECK_FALSE(anim_progress_from_time(0.0, 0.0, 1.0, 5.0, dir, prog));
    // 登場: 始まり + 0.5 秒から 1 秒
    REQUIRE(anim_progress_from_time(1.0, 0.5, 1.0, 5.0, dir, prog));
    CHECK(dir == AnimDirection::In);
    CHECK(prog == doctest::Approx(0.5f));
    // 退場: 終わり (5 秒) の 0.5 秒前に動き終わる。2 秒かけるので 2.5 秒から
    REQUIRE(anim_progress_from_time(-2.0, 0.5, 3.5, 5.0, dir, prog));
    CHECK(dir == AnimDirection::Out);
    CHECK(prog == doctest::Approx(0.5f));
    REQUIRE(anim_progress_from_time(-2.0, 0.5, 1.0, 5.0, dir, prog));
    CHECK(prog == doctest::Approx(0.0f));
}

TEST_CASE("文字アニメ: 「全体」はつながった縁取りも一緒に、文字列の中心で 1 つの塊として動く") {
    SquareGlyphs src;
    TextMeshParams mp;
    mp.extrude.depth = 10.0f;
    BorderLayerParams lp;
    lp.width = 4.0f;
    mp.borders.layers = {lp};
    const std::u32string text = U"AB";
    const TextMesh mesh = build_text_mesh(text, src, mp);
    REQUIRE(mesh.glyphs.size() == 2);
    REQUIRE_FALSE(mesh.borders.empty());

    TextAnimParams p;
    p.unit = AnimUnit::Whole;
    p.easing = Easing::Linear;
    p.transform.position = {0, 0, -200};
    p.transform.rotation_deg = {0, 0, 90};
    const TriangleList rest = concat_triangles(mesh);
    const TriangleList mid = animate_text_mesh(mesh, text, p, 0.5f);
    REQUIRE(mid.size() == rest.size());
    // 縁取りも z が -100 ずれる (以前は縁取りだけ元の位置に残っていた)
    for (std::size_t i = 0; i < mid.size(); ++i) CHECK(mid[i].pos.z == doctest::Approx(rest[i].pos.z - 100.0f));
    // 文字列の中心 (縁取りを除く) のまわりに 45 度: 中心は動かない、どの頂点も中心からの距離は同じ
    const Vec3 c = (mesh.letters_bounds.min + mesh.letters_bounds.max) * 0.5f;
    for (std::size_t i = 0; i < mid.size(); i += 37) {
        const float d0 = std::hypot(rest[i].pos.x - c.x, rest[i].pos.y - c.y);
        const float d1 = std::hypot(mid[i].pos.x - c.x, mid[i].pos.y - c.y);
        CHECK(d1 == doctest::Approx(d0).epsilon(1e-3));
    }

    // 半透明なら文字と縁取りで 1 つの半透明の範囲
    p.transform.opacity = 0.0f;
    const AnimatedTextMesh layered = animate_text_mesh_layered(mesh, text, p, 0.5f);
    CHECK(layered.opaque_count == 0);
    REQUIRE(layered.translucent.size() == 1);
    CHECK(layered.translucent[0].count == rest.size());
    CHECK(layered.translucent[0].opacity == doctest::Approx(0.5f));
    // 終われば元の形
    const AnimatedTextMesh done = animate_text_mesh_layered(mesh, text, p, 1.0f);
    CHECK(done.translucent.empty());
    for (std::size_t i = 0; i < done.triangles.size(); ++i) CHECK(done.triangles[i].pos.z == doctest::Approx(rest[i].pos.z));
}

TEST_CASE("文字アニメ: ディレイは単位の順番ごとに遅れて同じ動きをする") {
    SquareGlyphs src;
    TextMeshParams mp;
    mp.extrude.depth = 10.0f;
    const std::u32string text = U"AB C";
    const TextMesh mesh = build_text_mesh(text, src, mp);
    REQUIRE(mesh.glyphs.size() == 3);

    DelayAnimParams dp;
    dp.unit = AnimUnit::CharactersExcludingSpaces;
    dp.delay = 0.5f;
    // 時刻 t の動き: y = -100 * t (0〜1 秒)、それより後は 0 に戻る
    const auto at = [](double t) {
        AnimTransform tr;
        if (t >= 0.0 && t <= 1.0) tr.position = {0.0f, static_cast<float>(-100.0 * t), 0.0f};
        return tr;
    };
    const std::vector<GlyphPose> p = delay_glyph_poses(mesh, text, dp, 1.0, at);
    REQUIRE(p.size() == 3);
    // 1 文字目は t=1、2 文字目は t=0.5、3 文字目 (空白の後) は t=0
    CHECK(p[0].offset.y == doctest::Approx(-100.0f));
    CHECK(p[1].offset.y == doctest::Approx(-50.0f));
    CHECK(p[2].identity == false);
    CHECK(p[2].offset.y == doctest::Approx(0.0f));
    // 末尾から: 3 文字目が先
    dp.order = AnimOrder::Reverse;
    const std::vector<GlyphPose> r = delay_glyph_poses(mesh, text, dp, 1.0, at);
    CHECK(r[2].offset.y == doctest::Approx(-100.0f));
    CHECK(r[0].offset.y == doctest::Approx(0.0f));
    // 不透明度・拡大率は値そのもの
    const auto fade = [](double) {
        AnimTransform tr;
        tr.opacity = 0.25f;
        tr.scale = {2.0f, 2.0f, 2.0f};
        return tr;
    };
    const std::vector<GlyphPose> f = delay_glyph_poses(mesh, text, dp, 0.0, fade);
    CHECK(f[0].opacity == doctest::Approx(0.25f));
    CHECK(f[0].linear.m[0][0] == doctest::Approx(2.0f));
}

TEST_CASE("文字アニメ: 2 つの変形を続けてかける (重ね掛け)") {
    AnimTransform a;
    a.position = {10, 0, 0};
    a.opacity = 0.5f;
    AnimTransform b;
    b.rotation_deg = {0, 0, 90};
    b.opacity = 0.5f;
    const Vec3 center{5, 0, 0};
    const GlyphPose pa = make_glyph_pose(a, 1.0f, center);
    const GlyphPose pb = make_glyph_pose(b, 1.0f, center);
    const GlyphPose both = compose_glyph_pose(pa, pb);
    CHECK(both.opacity == doctest::Approx(0.25f));
    // 頂点 (6,0,0): a で (16,0,0)、b で中心 (5,0,0) のまわりに 90 度 → (5, 11, 0) か (5, -11, 0)
    TriangleList t1(1), t2(1);
    t1[0].pos = t2[0].pos = {6, 0, 0};
    t1[0].normal = t2[0].normal = {1, 0, 0};
    apply_glyph_pose(t1, pa);
    apply_glyph_pose(t1, pb);
    apply_glyph_pose(t2, both);
    CHECK(t2[0].pos.x == doctest::Approx(t1[0].pos.x));
    CHECK(t2[0].pos.y == doctest::Approx(t1[0].pos.y));
    CHECK(t2[0].pos.z == doctest::Approx(t1[0].pos.z));
    CHECK(t2[0].normal.y == doctest::Approx(t1[0].normal.y));
    CHECK(std::abs(t2[0].pos.y) == doctest::Approx(11.0f));
    // 変形なしと重ねても同じ
    const GlyphPose none = make_glyph_pose(AnimTransform{}, 1.0f, center);
    CHECK(compose_glyph_pose(pa, none).offset.x == doctest::Approx(pa.offset.x));
    CHECK(compose_glyph_pose(none, pa).offset.x == doctest::Approx(pa.offset.x));
}

TEST_CASE("文字アニメ: 変形済みの並び (pose_text_mesh_layered) は animate_text_mesh_layered と同じ") {
    SquareGlyphs src;
    TextMeshParams mp;
    mp.extrude.depth = 10.0f;
    const std::u32string text = U"ABC";
    const TextMesh mesh = build_text_mesh(text, src, mp);
    TextAnimParams p;
    p.unit = AnimUnit::Characters;
    p.transform.opacity = 0.0f;
    p.transform.position = {0, -100, 0};
    const AnimatedTextMesh a = animate_text_mesh_layered(mesh, text, p, 0.5f);
    const AnimatedTextMesh b = pose_text_mesh_layered(mesh, text_glyph_poses(mesh, text, p, 0.5f), false);
    REQUIRE(a.triangles.size() == b.triangles.size());
    CHECK(a.opaque_count == b.opaque_count);
    CHECK(a.translucent.size() == b.translucent.size());
    for (std::size_t i = 0; i < a.triangles.size(); i += 7) CHECK(a.triangles[i].pos.y == doctest::Approx(b.triangles[i].pos.y));
    // 数が合わなければ元の形
    CHECK(pose_text_mesh_layered(mesh, {}, false).triangles.size() == concat_triangles(mesh).size());
}

TEST_CASE("文字アニメ: 頂点を共有する文字 (高さの画像で彫った形など) も同じ並びに広げて動かす") {
    SquareGlyphs src;
    TextMeshParams mp;
    mp.extrude.depth = 10.0f;
    const std::u32string text = U"ABC";
    const TextMesh plain = build_text_mesh(text, src, mp);
    // 同じ三角形を、頂点の番号で並べた形にする
    TextMesh shared = plain;
    for (ExtrudedGlyph& g : shared.glyphs) {
        TriangleList all;
        append_triangles(g, all);
        g.indices.resize(all.size());
        for (std::size_t i = 0; i < all.size(); ++i) g.indices[i] = static_cast<std::uint32_t>(all.size() - 1 - i);
        std::reverse(all.begin(), all.end());
        g.walls = std::move(all);
        g.caps.clear();
    }
    TextAnimParams p;
    p.unit = AnimUnit::Characters;
    p.transform.position = {0, -100, 30};
    p.transform.opacity = 0.0f;
    const TriangleList a = animate_text_mesh(plain, text, p, 0.5f), b = animate_text_mesh(shared, text, p, 0.5f);
    REQUIRE(a.size() == b.size());
    std::size_t moved = 0;
    for (std::size_t i = 0; i < a.size(); ++i) moved += length(a[i].pos - b[i].pos) > 1e-4f ? 1 : 0;
    CHECK(moved == 0);
    const AnimatedTextMesh c = animate_text_mesh_layered(plain, text, p, 0.5f), d = animate_text_mesh_layered(shared, text, p, 0.5f);
    REQUIRE(c.triangles.size() == d.triangles.size());
    CHECK(c.opaque_count == d.opaque_count);
    moved = 0;
    for (std::size_t i = 0; i < c.triangles.size(); ++i) moved += length(c.triangles[i].pos - d.triangles[i].pos) > 1e-4f ? 1 : 0;
    CHECK(moved == 0);
}
