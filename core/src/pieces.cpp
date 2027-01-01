#include "text3d/pieces.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <utility>

#include "text3d/tessellate.hpp"
#include "text3d/text_animator.hpp"

namespace text3d {

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();

// 同じ点を 2 度通る輪郭 (点だけで触れている所) を、そこで切る
std::vector<Contour> cut_at_touches(const Contour& c) {
    std::vector<Contour> out;
    Contour path;
    std::map<std::pair<float, float>, std::size_t> at;  // 点 → path の番号
    for (const Vec2& p : c) {
        const auto key = std::make_pair(p.x, p.y);
        if (const auto seen = at.find(key); seen != at.end()) {
            const std::size_t from = seen->second;
            out.emplace_back(path.begin() + static_cast<std::ptrdiff_t>(from), path.end());
            for (std::size_t i = from + 1; i < path.size(); ++i) at.erase({path[i].x, path[i].y});
            path.resize(from + 1);
            continue;
        }
        at.emplace(key, path.size());
        path.push_back(p);
    }
    out.push_back(std::move(path));
    std::erase_if(out, [](const Contour& l) { return l.size() < 3; });
    return out;
}

bool crosses(const Contour& c, Vec2 p) {
    bool in = false;
    for (std::size_t i = 0, k = c.size() - 1; i < c.size(); k = i++) {
        if ((c[i].y > p.y) != (c[k].y > p.y) && p.x < (c[k].x - c[i].x) * (p.y - c[i].y) / (c[k].y - c[i].y) + c[i].x) in = !in;
    }
    return in;
}

// 輪郭の塗りの側へ少し入った点 (穴なら、囲んでいる塊の中)
Vec2 filled_side(const Contour& c, float step) {
    std::size_t best = 0;
    float longest = -1.0f;
    for (std::size_t i = 0; i < c.size(); ++i) {
        const float l = length(c[(i + 1) % c.size()] - c[i]);
        if (l > longest) {
            longest = l;
            best = i;
        }
    }
    const Vec2 a = c[best], d = c[(best + 1) % c.size()] - a;
    const Vec2 right = longest > 0.0f ? Vec2{-d.y, d.x} * (1.0f / longest) : Vec2{};
    return a + d * 0.5f + right * std::min(step, longest * 0.25f);
}

void measure(Piece& p) {
    p.lo = {kInf, kInf};
    p.hi = {-kInf, -kInf};
    p.area = 0.0f;
    for (const Contour& c : p.contours) {
        p.area += signed_area(c);
        for (const Vec2& v : c) {
            p.lo = {std::min(p.lo.x, v.x), std::min(p.lo.y, v.y)};
            p.hi = {std::max(p.hi.x, v.x), std::max(p.hi.y, v.y)};
        }
    }
}

// 2 つの矩形のすき間 (重なっていれば 0)
float box_gap(Vec2 alo, Vec2 ahi, Vec2 blo, Vec2 bhi) {
    return length(Vec2{std::max({0.0f, blo.x - ahi.x, alo.x - bhi.x}), std::max({0.0f, blo.y - ahi.y, alo.y - bhi.y})});
}

float edge_distance2(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 d = b - a;
    const float l = dot(d, d);
    const float t = l > 0.0f ? std::clamp(dot(p - a, d) / l, 0.0f, 1.0f) : 0.0f;
    const Vec2 v = p - (a + d * t);
    return dot(v, v);
}

float distance2(const Piece& piece, Vec2 p, float best) {
    for (const Contour& c : piece.contours) {
        for (std::size_t i = 0, k = c.size() - 1; i < c.size(); k = i++) best = std::min(best, edge_distance2(p, c[k], c[i]));
    }
    return best;
}

// a の頂点から b の辺までの近さ (2 乗)。limit2 より近い所が見つかったら止める
float vertex_gap2(const Piece& a, const Piece& b, float best, float enough) {
    for (const Contour& c : a.contours) {
        for (const Vec2& p : c) {
            const float box = box_gap(p, p, b.lo, b.hi);
            if (box * box >= best) continue;
            best = distance2(b, p, best);
            if (best <= enough) return best;
        }
    }
    return best;
}

// 環境によらない乱数 (文字とパーツの番号から 1 度で決める)
std::uint32_t mixed(std::uint32_t seed, std::uint32_t a, std::uint32_t b) {
    std::uint64_t h = (static_cast<std::uint64_t>(seed) << 32 | a) * 0x9E3779B97F4A7C15ull ^ (static_cast<std::uint64_t>(b) + 1u) * 0xBF58476D1CE4E5B9ull;
    h ^= h >> 31;
    h *= 0x94D049BB133111EBull;
    h ^= h >> 29;
    return static_cast<std::uint32_t>(h >> 32);
}

// 文字の中の順番: inner[まとめた後の番号] = 何番目か
std::vector<int> inner_ranks(const std::vector<Piece>& groups, PieceOrder order, std::uint32_t seed, std::uint32_t letter) {
    std::vector<int> list(groups.size());
    std::iota(list.begin(), list.end(), 0);
    // 端の位置は、文字の大きさの 1/200 の幅でそろえて比べる (ほとんど同じ高さの点が、わずかな差で入れ替わらないように)
    const auto step = [](float v) { return std::lround(v * 200.0f); };
    std::stable_sort(list.begin(), list.end(), [&](int ia, int ib) {
        const Piece &a = groups[static_cast<std::size_t>(ia)], &b = groups[static_cast<std::size_t>(ib)];
        switch (order) {
            case PieceOrder::Left: return std::pair(step(a.lo.x), step(a.lo.y)) < std::pair(step(b.lo.x), step(b.lo.y));
            case PieceOrder::Top: return std::pair(step(a.lo.y), step(a.lo.x)) < std::pair(step(b.lo.y), step(b.lo.x));
            case PieceOrder::Large: return a.area > b.area;
            case PieceOrder::Random: break;
        }
        return mixed(seed, letter, static_cast<std::uint32_t>(ia)) < mixed(seed, letter, static_cast<std::uint32_t>(ib));
    });
    std::vector<int> rank(groups.size());
    for (std::size_t r = 0; r < list.size(); ++r) rank[static_cast<std::size_t>(list[r])] = static_cast<int>(r);
    return rank;
}

// 文字どうしの順番が order のとき、文字ごとの、自分より前に動くパーツの数
std::vector<int> firsts(const PieceTable& table, AnimOrder order, std::uint32_t seed) {
    const std::vector<int> rank = anim_unit_ranks(static_cast<int>(table.letters.size()), order, seed);
    std::vector<std::size_t> by_rank(rank.size());
    for (std::size_t i = 0; i < rank.size(); ++i) by_rank[static_cast<std::size_t>(rank[i])] = i;
    std::vector<int> out(rank.size());
    int n = 0;
    for (const std::size_t i : by_rank) {
        out[i] = n;
        n += static_cast<int>(table.letters[i].groups.size());
    }
    return out;
}

}  // namespace

bool inside(const Piece& piece, Vec2 p) {
    if (p.x < piece.lo.x || p.y < piece.lo.y || p.x > piece.hi.x || p.y > piece.hi.y) return false;
    bool in = false;
    for (const Contour& c : piece.contours) in = in != crosses(c, p);
    return in;
}

int piece_at(const std::vector<Piece>& pieces, Vec2 p) {
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        if (inside(pieces[i], p)) return static_cast<int>(i);
    }
    int best = -1;
    float near = kInf;
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const float box = box_gap(p, p, pieces[i].lo, pieces[i].hi);
        if (best >= 0 && box * box >= near) continue;
        const float d = distance2(pieces[i], p, near);
        if (best < 0 || d < near) {
            near = d;
            best = static_cast<int>(i);
        }
    }
    return best;
}

float piece_gap(const Piece& a, const Piece& b, float limit) {
    if (box_gap(a.lo, a.hi, b.lo, b.hi) >= limit) return limit;
    return std::sqrt(vertex_gap2(b, a, vertex_gap2(a, b, limit * limit, 0.0f), 0.0f));
}

std::vector<Piece> find_pieces(const std::vector<Contour>& boundaries, float min_area) {
    std::vector<Piece> out;
    std::vector<Contour> holes;
    for (const Contour& whole : boundaries) {
        for (Contour& c : cut_at_touches(whole)) {
            const float area = signed_area(c);
            if (area < 0.0f) {
                holes.push_back(std::move(c));
            } else if (area > 0.0f) {
                Piece& p = out.emplace_back();
                p.contours.push_back(std::move(c));
                measure(p);
            }
        }
    }
    // 穴は、囲んでいるもののうち一番小さい塊へ
    std::vector<int> owner(holes.size(), -1);
    for (std::size_t h = 0; h < holes.size(); ++h) {
        const Vec2 p = filled_side(holes[h], std::sqrt(std::abs(signed_area(holes[h]))) * 1e-3f);
        for (std::size_t i = 0; i < out.size(); ++i) {
            if (!crosses(out[i].contours.front(), p)) continue;
            if (owner[h] < 0 || out[i].area < out[static_cast<std::size_t>(owner[h])].area) owner[h] = static_cast<int>(i);
        }
    }
    for (std::size_t h = 0; h < holes.size(); ++h) {
        if (owner[h] >= 0) out[static_cast<std::size_t>(owner[h])].contours.push_back(std::move(holes[h]));
    }
    Vec2 lo{kInf, kInf}, hi{-kInf, -kInf};
    for (Piece& p : out) {
        measure(p);
        lo = {std::min(lo.x, p.lo.x), std::min(lo.y, p.lo.y)};
        hi = {std::max(hi.x, p.hi.x), std::max(hi.y, p.hi.y)};
    }
    const float row = out.empty() ? 0.0f : std::max(hi.x - lo.x, hi.y - lo.y) / 50.0f;
    const auto line = [&](const Piece& p) { return row > 0.0f ? std::lround((p.lo.y - lo.y) / row) : 0; };
    std::stable_sort(out.begin(), out.end(), [&](const Piece& a, const Piece& b) {
        const long la = line(a), lb = line(b);
        return la != lb ? la < lb : a.lo.x < b.lo.x;
    });
    // 見えないほど小さい塊
    std::vector<Piece> kept, tiny;
    for (Piece& p : out) (p.area < min_area ? tiny : kept).push_back(std::move(p));
    if (kept.empty()) return tiny;
    for (Piece& p : tiny) {
        std::size_t best = 0;
        float near = kInf;
        for (std::size_t i = 0; i < kept.size(); ++i) {
            const float gap = piece_gap(p, kept[i], std::isfinite(near) ? near : 1.0e9f);
            if (gap < near) {
                near = gap;
                best = i;
            }
        }
        for (Contour& c : p.contours) kept[best].contours.push_back(std::move(c));
        measure(kept[best]);
    }
    return kept;
}

GlyphPieces split_glyph(const Outline& outline, float font_size) {
    GlyphPieces out;
    if (!(font_size > 0.0f) || !std::isfinite(font_size)) return out;
    FlatShape shape = tessellate(outline);
    if (shape.empty()) return out;
    const float unit = 1.0f / font_size;
    for (Contour& c : shape.boundaries) {
        for (Vec2& p : c) p = p * unit;
    }
    out.pieces = find_pieces(shape.boundaries, kTinyPiece);
    out.lo = {kInf, kInf};
    out.hi = {-kInf, -kInf};
    for (const Piece& p : out.pieces) {
        out.lo = {std::min(out.lo.x, p.lo.x), std::min(out.lo.y, p.lo.y)};
        out.hi = {std::max(out.hi.x, p.hi.x), std::max(out.hi.y, p.hi.y)};
    }
    return out;
}

const LetterPieces* PieceTable::find(std::size_t text_index) const {
    const auto it = std::lower_bound(letters.begin(), letters.end(), text_index, [](const LetterPieces& l, std::size_t i) { return l.text_index < i; });
    return it != letters.end() && it->text_index == text_index ? &*it : nullptr;
}

void set_groups(LetterPieces& letter, const std::vector<int>& group_of) {
    const std::size_t n = letter.glyph ? letter.glyph->pieces.size() : 0;
    letter.group_of.resize(n);
    letter.groups.clear();
    std::map<int, int> number;
    for (std::size_t i = 0; i < n; ++i) {
        const Piece& from = letter.glyph->pieces[i];
        const auto [it, fresh] = number.try_emplace(group_of.size() == n ? group_of[i] : static_cast<int>(i), static_cast<int>(number.size()));
        letter.group_of[i] = it->second;
        if (fresh) {
            letter.groups.push_back({{}, from.lo, from.hi, from.area});
            continue;
        }
        Piece& g = letter.groups[static_cast<std::size_t>(it->second)];
        g.lo = {std::min(g.lo.x, from.lo.x), std::min(g.lo.y, from.lo.y)};
        g.hi = {std::max(g.hi.x, from.hi.x), std::max(g.hi.y, from.hi.y)};
        g.area += from.area;
    }
}

std::vector<int> near_groups(const GlyphPieces& glyph, float gap) {
    const std::size_t n = glyph.pieces.size();
    std::vector<int> root(n);
    std::iota(root.begin(), root.end(), 0);
    if (!(gap > 0.0f)) return root;
    const auto top = [&](int i) {
        while (root[static_cast<std::size_t>(i)] != i) i = root[static_cast<std::size_t>(i)];
        return i;
    };
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t k = i + 1; k < n; ++k) {
            const int a = top(static_cast<int>(i)), b = top(static_cast<int>(k));
            // すき間がちょうど gap の所もまとめる
            if (a != b && piece_gap(glyph.pieces[i], glyph.pieces[k], gap + 2e-5f) <= gap + 1e-5f) root[static_cast<std::size_t>(std::max(a, b))] = std::min(a, b);
        }
    }
    for (std::size_t i = 0; i < n; ++i) root[i] = top(static_cast<int>(i));
    return root;
}

void count_pieces(PieceTable& table) {
    table.total = table.most = 0;
    for (LetterPieces& l : table.letters) {
        l.first = table.total;
        const int n = static_cast<int>(l.groups.size());
        table.total += n;
        table.most = std::max(table.most, n);
    }
}

PiecePlace piece_place(const PieceTable& table, std::size_t letter) {
    if (letter >= table.letters.size()) return {};
    return {table.total, table.most, table.letters[letter].first, firsts(table, AnimOrder::CenterOut, 1)[letter], firsts(table, AnimOrder::OutsideIn, 1)[letter]};
}

PieceRanks piece_ranks(const PieceTable& table, AnimOrder order, std::uint32_t seed, const PieceRule& rule, const PiecePlace* place, int letter) {
    PieceRanks out;
    out.ranks.resize(static_cast<std::size_t>(table.total));
    const bool part = place && place->count > 0;
    const bool restart = rule.restart && !rule.numbered;
    const bool shuffled = order == AnimOrder::Random && !rule.numbered;
    out.count = restart ? (part ? place->most : table.most) : (part ? place->count : table.total);
    std::vector<int> first;
    if (!restart && !part && !shuffled) first = firsts(table, rule.numbered ? AnimOrder::Forward : order, seed);
    const std::vector<int> mixed_up = !restart && shuffled ? anim_unit_ranks(out.count, AnimOrder::Random, seed) : std::vector<int>{};
    for (std::size_t i = 0; i < table.letters.size(); ++i) {
        const LetterPieces& l = table.letters[i];
        const int own = static_cast<int>(l.groups.size());
        const PieceOrder by = restart && shuffled ? PieceOrder::Random : rule.order;
        const std::vector<int> inner = inner_ranks(l.groups, by, seed, static_cast<std::uint32_t>(part ? letter : static_cast<int>(i)));
        int from = 0;
        if (!restart && !part) from = shuffled ? l.first : first[i];
        if (!restart && part) {
            switch (rule.numbered ? AnimOrder::Forward : order) {
                case AnimOrder::Forward:
                case AnimOrder::Random: from = place->first; break;
                case AnimOrder::Reverse: from = place->count - place->first - own; break;
                case AnimOrder::CenterOut: from = place->center; break;
                case AnimOrder::OutsideIn: from = place->outside; break;
            }
        }
        for (int k = 0; k < own; ++k) {
            int rank = from + inner[static_cast<std::size_t>(k)];
            if (!mixed_up.empty()) rank = mixed_up[static_cast<std::size_t>(std::clamp(rank, 0, out.count - 1))];
            out.ranks[static_cast<std::size_t>(l.first + k)] = std::clamp(rank, 0, std::max(out.count - 1, 0));
        }
    }
    return out;
}

}  // namespace text3d
