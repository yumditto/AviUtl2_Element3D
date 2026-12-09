#include <doctest.h>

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

TEST_CASE("被写界深度: 円盤の点") {
    CHECK(dof_ring_count(0.3f) == 1);
    CHECK(dof_ring_count(4.0f) == 2);
    CHECK(dof_ring_count(100.0f) == kDofMaxRings);
    for (int rings = 1; rings <= 3; ++rings) {
        for (int ring = 1; ring <= rings; ++ring) {
            for (int j = 0; j < 8 * ring; ++j) {
                const Vec2f k = dof_kernel_point(ring, j, rings);
                CHECK(std::sqrt(k.x * k.x + k.y * k.y) == doctest::Approx((static_cast<float>(ring) - 0.5f) / static_cast<float>(rings)));
            }
        }
    }
    CHECK(dof_downsample_factor(1) == 2);
    CHECK(dof_downsample_factor(3) == 6);
    CHECK(dof_small_size(1921, 2) == 961);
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
    CHECK(img.at(29, 16).z > 0.05f);                   // 奥の側には手前の青が少し混ざる (境目もぼける)
}
