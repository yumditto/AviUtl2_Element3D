// 右の設定: 3Dテキスト (ダイアログの文字の項目・文字アニメ・カーニング) (docs/code-map.md)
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
void draw_text_anim_section();                    // 下で定義 (文字アニメ)

}  // namespace

// 3Dテキストの、タブ tab の中身
void draw_text_inspector(ObjectTab tab) {
    Object* slot = eval_object(kTextObjectId);
    if (!slot) return;
    const bool locked = is_locked(g.eval, *slot);
    if (locked) ui::note("ロック中 (一覧でロック解除すると変更できます)");
    if (tab == ObjectTab::TextAnim) {
        draw_text_anim_section();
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
    if (tab == ObjectTab::Modifier && ui::section("モディファイア", true, count_summary(slot->deforms.size(), "個"))) draw_modifier_section(*slot);
    ui::end_disabled();
    flush_item_pending();
}

// 文字アニメ (エディタ): 登場・退場とディレイを上から順に重ねる。値は ◇ でキーを打てる
const char* text_anim_kind_label(TextAnimKind kind) {
    switch (kind) {
        case TextAnimKind::Entrance: return "登場・退場";
        case TextAnimKind::Arc: return "弧に並べる";
        case TextAnimKind::Wiggle: return "ゆらぎ";
        case TextAnimKind::Wave: return "波";
        case TextAnimKind::Scatter: return "ばらつき";
        case TextAnimKind::Range: return "範囲";
        case TextAnimKind::Typewriter: return "タイプライター";
        case TextAnimKind::Delay: break;
    }
    return "ディレイ";
}

namespace {

const char* text_anim_kind_help(TextAnimKind kind) {
    switch (kind) {
        case TextAnimKind::Entrance:
            return "始まりから長さの間に、1 文字ずつ「変形した状態 → 元の位置」(登場) か「元の位置 → 変形した状態」(退場) へ動かす";
        case TextAnimKind::Arc: return "文字を 3 次元の弧 (円) に沿って並べる。曲げ・向き・送りにキーを打てる";
        case TextAnimKind::Wiggle: return "文字を 1 つずつばらばらに、なめらかに揺らす。揺れ幅にキーを打って強弱を付けられる";
        case TextAnimKind::Wave: return "揺れが文字の順に伝わる波。揺れ幅・揺れ / 秒・波長にキーを打てる";
        case TextAnimKind::Scatter:
            return "文字ごとにランダムにずらす。幅にキーを打って 0 へ戻すと、ばらばらの所から集まる";
        case TextAnimKind::Range:
            return "始まり〜終わりの文字だけに変形をかける。オフセットにキーを打つと、変形が文字の上を流れる";
        case TextAnimKind::Typewriter: return "始まりから 1 文字ずつ出す (退場なら 1 文字ずつ消す)";
        case TextAnimKind::Delay: break;
    }
    return "位置・回転などにキーを打って作った動きを、1 文字ずつ遅らせて同じように動かす";
}

void draw_text_anim_section() {
    std::vector<TextAnimator>& list = g.eval.text_animators;
    const bool reveal = std::exchange(g.anim_reveal, false);  // タイムラインの文字アニメの行が押された
    if (reveal) ui::open_next_section();
    if (!ui::section("文字アニメ", true, count_summary(list.size(), "個"))) return;
    static const char* const kUnits[] = {"文字", "文字 (空白を除く)", "単語", "行", "全体"};
    static const char* const kOrders[] = {"先頭から", "末尾から", "ランダム", "中央から", "外側から"};
    static const char* const kDirections[] = {"登場", "退場"};
    static const char* const kRangeShapes[] = {"四角", "上り", "下り", "三角", "丸", "なめらか"};
    // 追加のメニューの並び (出す・消す → 一部だけ → 揺らす → 並べる)
    static const TextAnimKind kKinds[] = {TextAnimKind::Entrance, TextAnimKind::Typewriter, TextAnimKind::Delay,
                                          TextAnimKind::Range,    TextAnimKind::Wave,       TextAnimKind::Wiggle,
                                          TextAnimKind::Scatter,  TextAnimKind::Arc};
    // 種類ごとの初めの値 (右クリックで戻す値)。TextAnimKind の番号の順
    static const std::vector<TextAnimator> kDefs = [] {
        std::vector<TextAnimator> v;
        for (int k = 0; k < kTextAnimKindCount; ++k) v.push_back(make_text_animator(static_cast<TextAnimKind>(k), {}));
        return v;
    }();
    ui::note("文字を 1 文字ずつ動かします。上から順に重ねてかかります (ダイアログの文字アニメはその前)。"
             "値の左の ◇ でキーを打てます。");
    const bool full = static_cast<int>(list.size()) >= kMaxTextAnimators;
    const auto add = [&](TextAnimKind kind) {
        TextAnimator a = make_text_animator(kind, make_unique_id(g.eval, "textanim"));
        if (kind == TextAnimKind::Entrance || kind == TextAnimKind::Typewriter) a.start = static_cast<float>(snap_time(g.time));
        list.push_back(std::move(a));
        track(true);
    };
    ui::begin_disabled(full);
    if (ui::button("文字アニメを追加", full ? "文字アニメはこれ以上追加できません" : "種類を選んで追加します")) ui::open_menu("##add");
    ui::end_disabled();
    if (full) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "文字アニメは %d つまでです", kMaxTextAnimators);
        ui::note(buf);
    }
    if (ui::begin_menu("##add")) {
        for (const TextAnimKind kind : kKinds) {
            if (ui::menu_item(text_anim_kind_label(kind), text_anim_kind_help(kind))) add(kind);
        }
        ui::end_menu();
    }
    if (list.empty()) {
        ui::note("まだありません。「文字アニメを追加」で追加します。");
        return;
    }
    int remove = -1, move_up = -1;
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        TextAnimator& a = list[static_cast<std::size_t>(i)];
        const TextAnimator& def = kDefs[static_cast<std::size_t>(std::clamp(static_cast<int>(a.kind), 0, kTextAnimKindCount - 1))];
        ImGui::PushID(a.id.c_str());
        const bool entrance = a.kind == TextAnimKind::Entrance;
        const bool arc = a.kind == TextAnimKind::Arc;
        const bool wiggle = a.kind == TextAnimKind::Wiggle;
        char title[128];
        std::snprintf(title, sizeof(title), "%d. %s%s###head", i + 1, text_anim_kind_label(a.kind), a.enabled ? "" : " (オフ)");
        if (reveal && a.id == g.picked_anim) {
            ui::open_next_section();
            ui::scroll_here();
            request_frame();  // 流した後の絵は、次のフレームで出る
        }
        if (!ui::section(title)) {
            ImGui::PopID();
            continue;
        }
        check("使う", "オフにすると、この文字アニメをかけません", &a.enabled);
        ui::begin_disabled(i == 0);
        if (ui::small_button("上へ")) move_up = i;
        ui::end_disabled();
        ImGui::SameLine();
        ui::begin_disabled(i + 1 >= static_cast<int>(list.size()));
        if (ui::small_button("下へ")) move_up = i + 1;
        ui::end_disabled();
        ImGui::SameLine();
        if (ui::small_button("削除")) remove = i;

        const ui::Num move_num{0.5f, 0.0f, 0.0f, "%.1f"};
        const ui::Num angle_num{0.5f, 0.0f, 0.0f, "%.1f", "°"};
        if (arc) {
            num_key("曲げ", "文字列の幅を何度の弧にするか。0 でまっすぐ、360 で 1 周 (輪)。負で逆へ曲がる", &a.bend,
                    {0.5f, -3600.0f, 3600.0f, "%.1f", "°"}, def.bend, a.id + ".bend");
            num_key("曲げる向き", "0 = 両端が奥へ (円柱の外側)、90 = 下へ (虹の形)、-90 = 上へ、180 = 手前へ", &a.bend_direction,
                    {0.5f, -3600.0f, 3600.0f, "%.1f", "°"}, def.bend_direction, a.id + ".bend_direction");
            num_key("送り", "文字を弧に沿って送る (輪にしたときに回す)", &a.arc_rotate, {0.5f, -36000.0f, 36000.0f, "%.1f", "°"},
                    def.arc_rotate, a.id + ".arc_rotate");
            check("向きを合わせる", "文字の向きを弧に合わせる", &a.arc_align);
            vec3_key("中心", "弧の曲がらない所 (文字列の中心) をずらす", &a.pivot, move_num, def.pivot, a.id + ".pivot");
            ImGui::PopID();
            continue;
        }
        if (wiggle) {
            combo_enum("単位", "1 つとして動かすまとまり", &a.unit, kUnits, 5);
            int_num("乱数", "揺れ方を変える番号", &a.seed, 0.2f, 1, 100000, nullptr, def.seed);
            num_key("揺れ / 秒", "1 秒に何回揺れるか", &a.wiggle_speed, ui::Num{0.02f, 0.0f, 100.0f, "%.2f"}.use(0.0f, 10.0f), def.wiggle_speed,
                    a.id + ".wiggle_speed");
            num_key("そろい具合", "0% で文字ごとにばらばら、100% で全部の文字が同じ揺れ", &a.wiggle_correlation,
                    {0.5f, 0.0f, 100.0f, "%.1f", "%"}, def.wiggle_correlation, a.id + ".wiggle_correlation");
            ui::note("下の値は揺れ幅です (0 の欄は揺れません)");
            vec3_key("位置", nullptr, &a.position, move_num, def.position, a.id + ".position");
            vec3_key("回転", nullptr, &a.rotation, angle_num, def.rotation, a.id + ".rotation");
            num_key("拡大率", nullptr, &a.wiggle_scale, ui::Num{0.5f, 0.0f, 1000.0f, "%.1f", "%"}.use(0.0f, 100.0f), def.wiggle_scale,
                    a.id + ".wiggle_scale");
            vec3_key("中心", "回転・拡大の中心を、文字の中心からずらす", &a.pivot, move_num, def.pivot, a.id + ".pivot");
            ImGui::PopID();
            continue;
        }
        // 順番 (と、ランダムなら乱数)
        const auto order_row = [&](const char* help) {
            combo_enum("順番", help, &a.order, kOrders, 5);
            if (a.order == text3d::AnimOrder::Random) {
                int_num("乱数", "ランダムの順番を変える番号", &a.seed, 0.2f, 1, 100000, nullptr, def.seed);
            }
        };
        if (a.kind == TextAnimKind::Wave) {
            combo_enum("単位", "1 つとして動かすまとまり", &a.unit, kUnits, 5);
            order_row("どこから波が伝わるか");
            num_key("揺れ / 秒", "1 秒に何回揺れるか。負で波が逆へ進む", &a.wiggle_speed, ui::Num{0.02f, -100.0f, 100.0f, "%.2f"}.use(0.0f, 10.0f),
                    def.wiggle_speed, a.id + ".wiggle_speed");
            num_key("波長", "1 つの波が何単位 (文字・単語など) 分か。0 で全部が同じに揺れる", &a.wave_length,
                    ui::Num{0.05f, 0.0f, 1000.0f, "%.2f"}.use(0.0f, 20.0f), def.wave_length, a.id + ".wave_length");
            ui::note("下の値は揺れ幅です (0 の欄は揺れません)");
            vec3_key("位置", nullptr, &a.position, move_num, def.position, a.id + ".position");
            vec3_key("回転", nullptr, &a.rotation, angle_num, def.rotation, a.id + ".rotation");
            num_key("拡大率", nullptr, &a.wiggle_scale, ui::Num{0.5f, 0.0f, 1000.0f, "%.1f", "%"}.use(0.0f, 100.0f), def.wiggle_scale,
                    a.id + ".wiggle_scale");
            vec3_key("中心", "回転・拡大の中心を、文字の中心からずらす", &a.pivot, move_num, def.pivot, a.id + ".pivot");
            ImGui::PopID();
            continue;
        }
        if (a.kind == TextAnimKind::Scatter) {
            combo_enum("単位", "1 つとして動かすまとまり", &a.unit, kUnits, 5);
            int_num("乱数", "ずらし方を変える番号", &a.seed, 0.2f, 1, 100000, nullptr, def.seed);
            ui::note("下の値はばらつきの幅です (0 の欄はずらしません)");
            vec3_key("位置", nullptr, &a.position, move_num, def.position, a.id + ".position");
            vec3_key("回転", nullptr, &a.rotation, angle_num, def.rotation, a.id + ".rotation");
            num_key("拡大率", nullptr, &a.wiggle_scale, ui::Num{0.5f, 0.0f, 1000.0f, "%.1f", "%"}.use(0.0f, 100.0f), def.wiggle_scale,
                    a.id + ".wiggle_scale");
            num_key("不透明度", "文字ごとに 100% からこの値まで下げる", &a.scatter_opacity, {0.5f, 0.0f, 100.0f, "%.1f", "%"},
                    def.scatter_opacity, a.id + ".scatter_opacity");
            vec3_key("中心", "回転・拡大の中心を、文字の中心からずらす", &a.pivot, move_num, def.pivot, a.id + ".pivot");
            ImGui::PopID();
            continue;
        }
        if (a.kind == TextAnimKind::Typewriter) {
            combo_enum("単位", "1 つとして出すまとまり", &a.unit, kUnits, 5);
            order_row("どこから出すか");
            combo_enum("向き", "登場: 1 つずつ出す。退場: 1 つずつ消す", &a.direction, kDirections, 2);
            num_key("始まり", "1 つ目が出る時間", &a.start, {0.01f, -10000.0f, 10000.0f, "%.2f", "秒"}, def.start,
                    a.id + ".start");
            num_key("速さ", "1 秒に出す文字 (単位) の数", &a.type_speed, ui::Num{0.1f, 0.0f, 1000.0f, "%.1f", "/秒"}.use(0.0f, 30.0f), def.type_speed,
                    a.id + ".type_speed");
            num("フェード", "1 つが出きるまでの時間。0 でぱっと出る", &a.type_fade, {0.005f, 0.0f, 10.0f, "%.2f", "秒"},
                def.type_fade);
            ImGui::PopID();
            continue;
        }
        if (a.kind == TextAnimKind::Range) {
            combo_enum("単位", "1 つとして動かすまとまり", &a.unit, kUnits, 5);
            order_row("並べる順。範囲の 0% がこの順の先頭");
            num_key("始まり", "範囲の始まり。0% = 先頭、100% = 最後", &a.range_start, ui::Num{0.2f, -1000.0f, 1000.0f, "%.1f", "%"}.use(0.0f, 100.0f),
                    def.range_start, a.id + ".range_start");
            num_key("終わり", "範囲の終わり", &a.range_end, ui::Num{0.2f, -1000.0f, 1000.0f, "%.1f", "%"}.use(0.0f, 100.0f), def.range_end,
                    a.id + ".range_end");
            num_key("オフセット", "始まりと終わりを一緒にずらす。キーを打つと範囲が文字の上を流れる", &a.range_offset,
                    {0.2f, -1000.0f, 1000.0f, "%.1f", "%"}, def.range_offset, a.id + ".range_offset");
            combo_enum("形", "範囲の中のかかり方。四角は一様、上り・下りは端へ向けて強く、三角・丸・なめらかは真ん中が一番強い",
                       &a.range_shape, kRangeShapes, text3d::kRangeShapeCount);
            ui::note("下の値は範囲の中の変形です");
        } else {
            combo_enum("単位", "1 つとして動かすまとまり", &a.unit, kUnits, 5);
            combo_enum("順番", "どこから動き始めるか", &a.order, kOrders, 5);
            if (a.order == text3d::AnimOrder::Random) {
                int_num("乱数", "ランダムの順番を変える番号", &a.seed, 0.2f, 1, 100000, nullptr, def.seed);
            }
        }
        if (entrance) {
            combo_enum("向き", "登場: 変形した状態から元の位置へ。退場: 元の位置から変形した状態へ", &a.direction, kDirections, 2);
            num_key("始まり", "動き始める時間", &a.start, {0.01f, -10000.0f, 10000.0f, "%.2f", "秒"}, def.start, a.id + ".start");
            num_key("長さ", "全部の文字が動き終わるまでの時間", &a.duration, {0.01f, 0.0f, 10000.0f, "%.2f", "秒"}, def.duration,
                    a.id + ".duration");
            num_key("重なり", "100% で全部同時、0% で前の文字が終わってから次", &a.overlap, {0.5f, 0.0f, 100.0f, "%.1f", "%"},
                    def.overlap, a.id + ".overlap");
            ui::prop_row("カーブ", "1 文字ずつのイージング。ダイアログの文字アニメの「カーブ」と同じもの");
            if (ui::begin_combo("##ease", ease_label(a.curve.ease))) {
                const bool c = ease_menu_items(a.curve.ease, kHoldAnimHelp);
                if (c && has_curve_shape(a.curve.ease)) open_curve_for_anim(a.id);
                track(c);
                ui::end_combo();
            }
            if (has_curve_shape(a.curve.ease)) check("反転", "イージングを前後に裏返す", &a.curve.reverse);
            if (curve_window_button(a.curve.ease)) open_curve_for_anim(a.id);
            ui::note(a.direction == text3d::AnimDirection::In ? "下の値は動き始めの状態です (そこから元の位置へ)"
                                                              : "下の値は動き終わりの状態です (元の位置から)");
        } else if (a.kind == TextAnimKind::Delay) {
            num_key("ディレイ", "1 文字ごとの遅れ。2 文字目はこの秒数、3 文字目は 2 倍遅れて同じ動きをする", &a.delay,
                    {0.002f, -10.0f, 10.0f, "%.3f", "秒"}, def.delay, a.id + ".delay");
            ui::note("下の値にキーを打って動きを作ります (1 文字目の動き)");
        }
        vec3_key("位置", nullptr, &a.position, move_num, def.position, a.id + ".position");
        vec3_key("回転", nullptr, &a.rotation, angle_num, def.rotation, a.id + ".rotation");
        num_key("拡大率", nullptr, &a.scale, ui::Num{0.5f, 0.0f, 10000.0f, "%.1f", "%"}.use(0.0f, 200.0f), def.scale, a.id + ".scale");
        num_key("不透明度", nullptr, &a.opacity, {0.5f, 0.0f, 100.0f, "%.1f", "%"}, def.opacity, a.id + ".opacity");
        vec3_key("中心", "回転・拡大の中心を、文字の中心 (単位が「全体」なら文字列の中心) からずらす", &a.pivot, move_num,
                 def.pivot, a.id + ".pivot");
        ImGui::PopID();
    }
    if (move_up > 0) {
        std::swap(list[static_cast<std::size_t>(move_up - 1)], list[static_cast<std::size_t>(move_up)]);
    } else if (remove >= 0) {
        list.erase(list.begin() + remove);
    }
    if (move_up > 0 || remove >= 0) track(true);
}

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
