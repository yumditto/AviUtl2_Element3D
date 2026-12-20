#include <doctest.h>

#include <limits>
#include <map>
#include <memory>
#include <string>

#include "scene3d/shape.hpp"
#include "shape_string_maker.hpp"

using namespace scene3d;
using text3d::Contour;
using text3d::GlyphData;

namespace {

Contour square(float x, float y, float s) { return {{x, y}, {x + s, y}, {x + s, y + s}, {x, y + s}}; }

// 何を開いたか数える字形の供給元。文字は大きさに比例した正方形
class FakeFactory : public GlyphSourceFactory {
public:
    class Source : public text3d::GlyphSource {
    public:
        explicit Source(float size) : size_(size) {}
        text3d::FontMetrics metrics() override { return {size_ * 0.8f, size_ * 0.2f, 0.0f}; }
        const GlyphData& glyph(char32_t c) override {
            auto it = cache_.find(c);
            if (it != cache_.end()) return it->second;
            GlyphData d;
            d.advance = size_;
            if (c != U' ') d.outline.contours = {square(0.0f, -size_ * 0.7f, size_ * 0.6f)};
            return cache_.emplace(c, d).first->second;
        }

    private:
        float size_;
        std::map<char32_t, GlyphData> cache_;
    };

    std::unique_ptr<text3d::GlyphSource> open(std::string_view font, float size, float tolerance) override {
        ++opened;
        last_font = std::string(font);
        last_tolerance = tolerance;
        if (font == "無いフォント") return nullptr;
        return std::make_unique<Source>(size);
    }
    int opened = 0;
    std::string last_font;
    float last_tolerance = 0.0f;
};

Object text_object(std::string id, std::string str) {
    Object o;
    o.id = std::move(id);
    o.type = ObjectType::Text;
    o.text.string = std::move(str);
    o.text.font = "テスト";
    o.text.size = 100.0f;
    o.text.depth = 20.0f;
    o.bevel.width = 4.0f;
    o.bevel.depth = 4.0f;
    return o;
}

}  // namespace

TEST_CASE("形: UTF-8 → コードポイント") {
    CHECK(utf8_to_utf32("A大当り") == U"A大当り");
    CHECK(utf8_to_utf32("😀") == U"😀");
    CHECK(utf8_to_utf32("\xE3\x81") == U"�");      // 途中で切れた
    CHECK(utf8_to_utf32("a\xFF" "b") == U"a�" "b");  // 壊れたバイト
}

TEST_CASE("形: 鍵は形に効く値だけで変わる") {
    Object o = text_object("o1", "大当り");
    const std::string base = make_text_shape_request(o, ShapeQuality::Final).key;

    Object moved = o;
    moved.transform.position = {100.0f, 0.0f, 0.0f};  // 位置・質感・名前は形に効かない
    moved.name = "別名";
    moved.materials.front = "m9";
    CHECK(make_text_shape_request(moved, ShapeQuality::Final).key == base);

    for (auto change : std::initializer_list<void (*)(Object&)>{
             [](Object& x) { x.text.string = "大当たり"; },
             [](Object& x) { x.text.font = "別のフォント"; },
             [](Object& x) { x.text.size = 101.0f; },
             [](Object& x) { x.text.depth = 21.0f; },
             [](Object& x) { x.text.letter_spacing = 1.0f; },
             [](Object& x) { x.text.align = text3d::Align::Left; },
             [](Object& x) { x.bevel.width = 5.0f; },
             [](Object& x) { x.bevel.profile = text3d::BevelProfile::Flat; },
             [](Object& x) { x.borders.push_back(Border{}); },
             [](Object& x) { x.bevel.sides = text3d::BevelSides::Both; },
             [](Object& x) { x.bevel.quality = text3d::BevelQuality::Highest; },
             [](Object& x) {
                 x.borders.push_back(Border{});
                 x.border_join = text3d::BorderJoin::Square;
             },
         }) {
        Object c = o;
        change(c);
        CHECK(make_text_shape_request(c, ShapeQuality::Final).key != base);
    }
    CHECK(make_text_shape_request(o, ShapeQuality::Draft).key != base);
}

TEST_CASE("形: 粗い形は曲線とベベルの段数を落とす") {
    Object o = text_object("o1", "A");
    o.bevel.segments = 12;
    const TextShapeRequest fine = make_text_shape_request(o, ShapeQuality::Final);
    const TextShapeRequest draft = make_text_shape_request(o, ShapeQuality::Draft);
    CHECK(fine.params.extrude.bevel.segments == 12);
    CHECK(draft.params.extrude.bevel.segments == kDraftMaxBevelSegments);
    CHECK(draft.curve_tolerance == doctest::Approx(kDraftCurveTolerance));
    CHECK(fine.curve_tolerance < draft.curve_tolerance);
    // 幅か深さが 0 ならベベルなし
    o.bevel.width = 0.0f;
    CHECK(make_text_shape_request(o, ShapeQuality::Final).params.extrude.bevel.sides == text3d::BevelSides::None);
}

TEST_CASE("形: 縁取りの細かい値とベベルの向き・精度") {
    Object o = text_object("o1", "A");
    Border b;
    b.width = 8.0f;
    b.step_back = 4.0f;
    b.thickness = 30.0f;
    b.bevel = 3.0f;
    b.bevel_profile = text3d::BevelProfile::Flat;
    o.borders.push_back(b);
    o.border_join = text3d::BorderJoin::Miter;
    o.bevel.sides = text3d::BevelSides::Both;
    o.bevel.quality = text3d::BevelQuality::Standard;
    const TextShapeRequest r = make_text_shape_request(o, ShapeQuality::Final);
    REQUIRE(r.params.borders.layers.size() == 1);
    const text3d::BorderLayerParams& l = r.params.borders.layers[0];
    CHECK(l.step_back == 4.0f);
    CHECK(l.thickness == 30.0f);
    CHECK(l.join == text3d::BorderJoin::Miter);
    CHECK(l.bevel.sides == text3d::BevelSides::Both);  // 文字のベベルが前後なら縁取りも背面を削る (M2-8。前は前面だけ)
    CHECK(l.bevel.profile == text3d::BevelProfile::Flat);
    CHECK(l.bevel.width == 3.0f);
    CHECK(r.params.extrude.bevel.sides == text3d::BevelSides::Both);
    CHECK(r.curve_tolerance == doctest::Approx(text3d::bevel_quality_curve_tolerance(text3d::BevelQuality::Standard)));
    // 向き「なし」ならベベルなし
    o.bevel.sides = text3d::BevelSides::None;
    CHECK(make_text_shape_request(o, ShapeQuality::Final).params.extrude.bevel.sides == text3d::BevelSides::None);
    // 側面の段: 鍵が変わり、core に渡る
    const std::string before = make_text_shape_request(o, ShapeQuality::Final).key;
    o.borders[0].steps = {3, 4.0f, 2.0f};
    const TextShapeRequest stepped = make_text_shape_request(o, ShapeQuality::Final);
    CHECK(stepped.key != before);
    CHECK(stepped.params.borders.layers[0].steps.count == 3);
    CHECK(stepped.params.borders.layers[0].steps.height == 2.0f);
    o.borders[0].steps.height = 0.0f;  // 高さ 0 は段なし (鍵も元どおり)
    CHECK(make_text_shape_request(o, ShapeQuality::Final).key == before);
}

TEST_CASE("形: おかしな値は丸める") {
    Object o = text_object("o1", "A");
    o.text.size = -5.0f;
    o.text.depth = std::numeric_limits<float>::quiet_NaN();
    {
        Border negative;
        negative.width = -3.0f;
        o.borders.assign(10, negative);
    }
    const TextShapeRequest r = make_text_shape_request(o, ShapeQuality::Final);
    CHECK(r.size > 0.0f);
    CHECK(r.params.extrude.depth == 0.0f);
    CHECK(static_cast<int>(r.params.borders.layers.size()) == text3d::kMaxBorderLayers);
    CHECK(r.params.borders.layers[0].width == 0.0f);
}

TEST_CASE("形: 変わったオブジェクトだけ作り直す") {
    FakeFactory f;
    ShapeBuilder b;
    Scene s;
    s.objects = {text_object("o1", "AB"), text_object("o2", "CD")};
    auto a1 = b.get(s.objects[0], ShapeQuality::Final, f);
    auto a2 = b.get(s.objects[1], ShapeQuality::Final, f);
    REQUIRE(a1);
    REQUIRE(a2);
    CHECK(a1->ok);
    CHECK(a1->mesh->glyphs.size() == 2);
    CHECK(b.built == 2);

    // 位置だけ動かす: 作り直さない (同じものが返る)
    s.objects[0].transform.position.x = 50.0f;
    CHECK(b.get(s.objects[0], ShapeQuality::Final, f) == a1);
    CHECK(b.get(s.objects[1], ShapeQuality::Final, f) == a2);
    CHECK(b.built == 2);

    // o1 の奥行きを変える: o1 だけ作り直し、版が変わる
    s.objects[0].text.depth = 30.0f;
    auto a1b = b.get(s.objects[0], ShapeQuality::Final, f);
    CHECK(a1b != a1);
    CHECK(a1b->version != a1->version);
    CHECK(b.get(s.objects[1], ShapeQuality::Final, f) == a2);
    CHECK(b.built == 3);
}

TEST_CASE("形: 粗い形と本番の形は別に作り置く") {
    FakeFactory f;
    ShapeBuilder b;
    Object o = text_object("o1", "A");
    auto fine = b.get(o, ShapeQuality::Final, f);
    auto draft = b.get(o, ShapeQuality::Draft, f);
    CHECK(f.last_tolerance == doctest::Approx(kDraftCurveTolerance));
    CHECK(fine != draft);
    CHECK(draft->quality == ShapeQuality::Draft);
    // ドラッグを離して本番に戻ると、値が同じなら作り直さない
    CHECK(b.get(o, ShapeQuality::Final, f) == fine);
    CHECK(b.built == 2);
    CHECK(b.last("o1", ShapeQuality::Final) == fine);
    CHECK(b.last("o1", ShapeQuality::Draft) == draft);
    CHECK(b.last("o9", ShapeQuality::Final) == nullptr);
}

TEST_CASE("形: 共有の作り置き (エディタが作った本番の形をメディアオブジェクトが使う)") {
    FakeFactory f;
    SharedShapeCache shared(4);
    ShapeBuilder editor(&shared), media(&shared);
    Object o = text_object("o1", "大当り");
    auto by_editor = editor.get(o, ShapeQuality::Final, f);
    CHECK(f.opened == 1);
    auto by_media = media.get(o, ShapeQuality::Final, f);
    CHECK(by_media == by_editor);
    CHECK(f.opened == 1);
    CHECK(media.built == 0);
    CHECK(media.shared_hits == 1);
    // 粗い形は共有しない
    editor.get(o, ShapeQuality::Draft, f);
    CHECK(shared.size() == 1);
}

TEST_CASE("形: 共有の作り置きは古いものから捨てる") {
    SharedShapeCache c(2);
    for (const char* k : {"a", "b", "c"}) {
        auto s = std::make_shared<BuiltShape>();
        s->key = k;
        c.put(s);
    }
    CHECK(c.size() == 2);
    CHECK(c.find("a") == nullptr);
    CHECK(c.find("b") != nullptr);  // b を使ったので c より新しい
    auto d = std::make_shared<BuiltShape>();
    d->key = "d";
    c.put(d);
    CHECK(c.find("b") != nullptr);
    CHECK(c.find("c") == nullptr);
}

TEST_CASE("形: フォントが無ければ空の形 (ok = false)") {
    FakeFactory f;
    ShapeBuilder b;
    Object o = text_object("o1", "A");
    o.text.font = "無いフォント";
    auto s = b.get(o, ShapeQuality::Final, f);
    REQUIRE(s);
    CHECK_FALSE(s->ok);
    CHECK(s->mesh->empty());
    Object e;
    e.id = "e1";
    CHECK(b.get(e, ShapeQuality::Final, f) == nullptr);  // 空オブジェクトは形なし
}

TEST_CASE("形: シーンから消えたオブジェクトの作り置きを捨てる") {
    FakeFactory f;
    ShapeBuilder b;
    Scene s;
    s.objects = {text_object("o1", "A"), text_object("o2", "B")};
    b.get(s.objects[0], ShapeQuality::Final, f);
    b.get(s.objects[1], ShapeQuality::Final, f);
    s.objects.erase(s.objects.begin());
    b.prune(s);
    CHECK(b.last("o1", ShapeQuality::Final) == nullptr);
    CHECK(b.last("o2", ShapeQuality::Final) != nullptr);
}

TEST_CASE("形: 制御文字 <s> <p> (文字列からタグを除き、大きさ・ずれを形に)") {
    FakeFactory f;
    ShapeBuilder b;
    Object o = text_object("o1", "A<s200>A<s>A");
    const TextShapeRequest req = make_text_shape_request(o, ShapeQuality::Final);
    CHECK(req.text == U"AAA");
    REQUIRE(req.styles.size() == 2);
    CHECK(req.styles[1].size == 200.0f);
    CHECK(req.styles[1].font == "テスト");  // 空欄はオブジェクトのフォント
    CHECK(display_text("A<s200>A<p0,0,30>A") == U"AAA");
    auto s = b.get(o, ShapeQuality::Final, f);
    REQUIRE(s);
    CHECK(s->text == U"AAA");
    CHECK(f.opened == 2);  // 主 + <s200>
    REQUIRE(s->mesh->glyphs.size() == 3);
    CHECK(s->mesh->layout.width == doctest::Approx(400.0f));

    // タグを変えると作り直す。タグなしなら今までと同じ
    Object plain = text_object("o2", "AAA");
    const TextShapeRequest pr = make_text_shape_request(plain, ShapeQuality::Final);
    CHECK(pr.styles.empty());
    CHECK(pr.offsets.empty());
    CHECK(pr.key != req.key);

    Object moved = text_object("o3", "A<p0,0,30>A");
    const TextShapeRequest mr = make_text_shape_request(moved, ShapeQuality::Final);
    REQUIRE(mr.offsets.size() == 2);
    CHECK(mr.offsets[1].z == 30.0f);
    auto ms = b.get(moved, ShapeQuality::Final, f);
    REQUIRE(ms->mesh->glyphs.size() == 2);
    CHECK(ms->mesh->glyphs[1].center.z - ms->mesh->glyphs[0].center.z == doctest::Approx(30.0f));
}
