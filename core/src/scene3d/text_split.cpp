#include "scene3d/text_split.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>
#include <utility>

#include "scene3d/animation.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/kerning.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/path_union.hpp"
#include "scene3d/scene_text.hpp"
#include "scene3d/text_anim_edit.hpp"
#include "scene3d/text_look.hpp"
#include "scene3d/text_pieces.hpp"
#include "text3d/border.hpp"
#include "text3d/rich_text.hpp"
#include "text3d/tessellate.hpp"

namespace scene3d {

namespace {

using text3d::Bounds;
using text3d::Vec2;

bool is_blank(char32_t c) { return c <= 0x20 || c == 0x7F || c == 0xA0 || c == 0x3000; }

bool starts(std::string_view s, std::string_view head) { return s.substr(0, head.size()) == head; }

// 続けて作る id (make_unique_id は 1 つごとにシーン全部を調べるので、数百個には重い)
class IdMaker {
public:
    explicit IdMaker(Scene& scene) : scene_(scene) {
        for (const Material& m : scene.materials) used_.insert(m.id);
        for (const Object& o : scene.objects) used_.insert(o.id);
        for (const Control& c : scene.controls) used_.insert(c.id);
        for (const TextAnimator& a : scene.text_animators) used_.insert(a.id);
    }
    std::string next(std::string_view prefix) {
        for (std::uint32_t n = std::max<std::uint32_t>(scene_.next_id, 1u);; ++n) {
            std::string id = std::string(prefix) + std::to_string(n);
            if (!used_.insert(id).second) continue;
            scene_.next_id = n + 1;
            return id;
        }
    }

private:
    Scene& scene_;
    std::set<std::string> used_;
};

// 分ける 1 文字
struct Letter {
    char32_t c = 0;
    std::size_t text_index = 0;          // 制御文字を除いた文字列での位置
    text3d::RichStyle style;             // 大きさ・フォント・太字・斜体 (どれも決まった値)
    text3d::GlyphSource* source = nullptr;
    Vec2 origin;                         // 元の文字列での、ベースラインの左端
    float z = 0.0f;                      // 奥行きのずれ (制御文字 <p>)
    Bounds box;                          // 元の文字列の座標
    text3d::TextPart part;               // 元の文字列での場所
};

struct Letters {
    std::vector<Letter> list;
    Bounds whole;  // 全部の文字 (縁取りを除く)
    TextGlyphs glyphs;
};

// shown (その時間の値) の文字を並べて、形のある文字を拾う。ベベル・縁取りは、場所と範囲に関係ないので作らない
Letters find_letters(const Object& shown, GlyphSourceFactory& fonts) {
    Letters out;
    Object plain = shown;
    plain.text = text_look_of(shown).text;  // 今の番号の文字列
    plain.bevel.sides = text3d::BevelSides::None;
    plain.borders.clear();
    plain.effects = {};
    plain.part.reset();
    const TextShapeRequest request = make_text_shape_request(plain, ShapeQuality::Final);
    out.glyphs = open_text_glyphs(request, fonts);
    if (!out.glyphs.main) return out;
    const text3d::TextMeshStyles* styles = out.glyphs.styled ? &out.glyphs.styles : nullptr;
    const text3d::TextMesh mesh = text3d::build_text_mesh(request.text, *out.glyphs.main, request.params, nullptr, styles);
    out.whole = mesh.bounds;
    std::vector<std::size_t> at;
    for (const text3d::ExtrudedGlyph& g : mesh.glyphs) at.push_back(g.text_index);
    const auto units = [&](text3d::AnimUnit unit) {
        int count = 0;
        const std::vector<int> index = text3d::assign_anim_units(request.text, at, unit, count);
        std::vector<text3d::UnitPlace> places;
        for (const int i : index) places.push_back(i >= 0 ? text3d::UnitPlace{i, count} : text3d::UnitPlace{});
        return places;
    };
    const std::vector<text3d::UnitPlace> letter = units(text3d::AnimUnit::Characters), word = units(text3d::AnimUnit::Words),
                                         line = units(text3d::AnimUnit::Lines);
    std::size_t placed = 0;
    for (std::size_t k = 0; k < mesh.glyphs.size(); ++k) {
        const std::size_t i = at[k];
        while (placed < mesh.layout.glyphs.size() && mesh.layout.glyphs[placed].text_index != i) ++placed;  // どちらも文字列の順
        if (placed >= mesh.layout.glyphs.size()) break;
        Letter l;
        l.c = request.text[i];
        l.text_index = i;
        l.style = {request.size, request.font, false, false};
        l.source = out.glyphs.main.get();
        if (const std::size_t s = i < request.style_of.size() ? request.style_of[i] : 0u; styles && s > 0 && s < styles->sources.size() && styles->sources[s]) {
            l.style = request.styles[s];
            l.source = styles->sources[s];
        }
        l.origin = mesh.layout.glyphs[placed].origin;
        if (i < request.offsets.size()) l.z = request.offsets[i].z;
        const text3d::ExtrudedGlyph& g = mesh.glyphs[k];
        l.box = text3d::compute_bounds(g.caps.empty() ? g.walls : g.caps);
        if (!g.walls.empty()) {
            const Bounds w = text3d::compute_bounds(g.walls);
            l.box.min = {std::min(l.box.min.x, w.min.x), std::min(l.box.min.y, w.min.y), std::min(l.box.min.z, w.min.z)};
            l.box.max = {std::max(l.box.max.x, w.max.x), std::max(l.box.max.y, w.max.y), std::max(l.box.max.z, w.max.z)};
        }
        // 前に分けた文字を、もう一度分けるときは、前の元の文字列での場所を受け継ぐ
        Bounds whole = out.whole;
        l.part = {{}, {}, letter[k], word[k], line[k]};
        if (const text3d::TextPart* from = whole_part(shown)) {
            whole = text3d::grown(whole, from->lo, from->hi);
            if (from->letter.count > 0) l.part = {{}, {}, from->letter, from->word, from->line};
        }
        l.part.lo = whole.min - l.box.min;
        l.part.hi = whole.max - l.box.max;
        out.list.push_back(std::move(l));
    }
    return out;
}

// 文字 1 つだけを並べたときの、ベースラインの左端
Vec2 alone_origin(const Letter& l) {
    const char32_t c = l.c;
    const text3d::TextLayout layout =
        text3d::layout_text(std::u32string_view(&c, 1), l.source->metrics(), {}, [&](char32_t at) { return l.source->glyph(at).advance; });
    return layout.glyphs.empty() ? Vec2{} : layout.glyphs.front().origin;
}

//---------------------------------------------------------------------
//	輪郭 → パス
//---------------------------------------------------------------------
// 0.01 px に丸める (シーンデータの長さのため。見える差は無い)
float tidy(float v) { return std::isfinite(v) ? std::round(v * 100.0f) / 100.0f + 0.0f : 0.0f; }
Vec2 tidy(Vec2 v) { return {tidy(v.x), tidy(v.y)}; }

void add_outline(const Letter& l, ProfilePath& path) {
    for (const text3d::BezierContour& c : l.source->curves(l.c)) {
        PathContour& out = path.emplace_back();
        for (const text3d::BezierPoint& b : c) {
            PathPoint p{b.p + l.origin, b.in, b.out, false};
            const float in = text3d::length(b.in), away = text3d::length(b.out);
            // ハンドルが一直線に並ぶ点は、なめらかな点 (片方を動かすと、もう片方もついてくる)
            p.smooth = in > 0.0f && away > 0.0f && text3d::dot(b.in, b.out) < 0.0f && std::abs(text3d::cross(b.in, b.out)) <= 0.01f * in * away;
            out.points.push_back(p);
        }
    }
}

ProfilePath finish_path(const ProfilePath& path) {
    ProfilePath out = merge_path_overlaps(path);
    for (PathContour& c : out) {
        for (PathPoint& p : c.points) {
            p.p = tidy(p.p);
            p.in = tidy(p.in);
            p.out = tidy(p.out);
        }
    }
    return out;
}

// 1 文字のパスを、つながっていない部分 (パーツ) ごとに分ける (M2-84)。番号は分け方の表 table のまとめた後の番号。
// パスは偶奇で塗るので、囲まれている数が偶数の輪郭が外側、奇数の輪郭がその穴
std::vector<ProfilePath> split_path(const ProfilePath& path, const text3d::LetterPieces& table, Vec2 origin, float size) {
    std::vector<ProfilePath> out(table.groups.size());
    const std::size_t n = path.size();
    std::vector<text3d::Piece> flat(n);
    std::vector<Vec2> spot(n);  // 輪郭のすぐ内側の点
    for (std::size_t i = 0; i < n; ++i) {
        text3d::Contour c = flatten_path_contour(path[i], 0.1f);
        float area = 0.0f, best = -1.0f;
        Vec2 a{}, b{};
        for (std::size_t k = 0; k < c.size(); ++k) {
            const Vec2 p = c[k], q = c[(k + 1) % c.size()];
            area += text3d::cross(p, q);
            if (const float len = text3d::length(q - p); len > best) best = len, a = p, b = q;
        }
        if (best > 0.0f) {
            const Vec2 normal = Vec2{a.y - b.y, b.x - a.x} * ((area > 0.0f ? 1.0f : -1.0f) * std::min(0.05f, best * 0.1f) / best);
            spot[i] = (a + b) * 0.5f + normal;
        }
        flat[i].area = std::abs(area);
        flat[i].contours.push_back(std::move(c));
        flat[i].lo = {-1e30f, -1e30f};
        flat[i].hi = {1e30f, 1e30f};
    }
    std::vector<std::size_t> outer(n);
    std::vector<int> depth(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        outer[i] = i;
        for (std::size_t k = 0; k < n; ++k) {
            if (k == i || !text3d::inside(flat[k], spot[i])) continue;
            ++depth[i];
            if (outer[i] == i || flat[k].area < flat[outer[i]].area) outer[i] = k;  // すぐ外の輪郭
        }
    }
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 p = (spot[depth[i] % 2 == 0 ? i : outer[i]] - origin) * (1.0f / size);
        const int piece = text3d::piece_at(table.glyph->pieces, p);
        if (piece >= 0) out[static_cast<std::size_t>(table.group_of[static_cast<std::size_t>(piece)])].push_back(path[i]);
    }
    return out;
}

// 縁取りの外形 (パーツどうしの重なりを調べるため)
std::vector<text3d::BorderLayerParams> border_outlines(const Object& o) {
    std::vector<text3d::BorderLayerParams> out;
    for (const Border& b : o.borders) {
        text3d::BorderLayerParams& l = out.emplace_back();
        l.width = std::isfinite(b.width) ? std::max(b.width, 0.0f) : 0.0f;
        l.join = o.border_join;
    }
    return out;
}

// 文字分解の設定のうち、文字列 text の index 番目の文字 (letter) の分
TextPieces letter_pieces(const TextPieces& from, int index, std::u32string_view letter, std::u32string_view text) {
    TextPieces out = from;
    remap_pieces(out, text);
    std::erase_if(out.letters, [&](const LetterGroups& l) { return l.index != index; });
    for (LetterGroups& l : out.letters) l.index = 0;
    out.text = out.letters.empty() ? std::string() : kerning_text(letter);
    return out;
}

bool path_fits(const ProfilePath& path) {
    return path.size() <= static_cast<std::size_t>(kMaxPathContours) &&
           std::none_of(path.begin(), path.end(), [](const PathContour& c) { return c.points.size() > static_cast<std::size_t>(kMaxPathPoints); });
}

//---------------------------------------------------------------------
//	キーの行き先
//---------------------------------------------------------------------
enum class Goes {
    Stay,   // 元のオブジェクトのまま (位置・散布など)
    Each,   // 分けた文字 (1 つにまとめるなら押し出し) へ
    Stop,   // その時間の値で止める
    Lose,   // 見た目ごと無くなる (押し出しに無い値)
};
struct Plan {
    Goes goes = Goes::Stay;
    std::string name;       // 行き先での値の名前 (Each)
    bool to_depth = false;  // 文字の奥行き → 押し出しの大きさの 3 つめ
};

Plan plan_of(std::string_view name, TextSplit kind, const std::set<std::string, std::less<>>& group_deforms) {
    if (name == "position" || name == "rotation" || name == "scale" || name == "pivot") return {};
    if (starts(name, "deform.")) {
        const std::string_view rest = name.substr(7);
        return group_deforms.contains(rest.substr(0, rest.find('.'))) ? Plan{} : Plan{Goes::Each, std::string(name)};
    }
    const bool paths = kind != TextSplit::Letters;
    if (name == "text.depth") return paths ? Plan{Goes::Each, "extrude.size", true} : Plan{Goes::Each, std::string(name)};
    if (starts(name, "text.") || starts(name, "kern.")) return {Goes::Stop, {}};
    if (starts(name, "bevel.")) return {Goes::Each, std::string(name)};
    if (starts(name, "borders.") || starts(name, "look.")) {
        if (!paths || (starts(name, "borders.") && name.ends_with(".width"))) return {Goes::Each, std::string(name)};
        return {Goes::Lose, {}};
    }
    return {Goes::Stop, {}};
}

//---------------------------------------------------------------------
//	パスの見た目
//---------------------------------------------------------------------
// 文字の質感 (割り当てたものか、見た目のプリセット) を、押し出しの枠に入れる。プリセットの分は一覧の質感を作る
class PathLook {
public:
    PathLook(Scene& scene, const Object& shown, IdMaker& ids) : scene_(scene), ids_(ids), look_(text_look_of(shown)), name_(shown.name) {
        const auto assigned = [&](const std::string& id) {
            return !id.empty() && !is_reserved_material(id) && find_material(scene, id) != nullptr;
        };
        const FaceMaterialIds& from = shown.materials;
        const bool front = assigned(from.front);
        if (front) faces_.front = from.front;
        else if (look_.face_material != kUnassignedLook || look_.roughness_scale != 1.0f) faces_.front = make(kSlotFront);
        if (assigned(from.bevel)) faces_.bevel = from.bevel;
        if (assigned(from.side)) faces_.side = from.side;
        else if (!front && look_.side_material != look_.face_material) faces_.side = make(kSlotSide);
        if (assigned(from.back)) faces_.back = from.back;
        for (std::size_t i = 0; i < shown.borders.size(); ++i) {
            const Border& b = shown.borders[i];
            std::string& id = borders_.emplace_back();
            if (assigned(b.material)) id = b.material;
            else if (i < look_.borders.size() && !look_.borders[i].same_as_text) id = make(kSlotBorder + static_cast<int>(i));
        }
    }
    void put(Object& o) const {
        o.materials = faces_;
        for (std::size_t i = 0; i < o.borders.size(); ++i) {
            o.borders[i].material = i < borders_.size() ? borders_[i] : std::string();
            o.borders[i].style = {};
            o.borders[i].steps = {};
        }
        o.style = {};
    }

private:
    std::string make(int slot) {
        std::optional<Material> m = text_look_material(look_, slot);
        if (!m) return {};
        m->id = ids_.next("m");
        constexpr std::string_view kFrom = "3Dテキスト ";  // text_look_material の名前の前半
        m->name = name_ + " " + (starts(m->name, kFrom) ? m->name.substr(kFrom.size()) : m->name);
        scene_.materials.push_back(std::move(*m));
        return scene_.materials.back().id;
    }

    Scene& scene_;
    IdMaker& ids_;
    TextLook look_;
    std::string name_;
    FaceMaterialIds faces_;
    std::vector<std::string> borders_;
};

// 押し出しに無い効果のうち、使っていたもの
std::vector<std::string> lost_effects(const Scene& scene, const Object& shown, const std::vector<Letter>& letters, TextSplit kind, bool keys) {
    std::vector<std::string> out;
    const TextStyle& s = shown.style;
    const auto add = [&](bool used, const char* name) {
        if (used) out.emplace_back(name);
    };
    add(s.gradient.enabled, "グラデーション");
    add(s.glow.strength > 0.0f, "文字の発光");
    add(s.shine.strength > 0.0f, "シャイン");
    bool pattern = false, border_gradient = false, splits = false;
    for (std::size_t i = 0; i < static_cast<std::size_t>(std::clamp(s.pattern_count, 0, text3d::kMaxSurfacePatterns)); ++i) {
        pattern = pattern || s.patterns[i].type != text3d::PatternType::None;
    }
    for (const Border& b : shown.borders) {
        border_gradient = border_gradient || b.style.gradient;
        splits = splits || b.style.splits > 0;
    }
    add(pattern, "模様");
    add(border_gradient, "縁取りのグラデーション");
    add(splits, "厚みの分割");
    add(s.anim.enabled || std::any_of(scene.text_animators.begin(), scene.text_animators.end(), [&](const TextAnimator& a) { return a.object == shown.id; }),
        "文字アニメ");
    if (kind == TextSplit::OnePath) {
        add(std::any_of(letters.begin(), letters.end(), [](const Letter& l) { return l.z != 0.0f; }), "文字ごとの奥行きのずれ");
    }
    add(keys, "見た目のキー");
    return out;
}

}  // namespace

const char* text_split_problem(const Scene& shown, const Object& text, TextSplit kind) {
    if (text.id == kTextObjectId) return "ダイアログの文字は変換できません。3Dテキストを追加して、そちらで使ってください";
    if (!is_scene_text(text)) return "3Dテキストだけで使えます";
    const std::u32string letters = display_text(text_string(text.text, text.text.string_index));
    const auto count = std::count_if(letters.begin(), letters.end(), [](char32_t c) { return !is_blank(c); });
    if (count == 0) return "文字がありません";
    if (kind == TextSplit::OnePath) return nullptr;
    if (count == 1 && kind != TextSplit::Pieces) return "1文字だけなので分けられません";
    if (count > kMaxSplitLetters) return "文字が多すぎます (500 文字まで)";
    if (is_combined_text(shown, text)) return "くり抜き・合体に使っている文字は分けられません";
    return nullptr;
}

TextSplitResult split_text(Scene& scene, std::string_view id_view, TextSplit kind, double time, std::span<const float> controls,
                           GlyphSourceFactory& fonts) {
    TextSplitResult result;
    const std::string id(id_view);
    const auto failed = [&](const char* why) {
        result.error = why;
        return result;
    };
    const auto at = std::find_if(scene.objects.begin(), scene.objects.end(), [&](const Object& o) { return o.id == id; });
    if (at == scene.objects.end()) return failed("オブジェクトがありません");
    const Scene now = evaluate(scene, time, controls);
    Object shown = *find_object(now, id);
    if (const char* problem = text_split_problem(now, shown, kind)) return failed(problem);
    const Letters found = find_letters(shown, fonts);
    if (!found.glyphs.main) return failed("フォントを開けません");
    const std::vector<Letter>& letters = found.list;
    if (letters.empty()) return failed("形のある文字がありません");
    if (kind != TextSplit::OnePath && kind != TextSplit::Pieces && letters.size() < 2) return failed("1文字だけなので分けられません");
    const bool split = kind != TextSplit::OnePath;

    // 文字分解 (M2-84) の分け方。「1文字ずつに分解」では、動きの順番を受け継ぐため
    std::shared_ptr<const text3d::PieceTable> pieces;
    if (kind == TextSplit::Pieces || (kind == TextSplit::Letters && shown.pieces.enabled)) {
        Object by = shown;
        by.text = text_look_of(shown).text;
        if (!by.pieces.enabled) by.pieces = {};  // オフの間の、まとめ方は使わない
        pieces = PieceCache().get(by, fonts);
        if (!pieces && kind == TextSplit::Pieces) return failed("形のある文字がありません");
    }
    if (kind == TextSplit::Pieces) {
        if (pieces->total < 2) return failed("パーツが 1 つだけなので分けられません");
        if (pieces->total > kMaxSplitLetters) return failed("パーツが多すぎます (500 個まで)");
    }

    // 新しいオブジェクトの元。文字 letter の、全部かパーツ 1 つ
    struct Part {
        std::size_t letter = 0;
        int piece = -1;     // まとめた後の番号。-1 = 文字全部
        Bounds box;         // 元の文字列の座標
        int border_step = 0;
        std::size_t path = 0;
    };
    std::vector<Part> parts;

    // パスは、シーンを変える前に作る (上限を超えたら、何もしないで知らせる)
    std::vector<ProfilePath> paths;
    if (kind == TextSplit::OnePath) {
        ProfilePath all;
        for (const Letter& l : letters) add_outline(l, all);
        paths.push_back(finish_path(all));
    } else {
        for (std::size_t k = 0; k < letters.size(); ++k) {
            const Letter& l = letters[k];
            parts.push_back({k, -1, l.box, 0, paths.size()});
            if (kind == TextSplit::Letters) continue;
            ProfilePath one;
            add_outline(l, one);
            paths.push_back(finish_path(one));
            const text3d::LetterPieces* table = kind == TextSplit::Pieces ? pieces->find(l.text_index) : nullptr;
            if (!table || table->groups.size() < 2) continue;  // 1 つだけの文字は、文字のまま
            one = std::move(paths.back());
            paths.pop_back();
            parts.pop_back();
            std::vector<ProfilePath> split_up = split_path(one, *table, l.origin, l.style.size);
            std::erase_if(split_up, [](const ProfilePath& p) { return p.empty(); });
            // 隣のパーツの縁取りは重なるので、重なる相手どうしの奥行きをずらす (文字分解と同じ段)
            std::vector<std::vector<text3d::Contour>> flat;
            for (const ProfilePath& p : split_up) flat.push_back(text3d::tessellate(flatten_profile_path(p, 0.1f)).boundaries);
            std::vector<int> steps(flat.size(), 0);
            if (!shown.borders.empty()) steps = text3d::piece_border_steps(flat, border_outlines(shown));
            for (std::size_t i = 0; i < split_up.size(); ++i) {
                Part part{k, static_cast<int>(i), l.box, text3d::piece_border_step(steps[i], l.part.letter.index % 2 == 1), paths.size()};
                part.box.min.x = part.box.min.y = 1e30f;
                part.box.max.x = part.box.max.y = -1e30f;
                for (const text3d::Contour& c : flat[i]) {
                    for (const Vec2 p : c) {
                        part.box.min = {std::min(part.box.min.x, p.x), std::min(part.box.min.y, p.y), part.box.min.z};
                        part.box.max = {std::max(part.box.max.x, p.x), std::max(part.box.max.y, p.y), part.box.max.z};
                    }
                }
                parts.push_back(part);
                paths.push_back(std::move(split_up[i]));
            }
        }
    }
    for (const ProfilePath& p : paths) {
        if (!path_fits(p)) {
            return failed(kind == TextSplit::OnePath ? "輪郭が多すぎて 1 つのパスにできません。「1文字ずつ」を使ってください" : "輪郭が多すぎてパスにできません");
        }
    }

    shown.in_range = true;
    shown.text.strings.clear();
    shown.text.string_index = 0.0f;
    IdMaker ids(scene);
    const std::size_t index = static_cast<std::size_t>(at - scene.objects.begin());
    const Object original = scene.objects[index];

    // 変形のうち、散布とその後ろは、グループに残す (写しは文字列ごと並べるもの。文字ごとに散らすと、並びが変わる)
    std::set<std::string, std::less<>> group_deforms;
    std::vector<Deformer> group_steps;
    if (const Deformer* step = split ? scatter_step(shown) : nullptr) {
        const auto first = static_cast<std::size_t>(step - shown.deforms.data());
        group_steps.assign(shown.deforms.begin() + static_cast<std::ptrdiff_t>(first), shown.deforms.end());
        shown.deforms.resize(first);
        // 後ろの変形の範囲: 文字では「散らす範囲 + 形の大きさ」、グループでは「散らす範囲」だけ。同じ範囲になるように広げておく
        Object sized = shown;
        sized.part.reset();
        sized.deforms.clear();
        ShapeBuilder builder;
        const std::shared_ptr<const BuiltShape> shape = builder.get(sized, ShapeQuality::Final, fonts);
        const Bounds b = shape && shape->mesh ? shape->mesh->bounds : found.whole;
        const Vec3 half = (b.max - b.min) * 0.5f;
        const bool surface = group_steps.front().scatter.on_surface();
        for (Deformer& d : group_steps) {
            group_deforms.insert(d.id);
            if (!d.deforms()) continue;
            d.range_lo = d.range_lo + (surface ? -half : b.min - shown.transform.pivot);
            d.range_hi = d.range_hi + (surface ? half : b.max - shown.transform.pivot);
        }
    }

    // 分けた文字に共通の部分
    Object base = shown;
    base.parent = id;
    base.visible = true;
    base.locked = false;
    base.boolean_op = BooleanOp::Subtract;
    base.time_out = shown.style.anim.enabled && kind == TextSplit::Letters ? shown.time_out : -1.0f;  // 終わりはグループが決める。始めは、シャインの時間のために残す
    base.part_own = false;
    bool look_keys = false;
    for (const Track& t : scene.animation) {
        if (!starts(t.target, id + ".")) continue;
        const Goes goes = plan_of(std::string_view(t.target).substr(id.size() + 1), kind, group_deforms).goes;
        result.stopped_keys = result.stopped_keys || goes == Goes::Stop;
        look_keys = look_keys || goes == Goes::Lose;
    }
    if (kind != TextSplit::Letters) {
        result.lost = lost_effects(scene, shown, letters, kind, look_keys);
        const PathLook look(scene, shown, ids);
        base.type = ObjectType::Extrude;
        base.extrude = default_extrude(ProfileKind::Path);
        base.extrude.size.z = shown.text.depth;
        look.put(base);
        base.text = {};
        base.kerning = {};
    } else {
        base.kerning = {};
        base.text.letter_spacing = 0.0f;
        base.text.line_spacing = 0.0f;
    }

    // 新しいオブジェクト。位置とピボットは、字 (パーツ) の中心に置く。同じ値なので、形は動かない (回転と拡大は、その中心で)
    std::vector<Object> made;
    std::vector<std::pair<std::size_t, Object>> letter_groups;  // パーツに分けた文字のグループ。入れる場所 (made の番号) の順
    for (std::size_t n = 0; n < parts.size(); ++n) {
        const Part& p = parts[n];
        const Letter& l = letters[p.letter];
        const std::string name = text3d::utf32_to_utf8(std::u32string_view(&l.c, 1));
        if (p.piece == 0 && letters.size() > 1) {  // 文字が 1 つだけなら、元の文字のグループがその役をする
            Object group;
            group.id = ids.next("o");
            group.name = name;
            group.type = ObjectType::Empty;
            group.parent = id;
            group.transform.position = group.transform.pivot = (l.box.min + l.box.max) * 0.5f;
            letter_groups.emplace_back(made.size(), std::move(group));
        }
        Object o = base;
        o.id = ids.next("o");
        o.name = p.piece < 0 ? name : name + " " + std::to_string(p.piece + 1);
        if (p.piece >= 0 && letters.size() > 1) o.parent = letter_groups.back().second.id;
        o.transform = {};
        o.transform.position = o.transform.pivot = (p.box.min + p.box.max) * 0.5f;
        o.part = l.part;
        o.part->lo = l.part.lo + l.box.min - p.box.min;
        o.part->hi = l.part.hi + l.box.max - p.box.max;
        o.part->border_step = p.border_step;
        o.pieces = {};
        if (kind == TextSplit::Letters) {
            o.text.string = (l.style.bold || l.style.italic ? std::string("<s,,") + (l.style.bold ? "B" : "") + (l.style.italic ? "I" : "") + ">" : std::string()) + o.name;
            o.text.font = l.style.font;
            o.text.size = l.style.size;
            const Vec2 alone = alone_origin(l);
            o.text.offset = {l.origin.x - alone.x, l.origin.y - alone.y, l.z};
            o.pieces = letter_pieces(shown.pieces, static_cast<int>(l.text_index), std::u32string_view(&l.c, 1), display_text(shown.text.string));
            if (pieces) {
                // もう一度分けるときは、前の元の文字列での番号を受け継ぐ
                if (const text3d::TextPart* from = whole_part(shown); from && from->pieces.count > 0) o.part->pieces = from->pieces;
                else if (const text3d::LetterPieces* at_table = pieces->find(l.text_index)) {
                    o.part->pieces = text3d::piece_place(*pieces, static_cast<std::size_t>(at_table - pieces->letters.data()));
                }
            }
        } else {
            o.extrude.path = std::move(paths[p.path]);
            o.transform.pivot.z -= l.z;  // 押し出しは奥行きのずれを持てないので、位置でずらす
        }
        for (Deformer& d : o.deforms) {
            if (!d.deforms()) continue;
            d.range_lo = found.whole.min + d.range_lo - p.box.min;
            d.range_hi = found.whole.max + d.range_hi - p.box.max;
        }
        result.parts.push_back(o.id);
        made.push_back(std::move(o));
    }

    // キーとコントロールの結び付けを、新しい行き先へ写す
    const std::string head = id + ".";
    const auto retarget = [&](const auto& list, const auto& put) {
        for (const auto& from : list) {
            if (!starts(from.target, head)) continue;
            const Plan plan = plan_of(std::string_view(from.target).substr(head.size()), kind, group_deforms);
            if (plan.goes != Goes::Each) continue;
            for (std::size_t k = 0; k < (split ? made.size() : 1); ++k) {
                auto copy = from;
                copy.target = (split ? made[k].id : id) + "." + plan.name;
                put(copy, plan);
            }
        }
    };
    const auto moved_away = [&](const std::string& target) {
        return starts(target, head) && plan_of(std::string_view(target).substr(head.size()), kind, group_deforms).goes != Goes::Stay;
    };
    const Vec3 size = base.extrude.size;
    std::vector<Track> tracks;
    retarget(scene.animation, [&](Track& t, const Plan& plan) {
        if (plan.to_depth) {
            for (Key& key : t.keys) key.v = {size.x, size.y, key.v.empty() ? size.z : key.v.front()};
        }
        tracks.push_back(std::move(t));
    });
    std::erase_if(scene.animation, [&](const Track& t) { return moved_away(t.target); });
    for (Control& c : scene.controls) {
        std::vector<ControlBinding> bindings;
        retarget(c.bindings, [&](ControlBinding& b, const Plan& plan) {
            if (plan.to_depth) b.index = 2;
            bindings.push_back(std::move(b));
        });
        std::erase_if(c.bindings, [&](const ControlBinding& b) { return moved_away(b.target); });
        c.bindings.insert(c.bindings.end(), bindings.begin(), bindings.end());
    }

    // 文字アニメも文字ごとに写す (順番は part が覚えている)
    if (kind == TextSplit::Letters) {
        const std::vector<TextAnimator> all = scene.text_animators;
        for (const TextAnimator& a : all) {
            if (a.object != id) continue;
            for (const Object& o : made) {
                TextAnimator copy = a;
                copy.id = ids.next("textanim");
                copy.object = o.id;
                for (const Track& t : scene.animation) {
                    if (!starts(t.target, a.id + ".")) continue;
                    tracks.push_back(t);
                    tracks.back().target = copy.id + t.target.substr(a.id.size());
                }
                for (Control& c : scene.controls) {
                    for (std::size_t i = 0, n = c.bindings.size(); i < n; ++i) {
                        if (!starts(c.bindings[i].target, a.id + ".")) continue;
                        ControlBinding b = c.bindings[i];
                        b.target = copy.id + b.target.substr(a.id.size());
                        c.bindings.push_back(std::move(b));
                    }
                }
                scene.text_animators.push_back(std::move(copy));
            }
        }
    }
    remove_text_animators_of(scene, id);
    scene.animation.insert(scene.animation.end(), std::make_move_iterator(tracks.begin()), std::make_move_iterator(tracks.end()));

    // 元のオブジェクトを置きかえる
    if (split) {
        Object group;
        group.id = id;
        group.name = original.name;
        group.type = ObjectType::Empty;
        group.parent = original.parent;
        group.visible = original.visible;
        group.locked = original.locked;
        group.transform = original.transform;
        group.time_in = original.time_in;
        group.time_out = original.time_out;
        group.deforms = std::move(group_steps);
        scene.objects[index] = std::move(group);
        for (auto it = letter_groups.rbegin(); it != letter_groups.rend(); ++it) {  // 後ろから入れると、前の番号がずれない
            result.groups.push_back(it->second.id);
            made.insert(made.begin() + static_cast<std::ptrdiff_t>(it->first), std::move(it->second));
        }
        scene.objects.insert(scene.objects.begin() + static_cast<std::ptrdiff_t>(index) + 1, std::make_move_iterator(made.begin()),
                             std::make_move_iterator(made.end()));
    } else {
        base.parent = original.parent;
        base.visible = original.visible;
        base.locked = original.locked;
        base.transform = original.transform;
        base.time_out = original.time_out;
        base.boolean_op = original.boolean_op;
        base.part_own = original.part_own;
        base.extrude.path = std::move(paths.front());
        scene.objects[index] = std::move(base);
    }
    result.ok = true;
    return result;
}

}  // namespace scene3d
