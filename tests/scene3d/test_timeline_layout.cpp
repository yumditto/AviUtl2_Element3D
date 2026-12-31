// タイムラインの置き場所の計算 (M2-69)
#include <doctest.h>

#include "scene3d/timeline_layout.hpp"

#include <initializer_list>

using namespace scene3d;

TEST_CASE("タイムラインの上の行: 再生は窓の真ん中、キーの設定は右の端に並べる") {
    const TimelineBar b = layout_timeline_bar(1600.0f, 200.0f, 280.0f, 560.0f, 150.0f, 16.0f);
    CHECK(b.center == 660.0f);
    CHECK_FALSE(b.keys_as_button);
    CHECK(b.keys == 1040.0f);
    CHECK(b.keys_width == 560.0f);
}

TEST_CASE("タイムラインの上の行: 右に入らない幅では、キーの設定を 1 つのボタンにまとめる") {
    // 真ん中の右に残るのは 640 + 140 + 16 = 796 から先の 484
    TimelineBar b = layout_timeline_bar(1280.0f, 200.0f, 280.0f, 560.0f, 150.0f, 16.0f);
    CHECK(b.center == 500.0f);
    CHECK(b.keys_as_button);
    CHECK(b.keys == 1130.0f);
    CHECK(b.keys_width == 150.0f);
    // ちょうど入る幅と、1 px 足りない幅
    const float fit = 2.0f * (560.0f + 16.0f) + 280.0f;
    CHECK_FALSE(layout_timeline_bar(fit, 200.0f, 280.0f, 560.0f, 150.0f, 16.0f).keys_as_button);
    CHECK(layout_timeline_bar(fit - 1.0f, 200.0f, 280.0f, 560.0f, 150.0f, 16.0f).keys_as_button);
}

TEST_CASE("タイムラインの上の行: 狭い窓でも、タブ・再生・キーの設定は重ならない") {
    for (float width = 1.0f; width < 2600.0f; width += 7.0f) {
        const TimelineBar b = layout_timeline_bar(width, 200.0f, 280.0f, 560.0f, 150.0f, 16.0f);
        CAPTURE(width);
        CHECK(b.center >= 216.0f);
        CHECK(b.keys >= b.center + 280.0f + 16.0f);
        CHECK(b.keys_width >= 0.0f);
        if (width >= 662.0f) CHECK(b.keys_width >= 150.0f);  // タブ・再生・ボタンと間が全部入る幅
        if (width >= 512.0f) CHECK(b.keys + b.keys_width <= width);
    }
}

TEST_CASE("タイムラインの名前の列は、上の一覧の右端にそろえる") {
    CHECK(timeline_names_right(1600.0f, 296.0f, false, 228.0f) == 296.0f);
    CHECK(timeline_names_right(700.0f, 48.0f, true, 228.0f) == 228.0f);   // 一覧を隠している
    CHECK(timeline_names_right(400.0f, 48.0f, true, 228.0f) == 200.0f);   // 目盛りに半分は残す
    CHECK(timeline_names_right(800.0f, 468.0f, false, 228.0f) == 400.0f);
}

TEST_CASE("時間の目盛り: 数字の間を空け、細かい線はその間を割り切る") {
    TimeRuler r = time_ruler(5.0, 1200.0f, 60.0f);
    CHECK(r.step == 0.25);
    r = time_ruler(5.0, 600.0f, 60.0f);
    CHECK(r.step == 0.5);
    CHECK(r.parts == 2);
    r = time_ruler(60.0, 1200.0f, 60.0f);
    CHECK(r.step == 5.0);
    CHECK(r.parts == 5);
    for (const double length : {0.02, 1.0, 5.0, 33.3, 600.0, 7200.0, 1.0e6}) {
        for (const float width : {48.0f, 300.0f, 1200.0f, 3400.0f}) {
            r = time_ruler(length, width, 60.0f);
            CAPTURE(length);
            CAPTURE(width);
            CHECK(r.parts >= 1);
            // 数字どうしは重ならない (1 つしか出ないときは別)
            CHECK((r.step >= length || r.step / length * static_cast<double>(width) >= 60.0));
        }
    }
    CHECK(time_ruler(0.0, 100.0f, 60.0f).step > 0.0);
    CHECK(time_ruler(5.0, 0.0f, 60.0f).step > 0.0);
}

TEST_CASE("再生範囲の帯: つまみは内側、短い帯では外側へずらして、どれもつかめる") {
    RangeBand b = range_band(100.0f, 200.0f, 8.0f);
    CHECK(b.start0 == 100.0f);
    CHECK(b.start1 == 108.0f);
    CHECK(b.end0 == 192.0f);
    CHECK(b.end1 == 200.0f);
    for (float w = 0.0f; w < 40.0f; w += 0.5f) {
        b = range_band(100.0f, 100.0f + w, 8.0f);
        CAPTURE(w);
        CHECK(b.start1 - b.start0 == doctest::Approx(8.0));
        CHECK(b.end1 - b.end0 == doctest::Approx(8.0));
        CHECK(b.end0 - b.start1 >= doctest::Approx(w / 3.0));
        CHECK(b.start0 <= 100.0f);
        CHECK(b.end1 >= 100.0f + w - 0.001f);
    }
}

TEST_CASE("再生位置の札は、端では中へ寄せる") {
    CHECK(centered_label(500.0f, 40.0f, 100.0f, 900.0f) == 480.0f);
    CHECK(centered_label(100.0f, 40.0f, 100.0f, 900.0f) == 100.0f);
    CHECK(centered_label(895.0f, 40.0f, 100.0f, 900.0f) == 860.0f);
    CHECK(centered_label(50.0f, 40.0f, 100.0f, 120.0f) == 100.0f);  // 札より狭い所では、左にそろえる
}
