// M2-10 文字ごとのカーニング: シーンデータに文字の番号ごとのずれ (横・縦) を持ち、キーも打てる。
// 文字列が変わったら、変わった所より後ろの番号をずらして合わせる
#include <doctest.h>

#include <map>
#include <memory>
#include <string>

#include "camera_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/kerning.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/text_look.hpp"

using namespace scene3d;

namespace {

// 文字は大きさに比例した正方形 (test_shape.cpp と同じ)
class SquareFactory : public GlyphSourceFactory {
public:
    class Source : public text3d::GlyphSource {
    public:
        explicit Source(float size) : size_(size) {}
        text3d::FontMetrics metrics() override { return {size_ * 0.8f, size_ * 0.2f, 0.0f}; }
        const text3d::GlyphData& glyph(char32_t c) override {
            auto it = cache_.find(c);
            if (it != cache_.end()) return it->second;
            text3d::GlyphData d;
            d.advance = size_;
            const float s = size_ * 0.6f, y = -size_ * 0.7f;
            if (c != U' ') d.outline.contours = {{{0.0f, y}, {s, y}, {s, y + s}, {0.0f, y + s}}};
            return cache_.emplace(c, d).first->second;
        }

    private:
        float size_;
        std::map<char32_t, text3d::GlyphData> cache_;
    };
    std::unique_ptr<text3d::GlyphSource> open(std::string_view, float size, float) override {
        return std::make_unique<Source>(size);
    }
};

Object text_object(std::string id, std::string str) {
    Object o;
    o.id = std::move(id);
    o.type = ObjectType::Text;
    o.text.string = std::move(str);
    o.text.font = "テスト";
    o.text.size = 100.0f;
    o.text.depth = 20.0f;
    return o;
}

Kerning kerning_for(std::u32string_view text, std::initializer_list<LetterKern> letters) {
    Kerning k;
    k.text = kerning_text(text);
    k.letters = letters;
    return k;
}

int index_of(const Kerning& k, const std::string& id) {
    for (const LetterKern& l : k.letters) {
        if (l.id == id) return l.index;
    }
    return -1;
}

}  // namespace

TEST_CASE("カーニング: 文字列が変わったら変わった所より後ろの番号をずらす (M2-10)") {
    const Kerning base = kerning_for(U"ABCDE", {{"k1", 1, 5.0f, 0.0f}, {"k2", 3, -5.0f, 2.0f}});

    SUBCASE("前に足すと後ろはずれる") {
        Kerning k = base;
        CHECK(remap_kerning(k, U"xxABCDE").empty());
        CHECK(index_of(k, "k1") == 3);
        CHECK(index_of(k, "k2") == 5);
        CHECK(k.text == "xxABCDE");
    }
    SUBCASE("間に足すと、その後ろだけずれる") {
        Kerning k = base;
        remap_kerning(k, U"ABCxDE");
        CHECK(index_of(k, "k1") == 1);
        CHECK(index_of(k, "k2") == 4);
    }
    SUBCASE("同じ数の文字を打ち替えたら番号はそのまま") {
        Kerning k = base;
        remap_kerning(k, U"AXCYE");
        CHECK(index_of(k, "k1") == 1);
        CHECK(index_of(k, "k2") == 3);
    }
    SUBCASE("消した文字のカーニングは消える") {
        Kerning k = base;
        const std::vector<std::string> dropped = remap_kerning(k, U"ABCE");
        REQUIRE(dropped.size() == 1);
        CHECK(dropped[0] == "k2");
        CHECK(index_of(k, "k1") == 1);
        CHECK(k.letters.size() == 1);
    }
    SUBCASE("前を消すと後ろは前へ") {
        Kerning k = base;
        remap_kerning(k, U"BCDE");
        CHECK(index_of(k, "k1") == 0);
        CHECK(index_of(k, "k2") == 2);
    }
    SUBCASE("同じ文字列なら何もしない") {
        Kerning k = base;
        CHECK(remap_kerning(k, U"ABCDE").empty());
        CHECK(index_of(k, "k2") == 3);
    }
    SUBCASE("文字列を覚えていなければ番号はそのまま (文字の数を越えるものだけ消す)") {
        Kerning k = base;
        k.text.clear();
        remap_kerning(k, U"ABC");
        CHECK(index_of(k, "k1") == 1);
        CHECK(index_of(k, "k2") == -1);
        CHECK(k.text == "ABC");
    }
}

TEST_CASE("カーニング: 横は行の終わりまで足し合わせ、縦はその文字だけ (M2-10)") {
    const Kerning k = kerning_for(U"AB\nCD", {{"k1", 1, 10.0f, 3.0f}, {"k2", 4, -4.0f, 0.0f}});
    const std::vector<text3d::Offset3> o = kerning_offsets(k, U"AB\nCD");
    REQUIRE(o.size() == 5);
    CHECK(o[0].x == 0.0f);
    CHECK(o[1].x == 10.0f);
    CHECK(o[1].y == 3.0f);
    CHECK(o[2].x == 0.0f);  // 改行で戻る
    CHECK(o[3].x == 0.0f);
    CHECK(o[4].x == -4.0f);
    CHECK(o[4].y == 0.0f);
    // ずれが無ければ空。文字列が違えば番号を合わせてから
    CHECK(kerning_offsets(kerning_for(U"AB", {{"k1", 0, 0.0f, 0.0f}}), U"AB").empty());
    const std::vector<text3d::Offset3> shifted = kerning_offsets(k, U"xAB\nCD");
    REQUIRE(shifted.size() == 6);
    CHECK(shifted[1].x == 0.0f);
    CHECK(shifted[2].x == 10.0f);
}

TEST_CASE("カーニング: 形の文字をずらし、鍵も変わる (M2-10)") {
    SquareFactory f;
    ShapeBuilder b;
    Object plain = text_object("o1", "ABC");
    Object kerned = text_object("o2", "ABC");
    kerned.kerning = kerning_for(U"ABC", {{"k1", 1, 30.0f, -12.0f}});
    const TextShapeRequest pr = make_text_shape_request(plain, ShapeQuality::Final);
    const TextShapeRequest kr = make_text_shape_request(kerned, ShapeQuality::Final);
    CHECK(pr.offsets.empty());
    REQUIRE(kr.offsets.size() == 3);
    CHECK(kr.key != pr.key);
    auto ps = b.get(plain, ShapeQuality::Final, f);
    auto ks = b.get(kerned, ShapeQuality::Final, f);
    REQUIRE(ps->mesh->glyphs.size() == 3);
    REQUIRE(ks->mesh->glyphs.size() == 3);
    const auto& pg = ps->mesh->glyphs;
    const auto& kg = ks->mesh->glyphs;
    CHECK(kg[0].center.x == doctest::Approx(pg[0].center.x));
    CHECK(kg[1].center.x == doctest::Approx(pg[1].center.x + 30.0f));
    CHECK(kg[2].center.x == doctest::Approx(pg[2].center.x + 30.0f));  // 後ろの文字も
    CHECK(kg[1].center.y == doctest::Approx(pg[1].center.y - 12.0f));
    CHECK(kg[2].center.y == doctest::Approx(pg[2].center.y));  // 縦はその文字だけ
    // 制御文字 <p> のずれにも足す
    Object tagged = text_object("o3", "A<p0,0,10>BC");
    tagged.kerning = kerning_for(U"ABC", {{"k1", 2, 5.0f, 0.0f}});
    const TextShapeRequest tr = make_text_shape_request(tagged, ShapeQuality::Final);
    REQUIRE(tr.offsets.size() == 3);
    CHECK(tr.offsets[1].z == 10.0f);
    CHECK(tr.offsets[2].x == 5.0f);
    CHECK(tr.offsets[2].z == 10.0f);
}

TEST_CASE("カーニング: キーを打てる (kern.<id>) (M2-10)") {
    Scene s = test::stage_without_camera();
    Object o = text_object("o1", "ABC");
    o.kerning = kerning_for(U"ABC", {{"k1", 1, 0.0f, 0.0f}});
    s.objects.push_back(o);
    const PropertyInfo info = property_info(s, "o1.kern.k1");
    CHECK(info.dims == 2);
    CHECK(info.affects_shape);
    CHECK(property_info(s, "o1.kern.k9").dims == 0);
    const std::vector<std::string> all = list_properties(s);
    CHECK(std::find(all.begin(), all.end(), "o1.kern.k1") != all.end());
    const float a[2] = {0.0f, 0.0f}, c[2] = {20.0f, -6.0f};
    set_key(s, "o1.kern.k1", 0.0, a, 1e-6);
    set_key(s, "o1.kern.k1", 1.0, c, 1e-6);
    const Scene mid = evaluate(s, 0.5);
    const LetterKern* l = find_kern(find_object(mid, "o1")->kerning, 1);
    REQUIRE(l);
    CHECK(l->x == doctest::Approx(10.0f));
    CHECK(l->y == doctest::Approx(-3.0f));
    CHECK(validate(s).empty());

    // 画面で動かすと、キーのある値はキーを置く
    Scene before = evaluate(s, 1.0);
    Scene after = before;
    find_kern(const_cast<Object*>(find_object(after, "o1"))->kerning, 1)->x = 40.0f;
    const Scene edited = apply_edit(s, before, after, 1.0, 1e-6);
    CHECK(find_kern(find_object(evaluate(edited, 1.0), "o1")->kerning, 1)->x == doctest::Approx(40.0f));
    CHECK(find_kern(find_object(evaluate(edited, 0.0), "o1")->kerning, 1)->x == doctest::Approx(0.0f));

    // 消した文字のキーは prune_animation で消える
    Object& t = *const_cast<Object*>(find_object(s, "o1"));
    remap_kerning(t.kerning, U"AC");
    CHECK(t.kerning.letters.empty());
    CHECK(prune_animation(s) == 1);
}

TEST_CASE("カーニング: 保存して読み込む (ダイアログの文字の項目も) (M2-10)") {
    Scene s = test::stage_without_camera();
    Object o = text_object("o1", "ABC");
    o.kerning = kerning_for(U"ABC", {{"k1", 0, 1.5f, 0.0f}, {"k3", 2, 0.0f, -2.0f}});
    s.objects.push_back(o);
    Object slot;
    slot.id = kTextObjectId;
    slot.type = ObjectType::Text;
    slot.kerning = kerning_for(U"あいう", {{"k1", 1, 7.0f, 0.0f}});
    s.objects.push_back(slot);
    Scene back;
    REQUIRE(parse_scene(write_scene(s), back).ok);
    const Kerning& k = find_object(back, "o1")->kerning;
    CHECK(k.text == "ABC");
    REQUIRE(k.letters.size() == 2);
    CHECK(k.letters[1].id == "k3");
    CHECK(k.letters[1].index == 2);
    CHECK(k.letters[1].y == -2.0f);
    const Kerning& tk = find_object(back, kTextObjectId)->kerning;
    CHECK(tk.text == "あいう");
    REQUIRE(tk.letters.size() == 1);
    CHECK(tk.letters[0].x == 7.0f);
    // カーニングの無い文字は書かない
    Scene none = test::stage_without_camera();
    none.objects.push_back(text_object("o1", "ABC"));
    CHECK(write_scene(none).find("kerning") == std::string::npos);

    // id が重なる・番号が重なるもの
    const std::string json = R"({"format":6,"objects":[{"id":"o1","type":"text","text":{"string":"AB"},)"
                             R"("kerning":{"text":"AB","letters":[{"id":"k1","index":0,"x":1},{"id":"k1","index":1,"x":2},)"
                             R"({"id":"k5","index":1,"x":3}]}}]})";
    Scene odd;
    const LoadResult r = parse_scene(json, odd);
    REQUIRE(r.ok);
    const Kerning& ok = find_object(odd, "o1")->kerning;
    REQUIRE(ok.letters.size() == 2);
    CHECK(ok.letters[0].id == "k1");
    CHECK(ok.letters[1].id == "k2");
    CHECK(ok.letters[1].x == 2.0f);
    CHECK_FALSE(r.warnings.empty());
}

TEST_CASE("カーニング: ダイアログの文字はシーンデータのカーニングを使い、番号を今の文字列に合わせる (M2-10)") {
    Scene stage = test::stage_without_camera();
    Object slot;
    slot.id = kTextObjectId;
    slot.type = ObjectType::Text;
    slot.kerning = kerning_for(U"AB", {{"k1", 1, 9.0f, 0.0f}});
    stage.objects.push_back(slot);
    TextLook look;
    look.text.string = "xAB";
    look.text.font = "テスト";
    const Scene s = compose_text_scene(stage, look);
    const Object* t = find_object(s, kTextObjectId);
    REQUIRE(t);
    REQUIRE(t->kerning.letters.size() == 1);
    CHECK(t->kerning.letters[0].index == 2);
    CHECK(t->kerning.text == "xAB");
}

TEST_CASE("カーニング: 視点で文字を選ぶ (縁取りは除く) と、文字の外接直方体 (M2-10)") {
    SquareFactory f;
    ShapeBuilder b;
    Scene s = test::stage_without_camera();
    Object o = text_object("o1", "A BC");
    o.borders.push_back(Border{});
    o.borders.back().width = 6.0f;
    s.objects.push_back(o);
    const auto shape = b.get(o, ShapeQuality::Final, f);
    const text3d::TextMesh& mesh = *shape->mesh;
    REQUIRE(mesh.glyphs.size() == 3);  // 空白は形が無い
    const std::optional<text3d::Bounds> c = letter_bounds(mesh, 3);
    REQUIRE(c);
    CHECK_FALSE(letter_bounds(mesh, 1));  // 空白
    CHECK(c->max.x - c->min.x == doctest::Approx(60.0f));
    const FrameCamera cam = make_frame_camera(nullptr, 1280.0f, 720.0f, 720.0f);
    const auto screen = [&](Vec3 p) { return text3d::project_to_screen(cam.view_proj, p, 1280.0f, 720.0f); };
    const Vec3 mid = (c->min + c->max) * 0.5f;
    const text3d::ScreenPoint at = screen(mid);
    CHECK(pick_letter(s, *find_object(s, "o1"), mesh, cam, 1280.0f, 720.0f, at.x, at.y) == 3);
    // 文字の外 (縁取りだけの所) は当たらない
    const text3d::ScreenPoint edge = screen({c->max.x + 4.0f, mid.y, mid.z});
    CHECK(pick_letter(s, *find_object(s, "o1"), mesh, cam, 1280.0f, 720.0f, edge.x, edge.y) == -1);
}

TEST_CASE("カーニング: 選んだ文字を動かす (横は行ごとに一番前の文字に) (M2-10)") {
    const std::u32string text = U"ABCD\r\nEF";
    Kerning k;
    k.text = kerning_text(text);
    const int picked[] = {3, 1, 7, 6};
    move_letters(k, picked, text, 10.0f, -2.0f);
    const std::vector<text3d::Offset3> o = kerning_offsets(k, text);
    REQUIRE(o.size() == text.size());
    CHECK(o[0].x == 0.0f);
    CHECK(o[1].x == 10.0f);  // 選んだ文字はどれも 10 動く
    CHECK(o[3].x == 10.0f);
    CHECK(o[6].x == 10.0f);  // 次の行も
    CHECK(o[7].x == 10.0f);
    CHECK(o[1].y == -2.0f);
    CHECK(o[2].y == 0.0f);
    CHECK(o[3].y == -2.0f);
    CHECK(o[7].y == -2.0f);
    CHECK(k.letters.size() == 4);
}
