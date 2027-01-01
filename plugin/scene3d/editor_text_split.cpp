// 3Dテキストを分ける操作 (M2-83): 右クリックの「1文字ずつに分解」「パーツずつに分解」「輪郭をパスに変換」と、分けた文字の「元の文字列」の設定。
// 計算は core (text_split.hpp)。ここはメニュー・知らせ・フォントの用意だけ
#include <algorithm>

#include "common.hpp"
#include "editor_internal.hpp"
#include "scene3d/text_split.hpp"

namespace scene3d::plugin::editor {

namespace {

constexpr std::size_t kOpenLetters = 12;  // これより多く分けたグループは、一覧で閉じておく (長い題字で一覧が埋まらないように)

// 知らせの文。全部できたときは、変わったこと (止めたキー・外した効果) だけ
std::string split_message(const std::vector<TextSplitResult>& results) {
    std::string failed;
    std::vector<std::string> lost;
    bool stopped = false;
    for (const TextSplitResult& r : results) {
        if (!r.ok && failed.empty()) failed = r.error;
        stopped = stopped || r.stopped_keys;
        for (const std::string& name : r.lost) {
            if (std::find(lost.begin(), lost.end(), name) == lost.end()) lost.push_back(name);
        }
    }
    std::string out = failed;
    const auto add = [&](const std::string& s) { out += (out.empty() ? "" : "。") + s; };
    if (stopped) add("大きさ・字間・行間・文字列のキーは、今の時間の値で止めました");
    if (!lost.empty()) {
        std::string names;
        for (const std::string& n : lost) names += (names.empty() ? "" : "・") + n;
        add("押し出しに無い効果を外しました (" + names + ")");
    }
    return out;
}

// 分けた文字列は、同じ id のままグループ (1 つにまとめるなら押し出し) になるので、選択はそのまま
void split_texts_later(std::vector<std::string> ids, TextSplit kind) {
    later([ids = std::move(ids), kind] {
        remember_scene_fonts();
        if (!g.glyphs) return;
        std::vector<TextSplitResult> results;
        bool changed = false;
        for (const std::string& id : ids) {
            results.push_back(split_text(g.scene, id, kind, g.time, host_controls(), *g.glyphs));
            const TextSplitResult& r = results.back();
            changed = changed || r.ok;
            if (r.parts.size() > kOpenLetters) {
                g.collapsed.insert(id);
                g.collapsed.insert(r.groups.begin(), r.groups.end());
            }
        }
        if (const std::string text = split_message(results); text.empty()) clear_notice(Notice::Other);
        else notify(from_utf8(text));
        if (changed) structure_changed();
    });
}

void split_command(const char* label, const char* help, const std::vector<std::string>& texts, TextSplit kind) {
    // 1 つでも使えるなら押せる。どれも使えなければ、その理由を出す
    const char* why = texts.empty() ? "ロック中は変更できません" : nullptr;
    for (const std::string& id : texts) {
        const Object* o = find_object(g.eval, id);
        why = o ? text_split_problem(g.eval, *o, kind) : nullptr;
        if (!why) break;
    }
    if (ui::command(label, nullptr, why ? why : help, !why)) split_texts_later(texts, kind);
}

}  // namespace

// 右クリックのメニューの項目。文字を選んでいるときだけ出す
void text_split_menu() {
    const auto is_text = [](const std::string& id) {
        const Object* o = find_object(g.eval, id);
        return o && o->type == ObjectType::Text;
    };
    const std::vector<std::string> picked = picked_ids();
    if (std::none_of(picked.begin(), picked.end(), is_text)) return;
    std::vector<std::string> texts = picked_unlocked();
    std::erase_if(texts, [&](const std::string& id) { return !is_text(id); });
    split_command("1文字ずつに分解", "1文字ごとの3Dテキストに分け、グループにまとめます (場所は変わりません。縁取りは文字ごとになります)", texts, TextSplit::Letters);
    split_command("パーツずつに分解", "つながっていない部分 (パーツ) ごとの押し出しに分け、文字ごとのグループにまとめます。文字のまま動かすだけなら、右の設定の「文字分解」を使ってください",
                  texts, TextSplit::Pieces);
    if (ui::begin_submenu("輪郭をパスに変換")) {
        split_command("1つのパス", "全部の文字を 1 つの押し出しにします。輪郭はパスの窓で変えられます", texts, TextSplit::OnePath);
        split_command("1文字ずつ", "1文字ごとの押し出しに分け、グループにまとめます。輪郭はパスの窓で変えられます", texts, TextSplit::LetterPaths);
        ui::end_submenu();
    }
}

// 右の設定: 文字列から分けた文字・パスだけに出す
void draw_text_part_section(Object& o) {
    if (!o.part || !ui::section("元の文字列")) return;
    bool whole = !o.part_own;
    if (check("合わせる",
              "グラデーション・シャイン・画像の範囲と、文字アニメの順番を、分ける前の文字列に合わせます。オフなら、この形だけで決めます", &whole)) {
        o.part_own = !whole;
    }
}

// 変形のカード: 範囲が元の文字列のものなら、それを知らせて、この形の範囲に戻せるようにする
void deform_range_row(Deformer& d) {
    if (!d.widened()) return;
    ui::prop_row("範囲", "分ける前の文字列の範囲で変形しています (分けても形が変わらないように)。押すと、この形だけの範囲で変形します");
    if (ui::button("この形に合わせる")) {
        d.range_lo = d.range_hi = {};
        track(true);
    }
}

}  // namespace scene3d::plugin::editor
