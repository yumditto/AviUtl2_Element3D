// 文字分解 (M2-84、docs/m3-text.md の「PR 7」): 右の設定の「文字分解」と、視点の色分けの線・パーツの選択・まとめる・分ける。
// 分け方・線の場所の計算は core (text_pieces.hpp・piece_lines.hpp)。ここは画面と、選んでいるパーツだけ
#include <algorithm>
#include <map>

#include "common.hpp"
#include "editor_internal.hpp"
#include "scene3d/kerning.hpp"
#include "scene3d/piece_lines.hpp"
#include "text3d/rich_text.hpp"

namespace scene3d::plugin::editor {

namespace {

// 選んでいるパーツと、視点の線の作り置き。このセッションの間だけ (シーンデータに入れない。選んでも「元に戻す」に積まない)
struct Picks {
    std::string owner;  // 文字のオブジェクトの id
    std::string text;   // 選んだときの文字列
    std::vector<PieceRef> refs;
    int section_frame = -1;  // 右の設定に「文字分解」の中身を出した、最後のフレーム
    std::string section_owner;
    // 線 (形か表が変わったときだけ作る)
    std::weak_ptr<const BuiltShape> shape;
    std::shared_ptr<const text3d::PieceTable> table;
    std::vector<PieceOutline> outlines;
    std::map<std::string, std::vector<int>> stale;  // 手直しが使えなくなっている文字 (知らせたもの)
};
Picks g_picks;

std::string plain_text(const Object& shown) { return kerning_text(display_text(shown.text.string)); }

// 選んでいるパーツを、今の文字・今の分け方に合わせる
void sync_pieces(const Object& shown, const text3d::PieceTable& table) {
    Picks& p = g_picks;
    std::string text = plain_text(shown);
    if (p.owner != shown.id || p.text != text) {
        p.refs.clear();
        p.owner = shown.id;
        p.text = std::move(text);
    }
    std::erase_if(p.refs, [&](const PieceRef& r) {
        const text3d::LetterPieces* l = r.letter >= 0 ? table.find(static_cast<std::size_t>(r.letter)) : nullptr;
        return !l || r.piece < 0 || static_cast<std::size_t>(r.piece) >= l->groups.size();
    });
}

// 右の設定で「文字分解」を開いている文字。無ければ null
const Object* piece_owner() {
    if (g_picks.section_frame < ImGui::GetFrameCount() - 1) return nullptr;
    const Object* o = letter_owner();
    return o && o->id == g_picks.section_owner && o->pieces.enabled && !o->solo_hidden ? o : nullptr;
}

std::vector<ScreenPiece> pieces_on_screen(const Object& owner, ImVec2 size) {
    Picks& p = g_picks;
    const std::shared_ptr<const BuiltShape> shape = g.worker ? g.worker->shape(owner.id) : nullptr;
    const std::shared_ptr<const text3d::PieceTable> table = piece_table_of(owner);
    if (!shape || !shape->mesh || !table) return {};
    if (p.shape.lock() != shape || p.table != table) {
        p.shape = shape;
        p.table = table;
        p.outlines = piece_outlines(*shape->mesh, *table);
    }
    return screen_pieces(g.shown, owner, *shape->mesh, shape->text, p.outlines, view_camera(size), size.x, size.y, worker_shape);
}

// 選んでいるパーツをまとめる / 分ける。終わった後も、できたパーツを選んでおく
void edit_picked(Object& slot, const Object& shown, const text3d::PieceTable& table, bool join) {
    std::vector<std::pair<int, std::size_t>> from;  // 選んでいるパーツの、元のパーツ
    for (const PieceRef& r : g_picks.refs) {
        const text3d::LetterPieces* l = table.find(static_cast<std::size_t>(r.letter));
        for (std::size_t i = 0; l && i < l->group_of.size(); ++i) {
            if (l->group_of[i] == r.piece) from.emplace_back(r.letter, i);
        }
    }
    const std::u32string now = display_text(shown.text.string);
    if (!(join ? join_pieces(slot.pieces, table, g_picks.refs, now) : break_pieces(slot.pieces, table, g_picks.refs, now))) return;
    Object after = shown;
    after.pieces = slot.pieces;
    g_picks.refs.clear();
    if (const auto made = piece_table_of(after)) {
        for (const auto& [letter, piece] : from) {
            const text3d::LetterPieces* l = made->find(static_cast<std::size_t>(letter));
            if (!l || piece >= l->group_of.size()) continue;
            const PieceRef r{letter, l->group_of[piece]};
            if (std::find(g_picks.refs.begin(), g_picks.refs.end(), r) == g_picks.refs.end()) g_picks.refs.push_back(r);
        }
    }
    track(true);
}

// 変えた項目を、ほかに選んでいる文字にも入れる (文字の項目と同じ。M2-82)。手直しは文字ごとなので入れない
void spread_to_picked(const Object& from, const TextPieces& before) {
    if (g.picked.size() < 2) return;
    const TextPieces& now = from.pieces;
    for (const std::string& id : picked_ids()) {
        Object* o = eval_object(id);
        if (!o || o == &from || o->type != ObjectType::Text || is_locked(g.eval, *o)) continue;
        TextPieces& p = o->pieces;
        if (now.enabled != before.enabled) p.enabled = now.enabled;
        if (now.order != before.order) p.order = now.order;
        if (now.restart != before.restart) p.restart = now.restart;
        if (now.letter_pivot != before.letter_pivot) p.letter_pivot = now.letter_pivot;
        if (now.letter_borders != before.letter_borders) p.letter_borders = now.letter_borders;
        if (now.merge != before.merge) p.merge = now.merge;
    }
}

// 2 つから選ぶ項目 (false = 1 つ目)
void choice_row(const char* label, const char* help, bool* value, const char* first, const char* second) {
    const char* const names[] = {first, second};
    int v = *value ? 1 : 0;
    if (combo_enum(label, help, &v, names, 2)) *value = v == 1;
}

// この文字の文字アニメに、パーツごとに動かすものがあるか
bool moves_pieces(const Object& shown) {
    if (shown.effects.anim.enabled && text3d::letter_unit(shown.effects.anim.params.unit)) return true;
    return std::any_of(g.eval.text_animators.begin(), g.eval.text_animators.end(), [&](const TextAnimator& a) {
        return a.object == shown.id && a.enabled && a.kind != TextAnimKind::Arc && !a.by_letter && text3d::letter_unit(a.unit);
    });
}

void draw_piece_rows(Object& slot, const Object& shown) {
    const char* const problem = text_pieces_problem(g.shown, shown);
    const std::shared_ptr<const text3d::PieceTable> table = slot.pieces.enabled && !problem ? piece_table_of(shown) : nullptr;
    ui::begin_disabled(problem != nullptr);
    ui::prop_row("文字分解", problem ? problem
                                     : "「い」は 2 つ、「三」は 3 つのように、つながっていない部分 (パーツ) ごとに、文字アニメで動かします。"
                                       "文字は 1 つのオブジェクトのままで、いつでもオフに戻せます");
    if (table) {
        ui::note_inline("%dパーツ", table->total);
        ImGui::SameLine();
    }
    const ui::Edit e = ui::check("##pieces_on", &slot.pieces.enabled);
    track(e);
    ui::end_disabled();
    if (problem) ui::note(problem);
    if (!slot.pieces.enabled || problem) return;
    g_picks.section_frame = ImGui::GetFrameCount();
    g_picks.section_owner = slot.id;
    if (!moves_pieces(shown)) ui::note("「文字アニメ」に動きを足すと、パーツごとに動きます (単位が「文字」のもの)");

    TextPieces& p = slot.pieces;
    static const char* const kOrders[] = {"左から", "上から", "大きい順", "ランダム"};
    combo_enum("パーツの順番", "1 つの文字の中で、どのパーツから動かすか。文字どうしの順番は、文字アニメの「順番」で決めます", &p.order, kOrders,
               text3d::kPieceOrderCount);
    choice_row("数え方", "文字列を通して: 全部のパーツを続けて数え、1 つずつ遅らせます。1文字ごとに始めから: 全部の文字が同時に動き始め、中のパーツだけがずれます", &p.restart,
               "文字列を通して", "1文字ごとに始めから");
    choice_row("中心", "回転と拡大の中心。パーツの中心: その場で回ります。文字の中心: 文字の形を保ったまま、広がったり集まったりします", &p.letter_pivot, "パーツの中心",
               "文字の中心");
    num_key("近いパーツ", "すき間がこれ以下のパーツを 1 つにまとめます (文字の大きさに対する割合)。0% でまとめません", &p.merge,
            ui::Num{0.1f, 0.0f, kMaxPieceMerge, "%.1f", "%"}.use(0.0f, 20.0f), 0.0f, slot.id + ".pieces.merge");
    if (!slot.borders.empty() || !shown.borders.empty()) {
        choice_row("縁取り", "パーツごと: 縁取りもパーツと一緒に動きます。文字ごと: 1 つの縁取りのまま、最初に動くパーツと一緒に出ます (退場では最後)", &p.letter_borders, "パーツごと",
                   "文字ごと");
    }
    if (!table) return;

    // 手で直す
    sync_pieces(shown, *table);
    const std::vector<PieceRef>& refs = g_picks.refs;
    if (refs.empty()) ui::note("視点でパーツを Shift+クリックして選ぶと、まとめる・分けるで直せます");
    else ui::note((std::to_string(refs.size()) + "パーツを選択中").c_str());
    const bool join = can_join(*table, refs), apart = can_break(*table, refs);
    ui::begin_disabled(!join);
    if (ui::button("まとめる", unless(join, "同じ文字のパーツを 2 つ以上選ぶと使えます", "選んだパーツを、文字ごとに 1 つにまとめます"))) edit_picked(slot, shown, *table, true);
    ui::end_disabled();
    ui::same_line_button("分ける");
    ui::begin_disabled(!apart);
    if (ui::button("分ける", unless(apart, "まとめたパーツを選ぶと使えます", "選んだパーツを、つながっていない部分ごとに戻します"))) edit_picked(slot, shown, *table, false);
    ui::end_disabled();
    ui::same_line_button("自動に戻す");
    ui::begin_disabled(p.letters.empty());
    if (ui::button("自動に戻す", unless(!p.letters.empty(), "まとめる・分けるで直した文字はありません", "まとめる・分けるで直した文字を、全部、自動の分け方に戻します"))) {
        p.letters.clear();
        p.text.clear();
        g_picks.refs.clear();
        track(true);
    }
    ui::end_disabled();
    for (const int i : stale_piece_letters(p, *table, display_text(shown.text.string))) {
        ui::warn((letter_label(plain_text(shown), i) + "は、フォントを替えてパーツの数が変わったので、自動の分け方に戻しています").c_str());
    }
}

}  // namespace

// 右の設定の「文字分解」の見出し。slot: 値を持つオブジェクト (g.eval)
void draw_text_pieces(Object& slot) {
    const Object* shown = find_object(g.shown, slot.id);
    if (!shown) return;
    std::string summary;
    if (slot.pieces.enabled && !text_pieces_problem(g.shown, *shown)) {
        if (const auto table = piece_table_of(*shown)) summary = count_summary(static_cast<std::size_t>(table->total), "パーツ");
    }
    if (!ui::section("文字分解", false, summary)) return;
    const TextPieces before = slot.pieces;
    draw_piece_rows(slot, *shown);
    spread_to_picked(slot, before);
}

// 視点の Shift+クリックが、文字ではなくパーツを選ぶか (右の設定で「文字分解」を開いている間)
bool picking_pieces() { return piece_owner() != nullptr; }

// Shift+クリック: 線の中のパーツを選ぶ・外す。文字の上でも線の中でもなければ false
bool toggle_piece_at(float x, float y, ImVec2 size) {
    const Object* owner = piece_owner();
    if (!owner) return false;
    const std::optional<PieceRef> hit = pick_piece(pieces_on_screen(*owner, size), {x, y});
    if (!hit) {
        // 側面や縁取りの上: 何も変えない (選んでいる文字が外れないように)
        const std::shared_ptr<const BuiltShape> shape = g.worker ? g.worker->shape(owner->id) : nullptr;
        return shape && shape->mesh && pick_letter(g.shown, *owner, *shape->mesh, view_camera(size), size.x, size.y, x, y, worker_shape) >= 0;
    }
    if (g_picks.table) sync_pieces(*owner, *g_picks.table);
    std::vector<PieceRef>& refs = g_picks.refs;
    if (const auto it = std::find(refs.begin(), refs.end(), *hit); it != refs.end()) refs.erase(it);
    else refs.push_back(*hit);
    return true;
}

// 選んでいたパーツを外す。選んでいたら true
bool clear_picked_pieces() {
    const bool had = picking_pieces() && !g_picks.refs.empty();
    g_picks.refs.clear();
    return had;
}

// 視点の色分けの線 (「文字分解」の設定を開いている間だけ。絵には出ない)。となりのパーツと違う色になるように、番号の順に回す
void draw_piece_lines(ImDrawList* dl, ImVec2 pos, ImVec2 size) {
    const Object* owner = piece_owner();
    if (!owner) return;
    constexpr ImU32 kColors[] = {ui::color::kind_solid_icon, ui::color::kind_light_icon, ui::color::kind_camera_icon, ui::color::kind_boolean_icon};
    std::vector<ImVec2> line;
    const auto draw = [&](const ScreenPiece& s, ImU32 col, float width) {
        for (const std::vector<text3d::Vec2>& c : s.contours) {
            line.clear();
            for (const text3d::Vec2 p : c) line.emplace_back(pos.x + p.x, pos.y + p.y);
            dl->AddPolyline(line.data(), static_cast<int>(line.size()), col, ImDrawFlags_Closed, width);
        }
    };
    const std::vector<ScreenPiece> pieces = pieces_on_screen(*owner, size);
    const auto picked = [](const ScreenPiece& s) { return std::find(g_picks.refs.begin(), g_picks.refs.end(), s.ref) != g_picks.refs.end(); };
    const float thin = ui::px(ui::kLineBold), bold = ui::px(ui::kLineBold * 2.0f);
    for (const ScreenPiece& s : pieces) draw(s, ui::color::bg, (picked(s) ? bold : thin) + ui::px(ui::kLine) * 2.0f);  // 明るい文字の上でも見えるように
    for (const ScreenPiece& s : pieces) {
        if (!picked(s)) draw(s, kColors[static_cast<std::size_t>(s.number) % std::size(kColors)], thin);
    }
    for (const ScreenPiece& s : pieces) {
        if (picked(s)) draw(s, ui::color::accent, bold);
    }
}

// まとめる・分けるで直した文字のパーツの数が、フォントを替えて変わった: 自動の分け方に戻っていることを知らせる (1 回だけ)
void watch_piece_edits() {
    std::map<std::string, std::vector<int>> stale;
    for (const Object& o : g.shown.objects) {
        if (o.type != ObjectType::Text || !o.pieces.enabled || o.pieces.letters.empty()) continue;
        const auto table = piece_table_of(o);
        if (!table) continue;
        std::vector<int> letters = stale_piece_letters(o.pieces, *table, display_text(o.text.string));
        if (letters.empty()) continue;
        if (const auto known = g_picks.stale.find(o.id); known == g_picks.stale.end() || known->second != letters) {
            notify(from_utf8(std::string(object_label(o)) + ": " + letter_label(plain_text(o), letters.front()) + (letters.size() > 1 ? "など " + std::to_string(letters.size()) + " 文字" : "") +
                             "のパーツの数が変わったので、自動の分け方に戻しました"));
        }
        stale.emplace(o.id, std::move(letters));
    }
    g_picks.stale = std::move(stale);
}

}  // namespace scene3d::plugin::editor
