#pragma once
// 3Dシーン core (内部): 行ごとの文字のファイル (OBJ・MTL) を読む部品
#include <charconv>
#include <cmath>
#include <cstddef>
#include <string_view>

namespace scene3d::detail {

inline std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

// 空白で区切った次の語 (s を進める)
inline std::string_view next_word(std::string_view& s) {
    s = trim(s);
    std::size_t end = 0;
    while (end < s.size() && s[end] != ' ' && s[end] != '\t') ++end;
    const std::string_view w = s.substr(0, end);
    s.remove_prefix(end);
    return w;
}

inline bool parse_float(std::string_view w, float& out) {
    if (w.empty()) return false;
    if (w.front() == '+') w.remove_prefix(1);
    const auto r = std::from_chars(w.data(), w.data() + w.size(), out);
    return r.ec == std::errc{} && std::isfinite(out);
}

// UTF-8 の印 (BOM) を除く
inline std::string_view skip_bom(std::string_view text) {
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    return text;
}

}  // namespace scene3d::detail
