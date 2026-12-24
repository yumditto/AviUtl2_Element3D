#include <doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

#include "text3d/bvh.hpp"
#include "text3d/camera.hpp"
#include "text3d/caustics.hpp"
#include "text3d/crystal_light.hpp"
#include "text3d/ray_sampling.hpp"

using namespace text3d;

namespace {

constexpr float kPi = 3.14159265358979f;

// 割合で比べる (doctest の Approx は、1 より小さい値にゆるい)
bool close_to(float a, float b, float share) { return std::fabs(a - b) <= std::fabs(b) * share; }

struct Triangle {
    std::array<Vec3, 3> p, n;  // 頂点は表から見て時計回り
};
RayMesh mesh_of(const std::vector<Triangle>& ts) {
    return build_ray_mesh(ts.size(), [&](std::size_t i) {
        RaySource s;
        s.position = ts[i].p;
        s.normal = ts[i].n;
        return s;
    });
}
// 四角形 (表から見て時計回りの a b c d) を足す
void quad(std::vector<Triangle>& out, Vec3 a, Vec3 b, Vec3 c, Vec3 d) {
    const Vec3 n = normalize(cross(c - a, b - a));
    out.push_back({{a, b, c}, {n, n, n}});
    out.push_back({{a, c, d}, {n, n, n}});
}
// 外を向いた面の並びにする (中心から見て)
void outward(std::vector<Triangle>& ts, Vec3 center) {
    for (Triangle& t : ts) {
        const Vec3 n = cross(t.p[2] - t.p[0], t.p[1] - t.p[0]);
        if (dot(n, t.p[0] - center) >= 0.0f) continue;
        std::swap(t.p[1], t.p[2]);
        std::swap(t.n[1], t.n[2]);
    }
    for (Triangle& t : ts) {
        const Vec3 n = normalize(cross(t.p[2] - t.p[0], t.p[1] - t.p[0]));
        for (Vec3& v : t.n) {
            if (length(v) < 0.5f) v = n;
        }
    }
}
RayMesh box(Vec3 lo, Vec3 hi) {
    std::vector<Triangle> ts;
    const auto at = [&](int i) { return Vec3{(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z}; };
    for (const auto& f : std::array<std::array<int, 4>, 6>{{{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}}}) {
        quad(ts, at(f[0]), at(f[1]), at(f[2]), at(f[3]));
        ts[ts.size() - 1].n = ts[ts.size() - 2].n = {};
    }
    outward(ts, (lo + hi) * 0.5f);
    return mesh_of(ts);
}
RayMesh sphere(float r, int segments) {
    std::vector<Triangle> ts;
    const auto at = [&](int i, int j) {
        const float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(segments), b = kPi * static_cast<float>(j) / static_cast<float>(segments);
        return Vec3{std::sin(b) * std::cos(a), std::cos(b), std::sin(b) * std::sin(a)};
    };
    for (int j = 0; j < segments; ++j) {
        for (int i = 0; i < segments; ++i) {
            const Vec3 a = at(i, j), b = at(i + 1, j), c = at(i + 1, j + 1), d = at(i, j + 1);
            ts.push_back({{a * r, b * r, c * r}, {a, b, c}});
            ts.push_back({{a * r, c * r, d * r}, {a, c, d}});
        }
    }
    outward(ts, {});
    return mesh_of(ts);
}
// 上 (−y) を向いた床
RayMesh floor_at(float y, float half) {
    std::vector<Triangle> ts;
    quad(ts, {-half, y, half}, {half, y, half}, {half, y, -half}, {-half, y, -half});
    for (Triangle& t : ts) t.n = {};
    outward(ts, {0.0f, y + 100.0f, 0.0f});
    return mesh_of(ts);
}

struct Item {
    const RayMesh* mesh;
    PhotonSurface surface;
    std::uint32_t flags = kRayCastsShadow;
};
struct World {
    std::vector<BvhNode> nodes;
    std::vector<RayTriangle> triangles;
    std::vector<RayCorners> corners;
    std::vector<RayInstance> instances;
    std::vector<PhotonSurface> surfaces;

    explicit World(const std::vector<Item>& items) {
        std::vector<Bounds> boxes;
        std::vector<RayInstance> placed;
        std::vector<BvhNode> shapes;
        for (const Item& it : items) {
            RayInstance i;
            i.flags = it.flags;
            REQUIRE(set_instance_transform(i, Mat4{}));
            i.node_base = static_cast<std::uint32_t>(shapes.size());
            i.triangle_base = static_cast<std::uint32_t>(triangles.size());
            i.material_base = static_cast<std::uint32_t>(surfaces.size());
            shapes.insert(shapes.end(), it.mesh->nodes.begin(), it.mesh->nodes.end());
            triangles.insert(triangles.end(), it.mesh->triangles.begin(), it.mesh->triangles.end());
            corners.insert(corners.end(), it.mesh->corners.begin(), it.mesh->corners.end());
            boxes.push_back(transform_bounds(Mat4{}, it.mesh->bounds));
            surfaces.push_back(it.surface);
            placed.push_back(i);
        }
        const Bvh top = build_bvh(boxes, 1, kSceneBvhDepth);
        nodes = top.nodes;
        for (RayInstance& i : placed) i.node_base += static_cast<std::uint32_t>(nodes.size());
        nodes.insert(nodes.end(), shapes.begin(), shapes.end());
        for (const std::uint32_t k : top.order) instances.push_back(placed[k]);
    }
    PhotonScene scene() const {
        return {{nodes, triangles, instances}, corners, [this](const RayHit& hit) { return surfaces[instances[hit.instance].material_base]; }};
    }
};

PhotonSurface glass(float ior, Vec3 color = {1.0f, 1.0f, 1.0f}, float dispersion = 0.0f) {
    PhotonSurface s;
    s.glass = true;
    s.ior = ior;
    s.color = color;
    s.dispersion = dispersion;
    return s;
}

// 真下へ照らすディレクショナル: 絵は横 = x、縦 = z。half: 写す範囲の半分、glass_half: クリスタルの範囲の半分
CausticFrame downward(float half, float glass_half) {
    const Mat4 view = look_at({0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
    return make_caustic_frame(view, {}, true, {-half, -half}, {half, half}, {-glass_half, -glass_half}, {glass_half, glass_half}, -600.0f, 600.0f);
}
CausticQuality fine(int photons, int map) { return {photons, map, 12, 0.005f}; }

Vec3 pixel(const std::vector<Vec3>& map, int size, int x, int y) { return map[static_cast<std::size_t>(y * size + x)]; }
float total(const std::vector<Vec3>& map) {
    double sum = 0.0;
    for (const Vec3& v : map) sum += v.y;
    return static_cast<float>(sum);
}

}  // namespace

TEST_CASE("集光: 絵の点を通る光は、その点に写る (ディレクショナル・ライトの場所から)") {
    const Mat4 view = look_at({30.0f, -500.0f, 20.0f}, {60.0f, 0.0f, -80.0f});
    for (const bool ortho : {true, false}) {
        const CausticFrame f = ortho ? make_caustic_frame(view, {30.0f, -500.0f, 20.0f}, true, {-300.0f, -120.0f}, {200.0f, 260.0f}, {-90.0f, -20.0f}, {50.0f, 100.0f}, 5.0f, 900.0f)
                                     : make_caustic_frame(view, {30.0f, -500.0f, 20.0f}, false, {-0.6f, -0.3f}, {0.4f, 0.5f}, {-0.2f, -0.1f}, {0.1f, 0.3f}, 5.0f, 900.0f);
        for (const Vec2 at : {Vec2{0.0f, 0.0f}, Vec2{-0.7f, 0.4f}, Vec2{0.9f, -0.8f}}) {
            PhotonBeam b = emit_photon(f, at, {0.01f, 0.02f});
            CHECK(close_to(length(b.d), 1.0f, 1e-5f));
            const PhotonBeam right = emit_photon(f, {at.x + 0.01f, at.y}, {0.01f, 0.02f});
            const Vec3 face = normalize(Vec3{0.2f, -1.0f, 0.1f});
            const auto land = [&](PhotonBeam q) {  // 点 (0, 100, 0) を通る面の上へ
                photon_travel(q, dot(Vec3{0.0f, 100.0f, 0.0f} - q.p, face) / dot(q.d, face), face);
                return q;
            };
            b = land(b);
            const Vec4 c = f.view_proj * Vec4{b.p.x, b.p.y, b.p.z, 1.0f};
            CHECK(c.x / c.w == doctest::Approx(at.x).epsilon(0.001));
            CHECK(c.y / c.w == doctest::Approx(at.y).epsilon(0.001));
            CHECK(c.z / c.w > 0.0f);
            CHECK(c.z / c.w < 1.0f);
            // 束が持つ「隣との差」は、隣の束が落ちた所との差
            const Vec3 moved = land(right).p - b.p;
            CHECK(length(moved - b.dp[0]) < 0.02f * length(moved));
        }
        CHECK(f.lo.x < f.hi.x);
        CHECK(f.lo.y < f.hi.y);
    }
}

TEST_CASE("集光: 平らな色ガラスを通った光は、ガラスの色の影になる") {
    const RayMesh slab = box({-60.0f, -100.0f, -40.0f}, {60.0f, -80.0f, 40.0f}), ground = floor_at(50.0f, 500.0f);
    const Vec3 color{0.9f, 0.3f, 0.6f};
    float cos_t = 0.0f;
    const float f = fresnel_dielectric(1.0f, 1.0f / 1.5f, cos_t);
    const World w({{&slab, glass(1.5f, color)}, {&ground, {}}});
    const int size = 128;
    const std::vector<Vec3> map = render_caustics(w.scene(), downward(100.0f, 60.0f), 0.0f, fine(4096, size));
    const Vec3 center = pixel(map, size, 64, 64);
    // 中ではね返り続けた分が少し足される
    const float once = (1.0f - f) * (1.0f - f);
    CHECK(close_to(center.x, color.x * once, 0.012f));
    CHECK(close_to(center.y, color.y * once, 0.012f));
    CHECK(close_to(center.z, color.z * once, 0.012f));
    // 影の中はむらが無く、外には落ちない (ガラスの奥行きは絵の縦の 40%)
    for (int y = 44; y < 84; y += 3) {
        for (int x = 32; x < 96; x += 3) CHECK(close_to(pixel(map, size, x, y).y, color.y * once, 0.012f));
    }
    CHECK(pixel(map, size, 10, 64).y == 0.0f);
    CHECK(pixel(map, size, 64, 20).y == 0.0f);

    // 通った長さで染まるガラスは、厚みの分だけ濃い
    PhotonSurface thick = glass(1.5f, color);
    thick.volume = true;
    const World v({{&slab, thick}, {&ground, {}}});
    const Vec3 deep = pixel(render_caustics(v.scene(), downward(100.0f, 60.0f), 0.0f, fine(4096, size)), size, 64, 64);
    CHECK(close_to(deep.y, std::pow(color.y, 20.0f / 100.0f) * once, 0.012f));
}

TEST_CASE("集光: 曲げないガラス (屈折 0) なら、ライトの場所からの光も明るさが変わらない") {
    const RayMesh slab = box({-90.0f, -100.0f, -90.0f}, {90.0f, -80.0f, 90.0f}), ground = floor_at(50.0f, 800.0f);
    const World w({{&slab, glass(1.0f)}, {&ground, {}}});
    const Vec3 eye{-60.0f, -400.0f, 30.0f};
    const Mat4 view = look_at(eye, {0.0f, 0.0f, 0.0f});
    const CausticFrame frame = make_caustic_frame(view, eye, false, {-0.6f, -0.6f}, {0.6f, 0.6f}, {-0.45f, -0.45f}, {0.45f, 0.45f}, 10.0f, 1200.0f);
    const int size = 128;
    const std::vector<Vec3> map = render_caustics(w.scene(), frame, 0.0f, fine(8192, size));
    int inside = 0;
    for (int y = 48; y < 80; y += 4) {
        for (int x = 48; x < 80; x += 4) {
            CHECK(close_to(pixel(map, size, x, y).x, 1.0f, 0.012f));
            ++inside;
        }
    }
    CHECK(inside == 64);
}

TEST_CASE("集光: 球のレンズは光を集め、光の量は変わらない") {
    const RayMesh ball = sphere(50.0f, 48), ground = floor_at(80.0f, 1500.0f);
    const World w({{&ball, glass(1.5f)}, {&ground, {}}});
    const int size = 256;
    const CausticFrame frame = downward(200.0f, 52.0f);
    const std::vector<Vec3> map = render_caustics(w.scene(), frame, 0.0f, fine(20000, size));
    const Vec3 center = pixel(map, size, 128, 128);
    CHECK(center.y > 8.0f);  // 影の真ん中が、何も無い床より明るい
    // 全部の光 = 球の影の広さ (画素) から、絵の外へ飛んだ分を引いたもの
    const float disc = kPi * 32.0f * 32.0f, sum = total(map);
    CHECK(sum < disc * 1.01f);
    CHECK(sum > disc * 0.85f);

    // 束の大きさを運ばずに、落ちた所の画素へ数だけを足した絵 (何十倍もの束が要る) と比べる
    std::vector<double> count(static_cast<std::size_t>(32 * 32), 0.0), blocks(count);
    const CausticQuality q = fine(1, size);
    const int n = 500;
    const Vec2 cell{(frame.hi.x - frame.lo.x) / n, (frame.hi.y - frame.lo.y) / n};
    std::vector<CausticSplat> splats;
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
            splats.clear();
            trace_photon(w.scene(), frame, {frame.lo.x + cell.x * (static_cast<float>(i) + 0.5f), frame.lo.y + cell.y * (static_cast<float>(j) + 0.5f)}, cell, 0.0f, q, splats);
            for (const CausticSplat& s : splats) {
                const int x = static_cast<int>(s.center.x) / 8, y = static_cast<int>(s.center.y) / 8;
                if (x < 0 || y < 0 || x >= 32 || y >= 32) continue;
                count[static_cast<std::size_t>(y * 32 + x)] += s.color.y * kPi * s.axes[0] * s.axes[2] / 4.0f / 64.0;
            }
        }
    }
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) blocks[static_cast<std::size_t>(y / 8 * 32 + x / 8)] += pixel(map, size, x, y).y / 64.0;
    }
    double apart = 0.0, all = 0.0;
    for (std::size_t i = 0; i < count.size(); ++i) {
        apart += std::fabs(count[i] - blocks[i]);
        all += count[i];
    }
    CHECK(apart / all < 0.08);
}

TEST_CASE("集光: 隣の束との差は、本当に隣の束をたどった差と合う (曲面を 2 回通った後)") {
    const RayMesh ball = sphere(50.0f, 96), ground = floor_at(80.0f, 1500.0f);
    const World w({{&ball, glass(1.5f, {1.0f, 1.0f, 1.0f}, 0.05f)}, {&ground, {}}});
    const CausticFrame frame = downward(200.0f, 52.0f);
    CausticQuality q = fine(1, 4096);
    q.least = 0.5f;  // まっすぐ通る枝だけ
    const Vec2 cell{0.002f, 0.002f};
    const auto land = [&](Vec2 at) {
        std::vector<CausticSplat> s;
        trace_photon(w.scene(), frame, at, cell, 0.0f, q, s);
        REQUIRE(s.size() == 1);
        return s[0];
    };
    for (const Vec2 at : {Vec2{0.05f, 0.03f}, Vec2{-0.11f, 0.06f}, Vec2{0.02f, -0.15f}}) {
        const CausticSplat s = land(at), x = land({at.x + cell.x, at.y}), y = land({at.x, at.y + cell.y});
        const Vec2 a = x.center - s.center, b = y.center - s.center;
        // 広がりの行列 (axes) から、下限と分散の分を引いて比べる
        const float r = kSplatReach * kSplatReach, floor = kSplatLeast * kSplatLeast;
        const float xx = s.axes[0] * s.axes[0] - floor - s.fan.x * s.fan.x * 5.0f / 24.0f, yy = s.axes[1] * s.axes[1] + s.axes[2] * s.axes[2] - floor - s.fan.y * s.fan.y * 5.0f / 24.0f;
        const float size = (a.x * a.x + b.x * b.x + a.y * a.y + b.y * b.y) * r;
        CHECK(close_to(xx + yy, size, 0.12f));
    }
}

TEST_CASE("集光: 分散は色ごとに違う所へ落ち、足すと白い") {
    // くさび形のガラス: 青 (屈折率が大きい) ほど大きく曲がる
    std::vector<Triangle> ts;
    const Vec3 a{-50.0f, -100.0f, -200.0f}, b{50.0f, -100.0f, -200.0f}, c{50.0f, -60.0f, -200.0f}, back{0.0f, 0.0f, 400.0f};
    ts.push_back({{a, b, c}, {}});
    ts.push_back({{a + back, b + back, c + back}, {}});
    quad(ts, a, b, b + back, a + back);
    quad(ts, b, c, c + back, b + back);
    quad(ts, c, a, a + back, c + back);
    for (Triangle& t : ts) t.n = {};
    outward(ts, (a + b + c) * (1.0f / 3.0f) + back * 0.5f);
    const RayMesh prism = mesh_of(ts), ground = floor_at(300.0f, 2000.0f);
    const int size = 256;
    const auto shot = [&](float dispersion) {
        const World w({{&prism, glass(1.5f, {1.0f, 1.0f, 1.0f}, dispersion)}, {&ground, {}}});
        CausticQuality q = fine(8000, size);
        q.least = 0.2f;
        return render_caustics(w.scene(), downward(300.0f, 60.0f), 0.0f, q);
    };
    const std::vector<Vec3> plain = shot(0.0f), split = shot(0.06f);
    Vec3 at{}, sum{};
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const Vec3 v = pixel(split, size, x, y);
            at = at + v * static_cast<float>(x);
            sum = sum + v;
        }
    }
    const float red = at.x / sum.x, green = at.y / sum.y, blue = at.z / sum.z;
    CHECK(std::fabs(red - green) > 1.0f);
    CHECK((green - red) * (blue - green) > 0.0f);
    CHECK(close_to(sum.x, sum.y, 0.01f));
    CHECK(close_to(sum.z, sum.y, 0.01f));
    CHECK(close_to(sum.y, total(plain), 0.02f));
}

TEST_CASE("集光: 大きなライト・粗いガラスはぼけるが、光の量は変わらない") {
    const RayMesh slab = box({-40.0f, -100.0f, -40.0f}, {40.0f, -80.0f, 40.0f}), ground = floor_at(100.0f, 1500.0f);
    const int size = 128;
    PhotonSurface rough = glass(1.2f);
    rough.roughness = 0.5f;
    const auto shot = [&](const PhotonSurface& s, float radius) {
        const World w({{&slab, s}, {&ground, {}}});
        CausticQuality q = fine(4096, size);
        q.least = 0.2f;
        return render_caustics(w.scene(), downward(200.0f, 42.0f), radius, q);
    };
    const std::vector<Vec3> sharp = shot(glass(1.2f), 0.0f), wide = shot(glass(1.2f), 0.2f), frosted = shot(rough, 0.0f);
    const int edge = 64 + 13 + 5;  // ガラスの縁の少し外
    CHECK(pixel(sharp, size, edge, 64).y < 0.02f);
    CHECK(pixel(wide, size, edge, 64).y > 0.05f);
    CHECK(pixel(frosted, size, edge, 64).y > 0.01f);
    CHECK(close_to(total(wide), total(sharp), 0.02f));
    CHECK(close_to(total(frosted), total(sharp), 0.02f));
}

TEST_CASE("集光: 影を落とさないガラスは通り抜け、ふつうの物で止まる") {
    const RayMesh slab = box({-40.0f, -100.0f, -40.0f}, {40.0f, -80.0f, 40.0f}), lid = floor_at(-150.0f, 100.0f), ground = floor_at(100.0f, 1500.0f);
    const int size = 64;
    const auto shot = [&](const std::vector<Item>& items) { return total(render_caustics(World(items).scene(), downward(100.0f, 42.0f), 0.0f, fine(1000, size))); };
    const Item g{&slab, glass(1.5f)}, off{&slab, glass(1.5f), 0u}, base{&ground, {}};
    CHECK(shot({g, base}) > 100.0f);
    CHECK(shot({off, base}) == 0.0f);                 // クリスタルを通らない光は足さない (影も無いので、床は元の明るさ)
    CHECK(shot({g, base, {&lid, {}}}) == 0.0f);       // ライトとの間に物がある
    CHECK(shot({g, {&ground, {}, 0u}}) > 100.0f);     // 影を落とさない床にも、光は落ちる
    CHECK(shot({g}) == 0.0f);
}

TEST_CASE("集光: 品質が高いほど細かく、動かしている間とライトが多いときは軽くする") {
    const CausticQuality standard = caustic_quality(kCrystalStandard, false, 1), high = caustic_quality(kCrystalHigh, false, 1);
    CHECK(high.photons > standard.photons);
    CHECK(high.map > standard.map);
    CHECK(high.least < standard.least);
    CHECK(caustic_quality(kCrystalHigh, true, 1).photons < standard.photons);
    CHECK(caustic_quality(kCrystalHigh, false, 8).map < high.map);
    const CausticFrame f = make_caustic_frame(look_at({}, {0.0f, 1.0f, 0.0f}), {}, true, {-400.0f, -100.0f}, {400.0f, 100.0f}, {-300.0f, -30.0f}, {300.0f, 30.0f}, 0.0f, 100.0f);
    const CausticGrid g = caustic_grid(f, 10000);
    CHECK(g.x == doctest::Approx(g.y * 10).epsilon(0.05));  // 升は正方形
    CHECK(g.x * g.y == doctest::Approx(10000).epsilon(0.05));
    CHECK(caustic_grid(f, 0).x == 0);
}

TEST_CASE("集光の影だけの床: 奥行きの絵から、束が床に当たる所を見つける") {
    // 傾いた床 (y = 100 + 0.3 x) を、真上・斜めの正射影と、透視のライトで
    const Vec3 on{0.0f, 100.0f, 0.0f}, n = normalize(Vec3{0.3f, -1.0f, 0.0f});
    struct Case {
        Vec3 eye, look;
        bool ortho;
    };
    for (const Case& c : {Case{{}, {0.0f, 1.0f, 0.0f}, true}, Case{{}, {0.5f, 1.0f, 0.3f}, true}, Case{{0.0f, -400.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, false},
                          Case{{300.0f, -300.0f, 100.0f}, {0.0f, 0.0f, 0.0f}, false}}) {
        const float half = c.ortho ? 300.0f : 1.0f;
        const CausticFrame f = make_caustic_frame(look_at(c.eye, c.look), c.eye, c.ortho, {-half, -half}, {half, half}, {-half, -half}, {half, half},
                                                  c.ortho ? -1000.0f : 10.0f, 2000.0f);
        const auto depth = [&](Vec2 at) {
            const Vec3 o = c.ortho ? f.origin + f.right * at.x + f.up * at.y : f.origin;
            const Vec3 d = c.ortho ? f.dir : f.dir + f.right * at.x + f.up * at.y;
            const float t = dot(on - o, n) / dot(d, n);
            return c.ortho ? f.near_z + t : t;  // 透視の d は奥行き 1 あたりの長さ
        };
        for (const Vec3& way : {Vec3{0.0f, 1.0f, 0.0f}, Vec3{0.4f, 1.0f, -0.2f}, Vec3{-0.5f, 1.0f, 0.3f}}) {
            const Vec3 p{10.0f, 0.0f, -20.0f}, d = normalize(way);
            const float t = meet_depth(f, p, d, depth);
            CHECK(close_to(t, dot(on - p, n) / dot(d, n), 0.002f));
        }
        // 上へ向かう束・床の下から始まる束・何も無い所は当たらない
        CHECK(meet_depth(f, {0.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, depth) < 0.0f);
        CHECK(meet_depth(f, {0.0f, 150.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, depth) < 0.0f);
        CHECK(meet_depth(f, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, [](Vec2) { return std::numeric_limits<float>::infinity(); }) < 0.0f);
    }
}
