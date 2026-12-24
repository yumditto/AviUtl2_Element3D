// 高さの画像の視差 (M1-11)
#include <doctest.h>

#include <cmath>
#include <cstdint>
#include <vector>

#include "text3d/parallax.hpp"

using namespace text3d;
using doctest::Approx;

namespace {

// 手前を向いた 200 px 四方の面 (画像 1 枚)。1 画素 = 1 px
const Vec3 kN{0.0f, 0.0f, -1.0f};
const Vec3 kPx{1.0f, 0.0f, 0.0f}, kPy{0.0f, 1.0f, 0.0f};
UvGradient flat(float tile_w = 200.0f, float tile_h = 200.0f) {
    return uv_gradient(kN, kPx, kPy, {1.0f / tile_w, 0.0f}, {0.0f, 1.0f / tile_h});
}
// 面の上の点から視点への向き。x = tan(横の角度)
Vec3 view(float x, float y = 0.0f) { return normalize(Vec3{x, y, -1.0f}); }

}  // namespace

TEST_CASE("視差: 画像の座標の傾きと、画像 1 枚の大きさに対する深さ") {
    const UvGradient g = flat();
    REQUIRE(g.valid);
    CHECK(g.u.x == Approx(1.0f / 200.0f));
    CHECK(g.u.y == Approx(0.0f));
    CHECK(g.v.y == Approx(1.0f / 200.0f));
    CHECK(height_depth(g, 0.05f) == Approx(10.0f));
    // 画像が 2 枚ずつ並べば、1 枚が半分の大きさなので深さも半分
    CHECK(height_depth(flat(100.0f, 100.0f), 0.05f) == Approx(5.0f));
    // 縦横が違えば面積の平方根
    CHECK(height_depth(flat(400.0f, 100.0f), 0.05f) == Approx(10.0f));
    // 斜めに見ても (1 画素の動きが面に沿って伸びても)・離れて見ても同じ
    const Vec3 px{2.0f, 0.0f, 0.0f}, py{0.0f, 5.0f, 0.0f};
    CHECK(height_depth(uv_gradient(kN, px, py, {2.0f / 200.0f, 0.0f}, {0.0f, 5.0f / 200.0f}), 0.05f) == Approx(10.0f));
    // UV の無い面
    CHECK_FALSE(uv_gradient(kN, kPx, kPy, {}, {}).valid);
    CHECK(height_depth({}, 0.05f) == 0.0f);
}

TEST_CASE("視差: 平らな高さでは、その深さの平面を見たのと同じだけずれる") {
    const UvGradient g = flat();
    const float depth = height_depth(g, 0.1f);  // 20 px
    for (const float h : {0.0f, 0.25f, 0.6f, 1.0f}) {
        CAPTURE(h);
        const Vec2 s = parallax_shift(kN, view(1.0f), kPx, kPy, g, depth, {}, {0.5f, 0.5f}, [&](Vec2) { return h; });
        // 右から 45 度で見ると、深さ d の所は左へ d px (画像では d / 200) ずれた所が見える
        CHECK(s.x == Approx(-(1.0f - h) * 20.0f / 200.0f).epsilon(0.001));
        CHECK(s.y == Approx(0.0f));
    }
    // 正面から見ればずれない
    const Vec2 s = parallax_shift(kN, view(0.0f), kPx, kPy, g, depth, {}, {0.5f, 0.5f}, [](Vec2) { return 0.0f; });
    CHECK(s.x == 0.0f);
}

TEST_CASE("視差: 一番高い所が面になる (真ん中の灰色ばかりの画像でも全体は沈まない)") {
    const UvGradient g = flat();
    const float depth = height_depth(g, 0.1f);
    const HeightRange range{0.4f, 0.6f};
    const auto at = [&](float h) {
        return parallax_shift(kN, view(1.0f), kPx, kPy, g, depth, range, {0.5f, 0.5f}, [&](Vec2) { return h; });
    };
    CHECK(at(0.6f).x == 0.0f);
    CHECK(at(0.4f).x == Approx(-0.2f * 20.0f / 200.0f).epsilon(0.001));  // 白黒の差が 0.2 なら深さも 0.2 倍
    // 1 色の画像では何も起きない
    CHECK(parallax_shift(kN, view(1.0f), kPx, kPy, g, depth, {0.5f, 0.5f}, {0.5f, 0.5f}, [](Vec2) { return 0.5f; }).x == 0.0f);
}

TEST_CASE("視差: 手前の出っ張りが奥を隠す") {
    const UvGradient g = flat();
    const float depth = height_depth(g, 0.1f);  // 20 px
    // u < 0.5 は高い壁の上、u >= 0.5 は底。右から見ると、底の縁のそばは壁に隠れて壁の側が見える
    const auto step = [](Vec2 uv) { return uv.x < 0.5f ? 1.0f : 0.0f; };
    const Vec3 from_right = view(1.0f);
    const Vec2 near_wall = parallax_shift(kN, from_right, kPx, kPy, g, depth, {}, {0.52f, 0.5f}, step);  // 縁から 4 px
    CHECK(0.52f + near_wall.x == Approx(0.5f).epsilon(0.01));  // 4 px 進んだ所で壁に当たる
    const Vec2 floor = parallax_shift(kN, from_right, kPx, kPy, g, depth, {}, {0.7f, 0.5f}, step);  // 縁から 40 px
    CHECK(0.7f + floor.x == Approx(0.6f).epsilon(0.01));  // 底 (20 px 奥) に届く
}

TEST_CASE("視差: 浅い角度ではずれを減らし、遠くの物では何もしない") {
    const UvGradient g = flat();
    const float depth = height_depth(g, 0.05f);  // 10 px
    const auto black = [](Vec2) { return 0.0f; };
    // cos = 1 / sqrt(1 + tan^2)。境目 (0.3) までは正しいずれ、その先は 0 へ減る
    float last = 0.0f;
    for (const float tan : {0.5f, 1.0f, 2.0f, 3.1f}) {
        const Vec2 s = parallax_shift(kN, view(tan), kPx, kPy, g, depth, {}, {0.5f, 0.5f}, black);
        CHECK(s.x == Approx(-tan * 10.0f / 200.0f).epsilon(0.001));
        last = std::fabs(s.x);
    }
    for (const float tan : {4.0f, 8.0f, 30.0f, 1000.0f}) {
        const Vec2 s = parallax_shift(kN, view(tan), kPx, kPy, g, depth, {}, {0.5f, 0.5f}, black);
        CHECK(std::fabs(s.x) < last);
        last = std::fabs(s.x);
    }
    CHECK(last < 0.001f);
    // 1 画素が 100 px を映すほど遠い: 深さ 10 px は見えないので、画像を読まない
    const Vec3 px{100.0f, 0.0f, 0.0f}, py{0.0f, 100.0f, 0.0f};
    int reads = 0;
    const Vec2 far = parallax_shift(kN, view(1.0f), px, py, g, depth, {}, {0.5f, 0.5f}, [&](Vec2) {
        ++reads;
        return 0.0f;
    });
    CHECK(far.x == 0.0f);
    CHECK(reads == 0);
}

TEST_CASE("視差: 高さの傾きから作る法線") {
    const UvGradient g = flat();
    const float depth = height_depth(g, 0.1f);  // 20 px
    // 右へ行くほど高い坂 (200 px で 1 = 20 px 上がる) は、左 (低い方) を向く
    const Vec3 n = height_normal(kN, g, depth, 1.0f, 0.0f);
    CHECK(n.x == Approx(-0.1f / std::sqrt(1.01f)));
    CHECK(n.z == Approx(-1.0f / std::sqrt(1.01f)));
    CHECK(length(n) == Approx(1.0f));
    const Vec3 same = height_normal(kN, g, depth, 0.0f, 0.0f);
    CHECK(same.z == Approx(-1.0f));
    CHECK(height_normal(kN, {}, depth, 5.0f, 5.0f).z == -1.0f);  // UV なし
}

TEST_CASE("彫った面: 輪郭の先に見える山の陰影は裏返らず、手前から途切れずに続く") {
    // 球を視点 (手前 = -z) から見て、面の向きが輪郭 (90 度) を越えていく。見えている三角形は 40 度手前へ傾いた山の側面
    const Vec3 v{0.0f, 0.0f, -1.0f};
    const auto turned = [](float deg) {
        const float a = deg * 3.14159265f / 180.0f;
        return Vec3{std::sin(a), 0.0f, -std::cos(a)};
    };
    Vec3 last{};
    for (int deg = 60; deg <= 115; ++deg) {
        const Vec3 n = turned(static_cast<float>(deg)), wall = turned(static_cast<float>(deg) - 40.0f);
        const Vec3 py = kPy, px = cross(py, -wall);  // 画面の右・下へ動いたときの、山の側面の上の動き
        const Vec3 side = carved_side(n, v, px, py);
        CHECK(dot(side, n) == Approx(1.0f));  // 裏返らない
        const Vec3 shown = visible_normal(side, wall, v);
        CHECK(length(shown) == Approx(1.0f));
        CHECK(dot(shown, v) >= kCarvedMinCos - 1e-4f);  // 見えている面は手前を向く
        if (deg > 60) CHECK(length(shown - last) < 0.06f);
        last = shown;
    }
    // 本当に裏から見た面は、裏返す (画面の向きによらない)
    CHECK(carved_side({0, 0, 1}, v, kPx, kPy).z == -1.0f);
    CHECK(carved_side({0, 0, 1}, v, kPy, kPx).z == -1.0f);
    CHECK(carved_side(kN, v, kPx, kPy).z == -1.0f);
    // 手前を向いた法線はそのまま。彫った形の法線まで向こうを向いていても、数でない値にならない
    CHECK(visible_normal(kN, turned(30.0f), v).z == -1.0f);
    CHECK(dot(visible_normal(turned(100.0f), turned(100.0f), v), v) > 0.0f);
    CHECK(dot(visible_normal(turned(100.0f), turned(95.0f), v), v) > 0.0f);
}

TEST_CASE("視差: 画像の値の範囲 (チャンネル・反転・形式)") {
    const Rgba8Image small{2, 1, {51, 10, 0, 255, 204, 20, 0, 255}};
    const ChannelRanges r = channel_ranges(small);
    CHECK(r[0].lo == Approx(0.2f));
    CHECK(r[0].hi == Approx(0.8f));
    CHECK(r[3].lo == 1.0f);
    const HeightRange inverted = height_range(r, 0, true);
    CHECK(inverted.lo == Approx(0.2f));
    CHECK(inverted.hi == Approx(0.8f));
    CHECK(height_range(r, 1, true).lo == Approx(1.0f - 20.0f / 255.0f));
    const Rgba16Image wide{1, 1, {65535, 0, 32768, 65535}};
    CHECK(channel_ranges(wide)[2].hi == Approx(0.5f).epsilon(0.001));
    EnvImage hdr;
    hdr.width = 2;
    hdr.height = 1;
    hdr.texels = {{0.25f, 3.0f, 0.0f}, {0.5f, 0.0f, 0.0f}};
    CHECK(channel_ranges(hdr)[0].lo == Approx(0.25f));
    CHECK(channel_ranges(hdr)[1].hi == 1.0f);
    CHECK(channel_ranges(Rgba8Image{})[0].hi == 1.0f);
}
