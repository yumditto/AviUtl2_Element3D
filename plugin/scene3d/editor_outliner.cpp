// 左の一覧: 検索・行・右クリックのメニュー (docs/code-map.md)。追加メニューは editor_add_menu.cpp
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <limits>

#include "common.hpp"
#include "scene3d/text_anim_edit.hpp"

namespace scene3d::plugin::editor {

namespace {

//---------------------------------------------------------------------
//	画面: 左 (一覧)
//---------------------------------------------------------------------
// 選んだ形をくり抜き・合体のグループにまとめるときの説明 (BooleanOp の順)
const char* const kBooleanOpGroupHelp[kBooleanOpCount] = {
    "一覧で一番上の形から、ほかの形をくり抜きます (穴の壁はくり抜いた形の質感)",
    "選んだ形を 1 つの形に合体します (重なった所の面は消えます)",
    "選んだ形の重なった所だけを残します",
};

const std::string kRenameObject = "o:";  // 名前を変えている印 (g.renaming_material) の先頭
const char* const kLockedHelp = "ロック中は変更できません";
int drawn_frame = -1;  // 一覧を最後に描いたフレーム

void start_rename(const Object& o) {
    if (is_locked(g.eval, o)) {
        notify(from_utf8(kLockedHelp));
        return;
    }
    g.renaming_material = kRenameObject + o.id;
    g.rename_text = object_label(o);
    request_frame();
}

}  // namespace

void rename_picked() {
    const std::vector<std::string> ids = picked_ids();
    const Object* o = ids.empty() ? nullptr : find_object(g.eval, ids.back());
    if (!o) return;
    if (ImGui::GetFrameCount() > drawn_frame + 1) {
        notify(L"一覧を出すと、名前を変更できます");
        return;
    }
    // 行が出ていなければ、出す (検索をやめ、閉じた親を開く)
    const std::vector<TreeRow> rows = outliner_rows();
    if (std::none_of(rows.begin(), rows.end(), [&](const TreeRow& r) { return g.eval.objects[r.index].id == o->id; })) {
        g.outliner_query.clear();
        for (const Object* p = find_object(g.eval, o->parent); p; p = find_object(g.eval, p->parent)) g.collapsed.erase(p->id);
    }
    start_rename(*o);
}

// 行の右クリックのメニュー (選んでいるものに対して。ダイアログの文字は複製・コピーできない)
void object_menu() {
    const bool shapes = !picked_shapes().empty();
    const char* text_help = "3Dテキスト (ダイアログ) は 1 つだけなので複製・コピーできません";
    if (menu_command(Command::Add, kAddMenuHelp, true, "オブジェクトを追加")) open_add_menu();
    if (menu_command(Command::Duplicate, shapes ? nullptr : text_help, shapes)) duplicate_later();
    if (menu_command(Command::Copy, shapes ? nullptr : text_help, shapes)) copy_selection();
    if (menu_command(Command::Paste, "コピーしたオブジェクトを追加します (別の 3Dシーンからも貼れます)")) paste_later();
    const std::vector<std::string> picked = picked_ids();
    const Object* last = picked.empty() ? nullptr : find_object(g.eval, picked.back());
    const bool can_rename = last && !is_locked(g.eval, *last);
    if (menu_command(Command::Rename, can_rename ? "一覧の行で名前を打ちます (行のダブルクリックでも)" : kLockedHelp, can_rename)) rename_picked();
    if (menu_command(Command::Solo, g.solo ? "全部の物を視点に出します" : "選んだ物だけを視点に出します (本体の絵と出力は変わりません)", true,
                     g.solo ? "ソロを解除" : nullptr)) {
        toggle_solo();
    }
    if (const Object* o = picked_model(); o && ui::command("プリセットとして保存", nullptr, kSaveModelHelp)) save_model_preset_later(o->id);
    const std::vector<std::string> free = picked_unlocked();
    bool has_group = false, has_parent = false;
    for (const std::string& id : free) {
        const Object* o = find_object(g.eval, id);
        has_group |= o && is_group(*o);
        has_parent |= o && !o->parent.empty();
    }
    if (menu_command(Command::Group, free.empty() ? kLockedHelp : "選んだものを 1 つのグループにまとめます (見た目は変わりません)",
                    !free.empty())) {
        group_later();
    }
    // くり抜き・合体 (S6-6): 選んだ形をまとめる。一覧で上の形が元
    const bool two = free.size() >= 2;
    if (ui::begin_submenu("くり抜き・合体", two)) {
        for (int i = 0; i < kBooleanOpCount; ++i) {
            const auto op = static_cast<BooleanOp>(i);
            if (ui::command(boolean_op_label(op), nullptr, kBooleanOpGroupHelp[i])) group_later(op);
        }
        ui::end_submenu();
    }
    text_split_menu();
    if (menu_command(Command::Ungroup,
                    has_group ? "中身をグループの外へ出し、グループを消します (見た目は変わりません)" : "グループを選んでいません",
                    has_group)) {
        ungroup_later();
    }
    if (ui::command("親子を解除", nullptr, has_parent ? "親から外して一番上へ (見た目は変わりません)" : "親のあるものを選んでいません",
                    has_parent)) {
        set_parent_later(free, "");
    }
    if (menu_command(Command::Delete, free.empty() ? "ロック中は削除できません" : "グループは中身も削除します", !free.empty())) {
        delete_later();
    }
}

// タイムラインのオブジェクトの行 (範囲のバー) の右クリックのメニュー (12/22 ゆむさん: カットはタイムラインで操作する)。
// カット (始め・終わりを切る、分割)、専用の窓 (パス・断面・レール) を開く、削除
void timeline_object_menu(const Object& o) {
    const std::vector<std::string> free = picked_unlocked();
    const char* locked_why = "ロック中は変更できません";
    if (menu_command(Command::TrimStart, free.empty() ? locked_why : "今の時間から出します (前を切る。始めのキーもついていく)",
                    !free.empty())) {
        trim_picked(true);
    }
    if (menu_command(Command::TrimEnd, free.empty() ? locked_why : "今の時間の前まで出します (後ろを切る。終わりのキーもついていく)",
                    !free.empty())) {
        trim_picked(false);
    }
    if (menu_command(Command::SlideStart,
                    free.empty() ? locked_why : "範囲とキーをまとめて動かし、始めを今の時間にします (長さは同じ)", !free.empty())) {
        slide_picked_to_now(true);
    }
    if (menu_command(Command::SlideEnd,
                    free.empty() ? locked_why : "範囲とキーをまとめて動かし、終わりを今の時間にします (長さは同じ)", !free.empty())) {
        slide_picked_to_now(false);
    }
    if (menu_command(Command::Split,
                    free.empty() ? locked_why : "今の時間で前と後ろの 2 つに分けます (名前・キーは同じ。3Dテキスト (ダイアログ) は分けません)",
                    !free.empty())) {
        split_later();
    }
    // 専用の窓 (パスの窓)
    const bool path_extrude = o.type == ObjectType::Extrude && o.extrude.kind == ProfileKind::Path;
    if (path_extrude || o.type == ObjectType::Revolve || o.type == ObjectType::Sweep) ui::menu_separator();
    if (path_extrude && ui::command("パスを編集", nullptr, "パスの窓を開きます")) open_path_editor(o.id);
    if (o.type == ObjectType::Revolve && ui::command("断面を編集", nullptr, "パスの窓を開きます")) open_path_editor(o.id);
    if (o.type == ObjectType::Sweep) {
        if (ui::command("レールを編集", nullptr, "パスの窓でレールを開きます")) open_path_editor(o.id, 0);
        if (o.sweep.section_kind == SweepSectionKind::Path && ui::command("断面を編集", nullptr, "パスの窓で断面を開きます")) {
            open_path_editor(o.id, 1);
        }
    }
    ui::menu_separator();
    if (menu_command(Command::Delete, free.empty() ? "ロック中は削除できません" : "グループは中身も削除します", !free.empty())) {
        delete_later();
    }
}

// 一覧に出す名前
const char* object_label(const Object& o) {
    // ダイアログの文字の名前は、付けた名前が無ければ (前の版の初めの名前も) 決まった名前 (M2-82。保存の中身は変えない)
    if (o.id == kTextObjectId && (o.name.empty() || o.name == "3Dテキスト")) return "3Dテキスト (ダイアログ)";
    if (!o.name.empty()) return o.name.c_str();
    if (is_boolean_group(o)) return "くり抜き・合体";
    return is_group(o) ? "グループ" : "(名前なし)";
}

const KindStyle& kind_style(ObjectKind kind) {
    using namespace ui::color;
    static const KindStyle kSolid{kind_solid, kind_solid_picked, 0, kind_solid_icon, "立体物"};
    static const KindStyle kCamera{kind_camera, kind_camera_picked, 0, kind_camera_icon, "カメラ"};
    static const KindStyle kLight{kind_light, kind_light_picked, 0, kind_light_icon, "ライト"};
    static const KindStyle kGroup{kind_group, kind_group_picked, kind_group_band, kind_group_icon, "グループ"};
    static const KindStyle kBoolean{kind_boolean, kind_boolean_picked, kind_boolean_band, kind_boolean_icon, "くり抜き・合体"};
    switch (kind) {
        case ObjectKind::Camera: return kCamera;
        case ObjectKind::Light: return kLight;
        case ObjectKind::Group: return kGroup;
        case ObjectKind::BooleanGroup: return kBoolean;
        default: return kSolid;
    }
}

namespace {

// くり抜き・合体の中の形の、組み合わせ方 (元・引く・足す・重なり。モディファイアがオフなら「オフ」)。scene の id を指す
constexpr const char* kBadgeOff = "オフ";

}  // namespace

std::unordered_map<std::string_view, const char*> boolean_badges(const Scene& scene) {
    std::unordered_map<std::string_view, const char*> out;
    for (const Object& o : scene.objects) {
        if (can_combine(o)) {  // モディファイアの「くり抜き・合体」(M2-46)
            for (std::size_t i = 0; i < o.deforms.size(); ++i) {
                const Deformer& d = o.deforms[i];
                if (!d.combines() || boolean_step_of(o, d.object) != static_cast<int>(i)) continue;
                if (const Object* tool = find_object(scene, d.object); tool && tool->parent == o.id) {
                    out[tool->id] = d.enabled ? boolean_op_label(d.op) : kBadgeOff;
                }
            }
        }
        const std::vector<const Object*> ops = boolean_operands(scene.objects, o);
        for (std::size_t i = 0; i < ops.size(); ++i) out[ops[i]->id] = i == 0 ? "元" : boolean_op_label(ops[i]->boolean_op);
    }
    return out;
}

// 印の説明 (一覧・タイムライン)
std::string badge_help(const char* badge) {
    if (badge == kBadgeOff) return "親のモディファイアの「くり抜き・合体」がオフなので、組み合わせず、描きません";
    return std::string("「") + badge + "」は、くり抜き・合体での組み合わせ方";
}

std::vector<std::string> split_ids(const std::string& s) {
    std::vector<std::string> out;
    std::size_t from = 0;
    while (from <= s.size()) {
        const std::size_t to = s.find('\n', from);
        std::string id = s.substr(from, to == std::string::npos ? std::string::npos : to - from);
        if (!id.empty()) out.push_back(std::move(id));
        if (to == std::string::npos) break;
        from = to + 1;
    }
    return out;
}

namespace {

// 一覧の 1 行: 開く・閉じる・種類のアイコン・名前・ロック・表示。行をドラッグして別の行に落とすと、その子にする。
// badge: くり抜き・合体の中の形の組み合わせ方 (名前の右の端に出す。無ければ null)。weak: 薄く出す。reveal: 見える所まで一覧を流す。
// animators: この文字に掛かる文字アニメの数 (あれば印を出す)
void object_row(Object& o, const TreeRow& row, const char* badge, std::size_t animators, bool weak, bool reveal) {
    ImGui::PushID(o.id.c_str());
    const bool selected = is_picked(o.id);
    const char* name = object_label(o);
    const bool open = g.collapsed.count(o.id) == 0;
    // 検索中は、閉じた親の中も出しているので、三角は出さない
    if (ui::tree_toggle("##open", open, row.has_children && g.outliner_query.empty())) {
        if (open) {
            g.collapsed.insert(o.id);
        } else {
            g.collapsed.erase(o.id);
        }
    }
    const bool renaming = g.renaming_material == kRenameObject + o.id;
    ui::IconRow look{object_icon(o), kind_style(object_kind(o)).icon};
    look.selected = selected;
    look.weak = weak;
    look.badge = badge;
    look.badge_color = ui::color::kind_boolean_icon;
    look.buttons = 2;
    static constexpr ui::Icon kAnimMark = ui::Icon::TextAnim;
    char anim_help[96];
    if (animators > 0) {
        std::snprintf(anim_help, sizeof(anim_help), "文字アニメ %zu 個 (右の設定の「文字アニメ」)", animators);
        look.mark = &kAnimMark;
        look.mark_help = anim_help;
    }
    if (ui::icon_row(renaming ? "" : name, look)) click_select(o.id, true);
    if (reveal) ui::keep_item_visible();
    if (const ImGuiIO& io = ImGui::GetIO(); !renaming && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !io.KeyCtrl && !io.KeyShift) {
        start_rename(o);
    }
    {
        // 選んでいる行なら選んでいるもの全部を運ぶ
        const std::vector<std::string> ids = selected ? picked_ids() : std::vector<std::string>{o.id};
        std::string payload;
        for (const std::string& id : ids) payload += (payload.empty() ? "" : "\n") + id;
        char label[64];
        if (ids.size() > 1) std::snprintf(label, sizeof(label), "%zu 個", ids.size());
        ui::drag_source(kDragObjects, payload, ids.size() > 1 ? label : name);
        std::string dropped;
        if (ui::drop_target(kDragObjects, &dropped)) set_parent_later(split_ids(dropped), o.id);
    }
    if (badge && !look.mark) ui::help(badge_help(badge).c_str());
    if (ui::begin_item_menu("##menu")) {
        if (!selected) select_object(o.id);  // 選んでいない行なら、その行だけを選ぶ
        object_menu();
        ui::end_menu();
    }
    // 錠は、行にマウスを乗せたときと、ロック中だけ (場所はいつも空けておく)。目はいつも出す
    if (o.locked || ui::row_hovered("##lock")) {
        if (ui::row_button("##lock", 1, o.locked ? ui::Icon::Lock : ui::Icon::Unlock,
                           o.locked ? "ロック解除" : "ロック (エディタで変更できなくする。見た目は変わらない)")) {
            o.locked = !o.locked;
            track(true);
        }
    }
    if (ui::row_button("##visible", 0, o.visible ? ui::Icon::Visible : ui::Icon::Hidden, o.visible ? "非表示" : "表示")) {
        o.visible = !o.visible;
        track(true);
    }
    if (renaming && ui::row_rename_input("##rename", &g.rename_text).finished) {
        g.renaming_material.clear();
        if (!g.rename_text.empty() && g.rename_text != name) {
            o.name = g.rename_text;
            track(true);
        }
    }
    ImGui::PopID();
}

// 「シーン」の行。押すと、右の設定の同じ名前のタブを開く
void scene_row(const SceneRow& row) {
    ImGui::PushID(row.label);
    ui::tree_toggle("##open", false, false);  // オブジェクトの行と、アイコンの場所をそろえる
    if (ui::icon_row(row.label, {row.icon, ui::color::text_weak, g.sel == row.which})) {
        select_scene(row.which);
    }
    ImGui::PopID();
}

// 一覧のオブジェクトの行。グループ・くり抜き・合体のまとまりは、タイムラインと同じ帯と線で見せる (12/23 ゆむさん)
void draw_object_rows(const std::vector<TreeRow>& list) {
    const std::unordered_map<std::string_view, const char*> badges = boolean_badges(g.eval);
    const TextAnimatorTable animators = text_animator_table(g.eval);
    std::vector<TreeLook::Row> looks;
    for (const TreeRow& row : list) looks.push_back({row.depth, &kind_style(object_kind(g.eval.objects[row.index]))});
    const TreeLook look(std::move(looks));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float x0 = ImGui::GetCursorScreenPos().x, x1 = x0 + ImGui::GetContentRegionAvail().x;
    const float step = ImGui::GetStyle().IndentSpacing, gap = ImGui::GetStyle().ItemSpacing.y;
    // 足した・視点で選んだ・名前を変え始めた物の行が、見えるように流す (もう見えていれば動かない)
    static std::string shown;
    const std::vector<std::string> picked = picked_ids();
    const std::string now = !g.renaming_material.empty() ? g.renaming_material : picked.empty() ? std::string{} : picked.back();
    const std::string reveal = now != shown && !picked.empty() ? picked.back() : std::string{};
    if (!reveal.empty()) request_frame();  // 流した後の絵は、次のフレームで出る
    shown = now;
    bool rename_shown = false;
    const std::vector<char> solo = g.solo ? solo_hidden(*g.solo, g.eval) : std::vector<char>(g.eval.objects.size(), 0);
    int hidden_depth = std::numeric_limits<int>::max();  // 隠している物の段。これより深い行も隠れている
    for (std::size_t at = 0; at < list.size(); ++at) {
        const TreeRow& row = list[at];
        Object& o = g.eval.objects[row.index];
        if (row.depth <= hidden_depth) hidden_depth = o.visible ? std::numeric_limits<int>::max() : row.depth;
        const bool hidden = hidden_depth != std::numeric_limits<int>::max();
        for (int i = 0; i < row.depth; ++i) ui::begin_indent();
        // 行の帯と線 (行の上下のすき間の半分ずつも塗って、つながって見せる)
        const float y = ImGui::GetCursorScreenPos().y, h = ui::row_height();
        const float top = std::floor(y - gap * 0.5f), bottom = std::floor(y + h + gap * 0.5f);
        for (const TreeLook::Band& b : look.bands[at]) dl->AddRectFilled(ImVec2(x0, top), ImVec2(x1, bottom), b.color);
        const bool toggle = row.has_children && g.outliner_query.empty();
        look.draw_guides(dl, at, x0, step, top, std::floor(y + h * 0.5f), bottom,
                         x0 + step * static_cast<float>(row.depth) + (toggle ? 0.0f : ui::icon_width() * 0.6f));
        const auto badge = badges.find(o.id);
        const auto anim = animators.find(o.id);
        object_row(o, row, badge != badges.end() ? badge->second : nullptr, anim != animators.end() ? anim->second.size() : 0,
                   hidden || row.context || solo[row.index], o.id == reveal);
        rename_shown = rename_shown || g.renaming_material == kRenameObject + o.id;
        for (int i = 0; i < row.depth; ++i) ui::end_indent();
    }
    if (g.renaming_material.starts_with(kRenameObject) && !rename_shown) g.renaming_material.clear();  // 行が無くなった (消した・閉じた)
}

// 何も無い所の右クリック
void area_menu() {
    if (!ui::begin_area_menu("##outliner_menu")) return;
    if (menu_command(Command::Add, kAddMenuHelp, true, "オブジェクトを追加")) open_add_menu();
    if (menu_command(Command::Paste, "コピーしたオブジェクトを追加します (別の 3Dシーンからも貼れます)")) paste_later();
    ui::end_menu();
}

// 検索中: 見出しは出さず、合った行だけ
void draw_found_rows(const SearchQuery& query) {
    const std::vector<TreeRow> list = outliner_rows();
    draw_object_rows(list);
    bool any = !list.empty();
    for (const SceneRow& row : scene_rows()) {
        const SearchText text(row.label, row.words);
        if (!query.match({&text})) continue;
        scene_row(row);
        any = true;
    }
    if (!any) ui::note("見つかりません");
}

}  // namespace

void draw_outliner() {
    drawn_frame = ImGui::GetFrameCount();
    // 上の 1 行は動かさない: 追加と検索
    if (ui::primary_button("##add", ui::Icon::Plus, "追加", kAddMenuHelp, key_text(Command::Add))) {
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        open_add_menu(ImVec2(mn.x, mx.y + ui::px(ui::space::xs)));
    }
    ImGui::SameLine(0.0f, ui::px(ui::space::s));
    ui::search_input("##find", &g.outliner_query, "検索", ImGui::GetContentRegionAvail().x);
    // 欄の外 (行を選んだ後など) でも、Esc で消す
    if (!g.outliner_query.empty() && g.place == place::kObjects && !g.popup_open && !g.typing && !g.dragging &&
        ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        g.outliner_query.clear();
    }
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    ImGui::BeginChild("##rows");
    if (const SearchQuery query(g.outliner_query); !query.empty()) {
        draw_found_rows(query);
    } else {
        if (g.renaming_material.starts_with(kRenameObject)) ui::open_next_section();
        if (ui::section("オブジェクト")) {
            if (g.eval.objects.empty()) ui::note("上の「追加」で、図形・ライト・カメラなどを足します");
            draw_object_rows(outliner_rows());
            std::string dropped;
            if (ui::drop_space("##drop_top", kDragObjects, "ここに置くと一番上へ", &dropped)) set_parent_later(split_ids(dropped), "");
        }
        if (ui::section("シーン")) {
            for (const SceneRow& row : scene_rows()) scene_row(row);
        }
    }
    // 何も無い所のクリックで、選択を外す (名前を打っていたら、打ち終わるだけ)
    if (const ImGuiIO& io = ImGui::GetIO(); ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                                            !io.KeyCtrl && !io.KeyShift && !g.typing) {
        deselect_objects();
    }
    area_menu();
    ImGui::EndChild();
}

}  // namespace scene3d::plugin::editor
