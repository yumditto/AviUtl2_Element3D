// 文字分解 (M2-84、docs/m3-text.md の「PR 7」): 分け方の表・文字アニメへのつなぎ・手直し・保存・パーツずつに分解
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <ostream>  // MSVC は、doctest で shared_ptr を確かめるのに要る
#include <string>
#include <vector>

#include "curve_fonts.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/picture_key.hpp"
#include "scene3d/piece_lines.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/scene_text.hpp"
#include "scene3d/text_anim_edit.hpp"
#include "scene3d/text_look.hpp"
#include "scene3d/text_pieces.hpp"
#include "scene3d/text_split.hpp"
#include "text3d/rich_text.hpp"

using namespace scene3d;
using scene3d_test::CurveFactory;
using text3d::Vec2;
using text3d::Vec3;

namespace {

// O = 輪 (1 パーツ)、i = 離れた 2 つ、X = 重なった 2 画 (1 パーツ)、A など = 1 パーツ
Scene text_scene(std::string string) {
    Scene s;
    s.settings.duration = 5.0;
    Object o;
    o.id = "t";
    o.name = "題字";
    o.type = ObjectType::Text;
    o.text.string = std::move(string);
    o.text.font = "テスト";
    o.text.size = 100.0f;
    o.text.depth = 20.0f;
    o.pieces.enabled = true;
    s.objects.push_back(std::move(o));
    return s;
}

TextAnimator& add_animator(Scene& s, TextAnimKind kind, const char* id = "a1") {
    TextAnimator a = make_text_animator(kind, id);
    a.object = "t";
    a.unit = text3d::AnimUnit::CharactersExcludingSpaces;
    s.text_animators.push_back(a);
    return s.text_animators.back();
}

// 右へ 100 px 動くキーの付いたディレイ (0.05 秒ずつ)
void add_delay(Scene& s) {
    TextAnimator& a = add_animator(s, TextAnimKind::Delay);
    a.delay = 0.05f;
    REQUIRE(set_key(s, "a1.position", 0.0, std::vector<float>{0.0f, 0.0f, 0.0f}, 0.001) >= 0);
    REQUIRE(set_key(s, "a1.position", 1.0, std::vector<float>{100.0f, 0.0f, 0.0f}, 0.001) >= 0);
}

struct Shown {
    CurveFactory fonts;
    PieceCache pieces;
    ShapeBuilder builder;
    Scene at(const Scene& scene, double time) {
        Scene shown = evaluate(scene, time);
        compose_scene_texts(shown, time);
        apply_text_animators(scene, time, shown, [this](const Object& o) { return pieces.get(o, fonts); });
        return shown;
    }
    const Object& text(const Scene& shown) { return *find_object(shown, "t"); }
};

// 動かした頂点から、パーツごとの横のずれ
std::vector<float> moved_x(Shown& show, const Scene& scene, double time) {
    const Scene shown = show.at(scene, time);
    const Object& o = show.text(shown);
    const std::shared_ptr<const BuiltShape> shape = show.builder.get(o, ShapeQuality::Final, show.fonts, &shown);
    REQUIRE(shape);
    const text3d::AnimatedTextMesh moved = animate_text(*shape->mesh, shape->text, o.effects.anim);
    std::vector<float> out;
    std::size_t at = 0;
    for (const text3d::ExtrudedGlyph& g : shape->mesh->glyphs) {
        REQUIRE(at < moved.triangles.size());
        const text3d::MeshVertex& v = g.walls.empty() ? g.caps.front() : g.walls.front();
        out.push_back(moved.triangles[at].pos.x - v.pos.x);
        at += g.walls.size() + g.caps.size();
    }
    return out;
}

std::u32string letters_of(const Object& o) { return display_text(o.text.string); }

}  // namespace

TEST_CASE("文字分解: 分け方の表は、文字列・フォント・まとめ方だけで決まり、1 回だけ作る (M2-84)") {
    CurveFactory fonts;
    PieceCache cache;
    Scene s = text_scene("iO i\nX");
    Object& o = s.objects[0];
    const auto table = cache.get(o, fonts);
    REQUIRE(table);
    REQUIRE(table->letters.size() == 4);
    CHECK(table->total == 6);  // 2 + 1 + 2 + 1
    CHECK(table->most == 2);
    CHECK(table->letters[2].text_index == 3);
    CHECK(table->letters[2].first == 3);
    CHECK(cache.split_glyphs == 3);  // 同じ字は 1 回
    o.text.size = 250.0f;            // 大きさ・字間・奥行き・ベベルでは作り直さない
    o.text.letter_spacing = 9.0f;
    o.bevel.width = 5.0f;
    o.pieces.order = text3d::PieceOrder::Random;
    Object other = o;
    other.id = "t2";
    CHECK(cache.get(o, fonts) == table);
    CHECK(cache.get(other, fonts) == table);
    SUBCASE("太字・大きさの制御文字") {
        o.text.string = "i<s150,,B>i<s>O";
        const auto styled = cache.get(o, fonts);
        REQUIRE(styled);
        CHECK(styled->letters.size() == 3);
        CHECK(styled->letters[1].text_index == 1);
        CHECK(cache.split_glyphs == 4);  // 太字の i だけ増える
    }
    SUBCASE("近いパーツをまとめる") {
        // i のすき間は、文字の大きさの 1〜9% くらい
        o.pieces.merge = 50.0f;
        CHECK(cache.get(o, fonts)->total == 4);
        CHECK(cache.split_glyphs == 3);
    }
    SUBCASE("形のある文字が無ければ null") {
        o.text.string = " \n";
        CHECK_FALSE(cache.get(o, fonts));
    }
}

TEST_CASE("文字分解: 手で直したまとめ方は、文字列を変えても同じ文字に付いていく (M2-84)") {
    CurveFactory fonts;
    PieceCache cache;
    Scene s = text_scene("iOi");
    Object& o = s.objects[0];
    const auto join = [&](int letter) {
        const auto table = cache.get(o, fonts);
        const std::vector<PieceRef> picked{{letter, 0}, {letter, 1}};
        CHECK(can_join(*table, picked));
        return join_pieces(o.pieces, *table, picked, letters_of(o));
    };
    REQUIRE(join(2));
    CHECK(o.pieces.letters.size() == 1);
    CHECK(o.pieces.letters[0].index == 2);
    CHECK(o.pieces.text == "iOi");
    auto table = cache.get(o, fonts);
    CHECK(table->total == 4);
    CHECK(table->letters[2].groups.size() == 1);
    CHECK_FALSE(can_join(*table, std::vector<PieceRef>{{2, 0}, {0, 0}}));  // 違う文字どうしはまとめられない
    CHECK(can_break(*table, std::vector<PieceRef>{{2, 0}}));
    CHECK_FALSE(can_break(*table, std::vector<PieceRef>{{0, 0}}));

    SUBCASE("前に文字を足す・変える") {
        o.text.string = "XiOi";
        table = cache.get(o, fonts);
        CHECK(table->letters[1].groups.size() == 2);
        CHECK(table->letters[3].groups.size() == 1);
        CHECK(stale_piece_letters(o.pieces, *table, letters_of(o)).empty());
        o.text.string = "iOiA";
        CHECK(cache.get(o, fonts)->letters[2].groups.size() == 1);
    }
    SUBCASE("字形のパーツの数が変わったら、自動に戻す") {
        o.pieces.letters[0].groups = {0, 0, 0};  // 別のフォントで 3 つだったもの
        table = cache.get(o, fonts);
        CHECK(table->letters[2].groups.size() == 2);
        CHECK(stale_piece_letters(o.pieces, *table, letters_of(o)) == std::vector<int>{2});
    }
    SUBCASE("分けると元に戻り、自動と同じなら記録も残らない") {
        REQUIRE(break_pieces(o.pieces, *table, std::vector<PieceRef>{{2, 0}}, letters_of(o)));
        CHECK(o.pieces.letters.empty());
        CHECK(cache.get(o, fonts)->total == 5);
    }
    SUBCASE("自動でまとまったものを、手で分ける") {
        o.pieces.letters.clear();
        o.pieces.merge = 50.0f;
        table = cache.get(o, fonts);
        REQUIRE(table->total == 3);
        REQUIRE(break_pieces(o.pieces, *table, std::vector<PieceRef>{{0, 0}}, letters_of(o)));
        table = cache.get(o, fonts);
        CHECK(table->letters[0].groups.size() == 2);
        CHECK(table->letters[2].groups.size() == 1);
    }
    SUBCASE("何も変わらなければ false") {
        CHECK_FALSE(join_pieces(o.pieces, *table, std::vector<PieceRef>{{2, 0}}, letters_of(o)));
        CHECK_FALSE(break_pieces(o.pieces, *table, std::vector<PieceRef>{{1, 0}}, letters_of(o)));
    }
}

TEST_CASE("文字分解: ディレイはパーツの順に 1 つずつ遅れる (M2-84)") {
    Shown show;
    Scene s = text_scene("iO i");  // パーツは 2 + 1 + 2
    add_delay(s);
    CHECK(moved_x(show, s, 0.5).size() == 5);
    const auto delayed = [&](const std::vector<int>& order) {
        for (const double t : {0.5, 0.2, 0.9}) {  // 飛び飛びの時間でも同じ
            CAPTURE(t);
            const std::vector<float> x = moved_x(show, s, t);
            const Scene plain = evaluate(s, t);
            REQUIRE(x.size() == order.size());
            for (std::size_t i = 0; i < x.size(); ++i) {
                CAPTURE(i);
                const float want = evaluate(s, std::max(t - 0.05 * order[i], 0.0)).text_animators[0].position.x;
                CHECK(x[i] == doctest::Approx(want).epsilon(0.001));
            }
        }
    };
    // 表の並びは上から。i は「点 (上)」「棒」で、左端はそろっているので「左から」でも上が先
    SUBCASE("文字列を通して") { delayed({0, 1, 2, 3, 4}); }
    SUBCASE("1文字ごとに始めから") {
        s.objects[0].pieces.restart = true;
        delayed({0, 1, 0, 0, 1});
    }
    SUBCASE("大きい順") {
        s.objects[0].pieces.order = text3d::PieceOrder::Large;
        delayed({1, 0, 2, 4, 3});
    }
    SUBCASE("文字どうしの順番は「順番」に従う") {
        s.text_animators[0].order = text3d::AnimOrder::Reverse;
        delayed({3, 4, 2, 0, 1});
    }
    SUBCASE("文字のまとまりで動かす") {
        s.text_animators[0].by_letter = true;
        CHECK_FALSE(show.text(show.at(s, 0.5)).effects.anim.pieces);
        CHECK(moved_x(show, s, 0.5).size() == 3);
    }
    SUBCASE("単語ごと・行ごと・全体は、今までのまま") {
        for (const text3d::AnimUnit unit : {text3d::AnimUnit::Words, text3d::AnimUnit::Lines, text3d::AnimUnit::Whole}) {
            s.text_animators[0].unit = unit;
            CHECK_FALSE(show.text(show.at(s, 0.5)).effects.anim.pieces);
        }
    }
    SUBCASE("弧に並べるは、いつも文字ごと") {
        s.text_animators.clear();
        add_animator(s, TextAnimKind::Arc);
        CHECK_FALSE(show.text(show.at(s, 0.5)).effects.anim.pieces);
    }
}

TEST_CASE("文字分解: 文字ごとの動きとパーツごとの動きを重ねられる (M2-84)") {
    Shown show;
    Scene s = text_scene("iO");
    add_delay(s);
    TextAnimator& whole = add_animator(s, TextAnimKind::Delay, "a2");
    whole.by_letter = true;
    whole.position = {0.0f, 30.0f, 0.0f};
    whole.rotation = {0.0f, 0.0f, 180.0f};
    const Scene shown = show.at(s, 0.5);
    const Object& o = show.text(shown);
    REQUIRE(o.effects.anim.pieces);
    REQUIRE(o.effects.anim.layers.size() == 2);
    CHECK(o.effects.anim.layers[0].delay_params.pieces.on);
    CHECK_FALSE(o.effects.anim.layers[1].delay_params.pieces.on);
    const auto shape = show.builder.get(o, ShapeQuality::Final, show.fonts, &shown);
    const text3d::AnimatedTextMesh moved = animate_text(*shape->mesh, shape->text, o.effects.anim);
    REQUIRE(shape->mesh->glyphs.size() == 3);
    // i の 2 つのパーツは、右へ 50・45 px 動いてから、文字の中心のまわりに半回転して 30 px 下がる
    const Vec3 center = shape->mesh->glyphs[0].letter_center;
    std::size_t at = 0;
    for (std::size_t k = 0; k < 2; ++k) {
        CAPTURE(k);
        const text3d::ExtrudedGlyph& g = shape->mesh->glyphs[k];
        const Vec3 p = (g.walls.empty() ? g.caps : g.walls).front().pos;
        const Vec3 q = moved.triangles[at].pos;
        CHECK(q.x == doctest::Approx(2.0f * center.x - (p.x + (k == 0 ? 50.0f : 45.0f))).epsilon(0.001));
        CHECK(q.y == doctest::Approx(2.0f * center.y - p.y + 30.0f).epsilon(0.001));
        at += g.walls.size() + g.caps.size();
    }
}

TEST_CASE("文字分解: オンにしただけでは、形も鍵も変わらない。動かない段があっても頂点は同じ (M2-84)") {
    Shown show;
    Scene on = text_scene("iOX");
    Scene off = on;
    off.objects[0].pieces = {};
    const auto request = [&](const Scene& s) {
        const Scene shown = show.at(s, 0.0);
        return make_text_shape_request(show.text(shown), ShapeQuality::Final);
    };
    CHECK(request(on).key == request(off).key);  // 文字アニメが無い
    add_animator(on, TextAnimKind::Delay);
    add_animator(off, TextAnimKind::Delay);
    CHECK(request(on).key != request(off).key);
    const Scene a = show.at(on, 0.0), b = show.at(off, 0.0);
    const auto x = show.builder.get(show.text(a), ShapeQuality::Final, show.fonts, &a), y = show.builder.get(show.text(b), ShapeQuality::Final, show.fonts, &b);
    CHECK(x->mesh->glyphs.size() == 4);
    CHECK(y->mesh->glyphs.size() == 3);
    const auto corners = [](const text3d::TextMesh& m) {
        std::vector<std::array<int, 3>> out;
        for (const text3d::ExtrudedGlyph& g : m.glyphs) {
            for (const text3d::TriangleList* list : {&g.walls, &g.caps}) {
                for (const text3d::MeshVertex& v : *list) out.push_back({static_cast<int>(std::lround(v.pos.x * 100.0f)), static_cast<int>(std::lround(v.pos.y * 100.0f)), static_cast<int>(std::lround(v.pos.z * 100.0f))});
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    };
    CHECK(corners(*x->mesh) == corners(*y->mesh));
    SUBCASE("大きさ・動き・順番だけを変えても、同じ分け方の形を使う") {
        const std::string key = request(on).key;
        on.objects[0].pieces.order = text3d::PieceOrder::Random;
        on.objects[0].pieces.restart = true;
        on.text_animators[0].delay = 0.3f;
        CHECK(request(on).key == key);
        on.objects[0].pieces.letter_borders = true;
        CHECK(request(on).key != key);
    }
}

TEST_CASE("文字分解: 同じ文字列・同じ設定の文字を 100 個置いても、形と表は 1 回だけ作る (M2-84)") {
    Scene s = text_scene("iXO");
    s.objects[0].borders = {Border{}, Border{}};
    add_delay(s);
    for (int i = 1; i < 100; ++i) {
        Object o = s.objects[0];
        o.id = "t" + std::to_string(i);
        TextAnimator a = s.text_animators[0];
        a.id = "b" + std::to_string(i);
        a.object = o.id;
        a.delay = 0.01f * static_cast<float>(i);  // 動きは違ってよい
        s.objects.push_back(std::move(o));
        s.text_animators.push_back(std::move(a));
    }
    CurveFactory fonts;
    PieceCache pieces;
    SharedShapeCache shared;
    ShapeBuilder builder(&shared);
    for (const double t : {0.4, 0.1}) {
        Scene shown = evaluate(s, t);
        compose_scene_texts(shown, t);
        apply_text_animators(s, t, shown, [&](const Object& o) { return pieces.get(o, fonts); });
        for (const Object& o : shown.objects) {
            const std::shared_ptr<const BuiltShape> shape = builder.get(o, ShapeQuality::Final, fonts, &shown);
            REQUIRE(shape);
            CHECK(shape->mesh->glyphs.size() == 4);  // i の 2 つ・X・O
        }
    }
    CHECK(builder.built == 1);
    CHECK(pieces.split_glyphs == 3);
}

TEST_CASE("文字分解: 視点の線は、動いているパーツの所に出て、その中を押すと選べる (M2-84)") {
    Shown show;
    Scene s = text_scene("iO");
    SUBCASE("文字アニメなし (文字ごとの形)") {}
    SUBCASE("パーツごとに動いている") { add_delay(s); }
    const Scene shown = show.at(s, 0.5);
    const Object& o = show.text(shown);
    const auto shape = show.builder.get(o, ShapeQuality::Final, show.fonts, &shown);
    const auto table = show.pieces.get(o, show.fonts);
    const std::vector<PieceOutline> lines = piece_outlines(*shape->mesh, *table);
    REQUIRE(lines.size() == 3);
    CHECK(lines[0].ref == PieceRef{0, 0});
    CHECK(lines[1].ref == PieceRef{0, 1});
    CHECK(lines[2].ref == PieceRef{1, 0});
    CHECK(lines[2].contours.size() == 2);  // 穴も
    const FrameCamera camera = make_frame_camera(nullptr, 800.0f, 600.0f, 600.0f);
    const std::vector<ScreenPiece> screen = screen_pieces(shown, o, *shape->mesh, shape->text, lines, camera, 800.0f, 600.0f);
    REQUIRE(screen.size() == 3);
    const auto middle = [&](std::size_t k) {
        Vec2 lo{1e30f, 1e30f}, hi{-1e30f, -1e30f};
        for (const Vec2 p : screen[k].contours[0]) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
        }
        return (lo + hi) * 0.5f;
    };
    CHECK(pick_piece(screen, middle(0)) == PieceRef{0, 0});
    CHECK(pick_piece(screen, middle(1)) == PieceRef{0, 1});
    CHECK_FALSE(pick_piece(screen, middle(2)));  // 輪の穴
    CHECK_FALSE(pick_piece(screen, Vec2{2.0f, 2.0f}));
    // 点は棒より上。動いていれば、先に動く点の方が右にある (ふだんは同じ所)
    CHECK(middle(0).y < middle(1).y);
    if (s.text_animators.empty()) CHECK(middle(0).x == doctest::Approx(middle(1).x).epsilon(0.001));
    else CHECK(middle(0).x > middle(1).x + 1.0f);
}

TEST_CASE("文字分解: ダイアログと同じ 1 段の文字アニメにも効く (M2-84)") {
    Shown show;
    Scene s = text_scene("iO");
    Object& o = s.objects[0];
    o.style.anim.enabled = true;
    o.style.anim.unit = text3d::AnimUnit::CharactersExcludingSpaces;
    REQUIRE(s.text_animators.empty());
    Scene shown = show.at(s, 0.1);
    CHECK(show.text(shown).effects.anim.params.pieces.on);
    CHECK_FALSE(show.text(shown).effects.anim.params.pieces.border_last);
    o.style.anim.duration = -1.0f;  // 退場
    shown = show.at(s, 4.9);
    CHECK(show.text(shown).effects.anim.params.pieces.border_last);  // 退場では、縁取りは最後のパーツと一緒
}

TEST_CASE("文字分解: くり抜き・合体に使っている文字では使えない (M2-84)") {
    Shown show;
    Scene s = text_scene("iO");
    add_delay(s);
    CHECK(text_pieces_problem(s, s.objects[0]) == nullptr);
    Object box;
    box.id = "b";
    box.type = ObjectType::Shape;
    s.objects.push_back(box);
    CHECK(text_pieces_problem(s, s.objects[1]) != nullptr);
    Deformer cut = make_deformer(DeformType::Boolean);
    cut.id = "d1";
    s.objects[0].deforms.push_back(cut);
    REQUIRE(s.objects[0].deforms[0].combines());
    CHECK(text_pieces_problem(s, s.objects[0]) != nullptr);
    CHECK_FALSE(show.text(show.at(s, 0.5)).effects.anim.pieces);
}

TEST_CASE("文字分解: 保存・キー・先読みの鍵 (M2-84)") {
    Scene s = text_scene("iOi");
    Object& o = s.objects[0];
    CHECK(write_scene_compact(s).find("\"pieces\":{\"enabled\":true}") != std::string::npos);
    TextPieces& p = o.pieces;
    p.order = text3d::PieceOrder::Large;
    p.restart = p.letter_pivot = p.letter_borders = true;
    p.merge = 12.5f;
    p.text = "iOi";
    p.letters = {{0, {0, 0}}, {2, {1, 0}}};
    o.part = text3d::TextPart{};
    o.part->pieces = {9, 3, 4, 5, 6};
    o.part->border_step = 3;
    add_animator(s, TextAnimKind::Wave).by_letter = true;
    REQUIRE(set_key(s, "t.pieces.merge", 1.0, std::vector<float>{20.0f}, 0.001) >= 0);
    s.next_id = 2;
    const std::string json = write_scene_compact(s);
    Scene read;
    const LoadResult loaded = parse_scene(json, read);
    CHECK(loaded.ok);
    CHECK(loaded.warnings.empty());
    CHECK(write_scene_compact(read) == json);
    const Object& back = *find_object(read, "t");
    CHECK(back.pieces.enabled);
    CHECK(back.pieces.order == text3d::PieceOrder::Large);
    CHECK(back.pieces.restart);
    CHECK(back.pieces.letter_pivot);
    CHECK(back.pieces.letter_borders);
    CHECK(back.pieces.merge == 12.5f);
    REQUIRE(back.pieces.letters.size() == 2);
    CHECK(back.pieces.letters[1].groups == std::vector<int>{1, 0});
    REQUIRE(back.part);
    CHECK(back.part->pieces == o.part->pieces);
    CHECK(back.part->border_step == 3);
    CHECK(read.text_animators[0].by_letter);
    CHECK(evaluate(read, 1.0).objects[0].pieces.merge == 20.0f);

    Scene plain = text_scene("iOi");
    plain.objects[0].pieces = {};
    CHECK(write_scene_compact(plain).find("pieces") == std::string::npos);
    CHECK(write_scene_compact(plain).find("by_letter") == std::string::npos);
}

TEST_CASE("パーツずつに分解: 文字ごとのグループの中に、1 つずつの押し出し (M2-84)") {
    CurveFactory fonts;
    Scene s = text_scene("iO\nX");
    Object& o = s.objects[0];
    o.pieces.enabled = false;
    o.transform.position = {40.0f, -20.0f, 60.0f};
    o.bevel.width = 2.0f;
    REQUIRE(set_key(s, "t.text.depth", 0.0, std::vector<float>{20.0f}, 0.001) >= 0);
    REQUIRE(set_key(s, "t.text.depth", 1.0, std::vector<float>{60.0f}, 0.001) >= 0);
    REQUIRE(set_key(s, "t.position", 1.0, std::vector<float>{80.0f, 0.0f, 0.0f}, 0.001) >= 0);
    const Scene before = s;
    CHECK(text_split_problem(s, o, TextSplit::Pieces) == nullptr);
    const TextSplitResult r = split_text(s, "t", TextSplit::Pieces, 0.0, {}, fonts);
    REQUIRE(r.ok);
    REQUIRE(r.parts.size() == 4);  // i が 2 つ、O、X (重なった 2 画は 1 つ)
    REQUIRE(r.groups.size() == 1);  // 1 つだけの文字は、グループにしない
    CHECK(find_object(s, "t")->type == ObjectType::Empty);
    const Object& group = *find_object(s, r.groups[0]);
    CHECK(group.type == ObjectType::Empty);
    CHECK(group.name == "i");
    CHECK(group.parent == "t");
    const Object &dot = *find_object(s, r.parts[0]), &stem = *find_object(s, r.parts[1]), &ring = *find_object(s, r.parts[2]), &cross = *find_object(s, r.parts[3]);
    CHECK(dot.parent == group.id);
    CHECK(stem.parent == group.id);
    CHECK(ring.parent == "t");
    CHECK(dot.name == "i 1");
    CHECK(stem.name == "i 2");
    CHECK(ring.name == "O");
    CHECK(s.objects[1].id == group.id);  // 一覧の並び: グループ、その中身、次の文字
    CHECK(s.objects[2].id == dot.id);
    CHECK(s.objects[4].id == ring.id);
    CHECK(dot.extrude.path.size() == 1);
    CHECK(ring.extrude.path.size() == 2);  // 穴も一緒
    CHECK(cross.extrude.path.size() == 1);
    CHECK(dot.transform.position.y < stem.transform.position.y);
    // 奥行きのキーは、どのパーツにも。位置のキーは元のグループに
    CHECK(std::count_if(s.animation.begin(), s.animation.end(), [](const Track& t) { return t.target.ends_with(".extrude.size"); }) == 4);
    CHECK(std::count_if(s.animation.begin(), s.animation.end(), [](const Track& t) { return t.target == "t.position"; }) == 1);
    Scene read;
    CHECK(parse_scene(write_scene_compact(s), read).warnings.empty());

    // 全部のパーツを合わせた範囲が、分ける前と同じ
    for (const double t : {0.0, 1.0}) {
        CAPTURE(t);
        const auto bounds = [&](const Scene& scene) {
            const Scene shown = evaluate(scene, t);
            ShapeBuilder builder;
            text3d::Bounds all{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
            float area = 0.0f;
            for (const Object& x : shown.objects) {
                if (!has_shape(x)) continue;
                const auto shape = builder.get(x, ShapeQuality::Final, fonts, &shown);
                REQUIRE(shape);
                const text3d::Mat4 world = world_matrix(shown, x);
                for (const text3d::ExtrudedGlyph& g : shape->mesh->glyphs) {
                    for (const text3d::TriangleList* list : {&g.walls, &g.caps}) {
                        for (std::size_t i = 0; i < list->size(); ++i) {
                            const Vec3 a = (*list)[i].pos;
                            const text3d::Vec4 v = world * text3d::Vec4{a.x, a.y, a.z, 1.0f};
                            all.min = {std::min(all.min.x, v.x), std::min(all.min.y, v.y), std::min(all.min.z, v.z)};
                            all.max = {std::max(all.max.x, v.x), std::max(all.max.y, v.y), std::max(all.max.z, v.z)};
                            if (i % 3 == 2) area += text3d::length(text3d::cross((*list)[i - 1].pos - (*list)[i - 2].pos, a - (*list)[i - 2].pos)) * 0.5f;
                        }
                    }
                }
            }
            return std::pair(all, area);
        };
        const auto [b0, area0] = bounds(before);
        const auto [b1, area1] = bounds(s);
        CHECK(text3d::length(b0.min - b1.min) < 0.1f);
        CHECK(text3d::length(b0.max - b1.max) < 0.1f);
        CHECK(area1 == doctest::Approx(area0).epsilon(0.01));
    }
}

TEST_CASE("パーツずつに分解: 1 文字だけ・手直し・縁取り・分けられないとき (M2-84)") {
    CurveFactory fonts;
    SUBCASE("1 文字だけなら、元の文字のグループにそのまま入れる") {
        Scene s = text_scene("i");
        const TextSplitResult r = split_text(s, "t", TextSplit::Pieces, 0.0, {}, fonts);
        REQUIRE(r.ok);
        CHECK(r.parts.size() == 2);
        CHECK(r.groups.empty());
        CHECK(find_object(s, r.parts[0])->parent == "t");
    }
    SUBCASE("パーツが 1 つだけなら分けない") {
        Scene s = text_scene("O");
        const TextSplitResult r = split_text(s, "t", TextSplit::Pieces, 0.0, {}, fonts);
        CHECK_FALSE(r.ok);
        CHECK_FALSE(r.error.empty());
        CHECK(s.objects.size() == 1);
    }
    SUBCASE("手でまとめた組のまま。文字分解がオフなら使わない") {
        Scene s = text_scene("ii");
        s.objects[0].pieces.text = "ii";
        s.objects[0].pieces.letters = {{0, {0, 0}}};
        Scene off = s;
        off.objects[0].pieces.enabled = false;
        const TextSplitResult r = split_text(s, "t", TextSplit::Pieces, 0.0, {}, fonts);
        REQUIRE(r.parts.size() == 3);
        CHECK(find_object(s, r.parts[0])->extrude.path.size() == 2);
        CHECK(find_object(s, r.parts[0])->name == "i");
        CHECK(split_text(off, "t", TextSplit::Pieces, 0.0, {}, fonts).parts.size() == 4);
    }
    SUBCASE("重なる縁取りは、違う奥行きになる") {
        Scene s = text_scene("ii");
        Border b;
        b.width = 12.0f;
        s.objects[0].borders = {b};
        const TextSplitResult r = split_text(s, "t", TextSplit::Pieces, 0.0, {}, fonts);
        REQUIRE(r.parts.size() == 4);
        std::vector<int> steps;
        for (const std::string& id : r.parts) steps.push_back(find_object(s, id)->part->border_step);
        CHECK(steps == std::vector<int>{0, 3, 2, 4});
        ShapeBuilder builder;
        std::vector<float> back;
        for (const std::string& id : r.parts) back.push_back(builder.get(*find_object(s, id), ShapeQuality::Final, fonts, &s)->mesh->bounds.max.z);
        std::sort(back.begin(), back.end());
        for (std::size_t i = 1; i < back.size(); ++i) CHECK(back[i] - back[i - 1] > text3d::kPieceBorderGap * 0.5f - 0.01f);
    }
}

TEST_CASE("分解: 文字分解をオンにした文字を1文字ずつに分けても、パーツの順番が同じ (M2-84)") {
    for (const TextAnimKind kind : {TextAnimKind::Entrance, TextAnimKind::Delay, TextAnimKind::Wiggle, TextAnimKind::Wave, TextAnimKind::Scatter, TextAnimKind::Range, TextAnimKind::Typewriter}) {
        for (const text3d::AnimOrder order : {text3d::AnimOrder::Forward, text3d::AnimOrder::Reverse, text3d::AnimOrder::CenterOut, text3d::AnimOrder::OutsideIn}) {
            for (const bool restart : {false, true}) {
                CAPTURE(static_cast<int>(kind));
                CAPTURE(static_cast<int>(order));
                CAPTURE(restart);
                Scene s = text_scene("iO iX");
                s.objects[0].pieces.restart = restart;
                s.objects[0].pieces.text = "iO iX";
                s.objects[0].pieces.letters = {{3, {0, 0}}};
                if (kind == TextAnimKind::Delay) add_delay(s);
                else add_animator(s, kind);
                s.text_animators[0].order = order;
                Scene parts = s;
                CurveFactory fonts;
                const TextSplitResult r = split_text(parts, "t", TextSplit::Letters, 0.0, {}, fonts);
                REQUIRE(r.ok);
                REQUIRE(r.parts.size() == 4);
                CHECK(find_object(parts, r.parts[2])->pieces.letters.size() == 1);
                for (const double t : {0.1, 0.6}) {
                    CAPTURE(t);
                    Shown show;
                    const auto centers = [&](const Scene& scene) {
                        const Scene shown = show.at(scene, t);
                        std::vector<Vec3> out;
                        for (const Object& o : shown.objects) {
                            if (!has_shape(o)) continue;
                            const auto shape = show.builder.get(o, ShapeQuality::Final, show.fonts, &shown);
                            const text3d::AnimatedTextMesh moved = animate_text(*shape->mesh, shape->text, o.effects.anim);
                            const text3d::Mat4 world = world_matrix(shown, o);
                            std::vector<Vec3> sum(8);
                            std::vector<int> count(8);
                            for (const text3d::MeshVertex& v : moved.triangles) {
                                const auto k = static_cast<std::size_t>(v.letter % 8);
                                const text3d::Vec4 p = world * text3d::Vec4{v.pos.x, v.pos.y, v.pos.z, 1.0f};
                                sum[k] = sum[k] + Vec3{p.x, p.y, p.z};
                                ++count[k];
                            }
                            for (std::size_t k = 0; k < sum.size(); ++k) {
                                if (count[k] > 0) out.push_back(sum[k] * (1.0f / static_cast<float>(count[k])));
                            }
                        }
                        return out;
                    };
                    const std::vector<Vec3> a = centers(s), b = centers(parts);
                    REQUIRE(a.size() == b.size());
                    for (std::size_t k = 0; k < a.size(); ++k) {
                        CAPTURE(k);
                        CHECK(text3d::length(a[k] - b[k]) < 0.1f);
                    }
                }
            }
        }
    }
}
