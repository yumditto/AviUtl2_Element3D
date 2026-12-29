#include "scene3d/number_input.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

namespace scene3d {

namespace {

// 全角の数字・記号を半角に、単位と空白を除く (UTF-8)
std::string normalize(std::string_view in) {
    struct Map {
        const char* from;
        const char* to;
    };
    static const Map kMaps[] = {
        {"\xEF\xBC\x8B", "+"}, {"\xEF\xBC\x8D", "-"}, {"\xE2\x88\x92", "-"}, {"\xE3\x83\xBC", "-"},  // ＋ － − ー
        {"\xEF\xBC\x8A", "*"}, {"\xC3\x97", "*"},     {"\xEF\xBC\x8F", "/"}, {"\xC3\xB7", "/"},     // ＊ × ／ ÷
        {"\xEF\xBC\x8E", "."}, {"\xE3\x80\x82", "."}, {"\xEF\xBC\x88", "("}, {"\xEF\xBC\x89", ")"},  // ． 。 （ ）
        {"\xEF\xBC\x9D", "="}, {"\xEF\xBC\x8C", ","},                                                // ＝ ，
        // 単位・空白は無視
        {"\xC2\xB0", ""}, {"\xE5\xBA\xA6", ""}, {"\xE7\xA7\x92", ""}, {"\xEF\xBC\x85", ""},  // ° 度 秒 ％
        {"\xE3\x80\x80", ""}, {"px", ""}, {"PX", ""}, {"fps", ""}, {"%", ""}, {" ", ""}, {"\t", ""},
    };
    std::string out;
    out.reserve(in.size());
    std::size_t i = 0;
    while (i < in.size()) {
        bool mapped = false;
        for (const Map& m : kMaps) {
            const std::string_view f(m.from);
            if (in.substr(i, f.size()) == f) {
                out += m.to;
                i += f.size();
                mapped = true;
                break;
            }
        }
        if (mapped) continue;
        // 全角の数字 ０〜９ (EF BC 90〜99)
        if (i + 2 < in.size() && static_cast<unsigned char>(in[i]) == 0xEF && static_cast<unsigned char>(in[i + 1]) == 0xBC &&
            static_cast<unsigned char>(in[i + 2]) >= 0x90 && static_cast<unsigned char>(in[i + 2]) <= 0x99) {
            out += static_cast<char>('0' + (static_cast<unsigned char>(in[i + 2]) - 0x90));
            i += 3;
            continue;
        }
        out += in[i++];
    }
    // 小数点のカンマ (1,5) は読まない: 区切りとして捨てる (1,000 = 1000)
    std::string clean;
    for (char c : out) {
        if (c != ',') clean += c;
    }
    return clean;
}

// 式: expr = term {(+|-) term}、term = factor {(*|/) factor}、factor = (+|-) factor | 数 | ( expr )
struct Parser {
    std::string_view s;
    std::size_t i = 0;
    bool ok = true;
    int depth = 0;

    bool eat(char c) {
        if (i < s.size() && s[i] == c) {
            ++i;
            return true;
        }
        return false;
    }
    double number() {
        const std::size_t from = i;
        while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '.')) ++i;
        const std::string_view t = s.substr(from, i - from);
        if (t.empty() || t == "." || t.find('.') != t.rfind('.')) {
            ok = false;
            return 0.0;
        }
        return std::stod(std::string(t));
    }
    double factor() {
        if (++depth > 64) {
            ok = false;
            return 0.0;
        }
        double v = 0.0;
        if (eat('+')) {
            v = factor();
        } else if (eat('-')) {
            v = -factor();
        } else if (eat('(')) {
            v = expr();
            if (!eat(')')) ok = false;
        } else {
            v = number();
        }
        --depth;
        return v;
    }
    double term() {
        double v = factor();
        while (ok) {
            if (eat('*')) {
                v *= factor();
            } else if (eat('/')) {
                const double d = factor();
                if (d == 0.0) ok = false;
                v = ok ? v / d : 0.0;
            } else {
                break;
            }
        }
        return v;
    }
    double expr() {
        double v = term();
        while (ok) {
            if (eat('+')) {
                v += term();
            } else if (eat('-')) {
                v -= term();
            } else {
                break;
            }
        }
        return v;
    }
};

std::optional<double> parse(std::string_view s) {
    if (s.empty()) return std::nullopt;
    Parser p{s};
    const double v = p.expr();
    if (!p.ok || p.i != s.size() || !std::isfinite(v) || std::abs(v) > 1e12) return std::nullopt;
    return v;
}

}  // namespace

std::optional<double> eval_number(std::string_view text, double current) {
    const std::string s = normalize(text);
    if (s.empty()) return std::nullopt;
    // 今の値から: "+=10" "-=10" "*=2" "/=2"、"*2" "/2"
    const char op = s[0];
    std::string_view rest(s);
    bool relative = false;
    if ((op == '+' || op == '-' || op == '*' || op == '/') && s.size() >= 2 && s[1] == '=') {
        rest.remove_prefix(2);
        relative = true;
    } else if (op == '*' || op == '/') {
        rest.remove_prefix(1);
        relative = true;
    }
    if (!relative) return parse(rest);
    const std::optional<double> v = parse(rest);
    if (!v) return std::nullopt;
    double out = current;
    switch (op) {
        case '+': out = current + *v; break;
        case '-': out = current - *v; break;
        case '*': out = current * *v; break;
        default:
            if (*v == 0.0) return std::nullopt;
            out = current / *v;
            break;
    }
    if (!std::isfinite(out) || std::abs(out) > 1e12) return std::nullopt;
    return out;
}

void scale_linked(float v[3], int axis, float value, float lo, float hi) {
    if (axis < 0 || axis > 2) return;
    const float before = v[axis];
    const bool ratio = std::abs(before) > 1e-6f;
    for (int i = 0; i < 3; ++i) {
        float x = i == axis ? value : ratio ? v[i] * (value / before) : v[i] + (value - before);
        if (!std::isfinite(x)) x = v[i];
        if (lo < hi) x = std::clamp(x, lo, hi);
        v[i] = x;
    }
}

float fill_ratio(float value, float lo, float hi) {
    if (!(lo < hi)) return 0.0f;
    const float t = (value - lo) / (hi - lo);
    return std::isnan(t) ? 0.0f : std::clamp(t, 0.0f, 1.0f);
}

}  // namespace scene3d
