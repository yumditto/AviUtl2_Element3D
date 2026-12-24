// 高さの画像で形を彫る (M2-29。relief.hpp)
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <ostream>  // MSVC: shared_ptr を CHECK で比べるときに要る
#include <tuple>

#include "scene3d/frame.hpp"
#include "scene3d/relief.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"

using namespace scene3d;
using text3d::Vec2;

namespace {

using HeightFn = float (*)(float u, float v);

// 式で作る高さの画像
class FormulaHeights final : public HeightImageSource {
public:
    explicit FormulaHeights(HeightFn fn) : fn_(fn) {}
    std::shared_ptr<const HeightImage> open(const AssetPath& file, const std::string&, int, bool, int max_size) override {
        ++opened;
        last_size = max_size;
        if (file.path == "missing.png") return nullptr;
        auto img = std::make_shared<HeightImage>();
        img->width = img->height = std::min(max_size, 256);
        std::vector<float> values;
        for (int y = 0; y < img->height; ++y) {
            for (int x = 0; x < img->width; ++x) {
                values.push_back(fn_((static_cast<float>(x) + 0.5f) / static_cast<float>(img->width),
                                          (static_cast<float>(y) + 0.5f) / static_cast<float>(img->height)));
            }
        }
        img->values = std::make_shared<const std::vector<float>>(std::move(values));
        img->key = file.path + std::to_string(max_size);
        return img;
    }
    int opened = 0;
    int last_size = 0;

private:
    HeightFn fn_;
};

float flat_low(float, float) { return 0.0f; }
float waves(float u, float v) { return 0.5f + 0.5f * std::sin(u * 31.0f) * std::cos(v * 25.0f); }

class NoGlyphs final : public GlyphSourceFactory {
public:
    std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
};

Material rough_material(float scale, text3d::UvProjection projection = text3d::UvProjection::Box) {
    Material m;
    m.id = "m1";
    m.relief = true;
    m.height_scale = scale;
    m.projection = projection;
    m.texture(TextureKind::Height).file.path = "h.png";
    return m;
}

Scene shape_scene(BasicShapeKind kind, Vec3 size, const Material& m) {
    Scene s;
    s.materials.push_back(m);
    Object o;
    o.id = "o1";
    o.type = ObjectType::Shape;
    o.shape.kind = kind;
    o.shape.size = size;
    o.materials.front = "m1";
    s.objects.push_back(o);
    return s;
}

std::shared_ptr<const BuiltShape> build(const Scene& s, FormulaHeights& heights) {
    static NoGlyphs glyphs;
    ShapeBuilder b;
    b.heights = &heights;
    return b.get_in_scene(s, s.objects.front(), ShapeQuality::Final, glyphs);
}

struct Check {
    std::size_t triangles = 0;
    std::size_t open_edges = 0;   // 三角形が 2 つ無い辺
    std::size_t flipped = 0;      // 面の向きが法線と反対になった三角形
    double volume = 0.0;
};
Check check_solid(const text3d::TextMesh& mesh) {
    Check c;
    using Key = std::tuple<float, float, float>;
    const auto key = [](Vec3 p) { return Key{p.x + 0.0f, p.y + 0.0f, p.z + 0.0f}; };
    std::map<std::pair<Key, Key>, int> edges;
    text3d::TriangleList list;
    for (const auto& g : mesh.glyphs) text3d::append_triangles(g, list);
    for (std::size_t i = 0; i + 2 < list.size(); i += 3) {
        const Vec3 a = list[i].pos, b = list[i + 1].pos, d = list[i + 2].pos;
        const Vec3 n = text3d::cross(d - a, b - a);  // 外向き
        const Vec3 want = list[i].normal + list[i + 1].normal + list[i + 2].normal;
        if (text3d::dot(n, want) < -1e-2f) ++c.flipped;
        c.volume += static_cast<double>(text3d::dot(a, text3d::cross(d, b))) / 6.0;
        ++c.triangles;
        for (int k = 0; k < 3; ++k) {
            const Key p = key(list[i + static_cast<std::size_t>(k)].pos), q = key(list[i + static_cast<std::size_t>((k + 1) % 3)].pos);
            if (p == q) continue;
            ++edges[{p, q}];
            --edges[{q, p}];
        }
    }
    for (const auto& [e, n] : edges) c.open_edges += n != 0 ? 1 : 0;
    return c;
}

}  // namespace

TEST_CASE("彫る量: まわりの面を全部満たす一番短いずれ") {
    const auto offset = [](std::vector<CarvePlane> p) { return carve_offset(p.data(), p.size()); };
    // 平らな所は面に垂直
    Vec3 d = offset({{{0, 0, -1}, 4.0f}});
    CHECK(d.z == doctest::Approx(4.0f));
    CHECK(d.x == doctest::Approx(0.0f));
    // 直角の角は両方の分だけ
    d = offset({{{0, 0, -1}, 4.0f}, {{1, 0, 0}, 3.0f}});
    CHECK(d.x == doctest::Approx(-3.0f));
    CHECK(d.z == doctest::Approx(4.0f));
    d = offset({{{0, 0, -1}, 4.0f}, {{1, 0, 0}, 3.0f}, {{0, 1, 0}, 2.0f}});
    CHECK(d.x == doctest::Approx(-3.0f));
    CHECK(d.y == doctest::Approx(-2.0f));
    CHECK(d.z == doctest::Approx(4.0f));
    // 片方だけで足りるなら、もう片方の向きへは動かない
    const float s = std::sqrt(0.5f);
    d = offset({{{0, 0, -1}, 4.0f}, {{s, 0, -s}, 1.0f}});
    CHECK(d.x == doctest::Approx(0.0f));
    CHECK(d.z == doctest::Approx(4.0f));
    // 面が多くても (丸い角)、全部を満たす
    std::vector<CarvePlane> fan;
    for (int i = 0; i <= 8; ++i) {
        const float a = static_cast<float>(i) * 0.19634954f;
        fan.push_back({{std::sin(a), 0, -std::cos(a)}, 5.0f + static_cast<float>(i % 3)});
    }
    d = offset(fan);
    for (const CarvePlane& p : fan) CHECK(text3d::dot(p.normal, d) <= -p.depth + 0.05f);
    // 反対を向いた面は両方は満たせない: 飛んでいかない
    d = offset({{{0, 0, -1}, 4.0f}, {{0, 0, 1}, 4.0f}});
    CHECK(text3d::length(d) <= 4.001f);
    CHECK(offset({{{0, 0, -1}, 0.0f}}).z == 0.0f);
}

TEST_CASE("高さの画像: 貼り方と補間") {
    HeightImage img;
    img.width = 2;
    img.height = 1;
    img.values = std::make_shared<const std::vector<float>>(std::vector<float>{0.0f, 1.0f});
    using text3d::TextureWrap;
    CHECK(img.sample({0.25f, 0.5f}, TextureWrap::Repeat) == doctest::Approx(0.0f));
    CHECK(img.sample({0.5f, 0.5f}, TextureWrap::Repeat) == doctest::Approx(0.5f));
    CHECK(img.sample({1.75f, 0.5f}, TextureWrap::Repeat) == doctest::Approx(1.0f));
    CHECK(img.sample({0.0f, 0.5f}, TextureWrap::Repeat) == doctest::Approx(0.5f));  // 反対の端と混ざる
    CHECK(img.sample({0.0f, 0.5f}, TextureWrap::Clamp) == doctest::Approx(0.0f));
    CHECK(img.sample({9.0f, 0.5f}, TextureWrap::Clamp) == doctest::Approx(1.0f));
    CHECK(img.sample({1.25f, 0.5f}, TextureWrap::Mirror) == doctest::Approx(1.0f));
    CHECK(img.sample({1.75f, 0.5f}, TextureWrap::Mirror) == doctest::Approx(0.0f));
    CHECK(img.sample({-0.25f, 0.5f}, TextureWrap::Mirror) == doctest::Approx(0.0f));
}

TEST_CASE("箱を彫る: 閉じたまま・裏返らない・深さどおり") {
    // 一面が一番低い (黒) 画像: 6 面とも同じだけ沈む = 一回り小さい箱
    FormulaHeights low(flat_low);
    const Scene s = shape_scene(BasicShapeKind::Box, {200, 200, 200}, rough_material(0.05f));
    const auto shape = build(s, low);
    REQUIRE(shape);
    CHECK(shape->relief);
    const float depth = 0.05f * 200.0f * 512.0f / 511.0f;
    const text3d::Bounds b = text3d::compute_bounds(shape->mesh->glyphs[0].walls);
    CHECK(b.max.x == doctest::Approx(100.0f - depth).epsilon(0.001));
    CHECK(b.min.z == doctest::Approx(-100.0f + depth).epsilon(0.001));
    CHECK(shape->mesh->bounds.max.x == doctest::Approx(100.0f));  // 範囲・中心は彫る前のまま
    Check c = check_solid(*shape->mesh);
    CHECK(c.open_edges == 0);
    CHECK(c.flipped == 0);
    CHECK(c.volume == doctest::Approx(std::pow(200.0 - 2.0 * depth, 3.0)).epsilon(0.002));
    CHECK(c.triangles <= static_cast<std::size_t>(kReliefTriangles) * 3 / 2);
    CHECK(c.triangles > 20000);

    FormulaHeights wavy(waves);
    const auto rough = build(s, wavy);
    c = check_solid(*rough->mesh);
    CHECK(c.open_edges == 0);
    CHECK(c.flipped < c.triangles / 500);
    CHECK(c.volume < 8.0e6);
    CHECK(c.volume > 6.0e6);
    // 画像は元の場所にとどまる: 頂点の rest から求めた高さと、沈んだ深さが合う (面の中の点)
    std::size_t bad = 0, checked = 0;
    const text3d::ProjectionFrame frame = text3d::projection_frame(rough->mesh->bounds);
    for (const text3d::MeshVertex& v : rough->mesh->glyphs[0].walls) {
        if (v.normal.z > -0.9f || std::fabs(v.rest.x) > 95.0f || std::fabs(v.rest.y) > 95.0f) continue;
        const Vec2 uv = text3d::projected_uv(text3d::UvProjection::Box, {}, v.rest, v.normal, frame);
        const float want = (1.0f - waves(uv.x, uv.y)) * depth;
        ++checked;
        if (std::fabs((v.pos.z + 100.0f) - want) > 0.6f) ++bad;
        CHECK(std::fabs(v.pos.x - v.rest.x) < 1e-3f);
    }
    CHECK(checked > 3000);
    CHECK(bad < checked / 50);
}

TEST_CASE("球・平面・薄い箱を彫る") {
    FormulaHeights wavy(waves), low(flat_low);
    const auto sphere = build(shape_scene(BasicShapeKind::Sphere, {200, 200, 200}, rough_material(0.1f, text3d::UvProjection::Uv)), wavy);
    Check c = check_solid(*sphere->mesh);
    CHECK(c.open_edges == 0);
    CHECK(c.flipped < c.triangles / 200);
    // なめらかに続く面 (球・円柱・円すい・輪) は、自分の続きを角の向こうの面と間違えない: 一様に彫れば裏返らない
    for (const BasicShapeKind kind : {BasicShapeKind::Sphere, BasicShapeKind::Cylinder, BasicShapeKind::Cone, BasicShapeKind::Torus}) {
        const Vec3 size = kind == BasicShapeKind::Torus ? Vec3{240, 240, 60} : Vec3{200, 200, 200};
        const auto even = build(shape_scene(kind, size, rough_material(0.05f, text3d::UvProjection::Uv)), low);
        c = check_solid(*even->mesh);
        CAPTURE(static_cast<int>(kind));
        CHECK(c.open_edges == 0);
        CHECK(c.flipped < c.triangles / 500);
    }
    // 角の小さな丸みより深く彫る: 丸みの所が裏返らず、角になる
    Scene round = shape_scene(BasicShapeKind::Box, {200, 200, 200}, rough_material(0.1f));
    round.objects[0].shape.roundness = 5.0f;
    c = check_solid(*build(round, low)->mesh);
    CHECK(c.open_edges == 0);
    CHECK(c.flipped < c.triangles / 200);
    CHECK(c.volume == doctest::Approx(std::pow(160.0, 3.0)).epsilon(0.01));
    // 平面: 表と裏が一緒に動く (奥へ)
    const auto plane = build(shape_scene(BasicShapeKind::Plane, {200, 200, 0}, rough_material(0.1f, text3d::UvProjection::Uv)), low);
    for (const text3d::MeshVertex& v : plane->mesh->glyphs[0].walls) CHECK(v.pos.z == doctest::Approx(20.0f).epsilon(0.01));
    CHECK(check_solid(*plane->mesh).open_edges == 0);
    // 薄い箱: 厚みを超えて彫らない
    const auto thin = build(shape_scene(BasicShapeKind::Box, {200, 200, 10}, rough_material(0.3f)), low);
    c = check_solid(*thin->mesh);
    CHECK(c.open_edges == 0);
    CHECK(c.flipped == 0);
    CHECK(c.volume > 80.0 * 80.0 * 3.5);  // 横は 60px ずつ (画像 200px の 30%)、奥行きは厚みの 32% ずつ
}

TEST_CASE("形も凹凸: 切ってある・画像が無い・強さ 0 なら今までの形") {
    FormulaHeights wavy(waves);
    Scene s = shape_scene(BasicShapeKind::Box, {100, 100, 100}, rough_material(0.05f));
    s.materials[0].relief = false;
    CHECK_FALSE(build(s, wavy)->relief);
    CHECK(wavy.opened == 0);
    s.materials[0].relief = true;
    s.materials[0].height_scale = 0.0f;
    CHECK_FALSE(build(s, wavy)->relief);
    s.materials[0].height_scale = 0.05f;
    s.materials[0].texture(TextureKind::Height).file.path = "missing.png";
    CHECK_FALSE(build(s, wavy)->relief);
    s.materials[0].texture(TextureKind::Height).file.path = "h.png";
    s.materials[0].texture(TextureKind::Height).enabled = false;
    CHECK_FALSE(build(s, wavy)->relief);
    s.materials[0].texture(TextureKind::Height).enabled = true;
    CHECK(build(s, wavy)->relief);
}

TEST_CASE("形も凹凸: 値が同じなら作り直さず、強さ・ずらしだけなら割り直さない") {
    FormulaHeights wavy(waves);
    NoGlyphs glyphs;
    ShapeBuilder b;
    b.heights = &wavy;
    Scene s = shape_scene(BasicShapeKind::Box, {100, 100, 100}, rough_material(0.05f));
    const auto a = b.get_in_scene(s, s.objects[0], ShapeQuality::Final, glyphs);
    CHECK(b.get_in_scene(s, s.objects[0], ShapeQuality::Final, glyphs) == a);
    s.materials[0].texture(TextureKind::Height).offset_x = 0.1f;
    const auto c = b.get_in_scene(s, s.objects[0], ShapeQuality::Final, glyphs);
    CHECK(c != a);
    CHECK(c->key != a->key);
    CHECK(c->mesh->triangle_count == a->mesh->triangle_count);
    CHECK(c->base_key() == a->base_key());
    // 変形と重ねる: 彫った形を切る
    s.objects[0].deforms.push_back(make_deformer(DeformType::Bend));
    s.objects[0].deforms.back().id = "d1";
    const auto d = b.get_in_scene(s, s.objects[0], ShapeQuality::Final, glyphs);
    CHECK(d->relief);
    CHECK(d->base_key() == a->base_key());
    CHECK(d->mesh->bounds.max.x == doctest::Approx(50.0f));
}

TEST_CASE("くり抜きの形を彫る: 引く形は残る側へ彫る") {
    FormulaHeights low(flat_low);
    NoGlyphs glyphs;
    Scene s = shape_scene(BasicShapeKind::Box, {200, 200, 200}, rough_material(0.05f));
    Object group;
    group.id = "g";
    group.boolean = true;
    s.objects[0].parent = "g";
    s.objects[0].materials.front = "";  // 元の箱は彫らない
    Object tool = s.objects[0];
    tool.id = "o2";
    tool.shape.size = {100, 100, 400};
    tool.boolean_op = BooleanOp::Subtract;
    tool.materials.front = "m1";
    s.objects.push_back(tool);
    s.objects.push_back(group);
    const ReliefFaces faces = relief_faces(s, s.objects[1]);
    CHECK(faces.outward);
    CHECK_FALSE(faces.empty());
    CHECK(relief_faces(s, s.objects[0]).empty());
    ShapeBuilder b;
    b.heights = &low;
    const auto hole = b.get_in_scene(s, s.objects[1], ShapeQuality::Final, glyphs);
    REQUIRE(hole);
    REQUIRE_FALSE(hole->mesh->empty());
    // 画像 1 枚 = 一番長い辺 400px → 深さ 20px。穴の壁は外へ 20px 広がる
    CHECK(text3d::compute_bounds(hole->mesh->glyphs[0].walls).max.x == doctest::Approx(70.0f).epsilon(0.01));
}

TEST_CASE("形も凹凸: 保存と読み込み") {
    Scene s = shape_scene(BasicShapeKind::Box, {100, 100, 100}, rough_material(0.05f));
    const std::string text = write_scene_compact(s);
    CHECK(text.find("\"relief\":true") != std::string::npos);
    Scene back;
    REQUIRE(parse_scene(text, back).ok);
    CHECK(back.materials[0].relief);
    s.materials[0].relief = false;
    CHECK(write_scene_compact(s).find("relief") == std::string::npos);
}
