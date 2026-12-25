// M1-4: 作った形の UV (docs/m1-material-design.md 5.3・4.7)
#include <doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <vector>

#include "../test_helpers.hpp"
#include "scene3d/basic_shape.hpp"
#include "scene3d/boolean.hpp"
#include "scene3d/deform.hpp"
#include "scene3d/model.hpp"
#include "scene3d/revolve.hpp"
#include "scene3d/sweep.hpp"
#include "text3d/text_mesh.hpp"

using namespace scene3d;
using text3d::BevelProfile;
using text3d::BevelSides;
using text3d::Bounds;
using text3d::Contour;
using text3d::FaceGroup;
using text3d::MeshVertex;
using text3d::TextMesh;
using text3d::TriangleList;
using text3d::Vec2;
using text3d::Vec3;

namespace {

// 三角形の上で u・v が 1 進むときの位置の動き
struct Tangents {
    Vec3 du, dv;
    bool ok = false;
};
Tangents tangents(const MeshVertex* t) {
    const Vec3 e1 = t[1].pos - t[0].pos, e2 = t[2].pos - t[0].pos;
    const Vec2 a = t[1].uv - t[0].uv, b = t[2].uv - t[0].uv;
    const double det = static_cast<double>(a.x) * b.y - static_cast<double>(a.y) * b.x;
    Tangents r;
    if (std::abs(det) < 1e-12) return r;
    const auto f = static_cast<float>(1.0 / det);
    r.du = (e1 * b.y - e2 * a.y) * f;
    r.dv = (e2 * a.x - e1 * b.x) * f;
    r.ok = true;
    return r;
}

// 外から見た画像の向き: 1 = 正しい (右 × 下 = 奥 = 法線の逆)、-1 = 左右が裏返っている、0 = つぶれている
int facing(const MeshVertex* t) {
    const Tangents g = tangents(t);
    if (!g.ok) return 0;
    const float d = text3d::dot(text3d::cross(g.du, g.dv), t[0].normal + t[1].normal + t[2].normal);
    return d < 0.0f ? 1 : -1;
}

struct Count {
    int good = 0, mirrored = 0, flat = 0;
};
template <class Pred>
Count count_facing(const TriangleList& t, Pred&& use) {
    Count c;
    for (std::size_t i = 0; i + 2 < t.size(); i += 3) {
        if (!use(t[i])) continue;
        // 面積がほとんど無い三角形 (ベベルの角など) は向きが計算の誤差で決まるので見ない
        if (text3d::length(text3d::triangle_winding_normal(&t[i])) < 1e-3f) continue;
        const int f = facing(&t[i]);
        (f > 0 ? c.good : f < 0 ? c.mirrored : c.flat)++;
    }
    return c;
}
Count count_facing(const TriangleList& t) {
    return count_facing(t, [](const MeshVertex&) { return true; });
}

// 位置と法線が同じ頂点の uv は、継ぎ目では画像ちょうど何枚分かだけ違う (繰り返しなら継ぎ目が見えない)
bool seams_are_whole(const TriangleList& t) {
    std::map<std::array<int, 7>, Vec2> seen;
    for (const MeshVertex& v : t) {
        const auto q = [](float x) { return static_cast<int>(std::lround(x * 64.0f)); };
        const std::array<int, 7> key{q(v.pos.x), q(v.pos.y), q(v.pos.z), q(v.normal.x), q(v.normal.y), q(v.normal.z),
                                     static_cast<int>(v.face.group)};
        const auto [it, inserted] = seen.emplace(key, v.uv);
        if (inserted) continue;
        const Vec2 d = v.uv - it->second;
        if (std::abs(d.x - std::round(d.x)) > 2e-3f || std::abs(d.y - std::round(d.y)) > 2e-3f) return false;
    }
    return true;
}

BasicShape shape(BasicShapeKind kind, float roundness = 0.0f) {
    BasicShape s;
    s.kind = kind;
    s.size = {200.0f, 120.0f, kind == BasicShapeKind::Torus ? 40.0f : 160.0f};
    s.roundness = roundness;
    s.segments = 30;  // 4 で割り切れない (継ぎ目が四角形の途中に来る)
    s.rings = 14;
    return s;
}

// 'I' = 100x200 の四角、'O' = 円 (半径 100)
class Glyphs : public text3d::GlyphSource {
public:
    Glyphs() {
        bar_.advance = 120.0f;
        bar_.outline.contours = {{{0, -200}, {100, -200}, {100, 0}, {0, 0}}};
        ring_.advance = 220.0f;
        Contour c;
        for (int i = 0; i < 90; ++i) {
            const float a = 6.2831853f * static_cast<float>(i) / 90.0f;
            c.push_back({100.0f + 100.0f * std::cos(a), -100.0f + 100.0f * std::sin(a)});
        }
        ring_.outline.contours = {c};
    }
    text3d::FontMetrics metrics() override { return {200.0f, 40.0f, 0.0f}; }
    const text3d::GlyphData& glyph(char32_t c) override { return c == U'O' ? ring_ : bar_; }

private:
    text3d::GlyphData bar_, ring_;
};

TextMesh text(const char32_t* s, const text3d::TextMeshParams& p) {
    Glyphs g;
    return text3d::build_text_mesh(s, g, p);
}

text3d::TextMeshParams text_params(float bevel_width = 0.0f, float bevel_depth = 0.0f) {
    text3d::TextMeshParams p;
    p.extrude.depth = 80.0f;
    if (bevel_width > 0.0f) p.extrude.bevel = {BevelSides::Both, BevelProfile::Flat, bevel_width, bevel_depth, 1};
    return p;
}

PathContour line(std::vector<Vec2> pts, bool closed) {
    PathContour c;
    c.closed = closed;
    for (const Vec2 p : pts) c.points.push_back({p, {}, {}, false});
    return c;
}

}  // namespace

TEST_CASE("UV: 基本図形は面ごと・一周で 0〜1、外から見て左右が裏返らず、継ぎ目がつながる") {
    for (const BasicShapeKind kind : {BasicShapeKind::Box, BasicShapeKind::Sphere, BasicShapeKind::Cylinder,
                                      BasicShapeKind::Cone, BasicShapeKind::Torus}) {
        for (const float round : {0.0f, 20.0f}) {
            CAPTURE(static_cast<int>(kind));
            CAPTURE(round);
            const TriangleList t = build_basic_shape_mesh(shape(kind, round)).glyphs[0].walls;
            const Count c = count_facing(t);
            CHECK(c.good > 0);
            CHECK(c.mirrored == 0);
            CHECK(c.flat == 0);
            Vec2 lo{1e9f, 1e9f}, hi{-1e9f, -1e9f};
            float span = 0.0f;
            for (std::size_t i = 0; i < t.size(); i += 3) {
                for (int k = 0; k < 3; ++k) {
                    const Vec2 uv = t[i + static_cast<std::size_t>(k)].uv;
                    lo = {std::min(lo.x, uv.x), std::min(lo.y, uv.y)};
                    hi = {std::max(hi.x, uv.x), std::max(hi.y, uv.y)};
                    if (kind == BasicShapeKind::Sphere) span = std::max(span, std::abs(uv.x - t[i].uv.x));
                }
            }
            CHECK(lo.x >= -1e-4f);
            CHECK(lo.y >= -1e-4f);
            CHECK(hi.x <= 1.0f + 1.0f / 30.0f);  // 継ぎ目をまたぐ四角形だけ 1 を越える
            CHECK(hi.y <= 1.0f + 1.0f / 14.0f);
            CHECK(hi.x > 0.99f);
            CHECK(hi.y > 0.95f);
            CHECK(span <= 1.0f / 30.0f + 1e-4f);  // 一周分を 1 つの四角形に押し込めていない
            // 球の極・円錐の先は、列ごとに u が違う (1 点に集まる) ので継ぎ目の比べ方に合わない
            if (kind == BasicShapeKind::Torus || (kind == BasicShapeKind::Cylinder && round == 0.0f)) CHECK(seams_are_whole(t));
        }
    }
}

TEST_CASE("UV: 宝石・水晶の面は、外から見て左右が裏返らず、つぶれない") {
    std::vector<BasicShape> shapes;
    for (int k = 0; k < kGemCutCount; ++k) {
        BasicShape s;
        s.kind = BasicShapeKind::Gem;
        s.gem = gem_defaults(static_cast<GemCut>(k)).shape;
        s.size = gem_defaults(static_cast<GemCut>(k)).size;
        shapes.push_back(s);
    }
    for (const int count : {1, 6}) {
        BasicShape s;
        s.kind = BasicShapeKind::Quartz;
        s.size = default_shape_size(s.kind);
        s.quartz.count = count;
        shapes.push_back(s);
    }
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        CAPTURE(i);
        const Count c = count_facing(build_basic_shape_mesh(shapes[i]).glyphs[0].walls);
        CHECK(c.good > 0);
        CHECK(c.mirrored == 0);
        CHECK(c.flat == 0);
    }
}

TEST_CASE("UV: 箱の前の面は左上が (0, 0)・右下が (1, 1)、板は表と裏で同じ uv") {
    const TriangleList box = build_basic_shape_mesh(shape(BasicShapeKind::Box)).glyphs[0].walls;
    for (const MeshVertex& v : box) {
        if (v.normal.z > -0.5f) continue;
        CHECK(v.uv.x == doctest::Approx(v.pos.x > 0.0f ? 1.0f : 0.0f));
        CHECK(v.uv.y == doctest::Approx(v.pos.y > 0.0f ? 1.0f : 0.0f));
    }
    const TriangleList plane = build_basic_shape_mesh(shape(BasicShapeKind::Plane)).glyphs[0].walls;
    for (const MeshVertex& v : plane) {
        CHECK(v.uv.x == doctest::Approx(v.pos.x > 0.0f ? 1.0f : 0.0f));
        CHECK(v.uv.y == doctest::Approx(v.pos.y > 0.0f ? 1.0f : 0.0f));
    }
}

TEST_CASE("UV: 押し出しの前面・背面は文字列全体で 0〜1、側面は前面と同じ細かさで一周がちょうど画像の枚数") {
    const TextMesh m = text(U"IO", text_params());
    REQUIRE(m.glyphs.size() == 2);
    const Bounds b = m.letters_bounds;
    const float w = b.max.x - b.min.x, h = b.max.y - b.min.y, tile = std::sqrt(w * h);
    TriangleList all = text3d::concat_triangles(m);
    for (const MeshVertex& v : all) {
        if (v.face.group == FaceGroup::Side) {
            CHECK(v.uv.y == doctest::Approx((v.pos.z - b.min.z) / tile));
        } else {
            CHECK(v.uv.x == doctest::Approx((v.pos.x - b.min.x) / w));
            CHECK(v.uv.y == doctest::Approx((v.pos.y - b.min.y) / h));
        }
    }
    const auto group = [](FaceGroup g) { return [g](const MeshVertex& v) { return v.face.group == g; }; };
    CHECK(count_facing(all, group(FaceGroup::Front)).mirrored == 0);
    CHECK(count_facing(all, group(FaceGroup::Back)).good == 0);  // 背面は表から透かした向き
    const Count side = count_facing(all, group(FaceGroup::Side));
    CHECK(side.good > 0);
    CHECK(side.mirrored + side.flat == 0);
    CHECK(seams_are_whole(m.glyphs[1].walls));  // 円の一周
    // u の細かさ: 丸めの分 (画像 1 枚以上なら 1.5 倍まで) しか違わない
    for (std::size_t i = 0; i < all.size(); i += 3) {
        if (all[i].face.group != FaceGroup::Side) continue;
        const float px = text3d::length(tangents(&all[i]).du);
        CHECK(px < tile * 1.51f);
        CHECK(px > tile * 0.66f);
    }
}

TEST_CASE("UV: 小さい輪郭の側面は丸めずに前面と同じ細かさ") {
    // 広い範囲の中の小さい四角 (一周 = 画像 0.5 枚未満)
    TriangleList t;
    text3d::append_side_walls(t, text3d::test::square(0.0f, 0.0f, 10.0f), 30.0f, 0.0f, 20.0f);
    text3d::finish_extrude_uvs(t, Bounds{{0.0f, 0.0f, 0.0f}, {400.0f, 100.0f, 20.0f}});
    for (std::size_t i = 0; i < t.size(); i += 3) {
        CHECK(text3d::length(tangents(&t[i]).du) == doctest::Approx(200.0f).epsilon(1e-3));
        CHECK(text3d::length(tangents(&t[i]).dv) == doctest::Approx(200.0f).epsilon(1e-3));
        CHECK(facing(&t[i]) == 1);
    }
}

TEST_CASE("UV: 急なベベルでも画像が伸びず、前面から続く") {
    // 幅 10・深さ 30 の平らな面取り: 平面投影のままなら斜面で √10 倍に伸びる
    const TextMesh m = text(U"I", text_params(10.0f, 30.0f));
    int checked = 0;
    for (std::size_t i = 0; i < m.glyphs[0].walls.size(); i += 3) {
        const MeshVertex* t = &m.glyphs[0].walls[i];
        if (t[0].face.group != FaceGroup::FrontBevel) continue;
        const Vec3 n = t[0].normal;
        if (std::abs(n.x) > 1e-3f && std::abs(n.y) > 1e-3f) continue;
        const Tangents g = tangents(t);
        REQUIRE(g.ok);
        CHECK(facing(t) == 1);
        // 範囲は 100 x 200
        CHECK(text3d::length(g.du) == doctest::Approx(100.0f).epsilon(1e-3));
        CHECK(text3d::length(g.dv) == doctest::Approx(200.0f).epsilon(1e-3));
        ++checked;
    }
    CHECK(checked >= 8);
    // 前面の縁の点は、前面とベベルで uv が同じ
    for (const MeshVertex& a : m.glyphs[0].caps) {
        if (a.face.group != FaceGroup::Front) continue;
        bool found = false;
        for (const MeshVertex& v : m.glyphs[0].walls) {
            if (v.face.group == FaceGroup::FrontBevel && text3d::length(v.pos - a.pos) < 1e-3f) {
                CHECK(text3d::length(v.uv - a.uv) < 1e-4f);
                found = true;
            }
        }
        CHECK(found);
    }
}

TEST_CASE("UV: 縁取りを足しても文字の uv は変わらず、縁取りは自分の範囲で 0〜1 (段・溝の壁・文字ごとも)") {
    text3d::TextMeshParams p = text_params(6.0f, 6.0f);
    const TextMesh plain = text(U"IO", p);
    text3d::BorderLayerParams b;
    b.width = 12.0f;
    b.bevel = {BevelSides::Both, BevelProfile::Round, 4.0f, 4.0f, 3};
    b.steps.count = 1;
    b.steps.width = 10.0f;
    b.steps.height = 4.0f;
    p.borders.layers = {b, b};
    for (const bool per_glyph : {false, true}) {
        CAPTURE(per_glyph);
        p.borders_per_glyph = per_glyph;
        const TextMesh m = text(U"IO", p);
        REQUIRE(m.glyphs.size() == plain.glyphs.size());
        for (std::size_t i = 0; i < m.glyphs.size(); ++i) {
            for (std::size_t k = 0; k < plain.glyphs[i].walls.size(); ++k) {
                CHECK(text3d::length(m.glyphs[i].walls[k].uv - plain.glyphs[i].walls[k].uv) < 1e-5f);
            }
        }
        for (const MeshVertex& v : text3d::concat_triangles(m)) {
            if (v.face.layer == 0 || v.face.group != FaceGroup::Front) continue;
            const Bounds& lb = m.layer_bounds[v.face.layer];
            CHECK(v.uv.x == doctest::Approx((v.pos.x - lb.min.x) / (lb.max.x - lb.min.x)).epsilon(1e-3));
            CHECK(v.uv.y == doctest::Approx((v.pos.y - lb.min.y) / (lb.max.y - lb.min.y)).epsilon(1e-3));
        }
        const Count side = count_facing(text3d::concat_triangles(m), text3d::extrude_side_vertex);
        CHECK(side.good > 0);
        CHECK(side.mirrored + side.flat == 0);
    }
}

TEST_CASE("UV: 回転体は一周で画像 1 枚・断面に沿って 0〜1。角度を変えても画像は動かない") {
    RevolveParams p;
    p.path = default_revolve_path();
    p.path.push_back(line({{150, -40}, {200, -40}, {200, 40}, {150, 40}}, true));
    for (const int segments : {48, 6}) {  // なめらか・平らな面
        CAPTURE(segments);
        p.segments = segments;
        p.angle = 360.0f;
        const TriangleList t = text3d::concat_triangles(build_revolve_mesh(p, 0.1f));
        const auto group = [](FaceGroup g) { return [g](const MeshVertex& v) { return v.face.group == g; }; };
        const Count front = count_facing(t, group(FaceGroup::Front));
        CHECK(front.good > 0);
        CHECK(front.mirrored + front.flat == 0);
        CHECK(count_facing(t, group(FaceGroup::Back)).good == 0);  // 開いた線の裏は表から透かした向き
        for (std::size_t i = 0; i < t.size(); i += 3) {
            for (int k = 0; k < 3; ++k) {
                const Vec2 uv = t[i + static_cast<std::size_t>(k)].uv;
                CHECK(uv.x >= -1e-5f);
                CHECK(uv.x <= 1.0f + 1e-5f);
                CHECK(uv.y >= -1e-5f);
                CHECK(uv.y <= 1.0f + 1e-5f);
                CHECK(std::abs(uv.x - t[i].uv.x) <= 1.0f / static_cast<float>(segments) + 1e-4f);
            }
        }
        // 半周: 切り口も裏返らない。u は軸のまわりの角度だけで決まる
        p.angle = 180.0f;
        const TriangleList half = text3d::concat_triangles(build_revolve_mesh(p, 0.1f));
        const Count cap = count_facing(half, group(FaceGroup::Side));
        CHECK(cap.good > 0);
        CHECK(cap.mirrored + cap.flat == 0);
        for (const MeshVertex& v : half) {
            if (v.face.group == FaceGroup::Side || std::hypot(v.pos.x, v.pos.z) < 1.0f) continue;
            float turn = std::atan2(-v.pos.z, v.pos.x) / 6.2831853f;
            if (turn < -1e-3f) turn += 1.0f;
            CHECK(v.uv.x == doctest::Approx(1.0f - turn).epsilon(2e-3));
        }
    }
}

TEST_CASE("UV: スイープは断面に沿って 0〜1・レールに沿って同じ細かさ。範囲を変えても画像は動かず、輪は継ぎ目が合う") {
    SweepParams p;
    p.section = sweep_circle_section(20.0f);
    p.rail = {line({{0, 0}, {500, 0}}, false)};
    const float around = 2.0f * 3.14159265f * 20.0f;
    const auto surface = [](const MeshVertex& v) { return v.face.group == FaceGroup::Front; };
    for (const bool round_ends : {false, true}) {
        CAPTURE(round_ends);
        p.round_ends = round_ends;
        p.start = 20.0f;
        p.end = 70.0f;
        const TriangleList t = text3d::concat_triangles(build_sweep_mesh(p, 0.05f));
        const Count c = count_facing(t);
        CHECK(c.good > 0);
        CHECK(c.mirrored + c.flat == 0);
        // 丸い頭の先は 1 点に集まる (点ごとに v が違う) ので、継ぎ目の比べ方に合わない
        if (!round_ends) CHECK(seams_are_whole(build_sweep_mesh(p, 0.05f).glyphs[0].walls));
        for (const MeshVertex& v : t) {
            if (!surface(v) || v.pos.x < 100.0f || v.pos.x > 350.0f) continue;
            CHECK(v.uv.x == doctest::Approx(v.pos.x / around).epsilon(5e-3));
        }
    }
    // 閉じたレール・ねじり
    SweepParams loop;
    loop.section = {line({{-15, -10}, {15, -10}, {15, 10}, {-15, 10}}, true)};
    loop.rail = sweep_circle_section(150.0f);
    for (const float twist : {0.0f, 360.0f, 90.0f}) {
        CAPTURE(twist);
        loop.twist = twist;
        const TextMesh m = build_sweep_mesh(loop, 0.1f);
        const Count c = count_facing(text3d::concat_triangles(m), surface);
        CHECK(c.good > 0);
        CHECK(c.mirrored + c.flat == 0);
        float hi = 0.0f;
        for (const MeshVertex& v : m.glyphs[0].walls) hi = std::max(hi, v.uv.x);
        CHECK(hi == doctest::Approx(9.0f).epsilon(1e-3));  // レール 942 / 断面 100 = 9.4 → 9 枚
    }
}

TEST_CASE("UV: モデルはファイルの uv、SVG は絵の全体で 0〜1") {
    const ModelFile obj = parse_obj(
        "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nvt 0 0\nvt 2 0\nvt 2 1\nvt nan 1\nvn 0 0 1\nf 1/1/1 2/2/1 3/3/1\nf 1/1 3/3 4/4\n", "a.obj");
    REQUIRE(obj.ok());
    Object o;
    o.type = ObjectType::Model;
    const TriangleList t = text3d::concat_triangles(build_model_mesh(obj, o));
    REQUIRE(t.size() == 6);
    float hi = 0.0f;
    for (const MeshVertex& v : t) {
        CHECK(std::isfinite(v.uv.x));
        CHECK(std::isfinite(v.uv.y));
        hi = std::max(hi, v.uv.x);
    }
    CHECK(hi == doctest::Approx(2.0f));

    const ModelFile svg = parse_svg(
        "<svg xmlns='http://www.w3.org/2000/svg' width='200' height='100'>"
        "<rect x='0' y='0' width='50' height='100' fill='#f00'/><rect x='150' y='0' width='50' height='100' fill='#00f'/></svg>");
    REQUIRE(svg.ok());
    Object s;
    s.type = ObjectType::Model;
    s.model.depth = 20.0f;
    const TextMesh m = build_model_mesh(svg, s);
    REQUIRE(m.glyphs.size() == 2);
    Vec2 lo{9, 9}, mx{-9, -9};
    for (const MeshVertex& v : text3d::concat_triangles(m)) {
        if (v.normal.z > -0.5f) continue;
        lo = {std::min(lo.x, v.uv.x), std::min(lo.y, v.uv.y)};
        mx = {std::max(mx.x, v.uv.x), std::max(mx.y, v.uv.y)};
        CHECK(v.uv.x == doctest::Approx((v.pos.x - m.bounds.min.x) / (m.bounds.max.x - m.bounds.min.x)).epsilon(1e-3));
    }
    CHECK(lo.x == doctest::Approx(0.0f));
    CHECK(mx.x == doctest::Approx(1.0f));
    CHECK(mx.y == doctest::Approx(1.0f));
}

TEST_CASE("UV: くり抜き・合体と変形の分割でも、元の面の uv のまま") {
    const TextMesh a = build_basic_shape_mesh(shape(BasicShapeKind::Box));  // 200 x 120 x 160
    const TextMesh b = build_basic_shape_mesh(shape(BasicShapeKind::Sphere));
    BooleanInput in[2];
    in[0].mesh = &a;
    in[1].mesh = &b;
    in[1].matrix.m[0][3] = 90.0f;
    in[1].matrix.m[2][3] = -60.0f;
    const BooleanResult r = boolean_meshes(in);
    REQUIRE(r.ok);
    const auto on_front = [](const TriangleList& t) {
        int n = 0;
        for (const MeshVertex& v : t) {
            if (v.normal.z > -0.99f) continue;
            CHECK(v.uv.x == doctest::Approx(0.5f + v.pos.x / 200.0f).epsilon(1e-3));
            CHECK(v.uv.y == doctest::Approx(0.5f + v.pos.y / 120.0f).epsilon(1e-3));
            ++n;
        }
        return n;
    };
    CHECK(on_front(r.parts[0].mesh.glyphs[0].walls) > 6);

    SlicePlan plan;
    plan.bounds = a.bounds;
    plan.count = {8, 5, 3};
    const TextMesh cut = slice_mesh(a, plan);
    CHECK(on_front(cut.glyphs[0].walls) > 6);
}
