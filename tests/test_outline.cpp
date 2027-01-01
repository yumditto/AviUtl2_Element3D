#include <doctest.h>

#include <cmath>
#include <limits>

#include "text3d/outline.hpp"

using namespace text3d;

TEST_CASE("signed_area: y 下向きの画面で時計回りが正") {
    const Contour cw = {{0, 0}, {10, 0}, {10, 10}, {0, 10}};  // 右 → 下 → 左 → 上
    CHECK(signed_area(cw) == doctest::Approx(100.0f));
    const Contour ccw(cw.rbegin(), cw.rend());
    CHECK(signed_area(ccw) == doctest::Approx(-100.0f));
    CHECK(signed_area(Contour{{0, 0}, {1, 1}}) == 0.0f);
}

TEST_CASE("OutlineBuilder: 直線だけの輪郭、閉じる点の重複を捨てる") {
    OutlineBuilder b(0.25f);
    b.move_to({0, 0});
    b.line_to({10, 0});
    b.line_to({10, 10});
    b.line_to({10, 10});  // 重複
    b.line_to({0, 10});
    b.line_to({0, 0});    // 始点に戻る
    b.close();
    const Outline o = b.finish();
    REQUIRE(o.contours.size() == 1);
    CHECK(o.contours[0].size() == 4);
    CHECK(o.fill_rule == FillRule::NonZero);
}

TEST_CASE("OutlineBuilder: 3点未満・NaN の輪郭は捨て、閉じ忘れは finish で閉じる") {
    OutlineBuilder b(0.25f);
    b.move_to({0, 0});
    b.line_to({1, 0});
    b.close();  // 2点しかない
    b.move_to({0, 0});
    b.line_to({std::numeric_limits<float>::quiet_NaN(), 5});
    b.line_to({5, 5});
    b.line_to({0, 5});
    const Outline o = b.finish();  // close 無し
    REQUIRE(o.contours.size() == 1);
    CHECK(o.contours[0].size() == 3);
}

TEST_CASE("OutlineBuilder: 3次ベジェの平坦化は許容誤差内に収まる") {
    // 半径 100 の四分円を 3次ベジェで近似したもの
    const float r = 100.0f;
    const float k = 0.5522847f * r;
    for (float tol : {1.0f, 0.25f, 0.05f}) {
        OutlineBuilder b(tol);
        b.move_to({0, 0});
        b.line_to({r, 0});
        b.cubic_to({r, k}, {k, r}, {0, r});
        const Outline o = b.finish();
        REQUIRE(o.contours.size() == 1);
        const Contour& c = o.contours[0];
        // 曲線上の点 (始点・中心以外) は半径 r の円の近く
        for (size_t i = 2; i < c.size(); ++i) {
            CHECK(std::abs(length(c[i]) - r) < 0.05f + 1e-3f);  // ベジェ近似自体の誤差 (約 0.027%) 程度
        }
        // 隣接2点の中点も円から tol 程度しか離れない (弦の誤差)
        for (size_t i = 1; i + 1 < c.size(); ++i) {
            const Vec2 mid = (c[i] + c[i + 1]) * 0.5f;
            CHECK(r - length(mid) <= tol + 0.05f);
        }
    }
    // 許容誤差を小さくすると分割数が増える
    CHECK(cubic_segments({r, 0}, {r, k}, {k, r}, {0, r}, 0.05f) >
          cubic_segments({r, 0}, {r, k}, {k, r}, {0, r}, 1.0f));
}

TEST_CASE("quad/cubic_segments: 直線なら 1、上限は 256") {
    CHECK(quad_segments({0, 0}, {5, 0}, {10, 0}, 0.1f) == 1);
    CHECK(cubic_segments({0, 0}, {3, 0}, {6, 0}, {9, 0}, 0.1f) == 1);
    CHECK(cubic_segments({0, 0}, {1e6f, 1e6f}, {-1e6f, 1e6f}, {0, 0}, 1e-6f) == 256);
}

TEST_CASE("CurveRecorder: 曲線のまま、点とハンドルにする (M2-83)") {
    CurveRecorder r;
    r.move_to({0, 0});
    r.line_to({10, 0});
    r.quad_to({16, 0}, {16, 6});
    r.cubic_to({16, 9}, {3, 9}, {0, 0});  // 始点に戻る
    r.close();
    r.move_to({5, 5});
    r.line_to({6, 5});  // 閉じない輪郭も、塗りと同じく閉じたものとして残す
    r.line_to({6, 6});
    const std::vector<BezierContour> out = r.finish();
    REQUIRE(out.size() == 2);
    REQUIRE(out[0].size() == 3);  // 終わりの点は始点と同じなので 1 つ
    CHECK(length(out[0][0].out) == 0.0f);
    CHECK(out[0][0].in.x == doctest::Approx(3.0f));
    CHECK(out[0][0].in.y == doctest::Approx(9.0f));
    CHECK(length(out[0][1].in) == 0.0f);
    CHECK(out[0][1].out.x == doctest::Approx(4.0f));  // 2 次 → 3 次: ハンドルは 2/3
    CHECK(out[0][2].in.y == doctest::Approx(-4.0f));
    CHECK(out[0][2].out.y == doctest::Approx(3.0f));
    CHECK(out[1].size() == 3);
    CHECK(CurveRecorder{}.finish().empty());
}
