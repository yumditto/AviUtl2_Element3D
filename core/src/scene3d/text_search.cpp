#include "scene3d/text_search.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>

#include "scene3d/shape.hpp"  // utf8_to_utf32

namespace scene3d {

namespace {

// 半角カタカナ U+FF66〜U+FF9D (ｦ〜ﾝ) のひらがな
constexpr char32_t kHalfKana[] = U"をぁぃぅぇぉゃゅょっーあいうえおかきくけこさしすせそたちつてとなにぬねのはひふへほまみむめもやゆよらりるれろわん";
static_assert(std::size(kHalfKana) - 1 == 0xFF9D - 0xFF66 + 1);

// 濁点・半濁点を付けたひらがな (付かなければそのまま)
char32_t voiced(char32_t c, bool semi) {
    constexpr std::u32string_view kPlain = U"かきくけこさしすせそたちつてとはひふへほ";
    if (semi) return c >= U'は' && c <= U'ほ' && (c - U'は') % 3 == 0 ? c + 2 : c;
    if (c == U'う') return U'ゔ';
    return kPlain.find(c) != std::u32string_view::npos ? c + 1 : c;
}

bool is_space(char32_t c) { return c == U' ' || c == U'\t' || c == U'\u3000'; }

std::u32string fold(std::u32string_view text) {
    std::u32string out;
    for (char32_t c : text) {
        if (c >= 0xFF01 && c <= 0xFF5E) c -= 0xFEE0;  // 全角の英数字・記号
        if (c == 0xFF9E || c == 0xFF9F) {             // 半角の濁点・半濁点
            if (!out.empty()) out.back() = voiced(out.back(), c == 0xFF9F);
            continue;
        }
        if (c >= 0xFF66 && c <= 0xFF9D) c = kHalfKana[c - 0xFF66];
        if (c >= U'ァ' && c <= U'ヶ') c -= U'ァ' - U'ぁ';
        if (c >= U'A' && c <= U'Z') c += U'a' - U'A';
        if (is_space(c) || c == U'・' || c == 0xFF65 || c == U'-' || c == U'_') continue;
        out.push_back(c);
    }
    return out;
}

void append_utf8(std::string& s, char32_t c) {
    const auto put = [&s](std::uint32_t v) { s.push_back(static_cast<char>(static_cast<unsigned char>(v))); };
    const auto v = static_cast<std::uint32_t>(c);
    if (v < 0x80) {
        put(v);
    } else if (v < 0x800) {
        put(0xC0 | (v >> 6));
        put(0x80 | (v & 0x3F));
    } else if (v < 0x10000) {
        put(0xE0 | (v >> 12));
        put(0x80 | ((v >> 6) & 0x3F));
        put(0x80 | (v & 0x3F));
    } else {
        put(0xF0 | (v >> 18));
        put(0x80 | ((v >> 12) & 0x3F));
        put(0x80 | ((v >> 6) & 0x3F));
        put(0x80 | (v & 0x3F));
    }
}

std::string fold32(std::u32string_view text) {
    std::string out;
    for (const char32_t c : fold(text)) append_utf8(out, c);
    return out;
}

// 空白で区切り、そろえた形にする (空になったものは除く)
std::vector<std::string> split_fold(std::string_view utf8) {
    const std::u32string text = utf8_to_utf32(utf8);
    std::vector<std::string> out;
    for (std::size_t from = 0; from < text.size();) {
        const std::size_t to = static_cast<std::size_t>(std::find_if(text.begin() + static_cast<std::ptrdiff_t>(from), text.end(), is_space) - text.begin());
        if (std::string word = fold32(std::u32string_view(text).substr(from, to - from)); !word.empty()) out.push_back(std::move(word));
        from = to + 1;
    }
    return out;
}

constexpr int kNoMatch = std::numeric_limits<int>::max();

int rank_of(const std::string& term, const SearchText& text) {
    if (text.name == term) return 0;
    if (text.name.starts_with(term)) return 1;
    int best = text.name.find(term) != std::string::npos ? 4 : kNoMatch;
    for (const std::string& w : text.words) {
        if (w == term) return std::min(best, 2);
        if (w.starts_with(term)) {
            best = std::min(best, 3);
        } else if (term.size() > 3 && w.find(term) != std::string::npos) {
            best = std::min(best, 5);  // 別名の途中は、かな 1 文字・英字 3 文字までなら見ない (関係の無いものが並ぶため)
        }
    }
    return best;
}

}  // namespace

std::string fold_text(std::string_view utf8) { return fold32(utf8_to_utf32(utf8)); }

SearchText::SearchText(std::string_view name_text, std::string_view word_list) : name(fold_text(name_text)), words(split_fold(word_list)) {}

SearchQuery::SearchQuery(std::string_view typed) : terms_(split_fold(typed)) {}

std::optional<int> SearchQuery::match(std::initializer_list<const SearchText*> texts) const {
    int total = 0;
    for (const std::string& term : terms_) {
        int best = kNoMatch, weaker = 0;
        for (const SearchText* t : texts) {
            if (t) {
                if (const int r = rank_of(term, *t); r != kNoMatch) best = std::min(best, r + weaker);
            }
            weaker += 10;
        }
        if (best == kNoMatch) return std::nullopt;
        total += best;
    }
    return total;
}

}  // namespace scene3d
