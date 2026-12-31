// エディタの設定のファイル (M2-64)
#include <doctest.h>

#include <string>

#include "scene3d/editor_settings.hpp"
#include "scene3d/json.hpp"

using namespace scene3d;

TEST_CASE("エディタの設定: ファイルが無ければ初めの値、壊れていれば知らせる") {
    for (const char* text : {"", " \r\n", "{}"}) {
        const EditorSettingsFile f = read_editor_settings(text);
        CHECK(f.values == EditorSettings{});
        CHECK_FALSE(f.broken);
    }
    for (const char* text : {"{", "[]", "3", "{\"general\": {\"live_update\": true}", "\xff"}) {
        CAPTURE(text);
        const EditorSettingsFile f = read_editor_settings(text);
        CHECK(f.values == EditorSettings{});
        CHECK(f.broken);
    }
    // 形の違う値は、その項目だけ初めの値
    const EditorSettingsFile f = read_editor_settings(R"({"general": {"live_update": "yes", "show_timing": true}, "view": 5})");
    CHECK_FALSE(f.broken);
    CHECK_FALSE(f.values.live_update);
    CHECK(f.values.show_timing);
}

TEST_CASE("エディタの設定: 初めの値から変えた項目だけを書く") {
    EditorSettings now;
    now.lens_keep_size = false;
    std::string text = merge_editor_settings("", {}, now);
    CHECK(json::parse(text) == json::parse(R"({"general": {"lens_keep_size": false}})"));
    CHECK(read_editor_settings(text).values == now);
    // 初めの値に戻すと、書いた項目が消える
    text = merge_editor_settings(text, now, {});
    CHECK(json::parse(text) == json::parse("{}"));
}

TEST_CASE("エディタの設定: 全部の項目が、書いて読むと同じ") {
    EditorSettings now;
    now.live_update = !now.live_update;
    now.wheel_lens = !now.wheel_lens;
    now.lens_keep_size = !now.lens_keep_size;
    now.show_timing = !now.show_timing;
    now.view.grid = !now.view.grid;
    now.view.frame = !now.view.frame;
    now.view.snap_move = 2.5f;
    now.view.snap_angle = 7.5f;
    now.view.snap_scale = 0.05f;
    now.view.orbit_pivot = OrbitPivot::Target;
    now.view.wheel_pivot = WheelPivot::Target;
    now.view.pivot_render_camera = !now.view.pivot_render_camera;
    now.play.once = !now.play.once;
    now.play.return_to_start = !now.play.return_to_start;
    now.play.cache = !now.play.cache;
    now.play.cache_mb = 4096;
    now.play.cache_idle = !now.play.cache_idle;
    PreviewBackground& b = now.view.background;
    b.kind = PreviewBackgroundKind::Image;
    b.color = 0x00FF7F;
    b.recent_colors = {0x00FF7F, 0x123456, 0x000001};
    b.gradient_top = 0xFFFFFF;
    b.gradient_bottom = 0x010203;
    b.image = "C:\\動画\\1 枚目.png";
    b.fit = ImageFit::Stretch;
    now.keys = {{"grid", {KeyChord{KeyCode::G}}}, {"undo", {}}};
    CHECK(read_editor_settings(merge_editor_settings("", {}, now)).values == now);
}

TEST_CASE("エディタの設定: 視点の項目 (M2-66)") {
    EditorSettings now;
    now.view.snap_scale = 0.2f;
    now.view.background.kind = PreviewBackgroundKind::Checker;
    now.view.background.color = 0xABCDEF;
    const std::string text = merge_editor_settings("", {}, now);
    CHECK(json::parse(text) == json::parse(R"({"view": {"snap_scale": 0.2, "background": "checker", "background_color": "#ABCDEF"}})"));
    // 種類は全部、書いて読むと同じ
    for (int k = 0; k < kPreviewBackgroundKinds; ++k) {
        now.view.background.kind = static_cast<PreviewBackgroundKind>(k);
        CHECK(read_editor_settings(merge_editor_settings("", {}, now)).values == now);
    }
    // 分からない名前・形の違う値・範囲の外
    const EditorSettings odd = read_editor_settings(R"({"view": {"background": "movie", "background_fit": 3, "background_color": "red",
        "background_top": "#12345G", "background_recent": ["#000002", 5, "x", "#000001", "#000002"], "grid": "no",
        "snap_move": -5, "snap_angle": 1e300, "snap_scale": null}})")
                                   .values;
    EditorSettings want;
    want.view.background.recent_colors = {2, 1};
    want.view.snap_move = 0.1f;
    want.view.snap_angle = 360.0f;
    CHECK(odd == want);
}

TEST_CASE("エディタの設定: 回り込みとホイールの中心 (M2-74)") {
    const EditorSettings initial;
    CHECK(initial.view.orbit_pivot == OrbitPivot::Selection);
    CHECK(initial.view.wheel_pivot == WheelPivot::Cursor);
    CHECK_FALSE(initial.view.pivot_render_camera);
    EditorSettings now;
    now.view.orbit_pivot = OrbitPivot::Cursor;
    now.view.pivot_render_camera = true;
    CHECK(json::parse(merge_editor_settings("", {}, now)) == json::parse(R"({"view": {"orbit_center": "cursor", "center_render_camera": true}})"));
    // 分からない名前は、初めの値のまま
    CHECK(read_editor_settings(R"({"view": {"orbit_center": "origin", "wheel_center": 1, "center_render_camera": "yes"}})").values == initial);
}

TEST_CASE("エディタの設定: 再生のしかた (M2-75)") {
    const EditorSettings initial;
    CHECK_FALSE(initial.play.once);
    CHECK_FALSE(initial.play.return_to_start);
    EditorSettings now;
    now.play.once = true;
    CHECK(json::parse(merge_editor_settings("", {}, now)) == json::parse(R"({"play": {"once": true}})"));
}

TEST_CASE("エディタの設定: 先読み (M2-76)") {
    const EditorSettings initial;
    CHECK(initial.play.cache);
    CHECK(initial.play.cache_mb == 1024);
    CHECK_FALSE(initial.play.cache_idle);
    // メモリの上限は、選べる大きさに直す
    const auto size = [](const char* text) { return read_editor_settings(text).values.play.cache_mb; };
    CHECK(size(R"({"play": {"cache_mb": 512}})") == 512);
    CHECK(size(R"({"play": {"cache_mb": 3000}})") == 2048);
    CHECK(size(R"({"play": {"cache_mb": 99999}})") == 8192);
    CHECK(size(R"({"play": {"cache_mb": 1}})") == 256);
    CHECK(size(R"({"play": {"cache_mb": -1e300}})") == 256);
    CHECK(size(R"({"play": {"cache_mb": "many"}})") == 1024);
}

TEST_CASE("エディタの設定: 知らない項目と、別の AviUtl2 が変えた項目を残す") {
    // 前に読んだときは {}。その後で、別の AviUtl2 が show_timing を、新しい版が知らない項目を書いた
    const std::string current = R"({"later": [1, 2], "general": {"show_timing": true, "unknown": "x"}, "keys": {"move": "G"}})";
    EditorSettings now;
    now.live_update = true;
    const std::string text = merge_editor_settings(current, {}, now);
    CHECK(json::parse(text) ==
          json::parse(R"({"later": [1, 2], "general": {"show_timing": true, "unknown": "x", "live_update": true}, "keys": {"move": "G"}})"));
    // 知らない項目だけが残る分類は消さない
    CHECK(json::parse(merge_editor_settings(R"({"general": {"live_update": true, "unknown": 1}})", now, {})) ==
          json::parse(R"({"general": {"unknown": 1}})"));
}

TEST_CASE("エディタの設定: 書く直前に壊れていたら、変えた値を全部入れた新しい中身にする") {
    EditorSettings before;
    before.wheel_lens = true;  // 前に読めたときの値
    EditorSettings now = before;
    now.show_timing = true;
    CHECK(read_editor_settings(merge_editor_settings("{ broken", before, now)).values == now);
}

TEST_CASE("エディタの設定: ショートカットキーは命令ごとに書く (M2-70)") {
    const ChordPair g{KeyChord{KeyCode::G}}, two{KeyChord{KeyCode::Y, true}, KeyChord{KeyCode::Z, true, true}};
    EditorSettings before, now;
    before.keys = {{"grid", g}, {"snap", g}};
    now.keys = {{"grid", g}, {"redo", two}, {"undo", {}}};
    // 別の AviUtl2 が変えた magnet と、新しい版の命令 (読めないキーも) は残す
    const std::string current = R"({"keys": {"grid": ["G"], "snap": ["G"], "magnet": ["M"], "later": ["Ctrl+Media"]}})";
    const std::string text = merge_editor_settings(current, before, now);
    CHECK(json::parse(text) ==
          json::parse(R"({"keys": {"grid": ["G"], "magnet": ["M"], "later": ["Ctrl+Media"], "redo": ["Ctrl+Y", "Ctrl+Shift+Z"], "undo": []}})"));
    const KeyChanges read = read_editor_settings(text).values.keys;
    CHECK(read == KeyChanges{{"grid", g}, {"magnet", {KeyChord{KeyCode::M}}}, {"redo", two}, {"undo", {}}});
    // 全部を初めに戻すと、分類ごと消える
    before.keys = {{"grid", g}};
    CHECK(json::parse(merge_editor_settings(R"({"keys": {"grid": ["G"]}})", before, {})) == json::parse("{}"));
    // 形の違う値
    CHECK(read_editor_settings(R"({"keys": ["G"]})").values == EditorSettings{});
}
