// S6-5 変形 (曲げ・ねじり・先細り・波打ち・ノイズ) のテスト
#include <doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "scene3d/animation.hpp"
#include "scene3d/basic_shape.hpp"
#include "scene3d/deform.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/sweep.hpp"

using namespace scene3d;
using text3d::Bounds;
using text3d::MeshVertex;
using text3d::TriangleList;
using text3d::Vec3;

namespace {
constexpr float kPi = 3.14159265358979f;

// 幅 400・高さ 40・奥行き 40 の箱 (原点が中心)
const Bounds kBar{{-200.0f, -20.0f, -20.0f}, {200.0f, 20.0f, 20.0f}};

Deformer deformer(DeformType type, DeformAxis axis, float amount, float base) {
    Deformer d = make_deformer(type);
    d.id = "d1";
    d.axis = axis;
    d.amount = amount;
    d.base = base;
    return d;
}

void check_vec(Vec3 a, Vec3 b, float eps = 1e-2f) {
    CHECK(std::abs(a.x - b.x) <= eps);
    CHECK(std::abs(a.y - b.y) <= eps);
    CHECK(std::abs(a.z - b.z) <= eps);
}

// 三角形を順に見る (頂点を共有する形も)
template <class Fn>
void each_triangle(const text3d::TextMesh& m, Fn&& fn) {
    for (const auto* list : {&m.glyphs, &m.borders}) {
        for (const text3d::ExtrudedGlyph& g : *list) {
            TriangleList t;
            text3d::append_triangles(g, t);
            for (std::size_t i = 0; i + 2 < t.size(); i += 3) fn(&t[i]);
        }
    }
}

double area(const text3d::TextMesh& m) {
    double a = 0.0;
    each_triangle(m, [&](const MeshVertex* t) { a += 0.5 * text3d::length(cross(t[1].pos - t[0].pos, t[2].pos - t[0].pos)); });
    return a;
}

class NoGlyphs : public GlyphSourceFactory {
public:
    std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
};
}  // namespace

TEST_CASE("変形: 曲げ 180 度で中心の線が半円になる") {
    const Deformer d = deformer(DeformType::Bend, DeformAxis::X, 180.0f, 50.0f);
    const auto ops = resolve_deforms(std::span(&d, 1), kBar);
    REQUIRE(ops.size() == 1);
    const float r = 400.0f / kPi;  // 半径 = 長さ / 角度
    check_vec(deform_point(ops, {0.0f, 0.0f, 0.0f}), {0.0f, 0.0f, 0.0f});
    // 両端は上 (-Y) へ半径だけ上がり、横は半径の所
    check_vec(deform_point(ops, {200.0f, 0.0f, 0.0f}), {r, -r, 0.0f});
    check_vec(deform_point(ops, {-200.0f, 0.0f, 0.0f}), {-r, -r, 0.0f});
    // 奥行き (向きに垂直) は変わらない
    check_vec(deform_point(ops, {200.0f, 0.0f, 15.0f}), {r, -r, 15.0f});
    // 端の上の面の法線は軸の逆向きへ倒れる
    const float eps = deform_epsilon({}, kBar);
    check_vec(deform_normal(ops, {200.0f, -20.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, eps), {-1.0f, 0.0f, 0.0f}, 2e-2f);
    // 範囲の外は端の向きにまっすぐ伸びる (端で上を向いている)
    check_vec(deform_point(ops, {250.0f, 0.0f, 0.0f}), {r, -r - 50.0f, 0.0f});
}

TEST_CASE("変形: 曲げ 0 度・とても小さい角度は元のまま") {
    for (const float deg : {0.0f, 1e-5f, -1e-5f}) {
        const Deformer d = deformer(DeformType::Bend, DeformAxis::X, deg, 50.0f);
        const auto ops = resolve_deforms(std::span(&d, 1), kBar);
        check_vec(deform_point(ops, {150.0f, 10.0f, -5.0f}), {150.0f, 10.0f, -5.0f});
    }
    // 向き 90 度 = 奥へ曲がる
    Deformer d = deformer(DeformType::Bend, DeformAxis::X, 180.0f, 50.0f);
    d.direction = 90.0f;
    const auto ops = resolve_deforms(std::span(&d, 1), kBar);
    const float r = 400.0f / kPi;
    check_vec(deform_point(ops, {200.0f, 0.0f, 0.0f}), {r, 0.0f, r});
    // 基点 0 = 始めは動かない
    d.base = 0.0f;
    d.direction = 0.0f;
    const auto ops0 = resolve_deforms(std::span(&d, 1), kBar);
    check_vec(deform_point(ops0, {-200.0f, 0.0f, 0.0f}), {-200.0f, 0.0f, 0.0f});
}

TEST_CASE("変形: ねじり・先細り・波打ち") {
    {
        // ねじり 180 度 (基点 = 始め): 終わりで上下が入れ替わる。中ほどは 90 度 (上 → 奥)
        const Deformer d = deformer(DeformType::Twist, DeformAxis::X, 180.0f, 0.0f);
        const auto ops = resolve_deforms(std::span(&d, 1), kBar);
        check_vec(deform_point(ops, {-200.0f, -10.0f, 0.0f}), {-200.0f, -10.0f, 0.0f});
        check_vec(deform_point(ops, {200.0f, -10.0f, 0.0f}), {200.0f, 10.0f, 0.0f});
        check_vec(deform_point(ops, {0.0f, -10.0f, 0.0f}), {0.0f, 0.0f, 10.0f});
    }
    {
        // 先細り 100% (軸 Y・基点 = 始め = 上): 下の端で点になる
        const Bounds col{{-20.0f, -200.0f, -20.0f}, {20.0f, 200.0f, 20.0f}};
        const Deformer d = deformer(DeformType::Taper, DeformAxis::Y, 100.0f, 0.0f);
        const auto ops = resolve_deforms(std::span(&d, 1), col);
        check_vec(deform_point(ops, {20.0f, -200.0f, 20.0f}), {20.0f, -200.0f, 20.0f});
        check_vec(deform_point(ops, {20.0f, 0.0f, 20.0f}), {10.0f, 0.0f, 10.0f});
        check_vec(deform_point(ops, {20.0f, 200.0f, 20.0f}), {0.0f, 200.0f, 0.0f});
        // 先の外も 0 より小さくしない (裏返らない)
        check_vec(deform_point(ops, {20.0f, 300.0f, 20.0f}), {0.0f, 300.0f, 0.0f});
        // 基点 50 = 中心から両端へ細る
        const Deformer mid = deformer(DeformType::Taper, DeformAxis::Y, 100.0f, 50.0f);
        const auto ops_mid = resolve_deforms(std::span(&mid, 1), col);
        check_vec(deform_point(ops_mid, {20.0f, -200.0f, 20.0f}), {10.0f, -200.0f, 10.0f});
        check_vec(deform_point(ops_mid, {20.0f, 200.0f, 20.0f}), {10.0f, 200.0f, 10.0f});
    }
    {
        // 波打ち 振幅 20・波長 200 (基点 = 始め): 始めから 1/4 波長で山 (上へ 20)
        Deformer d = deformer(DeformType::Wave, DeformAxis::X, 20.0f, 0.0f);
        d.wavelength = 200.0f;
        const auto ops = resolve_deforms(std::span(&d, 1), kBar);
        check_vec(deform_point(ops, {-150.0f, 5.0f, 0.0f}), {-150.0f, -15.0f, 0.0f});
        check_vec(deform_point(ops, {-100.0f, 5.0f, 0.0f}), {-100.0f, 5.0f, 0.0f});
        d.phase = 90.0f;
        const auto ops2 = resolve_deforms(std::span(&d, 1), kBar);
        check_vec(deform_point(ops2, {-200.0f, 5.0f, 0.0f}), {-200.0f, -15.0f, 0.0f});
    }
}

TEST_CASE("変形: 重ねる順で形が変わる・オフ・8 つまで") {
    Deformer twist = deformer(DeformType::Twist, DeformAxis::X, 90.0f, 0.0f);
    Deformer bend = deformer(DeformType::Bend, DeformAxis::X, 90.0f, 50.0f);
    const std::vector<Deformer> tb{twist, bend}, bt{bend, twist};
    const Vec3 p{200.0f, -20.0f, 0.0f};
    const Vec3 a = deform_point(resolve_deforms(tb, kBar), p);
    const Vec3 b = deform_point(resolve_deforms(bt, kBar), p);
    CHECK(text3d::length(a - b) > 5.0f);
    // オフのものは掛けない
    std::vector<Deformer> off{twist, bend};
    off[0].enabled = false;
    CHECK(resolve_deforms(off, kBar).size() == 1);
    // 8 つまで (M2-45)
    std::vector<Deformer> many(10, bend);
    CHECK(resolve_deforms(many, kBar).size() == static_cast<std::size_t>(kMaxDeformers));
    // 同じ軸のねじりを分けて重ねても、1 つにまとめたものと同じ形
    const std::vector<Deformer> parts(8, deformer(DeformType::Twist, DeformAxis::X, 22.5f, 0.0f));
    const Deformer whole = deformer(DeformType::Twist, DeformAxis::X, 180.0f, 0.0f);
    check_vec(deform_point(resolve_deforms(parts, kBar), p), deform_point(resolve_deforms(std::span(&whole, 1), kBar), p));
    // おかしな値のものは掛けない
    bend.amount = std::nanf("");
    CHECK(resolve_deforms(std::span(&bend, 1), kBar).empty());
}

TEST_CASE("変形: 切る細かさ") {
    const Deformer bend = deformer(DeformType::Bend, DeformAxis::X, 90.0f, 50.0f);
    SlicePlan p = slice_plan(std::span(&bend, 1), kBar, false);
    CHECK(p.count[0] == kSliceCount);
    CHECK(p.count[1] == 0);
    CHECK(p.count[2] == 0);
    CHECK(slice_plan(std::span(&bend, 1), kBar, true).count[0] == kDraftSliceCount);
    // 波打ちは波長が短いと細かく (2 の累乗)。波長を少し変えても同じ
    Deformer wave = deformer(DeformType::Wave, DeformAxis::X, 20.0f, 0.0f);
    wave.wavelength = 20.0f;  // 長さ 400 で 20 波 → 240 区間 → 256
    CHECK(slice_plan(std::span(&wave, 1), kBar, false).count[0] == 256);
    wave.wavelength = 22.0f;
    CHECK(slice_plan(std::span(&wave, 1), kBar, false).count[0] == 256);
    wave.wavelength = 1.0f;
    CHECK(slice_plan(std::span(&wave, 1), kBar, false).count[0] == kMaxSliceCount);
    // 軸ごと。オフ・平らな向きは切らない
    std::vector<Deformer> two{bend, deformer(DeformType::Taper, DeformAxis::Y, 50.0f, 0.0f)};
    p = slice_plan(two, kBar, false);
    CHECK(p.count[0] == kSliceCount);
    CHECK(p.count[1] == kSliceCount);
    two[1].enabled = false;
    CHECK(slice_plan(two, kBar, false).count[1] == 0);
    const Bounds flat{{-100.0f, -100.0f, 0.0f}, {100.0f, 100.0f, 0.0f}};
    const Deformer z = deformer(DeformType::Twist, DeformAxis::Z, 90.0f, 0.0f);
    CHECK(slice_plan(std::span(&z, 1), flat, false).empty());
    std::string k1, k2;
    append_slice_key(k1, slice_plan(std::span(&bend, 1), kBar, false));
    append_slice_key(k2, slice_plan(std::span(&bend, 1), kBar, true));
    CHECK(k1 != k2);
}

TEST_CASE("変形: 形を切っても面積・外接直方体は同じで、三角形は区間に収まる") {
    BasicShape box;
    box.kind = BasicShapeKind::Box;
    box.size = {400.0f, 40.0f, 40.0f};
    const text3d::TextMesh mesh = build_basic_shape_mesh(box);
    SlicePlan plan;
    plan.bounds = mesh.bounds;
    plan.count = {8, 0, 0};
    const text3d::TextMesh cut = slice_mesh(mesh, plan);
    CHECK(cut.triangle_count > mesh.triangle_count);
    CHECK(area(cut) == doctest::Approx(area(mesh)).epsilon(1e-4));
    CHECK(cut.bounds.min.x == mesh.bounds.min.x);
    const float lo = mesh.bounds.min.x, step = (mesh.bounds.max.x - lo) / 8.0f;
    bool inside = true;
    each_triangle(cut, [&](const MeshVertex* t) {
        const float a = std::min({t[0].pos.x, t[1].pos.x, t[2].pos.x});
        const float b = std::max({t[0].pos.x, t[1].pos.x, t[2].pos.x});
        const float k = std::floor((a - lo) / step + 1e-3f);
        if (b > lo + step * (k + 1.0f) + 1e-3f) inside = false;
    });
    CHECK(inside);
    // 2 つの軸で切る
    plan.count = {4, 4, 0};
    const text3d::TextMesh cut2 = slice_mesh(mesh, plan);
    CHECK(area(cut2) == doctest::Approx(area(mesh)).epsilon(1e-4));
    CHECK(cut2.triangle_count > cut.triangle_count / 2);
}

TEST_CASE("変形: 頂点を共有する形は共有したまま切り、すき間ができない") {
    SweepParams sp;
    sp.section = default_sweep_section();
    sp.rail = default_sweep_rail();
    const text3d::TextMesh mesh = build_sweep_mesh(sp, 0.5f);
    REQUIRE(!mesh.glyphs.empty());
    REQUIRE(!mesh.glyphs[0].indices.empty());
    SlicePlan plan;
    plan.bounds = mesh.bounds;
    plan.count = {32, 0, 0};
    const text3d::TextMesh cut = slice_mesh(mesh, plan);
    REQUIRE(!cut.glyphs[0].indices.empty());
    CHECK(cut.glyphs[0].indices.size() > mesh.glyphs[0].indices.size());
    CHECK(area(cut) == doctest::Approx(area(mesh)).epsilon(1e-4));
    // すき間が無い: どの辺も、逆向きの辺がある (管は閉じている)。UV の継ぎ目では同じ位置の頂点が 2 つある (M1-4) ので、
    // 頂点の番号ではなく位置で (少しでもずれればすき間) 比べる
    const auto open_edges = [](const text3d::ExtrudedGlyph& g) {
        std::map<std::array<float, 3>, std::uint32_t> ids;
        std::vector<std::uint32_t> at;
        for (const MeshVertex& v : g.walls) {
            const auto next = static_cast<std::uint32_t>(ids.size());
            at.push_back(ids.try_emplace({v.pos.x, v.pos.y, v.pos.z}, next).first->second);
        }
        std::vector<std::pair<std::uint32_t, std::uint32_t>> edges;
        for (std::size_t i = 0; i + 2 < g.indices.size(); i += 3) {
            for (std::size_t e = 0; e < 3; ++e) edges.emplace_back(at[g.indices[i + e]], at[g.indices[i + (e + 1) % 3]]);
        }
        std::sort(edges.begin(), edges.end());
        std::size_t open = 0;
        for (const auto& [a, b] : edges) {
            if (!std::binary_search(edges.begin(), edges.end(), std::make_pair(b, a))) ++open;
        }
        return open;
    };
    const std::size_t open_before = open_edges(mesh.glyphs[0]);
    CHECK(open_before > 0);
    CHECK(open_edges(cut.glyphs[0]) == open_before);  // 端 (ふたとの境目) の辺だけ
}

TEST_CASE("変形: 変形した外接直方体は変形した頂点を囲む") {
    BasicShape box;
    box.size = {400.0f, 40.0f, 40.0f};
    const text3d::TextMesh mesh = build_basic_shape_mesh(box);
    std::vector<Deformer> list{deformer(DeformType::Bend, DeformAxis::X, 270.0f, 50.0f),
                               deformer(DeformType::Wave, DeformAxis::X, 30.0f, 0.0f)};
    list[1].wavelength = 37.0f;
    list[1].direction = 90.0f;
    const auto ops = resolve_deforms(list, mesh.bounds);
    const text3d::TextMesh cut = slice_mesh(mesh, slice_plan(list, mesh.bounds, false));
    const Bounds b = deformed_bounds(ops, mesh.bounds);
    bool inside = true;
    each_triangle(cut, [&](const MeshVertex* t) {
        for (int i = 0; i < 3; ++i) {
            const Vec3 p = deform_point(ops, t[i].pos);
            if (p.x < b.min.x || p.y < b.min.y || p.z < b.min.z || p.x > b.max.x || p.y > b.max.y || p.z > b.max.z) {
                inside = false;
            }
        }
    });
    CHECK(inside);
    CHECK(b.max.x - b.min.x < 400.0f);  // 曲がって縮む
}

TEST_CASE("変形: 形の作り置き (値のキーでは切り直さない)") {
    Scene s;
    const std::string id = add_shape(s, BasicShapeKind::Box);
    Object o = *find_object(s, id);
    NoGlyphs fonts;
    ShapeBuilder builder;
    const auto plain = builder.get(o, ShapeQuality::Final, fonts);
    REQUIRE(plain.get() != nullptr);
    CHECK(plain->uncut_key.empty());
    o.deforms.push_back(deformer(DeformType::Bend, DeformAxis::X, 90.0f, 50.0f));
    const auto cut = builder.get(o, ShapeQuality::Final, fonts);
    REQUIRE(cut.get() != nullptr);
    CHECK(cut->version != plain->version);
    CHECK(cut->uncut_key == plain->key);
    CHECK(cut->base_key() == plain->key);
    CHECK(cut->mesh->triangle_count > plain->mesh->triangle_count);
    CHECK(builder.last(id, ShapeQuality::Final)->version == cut->version);
    // 角度・向き・基点を変えても同じ形
    o.deforms[0].amount = 45.0f;
    o.deforms[0].direction = 30.0f;
    o.deforms[0].base = 10.0f;
    CHECK(builder.get(o, ShapeQuality::Final, fonts)->version == cut->version);
    // 軸を変えると切り直す
    o.deforms[0].axis = DeformAxis::Y;
    const auto cut_y = builder.get(o, ShapeQuality::Final, fonts);
    CHECK(cut_y->version != cut->version);
    // 変形を消すと元の形
    o.deforms.clear();
    CHECK(builder.get(o, ShapeQuality::Final, fonts)->version == plain->version);
    CHECK(builder.last(id, ShapeQuality::Final)->version == plain->version);
}

TEST_CASE("変形: シーンファイル・キー・ダイアログの文字") {
    Scene s;
    const std::string id = add_shape(s, BasicShapeKind::Box);
    Object* o = nullptr;
    for (Object& x : s.objects) {
        if (x.id == id) o = &x;
    }
    REQUIRE(o != nullptr);
    Deformer w = make_deformer(DeformType::Wave);
    w.id = next_deformer_id(o->deforms);
    CHECK(w.id == "d1");
    w.axis = DeformAxis::Y;
    w.wavelength = 120.0f;
    w.phase = 45.0f;
    w.direction = 90.0f;
    w.enabled = false;
    o->deforms.push_back(w);
    Deformer t = make_deformer(DeformType::Twist);
    t.id = next_deformer_id(o->deforms);
    CHECK(t.id == "d2");
    o->deforms.push_back(t);

    Scene back;
    REQUIRE(parse_scene(write_scene(s), back).ok);
    const Object* b = find_object(back, id);
    REQUIRE(b != nullptr);
    REQUIRE(b->deforms.size() == 2);
    CHECK(b->deforms[0].id == "d1");
    CHECK(b->deforms[0].type == DeformType::Wave);
    CHECK(b->deforms[0].axis == DeformAxis::Y);
    CHECK_FALSE(b->deforms[0].enabled);
    CHECK(b->deforms[0].wavelength == doctest::Approx(120.0f));
    CHECK(b->deforms[0].phase == doctest::Approx(45.0f));
    CHECK(b->deforms[0].direction == doctest::Approx(90.0f));
    CHECK(b->deforms[1].type == DeformType::Twist);
    CHECK(b->deforms[1].amount == doctest::Approx(90.0f));

    // キー: id で指すので、並べ替えても同じ変形に掛かる
    const std::string target = id + ".deform.d2.amount";
    const std::vector<std::string> props = list_properties(s);
    CHECK(std::find(props.begin(), props.end(), target) != props.end());
    CHECK(std::find(props.begin(), props.end(), id + ".deform.d1.phase") != props.end());
    CHECK(std::find(props.begin(), props.end(), id + ".deform.d2.phase") == props.end());  // ねじりに位相は無い
    CHECK_FALSE(property_info(s, target).affects_shape);
    const float v0[] = {0.0f}, v1[] = {180.0f};
    set_key(s, target, 0.0, v0, 1e-6);
    set_key(s, target, 1.0, v1, 1e-6);
    std::swap(o->deforms[0], o->deforms[1]);
    const Scene at = evaluate(s, 0.5);
    CHECK(find_object(at, id)->deforms[0].amount == doctest::Approx(90.0f));
    CHECK(find_object(at, id)->deforms[1].wavelength == doctest::Approx(120.0f));
    // 変形を消すとキーも消える
    o->deforms.erase(o->deforms.begin());
    CHECK(prune_animation(s) == 1);
}

TEST_CASE("変形: 当たり判定は変形した形で") {
    Scene s;
    const std::string id = add_shape(s, BasicShapeKind::Box);
    Object* o = nullptr;
    for (Object& x : s.objects) {
        if (x.id == id) o = &x;
    }
    REQUIRE(o != nullptr);
    o->shape.size = {400.0f, 40.0f, 40.0f};
    Deformer d = make_deformer(DeformType::Bend);
    d.id = "d1";
    d.amount = 180.0f;
    o->deforms.push_back(d);
    NoGlyphs fonts;
    ShapeBuilder builder;
    const auto shape = builder.get(*o, ShapeQuality::Final, fonts);
    const FrameCamera cam = make_frame_camera(nullptr, 1280.0f, 720.0f, 720.0f);
    const auto mesh_of = [&](const Object&) { return shape->mesh.get(); };
    // 変形前の右端 (x = 190) は空、曲がった右端 (x = 127, y = -127 の辺り) に当たる
    const auto screen = [&](Vec3 p) { return text3d::project_to_screen(cam.view_proj, p, 1280.0f, 720.0f); };
    const text3d::ScreenPoint before = screen({190.0f, 0.0f, 0.0f});
    const text3d::ScreenPoint after = screen({127.0f, -127.0f, 0.0f});
    CHECK(pick_object(s, cam, 1280.0f, 720.0f, before.x, before.y, mesh_of).empty());
    CHECK(pick_object(s, cam, 1280.0f, 720.0f, after.x, after.y, mesh_of) == id);
}

TEST_CASE("変形: ノイズ (M2-28) の式と法線") {
    Deformer d = make_deformer(DeformType::Noise);
    d.id = "d1";
    d.amount = 10.0f;
    d.wavelength = 80.0f;
    d.detail = 3;
    const auto ops = resolve_deforms(std::span(&d, 1), kBar);
    REQUIRE(ops.size() == 1);
    text3d::NoiseField f;
    f.frequency = 1.0f / 80.0f;
    f.detail = 3;
    const Vec3 p{31.0f, -20.0f, 7.0f};
    check_vec(deform_point(ops, p), p + text3d::vector_noise(f, p) * 10.0f, 1e-3f);
    // 軸ごとの強さ: X と Y を 0 にすると Z だけ動く
    Deformer z = d;
    z.axes = {0.0f, 0.0f, 50.0f};
    const Vec3 q = deform_point(resolve_deforms(std::span(&z, 1), kBar), p);
    CHECK(q.x == p.x);
    CHECK(q.y == p.y);
    CHECK(std::abs(q.z - (p.z + text3d::vector_noise(f, p).z * 5.0f)) < 1e-3f);
    // 変化 360 度で元に戻る
    Deformer loop = d;
    loop.phase = 360.0f;
    check_vec(deform_point(resolve_deforms(std::span(&loop, 1), kBar), p), deform_point(ops, p), 1e-3f);
    // 法線: 面の上の少し離れた 2 点から作った接平面に垂直
    const float eps = deform_epsilon(ops, kBar);
    CHECK(eps <= 80.0f / 4.0f / 32.0f);
    const Vec3 n = deform_normal(ops, p, {0.0f, -1.0f, 0.0f}, eps);
    const Vec3 along = deform_point(ops, p + Vec3{0.5f, 0.0f, 0.0f}) - deform_point(ops, p - Vec3{0.5f, 0.0f, 0.0f});
    CHECK(std::abs(dot(text3d::normalize(along), n)) < 0.05f);
    CHECK(n.y < -0.3f);
    // 値が数でなければ掛けない
    d.offset.x = std::numeric_limits<float>::quiet_NaN();
    CHECK(resolve_deforms(std::span(&d, 1), kBar).empty());
}

TEST_CASE("変形: 頂点を CPU で変形する (レイトレーシングの形。M2-34)") {
    Deformer d = make_deformer(DeformType::Bend);
    d.id = "d1";
    d.amount = 90.0f;
    DrawDeform one;
    one.ops = resolve_deforms(std::span(&d, 1), kBar);
    one.eps = deform_epsilon(one.ops, kBar);
    const Vec3 p{40.0f, -20.0f, 5.0f}, n{0.0f, -1.0f, 0.0f};
    Vec3 q = p, m = n;
    one.vertex(q, m);
    check_vec(q, one.point(p), 1e-4f);
    check_vec(m, deform_normal(one.ops, p, n, one.eps), 1e-4f);
    // グループの座標 (形の座標を回して、ずらして、2 倍した所) で掛けても、先にその座標へ移した形を変形したのと同じ
    DrawDeform group = one;
    group.in_group = true;
    const float c = std::cos(0.7f), s = std::sin(0.7f);
    text3d::Mat4 to, from;  // 初めは単位行列
    to.m[0][0] = 2.0f * c;
    to.m[0][1] = -2.0f * s;
    to.m[1][0] = 2.0f * s;
    to.m[1][1] = 2.0f * c;
    to.m[2][2] = 2.0f;
    to.m[0][3] = 7.0f;
    from.m[0][0] = 0.5f * c;
    from.m[0][1] = 0.5f * s;
    from.m[1][0] = -0.5f * s;
    from.m[1][1] = 0.5f * c;
    from.m[2][2] = 0.5f;
    from.m[0][3] = -3.5f * c;
    from.m[1][3] = 3.5f * s;
    group.to = to;
    group.from = from;
    const auto move = [](const text3d::Mat4& a, Vec3 v, float w) {
        const text3d::Vec4 r = a * text3d::Vec4{v.x, v.y, v.z, w};
        return Vec3{r.x, r.y, r.z};
    };
    q = move(from, p, 1.0f);
    m = text3d::normalize(move(from, n, 0.0f));  // 回して同じだけ拡大する行列なので、法線も同じように移る
    group.vertex(q, m);
    check_vec(move(to, q, 1.0f), one.point(p), 1e-2f);
    check_vec(text3d::normalize(move(to, m, 0.0f)), deform_normal(one.ops, p, n, one.eps), 1e-3f);
}

TEST_CASE("変形: ノイズのために長い辺を割る") {
    Deformer d = make_deformer(DeformType::Noise);
    d.wavelength = 100.0f;
    d.detail = 1;
    SlicePlan p = slice_plan(std::span(&d, 1), kBar, false);
    CHECK(p.count == std::array<int, 3>{0, 0, 0});
    CHECK(p.max_edge == doctest::Approx(22.627417f));  // 100 / 3.5 px 以下の √2 の累乗
    // 強さ・変化・ずらしでは割り直さない
    Deformer moved = d;
    moved.amount = 0.0f;
    moved.phase = 77.0f;
    moved.offset = {5.0f, 6.0f, 7.0f};
    std::string k0, k1, k2;
    append_slice_key(k0, p);
    append_slice_key(k1, slice_plan(std::span(&moved, 1), kBar, false));
    CHECK(k0 == k1);
    d.detail = 2;
    append_slice_key(k2, slice_plan(std::span(&d, 1), kBar, false));
    CHECK(k0 != k2);
    CHECK(slice_plan(std::span(&d, 1), kBar, false).max_edge == doctest::Approx(11.313708f));
    CHECK(slice_plan(std::span(&d, 1), kBar, true).max_edge == doctest::Approx(22.627417f));
    // 数の目安に収める
    p = slice_plan(std::span(&d, 1), kBar, false);
    CHECK(fit_edge(p, 1000.0).max_edge == p.max_edge);
    CHECK(fit_edge(p, 1e8).max_edge > 50.0f);

    // 頂点を共有する形 (球) と、しない形 (箱)
    for (const BasicShapeKind kind : {BasicShapeKind::Sphere, BasicShapeKind::Box}) {
        CAPTURE(static_cast<int>(kind));
        BasicShape shape;
        shape.kind = kind;
        shape.size = {300.0f, 300.0f, 300.0f};
        const text3d::TextMesh mesh = build_basic_shape_mesh(shape);
        for (const float wavelength : {120.0f, 2.0f}) {
            d.wavelength = wavelength;
            const SlicePlan plan = fit_edge(slice_plan(std::span(&d, 1), mesh.bounds, false), mesh_area(mesh));
            const text3d::TextMesh cut = slice_mesh(mesh, plan);
            CHECK(cut.triangle_count > mesh.triangle_count);
            CHECK(cut.triangle_count < static_cast<std::size_t>(kNoiseTriangles * 3 / 2));
            CHECK(area(cut) == doctest::Approx(area(mesh)).epsilon(1e-3));
            CHECK(mesh_area(cut) == doctest::Approx(area(mesh)).epsilon(1e-3));
            // どの辺もおよそ上限より短く、どの辺にも逆向きの相手がある (すき間が無い)
            const auto key = [](Vec3 v) { return std::array<float, 3>{v.x + 0.0f, v.y + 0.0f, v.z + 0.0f}; };
            std::map<std::pair<std::array<float, 3>, std::array<float, 3>>, int> edges;
            float longest = 0.0f;
            each_triangle(cut, [&](const MeshVertex* t) {
                for (int i = 0; i < 3; ++i) {
                    const Vec3 a = t[i].pos, b = t[(i + 1) % 3].pos;
                    longest = std::max(longest, text3d::length(a - b));
                    if (wavelength > 100.0f && kind == BasicShapeKind::Box) edges[{key(a), key(b)}] += 1;
                }
            });
            CHECK(longest <= plan.max_edge * 2.0f);  // 分けた点どうしを結ぶ辺は 2 辺の和まで
            int open = 0;
            for (const auto& [e, n] : edges) {
                const auto it = edges.find({e.second, e.first});
                if (it == edges.end() || it->second != n) ++open;
            }
            CHECK(open == 0);
        }
    }
}

TEST_CASE("変形: ノイズの外接直方体") {
    BasicShape sphere;
    sphere.kind = BasicShapeKind::Sphere;
    sphere.size = {300.0f, 300.0f, 300.0f};
    const text3d::TextMesh mesh = build_basic_shape_mesh(sphere);
    for (const text3d::NoiseKind kind : {text3d::NoiseKind::Smooth, text3d::NoiseKind::Ridged}) {
        std::vector<Deformer> list{make_deformer(DeformType::Noise), deformer(DeformType::Twist, DeformAxis::Y, 60.0f, 50.0f)};
        list[0].id = "d2";
        list[0].noise = kind;
        list[0].amount = 40.0f;
        const auto ops = resolve_deforms(list, mesh.bounds);
        const text3d::TextMesh cut = slice_mesh(mesh, slice_plan(list, mesh.bounds, false));
        const Bounds b = deformed_bounds(ops, mesh.bounds);
        int outside = 0;
        each_triangle(cut, [&](const MeshVertex* t) {
            const Vec3 v = deform_point(ops, t[0].pos);
            if (v.x < b.min.x || v.y < b.min.y || v.z < b.min.z || v.x > b.max.x || v.y > b.max.y || v.z > b.max.z) ++outside;
        });
        CHECK(outside == 0);
        CHECK(b.max.y - b.min.y < 500.0f);
    }
}

TEST_CASE("変形: 厚い形を強く曲げても、内側が弧の中心を越えて裏返らない (M2-42)") {
    // 260 x 220 の箱を 170 度: 弧の半径は 87.6 で、内側の面 (中心の線から 110) は中心の向こうになる
    const Bounds box{{-130.0f, -110.0f, -60.0f}, {130.0f, 110.0f, 60.0f}};
    for (const float angle : {170.0f, -170.0f, 360.0f, 30.0f}) {
        CAPTURE(angle);
        const auto ops = resolve_deforms(std::vector<Deformer>{deformer(DeformType::Bend, DeformAxis::X, angle, 50.0f)}, box);
        const float eps = deform_epsilon(ops, box);
        const float radius = 260.0f / (std::abs(angle) * kPi / 180.0f);
        int flipped = 0;
        for (int i = 0; i <= 20; ++i) {
            for (int j = 0; j <= 20; ++j) {
                const Vec3 p{-130.0f + 13.0f * static_cast<float>(i), -110.0f + 11.0f * static_cast<float>(j), 60.0f};
                // 曲げる面の中の向きは変わらないので、奥を向いた面は奥を向いたまま
                if (!(deform_normal(ops, p, {0.0f, 0.0f, 1.0f}, eps).z > 0.99f)) ++flipped;
                // 弧の中心から 1 割より離れた所は、そのまま円弧 (半径 = 弧の半径 - 中心の線からの距離)
                const float w = angle > 0.0f ? -p.y : p.y;  // 上が内側
                const Vec3 q = deform_point(ops, p);
                const float r = std::hypot(q.x, q.y + (angle > 0.0f ? radius : -radius));
                if (w < radius * 0.9f) {
                    CHECK(r == doctest::Approx(radius - w).epsilon(0.002));
                } else {
                    CHECK(r <= radius * 0.101f);
                    CHECK(r > 0.0f);
                }
            }
        }
        CHECK(flipped == 0);
    }
}

TEST_CASE("変形: ノイズのシーンデータとキー") {
    Scene s;
    const std::string id = add_shape(s, BasicShapeKind::Box);
    Deformer d = make_deformer(DeformType::Noise);
    d.id = "d1";
    d.noise = text3d::NoiseKind::Ridged;
    d.amount = 33.0f;
    d.wavelength = 77.0f;
    d.detail = 4;
    d.phase = 45.0f;
    d.axes = {10.0f, 20.0f, 30.0f};
    d.offset = {1.0f, 2.0f, 3.0f};
    s.objects.back().deforms.push_back(d);
    REQUIRE(s.objects.back().id == id);
    const std::string text = write_scene(s);
    CHECK(text.find("\"noise\": \"ridged\"") != std::string::npos);
    CHECK(text.find("\"base\"") == std::string::npos);
    Scene back;
    const LoadResult loaded = parse_scene(text, back);
    REQUIRE(loaded.ok);
    CHECK(loaded.warnings.empty());
    const Deformer& r = find_object(back, id)->deforms.at(0);
    CHECK(r.type == DeformType::Noise);
    CHECK(r.noise == text3d::NoiseKind::Ridged);
    CHECK(r.amount == 33.0f);
    CHECK(r.wavelength == 77.0f);
    CHECK(r.detail == 4);
    CHECK(r.phase == 45.0f);
    check_vec(r.axes, d.axes, 0.0f);
    check_vec(r.offset, d.offset, 0.0f);

    const std::string key = id + ".deform.d1.";
    for (const char* name : {"amount", "wavelength", "phase", "axes", "offset"}) CHECK(!read_property(s, key + name).empty());
    CHECK(read_property(s, key + "axes").size() == 3);
    CHECK(read_property(s, key + "base").empty());
    CHECK(read_property(s, key + "direction").empty());
    const std::vector<float> from{0.0f}, to{360.0f};
    set_key(s, key + "phase", 0.0, from, 1e-3);
    set_key(s, key + "phase", 1.0, to, 1e-3);
    const Scene mid = evaluate(s, 0.5);
    CHECK(std::abs(find_object(mid, id)->deforms.at(0).phase - 180.0f) < 40.0f);
}

TEST_CASE("変形: 省くときの箱は、強い変形を重ねても形がはみ出さない (M2-52)") {
    std::uint32_t state = 12345;
    const auto pick = [&](float lo, float hi) {  // どの環境でも同じ乱数
        state = state * 1664525u + 1013904223u;
        return lo + (hi - lo) * static_cast<float>(state >> 8) / 16777215.0f;
    };
    int beyond = 0;  // 今までの箱 (shape_box) からはみ出した点。0 なら、この試験では広げる意味を確かめられていない
    for (int round = 0; round < 1200; ++round) {
        const Vec3 half{pick(5.0f, 300.0f), pick(5.0f, 300.0f), pick(5.0f, 300.0f)};
        const Bounds rest{half * -1.0f, half};
        std::vector<Deformer> list;
        for (int i = 0; i <= round % kMaxDeformers; ++i) {
            const auto type = static_cast<DeformType>(static_cast<int>(pick(0.0f, 4.99f)));
            float amount = pick(0.0f, 60.0f);  // 波打ち・ノイズ (px)
            if (type == DeformType::Bend) amount = pick(-360.0f, 360.0f);
            if (type == DeformType::Twist) amount = pick(-720.0f, 720.0f);
            if (type == DeformType::Taper) amount = pick(-100.0f, 200.0f);
            Deformer d = deformer(type, static_cast<DeformAxis>(static_cast<int>(pick(0.0f, 2.99f))), amount, pick(0.0f, 100.0f));
            d.id = "d" + std::to_string(i + 1);
            d.direction = pick(0.0f, 360.0f);
            d.wavelength = pick(20.0f, 400.0f);
            d.phase = pick(0.0f, 360.0f);
            list.push_back(d);
        }
        DrawDeform deform;
        deform.ops = resolve_deforms(list, rest);
        const Bounds plain = deform.shape_box(rest), wide = deform.cull_box(rest);
        int outside = 0;
        for (int i = 0; i < 300; ++i) {
            Vec3 p{pick(-half.x, half.x), pick(-half.y, half.y), pick(-half.z, half.z)};
            if (i % 3 == 0) p.x = i % 2 == 0 ? half.x : -half.x;
            if (i % 3 == 1) p.y = i % 2 == 0 ? half.y : -half.y;
            if (i % 3 == 2) p.z = i % 2 == 0 ? half.z : -half.z;
            const Vec3 q = deform.point(p);
            const auto out = [&](const Bounds& b) { return q.x < b.min.x || q.y < b.min.y || q.z < b.min.z || q.x > b.max.x || q.y > b.max.y || q.z > b.max.z; };
            if (out(plain)) ++beyond;
            if (out(wide)) ++outside;
        }
        CAPTURE(round);
        CHECK(outside == 0);
    }
    CHECK(beyond > 0);
    // 変形が無ければ広げない
    const Bounds same = DrawDeform{}.cull_box(kBar);
    check_vec(same.min, kBar.min, 0.0f);
    check_vec(same.max, kBar.max, 0.0f);
}
