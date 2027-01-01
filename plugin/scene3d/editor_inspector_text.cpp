// 右の設定: 3Dテキスト (ダイアログの文字・シーンの文字の項目、カーニング) (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <cwchar>

#include "common.hpp"
#include "scene3d/kerning.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_text.hpp"

namespace scene3d::plugin::editor {

namespace {

//---------------------------------------------------------------------
//	文字の項目 (文字アニメ以外)。ダイアログの文字とシーンの文字で同じ表・同じ説明を使う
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

// 文字 o の枠 slot に一覧の質感を割り当てているか (M1-10)
bool text_slot_assigned(const Object& o, int slot) {
    const std::string* id = material_slot(const_cast<Object&>(o), slot);
    return id && !id->empty();
}

// 一覧の質感を割り当てたので効かなくなった質感の項目か (docs/m1-material-design.md 4.20)。
// 割り当てていない面は前面と同じになるので、前面に割り当てれば文字の質感の項目は全部効かない
bool text_item_replaced(const Object& o, const TextLook& look, const wchar_t* name) {
    if (!name) return false;
    const bool front = text_slot_assigned(o, kSlotFront);
    const std::wstring_view n(name);
    if (n == kItemMaterial || n == kItemMaterialColor) return front;
    const int borders = std::clamp(look.border_count, 0, text3d::kMaxBorderLayers);
    if (n == kItemRoughnessScale) {
        // 粗さの倍率は縁取りと、溝の底の質感にも掛かる
        bool all = front;
        for (int i = 0; i < borders && all; ++i) {
            const BorderLook& b = look.borders[static_cast<std::size_t>(i)];
            all = text_slot_assigned(o, kSlotBorder + i) && (b.splits <= 0 || b.split_material < 0);
        }
        return all;
    }
    for (int i = 0; i < borders; ++i) {
        const std::wstring prefix = L"縁取り" + std::to_wstring(i + 1) + L"::";
        if (n.rfind(prefix, 0) != 0) continue;
        const std::wstring_view item = n.substr(prefix.size());
        if (!text_slot_assigned(o, kSlotBorder + i)) return false;
        // 縁取りの色・発光はグラデーションにも使う (グラデーションは割り当てた質感の上にもかかる)
        const bool gradient = i < text3d::kEffectBorderLayers && look.borders[static_cast<std::size_t>(i)].gradient;
        return item == L"質感" || (!gradient && (item == L"色" || item == L"発光(%)"));
    }
    return false;
}

//---------------------------------------------------------------------
//	項目の読み書きの相手 (M2-82)
//---------------------------------------------------------------------
// 項目の並び・見せ方は text_item_infos の表から作り、相手だけを替えて使い回す。文字をいくつか選んでいれば、変えた値を全部に入れる
struct TextItemTarget {
    const Object* shown = nullptr;  // 設定に出している文字 (最後に選んだもの)
    TextLook look;                  // その見た目 (見出しの要点・効かない項目)
    TextItemValues values;          // その値
    std::vector<bool> mixed;        // 選んだ文字で値が違う項目 (1 つだけ選んでいれば空)
    std::vector<Object*> texts;     // 値を入れるシーンの文字 (g.eval の中)
    bool dialog = false;            // ダイアログの文字にも入れる
    bool locked = false;            // 設定に出している文字がロック中

    bool scene() const { return shown->id != kTextObjectId; }
    bool is_mixed(std::size_t i) const { return i < mixed.size() && mixed[i]; }
    // キーの行き先 (シーンの文字の分。設定に出している文字が先頭)。property: id の後ろ
    std::vector<std::string> key_targets(const std::string& property) const {
        std::vector<std::string> out;
        for (const Object* o : texts) out.push_back(o->id + "." + property);
        return out;
    }
};

bool dialog_known() { return g.has_look && g.items.values.size() == text_item_infos().size(); }

bool same_value(const ItemValue& a, const ItemValue& b) {
    return std::abs(a.num - b.num) < 1e-4 && a.str == b.str && a.stops == b.stops;
}

// 文字 o だけを相手にする
TextItemTarget one_text(Object& o) {
    TextItemTarget t;
    t.shown = &o;
    t.locked = is_locked(g.eval, o);
    if (t.scene()) {
        t.look = text_look_of(o);
        t.values = text_item_values_of(t.look);
        t.texts.push_back(&o);
    } else {
        t.look = g.look;
        t.values = g.items;
        t.dialog = true;
    }
    return t;
}

// 選んでいる文字の全部を相手にする (ロック中の文字は除く)
TextItemTarget picked_texts(Object& shown) {
    TextItemTarget t = one_text(shown);
    if (g.picked.size() < 2) return t;
    for (const std::string& id : picked_ids()) {
        Object* o = eval_object(id);
        if (!o || o == &shown || o->type != ObjectType::Text || is_locked(g.eval, *o)) continue;
        const bool dialog = id == kTextObjectId;
        if (dialog && !dialog_known()) continue;
        if (dialog) {
            t.dialog = true;
        } else {
            t.texts.push_back(o);
        }
        const TextItemValues values = dialog ? g.items : text_item_values_of(text_look_of(*o));
        t.mixed.resize(t.values.values.size());
        for (std::size_t i = 0; i < t.mixed.size() && i < values.values.size(); ++i) {
            if (!same_value(t.values.values[i], values.values[i])) t.mixed[i] = true;
        }
    }
    return t;
}

// 変えられない理由 (変えられるなら空)
std::string item_locked(const TextItemTarget& t, std::size_t i) {
    if (!t.scene() && i < g.item_moving.size() && g.item_moving[i]) return "トラックバーに移動が付いているので、ダイアログで変えます";
    if (!text_item_replaced(*t.shown, t.look, text_item_infos()[i].name)) return {};
    return t.scene() ? "一覧の質感を割り当てているので効きません (上の割り当てを解除すると効きます)"
                     : "エディタの質感を使用中なので効きません (「質感」の割り当てを解除すると効きます)";
}

// ダイアログの項目 i に、エディタから v を書けるか
bool dialog_takes(std::size_t i, const ItemValue& v) {
    if (i < g.item_moving.size() && g.item_moving[i]) return false;
    const auto lines = [](const std::wstring& s) { return s.find(L'\n') != std::wstring::npos; };
    switch (text_item_infos()[i].kind) {
        case ItemKind::ColorList: return false;
        case ItemKind::Text: return !lines(v.str) && !lines(g.items.values[i].str);
        default: return true;
    }
}

// シーンの文字 o の項目 i を v にする
void set_scene_item(Object& o, std::size_t i, const ItemValue& v) {
    if (text_item_infos()[i].kind == ItemKind::Text) {
        shown_text_string(o.text) = to_utf8(v.str);
        return;
    }
    const std::vector<Border> before = o.borders;
    TextLook look = text_look_of(o);
    set_text_look_item(look, i, v);
    set_text_look_values(o, look);
    if (o.borders.size() == before.size()) return;
    // 縁取りの数: 減らした分は覚えておき、また増やしたら戻す (ダイアログの文字と同じ。エディタを開いている間だけ)
    std::vector<Border>& kept = g.removed_borders[o.id];
    if (o.borders.size() < before.size()) {
        kept.assign(before.begin() + static_cast<std::ptrdiff_t>(o.borders.size()), before.end());
        return;
    }
    for (std::size_t n = before.size(); n < o.borders.size() && !kept.empty(); ++n) {
        o.borders[n] = std::move(kept.front());
        kept.erase(kept.begin());
        if (!find_material(g.eval, o.borders[n].material)) o.borders[n].material.clear();  // その間に消した質感
    }
}

// 項目 i を v にする (ドラッグ・入力の途中も)。ダイアログの文字は、変えている間はエディタの中だけで見た目を変える
void change_item(const TextItemTarget& t, std::size_t i, const ItemValue& v) {
    const bool dialog = t.dialog && dialog_takes(i, v);
    if (dialog) {
        g.items.values[i] = v;
        g.item_editing = static_cast<int>(i);
    }
    if (text_item_infos()[i].kind == ItemKind::Font) {
        // 新しいフォントを、形を作る裏のスレッドで使えるように覚えてから形を頼む
        // (本体のフォントフォルダの分もあるので本体から読む。本体を呼ぶのでフレームの外で)
        std::vector<std::string> ids;
        for (const Object* o : t.texts) ids.push_back(o->id);
        later([ids = std::move(ids), i, v, dialog] {
            for (Object& o : g.scene.objects) {
                if (std::find(ids.begin(), ids.end(), o.id) != ids.end()) set_scene_item(o, i, v);
            }
            if (dialog) apply_items_local();
            remember_scene_fonts();
            g.request_shapes = true;
            g.view_dirty = true;
        });
        return;
    }
    for (Object* o : t.texts) set_scene_item(*o, i, v);
    if (!t.texts.empty()) track(ui::Edit{true, false});
    if (dialog) apply_items_local();
}

// 変え終わった。ダイアログの文字にも入れたなら、確定は flush_text_items で 1 回にまとめる
void finish_item(const TextItemTarget& t, std::size_t i) {
    if (t.dialog && g.item_editing == static_cast<int>(i)) {
        g.item_pending = static_cast<int>(i);
    } else if (!t.texts.empty()) {
        g.pending_commit = true;
    }
}

// 選んでいる文字の中で、この項目が入らない物 (説明に足す)
std::string skipped_note(const TextItemTarget& t, std::size_t i) {
    if (!t.scene() || !t.dialog) return {};
    if (text_item_infos()[i].kind == ItemKind::Text) return "。ダイアログの文字には、1 行の文字だけが入ります";
    return dialog_takes(i, t.values.values[i]) ? "" : "。ダイアログの文字には入りません (ダイアログで変えます)";
}

//---------------------------------------------------------------------
//	項目の行
//---------------------------------------------------------------------
// シーンの文字の選択肢に出すか。「なし」と「白 (非金属)」は同じ質感なので、「なし」だけを出す (ダイアログでは、前の版の値として残している)
bool scene_choice(const TextItemInfo& in, const SelectChoice& c) {
    const bool none = std::any_of(in.choices.begin(), in.choices.end(), [](const SelectChoice& x) { return x.value == -1 && x.label == "なし"; });
    return !none || c.value != static_cast<int>(kUnassignedLook);
}

// グラデーションの色 (シーンの文字): 見本の帯と「色を追加」、色ごとに色と位置の行 (どちらもキーを打てる)
ui::Edit gradient_rows(const TextItemTarget& target, std::size_t i, ItemValue& v, const std::string& help) {
    ui::Edit out;
    std::vector<std::string> ids;
    for (const Object* o : target.texts) ids.push_back(o->id);
    // 色の数を変える (元のシーンで。後ろの色のキーの番号も一緒に直すため)。選んだ文字で色が違えば、先に同じ色にそろえる
    const auto edit_later = [&](std::function<bool(const std::string&)> op) {
        const bool level = target.is_mixed(i);
        later([ids, i, v, level, op = std::move(op)] {
            bool any = false;
            for (const std::string& id : ids) {
                const auto o = std::find_if(g.scene.objects.begin(), g.scene.objects.end(), [&](const Object& x) { return x.id == id; });
                if (o == g.scene.objects.end()) continue;
                if (level && id != ids.front()) set_scene_item(*o, i, v);
                any = op(id) || any;
            }
            if (any) structure_changed();
        });
    };
    const float button = std::floor(ui::px(ui::kFrameHeight));
    ui::prop_row(text_item_infos()[i].label.c_str(), help.c_str());
    ui::reserve_right(button);
    if (target.is_mixed(i)) {
        ui::value_text(ui::kMixedText);
        ui::take_reserve();
        ImGui::SameLine(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - button);
    } else {
        // 位置の順の色を、描くときと同じ式で混ぜる
        text3d::ColorGradient colors;
        colors.count = std::min(static_cast<int>(v.stops.size()), text3d::kMaxGradientStops);
        for (int k = 0; k < colors.count; ++k) {
            const GradientStopValue& st = v.stops[static_cast<std::size_t>(k)];
            colors.stops[static_cast<std::size_t>(k)] = {text3d::srgb_to_linear(code_to_rgb(st.code)), static_cast<float>(st.position) / 10000.0f};
        }
        text3d::sort_gradient_stops(colors);
        std::vector<ImVec4> samples;
        constexpr int kSamples = 32;
        for (int k = 0; k <= kSamples; ++k) {
            const Vec3 c = text3d::sample_gradient(colors, static_cast<float>(k) / static_cast<float>(kSamples));
            samples.emplace_back(text3d::linear_to_srgb(c.x), text3d::linear_to_srgb(c.y), text3d::linear_to_srgb(c.z), 1.0f);
        }
        ui::gradient_bar("##bar", samples);
        ImGui::SameLine(0.0f, ui::px(ui::space::s));
    }
    const bool full = v.stops.size() >= static_cast<std::size_t>(text3d::kMaxGradientStops);
    ui::begin_disabled(full);
    static_assert(text3d::kMaxGradientStops == 8, "下の説明の数と合わせる");
    if (ui::icon_button("##add", ui::Icon::Plus, "色を追加", nullptr, ui::ButtonLook::Plain, full ? "色は 8 つまでです" : "一番空いている所に足します", ui::kFrameHeight)) {
        edit_later([](const std::string& id) { return add_gradient_stop(g.scene, id); });
    }
    ui::end_disabled();
    const std::vector<GradientStopValue>& first = text_item_infos()[i].initial.stops;
    for (std::size_t k = 0; k < v.stops.size(); ++k) {
        ImGui::PushID(static_cast<int>(k));
        GradientStopValue& st = v.stops[k];
        const std::string number = std::to_string(k + 1), key = "look.gradient.stops." + std::to_string(k);
        key_row(("色" + number).c_str(), "グラデーションの色", target.key_targets(key + ".color"));
        const Vec3 c = code_to_rgb(st.code), r = code_to_rgb(k < first.size() ? first[k].code : 0xffffff);
        float rgb[3] = {c.x, c.y, c.z};
        const float reset[3] = {r.x, r.y, r.z};
        ui::reserve_right(button);
        const ui::Edit color = ui::color_edit("##color", rgb, reset);
        if (color.changed) st.code = rgb_to_code(rgb);
        ImGui::SameLine(0.0f, ui::px(ui::space::s));
        const bool last = v.stops.size() <= 1;
        ui::begin_disabled(last);
        if (ui::icon_button("##remove", ui::Icon::Close, "色を削除", nullptr, ui::ButtonLook::Plain, last ? "最後の 1 つは消せません" : nullptr, ui::kFrameHeight)) {
            edit_later([k](const std::string& id) { return remove_gradient_stop(g.scene, id, static_cast<int>(k)); });
        }
        ui::end_disabled();
        end_key_row();
        key_row(("位置" + number).c_str(), "グラデーションの中の、この色の場所。並びは自由です", target.key_targets(key + ".position"));
        float at = static_cast<float>(st.position) / 100.0f;
        const float at_first = k < first.size() ? static_cast<float>(first[k].position) / 100.0f : 0.0f;
        const ui::Edit place = ui::drag_number("##place", &at, {0.5f, 0.0f, 100.0f, "%.1f", "%"}, at_first);
        if (place.changed) st.position = static_cast<int>(std::lround(at * 100.0f));
        end_key_row();
        out.changed = out.changed || color.changed || place.changed;
        out.finished = out.finished || color.finished || place.finished;
        ImGui::PopID();
    }
    return out;
}

// 文字の項目 1 つ
void item_row(const TextItemTarget& target, std::size_t i) {
    const TextItemInfo& in = text_item_infos()[i];
    ItemValue v = target.values.values[i];
    const bool scene = target.scene(), mixed = target.is_mixed(i);
    std::string help = item_help(in.label);
    if (in.kind == ItemKind::Track && !in.zero_display.empty()) help += "。0 は「" + in.zero_display + "」";
    const std::string locked = item_locked(target, i);
    if (!locked.empty()) help += "。" + locked;
    help += skipped_note(target, i);
    const auto done = [&](const ui::Edit& e) {
        if (e.changed) change_item(target, i, v);
        if (e.finished) finish_item(target, i);
    };
    if (scene && in.kind == ItemKind::ColorList) {
        ImGui::PushID(static_cast<int>(i));
        done(gradient_rows(target, i, v, help));
        ImGui::PopID();
        return;
    }
    const bool bevel = in.kind == ItemKind::Select && std::wcscmp(in.name, kItemBevelProfile) == 0;  // 絵の格子 (名前の列は無い)
    const std::string& key = text_item_key(i);
    const bool keys = scene && !key.empty();
    if (keys) {
        key_row(in.label.c_str(), help.c_str(), target.key_targets(key));
    } else if (!bevel) {
        ui::prop_row(in.label.c_str(), help.c_str());
    }
    ImGui::PushID(static_cast<int>(i));
    ui::begin_disabled(!locked.empty());
    ui::Edit e;
    ui::mixed(mixed);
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
            const char* preview = cur == kSameAsTextValue ? "文字と同じ" : "?";
            for (const SelectChoice& c : in.choices) {
                if (c.value == cur) preview = c.label.c_str();
            }
            if (ui::begin_combo("##v", preview)) {
                for (const SelectChoice& c : in.choices) {
                    if (scene && !scene_choice(in, c)) continue;
                    if (ui::menu_item(c.label.c_str(), nullptr, !mixed && c.value == cur) && (mixed || c.value != cur)) {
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
            const bool reveal = std::exchange(g.text_reveal, false);  // 視点の文字のダブルクリック (M2-82)
            const bool in_dialog = !scene && v.str.find(L'\n') != std::wstring::npos;
            if (reveal && target.locked) notify(L"ロック中の文字は変更できません");
            if (reveal && !target.locked && in_dialog) notify(L"複数行の文字はダイアログで変えます");
            if (in_dialog) {
                ui::value_text(text.c_str());
                ui::help("複数行の文字はダイアログで変えます");
                break;
            }
            if (reveal && !target.locked) ui::focus_next_text();
            e = scene ? ui::text_area("##v", &text) : ui::text_input("##v", &text);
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
    ui::take_mixed();
    ui::end_disabled();
    ImGui::PopID();
    if (keys) end_key_row();
    done(e);
}

bool is_place_group(const TextItemInfo& in) { return in.name && std::wcscmp(in.name, L"文字の配置") == 0; }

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
            if (*open && in.name && std::wcscmp(in.name, kGroupTextMaterial) == 0) {
                if (Object* o = eval_object(target.shown->id)) draw_text_material_rows(*o, target.look);
            }
            continue;
        }
        if (in.anim || in.name == nullptr || std::wcscmp(in.name, kItemTextEnabled) == 0) continue;
        if (!open) {
            if (g.text_reveal) ui::open_next_section();
            open = tab == ObjectTab::Place && ui::section("文字");
        }
        if (*open && !text_item_hidden(i, target.values)) item_row(target, i);
    }
}

void draw_kerning_section(const Object& shown);  // 下で定義 (文字ごとのカーニング。M2-10)

}  // namespace

// 変え終わった項目をダイアログへ書く (色を選ぶ窓・一覧が閉じてから。1 回の変更 = 本体の Undo 1 回)
void flush_text_items() {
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

// シーンの文字の項目の見出し (タブ tab に置く分)
void draw_scene_text_items(Object& o, ObjectTab tab) {
    if (tab == ObjectTab::Place || tab == ObjectTab::Material || tab == ObjectTab::Effect) draw_group_items(picked_texts(o), tab);
}

// 文字のカーニングの見出し。slot: 値を持つオブジェクト (g.eval)
void draw_text_kerning(const Object& slot) {
    if (const Object* shown = find_object(g.shown, slot.id); shown && ui::section("カーニング", true, count_summary(slot.kerning.letters.size(), "文字"))) {
        draw_kerning_section(*shown);
    }
}

// ダイアログの文字の、タブ tab の中身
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
    const bool place = tab == ObjectTab::Place;
    ui::begin_disabled(locked);
    if (place && ui::section("配置")) {
        // ダイアログの「文字の配置」は親の座標 (親を変えると、見た目の場所を保つようダイアログの値も書き換える)
        parent_row(kTextObjectId);
        draw_place_items(one_text(*slot));  // 位置は、選んだ文字ごとに違ってよい
        // ダイアログの位置は前のピボットのまま: 見た目の場所を保つ位置で描き、確定のときにダイアログの位置を書く
        vec3_row("ピボット", "回転・拡大縮小の中心 (文字の座標)。変えても見た目は動きません (ダイアログの位置をずらします)",
                 &slot->transform.pivot, {1.0f, 0.0f, 0.0f, "%.1f"}, Vec3{0.0f, 0.0f, 0.0f});
        pivot_buttons(kTextObjectId, [slot](Vec3 p) { slot->transform.pivot = p; });
    }
    if (place || tab == ObjectTab::Material || tab == ObjectTab::Effect) draw_group_items(picked_texts(*slot), tab);
    // 文字分解・カーニング・くり抜き・合体・モディファイア・ライトの影はシーンデータに持つ (ダイアログに項目が無い)
    if (place) {
        draw_text_pieces(*slot);
        draw_text_kerning(*slot);
        if (in_boolean(*slot) && ui::section("くり抜き・合体")) draw_boolean_operand_section(*slot);
        if (ui::section("影", true, shadow_summary(slot->shadow))) draw_object_shadow_section(slot->shadow);
    }
    if (tab == ObjectTab::Modifier) draw_modifier_cards(*slot);
    ui::end_disabled();
}

namespace {

// 文字ごとのカーニング (M2-10): 選んでいる文字と、カーニングのある文字の横・縦 (キーを打てる)
void draw_kerning_section(const Object& shown) {
    sync_letters();
    Object* slot = kerning_slot(shown);
    ui::note(picking_pieces() ? "「文字分解」を開いている間は、視点の Shift+クリックでパーツを選びます。文字を選ぶときは「文字分解」を閉じてください"
                              : "視点で文字を Shift+クリックして選び、ギズモの矢印で動かします。横はその文字から行の終わりまで、縦はその文字だけが動きます");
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
