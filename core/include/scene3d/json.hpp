#pragma once
// 3Dシーン core: 小さな JSON (シーンファイルの読み書き用)
//
// - 文字列は UTF-8 のまま持つ。\uXXXX (サロゲートペアを含む) は UTF-8 に直す
// - オブジェクトのキーは書かれた順を保つ (保存し直しても差分が小さいように)
// - 数は double。書くときは読み戻して同じ値になる最短の表記にする (NaN・無限大は null)
// 外部ライブラリを足さずに済む大きさなので自前で持つ。
#include <cstddef>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace scene3d::json {

class Value;
struct Member;
using Array = std::vector<Value>;
using Object = std::vector<Member>;

class Value {
public:
    enum class Type { Null, Bool, Number, String, List, Dict };  // List = Array, Dict = Object

    // Member はここではまだ不完全な型なので、コンストラクタの本体はすべて json.cpp に置く
    // (variant の後始末が Member の大きさを要るため。clang + libstdc++ で必要)
    Value();
    Value(std::nullptr_t);
    Value(bool b);
    Value(double d);
    Value(float f);  // 「float として最短の表記」の値で持つ (0.1f を 0.10000000149011612 と書かないように)
    Value(int i);
    Value(const char* s);
    Value(std::string s);
    Value(std::string_view s);
    Value(json::Array a);
    Value(json::Object o);
    Value(const Value& other);
    Value(Value&& other) noexcept;
    Value& operator=(const Value& other);
    Value& operator=(Value&& other) noexcept;
    ~Value();

    Type type() const { return static_cast<Type>(v_.index()); }
    bool is_null() const { return type() == Type::Null; }
    bool is_bool() const { return type() == Type::Bool; }
    bool is_number() const { return type() == Type::Number; }
    bool is_string() const { return type() == Type::String; }
    bool is_array() const { return type() == Type::List; }
    bool is_object() const { return type() == Type::Dict; }

    // 型が違えば既定値 (空) を返す
    bool as_bool(bool fallback = false) const;
    double as_number(double fallback = 0.0) const;
    const std::string& as_string() const;
    const json::Array& as_array() const;
    const json::Object& as_object() const;

    // オブジェクトのキーを探す。無い・オブジェクトでなければ null
    const Value* find(std::string_view key) const;
    // オブジェクトにする (でなければ空のオブジェクトに置き換える) してから、キーを書き換えるか末尾に足す
    Value& set(std::string_view key, Value value);
    // 配列にする (でなければ空の配列に置き換える) してから、末尾に足す
    Value& push(Value value);

    bool operator==(const Value& other) const;

private:
    std::variant<std::nullptr_t, bool, double, std::string, json::Array, json::Object> v_;
};

struct Member {
    std::string key;
    Value value;
    bool operator==(const Member& other) const { return key == other.key && value == other.value; }
};

struct ParseError {
    std::string message;  // 空なら成功
    int line = 0;         // 1 始まり
    int column = 0;       // 1 始まり (バイト単位)
};

// text を読む。失敗したら null を返し error に場所と理由を入れる。先頭の UTF-8 BOM は読み飛ばす
Value parse(std::string_view text, ParseError* error = nullptr);

// JSON の文字列の中身 (引用符の間をそのまま写したもの) のエスケープを文字に直す。cgltf は名前をこの形のまま返す。
// 止まらずに読む: 正しくないエスケープはそのまま残し、片方だけのサロゲートは U+FFFD にする。\u0000 は捨てる
std::string unescape(std::string_view raw);
// \uXXXX がそのまま文字として入っているか (エスケープを直し忘れた名前)
bool has_unicode_escape(std::string_view text);

// 書く。indent > 0 なら字下げして改行する (数だけの短い配列は 1 行にまとめる)。末尾に改行は付けない
std::string write(const Value& value, int indent = 2);

}  // namespace scene3d::json
