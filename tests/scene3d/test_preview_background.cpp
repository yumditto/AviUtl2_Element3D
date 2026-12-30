// プレビューの背景 (M2-66)
#include <doctest.h>

#include "scene3d/preview_background.hpp"

using namespace scene3d;
using doctest::Approx;

TEST_CASE("最近使った色: 新しい順に 8 つ、同じ色は 1 つ") {
    std::vector<std::uint32_t> recent;
    for (std::uint32_t c = 1; c <= 10; ++c) remember_color(recent, c);
    CHECK(recent == std::vector<std::uint32_t>{10, 9, 8, 7, 6, 5, 4, 3});
    remember_color(recent, 6);
    CHECK(recent == std::vector<std::uint32_t>{6, 10, 9, 8, 7, 5, 4, 3});
    remember_color(recent, 0xFF000006u);  // 上の 8 ビットは見ない
    CHECK(recent.size() == kRecentColors);
    CHECK(recent.front() == 6);
}

TEST_CASE("線の色: 白では暗い線、黒と灰色では明るい線") {
    const auto flat = [](std::uint32_t c) { return BackdropTone{shown_brightness(c), shown_brightness(c)}; };
    CHECK(dark_line_at(flat(0xFFFFFF), 0.5f));
    CHECK(dark_line_at(flat(0xFFE070), 0.5f));
    CHECK_FALSE(dark_line_at(flat(0x000000), 0.5f));
    CHECK_FALSE(dark_line_at(flat(0x2F3237), 0.5f));  // 初めの灰色 (今と同じ線)
    CHECK_FALSE(tone_switch(flat(0xFFFFFF)).has_value());
}

TEST_CASE("線の色: グラデーションでは途中で入れ替わる") {
    const BackdropTone tone{1.0f, 0.0f};
    CHECK(dark_line_at(tone, 0.0f));
    CHECK_FALSE(dark_line_at(tone, 1.0f));
    const std::optional<float> at = tone_switch(tone);
    REQUIRE(at.has_value());
    CHECK(dark_line_at(tone, *at - 0.01f));
    CHECK_FALSE(dark_line_at(tone, *at + 0.01f));
    // 枠の外は、端の色の続き
    CHECK(dark_line_at(tone, -3.0f));
    CHECK_FALSE(dark_line_at(tone, 5.0f));
    // 何かを濃く重ねると、そちらの明るさになる
    CHECK_FALSE(dark_line_at(cover_tone(tone, 0.2f, 1.0f), 0.0f));
    CHECK(dark_line_at(cover_tone(tone, 0.2f, 0.0f), 0.0f));
}

TEST_CASE("画像を枠に合わせる: 収める・覆う・伸ばす") {
    // 枠 160×90、画像 100×100
    const ImagePlacement in = place_image(160.0f, 90.0f, 100.0f, 100.0f, ImageFit::Contain);
    CHECK(in.width == Approx(90.0f));
    CHECK(in.height == Approx(90.0f));
    CHECK(in.x == Approx(35.0f));
    CHECK(in.y == Approx(0.0f));
    CHECK(in.u1 == 1.0f);
    const ImagePlacement cover = place_image(160.0f, 90.0f, 100.0f, 100.0f, ImageFit::Cover);
    CHECK(cover.width == Approx(160.0f));
    CHECK(cover.height == Approx(90.0f));
    CHECK(cover.u0 == Approx(0.0f));
    CHECK(cover.u1 == Approx(1.0f));
    CHECK(cover.v0 == Approx(0.21875f));
    CHECK(cover.v1 == Approx(0.78125f));
    const ImagePlacement fill = place_image(160.0f, 90.0f, 100.0f, 100.0f, ImageFit::Stretch);
    CHECK(fill.width == 160.0f);
    CHECK(fill.height == 90.0f);
    CHECK(fill.v0 == 0.0f);
    // 大きさの無い画像でも壊れない
    CHECK(place_image(160.0f, 90.0f, 0.0f, 0.0f, ImageFit::Contain).width == 160.0f);
}

TEST_CASE("プレビューの背景: 切り替えは 1 周で全部を通る") {
    PreviewBackground b;
    for (const bool image : {false, true}) {
        b = {};
        if (image) b.image = "C:\\a.png";
        std::vector<PreviewBackgroundKind> seen;
        do {
            seen.push_back(b.kind);
            b.kind = next_background(b);
            CHECK((b.kind != PreviewBackgroundKind::Image || image));
        } while (b.kind != PreviewBackgroundKind::Gray && seen.size() < 20);
        CHECK(seen.size() == static_cast<std::size_t>(kPreviewBackgroundKinds) - (image ? 0 : 1));
    }
    // 画像のファイルが無いまま「画像」になっていても、止まらない
    b = {};
    b.kind = PreviewBackgroundKind::Image;
    CHECK(next_background(b) == PreviewBackgroundKind::Gray);
}
