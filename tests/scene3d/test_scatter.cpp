// M2-49 散布 (1 つの形の写しを範囲に並べるモディファイア) のテスト
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "../test_helpers.hpp"
#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scatter.hpp"
#include "scene3d/scene_copies.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"

using namespace scene3d;
using text3d::CopyOrder;
using text3d::Mat4;
using text3d::Vec3;

namespace {

Object& object_of(Scene& scene, const std::string& id) {
    for (Object& o : scene.objects) {
        if (o.id == id) return o;
    }
    throw std::runtime_error("no object");
}

std::string add_box(Scene& scene, Vec3 size, const std::string& parent = {}) {
    const std::string id = add_shape(scene, BasicShapeKind::Box);
    Object& o = object_of(scene, id);
    o.shape.size = size;
    o.transform.position = {};
    o.parent = parent;
    return id;
}

// 散布を足して、その設定を返す
ScatterSettings& scatter(Object& o) {
    REQUIRE_FALSE(add_scatter_step(o).empty());
    return o.deforms.back().scatter;
}

Deformer& push(Object& o, DeformType type, DeformAxis axis, float amount) {
    Deformer d = make_deformer(type);
    d.id = next_deformer_id(o.deforms);
    d.axis = axis;
    d.amount = amount;
    o.deforms.push_back(d);
    return o.deforms.back();
}

class NoGlyphs : public GlyphSourceFactory {
public:
    std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
};

// シーンの形を全部作る
struct Built {
    ShapeBuilder builder;
    NoGlyphs glyphs;
    SceneIds ids;
    std::map<std::string, std::shared_ptr<const BuiltShape>> shapes;
    explicit Built(const Scene& scene) : ids(scene) {
        SceneShapes all(builder, scene, ShapeQuality::Final, glyphs, &ids);
        for (const FrameObject& fo : frame_objects(scene)) shapes[fo.object->id] = all.get(*fo.object);
    }
    const text3d::TextMesh& mesh(const std::string& id) const { return *shapes.at(id)->mesh; }
    std::shared_ptr<const CopyList> copies(const Scene& scene, const std::string& id) const {
        return SceneCopies(scene, {}, &ids).get(*find_object(scene, id), mesh(id));
    }
};

// 範囲に散らした写し。ピボットの座標のまま
std::vector<CopyMatrix> scatter_matrices(const ScatterSettings& s, const Vec3& pivot) {
    CopyPlacement p;
    p.anchor = pivot;
    return place_copies(*make_spots({s, pivot, {}, 1.0f, nullptr}), p)->items;
}

Vec3 center_of(const CopyMatrix& c, Vec3 pivot = {}) { return text3d::copy_point(c, pivot); }
float scale_of(const CopyMatrix& c) { return text3d::length({c.m[0][0], c.m[1][0], c.m[2][0]}); }
bool same(const CopyMatrix& a, const CopyMatrix& b) { return std::memcmp(&a, &b, sizeof a) == 0; }
bool close(const CopyMatrix& a, const CopyMatrix& b, float eps) {
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j) {
            if (!(std::abs(a.m[i][j] - b.m[i][j]) <= eps)) return false;
        }
    }
    return true;
}

}  // namespace

TEST_CASE("散布: 同じ値からいつも同じ並び。数を増やしても前の写しは動かない。乱数で変わる") {
    ScatterSettings s;
    s.count = 200.0f;
    const Vec3 pivot{10.0f, 40.0f, -5.0f};
    const std::vector<CopyMatrix> a = scatter_matrices(s, pivot), again = scatter_matrices(s, pivot);
    REQUIRE(a.size() == 200);
    CHECK(std::equal(a.begin(), a.end(), again.begin(), same));
    for (const float spacing : {0.0f, 60.0f}) {
        s.spacing = spacing;
        s.count = 80.0f;
        const std::vector<CopyMatrix> few = scatter_matrices(s, pivot);
        s.count = 200.0f;
        const std::vector<CopyMatrix> many = scatter_matrices(s, pivot);
        REQUIRE(few.size() == 80);
        REQUIRE(many.size() == 200);
        CHECK(std::equal(few.begin(), few.end(), many.begin(), same));
    }
    s.spacing = 0.0f;
    s.seed = 2;
    const std::vector<CopyMatrix> other = scatter_matrices(s, pivot);
    int moved = 0;
    for (std::size_t i = 0; i < a.size(); ++i) moved += text3d::length(center_of(a[i], pivot) - center_of(other[i], pivot)) > 1.0f;
    CHECK(moved > 190);
    // 回転・拡大の設定を変えても、場所は動かない
    ScatterSettings turned;
    turned.count = 200.0f;
    turned.rotation_random = {30.0f, 90.0f, 10.0f};
    turned.scale_min = 20.0f;
    const std::vector<CopyMatrix> b = scatter_matrices(turned, pivot);
    for (std::size_t i = 0; i < a.size(); ++i) CHECK(text3d::length(center_of(a[i], pivot) - center_of(b[i], pivot)) < 0.01f);
}

TEST_CASE("散布: 範囲の形 (直方体・円柱・球) の中に、かたよらずに並ぶ") {
    ScatterSettings s;
    s.count = 4000.0f;
    s.size = {600.0f, 200.0f, 400.0f};
    const Vec3 pivot{7.0f, -3.0f, 11.0f};
    for (const ScatterArea area : {ScatterArea::Box, ScatterArea::Cylinder, ScatterArea::Sphere}) {
        s.area = area;
        CAPTURE(scatter_area_label(area));
        Vec3 sum{};
        int inner = 0;  // 半分の大きさの範囲に入る数
        const std::vector<CopyMatrix> list = scatter_matrices(s, pivot);
        REQUIRE(list.size() == 4000);
        for (const CopyMatrix& c : list) {
            const Vec3 p = center_of(c, pivot) - pivot;  // ピボットの行き先 = 範囲の中の点
            const Vec3 u{p.x / 300.0f, p.y / 100.0f, p.z / 200.0f};
            const float round = area == ScatterArea::Cylinder ? u.x * u.x + u.z * u.z : dot(u, u);
            CHECK(std::max({std::abs(u.x), std::abs(u.y), std::abs(u.z)}) <= 1.0001f);
            if (area != ScatterArea::Box) CHECK(round <= 1.0001f);
            const bool in = area == ScatterArea::Box ? std::max({std::abs(u.x), std::abs(u.y), std::abs(u.z)}) < 0.5f
                                                     : round < 0.25f && (area == ScatterArea::Sphere || std::abs(u.y) < 0.5f);
            inner += in ? 1 : 0;
            sum = sum + u;
        }
        CHECK(text3d::length(sum * (1.0f / 4000.0f)) < 0.05f);
        CHECK(static_cast<double>(inner) / 4000.0 == doctest::Approx(0.125).epsilon(0.12));  // 半分の大きさ = 体積は 1/8
    }
    // 厚みの無い向きには広がらない
    s.size.y = 0.0f;
    s.area = ScatterArea::Cylinder;
    for (const CopyMatrix& c : scatter_matrices(s, pivot)) CHECK(center_of(c, pivot).y == doctest::Approx(pivot.y).epsilon(1e-4));
}

TEST_CASE("散布: 数・密度・間隔・回転・拡大率") {
    ScatterSettings s;
    s.count = 12.6f;
    CHECK(scatter_target(s) == 13);
    s.count = 1.0e9f;
    CHECK(scatter_target(s) == kMaxCopies);
    s.count = -4.0f;
    CHECK(scatter_target(s) == 0);
    CHECK(scatter_matrices(s, {}).empty());
    s.count = std::nanf("");
    CHECK(scatter_target(s) == 0);
    // 密度: 100 px の立方体・正方形・長さあたり
    s.by_density = true;
    s.density = 2.0f;
    s.size = {500.0f, 200.0f, 300.0f};
    CHECK(scatter_target(s) == 60);
    s.size.y = 0.0f;
    CHECK(scatter_target(s) == 30);
    s.area = ScatterArea::Cylinder;
    CHECK(scatter_target(s) == 24);  // 円は四角の π/4
    s.area = ScatterArea::Box;
    s.size = {500.0f, 0.0f, 0.0f};
    CHECK(scatter_target(s) == 10);
    s.size = {};
    CHECK(scatter_target(s) == 0);

    // 間隔: どの 2 つも近づきすぎない。入りきらなければ途中で終わる
    ScatterSettings g;
    g.size = {400.0f, 0.0f, 400.0f};
    g.count = 1000.0f;
    g.spacing = 50.0f;
    const std::vector<CopyMatrix> list = scatter_matrices(g, {});
    CHECK(list.size() > 30);
    CHECK(list.size() < 100);
    for (std::size_t i = 0; i < list.size(); ++i) {
        for (std::size_t j = i + 1; j < list.size(); ++j) CHECK(text3d::length(center_of(list[i]) - center_of(list[j])) >= 49.99f);
    }

    // 回転・拡大率: 範囲の中でばらつく。0 と 100% なら元のまま
    ScatterSettings r;
    r.count = 500.0f;
    r.rotation_random = {0.0f, 30.0f, 0.0f};
    r.scale_min = 50.0f;
    r.scale_max = 200.0f;
    float lo = 10.0f, hi = 0.0f, turn = 0.0f;
    for (const CopyMatrix& c : scatter_matrices(r, {})) {
        const float k = scale_of(c);
        lo = std::min(lo, k);
        hi = std::max(hi, k);
        turn = std::max(turn, std::abs(std::atan2(c.m[0][2], c.m[0][0])) * 57.29578f);
        CHECK(c.m[1][1] == doctest::Approx(k).epsilon(1e-3));  // 縦の軸は傾かない
    }
    CHECK(lo > 0.499f);
    CHECK(lo < 0.52f);
    CHECK(hi < 2.001f);
    CHECK(hi > 1.95f);
    CHECK(turn < 30.01f);
    CHECK(turn > 28.0f);
    r.rotation_random = {};
    r.rotation = {0.0f, 90.0f, 0.0f};
    r.scale_min = r.scale_max = 100.0f;
    const text3d::Mat3 quarter = text3d::rotation_xyz(0.0f, 90.0f, 0.0f);
    for (const CopyMatrix& c : scatter_matrices(r, {})) {
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) CHECK(c.m[i][j] == doctest::Approx(quarter.m[i][j]).epsilon(1e-5));
        }
    }
}

TEST_CASE("写しの行列: 点・法線・外接直方体・奥からの順") {
    const Mat4 m = text3d::make_transform(text3d::rotation_xyz(20.0f, -35.0f, 70.0f), {5.0f, -8.0f, 12.0f});
    CopyMatrix c = text3d::to_copy(m);
    for (int j = 0; j < 3; ++j) c.m[1][j] *= 3.0f;  // 向きごとに違う大きさでも、法線は面に垂直なまま
    const Vec3 a{1.0f, 2.0f, 3.0f}, u{4.0f, -1.0f, 0.5f}, v{-2.0f, 0.3f, 5.0f};
    const Vec3 at = text3d::copy_point(c, a);
    const Vec3 du = text3d::copy_point(c, a + u) - at, dv = text3d::copy_point(c, a + v) - at;
    const Vec3 n = text3d::normalize(text3d::copy_normal(c, cross(u, v)));
    CHECK(text3d::length(n - text3d::normalize(cross(du, dv))) < 1e-4f);
    CHECK(close(text3d::to_copy(text3d::to_mat4(c)), c, 0.0f));

    CopyList list;
    const text3d::Bounds box{{-1.0f, -1.0f, -1.0f}, {1.0f, 1.0f, 1.0f}};
    CHECK(text3d::length(copies_bounds(list, box).min) == doctest::Approx(0.0f));
    for (const float z : {10.0f, 30.0f, 20.0f}) list.items.push_back(text3d::to_copy(text3d::make_transform(text3d::Mat3{}, {0.0f, 0.0f, z})));
    const text3d::Bounds all = copies_bounds(list, box);
    CHECK(all.min.z == doctest::Approx(9.0f));
    CHECK(all.max.z == doctest::Approx(31.0f));
    CHECK(all.max.x == doctest::Approx(1.0f));
    Mat4 depth;  // w = z
    depth.m[3][2] = 1.0f;
    depth.m[3][3] = 0.0f;
    CHECK(copies_to_draw(list, box, depth, CopyOrder::BackToFront) == std::vector<std::uint32_t>{1, 2, 0});
    CHECK(copies_to_draw(list, box, depth, CopyOrder::FrontToBack) == std::vector<std::uint32_t>{0, 2, 1});
    CHECK(copies_to_draw(list, box, depth, CopyOrder::Listed) == std::vector<std::uint32_t>{0, 1, 2});
}

TEST_CASE("描く写しを選ぶ: 画面に掛かるものは残し、離れたものは省く (M2-52)") {
    // カメラは写しの並びの中。右下へ少し向けた透視と、ライトの影と同じ正射影
    const text3d::Bounds box{{-6.0f, -30.0f, -4.0f}, {9.0f, 2.0f, 5.0f}};
    CopyList list;
    ScatterSettings s;
    s.size = {900.0f, 700.0f, 900.0f};
    s.count = 6000.0f;  // 分けて並べて調べる数
    s.rotation_random = {180.0f, 180.0f, 180.0f};
    s.scale_min = 20.0f;
    s.scale_max = 300.0f;
    list.items = place_copies(*make_spots({s, {}, {}, 1.0f, nullptr}), {})->items;
    REQUIRE(list.items.size() == 6000);
    Mat4 lens;  // x・y を 1.5 倍、w = z
    lens.m[0][0] = lens.m[1][1] = 1.5f;
    lens.m[3][2] = 1.0f;
    lens.m[3][3] = 0.0f;
    Mat4 flat;
    flat.m[0][0] = flat.m[1][1] = 1.0f / 200.0f;
    const Mat4 turn = text3d::make_transform(text3d::rotation_xyz(15.0f, 40.0f, 5.0f), {30.0f, -20.0f, 60.0f});
    for (const Mat4& clip : {lens * turn, flat * turn}) {
        for (const float margin : {0.0f, 0.2f}) {
            const std::vector<std::uint32_t> draws = copies_to_draw(list, box, clip, CopyOrder::Listed, {margin, 0.0f});
            std::vector<char> drawn(list.items.size());
            for (const std::uint32_t k : draws) drawn[k] = 1;
            std::size_t touching = 0, missed = 0, far_off = 0;
            for (std::size_t k = 0; k < list.items.size(); ++k) {
                const Mat4 m = clip * text3d::to_mat4(list.items[k]);
                bool in = false;
                float left = 1e9f, right = 1e9f, top = 1e9f, bottom = 1e9f;  // 端より外へ出ている量の、一番小さい所
                for (int i = 0; i < 9 * 9 * 9; ++i) {  // 箱の中の点
                    const auto at = [&](float a, float b, int n) { return a + (b - a) * static_cast<float>(n) / 8.0f; };
                    const text3d::Vec4 p = m * text3d::Vec4{at(box.min.x, box.max.x, i % 9), at(box.min.y, box.max.y, i / 9 % 9), at(box.min.z, box.max.z, i / 81), 1.0f};
                    const float w = p.w * (1.0f + margin);
                    in = in || (std::abs(p.x) <= w && std::abs(p.y) <= p.w);
                    left = std::min(left, -p.x - w);
                    right = std::min(right, p.x - w);
                    top = std::min(top, -p.y - p.w);
                    bottom = std::min(bottom, p.y - p.w);
                }
                touching += in;
                missed += in && !drawn[k];
                far_off += drawn[k] && std::max({left, right, top, bottom}) > 0.02f * std::abs(m.m[3][3]) + 0.02f;
            }
            CHECK(touching > 100);
            CHECK(missed == 0);
            CHECK(far_off == 0);  // 端の外にあると分かるものは、残さない
            CHECK(draws.size() < list.items.size() / 2);
            // 順だけを変えても、選ぶものは同じ
            for (const CopyOrder order : {CopyOrder::FrontToBack, CopyOrder::BackToFront}) {
                std::vector<std::uint32_t> other = copies_to_draw(list, box, clip, order, {margin, 0.0f});
                const text3d::Vec3 mid = (box.min + box.max) * 0.5f;
                const auto depth = [&](std::uint32_t k) {
                    const text3d::Vec3 p = text3d::copy_point(list.items[k], mid);
                    return clip.m[3][0] * p.x + clip.m[3][1] * p.y + clip.m[3][2] * p.z + clip.m[3][3];
                };
                float worst = 0.0f;
                for (std::size_t i = 1; i < other.size(); ++i) {
                    const float step = depth(other[i]) - depth(other[i - 1]);
                    worst = std::max(worst, order == CopyOrder::BackToFront ? step : -step);
                }
                CHECK(worst < (order == CopyOrder::BackToFront ? 1e-3f : 3.0f));
                std::sort(other.begin(), other.end());
                CHECK(other == draws);
            }
        }
    }
    // 正面を向いた同じ平面の写しは、奥行きの丸めの差があっても並びのまま (重なりの上下が入れ替わらない)
    CopyList plane;
    for (int i = 0; i < 50; ++i) plane.items.push_back(text3d::to_copy(text3d::make_transform(text3d::Mat3{}, {0.0f, 0.0f, 500.0f + 1e-3f * static_cast<float>(i * 7 % 5)})));
    const std::vector<std::uint32_t> kept = copies_to_draw(plane, box, lens, CopyOrder::FrontToBack);
    CHECK(kept.size() == 50);
    CHECK(std::is_sorted(kept.begin(), kept.end()));
    // 「全部」は画面の外の写しも省かず、並びのまま (レイトレースのくじは写しの番号で引く)
    CopyList beside = plane;
    beside.items[3].m[0][3] = 1e6f;
    CHECK(copies_to_draw(beside, box, lens, CopyOrder::Listed).size() == 49);
    const std::vector<std::uint32_t> all = copies_to_draw(beside, box, lens, CopyOrder::All);
    CHECK(all.size() == 50);
    CHECK(std::is_sorted(all.begin(), all.end()));
    // 数でない値の行列は、省かずに並びのまま
    Mat4 broken;
    broken.m[3][3] = std::numeric_limits<float>::quiet_NaN();
    CHECK(copies_to_draw(list, box, broken, CopyOrder::BackToFront).size() == list.items.size());
    CHECK(copies_to_draw(CopyList{}, box, lens, CopyOrder::FrontToBack).empty());
}

TEST_CASE("散布より後ろの変形: 写しの場所と向きだけを動かす") {
    Scene s;
    const std::string id = add_box(s, {20.0f, 20.0f, 20.0f});
    ScatterSettings& f = scatter(object_of(s, id));
    f.size = {600.0f, 0.0f, 0.0f};
    f.count = 40.0f;
    f.rotation_random = {};
    f.scale_min = f.scale_max = 100.0f;
    const std::vector<CopyMatrix> flat = Built(s).copies(s, id)->items;
    Deformer& bend = push(object_of(s, id), DeformType::Bend, DeformAxis::X, 180.0f);
    const Built b(s);
    CHECK(draw_deform(s, object_of(s, id), b.mesh(id)).empty());  // 形は曲げない
    const std::vector<CopyMatrix> bent = b.copies(s, id)->items;
    REQUIRE(bent.size() == flat.size());
    // 範囲 (範囲 600 + 箱 20 の幅) を半円に: 中心から半径までの距離が同じになる
    const float radius = 620.0f / 3.14159265f;
    for (std::size_t i = 0; i < bent.size(); ++i) {
        const float angle = center_of(flat[i]).x / radius;
        const Vec3 p = center_of(bent[i]);
        CHECK(std::abs(p.x) == doctest::Approx(std::abs(std::sin(angle)) * radius).epsilon(0.01));
        CHECK(std::abs(p.y) == doctest::Approx((1.0f - std::cos(angle)) * radius).epsilon(0.01));
        CHECK(scale_of(bent[i]) == doctest::Approx(1.0f).epsilon(0.01));  // 曲げの線の上では大きさは変わらない
        const float along = std::acos(std::clamp(bent[i].m[0][0], -1.0f, 1.0f));  // 向きも弧に沿う
        CHECK(along == doctest::Approx(std::abs(angle)).epsilon(0.02));
        // 縮み・ゆがみは入らない (列どうしが直交)
        const Vec3 x{bent[i].m[0][0], bent[i].m[1][0], bent[i].m[2][0]}, y{bent[i].m[0][1], bent[i].m[1][1], bent[i].m[2][1]};
        CHECK(std::abs(dot(x, y)) < 1e-3f);
    }
    // 散布をオフにすると、後ろの変形は元の 1 つに掛かる
    bend.enabled = true;
    object_of(s, id).deforms[0].enabled = false;
    const Built off(s);
    CHECK_FALSE(off.copies(s, id));
    CHECK_FALSE(draw_deform(s, object_of(s, id), off.mesh(id)).empty());
}

TEST_CASE("段の並べ替え: 離れた所へ動かせるのは、間の段を 1 つずつ越えられるときだけ") {
    const auto ids = [](const Object& o) {
        std::string out;
        for (const Deformer& d : o.deforms) out += d.id;
        return out;
    };
    const auto host = [](ObjectType type, std::initializer_list<DeformType> types) {
        Object o;
        o.type = type;
        for (const DeformType t : types) {
            Deformer d = make_deformer(t);
            d.id = std::string(1, static_cast<char>('a' + o.deforms.size()));
            o.deforms.push_back(d);
        }
        return o;
    };
    // a ねじり・b くり抜き・c 散布・d 曲げ・e 波
    const Object shape = host(ObjectType::Shape, {DeformType::Twist, DeformType::Boolean, DeformType::Scatter, DeformType::Bend, DeformType::Wave});
    Object o = shape;
    CHECK(move_step(o, 0, 3));  // 変形は散布もくり抜きも越えられる
    CHECK(ids(o) == "bcdae");
    CHECK(move_step(o, 3, 0));
    CHECK(ids(o) == "abcde");
    CHECK_FALSE(move_step(o, 2, 0));  // 散布はくり抜きの上へ出られない
    CHECK_FALSE(move_step(o, 1, 4));  // くり抜きは散布の下へ出られない
    CHECK_FALSE(move_step(o, 1, 1));  // 動かない
    CHECK_FALSE(move_step(o, 5, 0));  // 無い番号
    CHECK_FALSE(move_step(o, 0, 5));
    CHECK(ids(o) == "abcde");
    CHECK(move_step(o, 2, 4));  // 散布は下へなら
    CHECK(ids(o) == "abdec");

    // どの動かし方も、can_move_step で 1 つずつ動かしたのと同じ (ふつうのグループの決まりも)
    const Object group = host(ObjectType::Empty, {DeformType::Taper, DeformType::Scatter, DeformType::Bend, DeformType::Twist});
    for (const Object& start : {shape, group}) {
        const std::size_t n = start.deforms.size();
        for (std::size_t from = 0; from < n; ++from) {
            for (std::size_t to = 0; to < n; ++to) {
                Object by_one = start;
                bool ok = from != to;
                for (std::size_t at = from; ok && at != to;) {
                    const std::size_t next = to < at ? at - 1 : at + 1;
                    ok = can_move_step(by_one, at, to < at ? -1 : 1);
                    if (ok) std::swap(by_one.deforms[at], by_one.deforms[next]);
                    at = next;
                }
                Object moved = start;
                CHECK(can_move_step_to(start, from, to) == ok);
                CHECK(move_step(moved, from, to) == ok);
                CHECK(ids(moved) == ids(ok ? by_one : start));
            }
        }
    }
    Object g = group;
    CHECK_FALSE(move_step(g, 1, 2));  // ふつうのグループでは、変形を散布より上へ出せない
    CHECK_FALSE(move_step(g, 3, 0));
    CHECK(move_step(g, 0, 3));  // 上で使っていない変形は、下へ出せる
    CHECK(ids(g) == "bcda");
}

TEST_CASE("散布の段: 1 つだけ・くり抜き・合体より後ろに置く") {
    Scene s;
    const std::string box = add_box(s, {200.0f, 200.0f, 200.0f});
    const std::string hole = add_box(s, {50.0f, 50.0f, 400.0f}, box);
    Object& o = object_of(s, box);
    push(o, DeformType::Twist, DeformAxis::Y, 20.0f);
    scatter(o);
    CHECK(scatter_step_count(o) == 1);
    CHECK(add_scatter_step(o).empty());  // 2 つめは足せない
    // くり抜きは散布のすぐ前へ入る
    REQUIRE_FALSE(add_boolean_step(s, box, hole, BooleanOp::Subtract).empty());
    Object& h = object_of(s, box);
    REQUIRE(h.deforms.size() == 3);
    CHECK(h.deforms[1].combines());
    CHECK(h.deforms[2].scatters());
    CHECK(deform_count(h) == 1);
    CHECK(boolean_step_count(h) == 1);
    CHECK(shape_deforms(h).size() == 2);
    // 入れかえられるのは、散布がくり抜きの前へ出ないとき
    CHECK_FALSE(can_move_step(h, 0, -1));
    CHECK(can_move_step(h, 0, 1));
    CHECK(can_move_step(h, 1, -1));
    CHECK_FALSE(can_move_step(h, 1, 1));
    CHECK_FALSE(can_move_step(h, 2, -1));
    CHECK_FALSE(can_move_step(h, 2, 1));
    push(h, DeformType::Bend, DeformAxis::X, 30.0f);
    CHECK(can_move_step(h, 2, 1));
    CHECK(can_move_step(h, 3, -1));
    // 前に置かれた並びは、読み込みで後ろへ直す
    std::rotate(h.deforms.begin(), h.deforms.begin() + 2, h.deforms.begin() + 3);  // 散布・ねじり・くり抜き・曲げ
    Scene back;
    REQUIRE(parse_scene(write_scene_compact(s), back).ok);
    const Object& r = object_of(back, box);
    REQUIRE(r.deforms.size() == 4);
    CHECK(r.deforms[0].type == DeformType::Twist);
    CHECK(r.deforms[1].combines());
    CHECK(r.deforms[2].scatters());
    CHECK(r.deforms[3].type == DeformType::Bend);
    // 形の無いものには足せない
    Object light;
    light.type = ObjectType::Light;
    CHECK(add_scatter_step(light).empty());
}

TEST_CASE("散布の段: 保存・読み込み・キー") {
    Scene s;
    const std::string id = add_box(s, {20.0f, 20.0f, 20.0f});
    ScatterSettings& f = scatter(object_of(s, id));
    f.area = ScatterArea::Sphere;
    f.size = {123.0f, 45.0f, 67.0f};
    f.by_density = true;
    f.count = 77.0f;
    f.density = 1.25f;
    f.spacing = 8.0f;
    f.seed = 42;
    f.rotation = {1.0f, 2.0f, 3.0f};
    f.rotation_random = {4.0f, 5.0f, 6.0f};
    f.scale_min = 30.0f;
    f.scale_max = 170.0f;
    Scene back;
    const LoadResult r = parse_scene(write_scene_compact(s), back);
    REQUIRE(r.ok);
    CHECK(r.warnings.empty());
    REQUIRE(object_of(back, id).deforms.size() == 1);
    CHECK(object_of(back, id).deforms[0].scatters());
    const ScatterSettings& g = object_of(back, id).deforms[0].scatter;
    CHECK(g.area == ScatterArea::Sphere);
    CHECK(text3d::length(g.size - f.size) == 0.0f);
    CHECK(g.by_density);
    CHECK(g.count == 77.0f);
    CHECK(g.density == 1.25f);
    CHECK(g.spacing == 8.0f);
    CHECK(g.seed == 42);
    CHECK(text3d::length(g.rotation - f.rotation) == 0.0f);
    CHECK(text3d::length(g.rotation_random - f.rotation_random) == 0.0f);
    CHECK(g.scale_min == 30.0f);
    CHECK(g.scale_max == 170.0f);
    CHECK(write_scene_compact(back) == write_scene_compact(s));

    // キー: 一覧に出るものは全部、読めて動かせる。形は作り直さない
    const std::string p = id + ".deform.d1.";
    const std::vector<std::string> all = list_properties(s);
    for (const char* n : {"size", "count", "density", "spacing", "rotation", "rotation_random", "scale_min", "scale_max"}) {
        CAPTURE(n);
        CHECK(std::count(all.begin(), all.end(), p + n) == 1);
        CHECK(property_info(s, p + n).dims > 0);
        CHECK_FALSE(property_info(s, p + n).affects_shape);
    }
    for (const char* n : {"amount", "base", "seed"}) CHECK(property_info(s, p + n).dims == 0);
    // 同じ種類が 2 つあるファイルは、1 つめだけ読む
    object_of(s, id).deforms.push_back(object_of(s, id).deforms[0]);
    object_of(s, id).deforms.back().id = "d2";
    const LoadResult two = parse_scene(write_scene_compact(s), back);
    CHECK_FALSE(two.warnings.empty());
    CHECK(object_of(back, id).deforms.size() == 1);
}

TEST_CASE("散布: くり抜き・合体のグループは組み合わせた形をまとめて並べる。中の形の散布は使わない") {
    Scene s;
    const std::string group = add_boolean_group(s);
    const std::string a = add_box(s, {100.0f, 100.0f, 100.0f}, group);
    const std::string b = add_box(s, {40.0f, 40.0f, 300.0f}, group);
    object_of(s, b).transform.position = {30.0f, 0.0f, 0.0f};
    object_of(s, b).boolean_op = BooleanOp::Union;
    scatter(object_of(s, b)).count = 5.0f;  // 使わない
    ScatterSettings& f = scatter(object_of(s, group));
    f.count = 30.0f;
    const Built built(s);
    const auto ca = built.copies(s, a), cb = built.copies(s, b);
    REQUIRE(ca);
    REQUIRE(cb);
    REQUIRE(ca->items.size() == 30);
    REQUIRE(cb->items.size() == 30);
    // 中の形ごとに、ワールドで同じ所へ移る (組み合わせがずれない)
    const Mat4 wa = world_matrix(s, object_of(s, a)), wb = world_matrix(s, object_of(s, b)), wg = world_matrix(s, object_of(s, group));
    const std::vector<CopyMatrix> want = scatter_matrices(f, object_of(s, group).transform.pivot);
    const Vec3 point{12.0f, -7.0f, 40.0f};  // グループの座標の点
    const auto world_of = [&](const Mat4& world, const CopyMatrix& c, Vec3 local) {
        const Vec3 p = text3d::copy_point(c, local);
        const text3d::Vec4 q = world * text3d::Vec4{p.x, p.y, p.z, 1.0f};
        return Vec3{q.x, q.y, q.z};
    };
    for (std::size_t i = 0; i < 30; ++i) {
        const Vec3 g = world_of(wg, want[i], point);
        CHECK(text3d::length(world_of(wa, ca->items[i], point) - g) < 0.01f);
        CHECK(text3d::length(world_of(wb, cb->items[i], point - Vec3{30.0f, 0.0f, 0.0f}) - g) < 0.01f);
    }
    // 外接直方体: 写しを入れる・入れない
    const text3d::Bounds one = built.mesh(a).bounds, many = SceneCopies(s, {}).drawn_bounds(object_of(s, a), built.mesh(a));
    CHECK(many.max.x - many.min.x > (one.max.x - one.min.x) * 3.0f);
}

TEST_CASE("散布: 視点で写しをクリックしても、元のオブジェクトを選ぶ") {
    Scene s = make_default_stage(Settings{});
    const std::string id = add_box(s, {40.0f, 40.0f, 40.0f});
    ScatterSettings& f = scatter(object_of(s, id));
    f.size = {900.0f, 400.0f, 0.0f};
    f.count = 25.0f;
    f.spacing = 80.0f;
    const Built b(s);
    const auto mesh_of = [&](const Object& x) -> const text3d::TextMesh* { return x.id == id ? &b.mesh(id) : nullptr; };
    const float w = 960.0f, h = 540.0f;
    const FrameCamera cam = make_frame_camera(active_camera(s), w, h, h);
    const auto copies = b.copies(s, id);
    REQUIRE(copies);
    const auto screen = [&](Vec3 p) {
        const text3d::Vec4 c = cam.view_proj * (world_matrix(s, object_of(s, id)) * text3d::Vec4{p.x, p.y, p.z, 1.0f});
        return Vec3{(c.x / c.w * 0.5f + 0.5f) * w, (0.5f - c.y / c.w * 0.5f) * h, c.w};
    };
    int seen = 0;
    for (const CopyMatrix& c : copies->items) {
        const Vec3 at = screen(center_of(c));
        if (at.x < 0.0f || at.x > w || at.y < 0.0f || at.y > h) continue;
        ++seen;
        CHECK(pick_object(s, cam, w, h, at.x, at.y, mesh_of) == id);
    }
    CHECK(seen > 10);
    // 写しの無い所 (元の場所も、写しが無ければ選ばない)
    Vec3 empty{};
    for (float x = -300.0f; x < 300.0f; x += 7.0f) {
        const Vec3 p{x, 60.0f, 0.0f};
        const bool free = std::all_of(copies->items.begin(), copies->items.end(),
                                      [&](const CopyMatrix& c) { return text3d::length(center_of(c) - p) > 60.0f; });
        if (free) empty = p;
    }
    REQUIRE(text3d::length(empty) > 0.0f);
    const Vec3 gap = screen(empty);
    CHECK(pick_object(s, cam, w, h, gap.x, gap.y, mesh_of).empty());
    // 全部が無くなれば、どこも選ばない
    f.count = 0.0f;
    CHECK(pick_object(s, cam, w, h, w * 0.5f, h * 0.5f, mesh_of).empty());
}

TEST_CASE("散布: 同じ値なら同じ並びを使い回し、先頭だけの並びも作れる") {
    Scene s;
    const std::string id = add_box(s, {20.0f, 20.0f, 20.0f});
    scatter(object_of(s, id)).count = 100.0f;
    const Built b(s);
    const auto first = b.copies(s, id), again = b.copies(s, id);
    CHECK(first == again);
    CHECK(first->serial != 0);
    object_of(s, id).deforms[0].scatter.spacing = 1.0f;
    const auto other = b.copies(s, id);
    CHECK(other->serial != first->serial);
    const auto part = first_copies(first, 30), part2 = first_copies(first, 30);
    REQUIRE(part->items.size() == 30);
    CHECK(part == part2);
    CHECK(part->serial != first->serial);
    CHECK(std::equal(part->items.begin(), part->items.end(), first->items.begin(), same));
    CHECK(first_copies(first, 100) == first);
    CHECK_FALSE(first_copies(nullptr, 3));
}
