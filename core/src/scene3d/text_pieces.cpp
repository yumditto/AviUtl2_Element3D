#include "scene3d/text_pieces.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

#include "scene3d/kerning.hpp"
#include "scene3d/modifiers.hpp"
#include "text3d/rich_text.hpp"

namespace scene3d {

namespace {

// 分けるために字形を読む大きさと、曲線を折れ線にする細かさ (px)。表の値は大きさによらないので、いつも同じ
constexpr float kSplitSize = 256.0f;
constexpr float kSplitTolerance = 0.1f;
constexpr std::size_t kMaxTables = 256;   // 覚えておく文字列の数
constexpr std::size_t kMaxGlyphs = 4096;  // 覚えておく字形の数

float merge_of(const TextPieces& p) { return std::isfinite(p.merge) ? std::clamp(p.merge, 0.0f, kMaxPieceMerge) / 100.0f : 0.0f; }

const LetterGroups* find_groups(const TextPieces& p, int index) {
    for (const LetterGroups& l : p.letters) {
        if (l.index == index) return &l;
    }
    return nullptr;
}

// 今の分け方をもとに、選んだ文字の組を書き換える。edit(元のパーツ → 組の番号, 選んだ組)
template <class F>
bool edit_letters(TextPieces& pieces, const text3d::PieceTable& table, std::span<const PieceRef> picked, std::u32string_view now, F&& edit) {
    remap_pieces(pieces, now);
    std::map<int, std::set<int>> by_letter;
    for (const PieceRef& r : picked) by_letter[r.letter].insert(r.piece);
    bool changed = false;
    for (const auto& [index, groups] : by_letter) {
        const text3d::LetterPieces* letter = index >= 0 ? table.find(static_cast<std::size_t>(index)) : nullptr;
        if (!letter) continue;
        std::vector<int> group_of = letter->group_of;
        edit(group_of, groups);
        text3d::LetterPieces after = *letter;
        text3d::set_groups(after, group_of);
        if (after.group_of == letter->group_of) continue;
        changed = true;
        std::erase_if(pieces.letters, [&](const LetterGroups& l) { return l.index == index; });
        // 自動と同じになったら、手で直したものとしては残さない
        text3d::set_groups(after, text3d::near_groups(*letter->glyph, merge_of(pieces)));
        text3d::LetterPieces edited = *letter;
        text3d::set_groups(edited, group_of);
        if (edited.group_of == after.group_of) continue;
        const auto at = std::find_if(pieces.letters.begin(), pieces.letters.end(), [&](const LetterGroups& l) { return l.index > index; });
        pieces.letters.insert(at, {index, edited.group_of});
    }
    return changed;
}

}  // namespace

void append_piece_key(std::string& key, const TextPieces& p) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "\x1fQ%g,%d;", static_cast<double>(merge_of(p)), p.letter_borders ? 1 : 0);
    key += buf;
    if (p.letters.empty()) return;
    key += p.text;
    for (const LetterGroups& l : p.letters) {
        key += '|' + std::to_string(l.index) + ':';
        for (const int g : l.groups) key += std::to_string(g) + ',';
    }
}

void PieceCache::clear() {
    glyphs_.clear();
    tables_.clear();
}

std::shared_ptr<const text3d::PieceTable> PieceCache::get(const Object& o, GlyphSourceFactory& fonts) {
    std::string key = o.text.font + '\x1f' + o.text.string;
    append_piece_key(key, o.pieces);
    ++clock_;
    if (const auto it = tables_.find(key); it != tables_.end()) {
        it->second.used = clock_;
        return it->second.table;
    }
    if (tables_.size() >= kMaxTables) {  // 長く使っていない半分を捨てる
        std::vector<std::uint64_t> used;
        for (const auto& t : tables_) used.push_back(t.second.used);
        std::nth_element(used.begin(), used.begin() + static_cast<std::ptrdiff_t>(used.size() / 2), used.end());
        std::erase_if(tables_, [limit = used[used.size() / 2]](const auto& t) { return t.second.used < limit; });
    }
    if (glyphs_.size() >= kMaxGlyphs) glyphs_.clear();

    const text3d::RichText rich = text3d::parse_control_tags(utf8_to_utf32(o.text.string));
    TextPieces own = o.pieces;
    remap_pieces(own, rich.text);
    const float gap = merge_of(own);
    auto table = std::make_shared<text3d::PieceTable>();
    std::map<std::string, std::unique_ptr<text3d::GlyphSource>> open;  // フォントは、読む字があるときだけ開く
    for (std::size_t i = 0; i < rich.text.size(); ++i) {
        const char32_t c = rich.text[i];
        if (c == U'\n' || c == U'\r' || c == U' ' || c == U'\t' || c == 0x3000) continue;
        std::string font = o.text.font;
        bool bold = false, italic = false;
        if (const std::size_t s = i < rich.style_of.size() ? rich.style_of[i] : 0u; s > 0 && s < rich.styles.size()) {
            if (!rich.styles[s].font.empty()) font = rich.styles[s].font;
            bold = rich.styles[s].bold;
            italic = rich.styles[s].italic;
        }
        const std::string face = (bold ? "B" : "-") + std::string(italic ? "I" : "-") + font;
        std::shared_ptr<const text3d::GlyphPieces>& glyph = glyphs_[face + '\x1f' + std::to_string(static_cast<std::uint32_t>(c))];
        if (!glyph) {
            auto [it, fresh] = open.try_emplace(face);
            if (fresh) {
                it->second = bold || italic ? fonts.open_styled(font, kSplitSize, kSplitTolerance, bold, italic) : fonts.open(font, kSplitSize, kSplitTolerance);
                if (!it->second && font != o.text.font) it->second = fonts.open(o.text.font, kSplitSize, kSplitTolerance);  // 形を作るときと同じ代わり
            }
            if (!it->second) {
                glyphs_.erase(face + '\x1f' + std::to_string(static_cast<std::uint32_t>(c)));
                continue;
            }
            glyph = std::make_shared<text3d::GlyphPieces>(text3d::split_glyph(it->second->glyph(c).outline, kSplitSize));
            ++split_glyphs;
        }
        if (glyph->pieces.empty()) continue;
        text3d::LetterPieces l;
        l.text_index = i;
        l.glyph = glyph;
        const LetterGroups* edited = find_groups(own, static_cast<int>(i));
        text3d::set_groups(l, edited && edited->groups.size() == glyph->pieces.size() ? edited->groups : text3d::near_groups(*glyph, gap));
        table->letters.push_back(std::move(l));
    }
    text3d::count_pieces(*table);
    if (table->letters.empty()) return nullptr;
    tables_[std::move(key)] = {table, clock_};
    return table;
}

bool is_combined_text(const Scene& scene, const Object& o, const SceneIds* ids) {
    if (std::any_of(o.deforms.begin(), o.deforms.end(), [](const Deformer& d) { return d.combines(); })) return true;
    if (boolean_host(scene, o, ids)) return true;
    const Object* parent = o.parent.empty() ? nullptr : find_object(scene, o.parent, ids);
    return parent && (is_boolean_group(*parent) || boolean_step_of(*parent, o.id) >= 0);
}

const char* text_pieces_problem(const Scene& scene, const Object& text, const SceneIds* ids) {
    if (text.type != ObjectType::Text) return "3Dテキストだけで使えます";
    if (is_combined_text(scene, text, ids)) return "くり抜き・合体に使っている文字では使えません";
    return nullptr;
}

void remap_pieces(TextPieces& p, std::u32string_view now) {
    std::string now_text = kerning_text(now);
    if (p.text == now_text) return;
    if (!p.letters.empty()) {
        const std::function<int(int)> to = letter_remap(p.text, now);
        std::erase_if(p.letters, [&](LetterGroups& l) {
            l.index = to(l.index);
            return l.index < 0;
        });
    }
    p.text = std::move(now_text);
}

bool join_pieces(TextPieces& pieces, const text3d::PieceTable& table, std::span<const PieceRef> picked, std::u32string_view now) {
    return edit_letters(pieces, table, picked, now, [](std::vector<int>& group_of, const std::set<int>& groups) {
        for (int& g : group_of) {
            if (groups.contains(g)) g = *groups.begin();
        }
    });
}

bool break_pieces(TextPieces& pieces, const text3d::PieceTable& table, std::span<const PieceRef> picked, std::u32string_view now) {
    return edit_letters(pieces, table, picked, now, [](std::vector<int>& group_of, const std::set<int>& groups) {
        const int free = static_cast<int>(group_of.size());  // 使っていない番号
        for (std::size_t i = 0; i < group_of.size(); ++i) {
            if (groups.contains(group_of[i])) group_of[i] = free + static_cast<int>(i);
        }
    });
}

bool can_join(const text3d::PieceTable& table, std::span<const PieceRef> picked) {
    for (std::size_t i = 0; i < picked.size(); ++i) {
        if (picked[i].letter < 0 || !table.find(static_cast<std::size_t>(picked[i].letter))) continue;
        for (std::size_t k = 0; k < i; ++k) {
            if (picked[k].letter == picked[i].letter && picked[k].piece != picked[i].piece) return true;
        }
    }
    return false;
}

bool can_break(const text3d::PieceTable& table, std::span<const PieceRef> picked) {
    return std::any_of(picked.begin(), picked.end(), [&](const PieceRef& r) {
        const text3d::LetterPieces* l = r.letter >= 0 ? table.find(static_cast<std::size_t>(r.letter)) : nullptr;
        return l && std::count(l->group_of.begin(), l->group_of.end(), r.piece) > 1;
    });
}

std::vector<int> stale_piece_letters(const TextPieces& pieces, const text3d::PieceTable& table, std::u32string_view now) {
    TextPieces own = pieces;
    remap_pieces(own, now);
    std::vector<int> out;
    for (const LetterGroups& l : own.letters) {
        const text3d::LetterPieces* letter = table.find(static_cast<std::size_t>(l.index));
        if (!letter || letter->group_of.size() != l.groups.size()) out.push_back(l.index);
    }
    return out;
}

}  // namespace scene3d
