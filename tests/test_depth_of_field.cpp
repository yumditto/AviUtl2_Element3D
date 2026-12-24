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
