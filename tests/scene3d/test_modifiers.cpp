// M2-46 形のモディファイアの「くり抜き・合体」の段 (変形の途中に入れる組み合わせ) のテスト
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../test_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/model.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/relief.hpp"
#include "scene3d/scene_copies.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/shape_worker.hpp"

using namespace scene3d;
using text3d::Mat4;
using text3d::MeshVertex;
using text3d::TriangleList;
using text3d::Vec3;

namespace {

constexpr double kPi = 3.14159265358979;

class NoGlyphs : public GlyphSourceFactory {
public:
    std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
};

Object& object_of(Scene& scene, const std::string& id) {
    for (Object& o : scene.objects) {
        if (o.id == id) return o;
    }
    throw std::runtime_error("no object");
}

std::string add(Scene& scene, BasicShapeKind kind, Vec3 size, Vec3 position, const std::string& parent = {}) {
    const std::string id = add_shape(scene, kind);
    Object& o = object_of(scene, id);
    o.shape.size = size;
    o.transform.position = position;
    o.parent = parent;
    return id;
}

std::string deform(Scene& scene, const std::string& id, DeformType type, DeformAxis axis, float amount) {
    Object& o = object_of(scene, id);
    Deformer d = make_deformer(type);
    d.id = next_deformer_id(o.deforms);
    d.axis = axis;
    d.amount = amount;
    o.deforms.push_back(d);
    return d.id;
}

// 幅 400・高さ 200・奥行き 100 の箱と、その子の円柱 (Z 向き・直径 80)
struct Holed {
    Scene scene;
    std::string box, hole;
    Holed() {
        box = add(scene, BasicShapeKind::Box, {400.0f, 200.0f, 100.0f}, {});
        hole = add(scene, BasicShapeKind::Cylinder, {80.0f, 300.0f, 80.0f}, {60.0f, 0.0f, 0.0f}, box);
        object_of(scene, hole).transform.rotation = {90.0f, 0.0f, 0.0f};
    }
    Object& operator[](const std::string& id) { return object_of(scene, id); }
    std::string cut(BooleanOp op = BooleanOp::Subtract) { return add_boolean_step(scene, box, hole, op); }
};

double polygon_area(double r, int n) { return 0.5 * n * r * r * std::sin(2.0 * kPi / n); }

// 描く形 (くり抜き・変形を掛けた後) を、全部のオブジェクトの分まとめてワールドの座標で
struct Drawn {
    TriangleList tris;
    double volume = 0.0;
    text3d::Bounds bounds{{1e9f, 1e9f, 1e9f}, {-1e9f, -1e9f, -1e9f}};
    std::size_t objects = 0;
    std::map<std::string, text3d::Bounds> parts;  // オブジェクトごとの大きさ
    // 1 つの閉じた立体になっている (合わせ目にすき間が無い。座標の丸めの分は 0.005px まで同じ点とみなす)
    bool closed() const { return is_closed(*make_boolean_solid(std::vector<TriangleList>{tris})); }
};
void check_winding(const TriangleList& t) {
    std::size_t bad = 0;
    for (std::size_t i = 0; i < t.size(); i += 3) {
        const Vec3 w = text3d::triangle_winding_normal(&t[i]);
        // とても細い三角形は、座標の丸めで向きが決まらない
        const float edge = std::max({text3d::length(t[i + 1].pos - t[i].pos), text3d::length(t[i + 2].pos - t[i + 1].pos), 1e-6f});
        if (text3d::length(w) < edge * 0.01f) continue;
        if (!(text3d::dot(w, t[i].normal + t[i + 1].normal + t[i + 2].normal) < 0.0f)) ++bad;
    }
    CHECK(bad == 0);
}
void include(text3d::Bounds& b, Vec3 q) {
    b.min = {std::min(b.min.x, q.x), std::min(b.min.y, q.y), std::min(b.min.z, q.z)};
    b.max = {std::max(b.max.x, q.x), std::max(b.max.y, q.y), std::max(b.max.z, q.z)};
}
Drawn drawn(const Scene& scene, ShapeBuilder& builder) {
    static NoGlyphs f;
    Drawn out;
    const SceneIds ids(scene);
    SceneShapes shapes(builder, scene, ShapeQuality::Final, f, &ids);
    for (const FrameObject& fo : frame_objects(scene)) {
        ++out.objects;
        const auto shape = shapes.get(*fo.object);
        REQUIRE(shape.get() != nullptr);
        TriangleList t = text3d::concat_triangles(*shape->mesh);
        const DrawDeform d = draw_deform(scene, *fo.object, *shape->mesh, &ids);
        const std::optional<Mat4> back = inverse_transform(fo.world);
        REQUIRE(back);
        text3d::Bounds& part = out.parts[fo.object->id] = {{1e9f, 1e9f, 1e9f}, {-1e9f, -1e9f, -1e9f}};
        for (MeshVertex& v : t) {
            d.vertex(v.pos, v.normal);
            const text3d::Vec4 q = fo.world * text3d::Vec4{v.pos.x, v.pos.y, v.pos.z, 1.0f};
            v.pos = {q.x, q.y, q.z};
            const auto& m = back->m;  // 法線は逆転置
            const Vec3 n = v.normal;
            v.normal = text3d::normalize(Vec3{m[0][0] * n.x + m[1][0] * n.y + m[2][0] * n.z, m[0][1] * n.x + m[1][1] * n.y + m[2][1] * n.z,
                                              m[0][2] * n.x + m[1][2] * n.y + m[2][2] * n.z});
            include(out.bounds, v.pos);
            include(part, v.pos);
        }
        out.tris.insert(out.tris.end(), t.begin(), t.end());
    }
    out.volume = -text3d::test::signed_volume(out.tris);
    return out;
}
Drawn drawn(const Scene& scene) {
    ShapeBuilder b;
    return drawn(scene, b);
}

void check_same(const text3d::Bounds& a, const text3d::Bounds& b, float tolerance) {
    CHECK(text3d::length(a.min - b.min) < tolerance);
    CHECK(text3d::length(a.max - b.max) < tolerance);
}

}  // namespace

TEST_CASE("モディファイアのくり抜き: 子の形で穴が開き、くり抜き・合体のグループと同じ形になる") {
    Holed t;
    const double solid = 400.0 * 200.0 * 100.0;
    CHECK(drawn(t.scene).objects == 2);  // 段を足すまでは、ふつうの子 (そのまま描く)
    const std::string step = t.cut();
    REQUIRE_FALSE(step.empty());
    CHECK(t.cut().empty());  // 同じ形の段は 1 つだけ
    CHECK(validate(t.scene).empty());
    const Drawn d = drawn(t.scene);
    CHECK(d.volume == doctest::Approx(solid - polygon_area(40.0, t[t.hole].shape.segments) * 100.0).epsilon(0.001));
    CHECK(d.closed());
    check_winding(d.tris);

    const StackRoot root = stack_root(t.scene, t[t.hole]);
    REQUIRE(root.object);
    CHECK(root.object->id == t.box);
    CHECK(stack_root(t.scene, t[t.box]).object->id == t.box);
    CHECK(boolean_host(t.scene, t[t.hole])->id == t.box);

    // 足す・重なり
    t[t.hole].transform.position = {200.0f, 0.0f, 0.0f};
    t[t.box].deforms[0].op = BooleanOp::Union;
    const double half = polygon_area(40.0, t[t.hole].shape.segments) * 0.5;
    CHECK(drawn(t.scene).volume == doctest::Approx(solid + half * 100.0 + half * 2.0 * 200.0).epsilon(0.002));
    t[t.box].deforms[0].op = BooleanOp::Intersect;
    CHECK(drawn(t.scene).volume == doctest::Approx(half * 100.0).epsilon(0.002));
}

TEST_CASE("モディファイアのくり抜き: オフの段・隠した形・出す範囲の外の形") {
    Holed t;
    t.cut();
    // オフ: くり抜かず、くり抜く形も描かない
    t[t.box].deforms[0].enabled = false;
    CHECK(is_disabled_tool(t.scene, t[t.hole]));
    Drawn d = drawn(t.scene);
    CHECK(d.objects == 1);
    CHECK(d.volume == doctest::Approx(400.0 * 200.0 * 100.0));
    CHECK_FALSE(stack_root(t.scene, t[t.box]).object);
    // くり抜く形を隠した: 無いもの
    t[t.box].deforms[0].enabled = true;
    t[t.hole].visible = false;
    d = drawn(t.scene);
    CHECK(d.objects == 1);
    CHECK(d.volume == doctest::Approx(400.0 * 200.0 * 100.0));
    // 出す範囲の外も
    t[t.hole].visible = true;
    t[t.hole].time_in = 1.0f;
    CHECK(drawn(evaluate(t.scene, 0.0)).volume == doctest::Approx(400.0 * 200.0 * 100.0));
    CHECK(drawn(evaluate(t.scene, 2.0)).volume < 400.0 * 200.0 * 100.0 - 1000.0);
}

TEST_CASE("モディファイアの順番: くり抜いてから曲げる = 穴も曲がる、曲げてからくり抜く = 穴はまっすぐ") {
    Holed t;
    t.cut();
    const std::string bend = deform(t.scene, t.box, DeformType::Bend, DeformAxis::X, 90.0f);
    ShapeBuilder b;
    NoGlyphs f;
    // くり抜き → 曲げ: 曲げは描くときに掛ける
    const auto after = b.get_in_scene(t.scene, t[t.box], ShapeQuality::Final, f);
    CHECK(after->mesh->baked_deforms.empty());
    CHECK(draw_deform(t.scene, t[t.box], *after->mesh).ops.size() == 1);
    CHECK_FALSE(draw_deform(t.scene, t[t.box], *after->mesh).in_group);
    CHECK(draw_deform(t.scene, t[t.hole], *b.get_in_scene(t.scene, t[t.hole], ShapeQuality::Final, f)->mesh).in_group);
    const Drawn hole_first = drawn(t.scene);
    // 曲げ → くり抜き: 曲げは形に焼き込む
    std::swap(t[t.box].deforms[0], t[t.box].deforms[1]);
    const auto baked = b.get_in_scene(t.scene, t[t.box], ShapeQuality::Final, f);
    REQUIRE(baked->mesh->baked_deforms.size() == 1);
    CHECK(baked->mesh->baked_deforms[0] == bend);
    CHECK(draw_deform(t.scene, t[t.box], *baked->mesh).empty());
    CHECK(draw_deform(t.scene, t[t.hole], *b.get_in_scene(t.scene, t[t.hole], ShapeQuality::Final, f)->mesh).empty());
    const Drawn bend_first = drawn(t.scene);
    CHECK(bend_first.closed());
    check_winding(bend_first.tris);
    // 曲げた後の箱は同じ形なので、外の大きさは同じ。穴の場所が違う
    check_same(hole_first.bounds, bend_first.bounds, 1.0f);
    const text3d::Bounds& moved = hole_first.parts.at(t.hole);
    const text3d::Bounds& straight = bend_first.parts.at(t.hole);
    CHECK(straight.min.x == doctest::Approx(20.0f).epsilon(0.01));
    CHECK(straight.max.x == doctest::Approx(100.0f).epsilon(0.01));
    CHECK(std::abs(moved.min.y - straight.min.y) > 3.0f);  // 曲がった分だけ上へ動いた穴
}

TEST_CASE("モディファイアの順番: 変形・くり抜き・変形・合体・変形と続けても閉じた形のまま") {
    Holed t;
    deform(t.scene, t.box, DeformType::Twist, DeformAxis::X, 60.0f);
    t.cut();
    deform(t.scene, t.box, DeformType::Bend, DeformAxis::X, 80.0f);
    const std::string ball = add(t.scene, BasicShapeKind::Sphere, {120.0f, 120.0f, 120.0f}, {-150.0f, 60.0f, 0.0f}, t.box);
    REQUIRE_FALSE(add_boolean_step(t.scene, t.box, ball, BooleanOp::Union).empty());
    deform(t.scene, t.box, DeformType::Taper, DeformAxis::X, 40.0f);
    ShapeBuilder b;
    NoGlyphs f;
    const auto shape = b.get_in_scene(t.scene, t[t.box], ShapeQuality::Final, f);
    CHECK(shape->error.empty());
    CHECK(shape->mesh->baked_deforms == std::vector<std::string>{"d1", "d3"});
    CHECK(draw_deform(t.scene, t[t.box], *shape->mesh).ops.size() == 1);
    // 途中まで (最後の先細りを外す): 焼き込んだ形は、点も辺もぴったり合う
    Scene two = t.scene;
    object_of(two, t.box).deforms.pop_back();
    const Drawn d = drawn(two);
    CHECK(d.objects == 3);
    CHECK(d.closed());
    check_winding(d.tris);
    // ねじり・曲げは体積をほとんど変えない: 箱 - 穴 + 球のはみ出した分
    CHECK(d.volume > 400.0 * 200.0 * 100.0 * 0.85);
    CHECK(d.volume < 400.0 * 200.0 * 100.0 * 1.15);
}

TEST_CASE("モディファイア: 何も削らないくり抜きを変形の途中に挟んでも、形は変わらない") {
    Holed t;
    deform(t.scene, t.box, DeformType::Twist, DeformAxis::X, 90.0f);
    deform(t.scene, t.box, DeformType::Taper, DeformAxis::X, 30.0f);
    deform(t.scene, t.box, DeformType::Bend, DeformAxis::X, 60.0f);
    Scene plain = t.scene;
    remove_object(plain, t.hole);
    const Drawn before = drawn(plain);
    t[t.hole].transform.position = {5000.0f, 0.0f, 0.0f};
    t.cut();
    for (const std::size_t at : {std::size_t{0}, std::size_t{1}, std::size_t{2}, std::size_t{3}}) {
        Scene s = t.scene;
        std::vector<Deformer>& list = object_of(s, t.box).deforms;
        std::rotate(list.begin() + static_cast<std::ptrdiff_t>(at), list.end() - 1, list.end());
        REQUIRE(list[at].type == DeformType::Boolean);
        const Drawn d = drawn(s);
        check_same(before.bounds, d.bounds, 0.5f);
        CHECK(d.volume == doctest::Approx(before.volume).epsilon(0.002));
    }
}

TEST_CASE("モディファイアの作り置き: 変えた段から後だけを計算し直す") {
    Holed t;
    deform(t.scene, t.box, DeformType::Twist, DeformAxis::X, 60.0f);
    t.cut();
    deform(t.scene, t.box, DeformType::Bend, DeformAxis::X, 80.0f);
    const std::string ball = add(t.scene, BasicShapeKind::Sphere, {120.0f, 120.0f, 120.0f}, {-150.0f, 60.0f, 0.0f}, t.box);
    add_boolean_step(t.scene, t.box, ball, BooleanOp::Union);
    const std::string last = deform(t.scene, t.box, DeformType::Taper, DeformAxis::X, 40.0f);
    NoGlyphs f;
    ShapeBuilder b;
    const auto get = [&] { return b.get_in_scene(t.scene, t[t.box], ShapeQuality::Final, f); };
    const auto stages = [&] {
        const int before = b.stages;
        get();
        return b.stages - before;
    };
    const auto first = get();
    const int all = b.stages;
    CHECK(stages() == 0);
    // 最後の変形の値: 組み合わせ直さない (描くときに掛ける)
    t[t.box].deforms.back().amount = 10.0f;
    CHECK(get().get() == first.get());
    CHECK(b.stages == all);
    // 2 つめの組み合わせの形を動かす: その組み合わせだけ
    t[ball].transform.position.x = -140.0f;
    CHECK(stages() == 1);
    CHECK(get().get() != first.get());
    // 間の曲げの値: 曲げと、その後の組み合わせ
    t[t.box].deforms[2].amount = 70.0f;
    CHECK(stages() == 2);
    // 1 つめの穴を動かす: 1 つめの組み合わせから後 (ねじりはそのまま)
    t[t.hole].transform.position.x = 70.0f;
    CHECK(stages() == 3);
    CHECK(all > 3);

    // メディアオブジェクトは、エディタの結果を共有の作り置きから使う (段の計算をしない)
    SharedShapeCache shared;
    ShapeBuilder editor(&shared), media(&shared);
    const auto a = editor.get_in_scene(t.scene, t[t.box], ShapeQuality::Final, f);
    CHECK(media.get_in_scene(t.scene, t[t.box], ShapeQuality::Final, f).get() == a.get());
    CHECK(media.get_in_scene(t.scene, t[ball], ShapeQuality::Final, f).get() ==
          editor.get_in_scene(t.scene, t[ball], ShapeQuality::Final, f).get());
    CHECK(media.stages == 0);

    // 段を外したら、段の途中の形は捨てる
    b.prune(t.scene);
    CHECK(stages() == 0);
    std::erase_if(t[t.box].deforms, [](const Deformer& d) { return !d.deforms(); });
    b.prune(t.scene);
    CHECK_FALSE(stack_root(t.scene, t[t.box]).object);
}

TEST_CASE("モディファイア: 裏返した形・回して拡大した形でも、途中の形の向きと法線が合う") {
    for (const Vec3 scale : {Vec3{1.0f, 1.0f, 1.0f}, Vec3{-1.0f, 1.0f, 1.5f}, Vec3{1.2f, -0.8f, -2.0f}}) {
        Holed t;
        t[t.hole].transform.scale = scale;
        t[t.hole].transform.rotation = {70.0f, 20.0f, 10.0f};
        t.cut();
        deform(t.scene, t.box, DeformType::Bend, DeformAxis::X, 50.0f);
        const std::string ball = add(t.scene, BasicShapeKind::Sphere, {90.0f, 90.0f, 90.0f}, {-120.0f, 80.0f, 0.0f}, t.box);
        add_boolean_step(t.scene, t.box, ball, BooleanOp::Subtract);
        ShapeBuilder b;
        NoGlyphs f;
        // 円柱の壁 (曲げてから取り出したもの): 円柱の形の座標で、面の向きと法線が合っている
        for (const std::string& id : {t.box, t.hole, ball}) {
            const TriangleList tris = text3d::concat_triangles(*b.get_in_scene(t.scene, t[id], ShapeQuality::Final, f)->mesh);
            REQUIRE_FALSE(tris.empty());
            check_winding(tris);
            for (const MeshVertex& v : tris) CHECK(text3d::length(v.normal) == doctest::Approx(1.0f).epsilon(0.001));
        }
        // 穴の壁の法線は、立体の外 = 穴の中を向く
        const Mat4 to = stack_root(t.scene, t[t.hole]).to;
        const auto wall = b.get_in_scene(t.scene, t[t.hole], ShapeQuality::Final, f);
        CHECK(wall->mesh->triangle_count > 10);
        CHECK(to.m[0][3] == doctest::Approx(60.0f));
    }
}

TEST_CASE("モディファイア: くり抜く形の中のくり抜き (入れ子) と、くり抜き・合体のグループの中") {
    // 箱 - (円柱 - 小さい箱): 円柱の穴の中に、小さい箱の分だけ残る
    Holed t;
    t.cut();
    const std::string inner = add(t.scene, BasicShapeKind::Box, {20.0f, 400.0f, 20.0f}, {}, t.hole);
    REQUIRE_FALSE(add_boolean_step(t.scene, t.hole, inner, BooleanOp::Subtract).empty());
    const double solid = 400.0 * 200.0 * 100.0;
    const double hole = polygon_area(40.0, t[t.hole].shape.segments) * 100.0;
    Drawn d = drawn(t.scene);
    CHECK(d.objects == 3);
    CHECK(d.volume == doctest::Approx(solid - hole + 20.0 * 20.0 * 100.0).epsilon(0.001));
    CHECK(d.closed());
    CHECK(stack_root(t.scene, t[inner]).object->id == t.box);
    // くり抜く形に変形があっても (曲げた円柱で曲がった穴)
    deform(t.scene, t.hole, DeformType::Bend, DeformAxis::Y, 40.0f);
    d = drawn(t.scene);
    CHECK(d.closed());
    check_winding(d.tris);
    // 外の段をオフ: くり抜く形も、その中のくり抜く形も描かない
    t[t.box].deforms[0].enabled = false;
    CHECK(is_disabled_tool(t.scene, t[inner]));
    d = drawn(t.scene);
    CHECK(d.objects == 1);
    CHECK(d.volume == doctest::Approx(solid).epsilon(0.001));

    // グループの中の形にモディファイアのくり抜きがあっても、組み合わせてからグループに入る
    Holed g;
    g.cut();
    const std::string other = add(g.scene, BasicShapeKind::Box, {100.0f, 400.0f, 400.0f}, {-150.0f, 0.0f, 0.0f});
    const std::string both[2] = {g.box, other};
    const std::string group = make_boolean_group(g.scene, both, BooleanOp::Subtract, {}, 0.0);
    CHECK(stack_root(g.scene, g[g.hole]).object->id == group);
    d = drawn(g.scene);
    CHECK(d.volume == doctest::Approx(300.0 * 200.0 * 100.0 - hole).epsilon(0.001));
    CHECK(d.closed());
}

TEST_CASE("モディファイア: 閉じていない形は組み合わせず、そのまま描く") {
    Holed t;
    t.cut();
    deform(t.scene, t.box, DeformType::Bend, DeformAxis::X, 45.0f);
    const std::string plate = add(t.scene, BasicShapeKind::Plane, {100.0f, 100.0f, 0.0f}, {}, t.box);
    const std::string step = add_boolean_step(t.scene, t.box, plate, BooleanOp::Subtract);
    REQUIRE_FALSE(step.empty());
    ShapeBuilder b;
    NoGlyphs f;
    CHECK_FALSE(b.get_in_scene(t.scene, t[plate], ShapeQuality::Final, f)->error.empty());
    CHECK(b.get_in_scene(t.scene, t[plate], ShapeQuality::Final, f)->mesh->triangle_count > 0);
    CHECK(b.get_in_scene(t.scene, t[t.box], ShapeQuality::Final, f)->error.empty());
    CHECK(b.get_in_scene(t.scene, t[t.hole], ShapeQuality::Final, f)->mesh->triangle_count > 0);  // ほかの段は効く

    // 元が閉じていない: 何も組み合わせず、変形は全部描くときに掛ける
    Scene s;
    const std::string base = add(s, BasicShapeKind::Plane, {400.0f, 200.0f, 0.0f}, {});
    const std::string cutter = add(s, BasicShapeKind::Box, {50.0f, 50.0f, 50.0f}, {}, base);
    deform(s, base, DeformType::Twist, DeformAxis::X, 45.0f);
    add_boolean_step(s, base, cutter, BooleanOp::Subtract);
    deform(s, base, DeformType::Bend, DeformAxis::X, 45.0f);
    ShapeBuilder sb;
    const auto shape = sb.get_in_scene(s, object_of(s, base), ShapeQuality::Final, f);
    CHECK_FALSE(shape->error.empty());
    CHECK(shape->mesh->baked_deforms.empty());
    CHECK(draw_deform(s, object_of(s, base), *shape->mesh).ops.size() == 2);
    CHECK(shape->mesh->triangle_count > 100);  // 残りの変形の分だけ切ってある
    CHECK(sb.get_in_scene(s, object_of(s, cutter), ShapeQuality::Final, f)->mesh->triangle_count > 0);
}

TEST_CASE("モディファイアのくり抜き: 保存・読み込み。前の版では曲がらない曲げとして読まれる") {
    Holed t;
    deform(t.scene, t.box, DeformType::Twist, DeformAxis::X, 60.0f);
    t.cut(BooleanOp::Union);
    t[t.box].deforms[1].enabled = false;
    const std::string text = write_scene_compact(t.scene);
    Scene back;
    LoadResult r = parse_scene(text, back);
    REQUIRE(r.ok);
    CHECK(r.warnings.empty());
    const std::vector<Deformer>& list = object_of(back, t.box).deforms;
    REQUIRE(list.size() == 2);
    CHECK(list[1].type == DeformType::Boolean);
    CHECK(list[1].op == BooleanOp::Union);
    CHECK(list[1].object == t.hole);
    CHECK_FALSE(list[1].enabled);
    CHECK(list[1].id == "d2");
    CHECK(write_scene_compact(back) == text);
    // 種類を知らない版は「曲げ」で読むので、角度 0 を書いておく
    CHECK(text.find("\"type\":\"boolean\"") != std::string::npos);
    CHECK(text.find("\"amount\":0") != std::string::npos);
    // 段に動かせる値は無い
    CHECK(property_info(back, t.box + ".deform.d1.amount").dims == 1);
    CHECK(property_info(back, t.box + ".deform.d2.amount").dims == 0);
}

TEST_CASE("モディファイアのくり抜き: 指す形の無い段・同じ形の段は読み込みで消す。数の上限") {
    Holed t;
    t.cut();
    Deformer lost = t[t.box].deforms[0];
    lost.id = "d2";
    lost.object = "o99";
    Deformer twice = t[t.box].deforms[0];
    twice.id = "d3";
    t[t.box].deforms.push_back(lost);
    t[t.box].deforms.push_back(twice);
    Scene back;
    LoadResult r = parse_scene(write_scene_compact(t.scene), back);
    REQUIRE(r.ok);
    CHECK_FALSE(r.warnings.empty());
    CHECK(object_of(back, t.box).deforms.size() == 1);

    // 変形 8 つと、くり抜き・合体 16 は別に数える
    Holed m;
    for (int i = 0; i < kMaxDeformers; ++i) deform(m.scene, m.box, DeformType::Twist, DeformAxis::X, 5.0f);
    m.cut();
    for (int i = 1; i < kMaxBooleanSteps; ++i) {
        const std::string id = add(m.scene, BasicShapeKind::Box, {10.0f, 10.0f, 300.0f}, {-150.0f + 20.0f * static_cast<float>(i), 0.0f, 0.0f}, m.box);
        CHECK_FALSE(add_boolean_step(m.scene, m.box, id, BooleanOp::Subtract).empty());
    }
    const std::string more = add(m.scene, BasicShapeKind::Box, {10.0f, 10.0f, 300.0f}, {}, m.box);
    CHECK(add_boolean_step(m.scene, m.box, more, BooleanOp::Subtract).empty());
    r = parse_scene(write_scene_compact(m.scene), back);
    CHECK(r.warnings.empty());
    CHECK(object_of(back, m.box).deforms.size() == static_cast<std::size_t>(kMaxDeformers + kMaxBooleanSteps));
}

TEST_CASE("モディファイアのくり抜き: 複製・分割・貼り付け・削除・親の変更で、段が指す形も合わせる") {
    Holed t;
    t.cut();
    // 元の形ごと複製: コピーの段はコピーの中の形を指す
    const std::string copy = duplicate_object(t.scene, t.box);
    REQUIRE_FALSE(copy.empty());
    REQUIRE(t[copy].deforms.size() == 1);
    const std::string copied_hole = t[copy].deforms[0].object;
    CHECK(copied_hole != t.hole);
    CHECK(t[copied_hole].parent == copy);
    CHECK(t[t.box].deforms[0].object == t.hole);
    CHECK(validate(t.scene).empty());
    // くり抜く形だけを複製: 同じ組み合わせ方の段が増える (穴が 2 つになる)
    const std::string second = duplicate_object(t.scene, t.hole);
    REQUIRE(t[t.box].deforms.size() == 2);
    CHECK(t[t.box].deforms[1].object == second);
    CHECK(t[t.box].deforms[1].id != t[t.box].deforms[0].id);
    CHECK(boolean_host(t.scene, t[second])->id == t.box);
    // くり抜く形だけを写して貼る: ふつうの形になる
    const std::string one[1] = {t.hole};
    const std::vector<std::string> pasted = paste_objects(t.scene, copy_objects(t.scene, one));
    REQUIRE(pasted.size() == 1);
    CHECK(t[pasted[0]].parent.empty());
    CHECK(t[t.box].deforms.size() == 2);
    // 元の形だけを写して貼る: 指す形が無いので段は持たない
    const std::string host[1] = {t.box};
    const std::vector<std::string> bare = paste_objects(t.scene, copy_objects(t.scene, host));
    REQUIRE(bare.size() == 1);
    CHECK(t[bare[0]].deforms.empty());
    // くり抜く形を外へ出す・消す: 段も消える
    CHECK(set_parent_keep_world(t.scene, second, "", 0.0));
    CHECK(t[t.box].deforms.size() == 1);
    CHECK(delete_object(t.scene, t.hole));
    CHECK(t[t.box].deforms.empty());
    CHECK(validate(t.scene).empty());
    // 分割 (時間で 2 つに切る): 前と後ろがそれぞれ自分の形で穴を開ける
    const std::string back = split_object(t.scene, copy, 1.0);
    REQUIRE_FALSE(back.empty());
    REQUIRE(t[back].deforms.size() == 1);
    CHECK(t[t[back].deforms[0].object].parent == back);
}

TEST_CASE("モディファイアのくり抜き: 裏のスレッドの結果が、メディアオブジェクトの形と同じ") {
    Holed t;
    deform(t.scene, t.box, DeformType::Twist, DeformAxis::X, 60.0f);
    t.cut();
    deform(t.scene, t.box, DeformType::Bend, DeformAxis::X, 80.0f);
    NoGlyphs f;
    SharedShapeCache shared;
    ShapeWorker worker(f, &shared, {});
    worker.request(t.scene, false);
    worker.wait_idle();
    ShapeBuilder media(&shared);
    for (const std::string& id : {t.box, t.hole}) {
        const auto a = worker.shape(id);
        REQUIRE(a.get() != nullptr);
        CHECK(a.get() == media.get_in_scene(t.scene, t[id], ShapeQuality::Final, f).get());
    }
    const auto res = worker.boolean(t.box);
    REQUIRE(res.get() != nullptr);
    CHECK(res->ok);
    CHECK(res->ids == std::vector<std::string>{t.box, t.hole});
    SceneCopies copies(t.scene, {});
    CHECK(deformed_stack_bounds(t[t.box], res.get(), copies));
    // 段をオフにすると、組み合わせる前の形に戻る
    t[t.box].deforms[1].enabled = false;
    worker.request(t.scene, false);
    worker.wait_idle();
    CHECK(worker.boolean(t.box).get() == nullptr);
    CHECK(worker.shape(t.box)->mesh->baked_deforms.empty());
}

TEST_CASE("モディファイアのくり抜き: 新しい図形・ほかのオブジェクトで足す") {
    Scene scene;
    const std::string box = add(scene, BasicShapeKind::Box, {400.0f, 200.0f, 100.0f}, {30.0f, 20.0f, 10.0f});
    object_of(scene, box).materials.front = "front";
    const text3d::Bounds range{{-200.0f, -100.0f, -50.0f}, {200.0f, 100.0f, 50.0f}};
    const double solid = 400.0 * 200.0 * 100.0;
    for (int k = 0; k < kBasicShapeKindCount; ++k) {
        const auto kind = static_cast<BasicShapeKind>(k);
        CAPTURE(k);
        Scene s = scene;
        const std::string id = add_boolean_shape(s, box, kind, BooleanOp::Subtract, range);
        CHECK(id.empty() == (kind == BasicShapeKind::Plane));  // 板は厚みが無い
        if (id.empty()) {
            CHECK(s.objects.size() == 1);
            continue;
        }
        CHECK(find_object(s, id)->parent == box);
        CHECK(find_object(s, id)->materials.front == "front");
        const Drawn d = drawn(s);  // どの形でも、足しただけで見える穴が開く
        CHECK(d.closed());
        CHECK(d.volume < solid * 0.995);
        CHECK(d.volume > solid * 0.8);
    }

    // ほかのオブジェクト: 見た目の場所のまま中へ
    const std::string group = add_group(scene);
    const std::string star = add(scene, BasicShapeKind::Cylinder, {80.0f, 300.0f, 80.0f}, {100.0f, 0.0f, 0.0f}, group);
    const std::string inner = add(scene, BasicShapeKind::Box, {10.0f, 10.0f, 10.0f}, {0.0f, 0.0f, 0.0f}, box);
    object_of(scene, group).transform.position = {-60.0f, 0.0f, 0.0f};
    CHECK(boolean_tool_choices(scene, object_of(scene, box)) == std::vector<std::string>{star, inner});
    CHECK(boolean_tool_choices(scene, object_of(scene, inner)) == std::vector<std::string>{star});  // 親は中に入れられない
    const Mat4 before = world_matrix(scene, object_of(scene, star));
    CHECK(add_boolean_object(scene, box, group, BooleanOp::Subtract, 0.0).empty());
    CHECK(add_boolean_object(scene, inner, box, BooleanOp::Subtract, 0.0).empty());
    CHECK_FALSE(add_boolean_object(scene, box, star, BooleanOp::Union, 0.0).empty());
    CHECK(add_boolean_object(scene, box, star, BooleanOp::Union, 0.0).empty());  // もう使っている
    CHECK(object_of(scene, star).parent == box);
    const Mat4 after = world_matrix(scene, object_of(scene, star));
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) CHECK(after.m[r][c] == doctest::Approx(before.m[r][c]).epsilon(1e-4));
    }
    CHECK(boolean_step_count(object_of(scene, box)) == 1);
    CHECK(deform_count(object_of(scene, box)) == 0);
    CHECK(boolean_tool_choices(scene, object_of(scene, box)) == std::vector<std::string>{inner});

    // 上限では何も変えない
    while (boolean_step_count(object_of(scene, box)) < kMaxBooleanSteps) {
        REQUIRE_FALSE(add_boolean_shape(scene, box, BasicShapeKind::Box, BooleanOp::Subtract, range).empty());
    }
    const std::size_t count = scene.objects.size();
    CHECK(add_boolean_shape(scene, box, BasicShapeKind::Box, BooleanOp::Subtract, range).empty());
    CHECK(add_boolean_object(scene, box, inner, BooleanOp::Subtract, 0.0).empty());
    CHECK(scene.objects.size() == count);
}

TEST_CASE("モディファイアのくり抜き: 読み込んだモデルでは、見た目の大きさの分も合わせる") {
    Scene scene;
    const std::string box = add(scene, BasicShapeKind::Box, {100.0f, 100.0f, 100.0f}, {10.0f, 20.0f, 30.0f});
    const std::string tool = add(scene, BasicShapeKind::Cylinder, {40.0f, 200.0f, 40.0f}, {25.0f, -5.0f, 15.0f}, box);
    object_of(scene, tool).transform.rotation = {30.0f, 40.0f, 0.0f};
    for (const int models : {0, 1, 2, 3}) {  // 1: 元がモデル、2: くり抜く形がモデル
        CAPTURE(models);
        for (const std::string& id : {box, tool}) {
            Object& o = object_of(scene, id);
            o.type = (models & (id == box ? 1 : 2)) ? ObjectType::Model : ObjectType::Shape;
            o.model.size = id == box ? 730.0f : 210.0f;
        }
        const Object& host = object_of(scene, box);
        const Object& cutter = object_of(scene, tool);
        CHECK((model_draw_scale(host) != 1.0f) == ((models & 1) != 0));
        // 組み合わせる座標 → ワールド と、くり抜く形の座標 → ワールド が、描くときの行列と同じになる
        const auto drawn_world = [&](const Object& o) {
            Mat4 m = world_matrix(scene, o);
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) m.m[r][c] *= model_draw_scale(o);
            }
            return m;
        };
        const Mat4 a = drawn_world(host) * tool_matrix(host, cutter), b = drawn_world(cutter);
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 4; ++c) CHECK(a.m[r][c] == doctest::Approx(b.m[r][c]).epsilon(1e-3));
        }
    }
}

namespace {

// くり抜き・合体のグループ (箱 − 円柱) と、グループの中のもう 1 つの形 (球。段で使う)
struct HoledGroup {
    Scene scene;
    std::string group, box, hole, ball;
    HoledGroup() {
        group = add_boolean_group(scene);
        box = add(scene, BasicShapeKind::Box, {400.0f, 200.0f, 100.0f}, {}, group);
        hole = add(scene, BasicShapeKind::Cylinder, {80.0f, 300.0f, 80.0f}, {60.0f, 0.0f, 0.0f}, group);
        object_of(scene, hole).transform.rotation = {90.0f, 0.0f, 0.0f};
        ball = add(scene, BasicShapeKind::Sphere, {120.0f, 120.0f, 120.0f}, {-100.0f, 0.0f, -50.0f}, group);
    }
    Object& operator[](const std::string& id) { return object_of(scene, id); }
};

}  // namespace

TEST_CASE("グループのモディファイア: くり抜き・合体のグループでも、変形と くり抜き・合体 を好きな順に重ねる") {
    HoledGroup g;
    // 段で使う形は、初めの組み合わせには入らない
    CHECK(boolean_operands(g.scene.objects, g[g.group]).size() == 3);
    const std::string bend = deform(g.scene, g.group, DeformType::Bend, DeformAxis::X, 70.0f);
    REQUIRE_FALSE(add_boolean_step(g.scene, g.group, g.ball, BooleanOp::Union).empty());
    deform(g.scene, g.group, DeformType::Taper, DeformAxis::X, 40.0f);
    CHECK(boolean_operands(g.scene.objects, g[g.group]).size() == 2);
    CHECK_FALSE(is_boolean_operand(g.scene, g[g.ball]));
    CHECK(boolean_host(g.scene, g[g.ball])->id == g.group);
    CHECK(stack_root(g.scene, g[g.box]).object->id == g.group);
    CHECK(validate(g.scene).empty());
    const Drawn d = drawn(g.scene);
    CHECK(d.closed());
    check_winding(d.tris);

    // 同じ段を、形のモディファイアで作ったものと同じ形になる
    Holed h;
    h.cut();
    deform(h.scene, h.box, DeformType::Bend, DeformAxis::X, 70.0f);
    const std::string ball = add(h.scene, BasicShapeKind::Sphere, {120.0f, 120.0f, 120.0f}, {-100.0f, 0.0f, -50.0f}, h.box);
    add_boolean_step(h.scene, h.box, ball, BooleanOp::Union);
    deform(h.scene, h.box, DeformType::Taper, DeformAxis::X, 40.0f);
    const Drawn e = drawn(h.scene);
    CHECK(d.volume == doctest::Approx(e.volume).epsilon(0.001));
    check_same(d.bounds, e.bounds, 0.5f);

    // 保存・読み込み
    Scene back;
    const LoadResult loaded = parse_scene(write_scene_compact(g.scene), back);
    CHECK(loaded.ok);
    CHECK(loaded.warnings.empty());
    CHECK(drawn(back).volume == doctest::Approx(d.volume).epsilon(1e-6));

    // 変えた段から後だけ
    NoGlyphs f;
    ShapeBuilder b;
    const auto stages = [&] {
        const int before = b.stages;
        b.get_in_scene(g.scene, g[g.box], ShapeQuality::Final, f);
        return b.stages - before;
    };
    CHECK(stages() > 2);
    CHECK(stages() == 0);
    g[g.group].deforms.back().amount = 10.0f;  // 最後の変形は描くときに掛ける
    CHECK(stages() == 0);
    g[g.ball].transform.position.y = 20.0f;
    CHECK(stages() == 1);

    // 段をオフ: 球は描かない。段を消す: 球は初めの組み合わせに入る (引く)
    g[g.group].deforms[1].enabled = false;
    CHECK(is_disabled_tool(g.scene, g[g.ball]));
    CHECK(drawn(g.scene).objects == 2);
    g[g.group].deforms.erase(g[g.group].deforms.begin() + 1);
    CHECK(boolean_operands(g.scene.objects, g[g.group]).size() == 3);
}

TEST_CASE("モディファイアのくり抜き: くり抜き・合体のグループを、くり抜く形に使う") {
    // 箱 − (円柱 + 角柱)。グループの中は「足す」
    Holed t;
    const std::string group = add_boolean_group(t.scene);
    t[group].parent = t.box;
    t[group].transform.position = {-60.0f, 0.0f, 0.0f};
    const std::string a = add(t.scene, BasicShapeKind::Box, {40.0f, 40.0f, 400.0f}, {}, group);
    const std::string b = add(t.scene, BasicShapeKind::Box, {80.0f, 20.0f, 400.0f}, {}, group);
    t[b].boolean_op = BooleanOp::Union;
    t[t.hole].visible = false;
    const double solid = 400.0 * 200.0 * 100.0, cross = (40.0 * 40.0 + 40.0 * 20.0) * 100.0;
    CHECK(drawn(t.scene).objects == 3);  // 段を足すまでは、ふつうのグループ
    const std::string step = add_boolean_step(t.scene, t.box, group, BooleanOp::Subtract);
    REQUIRE_FALSE(step.empty());
    CHECK(validate(t.scene).empty());
    Drawn d = drawn(t.scene);
    CHECK(d.closed());
    check_winding(d.tris);
    CHECK(d.volume == doctest::Approx(solid - cross).epsilon(0.001));
    CHECK(stack_root(t.scene, t[a]).object->id == t.box);
    CHECK(stack_root(t.scene, t[group]).object->id == t.box);
    // グループの変形も掛けてからくり抜く (ねじった十字の穴。断面は回るだけなので体積はほぼ同じ)
    deform(t.scene, group, DeformType::Twist, DeformAxis::Z, 90.0f);
    d = drawn(t.scene);
    CHECK(d.closed());
    CHECK(d.volume == doctest::Approx(solid - cross).epsilon(0.01));
    CHECK(d.volume != doctest::Approx(solid - cross).epsilon(1e-6));
    // 段がオフ: グループの中の形も描かない
    t[t.box].deforms[0].enabled = false;
    CHECK(is_disabled_tool(t.scene, t[a]));
    d = drawn(t.scene);
    CHECK(d.objects == 1);
    CHECK(d.volume == doctest::Approx(solid));
    // グループのスイッチをオフ: ふつうのグループなので使えない (中の形はそのまま描く)
    t[t.box].deforms[0].enabled = true;
    t[group].boolean = false;
    CHECK(drawn(t.scene).objects == 3);
    CHECK_FALSE(stack_root(t.scene, t[t.box]).object);

    // くり抜き・合体のグループの中のグループは、段で使わなければ今までどおり別々に描く
    HoledGroup outer;
    const std::string inner = add_boolean_group(outer.scene);
    outer[inner].parent = outer.group;
    const std::string cube = add(outer.scene, BasicShapeKind::Box, {50.0f, 50.0f, 50.0f}, {0.0f, 300.0f, 0.0f}, inner);
    CHECK(stack_root(outer.scene, outer[cube]).object->id == inner);
    const double apart = drawn(outer.scene).volume;
    outer[inner].visible = false;
    CHECK(apart - drawn(outer.scene).volume == doctest::Approx(50.0 * 50.0 * 50.0).epsilon(0.001));
}

TEST_CASE("グループのモディファイア: 選べる形・新しい図形・裏のスレッド") {
    HoledGroup g;
    const std::string star = add(g.scene, BasicShapeKind::Cone, {80.0f, 80.0f, 80.0f}, {0.0f, 300.0f, 0.0f});
    const std::string plain = add_group(g.scene);
    const std::string other = add_boolean_group(g.scene);
    CHECK(boolean_tool_choices(g.scene, g[g.group]) == std::vector<std::string>{g.box, g.hole, g.ball, star, other});
    CHECK(add_boolean_object(g.scene, g.group, plain, BooleanOp::Subtract, 0.0).empty());
    g[g.box].materials.side = "side";
    const text3d::Bounds range{{-200.0f, -100.0f, -50.0f}, {200.0f, 100.0f, 50.0f}};
    const std::string cube = add_boolean_shape(g.scene, g.group, BasicShapeKind::Box, BooleanOp::Subtract, range);
    REQUIRE_FALSE(cube.empty());
    CHECK(g[cube].materials.front == "side");  // 元の形の側面
    g[g.box].materials.side.clear();
    g[cube].materials.front.clear();
    // 元が 1 つだけになったら、元は選べない
    remove_object(g.scene, g.hole);
    remove_object(g.scene, g.ball);
    CHECK(boolean_tool_choices(g.scene, g[g.group]) == std::vector<std::string>{star, other});

    // 裏のスレッドの結果が、メディアオブジェクトの形と同じ。くり抜く形に使ったグループも
    REQUIRE_FALSE(add_boolean_object(g.scene, star, g.group, BooleanOp::Union, 0.0).empty());
    NoGlyphs f;
    SharedShapeCache shared;
    ShapeWorker worker(f, &shared, {});
    worker.request(g.scene, false);
    worker.wait_idle();
    ShapeBuilder media(&shared);
    for (const std::string& id : {star, g.box, cube}) {
        const auto a = worker.shape(id);
        REQUIRE(a.get() != nullptr);
        CHECK(a.get() == media.get_in_scene(g.scene, g[id], ShapeQuality::Final, f).get());
    }
    CHECK(worker.boolean(star).get() != nullptr);
    CHECK(worker.boolean(g.group).get() == nullptr);  // 一番外だけ
}
