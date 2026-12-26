#include <doctest.h>

#include <algorithm>
#include <cmath>

#include "text3d/ambient_occlusion.hpp"
#include "text3d/depth_of_field.hpp"

using namespace text3d;

namespace {

constexpr float kNear = 1.0f, kFar = 100000.0f;

// 視点からの奥行き → 深度 (z/w)。ao_view_z の逆
float depth_of(float view_z) { return kFar / (kFar - kNear) * (1.0f - kNear / view_z); }

}  // namespace

TEST_CASE("被写界深度: ぼけの半径") {
    DofParams p;
    p.blur = 20.0f;
    p.focus_range = 40.0f;
    p.falloff = 100.0f;
    CHECK(dof_coc(1000.0f, 1000.0f, p) == 0.0f);
    CHECK(dof_coc(1019.0f, 1000.0f, p) == 0.0f);         // 範囲の中
    CHECK(dof_coc(1070.0f, 1000.0f, p) == doctest::Approx(10.0f));  // 範囲の端 (1020) から 50
    CHECK(dof_coc(930.0f, 1000.0f, p) == doctest::Approx(10.0f));   // 手前も同じ
    CHECK(dof_coc(5000.0f, 1000.0f, p) == doctest::Approx(20.0f));  // ぼけきる
    p.falloff = 0.0f;
    CHECK(dof_coc(1021.0f, 1000.0f, p) == doctest::Approx(20.0f));
    p.blur = 0.0f;
    CHECK(dof_coc(5000.0f, 1000.0f, p) == 0.0f);
    CHECK(ao_view_z(depth_of(1234.0f), AoCamera{0, 0, 1.0f, kNear, kFar}) == doctest::Approx(1234.0f).epsilon(1e-3));
}

TEST_CASE("被写界深度: 円盤の輪は面積の合計が 1 で、隣の輪とすき間なくつながる") {
    CHECK(dof_ring_count(0.3f) == 2);
    CHECK(dof_ring_count(7.5f) == 8);
    CHECK(dof_ring_count(100.0f) == kDofMaxRings);
    for (const int rings : {2, 5, kDofMaxRings}) {
        float area = 0.0f, edge = 0.0f;
        for (int ring = 1; ring <= rings; ++ring) {
            const DofRing k = dof_ring(ring, rings);
            CHECK(k.points == 4 * ring);
            CHECK(k.inner == doctest::Approx(edge));
            CHECK(k.radius > k.inner);
            CHECK(k.radius < k.outer);
            edge = k.outer;
            area += k.area * static_cast<float>(k.points);
        }
        CHECK(edge == doctest::Approx(1.0f));
        CHECK(area == doctest::Approx(1.0f));
    }
}

TEST_CASE("被写界深度: ぼけの形の点は、形の縁の上に並び、受け持つ面積の平均が 1") {
    for (const int blades : {0, 3, 5, 6, 12}) {
        for (const float roundness : {0.0f, 0.5f}) {
            DofShape s;
            s.blades = blades;
            s.rotation_deg = 20.0f;
            s.roundness = roundness;
            const auto points = dof_shape_points(s);
            std::size_t i = 0;
            for (int ring = 1; ring <= kDofMaxRings; ++ring) {
                float total = 0.0f;
                for (int j = 0; j < 4 * ring; ++j, ++i) {
                    total += points[i].weight;
                    const float r = std::hypot(points[i].x, points[i].y);
                    CHECK(r <= 1.0001f);
                    CHECK(r == doctest::Approx(dof_shape_edge(s, std::atan2(points[i].y, points[i].x))).epsilon(1e-3));
                }
                CHECK(total == doctest::Approx(4.0f * static_cast<float>(ring)).epsilon(1e-3));
            }
            CHECK(i == static_cast<std::size_t>(kDofPoints));
        }
    }
    // 角は回転 0 で真上 (画像は下が +)。六角形の辺の真ん中は cos 30 度
    DofShape hex;
    hex.blades = 6;
    CHECK(dof_shape_edge(hex, -1.5707963f) == doctest::Approx(1.0f).epsilon(1e-3));
    CHECK(dof_shape_edge(hex, 0.0f) == doctest::Approx(0.8660254f).epsilon(1e-3));
    hex.rotation_deg = 30.0f;
    CHECK(dof_shape_edge(hex, 0.0f) == doctest::Approx(1.0f).epsilon(1e-3));
    hex.roundness = 1.0f;
    CHECK(dof_shape_edge(hex, 0.3f) == doctest::Approx(1.0f));
    // 縦横比: 長い方が半径 1
    DofShape wide;
    wide.aspect = 2.0f;
    float w = 0.0f, h = 0.0f;
    for (const DofPoint& p : dof_shape_points(wide)) {
        w = std::max(w, std::abs(p.x));
        h = std::max(h, std::abs(p.y));
    }
    CHECK(w == doctest::Approx(1.0f).epsilon(0.01));
    CHECK(h == doctest::Approx(0.5f).epsilon(0.01));
}

TEST_CASE("被写界深度: 縁の明るさは、全体の明るさを変えない") {
    for (const float rim : {-1.0f, -0.5f, 0.0f, 0.4f, 1.0f}) {
        for (const int rings : {2, 8, 12}) {
            float total = 0.0f;
            for (int ring = 1; ring <= rings; ++ring) {
                const DofRing k = dof_ring(ring, rings);
                const float u0 = k.inner * k.inner, u1 = k.outer * k.outer, v = dof_rim_profile(u0, u1, rim);
                CHECK(v >= -1e-4f);
                total += v * (u1 - u0);
            }
            CHECK(total == doctest::Approx(1.0f).epsilon(1e-3));
        }
    }
    CHECK(dof_rim_profile(0.99f, 1.0f, 1.0f) > 3.5f);
    CHECK(dof_rim_profile(0.0f, 0.01f, 1.0f) < 0.01f);
    CHECK(dof_rim_profile(0.99f, 1.0f, -1.0f) < 0.02f);
}

namespace {
// 小さな光 1 つ (奥の z、明るさ 30) を、灰色の壁 (wall_z) か何もない所 (wall_z = 0) の前に置いてぼかす。絵は 320 × 320、光は真ん中
HdrImage blurred_light(float light_z, float wall_z, const DofParams& p) {
    HdrImage img(320, 320);
    std::vector<float> depth(img.pixels.size());
    for (int y = 0; y < 320; ++y) {
        for (int x = 0; x < 320; ++x) {
            const bool light = std::hypot(static_cast<float>(x) - 159.5f, static_cast<float>(y) - 159.5f) < 5.0f;
            img.at(x, y) = light ? Vec4{30.0f, 0.0f, 0.0f, 1.0f} : wall_z > 0.0f ? Vec4{0.1f, 0.1f, 0.1f, 1.0f} : Vec4{};
            depth[static_cast<std::size_t>(y * 320 + x)] = light ? depth_of(light_z) : wall_z > 0.0f ? depth_of(wall_z) : 1.0f;
        }
    }
    apply_depth_of_field(img, depth, kNear, kFar, 1000.0f, p, 1.0f, 2);
    return img;
}
}  // namespace

TEST_CASE("被写界深度: 奥の壁より前にある光も、真ん中だけ明るくならず、自分の半径の円になる") {
    DofParams p;
    p.blur = 62.0f;  // 光の半径 40、壁・何もない所の半径 62
    p.focus_range = 0.0f;
    p.falloff = 6200.0f;
    for (const float wall : {0.0f, 7200.0f}) {
        const HdrImage img = blurred_light(5000.0f, wall, p);
        const float back = wall > 0.0f ? 0.1f : 0.0f;
        const float flat = 30.0f * 25.0f / 1600.0f + back;
        for (int x = 160; x < 194; ++x) CHECK(img.at(x, 160).x == doctest::Approx(flat).epsilon(0.2));
        CHECK(img.at(160 + 48, 160).x < back + 0.1f * flat);
    }
}

TEST_CASE("被写界深度: ピントの合った物の縁に近い光も、元の位置だけ明るくならない") {
    // 光 (半径 40 px にぼける) の 12 px 右から先は、ピントの合った黒い物に隠れている
    DofParams p;
    p.blur = 62.0f;
    p.focus_range = 0.0f;
    p.falloff = 6200.0f;
    for (const float wall : {0.0f, 7200.0f}) {
        HdrImage img(320, 320);
        std::vector<float> depth(img.pixels.size());
        for (int y = 0; y < 320; ++y) {
            for (int x = 0; x < 320; ++x) {
                const bool light = std::hypot(static_cast<float>(x) - 159.5f, static_cast<float>(y) - 159.5f) < 5.0f, black = x >= 172;
                img.at(x, y) = black ? Vec4{0.0f, 0.0f, 0.0f, 1.0f} : light ? Vec4{30.0f, 0.0f, 0.0f, 1.0f} : wall > 0.0f ? Vec4{0.1f, 0.1f, 0.1f, 1.0f} : Vec4{};
                depth[static_cast<std::size_t>(y * 320 + x)] = black ? depth_of(1000.0f) : light ? depth_of(5000.0f) : wall > 0.0f ? depth_of(wall) : 1.0f;
            }
        }
        apply_depth_of_field(img, depth, kNear, kFar, 1000.0f, p, 1.0f, 2);
        const float around = img.at(140, 160).x;
        CHECK(img.at(160, 160).x < 1.25f * around);
        CHECK(img.at(160, 160).x > 0.75f * around);
        CHECK(img.at(200, 160).x < 0.01f);
    }
}

TEST_CASE("被写界深度: ぼけ始めの手前の物の真ん中に、周りの色が混ざらない") {
    // 明るい板 (幅 200 px) の周りは黒。半径を 0 から少しずつ大きくして、板の真ん中の色が変わらないことを見る
    for (float radius = 0.2f; radius < 4.0f; radius += 0.3f) {
        DofParams p;
        p.blur = radius;
        p.focus_range = 0.0f;
        p.falloff = 1.0f;
        HdrImage img(320, 320);
        std::vector<float> depth(img.pixels.size());
        for (int y = 0; y < 320; ++y) {
            for (int x = 0; x < 320; ++x) {
                const bool plate = x >= 60 && x < 260 && y >= 60 && y < 260;
                img.at(x, y) = plate ? Vec4{1.0f, 1.0f, 1.0f, 1.0f} : Vec4{0.0f, 0.0f, 0.0f, 1.0f};
                depth[static_cast<std::size_t>(y * 320 + x)] = depth_of(plate ? 800.0f : 1000.0f);
            }
        }
        apply_depth_of_field(img, depth, kNear, kFar, 1000.0f, p, 1.0f, 2);
        INFO("半径 ", radius);
        CHECK(img.at(160, 160).x == doctest::Approx(1.0f).epsilon(0.005));
        CHECK(img.at(80, 160).x == doctest::Approx(1.0f).epsilon(0.005));
    }
}

TEST_CASE("被写界深度: 三角形のぼけ。奥は角が上、手前は上下が逆になる") {
    DofParams p;
    p.blur = 40.0f;
    p.focus_range = 0.0f;
    p.falloff = 400.0f;
    p.shape.blades = 3;
    const auto lit = [](const HdrImage& img, int x, int y) { return img.at(x, y).x; };
    const HdrImage behind = blurred_light(2000.0f, 2000.0f, p);
    const float in = lit(behind, 160, 160);
    CHECK(in > 0.4f);
    CHECK(lit(behind, 160, 160 - 32) > 0.5f * in);          // 上の角
    CHECK(lit(behind, 160, 160 + 32) < 0.15f + 0.1f * in);  // 下は辺 (半径の半分) より外
    CHECK(lit(behind, 160 + 26, 160 + 15) > 0.5f * in);     // 右下の角
    const HdrImage front = blurred_light(500.0f, 500.0f, p);
    const float in2 = lit(front, 160, 160);
    CHECK(lit(front, 160, 160 + 32) > 0.5f * in2);
    CHECK(lit(front, 160, 160 - 32) < 0.15f + 0.1f * in2);
}

TEST_CASE("被写界深度: 縮小した絵・層の大きさ・端の折り返し") {
    CHECK(dof_downsample_factor(1) == 2);
    CHECK(dof_downsample_factor(3) == 6);
    CHECK(dof_small_size(1921, 2) == 961);
    CHECK(dof_layer_size(1) == 64);
    CHECK(dof_layer_size(64) == 64);
    CHECK(dof_layer_size(961) == 1024);
    CHECK(dof_mirror(-3.0f, 100.0f) == doctest::Approx(3.0f));
    CHECK(dof_mirror(40.0f, 100.0f) == doctest::Approx(40.0f));
    CHECK(dof_mirror(104.0f, 100.0f) == doctest::Approx(96.0f));
    CHECK(dof_mirror(900.0f, 100.0f) == doctest::Approx(0.0f));  // 何度も折り返すほど外は端
}

namespace {

// 64×64、真ん中の 16×16 に白い四角 (奥行き z)
void make_square(HdrImage& img, std::vector<float>& depth, float z) {
    img = HdrImage(64, 64);
    depth.assign(img.pixels.size(), 1.0f);
    for (int y = 24; y < 40; ++y) {
        for (int x = 24; x < 40; ++x) {
            img.at(x, y) = {1.0f, 1.0f, 1.0f, 1.0f};
            depth[static_cast<std::size_t>(y) * 64 + static_cast<std::size_t>(x)] = depth_of(z);
        }
    }
}

float total_alpha(const HdrImage& img) {
    float s = 0.0f;
    for (const Vec4& v : img.pixels) s += v.w;
    return s;
}

}  // namespace

TEST_CASE("被写界深度: ピントが合っていれば変わらない") {
    HdrImage img;
    std::vector<float> depth;
    make_square(img, depth, 1000.0f);
    const HdrImage before = img;
    DofParams p;
    p.blur = 10.0f;
    apply_depth_of_field(img, depth, kNear, kFar, 1000.0f, p, 1.0f, 2);
    for (std::size_t i = 0; i < img.pixels.size(); ++i) {
        CHECK(img.pixels[i].w == doctest::Approx(before.pixels[i].w));
        CHECK(img.pixels[i].x == doctest::Approx(before.pixels[i].x));
    }
}

TEST_CASE("被写界深度: ぼけると外に広がり、全体の不透明度はほぼ保つ") {
    HdrImage img;
    std::vector<float> depth;
    make_square(img, depth, 2000.0f);
    const float before = total_alpha(img);
    DofParams p;
    p.blur = 8.0f;
    p.falloff = 100.0f;
    apply_depth_of_field(img, depth, kNear, kFar, 1000.0f, p, 1.0f, 2);
    CHECK(img.at(20, 32).w > 0.05f);   // 四角の外 (4px 外) にもにじむ
    CHECK(img.at(25, 32).w < 0.95f);   // 縁は薄くなる
    CHECK(img.at(32, 32).w > 0.9f);    // 真ん中はほぼそのまま
    CHECK(img.at(2, 2).w == 0.0f);     // 遠くは何もない
    CHECK(total_alpha(img) == doctest::Approx(before).epsilon(0.1));
    // 乗算済みα: 色は不透明度を超えない
    for (const Vec4& v : img.pixels) CHECK(v.x <= v.w + 1e-4f);
}

TEST_CASE("被写界深度: 何もない画像・ぼけなしは何もしない") {
    HdrImage img(32, 32);
    std::vector<float> depth(img.pixels.size(), 1.0f);
    DofParams p;
    p.blur = 10.0f;
    apply_depth_of_field(img, depth, kNear, kFar, 1000.0f, p, 1.0f, 2);
    CHECK(total_alpha(img) == 0.0f);
    HdrImage sq;
    make_square(sq, depth, 2000.0f);
    const HdrImage before = sq;
    p.blur = 0.0f;
    apply_depth_of_field(sq, depth, kNear, kFar, 1000.0f, p, 1.0f, 2);
    CHECK(sq.at(20, 32).w == before.at(20, 32).w);
}

TEST_CASE("被写界深度: 奥のぼけはくっきりした手前の文字に被らない") {
    // 左半分 (x < 32) は奥 (ぼける)、右半分は手前でピントが合っている
    HdrImage img(64, 32);
    std::vector<float> depth(img.pixels.size(), 1.0f);
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 64; ++x) {
            const bool far_side = x < 32;
            img.at(x, y) = far_side ? Vec4{1.0f, 0.0f, 0.0f, 1.0f} : Vec4{0.0f, 0.0f, 1.0f, 1.0f};
            depth[static_cast<std::size_t>(y) * 64 + static_cast<std::size_t>(x)] = depth_of(far_side ? 3000.0f : 1000.0f);
        }
    }
    DofParams p;
    p.blur = 10.0f;
    apply_depth_of_field(img, depth, kNear, kFar, 1000.0f, p, 1.0f, 2);
    CHECK(img.at(34, 16).x == doctest::Approx(0.0f));  // 手前 (青) に奥の赤が混ざらない
    CHECK(img.at(34, 16).z == doctest::Approx(1.0f));
    CHECK(img.at(29, 16).z < 0.01f);  // 奥のぼけにも、ピントの合った手前の青は混ざらない
    CHECK(img.at(29, 16).x == doctest::Approx(1.0f).epsilon(0.01));
}

TEST_CASE("被写界深度: 手前のぼけは、ピントの合った奥の上へなめらかに広がる") {
    // 奥 (緑) は一面にピントが合い、手前の赤い帯 (x = 48〜80) がぼける
    HdrImage img(128, 64);
    std::vector<float> depth(img.pixels.size(), 1.0f);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 128; ++x) {
            const bool near_side = x >= 48 && x < 80;
            img.at(x, y) = near_side ? Vec4{1.0f, 0.0f, 0.0f, 1.0f} : Vec4{0.0f, 1.0f, 0.0f, 1.0f};
            depth[static_cast<std::size_t>(y) * 128 + static_cast<std::size_t>(x)] = depth_of(near_side ? 500.0f : 1000.0f);
        }
    }
    DofParams p;
    p.blur = 12.0f;
    apply_depth_of_field(img, depth, kNear, kFar, 1000.0f, p, 1.0f, 2);
    const auto red = [&](int x) { return img.at(x, 32).x; };
    CHECK(red(64) > 0.97f);
    CHECK(red(32) < 0.01f);  // 半径 12 の外
    CHECK(red(42) > 0.1f);   // 帯の外にも広がる
    CHECK(red(42) < 0.45f);
    CHECK((red(47) + red(48)) * 0.5f == doctest::Approx(0.5f).epsilon(0.15));  // 縁でちょうど半分
    for (int x = 33; x < 64; ++x) {
        CHECK(red(x) >= red(x - 1) - 0.01f);        // 縁に段が付かない
        CHECK(red(x) - red(x - 1) < 0.12f);
        CHECK(img.at(x, 32).w == doctest::Approx(1.0f).epsilon(0.02));  // 透けない
    }
}

TEST_CASE("被写界深度: 小さな光は、明るさの合計を保って一様な円になる") {
    HdrImage img(256, 256);
    std::vector<float> depth(img.pixels.size(), depth_of(3000.0f));
    for (Vec4& v : img.pixels) v = {0.0f, 0.0f, 0.0f, 1.0f};
    for (int y = 128; y < 130; ++y) {
        for (int x = 128; x < 130; ++x) img.at(x, y).x = 1000.0f;
    }
    DofParams p;
    p.blur = 40.0f;
    apply_depth_of_field(img, depth, kNear, kFar, 1000.0f, p, 1.0f, 2);
    float total = 0.0f, lo = 1e9f, hi = 0.0f, outside = 0.0f;
    for (int y = 0; y < 256; ++y) {
        for (int x = 0; x < 256; ++x) {
            const float v = img.at(x, y).x;
            total += v;
            const float r = std::hypot(static_cast<float>(x) - 128.5f, static_cast<float>(y) - 128.5f);
            if (r < 32.0f) {
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
            if (r > 50.0f) outside = std::max(outside, v);
        }
    }
    CHECK(total == doctest::Approx(4000.0f).epsilon(0.03));
    const float flat = 4000.0f / (3.14159265f * 40.0f * 40.0f);
    CHECK(lo > flat * 0.75f);
    CHECK(hi < flat * 1.25f);
    CHECK(outside < flat * 0.01f);
}

TEST_CASE("被写界深度: 手前のぼけは画像の端で薄くならない") {
    // 縮小した大きさが、タイル (8) の倍数でも層の大きさ (64 の倍数) でもある・ない・端数がある場合
    for (const int size : {80, 128, 90, 95}) {
        CAPTURE(size);
        HdrImage img(size, size);
        std::vector<float> depth(img.pixels.size(), depth_of(500.0f));
        for (Vec4& v : img.pixels) v = {1.0f, 0.5f, 0.0f, 1.0f};
        DofParams p;
        p.blur = 12.0f;
        apply_depth_of_field(img, depth, kNear, kFar, 1000.0f, p, 1.0f, 2);
        float lo = 1.0f;
        for (const Vec4& v : img.pixels) lo = std::min({lo, v.w, v.x});
        CHECK(lo > 0.97f);
    }
}

TEST_CASE("被写界深度: 手前のぼけは、下の床もぼけていても同じなめらかさで重なる") {
    // 灰色の床の上に、手前の赤い帯 (x = 96〜128、半径 13 px)。床のぼけだけを 0〜8 px に変える
    const auto render = [](float floor_radius) {
        HdrImage img(224, 64);
        std::vector<float> depth(img.pixels.size());
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 224; ++x) {
                const bool band = x >= 96 && x < 128;
                img.at(x, y) = band ? Vec4{1.0f, 0.0f, 0.0f, 1.0f} : Vec4{0.5f, 0.5f, 0.5f, 1.0f};
                const float z = 1000.0f - (band ? 500.0f : floor_radius * 500.0f / 13.0f);
                depth[static_cast<std::size_t>(y) * 224 + static_cast<std::size_t>(x)] = depth_of(z);
            }
        }
        DofParams p;
        p.blur = 13.0f;
        p.focus_range = 0.0f;
        p.falloff = 500.0f;
        apply_depth_of_field(img, depth, kNear, kFar, 1000.0f, p, 1.0f, 2);
        return img;
    };
    const HdrImage sharp = render(0.0f);
    for (const float r : {1.2f, 2.0f, 3.0f, 5.0f, 8.0f}) {
        CAPTURE(r);
        const HdrImage img = render(r);
        float worst = 0.0f, lowest = 1.0f;
        for (int x = 64; x < 160; ++x) {
            worst = std::max(worst, std::abs(img.at(x, 32).y - sharp.at(x, 32).y));
            lowest = std::min(lowest, img.at(x, 32).w);
        }
        CHECK(worst < 0.04f);    // 床の色の見え方が変わらない (段・輪郭が出ない)
        CHECK(lowest > 0.98f);   // 穴が開かない
    }
}

TEST_CASE("被写界深度・高品質: 奥行きの区切りは、ぼけの半径をすき間なく表す") {
    const auto check = [](float focus, const DofParams& p, float tolerance) {
        const std::vector<DofLensSlab> slabs = dof_lens_slabs(focus, p);
        REQUIRE(!slabs.empty());
        CHECK(static_cast<int>(slabs.size()) <= kDofMaxLensSlabs);
        CHECK(slabs.front().from == 0.0f);
        CHECK(std::isinf(slabs.back().to));
        for (std::size_t i = 1; i < slabs.size(); ++i) CHECK(slabs[i].from == slabs[i - 1].to);
        for (float z = 2.0f; z < 90000.0f; z *= 1.013f) {
            CAPTURE(z);
            const auto it = std::find_if(slabs.begin(), slabs.end(), [&](const DofLensSlab& s) { return z < s.to; });
            const float want = dof_coc(z, focus, p) * (z < focus ? -1.0f : 1.0f);
            CHECK(std::abs(it->radius(z) - want) <= tolerance);
        }
        CHECK(slabs.back().offset == doctest::Approx(dof_empty_radius(focus, p)));
        return slabs.size();
    };
    DofParams p;
    p.blur = 26.0f;
    check(1000.0f, p, 0.3f);
    p.near_scale = 2.5f;
    p.focus_range = 0.0f;
    p.falloff = 700.0f;
    check(1000.0f, p, 1.2f);  // 手前は 300〜1000 で 65 px まで変わる
    p.falloff = 5000.0f;  // 視点まで届いてもぼけきらない
    p.near_scale = 1.0f;
    check(1400.0f, p, 1.0f);
    p.near_scale = 0.0f;
    check(1400.0f, p, 1.0f);
    // レンズの式。上限が無ければ、範囲 0 のときピントの手前と奥が 1 つの透視投影になる
    DofParams q;
    q.lens = 30000.0f;
    q.limit = 1e9f;
    q.blur = 1e9f;
    q.focus_range = 0.0f;
    CHECK(check(1000.0f, q, 0.01f) <= 3u);
    q.blur = 20.0f;
    q.focus_range = 100.0f;
    q.near_scale = 1.5f;
    check(1000.0f, q, 0.01f);
    q.limit = 15.0f;
    CHECK(check(1000.0f, q, 0.01f) == 5u);
}

TEST_CASE("被写界深度・高品質: レンズの区切りは、合わせると絞りの形になる") {
    for (const int count : kDofLensViewCounts) {
        for (const float rim : {0.0f, 1.0f, -0.6f}) {
            DofShape s;
            s.blades = count == 19 ? 0 : count == 37 ? 5 : 3;
            s.rotation_deg = 20.0f;
            s.aspect = count == 61 ? 0.5f : 1.3f;
            s.rim = rim;
            const std::vector<DofLensView> views = dof_lens_views(s, count);
            REQUIRE(static_cast<int>(views.size()) == count);
            CHECK(views.back().at.x == 0.0f);
            CHECK(views.back().at.y == 0.0f);
            CHECK(views.back().jitter.x == 0.0f);
            const float sx = std::min(s.aspect, 1.0f), sy = std::min(1.0f / s.aspect, 1.0f);
            float total = 0.0f, mx = 0.0f, my = 0.0f;
            for (const DofLensView& v : views) {
                CHECK(v.weight >= 0.0f);
                CHECK(v.size < 3.0f / std::sqrt(static_cast<float>(count)));
                total += v.weight;
                mx += v.weight * v.at.x;
                my += v.weight * v.at.y;
                for (std::size_t i = kDofPoints - 48; i < v.points.size(); ++i) {  // 輪郭の点は形からはみ出さない
                    CHECK(v.points[i].weight >= 0.0f);
                    const float x = (v.at.x + v.size * v.points[i].x) / sx, y = (v.at.y + v.size * v.points[i].y) / sy;
                    CHECK(std::hypot(x, y) <= dof_shape_edge(s, std::atan2(y, x)) + 0.02f);
                }
            }
            CHECK(total == doctest::Approx(1.0f));
            CHECK(std::abs(mx) < 0.01f);
            CHECK(std::abs(my) < 0.01f);
        }
    }
    CHECK(dof_lens_views({}, 40).size() == 37u);
    CHECK(dof_lens_views({}, 1).size() == 7u);
}

TEST_CASE("被写界深度: 向きごとの縁までの長さは、形の輪郭と同じ") {
    DofShape s;
    for (const float e : dof_edges(s)) CHECK(e == doctest::Approx(1.0f));
    CHECK(dof_edges_radius(dof_edges(s)) == doctest::Approx(1.0f));
    s.blades = 6;
    s.rotation_deg = 15.0f;
    s.aspect = 0.5f;
    const DofEdges edges = dof_edges(s);
    CHECK(edges[32] == doctest::Approx(dof_shape_edge(s, 0.5f * 3.14159265f)).epsilon(0.001));  // 真下は縮まない
    CHECK(edges[0] == doctest::Approx(0.5f * dof_shape_edge(s, 0.0f)).epsilon(0.001));
    // 正六角形の面積は円の 0.827 倍
    CHECK(dof_edges_radius(edges) == doctest::Approx(std::sqrt(0.827f * 0.5f)).epsilon(0.005));
    // レンズの区切り: 面積の合計が元の形と同じ
    float sum = 0.0f;
    for (const DofLensView& v : dof_lens_views(s, 37)) {
        const DofEdges cell = dof_edges(v);
        for (const float e : cell) {
            CHECK(e > 0.2f);
            CHECK(e <= 1.001f);
        }
        sum += dof_edges_radius(cell) * dof_edges_radius(cell) * v.size * v.size;
    }
    CHECK(sum == doctest::Approx(0.827f * 0.5f).epsilon(0.02));
}

TEST_CASE("被写界深度・レイトレーシング: 頼んだ回数の 85% 以上を使う、一番細かい分け方") {
    CHECK(dof_ray_lens_count(1) == 7);
    CHECK(dof_ray_lens_count(16) == 7);
    CHECK(dof_ray_lens_count(64) == 61);
    CHECK(dof_ray_lens_count(256) == 127);
    for (int passes = 14; passes <= 1024; ++passes) {
        const int lens = dof_ray_lens_count(passes);
        CHECK(dof_lens_views({}, lens).size() == static_cast<std::size_t>(lens));  // 分け方として正しい数
        CHECK(lens * (passes / lens) <= passes);
        if (passes >= 49) CHECK(lens * (passes / lens) >= 0.85 * passes);
    }
}

TEST_CASE("被写界深度・高品質: 平均した光は、1 枚からぼかしたときと同じ形と明るさになる") {
    // 奥の壁と同じ奥行きの小さな光。区切りごとに、光をレンズの位置だけずらした絵を作ってぼかす
    DofParams p;
    p.blur = 40.0f;
    p.focus_range = 0.0f;
    p.falloff = 0.0f;
    p.shape.blades = 5;
    constexpr int kSize = 160;
    const std::vector<float> depth(kSize * kSize, depth_of(3000.0f));
    const auto light = [](Vec2 at) {
        HdrImage img(kSize, kSize);
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x) {
                const float d = std::hypot(static_cast<float>(x) + 0.5f - 80.0f - at.x, static_cast<float>(y) + 0.5f - 80.0f - at.y);
                img.at(x, y) = {100.0f * dof_saturate(2.5f - d), 0.0f, 0.0f, 1.0f};
            }
        }
        return img;
    };
    HdrImage once = light({0.0f, 0.0f});
    float energy = 0.0f;
    for (const Vec4& v : once.pixels) energy += v.x;
    apply_depth_of_field(once, depth, kNear, kFar, 1000.0f, p, 1.0f, 2);
    HdrImage sum(kSize, kSize);
    for (const DofLensView& view : dof_lens_views(p.shape, 37)) {
        HdrImage img = light({view.at.x * 40.0f + view.jitter.x, view.at.y * 40.0f + view.jitter.y});
        apply_depth_of_field(img, depth, kNear, kFar, 1000.0f, dof_view_params(p, view), 1.0f, 2, &view);
        for (std::size_t i = 0; i < sum.pixels.size(); ++i) sum.pixels[i].x += img.pixels[i].x * view.weight;
    }
    float total = 0.0f, difference = 0.0f;
    for (std::size_t i = 0; i < sum.pixels.size(); ++i) {
        total += sum.pixels[i].x;
        difference += std::abs(sum.pixels[i].x - once.pixels[i].x);
    }
    CHECK(total == doctest::Approx(energy).epsilon(0.03));
    CHECK(difference < 0.12f * energy);
    const float flat = once.at(80, 80).x;
    for (int y = 60; y < 100; ++y) {
        for (int x = 60; x < 100; ++x) CHECK(sum.at(x, y).x == doctest::Approx(flat).epsilon(0.25));
    }
}

TEST_CASE("被写界深度・高品質: 奥行きの範囲を 1 つの式にまとめる") {
    DofParams p;
    p.blur = 26.0f;
    p.focus_range = 0.0f;
    p.falloff = 700.0f;
    const std::vector<DofLensSlab> slabs = dof_lens_slabs(1000.0f, p);
    const auto radius = [&](float z) {
        return std::find_if(slabs.begin(), slabs.end(), [&](const DofLensSlab& s) { return z < s.to; })->radius(z);
    };
    for (const Vec2 range : {Vec2{400.0f, 700.0f}, Vec2{900.0f, 1300.0f}, Vec2{3000.0f, 9000.0f}}) {
        const DofLensSlab c = dof_lens_chord(slabs, range.x, range.y);
        CHECK(c.radius(range.x) == doctest::Approx(radius(range.x)).epsilon(0.001));
        CHECK(c.radius(range.y) == doctest::Approx(radius(range.y)).epsilon(0.001));
    }
    // 視点を含む範囲・幅の無い範囲でも壊れない
    CHECK(std::isfinite(dof_lens_chord(slabs, 0.0f, 500.0f).radius(250.0f)));
    CHECK(std::isfinite(dof_lens_chord(slabs, 800.0f, 800.0f).radius(800.0f)));
    CHECK(dof_lens_chord({}, 1.0f, 2.0f).radius(1.5f) == 0.0f);
}
