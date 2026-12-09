#include <doctest.h>

#include <string>

#include "text3d/preset_file.hpp"

using namespace text3d;

TEST_CASE("プリセットのファイル: 書いて読むと元に戻る") {
    PresetFile p;
    p.kind = "material";
    p.entries = {
        {"前面・ベベルの質感", "1"},
        {"縁取り1::色", "ff00ff"},
        {"グラデーション::色", "ff0000@0,00ff00@5000"},
        {"環境の画像", "C:\\hdr\\studio.hdr"},
        {"複数行", "a\nb\r\nc\\n"},
        {"空の値", ""},
        {"ブルーム::強さ(%)", "0.00,100.00,直線移動"},
    };
    const std::string text = write_preset_file(p);
    CHECK(text.rfind("# text3d preset 1\n", 0) == 0);
    CHECK(text.find("縁取り1::色=ff00ff\n") != std::string::npos);
    PresetFile q;
    std::string err;
    REQUIRE_MESSAGE(parse_preset_file(text, q, &err), err);
    CHECK(q.kind == "material");
    REQUIRE(q.entries.size() == p.entries.size());
    for (size_t i = 0; i < p.entries.size(); ++i) {
        CHECK(q.entries[i].key == p.entries[i].key);
        CHECK(q.entries[i].value == p.entries[i].value);
    }
}

TEST_CASE("プリセットのファイル: 使えない名前は書かない") {
    PresetFile p;
    p.entries = {{"", "1"}, {"a=b", "2"}, {"改\n行", "3"}, {"#x", "4"}, {"kind", "5"}, {"ok", "6"}};
    const std::string text = write_preset_file(p);
    PresetFile q;
    REQUIRE(parse_preset_file(text, q));
    REQUIRE(q.entries.size() == 1);
    CHECK(q.entries[0].key == "ok");
    CHECK(q.kind.empty());
}

TEST_CASE("プリセットのファイル: BOM・CRLF・コメント・重複・壊れた行") {
    const std::string text =
        "\xEF\xBB\xBF# text3d preset 1\r\n"
        "# コメント\r\n"
        "\r\n"
        "a=1\r\n"
        "壊れた行\r\n"
        "=2\r\n"
        "b=x=y\r\n"
        "a=3";
    PresetFile q;
    REQUIRE(parse_preset_file(text, q));
    REQUIRE(q.entries.size() == 2);
    CHECK(q.entries[0].key == "a");
    CHECK(q.entries[0].value == "3");
    CHECK(q.entries[1].key == "b");
    CHECK(q.entries[1].value == "x=y");
}

TEST_CASE("プリセットのファイル: 見出しがなければ失敗") {
    PresetFile q;
    std::string err;
    CHECK_FALSE(parse_preset_file("a=1\n", q, &err));
    CHECK_FALSE(err.empty());
    err.clear();
    CHECK_FALSE(parse_preset_file("", q, &err));
    CHECK_FALSE(err.empty());
}
