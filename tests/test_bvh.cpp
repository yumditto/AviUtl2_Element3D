#include <doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <vector>

#include "text3d/bvh.hpp"
#include "text3d/half.hpp"

using namespace text3d;

namespace {

using Triangle = std::array<Vec3, 3>;

RaySource plain_source(const Triangle& t, std::uint32_t face = 0) {
    RaySource s;
    s.position = t;
    const Vec3 n = normalize(cross(t[2] - t[0], t[1] - t[0]));
    s.normal = {n, n, n};
    s.face = face;
    return s;
}
RayMesh mesh_of(const std::vector<Triangle>& ts) {
    return build_ray_mesh(ts.size(), [&](std::size_t i) { return plain_source(ts[i], static_cast<std::uint32_t>(i & 0xffffu)); });
}

// 形をいくつか置いた場面 (シェーダへ渡すのと同じつなぎ方)
struct World {
    std::vector<BvhNode> nodes;
    std::vector<RayTriangle> triangles;
    std::vector<RayCorners> corners;
    std::vector<RayInstance> instances;
    int depth = 0;

    void build(const std::vector<std::pair<const RayMesh*, Mat4>>& items) {
        std::vector<Bounds> boxes;
        std::vector<RayInstance> placed;
        std::vector<BvhNode> shapes;
        for (const auto& [mesh, world] : items) {
            RayInstance i;
            i.flags = kRayCastsShadow;
            if (mesh->empty() || !set_instance_transform(i, world)) continue;
            i.node_base = static_cast<std::uint32_t>(shapes.size());
            i.triangle_base = static_cast<std::uint32_t>(triangles.size());
            shapes.insert(shapes.end(), mesh->nodes.begin(), mesh->nodes.end());
            triangles.insert(triangles.end(), mesh->triangles.begin(), mesh->triangles.end());
            corners.insert(corners.end(), mesh->corners.begin(), mesh->corners.end());
            boxes.push_back(transform_bounds(world, mesh->bounds));
            placed.push_back(i);
        }
        const Bvh top = build_bvh(boxes, 1, kSceneBvhDepth);
        depth = top.depth;
        nodes = top.nodes;
        for (RayInstance& i : placed) i.node_base += static_cast<std::uint32_t>(nodes.size());
        nodes.insert(nodes.end(), shapes.begin(), shapes.end());
        for (const std::uint32_t k : top.order) instances.push_back(placed[k]);
    }
    RaySceneView view() const { return {nodes, triangles, instances}; }
};

Vec3 apply(const Mat4& m, Vec3 p) {
    const Vec4 r = m * Vec4{p.x, p.y, p.z, 1.0f};
    return {r.x, r.y, r.z};
}

// 総当たり
float brute_force(const std::vector<Triangle>& ts, Vec3 o, Vec3 d, float t_min, float t_max) {
    float best = t_max;
    for (const Triangle& t : ts) {
        const Vec3 e1 = t[1] - t[0], e2 = t[2] - t[0], p = cross(d, e2);
        const float det = dot(e1, p);
        if (det == 0.0f) continue;
        const Vec3 s = o - t[0], q = cross(s, e1);
        const float u = dot(s, p) / det, v = dot(d, q) / det, at = dot(e2, q) / det;
        if (u >= 0.0f && v >= 0.0f && u + v <= 1.0f && at > t_min && at < best) best = at;
    }
    return best;
}

struct Random {
    std::mt19937 engine{7};
    float operator()(float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(engine); }
    Vec3 point(float size) { return {(*this)(-size, size), (*this)(-size, size), (*this)(-size, size)}; }
};

std::vector<Triangle> soup(Random& random, int count, float size, float edge) {
    std::vector<Triangle> ts;
    for (int i = 0; i < count; ++i) {
        const Vec3 c = random.point(size);
        ts.push_back({c, c + random.point(edge), c + random.point(edge)});
    }
    return ts;
}

// 木の決まり: 子の直方体は中身を全部含み、どの三角形もちょうど 1 回ずつ葉に入っている
int check_tree(const RayMesh& mesh) {
    std::vector<int> seen(mesh.triangles.size(), 0);
    int deepest = 0;
    const auto visit = [&](auto&& self, std::uint32_t link, Vec3 lo, Vec3 hi, int depth) -> void {
        deepest = std::max(deepest, depth);
        const auto inside = [&](Vec3 p) {
            return p.x >= lo.x && p.y >= lo.y && p.z >= lo.z && p.x <= hi.x && p.y <= hi.y && p.z <= hi.z;
        };
        if ((link & kBvhLeaf) != 0u) {
            const std::uint32_t first = link & kBvhFirstMask, count = ((link >> kBvhCountShift) & 7u) + 1u;
            for (std::uint32_t k = first; k < first + count; ++k) {
                REQUIRE(k < mesh.triangles.size());
                ++seen[k];
                const RayTriangle& t = mesh.triangles[k];
                CHECK((inside(t.v0) && inside(t.v0 + t.e1) && inside(t.v0 + t.e2)));
            }
            return;
        }
        REQUIRE(link < mesh.nodes.size());
        const BvhNode& n = mesh.nodes[link];
        for (const int side : {0, 1}) {
            const Vec3 a = side == 0 ? n.lo0 : n.lo1, b = side == 0 ? n.hi0 : n.hi1;
            if (a.x > 1e29f) continue;  // 空の子
            if (link != 0u) CHECK((inside(a) && inside(b)));
            self(self, side == 0 ? n.link0 : n.link1, a, b, depth + 1);
        }
    };
    visit(visit, 0u, {-1e30f, -1e30f, -1e30f}, {1e30f, 1e30f, 1e30f}, 0);
    CHECK(std::all_of(seen.begin(), seen.end(), [](int n) { return n == 1; }));
    return deepest;
}

std::vector<Triangle> box_triangles(Vec3 lo, Vec3 hi) {
    const auto corner = [&](int i) { return Vec3{(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z}; };
    // 表から見て時計回り (x 右・y 下・z 奥)
    constexpr int faces[6][4] = {{0, 1, 3, 2}, {5, 4, 6, 7}, {4, 0, 2, 6}, {1, 5, 7, 3}, {4, 5, 1, 0}, {2, 3, 7, 6}};
    std::vector<Triangle> ts;
    for (const auto& f : faces) {
        ts.push_back({corner(f[0]), corner(f[1]), corner(f[2])});
        ts.push_back({corner(f[0]), corner(f[2]), corner(f[3])});
    }
    return ts;
}

}  // namespace

TEST_CASE("BVH: 光線の当たりは総当たりと同じ (小さな三角形・細長い三角形・平らな面)") {
    Random random;
    std::vector<std::vector<Triangle>> shapes;
    shapes.push_back(soup(random, 400, 100.0f, 12.0f));
    shapes.push_back(soup(random, 300, 100.0f, 150.0f));  // 大きく重なる
    std::vector<Triangle> flat;                           // 軸に平行な平面 (直方体の厚みが 0)
    for (int i = 0; i < 200; ++i) {
        const Vec3 c = random.point(80.0f);
        flat.push_back({Vec3{c.x, c.y, 5.0f}, Vec3{c.x + random(1.0f, 60.0f), c.y, 5.0f}, Vec3{c.x, c.y + random(0.2f, 3.0f), 5.0f}});
    }
    shapes.push_back(flat);
    for (const std::vector<Triangle>& ts : shapes) {
        const RayMesh mesh = mesh_of(ts);
        check_tree(mesh);
        World w;
        w.build({{&mesh, Mat4{}}});
        int hits = 0;
        for (int i = 0; i < 3000; ++i) {
            const Vec3 o = random.point(200.0f), d = normalize(random.point(100.0f) - o);
            const float expected = brute_force(ts, o, d, 0.0f, 1e9f);
            const RayHit hit = trace_ray(w.view(), o, d, 0.0f, 1e9f);
            CHECK(hit.hit() == (expected < 1e9f));
            if (hit.hit()) {
                ++hits;
                CHECK(hit.t == doctest::Approx(expected).epsilon(1e-5));
                // 当たった三角形の上の点になっている
                const RayTriangle& t = w.triangles[hit.triangle];
                CHECK(length(t.v0 + t.e1 * hit.u + t.e2 * hit.v - (o + d * hit.t)) < 0.01f);
                // 手前に 1 つも無ければ、手前で切った光線は当たらない。影の調べ方 (any) も同じ答え
                CHECK_FALSE(trace_ray(w.view(), o, d, 0.0f, hit.t * 0.999f, true).hit());
                CHECK(trace_ray(w.view(), o, d, 0.0f, hit.t * 1.001f, true).hit());
            }
        }
        CHECK(hits > 100);
    }
}

TEST_CASE("BVH: 閉じた形にすき間が無い (中から出る光線は必ず当たり、外からは表が先に見える)") {
    const RayMesh mesh = mesh_of(box_triangles({-30.0f, -20.0f, -10.0f}, {30.0f, 20.0f, 10.0f}));
    World w;
    w.build({{&mesh, make_transform(rotation_xyz(20.0f, 35.0f, -50.0f), {400.0f, -300.0f, 900.0f})}});
    Random random;
    int missed = 0, wrong_side = 0;
    for (int i = 0; i < 20000; ++i) {
        const Vec3 d = normalize(random.point(1.0f));
        const RayHit out = trace_ray(w.view(), {400.0f, -300.0f, 900.0f}, d, 0.0f, 1e9f);
        if (!out.hit()) {
            ++missed;
            continue;
        }
        if (dot(ray_face_normal(w.instances[0], w.triangles[out.triangle]), d) < 0.0f) ++wrong_side;  // 中から見ると外向きの法線は奥を向く
        const RayHit in = trace_ray(w.view(), Vec3{400.0f, -300.0f, 900.0f} - d * 500.0f, d, 0.0f, 1e9f);
        if (!in.hit() || dot(ray_face_normal(w.instances[0], w.triangles[in.triangle]), d) > 0.0f) ++wrong_side;
    }
    CHECK(missed == 0);
    CHECK(wrong_side == 0);
}

TEST_CASE("BVH: 動かした物 (回転・拡大・裏返し) は、動かした三角形に総当たりしたのと同じ") {
    Random random;
    const std::vector<Triangle> ts = soup(random, 60, 30.0f, 20.0f);
    const RayMesh mesh = mesh_of(ts);
    std::vector<std::pair<const RayMesh*, Mat4>> items;
    std::vector<Triangle> all;
    for (int i = 0; i < 25; ++i) {
        Mat4 m = make_transform(rotation_xyz(random(0, 360), random(0, 360), random(0, 360)), random.point(150.0f));
        Mat4 scale;
        scale.m[0][0] = random(0.3f, 2.0f) * (i % 3 == 0 ? -1.0f : 1.0f);
        scale.m[1][1] = random(0.3f, 2.0f);
        scale.m[2][2] = random(0.3f, 2.0f);
        m = m * scale;
        items.emplace_back(&mesh, m);
        for (const Triangle& t : ts) all.push_back({apply(m, t[0]), apply(m, t[1]), apply(m, t[2])});
    }
    Mat4 flat;
    flat.m[1][1] = 0.0f;  // つぶれた物には当たらない (数でない値も出さない)
    items.emplace_back(&mesh, flat);
    World w;
    w.build(items);
    CHECK(w.instances.size() == 25);
    int hits = 0;
    for (int i = 0; i < 3000; ++i) {
        const Vec3 o = random.point(300.0f), d = normalize(random.point(120.0f) - o);
        const float expected = brute_force(all, o, d, 0.0f, 1e9f);
        const RayHit hit = trace_ray(w.view(), o, d, 0.0f, 1e9f);
        CHECK(hit.hit() == (expected < 1e9f));
        if (!hit.hit()) continue;
        ++hits;
        CHECK(hit.t == doctest::Approx(expected).epsilon(1e-3));
        // 法線は動かした後の面に垂直で、頂点の法線とも合う (拡大の向きが違っても、裏返しても)
        const RayInstance& inst = w.instances[hit.instance];
        const Vec3 n = ray_face_normal(inst, w.triangles[hit.triangle]);
        CHECK(length(n) == doctest::Approx(1.0f).epsilon(1e-4));
        CHECK(dot(n, ray_smooth_normal(inst, w.corners[hit.triangle], hit.u, hit.v)) > 0.999f);
    }
    CHECK(hits > 300);
}

TEST_CASE("BVH: 影を調べる光線は、影を落とさない物を通り抜ける") {
    const RayMesh box = mesh_of(box_triangles({-10.0f, -10.0f, -10.0f}, {10.0f, 10.0f, 10.0f}));
    World w;
    w.build({{&box, make_transform(rotation_xyz(0, 0, 0), {0, 0, 100})}, {&box, make_transform(rotation_xyz(0, 0, 0), {0, 0, 300})}});
    REQUIRE(w.instances.size() == 2);
    const auto near_at = [&](bool shadow) { return trace_ray(w.view(), {0, 0, 0}, {0, 0, 1}, 0.0f, 1e9f, shadow); };
    CHECK(near_at(false).t == doctest::Approx(90.0f));
    CHECK(near_at(true).hit());
    // 手前の物の影を落とさなくすると奥の物、両方なら何にも当たらない。見える光線は変わらない
    for (RayInstance& i : w.instances) {
        if (i.to_object[2][3] == doctest::Approx(-100.0f)) i.flags = 0;
    }
    CHECK(near_at(true).t > 280.0f);
    for (RayInstance& i : w.instances) i.flags = 0;
    CHECK_FALSE(near_at(true).hit());
    CHECK(near_at(false).t == doctest::Approx(90.0f));
}

TEST_CASE("BVH: 空・つぶれた三角形・数でない頂点を除く") {
    const RayMesh none = mesh_of({});
    CHECK(none.empty());
    CHECK(none.nodes.size() == 1);
    World empty;
    empty.build({{&none, Mat4{}}});
    CHECK(empty.instances.empty());
    CHECK_FALSE(trace_ray(empty.view(), {0, 0, -100}, {0, 0, 1}, 0.0f, 1e9f).hit());
    // 斜め 45 度の光線が、空の子 (遠くの 1 点) に当たらない
    CHECK_FALSE(trace_ray(empty.view(), {0, 0, 0}, normalize(Vec3{1, 1, 1}), 0.0f, 1e9f).hit());

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const std::vector<Triangle> ts = {{Vec3{0, 0, 0}, Vec3{0, 0, 0}, Vec3{0, 10, 0}},
                                      {Vec3{0, 0, 0}, Vec3{nan, 0, 0}, Vec3{0, 10, 0}},
                                      {Vec3{0, 0, 0}, Vec3{10, 0, 0}, Vec3{0, 10, 0}}};
    const RayMesh one = mesh_of(ts);
    REQUIRE(one.triangles.size() == 1);
    CHECK(one.triangles[0].face == 2);
    World w;
    w.build({{&one, Mat4{}}});
    CHECK(trace_ray(w.view(), {2, 2, -100}, {0, 0, 1}, 0.0f, 1e9f).t == doctest::Approx(100.0f));
}

TEST_CASE("BVH: 深さは決めた上限に収まる (同じ所に重なる物・だんだん離れる物)") {
    std::vector<Bounds> same(5000, Bounds{{0, 0, 0}, {1, 1, 1}});
    CHECK(build_bvh(same, 1, kSceneBvhDepth).depth <= kSceneBvhDepth);
    std::vector<Bounds> growing;  // 表面積の見積もりだけで分けると 1 つずつ外れて、とても深くなる並び
    for (int i = 0; i < 3000; ++i) {
        const float x = std::pow(1.03f, static_cast<float>(i % 1500)) * (i % 2 == 0 ? 1.0f : 1.01f);
        growing.push_back({{x, 0, 0}, {x * 1.001f, 1, 1}});
    }
    const Bvh deep = build_bvh(growing, 1, kSceneBvhDepth);
    CHECK(deep.depth <= kSceneBvhDepth);
    CHECK(deep.order.size() == growing.size());
    std::vector<std::uint32_t> order = deep.order;
    std::sort(order.begin(), order.end());
    CHECK(std::adjacent_find(order.begin(), order.end()) == order.end());

    // 数が多いとコアに分けて作る。何度作っても同じ木
    Random random;
    const std::vector<Triangle> many = soup(random, 20000, 500.0f, 10.0f);
    const RayMesh a = mesh_of(many), b = mesh_of(many);
    CHECK(check_tree(a) <= kMeshBvhDepth + 1);
    REQUIRE(a.nodes.size() == b.nodes.size());
    bool equal = true;
    for (std::size_t i = 0; i < a.nodes.size(); ++i) equal = equal && a.nodes[i].link0 == b.nodes[i].link0 && a.nodes[i].link1 == b.nodes[i].link1;
    CHECK(equal);
}

TEST_CASE("BVH: 向きと半精度の詰め方") {
    Random random;
    float worst = 1.0f;
    for (int i = 0; i < 20000; ++i) {
        const Vec3 d = normalize(random.point(1.0f));
        worst = std::min(worst, dot(d, unpack_direction(pack_direction(d))));
    }
    CHECK(worst > 0.99999f);
    for (const Vec3 axis : {Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0}, Vec3{0, 0, 1}, Vec3{0, 0, -1}}) {
        CHECK(dot(axis, unpack_direction(pack_direction(axis))) > 0.99999f);
    }
    CHECK(dot(unpack_direction(pack_direction({0, 0, 0})), Vec3{0, 0, 1}) == doctest::Approx(1.0f));
    const Vec2 v = unpack_half2(pack_half2({-123.5f, 2048.0f}));
    CHECK(v.x == -123.5f);
    CHECK(v.y == 2048.0f);
}
