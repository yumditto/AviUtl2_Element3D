// 1文字ずつに分解・輪郭をパスに変換 (M2-83、docs/m3-text.md の「PR 6」): 分ける前と後で、頂点・効果の範囲・文字アニメ・変形が同じこと。
// キー・コントロール・参照の付け替え、保存の往復、重なった輪郭の合わせ方
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <ostream>  // MSVC は、doctest で shared_ptr を確かめるのに要る
#include <string>
#include <vector>

#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/kerning.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/path_union.hpp"
#include "scene3d/picture_key.hpp"
#include "scene3d/scene_copies.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/scene_text.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/text_look.hpp"
#include "scene3d/text_split.hpp"
#include "text3d/rich_text.hpp"

using namespace scene3d;
using text3d::Bounds;
using text3d::Vec2;

namespace {

// 曲線のある字形: O = 丸い輪 (穴あり)、Q = 円 (端が曲線)、X = 重なった 2 本の画、i = 離れた 2 つ、ほかは文字ごとに幅の違う、角の丸い四角
class CurveFactory : public GlyphSourceFactory {
public:
    class Source : public text3d::GlyphSource {
    public:
        Source(float size, float tolerance, bool bold) : size_(size), tolerance_(tolerance), bold_(bold) {}
        text3d::FontMetrics metrics() override { return {size_ * 0.8f, size_ * 0.2f, size_ * 0.1f}; }
        const text3d::GlyphData& glyph(char32_t c) override {
            auto it = cache_.find(c);
            if (it != cache_.end()) return it->second;
            text3d::GlyphData d;
            text3d::OutlineBuilder b(tolerance_);
            draw(c, b);
            d.outline = b.finish();
            d.advance = c == U' ' ? size_ * 0.3f : width(c) + size_ * 0.1f;
            return cache_.emplace(c, d).first->second;
        }
        std::vector<text3d::BezierContour> curves(char32_t c) override {
            text3d::CurveRecorder r;
            draw(c, r);
            return r.finish();
        }

    private:
        float width(char32_t c) const { return size_ * (0.4f + 0.04f * static_cast<float>(c % 9) + (bold_ ? 0.1f : 0.0f)); }
        template <class B>
        void round_box(B& b, float x0, float y0, float x1, float y1, float r, bool reverse = false) const {
            const float k = 0.5523f * r;
            b.move_to({x0 + r, y0});
            if (!reverse) {
                b.line_to({x1 - r, y0});
                b.cubic_to({x1 - r + k, y0}, {x1, y0 + r - k}, {x1, y0 + r});
                b.line_to({x1, y1 - r});
                b.cubic_to({x1, y1 - r + k}, {x1 - r + k, y1}, {x1 - r, y1});
                b.line_to({x0 + r, y1});
                b.cubic_to({x0 + r - k, y1}, {x0, y1 - r + k}, {x0, y1 - r});
                b.line_to({x0, y0 + r});
                b.cubic_to({x0, y0 + r - k}, {x0 + r - k, y0}, {x0 + r, y0});
            } else {
                b.cubic_to({x0 + r - k, y0}, {x0, y0 + r - k}, {x0, y0 + r});
                b.line_to({x0, y1 - r});
                b.cubic_to({x0, y1 - r + k}, {x0 + r - k, y1}, {x0 + r, y1});
                b.line_to({x1 - r, y1});
                b.cubic_to({x1 - r + k, y1}, {x1, y1 - r + k}, {x1, y1 - r});
                b.line_to({x1, y0 + r});
                b.cubic_to({x1, y0 + r - k}, {x1 - r + k, y0}, {x1 - r, y0});
            }
            b.close();
        }
        template <class B>
        void draw(char32_t c, B& b) const {
            if (c == U' ') return;
            const float w = width(c), s = size_, top = -s * (0.5f + 0.03f * static_cast<float>(c % 7));
            if (c == U'O') {
                round_box(b, 0.0f, top, w, 0.0f, s * 0.25f);
                round_box(b, w * 0.25f, top * 0.75f, w * 0.75f, top * 0.25f, s * 0.1f, true);
            } else if (c == U'Q') {
                round_box(b, 0.0f, -w, w, 0.0f, w * 0.5f);
            } else if (c == U'X') {
                round_box(b, 0.0f, top * 0.6f, w, top * 0.35f, s * 0.05f);  // 横の画
                round_box(b, w * 0.4f, top, w * 0.65f, 0.0f, s * 0.05f);    // 縦の画 (重なる)
            } else if (c == U'i') {
                round_box(b, 0.0f, top * 0.7f, w * 0.4f, 0.0f, s * 0.04f);
                round_box(b, 0.0f, top, w * 0.4f, top * 0.8f, s * 0.04f);
            } else {
                round_box(b, 0.0f, top, w, 0.0f, s * 0.1f);
            }
        }
        float size_, tolerance_;
        bool bold_;
        std::map<char32_t, text3d::GlyphData> cache_;
    };
    std::unique_ptr<text3d::GlyphSource> open(std::string_view font, float size, float tolerance) override {
        return open_styled(font, size, tolerance, false, false);
    }
    std::unique_ptr<text3d::GlyphSource> open_styled(std::string_view, float size, float tolerance, bool bold, bool) override {
        return std::make_unique<Source>(size, tolerance, bold);
    }
};

Scene text_scene(std::string string, std::string id = "t") {
    Scene s;
    s.settings.duration = 5.0;
    Object o;
    o.id = std::move(id);
    o.name = "題字";
    o.type = ObjectType::Text;
    o.text.string = std::move(string);
    o.text.font = "テスト";
    o.text.size = 100.0f;
    o.text.depth = 20.0f;
    o.bevel.width = 3.0f;
    o.bevel.depth = 3.0f;
    o.bevel.segments = 2;
    o.transform.position = {40.0f, -20.0f, 60.0f};
    o.transform.rotation = {5.0f, 20.0f, -10.0f};
    s.objects.push_back(std::move(o));
    return s;
}

const Object& at(const Scene& s, std::string_view id) {
    const Object* o = find_object(s, id);
    REQUIRE(o);
    return *o;
}
Object& edit(Scene& s, std::string_view id) { return const_cast<Object&>(at(s, id)); }

TextSplitResult split(Scene& s, TextSplit kind, double time = 0.0, std::string_view id = "t") {
    CurveFactory fonts;
    return split_text(s, id, kind, time, {}, fonts);
}

void key(Scene& s, const std::string& target, double time, std::vector<float> v) { REQUIRE(set_key(s, target, time, v, 0.001) >= 0); }

Border border(float width, float step_back = 2.0f) {
    Border b;
    b.width = width;
    b.step_back = step_back;
    b.bevel = 1.0f;
    return b;
}

// 描く形 1 つ分 (文字 1 つ、または、つながった縁取り)
struct Drawn {
    text3d::TriangleList world;  // 位置と法線はワールドの座標。ほかの値はそのまま
    float opacity = 1.0f;
};
struct Picture {
    std::vector<Drawn> letters;
    std::vector<text3d::TextEffectParams> effects;  // 文字ごと
    std::vector<text3d::ProjectionFrame> frames;
};

text3d::Vec3 placed(const text3d::Mat4& m, text3d::Vec3 p) {
    const text3d::Vec4 v = m * text3d::Vec4{p.x, p.y, p.z, 1.0f};
    return {v.x, v.y, v.z};
}

// 本体・エディタと同じ順で、時間 time の頂点を作る。id: 文字 1 つのオブジェクト (文字ごとに分けて並べる) か、分けた文字のグループ
Picture draw(const Scene& scene, double time, std::string_view id) {
    Picture out;
    Scene shown = evaluate(scene, time);
    compose_scene_texts(shown, time);
    apply_text_animators(scene, time, shown);
    CurveFactory fonts;
    ShapeBuilder builder;
    const auto lookup = [&](const Object& o) { return builder.get(o, ShapeQuality::Final, fonts, &shown); };
    SceneCopies copies(shown, lookup);
    for (const Object& o : shown.objects) {
        if (!is_shown(shown, o) || !(o.id == id || is_ancestor(shown, id, o.id)) || !has_shape(o)) continue;
        const std::shared_ptr<const BuiltShape> shape = lookup(o);
        REQUIRE(shape);
        REQUIRE(shape->mesh);
        const text3d::TextMesh& mesh = *shape->mesh;
        // 文字ごとの動き: 1 文字ずつの形にして動かす (並びが、半透明で入れ替わらないように)
        const std::shared_ptr<const CopyList> list = copies.get(o, mesh);
        const DrawDeform deform = draw_deform(shown, o, mesh);
        const text3d::Mat4 world = world_matrix(shown, o);
        std::vector<Drawn> own(mesh.glyphs.size());
        {
            // 透ける範囲は文字ごとに 1 つ。不透明な文字は前から順に並ぶ
            const text3d::AnimatedTextMesh moved = animate_text(mesh, shape->text, o.effects.anim);
            std::map<std::uint32_t, std::size_t> by_letter;
            for (std::size_t k = 0; k < mesh.glyphs.size(); ++k) by_letter[mesh.glyphs[k].walls.empty() ? mesh.glyphs[k].caps[0].letter : mesh.glyphs[k].walls[0].letter] = k;
            const auto take = [&](std::size_t first, std::size_t count, float opacity) {
                for (std::size_t i = first; i < first + count; ++i) {
                    const text3d::MeshVertex& v = moved.triangles[i];
                    const auto it = by_letter.find(v.letter);
                    if (it == by_letter.end()) continue;  // つながった縁取り
                    own[it->second].opacity = opacity;
                    own[it->second].world.push_back(v);
                }
            };
            take(0, moved.opaque_count, 1.0f);
            for (const text3d::TranslucentGlyph& g : moved.translucent) take(g.first, g.count, g.opacity);
        }
        for (Drawn& d : own) {
            for (text3d::MeshVertex& v : d.world) deform.vertex(v.pos, v.normal);
            if (!list) {
                for (text3d::MeshVertex& v : d.world) v.pos = placed(world, v.pos);
            } else {
                text3d::TriangleList all;
                for (const auto& c : list->items) {
                    for (text3d::MeshVertex v : d.world) {
                        v.pos = placed(world * text3d::to_mat4(c), v.pos);
                        all.push_back(v);
                    }
                }
                d.world = std::move(all);
            }
            out.letters.push_back(std::move(d));
            out.effects.push_back(text_effect_params(o.effects, mesh));
            out.frames.push_back(text3d::projection_frame(text3d::projection_bounds(mesh)));
        }
    }
    return out;
}

bool near(float a, float b, float eps) { return std::abs(a - b) <= eps; }
bool near(const text3d::Vec3& a, const text3d::Vec3& b, float eps) { return text3d::length(a - b) <= eps; }
bool near(Vec2 a, Vec2 b, float eps) { return std::abs(a.x - b.x) <= eps && std::abs(a.y - b.y) <= eps; }

// 文字ごとに、頂点の並び・値が同じか
void same_picture(const Picture& a, const Picture& b, float eps = 0.02f) {
    REQUIRE(a.letters.size() == b.letters.size());
    for (std::size_t k = 0; k < a.letters.size(); ++k) {
        CAPTURE(k);
        const Drawn &x = a.letters[k], &y = b.letters[k];
        CHECK(x.opacity == doctest::Approx(y.opacity));
        REQUIRE(x.world.size() == y.world.size());
        int pos = 0, normal = 0, rest = 0, uv = 0, box = 0;
        for (std::size_t i = 0; i < x.world.size(); ++i) {
            const text3d::MeshVertex &p = x.world[i], &q = y.world[i];
            pos += !near(p.pos, q.pos, eps);
            normal += !near(p.normal, q.normal, 0.01f);
            rest += !near(p.rest, q.rest, eps);
            uv += !near(p.uv, q.uv, 0.002f);
            box += !near(Vec2{p.glyph_lo_x, p.glyph_lo_y}, Vec2{q.glyph_lo_x, q.glyph_lo_y}, eps) ||
                   !near(Vec2{p.glyph_hi_x, p.glyph_hi_y}, Vec2{q.glyph_hi_x, q.glyph_hi_y}, eps);
        }
        CHECK(pos == 0);
        CHECK(normal == 0);
        CHECK(rest == 0);
        CHECK(uv == 0);
        CHECK(box == 0);
        const text3d::TextEffectParams &e = a.effects[k], &f = b.effects[k];
        CHECK(near(e.gradient_lo, f.gradient_lo, eps));
        CHECK(near(e.gradient_hi, f.gradient_hi, eps));
        CHECK(near(e.shine_center, f.shine_center, eps));
        CHECK(near(e.side_z[0], f.side_z[0], eps));
        for (std::size_t i = 0; i < e.border_gradient_lo.size(); ++i) {
            CHECK(near(e.border_gradient_lo[i], f.border_gradient_lo[i], eps));
            CHECK(near(e.border_gradient_hi[i], f.border_gradient_hi[i], eps));
        }
        const text3d::ProjectionFrame &g = a.frames[k], &h = b.frames[k];
        CHECK(near(g.center, h.center, eps));
        CHECK(g.inv_planar == doctest::Approx(h.inv_planar).epsilon(0.001));
        CHECK(g.inv_box == doctest::Approx(h.inv_box).epsilon(0.001));
    }
}

}  // namespace

TEST_CASE("分解: 1文字ずつにしても、頂点・UV・効果の範囲が同じ (M2-83)") {
    SUBCASE("2 行・空白・字ごとの大きさと太字・奥行きのずれ") {
        Scene s = text_scene("AB O\nC<s150,,B>D<s>E<p,,30>F");
        edit(s, "t").text.letter_spacing = 7.0f;
        edit(s, "t").text.line_spacing = 12.0f;
        const Picture before = draw(s, 0.0, "t");
        const TextSplitResult r = split(s, TextSplit::Letters);
        REQUIRE(r.ok);
        CHECK(r.parts.size() == 7);
        CHECK_FALSE(r.stopped_keys);
        CHECK(at(s, "t").type == ObjectType::Empty);
        CHECK(at(s, "t").name == "題字");
        CHECK(at(s, r.parts[2]).name == "O");
        CHECK(s.objects[1].id == r.parts[0]);
        CHECK(s.objects[7].id == r.parts[6]);
        same_picture(before, draw(s, 0.0, "t"));
    }
    SUBCASE("効果と縁取り") {
        Scene s = text_scene("ABCD");
        Object& o = edit(s, "t");
        o.style.gradient.enabled = true;
        o.style.shine.strength = 1.0f;
        o.style.shine.angle = 30.0f;
        o.style.glow.strength = 0.5f;
        o.borders = {border(4.0f), border(6.0f)};
        const Picture before = draw(s, 1.0, "t");
        REQUIRE(split(s, TextSplit::Letters, 1.0).ok);
        same_picture(before, draw(s, 1.0, "t"));
        // つながっていた縁取りは文字ごとになるので、隣とちらつかないように 1 つおきに少し奥へ
        CurveFactory fonts;
        ShapeBuilder builder;
        const float a = builder.get(s.objects[1], ShapeQuality::Final, fonts)->mesh->bounds.max.z;
        CHECK(builder.get(s.objects[2], ShapeQuality::Final, fonts)->mesh->bounds.max.z == doctest::Approx(a + text3d::kGlyphBorderParityGap));
    }
    SUBCASE("効果の範囲は全部の文字で同じ値 (1 組にまとまり、文字の数だけ GPU へ送らない)") {
        Scene s = text_scene("AQXiB");  // 丸い字は、縁取りの外側の端が、太さちょうどより少し内側になる
        Object& o = edit(s, "t");
        o.text.size = 190.0f;
        o.style.gradient.enabled = true;
        o.style.shine.strength = 1.0f;
        o.style.shine.angle = 30.0f;
        o.borders = {border(9.0f), border(3.3f)};
        o.borders[1].steps = {2, 4.0f, 3.0f};
        for (Border& b : o.borders) b.style.gradient = true;
        const Picture before = draw(s, 0.0, "t");
        REQUIRE(split(s, TextSplit::Letters).ok);
        const Picture after = draw(s, 0.0, "t");
        REQUIRE(after.effects.size() == 5);
        for (const text3d::TextEffectParams& e : after.effects) {
            const text3d::TextEffectParams& first = after.effects.front();
            const auto same = [](Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; };
            CHECK(same(e.gradient_lo, first.gradient_lo));
            CHECK(same(e.gradient_hi, first.gradient_hi));
            CHECK(e.shine_center == first.shine_center);
            for (std::size_t i = 0; i < e.side_z.size(); ++i) CHECK(same(e.side_z[i], first.side_z[i]));
            for (std::size_t i = 0; i < e.border_gradient_lo.size(); ++i) {
                CHECK(same(e.border_gradient_lo[i], first.border_gradient_lo[i]));
                CHECK(same(e.border_gradient_hi[i], first.border_gradient_hi[i]));
                CHECK(near(e.border_gradient_lo[i], before.effects[0].border_gradient_lo[i], 0.02f));
                CHECK(near(e.border_gradient_hi[i], before.effects[0].border_gradient_hi[i], 0.02f));
            }
        }
    }
    SUBCASE("中心寄せでない・カーニング") {
        Scene s = text_scene("ABCD");
        Object& o = edit(s, "t");
        o.text.align = text3d::Align::Right;
        o.kerning.text = kerning_text(U"ABCD");
        o.kerning.letters = {{"k1", 1, 15.0f, 8.0f}};
        const Picture before = draw(s, 0.0, "t");
        REQUIRE(split(s, TextSplit::Letters).ok);
        same_picture(before, draw(s, 0.0, "t"));
    }
}

TEST_CASE("分解: 文字アニメの順番と時間が同じ (M2-83)") {
    for (const TextAnimKind kind : {TextAnimKind::Entrance, TextAnimKind::Delay, TextAnimKind::Arc, TextAnimKind::Wiggle, TextAnimKind::Wave, TextAnimKind::Scatter, TextAnimKind::Range,
                                    TextAnimKind::Typewriter}) {
        for (const text3d::AnimUnit unit : {text3d::AnimUnit::Characters, text3d::AnimUnit::Words, text3d::AnimUnit::Lines, text3d::AnimUnit::Whole}) {
            CAPTURE(static_cast<int>(kind));
            CAPTURE(static_cast<int>(unit));
            Scene s = text_scene("AB CD\nEFG");
            edit(s, "t").borders = {border(4.0f)};
            TextAnimator a = make_text_animator(kind, "a1");
            a.object = "t";
            a.unit = unit;
            a.order = text3d::AnimOrder::Random;
            s.text_animators.push_back(a);
            if (kind == TextAnimKind::Delay) {
                key(s, "a1.position", 0.0, {0.0f, 0.0f, 0.0f});
                key(s, "a1.position", 1.0, {50.0f, 80.0f, -30.0f});
            }
            Scene parts = s;
            REQUIRE(split(parts, TextSplit::Letters).ok);
            CHECK(parts.text_animators.size() == 7);
            for (const double t : {0.0, 0.35, 0.8}) {
                CAPTURE(t);
                same_picture(draw(s, t, "t"), draw(parts, t, "t"), 0.05f);
            }
        }
    }
}

TEST_CASE("分解: 見た目の中の文字アニメ (ダイアログと同じ 1 段のもの) も、順番と退場の時間が同じ (M2-83)") {
    Scene s = text_scene("ABCDE");
    Object& o = edit(s, "t");
    o.time_in = 0.5f;
    o.time_out = 3.5f;
    o.borders = {border(4.0f)};
    o.style.anim.enabled = true;
    o.style.anim.order = text3d::AnimOrder::CenterOut;
    const Scene before = s;
    REQUIRE(split(s, TextSplit::Letters, 1.0).ok);
    for (const double t : {0.6, 1.0, 2.0, 3.3}) {
        CAPTURE(t);
        same_picture(draw(before, t, "t"), draw(s, t, "t"), 0.05f);
    }
}

TEST_CASE("分解: 変形と散布は、元の文字列の範囲のまま掛かる (M2-83)") {
    const auto deformer = [](DeformType type, const char* id, float amount, DeformAxis axis = DeformAxis::X) {
        Deformer d = make_deformer(type);
        d.id = id;
        d.amount = amount;
        d.axis = axis;
        return d;
    };
    Scene s = text_scene("ABCDE");
    Object& o = edit(s, "t");
    SUBCASE("曲げ・ねじり・先細り") {
        o.deforms = {deformer(DeformType::Bend, "d1", 120.0f), deformer(DeformType::Twist, "d2", 60.0f), deformer(DeformType::Taper, "d3", 40.0f, DeformAxis::Y)};
    }
    SUBCASE("波打ち・ノイズ (切り方は長さで決まる)") { o.deforms = {deformer(DeformType::Wave, "d1", 20.0f)}; }
    SUBCASE("散布 (範囲) の前と後ろの曲げ") {
        o.deforms = {deformer(DeformType::Twist, "d1", 50.0f), deformer(DeformType::Scatter, "d2", 0.0f), deformer(DeformType::Bend, "d3", 90.0f)};
        o.deforms[1].scatter.count = 6;
        o.borders = {border(5.0f)};
    }
    const Picture before = draw(s, 0.0, "t");
    REQUIRE(split(s, TextSplit::Letters).ok);
    same_picture(before, draw(s, 0.0, "t"), 0.1f);
}

TEST_CASE("分解: 位置・奥行き・ベベル・変形・見た目のキーとコントロールが続く (M2-83)") {
    Scene s = text_scene("ABC");
    Object& o = edit(s, "t");
    Deformer bend = make_deformer(DeformType::Bend);
    bend.id = "d1";
    o.deforms = {bend};
    o.borders = {border(4.0f)};
    o.style.shine.strength = 1.0f;
    key(s, "t.position", 0.0, {0.0f, 0.0f, 0.0f});
    key(s, "t.position", 2.0, {100.0f, 50.0f, 0.0f});
    key(s, "t.pivot", 0.0, {0.0f, 0.0f, 0.0f});
    key(s, "t.pivot", 2.0, {30.0f, 0.0f, 0.0f});
    key(s, "t.text.depth", 0.0, {10.0f});
    key(s, "t.text.depth", 2.0, {60.0f});
    key(s, "t.bevel.width", 0.0, {1.0f});
    key(s, "t.bevel.width", 2.0, {5.0f});
    key(s, "t.deform.d1.amount", 0.0, {0.0f});
    key(s, "t.deform.d1.amount", 2.0, {180.0f});
    key(s, "t.look.shine.position", 0.0, {0.0f});
    key(s, "t.look.shine.position", 2.0, {100.0f});
    Control c;
    c.id = "c1";
    c.bindings = {{"t.rotation", 1, 2.0f, 0.0f}, {"t.borders.0.step_back", 0, 1.0f, 3.0f}};
    s.controls.push_back(c);
    const Scene before = s;
    REQUIRE(split(s, TextSplit::Letters, 0.5).ok);
    for (const double t : {0.0, 0.7, 2.0}) {
        CAPTURE(t);
        same_picture(draw(before, t, "t"), draw(s, t, "t"), 0.1f);
    }
    CHECK(s.controls[0].bindings.size() == 4);  // 回転はグループ、縁取りは 3 文字へ
    for (const Track& t : s.animation) CHECK(find_object(s, std::string_view(t.target).substr(0, t.target.find('.'))));
}

TEST_CASE("分解: 大きさ・字間・文字列のキーは、その時間の値で止めて知らせる (M2-83)") {
    Scene s = text_scene("ABC");
    key(s, "t.text.size", 0.0, {50.0f});
    key(s, "t.text.size", 2.0, {150.0f});
    key(s, "t.text.letter_spacing", 0.0, {0.0f});
    key(s, "t.text.letter_spacing", 2.0, {20.0f});
    const Picture before = draw(s, 1.0, "t");
    const TextSplitResult r = split(s, TextSplit::Letters, 1.0);
    REQUIRE(r.ok);
    CHECK(r.stopped_keys);
    CHECK(s.animation.empty());
    same_picture(before, draw(s, 1.0, "t"));
    CHECK(at(s, r.parts[0]).text.size == doctest::Approx(100.0f));
}

TEST_CASE("分解: 保存・複製・貼り付け・もう一度の分解でも範囲が残る (M2-83)") {
    Scene s = text_scene("ABCD");
    edit(s, "t").style.gradient.enabled = true;
    edit(s, "t").text.string = "AB<p,,10>CD";
    REQUIRE(split(s, TextSplit::Letters).ok);
    const Picture before = draw(s, 0.0, "t");
    SUBCASE("保存の往復") {
        Scene back;
        REQUIRE(scene_from_json(scene_to_json(s), back).ok);
        same_picture(before, draw(back, 0.0, "t"));
        CHECK(json::write(scene_to_json(back)) == json::write(scene_to_json(s)));
    }
    SUBCASE("複製") {
        const std::string copy = duplicate_object(s, "t");
        same_picture(before, draw(s, 0.0, copy));
    }
    SUBCASE("貼り付け") {
        const std::vector<std::string> ids = with_descendants(s, std::vector<std::string>{"t"});
        const std::vector<std::string> made = paste_objects(s, copy_objects(s, ids));
        REQUIRE_FALSE(made.empty());
        same_picture(before, draw(s, 0.0, made.front()));
    }
    SUBCASE("分けた文字の文字列を 2 字にして、もう一度分ける") {
        const std::string id = s.objects[1].id;
        edit(s, id).text.string = "AB";
        const Picture two = draw(s, 0.0, id);
        const text3d::TextPart was = *at(s, id).part;
        REQUIRE(split(s, TextSplit::Letters, 0.0, id).ok);
        const Picture after = draw(s, 0.0, id);
        REQUIRE(after.letters.size() == 2);
        CHECK(near(two.effects[0].gradient_lo, after.effects[0].gradient_lo, 0.02f));
        CHECK(near(two.effects[0].gradient_hi, after.effects[1].gradient_hi, 0.02f));
        CHECK(at(s, s.objects[2].id).part->letter == was.letter);
    }
}

namespace {
double area_of(const ProfilePath& path) {
    double sum = 0.0;
    for (const PathContour& c : path) {
        for (std::size_t i = 0; i < c.points.size(); ++i) {
            const PathPoint &p = c.points[i], &q = c.points[(i + 1) % c.points.size()];
            Vec2 from = p.p;
            for (int k = 1; k <= 32; ++k) {
                const float t = static_cast<float>(k) / 32.0f, u = 1.0f - t;
                const Vec2 to = p.p * (u * u * u) + (p.p + p.out) * (3.0f * u * u * t) + (q.p + q.in) * (3.0f * u * t * t) + q.p * (t * t * t);
                sum += 0.5 * (static_cast<double>(from.x) * to.y - static_cast<double>(from.y) * to.x);
                from = to;
            }
        }
    }
    return std::abs(sum);
}
std::size_t points_of(const ProfilePath& path) {
    std::size_t n = 0;
    for (const PathContour& c : path) n += c.points.size();
    return n;
}
}  // namespace

TEST_CASE("輪郭をパスに: 1文字ずつは、形と場所が同じ押し出しになる (M2-83)") {
    Scene s = text_scene("AO<p,,25>iX");
    Object& o = edit(s, "t");
    o.borders = {border(4.0f)};
    o.style.gradient.enabled = true;
    key(s, "t.text.depth", 0.0, {20.0f});
    key(s, "t.text.depth", 2.0, {60.0f});
    key(s, "t.look.glow.strength", 0.0, {1.0f});
    const Scene before = s;
    const TextSplitResult r = split(s, TextSplit::LetterPaths);
    REQUIRE(r.ok);
    REQUIRE(r.parts.size() == 4);
    CHECK(r.lost == std::vector<std::string>{"グラデーション", "文字の発光", "見た目のキー"});
    CHECK(at(s, r.parts[0]).type == ObjectType::Extrude);
    CHECK(at(s, r.parts[1]).extrude.path.size() == 2);  // 穴
    CHECK(at(s, r.parts[2]).extrude.path.size() == 2);  // 点
    CHECK(at(s, r.parts[3]).extrude.path.size() == 1);  // 重なった画は 1 つに
    CHECK(s.text_animators.empty());
    for (const double t : {0.0, 2.0}) {
        const Picture a = draw(before, t, "t"), b = draw(s, t, "t");
        REQUIRE(a.letters.size() == b.letters.size());
        for (std::size_t k = 0; k < a.letters.size(); ++k) {
            CAPTURE(k);
            const float moved = k >= 2 ? 25.0f : 0.0f;  // 奥行きのずれは、押し出しの形ではなく位置に入れる
            CHECK(near(a.frames[k].center, b.frames[k].center + text3d::Vec3{0.0f, 0.0f, moved}, 0.1f));
            CHECK(a.frames[k].inv_planar == doctest::Approx(b.frames[k].inv_planar).epsilon(0.005));
        }
    }
    CHECK(s.animation.size() == 4);
}

TEST_CASE("輪郭をパスに: 1つにまとめると、同じ id の押し出しになる (M2-83)") {
    Scene s = text_scene("AB\nOX");
    Object& o = edit(s, "t");
    Material m;
    m.id = "m9";
    m.name = "金";
    s.materials.push_back(m);
    o.materials.front = "m9";
    o.borders = {border(4.0f)};
    o.borders[0].style.material = text3d::MaterialPreset::Gold;
    key(s, "t.position", 0.0, {0.0f, 0.0f, 0.0f});
    key(s, "t.text.depth", 0.0, {20.0f});
    key(s, "t.bevel.width", 0.0, {2.0f});
    Control c;
    c.id = "c1";
    c.default_value = 7.5f;  // 5 + 7.5 × 2 = 20
    c.bindings = {{"t.text.depth", 0, 2.0f, 5.0f}};
    s.controls.push_back(c);
    CurveFactory fonts;
    ShapeBuilder builder;
    const Bounds was = builder.get(at(s, "t"), ShapeQuality::Final, fonts)->mesh->bounds;
    const TextSplitResult r = split(s, TextSplit::OnePath);
    REQUIRE(r.ok);
    CHECK(r.parts.empty());
    const Object& p = at(s, "t");
    CHECK(p.type == ObjectType::Extrude);
    CHECK(p.extrude.path.size() == 5);
    CHECK(p.extrude.size.z == 20.0f);
    CHECK(p.materials.front == "m9");
    CHECK(p.materials.side.empty());
    CHECK(p.transform.position.x == 40.0f);
    REQUIRE(find_material(s, p.borders[0].material));
    CHECK(s.animation.size() == 3);
    CHECK(s.controls[0].bindings[0].target == "t.extrude.size");
    CHECK(s.controls[0].bindings[0].index == 2);
    const Bounds now = builder.get(p, ShapeQuality::Final, fonts)->mesh->bounds;
    CHECK(near(was.min, now.min, 0.05f));
    CHECK(near(was.max, now.max, 0.05f));
    Scene back;
    REQUIRE(scene_from_json(scene_to_json(s), back).ok);
    CHECK(points_of(at(back, "t").extrude.path) == points_of(p.extrude.path));
}

TEST_CASE("重なった輪郭: 1 つの輪郭に合わせ、曲線のまま残す (M2-83)") {
    const auto box = [](float x0, float y0, float x1, float y1, bool reverse = false) {
        PathContour c;
        std::vector<Vec2> p{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
        if (reverse) std::reverse(p.begin(), p.end());
        for (const Vec2 v : p) c.points.push_back({v, {}, {}, false});
        return c;
    };
    const auto circle = [](float x, float y, float r) {
        const float k = 0.5523f * r;
        PathContour c;
        c.points = {{{x + r, y}, {0.0f, -k}, {0.0f, k}, true}, {{x, y + r}, {k, 0.0f}, {-k, 0.0f}, true}, {{x - r, y}, {0.0f, k}, {0.0f, -k}, true}, {{x, y - r}, {-k, 0.0f}, {k, 0.0f}, true}};
        return c;
    };
    SUBCASE("重なりが無ければ、そのまま") {
        const ProfilePath path{circle(0, 0, 50), circle(200, 0, 50)};
        const ProfilePath out = merge_path_overlaps(path);
        REQUIRE(out.size() == 2);
        CHECK(out[1].points[2].p.x == path[1].points[2].p.x);
        CHECK(out[1].points[2].smooth);
    }
    SUBCASE("十字の 2 本の画") {
        const ProfilePath out = merge_path_overlaps({box(0, 40, 100, 60), box(40, 0, 60, 100)});
        REQUIRE(out.size() == 1);
        CHECK(out[0].points.size() == 12);
        CHECK(area_of(out) == doctest::Approx(3600.0).epsilon(0.001));
    }
    SUBCASE("円と円: 曲線のまま、点は数個") {
        const ProfilePath out = merge_path_overlaps({circle(0, 0, 50), circle(60, 0, 50)});
        REQUIRE(out.size() == 1);
        CHECK(points_of(out) <= 10);
        const double lens = 2.0 * 2500.0 * std::acos(0.6) - 30.0 * std::sqrt(4.0 * 2500.0 - 3600.0);
        CHECK(area_of(out) == doctest::Approx(2.0 * 3.14159265 * 2500.0 - lens).epsilon(0.002));
    }
    SUBCASE("中に全部入っている画は消える。逆向きの輪郭は穴のまま") {
        CHECK(merge_path_overlaps({box(0, 0, 100, 100), box(20, 20, 40, 40)}).size() == 1);
        CHECK(merge_path_overlaps({box(0, 0, 100, 100), box(20, 20, 40, 40, true), box(-20, 80, 120, 130)}).size() == 2);
    }
    SUBCASE("同じ輪郭が 2 つ・辺を共有・自分と交わる輪郭でも壊れない") {
        CHECK(area_of(merge_path_overlaps({circle(0, 0, 50), circle(0, 0, 50)})) == doctest::Approx(3.14159265 * 2500.0).epsilon(0.002));
        CHECK(area_of(merge_path_overlaps({box(0, 0, 50, 50), box(50, 0, 100, 50), box(25, 25, 75, 75)})) == doctest::Approx(6250.0).epsilon(0.001));
        CHECK(merge_path_overlaps({}).empty());
        CHECK(merge_path_overlaps({PathContour{}}).size() <= 1);
    }
}

TEST_CASE("分解できないときは、理由を返してシーンを変えない (M2-83)") {
    const auto refused = [](Scene s, TextSplit kind, std::string_view id = "t") {
        const std::string before = json::write(scene_to_json(s));
        CurveFactory fonts;
        const TextSplitResult r = split_text(s, id, kind, 0.0, {}, fonts);
        CHECK_FALSE(r.ok);
        CHECK_FALSE(r.error.empty());
        CHECK(json::write(scene_to_json(s)) == before);
    };
    refused(text_scene("A"), TextSplit::Letters);
    refused(text_scene("A"), TextSplit::LetterPaths);
    refused(text_scene(" \n "), TextSplit::OnePath);
    refused(text_scene("AB", "_text"), TextSplit::Letters, "_text");
    refused(text_scene("AB"), TextSplit::Letters, "nothing");
    refused(text_scene(std::string(501, 'A')), TextSplit::Letters);
    refused(text_scene(std::string(300, 'A')), TextSplit::OnePath);  // 輪郭 256 を超える
    Scene cut = text_scene("AB");
    Deformer d = make_deformer(DeformType::Boolean);
    d.id = "d1";
    edit(cut, "t").deforms = {d};
    refused(cut, TextSplit::Letters);
    Scene one = text_scene("A");
    CHECK(split(one, TextSplit::OnePath).ok);
}

TEST_CASE("分解: 500 文字でも id が重ならず、質感を増やさない (M2-83)") {
    std::string text;
    for (int i = 0; i < 500; ++i) text += static_cast<char>('A' + i % 26);
    Scene s = text_scene(text);
    const TextSplitResult r = split(s, TextSplit::LetterPaths);
    REQUIRE(r.ok);
    CHECK(r.parts.size() == 500);
    CHECK(s.materials.size() <= 2);
    std::vector<std::string> ids = r.parts;
    std::sort(ids.begin(), ids.end());
    CHECK(std::unique(ids.begin(), ids.end()) == ids.end());
}
