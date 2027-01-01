#include "text3d/text_animator.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <numeric>

#include "text3d/parallel.hpp"
#include "text3d/text_mesh.hpp"

namespace text3d {

namespace {

constexpr float kPi = 3.14159265358979f;

bool is_space(char32_t c) { return c == U' ' || c == U'\t' || c == U'　' || c == U' '; }
bool is_newline(char32_t c) { return c == U'\n' || c == U'\r'; }

// 環境によらず同じ並びになる乱数 (xorshift32)。std::shuffle の結果は実装ごとに違うため使わない
std::uint32_t next_random(std::uint32_t& state) {
    std::uint32_t x = state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return x;
}

float bounce_out(float t) {
    constexpr float n1 = 7.5625f;
    constexpr float d1 = 2.75f;
    if (t < 1.0f / d1) return n1 * t * t;
    if (t < 2.0f / d1) {
        t -= 1.5f / d1;
        return n1 * t * t + 0.75f;
    }
    if (t < 2.5f / d1) {
        t -= 2.25f / d1;
        return n1 * t * t + 0.9375f;
    }
    t -= 2.625f / d1;
    return n1 * t * t + 0.984375f;
}

float finite_or(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

}  // namespace

float apply_easing(Easing easing, float t) {
    t = std::clamp(finite_or(t, 0.0f), 0.0f, 1.0f);
    switch (easing) {
        case Easing::Linear:
            return t;
        case Easing::EaseIn:
            return t * t * t;
        case Easing::EaseOut: {
            const float u = 1.0f - t;
            return 1.0f - u * u * u;
        }
        case Easing::EaseInOut: {
            if (t < 0.5f) return 4.0f * t * t * t;
            const float u = -2.0f * t + 2.0f;
            return 1.0f - u * u * u * 0.5f;
        }
        case Easing::BackOut: {
            constexpr float c1 = 1.70158f;
            constexpr float c3 = c1 + 1.0f;
            const float u = t - 1.0f;
            return 1.0f + c3 * u * u * u + c1 * u * u;
        }
        case Easing::ElasticOut: {
            if (t <= 0.0f) return 0.0f;
            if (t >= 1.0f) return 1.0f;
            constexpr float c4 = 2.0f * kPi / 3.0f;
            return std::pow(2.0f, -10.0f * t) * std::sin((t * 10.0f - 0.75f) * c4) + 1.0f;
        }
        case Easing::BounceOut:
            return bounce_out(t);
        case Easing::Custom:
            break;  // 折れ線は apply_curve() で引く
        case Easing::Hold:
            // 少し手前から 1 にする: 単位ごとの t は割り算の誤差で 1 に届かないことがあり、そのままだと最後まで切り替わらない
            return t >= 1.0f - 1e-4f ? 1.0f : 0.0f;
    }
    return t;
}

float apply_curve(const TextAnimParams& params, float t) {
    if (params.easing != Easing::Custom) return apply_easing(params.easing, t);
    t = std::clamp(finite_or(t, 0.0f), 0.0f, 1.0f);
    const auto& c = params.custom_curve;
    if (c.size() < 2) return t;
    const float x = t * static_cast<float>(c.size() - 1);
    const std::size_t i = std::min(static_cast<std::size_t>(x), c.size() - 2);
    const float f = x - static_cast<float>(i);
    return c[i] + (c[i + 1] - c[i]) * f;
}

std::vector<float> normalize_custom_curve(const std::vector<float>& samples) {
    if (samples.size() < 2) return {};
    const float a = samples.front();
    const float range = samples.back() - a;
    if (!std::isfinite(range) || std::abs(range) < 1e-4f) return {};
    std::vector<float> out;
    out.reserve(samples.size());
    for (float v : samples) out.push_back(std::isfinite(v) ? (v - a) / range : 0.0f);
    out.front() = 0.0f;
    out.back() = 1.0f;
    return out;
}

bool anim_progress_from_time(double duration, double offset, double time, double total_time, AnimDirection& direction,
                             float& progress) {
    if (!std::isfinite(duration) || std::abs(duration) < 1e-4) return false;
    if (!std::isfinite(offset)) offset = 0.0;
    if (duration > 0.0) {
        direction = AnimDirection::In;
        progress = static_cast<float>(std::clamp((time - offset) / duration, 0.0, 1.0));
    } else {
        direction = AnimDirection::Out;
        const double length = -duration;
        const double start = total_time - offset - length;
        progress = static_cast<float>(std::clamp((time - start) / length, 0.0, 1.0));
    }
    return true;
}

std::vector<int> assign_anim_units(std::u32string_view text, const std::vector<std::size_t>& text_indices, AnimUnit unit,
                                   int& count) {
    std::vector<int> out(text_indices.size(), -1);
    count = 0;
    if (text_indices.empty()) return out;

    // 文字の位置ごとに、単語・行の番号を先に数える
    std::vector<int> word_of(text.size(), -1);
    std::vector<int> line_of(text.size(), 0);
    int word = -1;
    int line = 0;
    bool in_word = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char32_t c = text[i];
        if (is_newline(c)) {
            // \r\n は 1 つの改行
            if (!(c == U'\n' && i > 0 && text[i - 1] == U'\r')) ++line;
            in_word = false;
            line_of[i] = line;
            continue;
        }
        line_of[i] = line;
        if (is_space(c)) {
            in_word = false;
            continue;
        }
        if (!in_word) {
            ++word;
            in_word = true;
        }
        word_of[i] = word;
    }

    switch (unit) {
        case AnimUnit::Whole:
            std::fill(out.begin(), out.end(), 0);
            count = 1;
            break;
        case AnimUnit::Characters:
            for (std::size_t k = 0; k < out.size(); ++k) out[k] = static_cast<int>(k);
            count = static_cast<int>(out.size());
            break;
        case AnimUnit::CharactersExcludingSpaces:
            for (std::size_t k = 0; k < out.size(); ++k) {
                const std::size_t i = text_indices[k];
                if (i < text.size() && is_space(text[i])) continue;
                out[k] = count++;
            }
            break;
        case AnimUnit::Words: {
            // 使われている単語の番号を 0 から詰め直す
            std::vector<int> remap(static_cast<std::size_t>(word + 1), -1);
            for (std::size_t k = 0; k < out.size(); ++k) {
                const std::size_t i = text_indices[k];
                if (i >= text.size() || word_of[i] < 0) continue;
                int& r = remap[static_cast<std::size_t>(word_of[i])];
                if (r < 0) r = count++;
                out[k] = r;
            }
            break;
        }
        case AnimUnit::Lines: {
            std::vector<int> remap(static_cast<std::size_t>(line + 1), -1);
            for (std::size_t k = 0; k < out.size(); ++k) {
                const std::size_t i = text_indices[k];
                if (i >= text.size()) continue;
                int& r = remap[static_cast<std::size_t>(line_of[i])];
                if (r < 0) r = count++;
                out[k] = r;
            }
            break;
        }
    }
    return out;
}

std::vector<int> anim_unit_ranks(int count, AnimOrder order, std::uint32_t seed) {
    const std::size_t n = static_cast<std::size_t>(std::max(count, 0));
    std::vector<int> units(n);  // units[rank] = 単位
    std::iota(units.begin(), units.end(), 0);
    switch (order) {
        case AnimOrder::Forward:
            break;
        case AnimOrder::Reverse:
            std::reverse(units.begin(), units.end());
            break;
        case AnimOrder::Random: {
            std::uint32_t state = seed == 0 ? 0x9E3779B9u : seed;
            for (int k = 0; k < 4; ++k) next_random(state);
            for (std::size_t i = n; i > 1; --i) {
                const std::size_t j = next_random(state) % i;
                std::swap(units[i - 1], units[j]);
            }
            break;
        }
        case AnimOrder::CenterOut:
        case AnimOrder::OutsideIn: {
            const float mid = (static_cast<float>(n) - 1.0f) * 0.5f;
            const bool outward = order == AnimOrder::CenterOut;
            std::stable_sort(units.begin(), units.end(), [&](int a, int b) {
                const float da = std::abs(static_cast<float>(a) - mid);
                const float db = std::abs(static_cast<float>(b) - mid);
                return outward ? da < db : da > db;
            });
            break;
        }
    }
    std::vector<int> rank(n);
    for (std::size_t r = 0; r < n; ++r) rank[static_cast<std::size_t>(units[r])] = static_cast<int>(r);
    return rank;
}

UnitPlace part_unit(const TextPart& part, AnimUnit unit) {
    UnitPlace p;
    switch (unit) {
        case AnimUnit::Characters:
        case AnimUnit::CharactersExcludingSpaces: p = part.letter; break;
        case AnimUnit::Words: p = part.word; break;
        case AnimUnit::Lines: p = part.line; break;
        case AnimUnit::Whole: p = {0, 1}; break;
    }
    if (p.count <= 0) return {};
    return {std::clamp(p.index, 0, p.count - 1), p.count};
}

PiecePlace part_pieces(const TextPart& part, const PieceTable& table) {
    if (part.pieces.count > 0 || part.letter.count <= 0) return part.pieces;
    const int own = std::max(table.total, 1), i = std::clamp(part.letter.index, 0, part.letter.count - 1);
    const auto before = [&](AnimOrder order) { return anim_unit_ranks(part.letter.count, order, 1)[static_cast<std::size_t>(i)] * own; };
    return {part.letter.count * own, own, i * own, before(AnimOrder::CenterOut), before(AnimOrder::OutsideIn)};
}

float anim_unit_weight(int rank, int count, float progress, const TextAnimParams& params) {
    const int n = std::max(count, 1);
    const float overlap = std::clamp(finite_or(params.overlap, 1.0f), 0.0f, 1.0f);
    const float p = std::clamp(finite_or(progress, 0.0f), 0.0f, 1.0f);
    const float d = 1.0f / (1.0f + static_cast<float>(n - 1) * (1.0f - overlap));
    const float start = static_cast<float>(std::clamp(rank, 0, n - 1)) * d * (1.0f - overlap);
    const float t = std::clamp((p - start) / d, 0.0f, 1.0f);
    const float e = apply_curve(params, t);
    return params.direction == AnimDirection::In ? 1.0f - e : e;
}

GlyphPose make_glyph_pose(const AnimTransform& tr, float weight, Vec3 center) {
    GlyphPose pose;
    pose.anchor = center + tr.pivot;
    if (!std::isfinite(weight) || weight == 0.0f) return pose;
    const Vec3 rot = tr.rotation_deg * weight;
    const Vec3 s{1.0f + (finite_or(tr.scale.x, 1.0f) - 1.0f) * weight, 1.0f + (finite_or(tr.scale.y, 1.0f) - 1.0f) * weight,
                 1.0f + (finite_or(tr.scale.z, 1.0f) - 1.0f) * weight};
    const Mat3 r = rotation_xyz(rot.x, rot.y, rot.z);
    Mat3 sm;
    Mat3 inv;
    const auto safe_inv = [](float v) {
        constexpr float kMin = 1e-4f;
        if (std::abs(v) < kMin) v = v < 0.0f ? -kMin : kMin;
        return 1.0f / v;
    };
    sm.m[0][0] = s.x;
    sm.m[1][1] = s.y;
    sm.m[2][2] = s.z;
    inv.m[0][0] = safe_inv(s.x);
    inv.m[1][1] = safe_inv(s.y);
    inv.m[2][2] = safe_inv(s.z);
    pose.linear = r * sm;
    pose.normal = r * inv;
    pose.offset = tr.position * weight;
    pose.opacity = std::clamp(1.0f + (finite_or(tr.opacity, 1.0f) - 1.0f) * weight, 0.0f, 1.0f);
    pose.identity = false;
    return pose;
}

namespace {
// 頂点の範囲 [first, last) に変形をかける。毎フレーム全頂点に回るので、行列の掛け算・正規化を
// その場で書いて (math.cpp の関数呼び出しをなくして) 速くする。計算は normalize(pose.normal * n) と同じ
void apply_glyph_pose_range(MeshVertex* first, MeshVertex* last, const GlyphPose& pose) {
    if (pose.identity) return;
    const float (&a)[3][3] = pose.linear.m;
    const float (&b)[3][3] = pose.normal.m;
    const Vec3 c = pose.anchor;
    const Vec3 t = pose.anchor + pose.offset;
    for (MeshVertex* v = first; v != last; ++v) {
        const float px = v->pos.x - c.x, py = v->pos.y - c.y, pz = v->pos.z - c.z;
        v->pos = {a[0][0] * px + a[0][1] * py + a[0][2] * pz + t.x, a[1][0] * px + a[1][1] * py + a[1][2] * pz + t.y,
                  a[2][0] * px + a[2][1] * py + a[2][2] * pz + t.z};
        const float nx = v->normal.x, ny = v->normal.y, nz = v->normal.z;
        const float mx = b[0][0] * nx + b[0][1] * ny + b[0][2] * nz;
        const float my = b[1][0] * nx + b[1][1] * ny + b[1][2] * nz;
        const float mz = b[2][0] * nx + b[2][1] * ny + b[2][2] * nz;
        const float len = std::sqrt(mx * mx + my * my + mz * mz);
        const float inv = len > 0.0f ? 1.0f / len : 1.0f;
        v->normal = {mx * inv, my * inv, mz * inv};
    }
}
}  // namespace

void apply_glyph_pose(TriangleList& tris, const GlyphPose& pose) {
    apply_glyph_pose_range(tris.data(), tris.data() + tris.size(), pose);
}

namespace {

Vec3 bounds_center(const Bounds& b) { return (b.min + b.max) * 0.5f; }

// 「全体」のときは、つながった縁取りも文字と同じ変形で動かす (どの文字も同じ変形)
bool borders_follow(const TextMesh& mesh, const std::vector<GlyphPose>& poses) {
    return !mesh.glyphs.empty() && !poses.empty() && !poses.front().identity;
}

// 文字の単位の番号 (mesh.glyphs と同じ並び) と、単位の数。文字列から分けた文字 (TextMesh::part) は、元の文字列での番号と数
std::vector<int> mesh_units(const TextMesh& mesh, std::u32string_view text, AnimUnit unit, int& count) {
    std::vector<std::size_t> indices, letter_of;  // 文字分解で分けた文字は、パーツを 1 文字にまとめて数える
    indices.reserve(mesh.glyphs.size());
    letter_of.reserve(mesh.glyphs.size());
    for (const auto& g : mesh.glyphs) {
        if (indices.empty() || g.piece == kWholeLetter || indices.back() != g.text_index) indices.push_back(g.text_index);
        letter_of.push_back(indices.size() - 1);
    }
    const std::vector<int> letters = assign_anim_units(text, indices, unit, count);
    std::vector<int> units(letter_of.size());
    for (std::size_t i = 0; i < units.size(); ++i) units[i] = letters[letter_of[i]];
    if (!mesh.part) return units;
    if (const UnitPlace place = part_unit(*mesh.part, unit); place.count > 0) {
        count = place.count;
        for (int& u : units) u = u < 0 ? u : place.index;  // 分けた文字は、まとめて 1 つの単位
    }
    return units;
}

// mesh.glyphs の 1 つずつが、何番目に動くか (rank が負なら動かない) と、回転・拡大の中心
struct Turn {
    int rank = -1;
    int count = 1;  // 順番の数
    Vec3 center;
};
Vec3 letter_center(const ExtrudedGlyph& g) { return g.piece == kWholeLetter ? g.center : g.letter_center; }

// share: 1文字ごとに始めから数えるとき、count をその文字のパーツの数にする (範囲の割合のため)
std::vector<Turn> piece_turns(const TextMesh& mesh, AnimOrder order, std::uint32_t seed, const PieceRule& rule, bool share) {
    const PieceTable& table = *mesh.pieces;
    const PiecePlace place = mesh.part ? part_pieces(*mesh.part, table) : PiecePlace{};
    const PieceRanks ranks = piece_ranks(table, order, seed, rule, mesh.part ? &place : nullptr, mesh.part ? mesh.part->letter.index : 0);
    std::vector<Turn> out(mesh.glyphs.size());
    for (std::size_t i = 0; i < out.size(); ++i) {
        const ExtrudedGlyph& g = mesh.glyphs[i];
        out[i].center = rule.letter_pivot ? letter_center(g) : g.center;
        const LetterPieces* letter = table.find(g.text_index);
        if (!letter || letter->groups.empty() || g.piece == kWholeLetter) continue;
        const auto first = ranks.ranks.begin() + letter->first, last = first + static_cast<std::ptrdiff_t>(letter->groups.size());
        if (g.piece == kLetterBorder) out[i].rank = rule.border_last ? *std::max_element(first, last) : *std::min_element(first, last);
        else out[i].rank = first[std::min<std::ptrdiff_t>(g.piece, last - first - 1)];
        out[i].count = share && rule.restart ? static_cast<int>(letter->groups.size()) : ranks.count;
    }
    return out;
}

std::vector<Turn> glyph_turns(const TextMesh& mesh, std::u32string_view text, AnimUnit unit, AnimOrder order, std::uint32_t seed, const PieceRule& rule,
                              bool share = false) {
    if (rule.on && mesh.pieces && letter_unit(unit)) return piece_turns(mesh, order, seed, rule, share);
    int count = 0;
    const std::vector<int> units = mesh_units(mesh, text, unit, count);
    const std::vector<int> ranks = anim_unit_ranks(count, order, seed);
    const Vec3 whole_center = bounds_center(mesh.letters_bounds);
    std::vector<Turn> out(mesh.glyphs.size());
    for (std::size_t i = 0; i < out.size(); ++i) {
        // 「全体」は文字列を 1 つの塊として動かす: 回転・拡大の中心は文字列 (縁取りを除く) の中心
        out[i].center = unit == AnimUnit::Whole ? whole_center : letter_center(mesh.glyphs[i]);
        out[i].count = count;
        if (units[i] >= 0) out[i].rank = ranks[static_cast<std::size_t>(units[i])];  // 空白など単位に入らない文字は動かさない
    }
    return out;
}

// 文字ごとの変形 (mesh.glyphs と同じ並び)
std::vector<GlyphPose> glyph_poses(const TextMesh& mesh, std::u32string_view text, const TextAnimParams& params,
                                   float progress) {
    std::vector<GlyphPose> poses;
    poses.reserve(mesh.glyphs.size());
    for (const Turn& t : glyph_turns(mesh, text, params.unit, params.order, params.seed, params.pieces)) {
        poses.push_back(make_glyph_pose(params.transform, t.rank < 0 ? 0.0f : anim_unit_weight(t.rank, t.count, progress, params), t.center));
    }
    return poses;
}

// 文字 1 つ分を out の後ろに足して、足した所だけ動かす (一時的な配列を使わない)
void append_posed(TriangleList& out, const ExtrudedGlyph& g, const GlyphPose& pose) {
    const std::size_t first = out.size();
    append_triangles(g, out);  // 頂点を共有する文字 (高さの画像で彫った形) は広げる
    apply_glyph_pose_range(out.data() + first, out.data() + out.size(), pose);
}

void append_rest(TriangleList& out, const ExtrudedGlyph& g) { append_triangles(g, out); }

std::size_t total_vertices(const TextMesh& mesh) {
    std::size_t total = 0;
    for (const auto& g : mesh.glyphs) total += triangle_count(g) * 3;
    for (const auto& g : mesh.borders) total += triangle_count(g) * 3;
    return total;
}

Vec3 posed_point(const GlyphPose& pose, Vec3 p) {
    if (pose.identity) return p;
    return pose.linear * (p - pose.anchor) + pose.anchor + pose.offset;
}

}  // namespace

std::vector<GlyphPose> text_glyph_poses(const TextMesh& mesh, std::u32string_view text, const TextAnimParams& params,
                                        float progress) {
    return glyph_poses(mesh, text, params, progress);
}

namespace {
// ranked_glyph_poses の中身。transform_of_rank(rank, 順番の数)
std::vector<GlyphPose> ranked_poses(const std::vector<Turn>& turns, const std::function<AnimTransform(int, int)>& transform_of_rank) {
    // 同じ順番の文字は同じ変形なので、順番ごとに 1 回だけ求める
    struct Known {
        int count = 0;
        AnimTransform transform;
    };
    std::vector<Known> by_rank;
    std::vector<GlyphPose> poses;
    poses.reserve(turns.size());
    for (const Turn& t : turns) {
        if (t.rank < 0 || !transform_of_rank) {
            GlyphPose rest;
            rest.anchor = t.center;
            poses.push_back(rest);
            continue;
        }
        const auto r = static_cast<std::size_t>(t.rank);
        if (r >= by_rank.size()) by_rank.resize(r + 1);
        if (by_rank[r].count != t.count) by_rank[r] = {t.count, transform_of_rank(t.rank, t.count)};
        poses.push_back(make_glyph_pose(by_rank[r].transform, 1.0f, t.center));
    }
    return poses;
}
}  // namespace

std::vector<GlyphPose> ranked_glyph_poses(const TextMesh& mesh, std::u32string_view text, AnimUnit unit, AnimOrder order,
                                          std::uint32_t seed, const std::function<AnimTransform(int)>& transform_of_rank,
                                          const PieceRule& pieces) {
    const std::vector<Turn> turns = glyph_turns(mesh, text, unit, order, seed, pieces);
    if (!transform_of_rank) return ranked_poses(turns, {});
    return ranked_poses(turns, [&](int rank, int) { return transform_of_rank(rank); });
}

AnimTransform weighted_transform(const AnimTransform& tr, float weight) {
    AnimTransform out;
    out.pivot = tr.pivot;
    if (!std::isfinite(weight) || weight == 0.0f) return out;
    out.position = tr.position * weight;
    out.rotation_deg = tr.rotation_deg * weight;
    out.scale = {1.0f + (finite_or(tr.scale.x, 1.0f) - 1.0f) * weight, 1.0f + (finite_or(tr.scale.y, 1.0f) - 1.0f) * weight,
                 1.0f + (finite_or(tr.scale.z, 1.0f) - 1.0f) * weight};
    out.opacity = 1.0f + (finite_or(tr.opacity, 1.0f) - 1.0f) * weight;
    return out;
}

namespace {
// 範囲の両端 (offset 込み、小さい順)
void range_ends(const RangeSelector& r, float& s, float& e) {
    const float off = finite_or(r.offset, 0.0f);
    s = finite_or(r.start, 0.0f) + off;
    e = finite_or(r.end, 1.0f) + off;
    if (s > e) std::swap(s, e);
}
bool transform_is_rest(const AnimTransform& t) {
    return t.position.x == 0.0f && t.position.y == 0.0f && t.position.z == 0.0f && t.rotation_deg.x == 0.0f &&
           t.rotation_deg.y == 0.0f && t.rotation_deg.z == 0.0f && t.scale.x == 1.0f && t.scale.y == 1.0f &&
           t.scale.z == 1.0f && t.opacity >= 1.0f;
}
}  // namespace

float range_unit_weight(int rank, int count, const RangeSelector& range) {
    if (count <= 0 || rank < 0 || rank >= count) return 0.0f;
    float s = 0.0f, e = 1.0f;
    range_ends(range, s, e);
    const float n = static_cast<float>(count);
    const float a = static_cast<float>(rank) / n;
    const float b = static_cast<float>(rank + 1) / n;
    const float c = (a + b) * 0.5f;  // 単位の真ん中
    const float width = e - s;
    switch (range.shape) {
        case RangeShape::Square: {
            const float overlap = std::min(b, e) - std::max(a, s);
            return std::clamp(overlap * n, 0.0f, 1.0f);
        }
        case RangeShape::RampUp:
        case RangeShape::RampDown: {
            float w = 0.0f;
            if (c >= e) {
                w = 1.0f;
            } else if (c > s) {
                w = (c - s) / width;
            }
            return range.shape == RangeShape::RampUp ? w : 1.0f - w;
        }
        case RangeShape::Triangle:
        case RangeShape::Round:
        case RangeShape::Smooth: {
            if (width <= 0.0f || c <= s || c >= e) return 0.0f;
            const float x = (c - s) / width * 2.0f - 1.0f;  // -1〜1
            if (range.shape == RangeShape::Triangle) return 1.0f - std::abs(x);
            if (range.shape == RangeShape::Round) return std::sqrt(std::max(1.0f - x * x, 0.0f));
            return 0.5f + 0.5f * std::cos(x * 3.14159265358979f);
        }
    }
    return 0.0f;
}

bool range_at_rest(const RangeSelector& range) {
    if (transform_is_rest(range.transform)) return true;
    float s = 0.0f, e = 1.0f;
    range_ends(range, s, e);
    switch (range.shape) {
        case RangeShape::RampUp: return s >= 1.0f;     // 全部の単位が始まりより前
        case RangeShape::RampDown: return e <= 0.0f;   // 全部の単位が終わりより後ろ
        default: return e <= 0.0f || s >= 1.0f || e <= s;
    }
}

std::vector<GlyphPose> range_glyph_poses(const TextMesh& mesh, std::u32string_view text, const RangeSelector& range) {
    return ranked_poses(glyph_turns(mesh, text, range.unit, range.order, range.seed, range.pieces, true), [&](int rank, int count) {
        return weighted_transform(range.transform, range_unit_weight(rank, count, range));
    });
}

std::vector<GlyphPose> delay_glyph_poses(const TextMesh& mesh, std::u32string_view text, const DelayAnimParams& params,
                                         double time, const std::function<AnimTransform(double)>& transform_at) {
    if (!transform_at) return ranked_glyph_poses(mesh, text, params.unit, params.order, params.seed, {}, params.pieces);
    const double delay = std::isfinite(params.delay) ? static_cast<double>(params.delay) : 0.0;
    return ranked_glyph_poses(mesh, text, params.unit, params.order, params.seed,
                              [&](int rank) { return transform_at(time - static_cast<double>(rank) * delay); }, params.pieces);
}

bool arc_at_rest(const ArcParams& params) {
    return !std::isfinite(params.bend_deg) || std::abs(params.bend_deg) < 1e-3f;
}

std::vector<GlyphPose> arc_glyph_poses(const TextMesh& mesh, const ArcParams& params) {
    std::vector<GlyphPose> poses(mesh.glyphs.size());
    for (std::size_t i = 0; i < poses.size(); ++i) poses[i].anchor = letter_center(mesh.glyphs[i]);
    if (arc_at_rest(params) || poses.empty()) return poses;
    const Bounds& lb = mesh.letters_bounds;
    const Vec3 pivot{finite_or(params.pivot.x, 0.0f), finite_or(params.pivot.y, 0.0f), finite_or(params.pivot.z, 0.0f)};
    const Vec3 c0 = bounds_center(lb) + pivot;
    const float width = std::max(lb.max.x - lb.min.x, 1.0f);
    const float bend = degrees_to_radians(std::clamp(params.bend_deg, -3600.0f, 3600.0f));
    const float radius = width / bend;  // 負なら逆向き (d の反対側) に曲がる
    const float shift = degrees_to_radians(finite_or(params.rotate_deg, 0.0f));
    // 曲げる向き d (X に垂直) と、回す軸 n = X × d
    const float phi = degrees_to_radians(finite_or(params.direction_deg, 0.0f));
    const Vec3 x{1.0f, 0.0f, 0.0f};
    const Vec3 d{0.0f, std::sin(phi), std::cos(phi)};
    const Vec3 n{0.0f, -d.z, d.y};  // X × d
    const Vec3 center = c0 + d * radius;  // 円の中心
    for (std::size_t i = 0; i < poses.size(); ++i) {
        const Vec3 c = letter_center(mesh.glyphs[i]);  // 文字分解でも、並べるのは文字ごと
        const Vec3 v = c - c0;
        const float s = v.x;
        const float rd = v.y * d.y + v.z * d.z;  // d の向きのずれ (内側の行ほど半径が小さい)
        const float rn = v.y * n.y + v.z * n.z;
        const float theta = s / radius + shift;
        const float st = std::sin(theta), ct = std::cos(theta);
        const Vec3 pos = center + (x * st - d * ct) * (radius - rd) + n * rn;
        GlyphPose& p = poses[i];
        p.identity = false;
        p.anchor = c;
        p.offset = pos - c;
        if (params.align) {
            // n を軸に theta 回す (X が弧の向き X cosθ + d sinθ になる)
            Mat3 r;
            const float k = 1.0f - ct;
            const float nn[3] = {n.x, n.y, n.z};
            for (int a = 0; a < 3; ++a) {
                for (int b = 0; b < 3; ++b) {
                    r.m[a][b] = (a == b ? ct : 0.0f) + k * nn[a] * nn[b];
                }
            }
            // sinθ [n]×
            r.m[0][1] += -st * n.z;
            r.m[0][2] += st * n.y;
            r.m[1][0] += st * n.z;
            r.m[1][2] += -st * n.x;
            r.m[2][0] += -st * n.y;
            r.m[2][1] += st * n.x;
            p.linear = r;
            p.normal = r;
        }
    }
    return poses;
}

GlyphPose compose_glyph_pose(const GlyphPose& first, const GlyphPose& then) {
    if (then.identity) return first;
    if (first.identity) {
        GlyphPose out = then;
        return out;
    }
    // then(first(v)) = B (A (v - c1) + c1 + o1 - c2) + c2 + o2
    GlyphPose out;
    out.linear = then.linear * first.linear;
    out.normal = then.normal * first.normal;
    out.anchor = first.anchor;
    out.offset = then.linear * (first.anchor + first.offset - then.anchor) + then.anchor + then.offset - first.anchor;
    out.opacity = first.opacity * then.opacity;
    out.identity = false;
    return out;
}

TriangleList animate_text_mesh(const TextMesh& mesh, std::u32string_view text, const TextAnimParams& params,
                               float progress, std::vector<float>* opacities) {
    const std::vector<GlyphPose> poses = glyph_poses(mesh, text, params, progress);
    TriangleList out;
    out.reserve(total_vertices(mesh));
    if (opacities) opacities->assign(mesh.glyphs.size(), 1.0f);
    for (std::size_t i = 0; i < mesh.glyphs.size(); ++i) {
        if (opacities) (*opacities)[i] = poses[i].opacity;
        append_posed(out, mesh.glyphs[i], poses[i]);
    }
    for (const auto& g : mesh.borders) {
        if (params.unit == AnimUnit::Whole && borders_follow(mesh, poses)) {
            append_posed(out, g, poses.front());
        } else {
            append_rest(out, g);
        }
    }
    return out;
}

AnimatedTextMesh animate_text_mesh_layered(const TextMesh& mesh, std::u32string_view text, const TextAnimParams& params,
                                           float progress) {
    const std::vector<GlyphPose> poses = glyph_poses(mesh, text, params, progress);
    return pose_text_mesh_layered(mesh, poses, params.unit == AnimUnit::Whole);
}

AnimatedTextMesh pose_text_mesh_layered(const TextMesh& mesh, const std::vector<GlyphPose>& poses, bool whole_unit) {
    AnimatedTextMesh out;
    if (poses.size() != mesh.glyphs.size()) {
        out.triangles = concat_triangles(mesh);
        out.opaque_count = out.triangles.size();
        return out;
    }
    out.triangles.reserve(total_vertices(mesh));
    // 先に並べて (コピー)、動かすのは文字ごとに複数のスレッドで行う (毎フレーム全頂点を回るため)
    struct Posed {
        std::size_t first, last, glyph;
    };
    std::vector<Posed> posed;
    posed.reserve(mesh.glyphs.size());
    const auto append = [&](std::size_t i) {
        const std::size_t first = out.triangles.size();
        append_rest(out.triangles, mesh.glyphs[i]);
        if (!poses[i].identity) posed.push_back({first, out.triangles.size(), i});
    };
    // 動かす範囲を一定の頂点数ごとに区切って複数のスレッドで (文字が 1〜2 個でも全部のスレッドを使うため)
    const auto apply_posed = [&](const std::vector<Posed>& ranges) {
        constexpr std::size_t kChunk = 16384;
        std::vector<Posed> chunks;
        for (const Posed& p : ranges) {
            for (std::size_t f = p.first; f < p.last; f += kChunk) chunks.push_back({f, std::min(f + kChunk, p.last), p.glyph});
        }
        MeshVertex* data = out.triangles.data();
        parallel_for(chunks.size(), [&](std::size_t k) {
            const Posed& c = chunks[k];
            apply_glyph_pose_range(data + c.first, data + c.last, poses[c.glyph]);
        });
    };
    const bool whole = whole_unit && borders_follow(mesh, poses);
    const auto append_borders = [&] {
        for (const auto& g : mesh.borders) {
            const std::size_t first = out.triangles.size();
            append_rest(out.triangles, g);
            if (whole) posed.push_back({first, out.triangles.size(), 0});
        }
    };
    if (whole && poses.front().opacity < 1.0f - kOpacityEpsilon) {
        // 「全体」が半透明: 文字と縁取りをまとめて 1 つの半透明の範囲にする (透け方を文字列全体で 1 枚に)
        out.opaque_count = 0;
        if (poses.front().opacity > kOpacityEpsilon) {
            TranslucentGlyph tg;
            tg.first = 0;
            for (std::size_t i = 0; i < mesh.glyphs.size(); ++i) append(i);
            append_borders();
            tg.count = out.triangles.size();
            tg.opacity = poses.front().opacity;
            tg.center = posed_point(poses.front(), bounds_center(mesh.letters_bounds));
            if (tg.count > 0) out.translucent.push_back(tg);
        }
        apply_posed(posed);
        return out;
    }
    // 1. 不透明な文字と、つながった縁取り
    for (std::size_t i = 0; i < mesh.glyphs.size(); ++i) {
        if (poses[i].opacity >= 1.0f - kOpacityEpsilon) append(i);
    }
    append_borders();
    out.opaque_count = out.triangles.size();
    // 2. 半透明の文字 (文字ごとの範囲)
    for (std::size_t i = 0; i < mesh.glyphs.size(); ++i) {
        const GlyphPose& pose = poses[i];
        if (pose.opacity >= 1.0f - kOpacityEpsilon || pose.opacity <= kOpacityEpsilon) continue;
        TranslucentGlyph tg;
        tg.first = out.triangles.size();
        append(i);
        tg.count = out.triangles.size() - tg.first;
        if (tg.count == 0) continue;
        tg.opacity = pose.opacity;
        tg.center = posed_point(pose, mesh.glyphs[i].center);
        out.translucent.push_back(tg);
    }
    apply_posed(posed);
    return out;
}


namespace {
std::uint32_t wiggle_hash(std::uint32_t seed, std::uint32_t index, std::uint32_t channel, std::int64_t cell) {
    std::uint64_t h = 0x9E3779B97F4A7C15ull ^ (static_cast<std::uint64_t>(seed) * 0xBF58476D1CE4E5B9ull);
    const auto mix = [&](std::uint64_t v) {
        h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        h ^= h >> 31;
        h *= 0x94D049BB133111EBull;
        h ^= h >> 29;
    };
    mix(index);
    mix(channel);
    mix(static_cast<std::uint64_t>(cell));
    return static_cast<std::uint32_t>(h >> 32);
}
float wiggle_cell_value(std::uint32_t seed, std::uint32_t index, std::uint32_t channel, std::int64_t cell) {
    return static_cast<float>(wiggle_hash(seed, index, channel, cell)) / 4294967295.0f * 2.0f - 1.0f;
}
}  // namespace

float wiggle_noise(std::uint32_t seed, std::uint32_t index, std::uint32_t channel, double t) {
    if (!std::isfinite(t)) t = 0.0;
    const double fl = std::floor(t);
    const auto cell = static_cast<std::int64_t>(fl);
    const double f = t - fl;
    const double u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);  // 5 次のつなぎ (端で速さも 0)
    const float a = wiggle_cell_value(seed, index, channel, cell);
    const float b = wiggle_cell_value(seed, index, channel, cell + 1);
    return a + (b - a) * static_cast<float>(u);
}

}  // namespace text3d
