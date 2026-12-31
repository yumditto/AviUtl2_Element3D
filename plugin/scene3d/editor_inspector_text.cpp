// 右の設定: 3Dテキスト (ダイアログの文字の項目・カーニング) (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <cwchar>

#include "common.hpp"
#include "scene3d/kerning.hpp"
#include "scene3d/object_edit.hpp"

namespace scene3d::plugin::editor {

namespace {

//---------------------------------------------------------------------
//	ダイアログの文字の項目 (文字アニメ以外。値はダイアログのもの)
//---------------------------------------------------------------------
// 項目の説明 (名前ごと。前置き「縁取り1::」などを除いた名前)
const char* item_help(const std::string& label) {
    static const std::unordered_map<std::string, const char*> helps = {
        {"テキスト", "表示する文字。<s> などの制御文字も使えます"},
        {"フォント", "文字の書体。一覧の上の欄で絞り込めます"},
        {"サイズ", "文字の大きさ"},
        {"字間", "文字と文字の間を広げる・詰める量"},
        {"行間", "行と行の間を広げる・詰める量"},
        {"揃え", "複数行のときの行の揃え方"},
        {"奥行き", "文字の厚み"},
        {"ベベルの形", "文字の角の削り方"},
        {"ベベルの向き", "ベベルを前面だけに付けるか、前後に付けるか (前後なら縁取りのベベルも背面に付きます)"},
        {"ベベルの幅", "角を削る幅 (文字の内側への量)"},
        {"ベベルの深さ", "角を削る深さ (奥行きの方向の量)"},
        {"ベベルの段数", "ベベルの曲面の細かさ。0 で形と大きさから自動で決めます"},
        {"ベベルのくびれ", "ベベルが内側へ曲がる角 (「3」「8」の真ん中など) の形"},
        {"ベベルの精度", "ベベルの形を作る細かさ。高いほどきれいで重くなります"},
        {"文字の質感", "文字の面と側面の質感"},
        {"質感の色", "カラーメタルの色"},
        {"粗さの倍率", "質感の粗さに掛ける倍率。大きいほど映り込みがぼやけます"},
        {"グラデーション", "文字に色のグラデーションを付けます"},
        {"グラデの色", "グラデーションの色と位置"},
        {"グラデの角度", "グラデーションの向き。0 で上から下"},
        {"グラデの範囲", "文字列全体に 1 つか、文字ごとに付けるか"},
        {"グラデを当てる所", "グラデーションを付ける面"},
        {"グラデの合わせ方", "質感の色を置き換えるか、掛けるか"},
        {"文字の発光", "文字が光る強さ。100% を超えるとブルームでにじみます"},
        {"発光の色の決め方", "決めた色で光るか、面の色で光るか"},
        {"発光の色", "光る色"},
        {"強さ", "効果の強さ"},
        {"位置", "光の帯の位置。0〜100% で文字の上を通ります"},
        {"流れる時間", "光の帯が通り過ぎる時間。0 なら位置で決めます"},
        {"開始", "光の帯が流れ始める時間"},
        {"間隔", "次に流れるまでの時間。0 なら 1 回だけ"},
        {"角度", "向きの角度"},
        {"幅", "光の帯の幅"},
        {"ぼかし", "光の帯の縁のぼかし"},
        {"色", "色 (カラーメタル・柄のときに使います)"},
        {"当てる所", "効果を付ける面"},
        {"模様の数", "使う模様の数"},
        {"種類", "模様の種類"},
        {"大きさ", "模様の大きさ"},
        {"縁取りの数", "文字の外側に重ねる縁取りの本数"},
        {"縁取りの角", "縁取りの角の形"},
        {"太さ", "縁取りの太さ"},
        {"奥ずらし", "縁取りを内側のものより奥へずらす量"},
        {"厚み", "縁取りの厚み。0 で文字と同じ"},
        {"ベベル", "縁取りの角を削る量。0 でなし"},
        {"質感", "縁取りの質感"},
        {"発光", "縁取りが光る強さ。100% を超えるとブルームでにじみます"},
        {"厚みの分割数", "縁取りの側面を等間隔の溝で分ける数"},
        {"分割の幅", "分割の溝の幅"},
        {"分割の深さ", "分割の溝の深さ。100% で底まで切ります"},
        {"分割の底の質感", "底まで切った溝の底に見える質感"},
        {"分割の底の色", "底の質感に掛ける色"},
        {"分割の底の高さ", "底まで切ったときの底の面の出っ張り。負なら下げます"},
        {"文字のX", "文字の位置 (横)"},
        {"文字のY", "文字の位置 (縦)"},
        {"文字のZ", "文字の位置 (奥行き)"},
        {"X軸回転", "文字の X 軸の回転"},
        {"Y軸回転", "文字の Y 軸の回転"},
        {"Z軸回転", "文字の Z 軸の回転"},
        {"文字の拡大率", "文字の拡大率"},
    };
    const auto it = helps.find(label);
    return it != helps.end() ? it->second : "ダイアログの同じ名前の項目と同じ値です";
}

// 数値の項目の見せ方: よく使う範囲の終わり (始めは 0) と、名前に無い単位。範囲の表に無いものは塗らない (0〜100 % は塗る)
struct TrackLook {
    float usual = 0.0f;
    const char* unit = nullptr;
};
TrackLook track_look(const std::string& label) {
    static const std::unordered_map<std::string, TrackLook> looks = {
        {"サイズ", {500.0f, "px"}},      {"字間", {50.0f, "px"}},         {"行間", {50.0f, "px"}},
        {"奥行き", {200.0f, "px"}},      {"ベベルの幅", {30.0f, "px"}},   {"ベベルの深さ", {30.0f, "px"}},
        {"ベベルの段数", {32.0f, "段"}}, {"粗さの倍率", {200.0f, "%"}},   {"文字の発光", {200.0f}},
        {"強さ", {200.0f}},              {"幅", {200.0f, "px"}},          {"大きさ", {50.0f}},
        {"太さ", {30.0f, "px"}},         {"奥ずらし", {30.0f, "px"}},     {"厚み", {200.0f, "px"}},
        {"ベベル", {30.0f, "px"}},       {"発光", {200.0f}},              {"厚みの分割数", {8.0f, "本"}},
        {"分割の幅", {20.0f, "px"}},     {"分割の底の高さ", {0.0f, "px"}}, {"文字の拡大率", {200.0f}},
        {"文字のX", {0.0f, "px"}},       {"文字のY", {0.0f, "px"}},       {"文字のZ", {0.0f, "px"}},
    };
    const auto it = looks.find(label);
    return it != looks.end() ? it->second : TrackLook{};
}

// ダイアログのグループの見出しの要点
std::string group_summary(const TextItemInfo& in, const TextLook& look) {
    if (in.label == "縁取り") return count_summary(static_cast<std::size_t>(std::max(look.border_count, 0)), "本");
    if (in.label == "模様") return count_summary(static_cast<std::size_t>(std::max(look.pattern_count, 0)), "個");
    if (in.label == "シャイン") return percent_summary(look.shine.strength);
    return {};
}

// 本体のフォントの一覧 (本体のフォントフォルダの分も含む。ダイアログのフォントの一覧と同じ)。初めて使うときに読む
const std::vector<std::string>& host_font_names() {
    static std::vector<std::string> names;
    static bool loaded = false;
    if (loaded) return names;
    loaded = true;
    EDIT_HANDLE* edit = state().edit;
    if (edit && edit->enum_font_name) {
        edit->enum_font_name(&names, [](void* param, LPCWSTR name) {
            if (name && *name) static_cast<std::vector<std::string>*>(param)->push_back(to_utf8(name));
        });
    }
    return names;
}

const char* item_format(double step) {
    if (step >= 1.0) return "%.0f";
    if (step >= 0.1) return "%.1f";
    if (step >= 0.01) return "%.2f";
    return "%.3f";
}

Vec3 code_to_rgb(int code) {
    return {static_cast<float>((code >> 16) & 0xff) / 255.0f, static_cast<float>((code >> 8) & 0xff) / 255.0f,
            static_cast<float>(code & 0xff) / 255.0f};
}
int rgb_to_code(const float rgb[3]) {
    const auto c = [](float v) { return static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return (c(rgb[0]) << 16) | (c(rgb[1]) << 8) | c(rgb[2]);
}

}  // namespace

// エディタで変えた項目の値で、文字の見た目を作り直す (文字アニメ・時間制御のカーブは本体が知らせたまま)
void apply_items_local() {
    TextLook look = text_look_from_values(g.items);
    look.anim = g.look.anim;
    g.look = std::move(look);
    g.request_shapes = true;
    g.view_dirty = true;
}

namespace {

// 3Dテキストの枠 slot に一覧の質感を割り当てているか (M1-10)
bool text_slot_assigned(int slot) {
    Object* o = eval_object(kTextObjectId);
    const std::string* id = o ? material_slot(*o, slot) : nullptr;
    return id && !id->empty();
}

// 一覧の質感を割り当てたので効かなくなったダイアログの質感の項目か (docs/m1-material-design.md 4.20)。
// 割り当てていない面は前面と同じになるので、前面に割り当てれば文字の質感の項目は全部効かない
bool text_item_replaced(const wchar_t* name) {
    if (!g.has_look || !name) return false;
    const bool front = text_slot_assigned(kSlotFront);
    const std::wstring_view n(name);
    if (n == kItemMaterial || n == kItemMaterialColor) return front;
    const int borders = std::clamp(g.look.border_count, 0, text3d::kMaxBorderLayers);
    if (n == kItemRoughnessScale) {
        // 粗さの倍率は縁取りと、溝の底の質感にも掛かる
        bool all = front;
        for (int i = 0; i < borders && all; ++i) {
            const BorderLook& b = g.look.borders[static_cast<std::size_t>(i)];
            all = text_slot_assigned(kSlotBorder + i) && (b.splits <= 0 || b.split_material < 0);
        }
        return all;
    }
    for (int i = 0; i < borders; ++i) {
        const std::wstring prefix = L"縁取り" + std::to_wstring(i + 1) + L"::";
        if (n.rfind(prefix, 0) != 0) continue;
        const std::wstring_view item = n.substr(prefix.size());
        if (!text_slot_assigned(kSlotBorder + i)) return false;
        // 縁取りの色・発光はグラデーションにも使う (グラデーションは割り当てた質感の上にもかかる)
        const bool gradient = i < text3d::kEffectBorderLayers && g.look.borders[static_cast<std::size_t>(i)].gradient;
        return item == L"質感" || (!gradient && (item == L"色" || item == L"発光(%)"));
    }
    return false;
}

// 文字の項目 (text_item_infos の表) の読み書きの相手。項目の並び・見せ方は表から作り、相手だけを替えて使い回す
// (今はダイアログだけ。文字ごとの設定も、これを渡して同じ項目を出す)
struct TextItemTarget {
    TextItemValues& values;                          // 今の値 (項目がここを書き換える)
    const TextLook& look;                            // その値の見た目 (見出しの要点)
    std::function<std::string(std::size_t)> locked;  // 変えられない理由 (変えられるなら空)
    std::function<void(std::size_t)> changed;        // 値を変えた (ドラッグの途中も)
    std::function<void(std::size_t)> finished;       // 変え終わった
    std::function<void()> material_rows;             // 「質感」の見出しの初めに足す行 (無ければ空)
};

// 相手がダイアログのもの。値を変えている間はエディタの中だけで見た目を変え、変え終わったらダイアログへ書く
TextItemTarget dialog_items() {
    TextItemTarget t{g.items, g.look, {}, {}, {}, {}};
    t.locked = [](std::size_t i) -> std::string {
        if (i < g.item_moving.size() && g.item_moving[i]) return "トラックバーに移動が付いているので、ダイアログで変えます";
        if (text_item_replaced(text_item_infos()[i].name)) return "エディタの質感を使用中なので効きません (「質感」の割り当てを解除すると効きます)";
        return {};
    };
    t.changed = [](std::size_t i) {
        g.item_editing = static_cast<int>(i);
        if (text_item_infos()[i].kind != ItemKind::Font) {
            apply_items_local();
            return;
        }
        // 新しいフォントを、形を作る裏のスレッドで使えるように覚えてから形を頼む
        // (本体のフォントフォルダの分もあるので本体から読む。本体を呼ぶのでフレームの外で)
        later([] {
            apply_items_local();
            remember_scene_fonts();
        });
    };
    t.finished = [](std::size_t i) { g.item_pending = static_cast<int>(i); };
    t.material_rows = draw_text_material_rows;
    return t;
}

// 文字の項目 1 つ
void item_row(const TextItemTarget& target, std::size_t i) {
    const TextItemInfo& in = text_item_infos()[i];
    ItemValue& v = target.values.values[i];
    std::string help = item_help(in.label);
    if (in.kind == ItemKind::Track && !in.zero_display.empty()) help += "。0 は「" + in.zero_display + "」";
    const std::string locked = target.locked(i);
    if (!locked.empty()) help += "。" + locked;
    const bool bevel = in.kind == ItemKind::Select && std::wcscmp(in.name, kItemBevelProfile) == 0;  // 絵の格子 (名前の列は無い)
    if (!bevel) ui::prop_row(in.label.c_str(), help.c_str());
    ImGui::PushID(static_cast<int>(i));
    ui::begin_disabled(!locked.empty());
    ui::Edit e;
    switch (in.kind) {
        case ItemKind::Track: {
            float x = static_cast<float>(v.num);
            const float speed = std::clamp(static_cast<float>((in.hi - in.lo) / 2000.0), static_cast<float>(in.step), 1.0f);
            const TrackLook look = track_look(in.label);
            const float lo = static_cast<float>(in.lo), hi = static_cast<float>(in.hi);
            const ui::Num n = ui::Num{speed, lo, hi, item_format(in.step), in.unit.empty() ? look.unit : in.unit.c_str()}.use(
                0.0f, std::min(look.usual, hi));
            e = ui::drag_number("##v", &x, n, static_cast<float>(in.initial.num));
            if (e.changed) v.num = x;
            break;
        }
        case ItemKind::Check: {
            bool b = v.num != 0.0;
            e = ui::check("##v", &b);
            if (e.changed) v.num = b ? 1.0 : 0.0;
            break;
        }
        case ItemKind::Select: {
            int cur = static_cast<int>(std::lround(v.num));
            if (bevel) {
                e = bevel_profile_grid(&cur, help.c_str());
                if (e.changed) v.num = cur;
                break;
            }
            const char* preview = "?";
            for (const SelectChoice& c : in.choices) {
                if (c.value == cur) preview = c.label.c_str();
            }
            if (ui::begin_combo("##v", preview)) {
                for (const SelectChoice& c : in.choices) {
                    if (ui::menu_item(c.label.c_str(), nullptr, c.value == cur) && c.value != cur) {
                        v.num = c.value;
                        e.changed = e.finished = true;
                    }
                }
                ui::end_combo();
            }
            break;
        }
        case ItemKind::Color: {
            const Vec3 c = code_to_rgb(static_cast<int>(std::lround(v.num)));
            const Vec3 r = code_to_rgb(static_cast<int>(std::lround(in.initial.num)));
            float rgb[3] = {c.x, c.y, c.z};
            const float reset[3] = {r.x, r.y, r.z};
            e = ui::color_edit("##v", rgb, reset);
            if (e.changed) v.num = rgb_to_code(rgb);
            break;
        }
        case ItemKind::Font: {
            std::string name = u8(v.str);
            e = ui::search_combo("##v", &name, host_font_names());
            if (e.changed) v.str = from_utf8(name);
            break;
        }
        case ItemKind::Text: {
            std::string text = u8(v.str);
            if (v.str.find(L'\n') != std::wstring::npos) {
                ui::value_text(text.c_str());
                ui::help("複数行の文字はダイアログで変えます");
                break;
            }
            e = ui::text_input("##v", &text);
            if (e.changed) v.str = from_utf8(text);
            break;
        }
        case ItemKind::ColorList: {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%zu 色", v.stops.size());
            ui::value_text(buf);
            ui::help("色と位置はダイアログで変えます");
            break;
        }
        default: break;
    }
    ui::end_disabled();
    ImGui::PopID();
    if (e.changed) target.changed(i);
    if (e.finished) target.finished(i);
}

bool is_place_group(const TextItemInfo& in) { return in.name && std::wcscmp(in.name, L"文字の配置") == 0; }

// 変え終わった項目をダイアログへ書く (色を選ぶ窓・一覧が閉じてから。1 回の変更 = 本体の Undo 1 回)
void flush_item_pending() {
    if (g.item_pending < 0 || ImGui::IsAnyItemActive() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) return;
    const auto i = static_cast<std::size_t>(g.item_pending);
    g.item_pending = -1;
    later([i] {
        g.item_editing = -1;
        // 確定でシーンデータと同じ操作で書く (エディタの元に戻すの履歴にも積む)
        g.pending_items.push_back(i);
        g.pending_commit = true;
    });
}

// 「文字の配置」のグループの項目 (見出しは付けない。「配置」の見出しの中に、親・ピボットと並べる)
void draw_place_items(const TextItemTarget& target) {
    const std::vector<TextItemInfo>& infos = text_item_infos();
    if (target.values.values.size() != infos.size()) return;
    bool in_place = false;
    for (std::size_t i = 0; i < infos.size(); ++i) {
        const TextItemInfo& in = infos[i];
        if (in.kind == ItemKind::Group) {
            in_place = is_place_group(in);
        } else if (in_place && !in.anim && in.name && !text_item_hidden(i, target.values)) {
            item_row(target, i);
        }
    }
}

// ほかの項目を、グループの見出しごとに並べる。tab のタブに置くグループだけ (core の text_group_tab)。
// 前の項目 (テキスト〜揃え) は、ダイアログではグループに入っていないので「文字」にまとめる
void draw_group_items(const TextItemTarget& target, ObjectTab tab) {
    const std::vector<TextItemInfo>& infos = text_item_infos();
    if (target.values.values.size() != infos.size()) return;
    std::optional<bool> open;  // 今の見出しが開いているか。まだ見出しを出していなければ空
    for (std::size_t i = 0; i < infos.size(); ++i) {
        const TextItemInfo& in = infos[i];
        if (in.kind == ItemKind::Group) {
            open = false;
            if (in.anim || in.label.empty() || is_place_group(in) || text_group_tab(in.label) != tab || text_item_hidden(i, target.values)) continue;
            open = ui::section(in.label.c_str(), in.group_open, group_summary(in, target.look));
            if (*open && target.material_rows && in.name && std::wcscmp(in.name, kGroupTextMaterial) == 0) target.material_rows();
            continue;
        }
        if (in.anim || in.name == nullptr || std::wcscmp(in.name, kItemTextEnabled) == 0) continue;
        if (!open) open = tab == ObjectTab::Place && ui::section("文字");
        if (*open && !text_item_hidden(i, target.values)) item_row(target, i);
    }
}

void draw_kerning_section(const Object& shown);  // 下で定義 (文字ごとのカーニング。M2-10)

}  // namespace

// 3Dテキストの、タブ tab の中身
void draw_text_inspector(ObjectTab tab) {
    Object* slot = eval_object(kTextObjectId);
    if (!slot) return;
    const bool locked = is_locked(g.eval, *slot);
    if (locked) ui::note("ロック中 (一覧でロック解除すると変更できます)");
    if (tab == ObjectTab::TextAnim) {
        ui::begin_disabled(locked);
        draw_text_anim_cards(*slot);
        ui::end_disabled();
    } else if (!g.has_look) {
        ui::note("本体のプレビューにこのオブジェクトが一度表示されると、ここに文字が出ます。");
        return;
    }
    const TextItemTarget items = dialog_items();
    const bool place = tab == ObjectTab::Place;
    ui::begin_disabled(locked);
    if (place && ui::section("配置")) {
        // ダイアログの「文字の配置」は親の座標 (親を変えると、見た目の場所を保つようダイアログの値も書き換える)
        parent_row(kTextObjectId);
        draw_place_items(items);
        // ダイアログの位置は前のピボットのまま: 見た目の場所を保つ位置で描き、確定のときにダイアログの位置を書く
        vec3_row("ピボット", "回転・拡大縮小の中心 (文字の座標)。変えても見た目は動きません (ダイアログの位置をずらします)",
                 &slot->transform.pivot, {1.0f, 0.0f, 0.0f, "%.1f"}, Vec3{0.0f, 0.0f, 0.0f});
        pivot_buttons(kTextObjectId, [slot](Vec3 p) { slot->transform.pivot = p; });
    }
    if (place || tab == ObjectTab::Material || tab == ObjectTab::Effect) draw_group_items(items, tab);
    // カーニング・くり抜き・合体・モディファイア・ライトの影はシーンデータに持つ (ダイアログに項目が無い)
    if (place) {
        if (const Object* shown = find_object(g.shown, kTextObjectId);
            shown && ui::section("カーニング", true, count_summary(slot->kerning.letters.size(), "文字"))) {
            draw_kerning_section(*shown);
        }
        if (in_boolean(*slot) && ui::section("くり抜き・合体")) draw_boolean_operand_section(*slot);
        if (ui::section("影", true, shadow_summary(slot->shadow))) draw_object_shadow_section(slot->shadow);
    }
    if (tab == ObjectTab::Modifier) draw_modifier_cards(*slot);
    ui::end_disabled();
    flush_item_pending();
}

namespace {

// 文字ごとのカーニング (M2-10): 選んでいる文字と、カーニングのある文字の横・縦 (キーを打てる)
void draw_kerning_section(const Object& shown) {
    sync_letters();
    Object* slot = kerning_slot(shown);
    ui::note("視点で文字を Shift+クリックして選び、ギズモの矢印で動かします。横はその文字から行の終わりまで、縦はその文字だけが動きます");
    if (!slot) return;
    const bool mine = g.letters_of == shown.id;
    std::vector<int> rows;
    if (mine) rows = g.letters;
    for (const LetterKern& l : slot->kerning.letters) rows.push_back(l.index);
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    if (rows.empty()) ui::note("カーニングのある文字はありません");
    static constexpr const char* kHelp =
        "横: この文字から行の終わりまでをずらす (カーニング)。縦: この文字だけを上下にずらす (ベースラインシフト、下が +)";
    const float zero[2] = {0.0f, 0.0f};
    for (const int i : rows) {
        ImGui::PushID(i);
        const bool picked = mine && std::binary_search(g.letters.begin(), g.letters.end(), i);
        const std::string label = (picked ? "● " : "") + letter_label(slot->kerning.text, i);
        LetterKern* l = find_kern(slot->kerning, i);
        float v[2] = {l ? l->x : 0.0f, l ? l->y : 0.0f};
        ui::Edit e;
        if (l) {
            key_row(label.c_str(), kHelp, shown.id + ".kern." + l->id);
            e = ui::drag_float2("##v", v, {0.5f, 0.0f, 0.0f, "%.1f", "px"}, zero);
            end_key_row();
        } else {
            ui::prop_row(label.c_str(), kHelp);
            e = ui::drag_float2("##v", v, {0.5f, 0.0f, 0.0f, "%.1f", "px"}, zero);
        }
        if (e.changed) {
            LetterKern& w = kern_at(slot->kerning, i);
            w.x = v[0];
            w.y = v[1];
        }
        track(e);
        ImGui::PopID();
    }
    const bool any_picked = mine && !g.letters.empty();
    ui::begin_disabled(slot->kerning.empty());
    if (ui::button("カーニングを削除", any_picked ? "選んでいる文字 (●) のカーニングとキーを消します"
                                                 : "すべての文字のカーニングとキーを消します")) {
        std::erase_if(slot->kerning.letters, [&](const LetterKern& x) {
            return !any_picked || std::binary_search(g.letters.begin(), g.letters.end(), x.index);
        });
        track(true);
    }
    ui::end_disabled();
}

}  // namespace

}  // namespace scene3d::plugin::editor
