#include <doctest.h>

#include <limits>
#include <string>

#include "scene3d/json.hpp"

using namespace scene3d;

TEST_CASE("JSON: 基本の型を読む") {
    json::ParseError err;
    const json::Value v = json::parse(R"({"a": 1, "b": [true, false, null], "c": "文字", "d": -2.5e2, "e": {}})", &err);
    REQUIRE(err.message.empty());
    REQUIRE(v.is_object());
    CHECK(v.find("a")->as_number() == 1.0);
    const json::Array& b = v.find("b")->as_array();
    REQUIRE(b.size() == 3);
    CHECK(b[0].as_bool() == true);
    CHECK(b[1].as_bool(true) == false);
    CHECK(b[2].is_null());
    CHECK(v.find("c")->as_string() == "文字");
    CHECK(v.find("d")->as_number() == -250.0);
    CHECK(v.find("e")->is_object());
    CHECK(v.find("x") == nullptr);
    // キーの順は書かれた順
    CHECK(v.as_object()[0].key == "a");
    CHECK(v.as_object()[4].key == "e");
}

TEST_CASE("JSON: 文字列のエスケープと UTF-8") {
    const json::Value v = json::parse(R"(["\"\\\/\b\f\n\r\t", "\u3042", "\ud83d\ude00"])");
    const json::Array& a = v.as_array();
    REQUIRE(a.size() == 3);
    CHECK(a[0].as_string() == "\"\\/\b\f\n\r\t");
    CHECK(a[1].as_string() == "あ");
    CHECK(a[2].as_string() == "\xF0\x9F\x98\x80");
}

TEST_CASE("JSON: 先頭の BOM を読み飛ばす") {
    const json::Value v = json::parse("\xEF\xBB\xBF{\"a\":1}");
    CHECK(v.find("a")->as_number() == 1.0);
}

TEST_CASE("JSON: 壊れた入力は場所と理由を返す") {
    json::ParseError err;
    CHECK(json::parse("{\n  \"a\": 1,\n  \"b\" 2\n}", &err).is_null());
    CHECK_FALSE(err.message.empty());
    CHECK(err.line == 3);
    CHECK(err.column == 7);

    const char* bad[] = {"", "{", "[1,]", "{\"a\":1,}", "tru", "01", "1.", "-", "\"abc", "\"a\nb\"", "\"\\x\"",
                         "\"\\ud800\"", "\"\\udc00\"", "[1] 2", "{a:1}", "1e400", "nan"};
    for (const char* text : bad) {
        json::ParseError e;
        json::parse(text, &e);
        CHECK_MESSAGE(!e.message.empty(), text);
    }
}

TEST_CASE("JSON: 入れ子が深すぎるものは読まない") {
    std::string deep(300, '[');
    deep += std::string(300, ']');
    json::ParseError err;
    json::parse(deep, &err);
    CHECK_FALSE(err.message.empty());
    std::string ok(200, '[');
    ok += std::string(200, ']');
    json::parse(ok, &err);
    CHECK(err.message.empty());
}

TEST_CASE("JSON: 小さすぎる数は 0") {
    json::ParseError err;
    const json::Value v = json::parse("1e-400", &err);
    CHECK(err.message.empty());
    CHECK(v.as_number() == 0.0);
}

TEST_CASE("JSON: 書いて読み戻すと同じ") {
    json::Value v;
    v.set("name", "大当り\n\"確定\"");
    v.set("n", 0.1);
    v.set("pos", json::Array{json::Value(1.5f), json::Value(-2), json::Value(0.1f)});
    v.set("flag", true);
    v.set("none", nullptr);
    json::Value& list = v.set("list", json::Array{});
    list.push(json::Value(json::Object{}));
    list.push(json::Value("x"));
    for (int indent : {0, 2}) {
        const std::string text = json::write(v, indent);
        json::ParseError err;
        const json::Value back = json::parse(text, &err);
        REQUIRE_MESSAGE(err.message.empty(), text);
        CHECK(back == v);
    }
}

TEST_CASE("JSON: 書き方") {
    json::Value v;
    v.set("a", 1);
    v.set("pos", json::Array{json::Value(0.1f), json::Value(1e-7), json::Value(-0.0)});
    v.set("e", json::Array{});
    CHECK(json::write(v, 2) == "{\n  \"a\": 1,\n  \"pos\": [0.1, 1e-07, 0],\n  \"e\": []\n}");
    CHECK(json::write(v, 0) == "{\"a\":1,\"pos\":[0.1,1e-07,0],\"e\":[]}");
    // NaN・無限大は書けないので null
    CHECK(json::write(json::Value(std::numeric_limits<double>::infinity())) == "null");
    // 制御文字は \u で書く
    CHECK(json::write(json::Value(std::string("a\x01"))) == "\"a\\u0001\"");
}

TEST_CASE("JSON: set は同じキーを書き換える") {
    json::Value v;
    v.set("a", 1);
    v.set("b", 2);
    v.set("a", 3);
    REQUIRE(v.as_object().size() == 2);
    CHECK(v.find("a")->as_number() == 3.0);
    CHECK(v.as_object()[0].key == "a");
}

TEST_CASE("JSON: 引用符の中をそのまま写した文字列のエスケープを直す") {
    CHECK(json::unescape(R"(\u8d64\u3044\u8eca)") == "赤い車");
    CHECK(json::unescape(R"(\uD842\uDFB7\u91ce \ud83d\ude97)") == "𠮷野 🚗");  // サロゲートペア
    CHECK(json::unescape(R"(A\\B \"q\" a\/b\t\n)") == "A\\B \"q\" a/b\t\n");
    CHECK(json::unescape("赤 plain (2)") == "赤 plain (2)");
    // 正しくないもの: そのまま残す・片方だけのサロゲートは U+FFFD・\u0000 は捨てる
    CHECK(json::unescape(R"(\u12 \uzzzz \x)") == R"(\u12 \uzzzz \x)");
    CHECK(json::unescape("a\\") == "a\\");
    CHECK(json::unescape(R"(\ud842x\udfb7\ud842\u0041)") == "\uFFFDx\uFFFD\uFFFD" "A");
    CHECK(json::unescape(R"(a\u0000b)") == "ab");

    CHECK(json::has_unicode_escape(R"(質感 \u8d64)"));
    CHECK_FALSE(json::has_unicode_escape(R"(C:\users\u12)"));
    CHECK_FALSE(json::has_unicode_escape("赤"));
}
