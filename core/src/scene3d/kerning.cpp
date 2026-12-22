#include "scene3d/kerning.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "scene3d/shape.hpp"

namespace scene3d {

namespace {

float finite_or_zero(float v) { return std::isfinite(v) ? v : 0.0f; }

}  // namespace

std::string kerning_text(std::u32string_view display) {
    std::string out;
    out.reserve(display.size());
    for (char32_t c : display) {
        const auto u = static_cast<std::uint32_t>(c);
        if (u > 0x10FFFF || (u >= 0xD800 && u <= 0xDFFF)) c = 0xFFFD;
        const auto v = static_cast<std::uint32_t>(c);
        if (v < 0x80) {
            out += static_cast<char>(v);
        } else if (v < 0x800) {
            out += static_cast<char>(0xC0 | (v >> 6));
            out += static_cast<char>(0x80 | (v & 0x3F));
        } else if (v < 0x10000) {
            out += static_cast<char>(0xE0 | (v >> 12));
            out += static_cast<char>(0x80 | ((v >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (v & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (v >> 18));
            out += static_cast<char>(0x80 | ((v >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((v >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (v & 0x3F));
        }
    }
    return out;
}

std::vector<std::string> remap_kerning(Kerning& k, std::u32string_view now) {
    std::vector<std::string> dropped;
    std::string now_text = kerning_text(now);
    if (k.text == now_text) return dropped;
    const auto n = static_cast<long long>(now.size());
    if (k.text.empty()) {
        // 文字列を覚えていない (手で書いたシーンデータなど): 番号はそのまま、文字の数を越えるものだけ消す
        std::erase_if(k.letters, [&](const LetterKern& l) {
            const bool out = l.index < 0 || l.index >= n;
            if (out) dropped.push_back(l.id);
            return out;
        });
        k.text = std::move(now_text);
        return dropped;
    }
    const std::u32string old = utf8_to_utf32(k.text);
    const std::size_t limit = std::min(old.size(), now.size());
    std::size_t prefix = 0;
    while (prefix < limit && old[prefix] == now[prefix]) ++prefix;
    std::size_t suffix = 0;
    while (suffix < limit - prefix && old[old.size() - 1 - suffix] == now[now.size() - 1 - suffix]) ++suffix;
    const auto p = static_cast<long long>(prefix);
    const auto old_mid = static_cast<long long>(old.size() - prefix - suffix);
    const auto new_mid = static_cast<long long>(now.size() - prefix - suffix);
    const long long delta = n - static_cast<long long>(old.size());
    std::erase_if(k.letters, [&](LetterKern& l) {
        long long i = l.index;
        if (i >= p + old_mid) {
            i += delta;  // 変わった所より後ろ
        } else if (i >= p && i - p >= new_mid) {
            i = -1;  // 変わった所の中で、新しい文字の数より後ろ
        }
        if (i < 0 || i >= n) {
            dropped.push_back(l.id);
            return true;
        }
        l.index = static_cast<int>(i);
        return false;
    });
    k.text = std::move(now_text);
    return dropped;
}

std::vector<text3d::Offset3> kerning_offsets(const Kerning& k, std::u32string_view now) {
    if (k.letters.empty() || now.empty()) return {};
    Kerning fitted;
    const Kerning* use = &k;
    if (k.text != kerning_text(now)) {
        fitted = k;
        remap_kerning(fitted, now);
        use = &fitted;
    }
    std::vector<float> kx(now.size(), 0.0f), ky(now.size(), 0.0f);
    bool any = false;
    for (const LetterKern& l : use->letters) {
        if (l.index < 0 || static_cast<std::size_t>(l.index) >= now.size()) continue;
        const auto i = static_cast<std::size_t>(l.index);
        kx[i] += finite_or_zero(l.x);
        ky[i] += finite_or_zero(l.y);
        any = any || kx[i] != 0.0f || ky[i] != 0.0f;
    }
    if (!any) return {};
    std::vector<text3d::Offset3> out(now.size());
    float acc = 0.0f;
    for (std::size_t i = 0; i < now.size(); ++i) {
        if (now[i] == U'\n' || now[i] == U'\r') {
            acc = 0.0f;  // x は行の中だけで足し合わせる
            continue;
        }
        acc += kx[i];
        out[i] = {acc, ky[i], 0.0f};
    }
    return out;
}

const LetterKern* find_kern(const Kerning& k, int index) {
    for (const LetterKern& l : k.letters) {
        if (l.index == index) return &l;
    }
    return nullptr;
}

LetterKern* find_kern(Kerning& k, int index) {
    return const_cast<LetterKern*>(find_kern(static_cast<const Kerning&>(k), index));
}

LetterKern& kern_at(Kerning& k, int index) {
    if (LetterKern* l = find_kern(k, index)) return *l;
    LetterKern l;
    l.id = next_kern_id(k.letters);
    l.index = index;
    const auto at = std::find_if(k.letters.begin(), k.letters.end(), [&](const LetterKern& x) { return x.index > index; });
    return *k.letters.insert(at, std::move(l));
}

void move_letters(Kerning& k, std::span<const int> letters, std::u32string_view text, float dx, float dy) {
    std::vector<int> sorted(letters.begin(), letters.end());
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
    int line_done = -1;  // 横を足した行の番号
    int line = 0;
    std::size_t pos = 0;
    for (const int i : sorted) {
        if (i < 0 || static_cast<std::size_t>(i) >= text.size()) continue;
        const char32_t c = text[static_cast<std::size_t>(i)];
        if (c == U'\n' || c == U'\r') continue;
        for (; pos < static_cast<std::size_t>(i); ++pos) {
            if (text[pos] == U'\n' || (text[pos] == U'\r' && (pos + 1 >= text.size() || text[pos + 1] != U'\n'))) ++line;
        }
        LetterKern& l = kern_at(k, i);
        l.y += dy;
        if (line != line_done) {
            l.x += dx;
            line_done = line;
        }
    }
}

std::string next_kern_id(std::span<const LetterKern> list) {
    long long n = 0;
    for (const LetterKern& l : list) {
        if (l.id.size() < 2 || l.id[0] != 'k') continue;
        long long v = 0;
        bool digits = true;
        for (std::size_t i = 1; i < l.id.size(); ++i) {
            const char c = l.id[i];
            if (c < '0' || c > '9' || v > 100000000) {
                digits = false;
                break;
            }
            v = v * 10 + (c - '0');
        }
        if (digits) n = std::max(n, v);
    }
    return "k" + std::to_string(n + 1);
}

}  // namespace scene3d
