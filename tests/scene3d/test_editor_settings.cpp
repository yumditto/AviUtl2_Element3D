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
    CHECK(read_editor_settings(merge_editor_settings("", {}, now)).values == now);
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
