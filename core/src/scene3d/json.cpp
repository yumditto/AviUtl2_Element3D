#include "scene3d/json.hpp"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <system_error>

namespace scene3d::json {

namespace {
const std::string kEmptyString;
const Array kEmptyArray;
const Object kEmptyObject;
}  // namespace

Value::Value() : v_(nullptr) {}
Value::Value(std::nullptr_t) : v_(nullptr) {}
Value::Value(bool b) : v_(b) {}
Value::Value(double d) : v_(d) {}
Value::Value(int i) : v_(static_cast<double>(i)) {}
Value::Value(const char* s) : v_(std::string(s)) {}
Value::Value(std::string s) : v_(std::move(s)) {}
Value::Value(std::string_view s) : v_(std::string(s)) {}
Value::Value(Array a) : v_(std::move(a)) {}
Value::Value(Object o) : v_(std::move(o)) {}
Value::Value(const Value& other) = default;
Value::Value(Value&& other) noexcept = default;
Value& Value::operator=(const Value& other) = default;
Value& Value::operator=(Value&& other) noexcept = default;
Value::~Value() = default;

Value::Value(float f) {
    if (!std::isfinite(f)) {
        v_ = static_cast<double>(f);
        return;
    }
    char buf[32];
    const auto res = std::to_chars(buf, buf + sizeof(buf), f);
    double d = static_cast<double>(f);
    std::from_chars(buf, res.ptr, d);
    v_ = d;
}

bool Value::as_bool(bool fallback) const { return is_bool() ? std::get<bool>(v_) : fallback; }
double Value::as_number(double fallback) const { return is_number() ? std::get<double>(v_) : fallback; }
const std::string& Value::as_string() const { return is_string() ? std::get<std::string>(v_) : kEmptyString; }
const Array& Value::as_array() const { return is_array() ? std::get<Array>(v_) : kEmptyArray; }
const Object& Value::as_object() const { return is_object() ? std::get<Object>(v_) : kEmptyObject; }

const Value* Value::find(std::string_view key) const {
    if (!is_object()) return nullptr;
    for (const Member& m : std::get<Object>(v_)) {
        if (m.key == key) return &m.value;
    }
    return nullptr;
}

Value& Value::set(std::string_view key, Value value) {
    if (!is_object()) v_ = Object{};
    Object& obj = std::get<Object>(v_);
    for (Member& m : obj) {
        if (m.key == key) {
            m.value = std::move(value);
            return m.value;
        }
    }
    obj.push_back(Member{std::string(key), std::move(value)});
    return obj.back().value;
}

Value& Value::push(Value value) {
    if (!is_array()) v_ = Array{};
    Array& arr = std::get<Array>(v_);
    arr.push_back(std::move(value));
    return arr.back();
}

bool Value::operator==(const Value& other) const { return v_ == other.v_; }

//---------------------------------------------------------------------
//	読む
//---------------------------------------------------------------------
namespace {

constexpr int kMaxDepth = 256;

void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

// s の at から \uXXXX が書いてあればその値、無ければ負
std::int32_t unicode_escape_at(std::string_view s, std::size_t at) {
    if (at + 6 > s.size() || s[at] != '\\' || s[at + 1] != 'u') return -1;
    std::uint32_t v = 0;
    const auto r = std::from_chars(s.data() + at + 2, s.data() + at + 6, v, 16);
    return r.ec == std::errc{} && r.ptr == s.data() + at + 6 ? static_cast<std::int32_t>(v) : -1;
}

class Parser {
public:
    explicit Parser(std::string_view text) : s_(text) {}

    Value run(ParseError* error) {
        if (s_.substr(0, 3) == "\xEF\xBB\xBF") pos_ = 3;
        Value v;
        skip_ws();
        if (parse_value(v, 0)) {
            skip_ws();
            if (pos_ != s_.size()) fail("値の後ろに余計な文字があります");
        }
        if (!message_.empty()) {
            if (error) {
                error->message = message_;
                locate(error_pos_, error->line, error->column);
            }
            return Value{};
        }
        if (error) *error = ParseError{};
        return v;
    }

private:
    std::string_view s_;
    std::size_t pos_ = 0;
    std::string message_;
    std::size_t error_pos_ = 0;

    bool fail(const char* message) {
        if (message_.empty()) {
            message_ = message;
            error_pos_ = pos_;
        }
        return false;
    }

    void locate(std::size_t at, int& line, int& column) const {
        line = 1;
        column = 1;
        for (std::size_t i = 0; i < at && i < s_.size(); ++i) {
            if (s_[i] == '\n') {
                ++line;
                column = 1;
            } else {
                ++column;
            }
        }
    }

    bool eof() const { return pos_ >= s_.size(); }
    char peek() const { return eof() ? '\0' : s_[pos_]; }

    void skip_ws() {
        while (!eof()) {
            const char c = s_[pos_];
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') break;
            ++pos_;
        }
    }

    bool literal(std::string_view word) {
        if (s_.substr(pos_, word.size()) != word) return fail("知らない値です");
        pos_ += word.size();
        return true;
    }

    bool parse_value(Value& out, int depth) {
        if (depth > kMaxDepth) return fail("入れ子が深すぎます");
        if (eof()) return fail("値がありません");
        switch (peek()) {
            case '{': return parse_object(out, depth);
            case '[': return parse_array(out, depth);
            case '"': {
                std::string str;
                if (!parse_string(str)) return false;
                out = Value(std::move(str));
                return true;
            }
            case 't':
                out = Value(true);
                return literal("true");
            case 'f':
                out = Value(false);
                return literal("false");
            case 'n':
                out = Value(nullptr);
                return literal("null");
            default: return parse_number(out);
        }
    }

    bool parse_object(Value& out, int depth) {
        ++pos_;  // {
        Object obj;
        skip_ws();
        if (peek() == '}') {
            ++pos_;
            out = Value(std::move(obj));
            return true;
        }
        while (true) {
            skip_ws();
            if (peek() != '"') return fail("キー (文字列) がありません");
            Member m;
            if (!parse_string(m.key)) return false;
            skip_ws();
            if (peek() != ':') return fail("':' がありません");
            ++pos_;
            skip_ws();
            if (!parse_value(m.value, depth + 1)) return false;
            obj.push_back(std::move(m));
            skip_ws();
            if (peek() == ',') {
                ++pos_;
                continue;
            }
            if (peek() == '}') {
                ++pos_;
                out = Value(std::move(obj));
                return true;
            }
            return fail("',' か '}' がありません");
        }
    }

    bool parse_array(Value& out, int depth) {
        ++pos_;  // [
        Array arr;
        skip_ws();
        if (peek() == ']') {
            ++pos_;
            out = Value(std::move(arr));
            return true;
        }
        while (true) {
            skip_ws();
            Value v;
            if (!parse_value(v, depth + 1)) return false;
            arr.push_back(std::move(v));
            skip_ws();
            if (peek() == ',') {
                ++pos_;
                continue;
            }
            if (peek() == ']') {
                ++pos_;
                out = Value(std::move(arr));
                return true;
            }
            return fail("',' か ']' がありません");
        }
    }

    bool hex4(std::uint32_t& out) {
        if (pos_ + 4 > s_.size()) return fail("\\u の後ろに 16 進 4 桁がありません");
        out = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[pos_++];
            std::uint32_t d = 0;
            if (c >= '0' && c <= '9') d = static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') d = static_cast<std::uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') d = static_cast<std::uint32_t>(c - 'A' + 10);
            else return fail("\\u の後ろに 16 進 4 桁がありません");
            out = out * 16 + d;
        }
        return true;
    }

    bool parse_string(std::string& out) {
        ++pos_;  // "
        while (true) {
            if (eof()) return fail("文字列が閉じていません");
            const char c = s_[pos_];
            if (c == '"') {
                ++pos_;
                return true;
            }
            if (static_cast<unsigned char>(c) < 0x20) return fail("文字列の中に改行などの制御文字があります");
            if (c != '\\') {
                out += c;
                ++pos_;
                continue;
            }
            ++pos_;
            if (eof()) return fail("文字列が閉じていません");
            const char e = s_[pos_++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    std::uint32_t cp = 0;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        std::uint32_t lo = 0;
                        if (s_.substr(pos_, 2) != "\\u") return fail("サロゲートペアの後半がありません");
                        pos_ += 2;
                        if (!hex4(lo)) return false;
                        if (lo < 0xDC00 || lo > 0xDFFF) return fail("サロゲートペアの後半が正しくありません");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return fail("サロゲートペアの前半がありません");
                    }
                    append_utf8(out, cp);
                    break;
                }
                default: return fail("知らないエスケープです");
            }
        }
    }

    bool parse_number(Value& out) {
        const std::size_t start = pos_;
        auto digits = [&] {
            const std::size_t b = pos_;
            while (!eof() && peek() >= '0' && peek() <= '9') ++pos_;
            return pos_ > b;
        };
        if (peek() == '-') ++pos_;
        if (peek() == '0') {
            ++pos_;
        } else if (!digits()) {
            pos_ = start;
            return fail("知らない値です");
        }
        if (peek() == '.') {
            ++pos_;
            if (!digits()) return fail("小数点の後ろに数字がありません");
        }
        if (peek() == 'e' || peek() == 'E') {
            ++pos_;
            if (peek() == '+' || peek() == '-') ++pos_;
            if (!digits()) return fail("指数に数字がありません");
        }
        double d = 0.0;
        const char* first = s_.data() + start;
        const char* last = s_.data() + pos_;
        const auto res = std::from_chars(first, last, d);
        if (res.ec == std::errc::result_out_of_range) {
            // 大きすぎる数は無限大ではなく扱えないものとして止める。小さすぎる数は 0
            const std::string_view num(first, static_cast<std::size_t>(last - first));
            const std::size_t e = num.find_first_of("eE");
            const bool tiny = e != std::string_view::npos && e + 1 < num.size() && num[e + 1] == '-';
            if (!tiny) {
                pos_ = start;
                return fail("数が大きすぎます");
            }
            d = 0.0;
        } else if (res.ec != std::errc{} || res.ptr != last) {
            pos_ = start;
            return fail("数を読めません");
        }
        out = Value(d);
        return true;
    }
};

}  // namespace

Value parse(std::string_view text, ParseError* error) { return Parser(text).run(error); }

std::string unescape(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size();) {
        if (raw[i] != '\\' || i + 1 == raw.size()) {
            out += raw[i++];
            continue;
        }
        if (const std::int32_t cp = unicode_escape_at(raw, i); cp >= 0) {
            i += 6;
            if (cp >= 0xD800 && cp <= 0xDFFF) {
                const std::int32_t low = cp <= 0xDBFF ? unicode_escape_at(raw, i) : -1;
                const bool pair = low >= 0xDC00 && low <= 0xDFFF;
                if (pair) i += 6;
                append_utf8(out, pair ? 0x10000u + (static_cast<std::uint32_t>(cp - 0xD800) << 10) + static_cast<std::uint32_t>(low - 0xDC00)
                                      : 0xFFFDu);
            } else if (cp != 0) {
                append_utf8(out, static_cast<std::uint32_t>(cp));
            }
            continue;
        }
        const char e = raw[i + 1];
        switch (e) {
            case '"': case '\\': case '/': out += e; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            default: out += '\\'; out += e; break;
        }
        i += 2;
    }
    return out;
}

bool has_unicode_escape(std::string_view text) {
    for (std::size_t at = text.find("\\u"); at != std::string_view::npos; at = text.find("\\u", at + 1)) {
        if (unicode_escape_at(text, at) >= 0) return true;
    }
    return false;
}

//---------------------------------------------------------------------
//	書く
//---------------------------------------------------------------------
namespace {

void write_number(std::string& out, double d) {
    if (!std::isfinite(d)) {
        out += "null";
        return;
    }
    if (d == 0.0) {  // -0 も 0 と書く
        out += '0';
        return;
    }
    char buf[64];
    const auto res = std::to_chars(buf, buf + sizeof(buf), d);
    out.append(buf, res.ptr);
}

void write_string(std::string& out, std::string_view s) {
    out += '"';
    for (const char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    out += '"';
}

bool is_flat_number_array(const Array& arr) {
    if (arr.empty() || arr.size() > 16) return false;
    for (const Value& v : arr) {
        if (!v.is_number()) return false;
    }
    return true;
}

void newline(std::string& out, int indent, int depth) {
    if (indent <= 0) return;
    out += '\n';
    out.append(static_cast<std::size_t>(indent * depth), ' ');
}

void write_value(std::string& out, const Value& v, int indent, int depth) {
    switch (v.type()) {
        case Value::Type::Null: out += "null"; break;
        case Value::Type::Bool: out += v.as_bool() ? "true" : "false"; break;
        case Value::Type::Number: write_number(out, v.as_number()); break;
        case Value::Type::String: write_string(out, v.as_string()); break;
        case Value::Type::List: {
            const Array& arr = v.as_array();
            if (arr.empty()) {
                out += "[]";
                break;
            }
            const bool flat = indent <= 0 || is_flat_number_array(arr);
            out += '[';
            for (std::size_t i = 0; i < arr.size(); ++i) {
                if (i > 0) out += flat && indent > 0 ? ", " : ",";
                if (!flat) newline(out, indent, depth + 1);
                write_value(out, arr[i], indent, depth + 1);
            }
            if (!flat) newline(out, indent, depth);
            out += ']';
            break;
        }
        case Value::Type::Dict: {
            const Object& obj = v.as_object();
            if (obj.empty()) {
                out += "{}";
                break;
            }
            out += '{';
            for (std::size_t i = 0; i < obj.size(); ++i) {
                if (i > 0) out += ',';
                newline(out, indent, depth + 1);
                write_string(out, obj[i].key);
                out += indent > 0 ? ": " : ":";
                write_value(out, obj[i].value, indent, depth + 1);
            }
            newline(out, indent, depth);
            out += '}';
            break;
        }
    }
}

}  // namespace

std::string write(const Value& value, int indent) {
    std::string out;
    write_value(out, value, indent, 0);
    return out;
}

}  // namespace scene3d::json
