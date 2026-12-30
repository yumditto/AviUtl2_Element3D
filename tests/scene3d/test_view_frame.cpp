// 視点の区画の、出力の枠と描く絵の置き方 (M2-66)
#include <doctest.h>

#include <algorithm>
#include <cmath>

#include "scene3d/view_frame.hpp"

using namespace scene3d;

TEST_CASE("視点の枠: 区画を絵が覆い、枠は真ん中・縦横比のまま・余白を残す") {
    struct Area {
        int w, h;
    };
    for (const Area a : {Area{1000, 640}, Area{320, 236}, Area{321, 517}, Area{1999, 301}, Area{2560, 1300}, Area{57, 1000}}) {
        for (const Area out : {Area{1920, 1080}, Area{1080, 1920}, Area{1000, 1000}, Area{4096, 512}}) {
            for (const int margin : {0, 9, 28}) {
                CAPTURE(a.w);
                CAPTURE(a.h);
                CAPTURE(out.w);
                CAPTURE(margin);
                const ViewFrame v = layout_view_frame(a.w, a.h, out.w, out.h, margin);
                const PixelRect &f = v.frame, &c = v.canvas;
                // 絵は区画を全部覆う。はみ出すのは刻みの分まで
                CHECK(c.x <= 0);
                CHECK(c.y <= 0);
                CHECK(c.right() >= a.w);
                CHECK(c.bottom() >= a.h);
                CHECK(c.x >= -kViewFrameStep);
                CHECK(c.y >= -kViewFrameStep);
                CHECK(c.right() <= a.w + kViewFrameStep);
                CHECK(c.bottom() <= a.h + kViewFrameStep);
                // 枠は絵の真ん中 (光軸が動かない)、左上は刻みの倍数
                const PixelRect in = v.frame_in_canvas();
                CHECK(in.x * 2 + in.width == c.width);
                CHECK(in.y * 2 + in.height == c.height);
                CHECK(in.x % kViewFrameStep == 0);
                CHECK(in.y % kViewFrameStep == 0);
                // 枠は余白の中。余白いっぱいまで使う
                CHECK(f.x >= margin);
                CHECK(f.y >= margin);
                CHECK(f.right() <= a.w - margin);
                CHECK(f.bottom() <= a.h - margin);
                CHECK((f.width == a.w - margin * 2 || f.height == a.h - margin * 2));
                const double aspect = static_cast<double>(out.w) / out.h;
                CHECK(std::fabs(f.width - f.height * aspect) <= std::max(1.0, aspect));
            }
        }
    }
}

TEST_CASE("視点の枠: 小さすぎる区画でも壊れない") {
    for (const int w : {0, 1, 5, 40}) {
        const ViewFrame v = layout_view_frame(w, 3, 1920, 1080, 28);
        CHECK(v.frame.width >= 1);
        CHECK(v.frame.height >= 1);
        CHECK(v.canvas.width >= v.frame.width);
        CHECK(v.canvas.right() >= w);
    }
    CHECK(layout_view_frame(100, 100, 0, 0, -5).frame.width >= 1);
}

TEST_CASE("視点の枠: 余白は、小さな区画では割合で縮める") {
    CHECK(view_frame_margin(1000, 640, 28.0f, 0.05f) == 28);
    CHECK(view_frame_margin(1000, 236, 28.0f, 0.05f) == 11);
    CHECK(view_frame_margin(100, 640, 28.0f, 0.05f) == 5);
    CHECK(view_frame_margin(0, 0, 28.0f, 0.05f) == 0);
}
