#include "text3d/rich_text.hpp"

#include <cmath>
#include <cstdlib>

namespace text3d {

namespace {

std::u32string_view trim(std::u32string_view s) {
    while (!s.empty() && (s.front() == U' ' || s.front() == U'　')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == U' ' || s.back() == U'　')) s.remove_suffix(1);
    return s;
}

std::vector<std::u32string_view> split_commas(std::u32string_view s) {
    std::vector<std::u32string_view> out;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == U',') {
            out.push_back(trim(s.substr(start, i - start)));
            start = i + 1;
        }
    }
    return out;
}

// 数 (全角は扱わない)。読めなければ false
bool parse_number(std::u32string_view s, float& out) {
    if (s.empty()) return false;
    std::string a;
    for (const char32_t c : s) {
        if (c > 0x7F) return false;
        a.push_back(static_cast<char>(c));
    }
    char* end = nullptr;
    const double v = std::strtod(a.c_str(), &end);
    if (end != a.c_str() + a.size() || !std::isfinite(v)) return false;
    out = static_cast<float>(v);
    return true;
}

}  // namespace

std::string utf32_to_utf8(std::u32string_view s) {
    std::string out;
    for (const char32_t c : s) {
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
        } else if (c < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else if (c < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (c >> 12)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (c >> 18)));
            out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    return out;
}

RichText parse_control_tags(std::u32string_view src) {
    RichText r;
    r.text.reserve(src.size());
    r.style_of.reserve(src.size());
    std::uint16_t current = 0;
    for (std::size_t i = 0; i < src.size(); ++i) {
        const char32_t c = src[i];
        if (c == U'<' && i + 1 < src.size()) {
            // <?…?> はスクリプト (中に > があってもよい)
            if (src[i + 1] == U'?') {
                const std::size_t end = src.find(U"?>", i + 2);
                if (end != std::u32string_view::npos) {
                    i = end + 1;
                    continue;
                }
            }
            const std::size_t close = src.find(U'>', i + 1);
            if (close != std::u32string_view::npos) {
                const char32_t kind = src[i + 1];
                const std::u32string_view body = src.substr(i + 2, close - i - 2);
                bool handled = true;
                if (kind == U's' || kind == U'S') {
                    RichStyle st;
                    if (!trim(body).empty()) {
                        const std::vector<std::u32string_view> parts = split_commas(body);
                        float size = 0.0f;
                        if (!parts.empty() && !parts[0].empty()) {
                            if (parse_number(parts[0], size) && size > 0.0f) st.size = size;
                            else handled = false;
                        }
                        if (parts.size() > 1) st.font = utf32_to_utf8(parts[1]);
                        if (parts.size() > 2) {
                            for (const char32_t f : parts[2]) {
                                if (f == U'B' || f == U'b') st.bold = true;
                                if (f == U'I' || f == U'i') st.italic = true;
                            }
                        }
                    }
                    if (handled) {
                        std::size_t found = r.styles.size();
                        for (std::size_t k = 0; k < r.styles.size(); ++k) {
                            if (r.styles[k] == st) found = k;
                        }
                        if (found == r.styles.size()) {
                            if (r.styles.size() >= 0xFFFF) found = 0;
                            else r.styles.push_back(st);
                        }
                        current = static_cast<std::uint16_t>(found);
                    }
                } else if (kind == U'p' || kind == U'P') {
                    PenMove m;
                    m.index = r.text.size();
                    if (trim(body).empty()) {
                        m.reset = true;
                    } else {
                        const std::vector<std::u32string_view> parts = split_commas(body);
                        for (std::size_t k = 0; k < parts.size() && k < 3; ++k) {
                            std::u32string_view p = parts[k];
                            if (p.empty()) continue;
                            // + 付きは今のずれに足す (+-30 で 30 戻す)。- だけなら「ずれ = 負の値」
                            m.relative[k] = p.front() == U'+';
                            if (m.relative[k]) p.remove_prefix(1);
                            float v = 0.0f;
                            if (!parse_number(p, v)) {
                                handled = false;
                                break;
                            }
                            m.value[k] = v;
                            m.set[k] = true;
                        }
                    }
                    if (handled) r.moves.push_back(m);
                } else if (kind == U'#' || kind == U'r' || kind == U'R' || kind == U'w' || kind == U'W' || kind == U'c' ||
                           kind == U'C') {
                    // 色・表示速度・待ち・消去: 今は読み飛ばすだけ
                } else {
                    handled = false;
                }
                if (handled) {
                    i = close;
                    continue;
                }
            }
        }
        r.text.push_back(c);
        r.style_of.push_back(current);
    }
    return r;
}

std::vector<Offset3> pen_offsets(const RichText& rich) {
    std::vector<Offset3> out(rich.text.size());
    Offset3 cur;
    std::size_t m = 0;
    for (std::size_t i = 0; i <= rich.text.size(); ++i) {
        while (m < rich.moves.size() && rich.moves[m].index <= i) {
            const PenMove& pm = rich.moves[m++];
            if (pm.reset) {
                cur = {};
                continue;
            }
            float* dst[3] = {&cur.x, &cur.y, &cur.z};
            for (int k = 0; k < 3; ++k) {
                if (!pm.set[k]) continue;
                *dst[k] = pm.relative[k] ? *dst[k] + pm.value[k] : pm.value[k];
            }
        }
        if (i < out.size()) out[i] = cur;
    }
    return out;
}

}  // namespace text3d
