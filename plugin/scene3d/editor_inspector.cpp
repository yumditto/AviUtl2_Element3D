// 右の設定の入口 (左のタブ・一番上の行) と、オブジェクトに共通の設定 (ピボット・親・出す範囲・整列) (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "scene3d/object_edit.hpp"
#include "scene3d/scene_text.hpp"
#include "scene3d/text_anim_edit.hpp"

namespace scene3d::plugin::editor {

namespace {

//---------------------------------------------------------------------
//	画面: 右 (設定)
//---------------------------------------------------------------------
// 形 (グループは中身全体) の外接直方体 (オブジェクトの座標)。まだ無ければ nullopt。
// 自分の散布の写しは入れない (ピボットを合わせる相手は、元の 1 つ)
std::optional<text3d::Bounds> local_bounds(const std::string& id) {
    const Object* o = find_object(g.shown, id);
    if (!o) return std::nullopt;
    const text3d::Bounds b = body_of(g.shown, *o, false).bounds;
    if (same_vec3(b.min, b.max)) return std::nullopt;
    return b;
}

}  // namespace

// 「ピボットを中心へ」「ピボットを底へ」(形の外接直方体から。グループは中身全体)。set に新しいピボットを渡す
void pivot_buttons(const std::string& id, const std::function<void(Vec3)>& set) {
    const std::optional<text3d::Bounds> bounds = local_bounds(id);
    ui::prop_row("##pivot_tools");
    const float x = ImGui::GetCursorPosX();
    ui::begin_disabled(!bounds);
    if (ui::small_button("ピボットを中心へ", "形 (グループは中身全体) の外接直方体の中心へ (見た目は動かない)") && bounds) {
        set((bounds->min + bounds->max) * 0.5f);
        track(true);
    }
    ui::same_line_button("ピボットを底へ");
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), x));  // 入りきらず次の行へ送ったら、値の列から
    if (ui::small_button("ピボットを底へ", "形 (グループは中身全体) の底 (Y の一番下) の真ん中へ (見た目は動かない)") && bounds) {
        const text3d::Bounds& b = *bounds;
        set({(b.min.x + b.max.x) * 0.5f, b.max.y, (b.min.z + b.max.z) * 0.5f});
        track(true);
    }
    ui::end_disabled();
}

// 「親」: 選ぶと親と一緒に動く (見た目の場所は変えない。位置・回転・拡大率を親の座標に直す)
void parent_row(const std::string& id) {
    const Object* o = find_object(g.eval, id);
    if (!o) return;
    const Object* p = o->parent.empty() ? nullptr : find_object(g.eval, o->parent);
    ui::prop_row("親", "親と一緒に動きます。位置・回転・拡大率は親の座標になります (変えても見た目の場所は動きません)");
    if (!ui::begin_combo("##parent", p ? object_label(*p) : "なし")) return;
    if (ui::menu_item("なし", "一番上へ", !p) && p) set_parent_later({id}, "");
    for (const TreeRow& row : tree_rows(g.eval)) {  // 開いたときだけ作る
        const Object& c = g.eval.objects[row.index];
        if (!can_set_parent(g.eval, id, c.id)) continue;  // 自分と自分の中 (子・孫) は選べない
        std::string label;
        for (int i = 0; i < row.depth; ++i) label += "　";  // 一覧と同じ字下げ
        label += object_label(c);
        ImGui::PushID(c.id.c_str());
        if (ui::menu_item(label.c_str(), nullptr, p == &c) && p != &c) set_parent_later({id}, c.id);
        ImGui::PopID();
    }
    ui::end_combo();
}

namespace {

// 出す範囲 (M2-5。AE のイン・アウト)。キーは打てない (タイムラインのバーの端でも変えられる)
void draw_range_rows(Object& o) {
    const float frame = static_cast<float>(1.0 / edit_fps());
    float in = o.time_in;
    const float in_max = o.time_out >= 0.0f ? std::max(o.time_out - frame, 0.0f) : 100000.0f;
    const std::vector<std::string> one{o.id};
    if (num("始め", with_keys("この時間から出します (AE のイン点)。<{trim_start} で今の時間に。>始めにあるキーもついていきます"), &in,
            {0.01f, 0.0f, in_max, "%.2f", "秒"}, 0.0f)) {
        const float v = std::clamp(in, 0.0f, in_max);
        move_edge_keys(g.scene, one, static_cast<double>(o.time_in), static_cast<double>(v), key_tolerance());
        o.time_in = v;
    }
    bool has_out = o.time_out >= 0.0f;
    ui::prop_row("終わり", with_keys("この時間の前まで出します (AE のアウト点)。オフなら最後まで。<{trim_end} で今の時間に。>終わりにあるキーもついていきます"));
    ImGui::PushID("time_out");
    if (has_out) {
        float out = o.time_out;
        ui::reserve_right(ui::check_width());
        const ui::Edit e = ui::drag_number("##v", &out, {0.01f, o.time_in + frame, 100000.0f, "%.2f", "秒"}, o.time_in + frame);
        if (e.changed) {
            const float v = std::max(out, o.time_in + frame);
            move_edge_keys(g.scene, one, static_cast<double>(o.time_out), static_cast<double>(v), key_tolerance());
            o.time_out = v;
        }
        track(e);
        ImGui::SameLine();
    }
    const ui::Edit on = ui::check("##on", &has_out);
    if (on.changed) {
        o.time_out = has_out ? std::max(static_cast<float>(snap_time(g.time)), o.time_in + frame) : -1.0f;
    }
    track(on);
    ImGui::PopID();
}

// 一覧で選んだオブジェクト (ダイアログの文字のほか) の、タブ tab の中身。見出しの並びは UI_GUIDE の「右の設定のタブ」の表のとおり
void draw_object_inspector(Object& o, ObjectTab tab) {
    const bool locked = is_locked(g.eval, o), place = tab == ObjectTab::Place;
    if (place && ui::section("オブジェクト")) {
        ui::begin_disabled(locked);
        text_row("名前", "一覧に出る名前", &o.name);
        parent_row(o.id);
        ui::end_disabled();
        check("表示", is_group(o) ? "オフにすると中身も視点・本体に出しません" : "オフにすると視点にも本体にも出しません",
              &o.visible);
        check("ロック", is_group(o) ? "中身ごとエディタで変更できなくします (見た目は変わりません)"
                                    : "エディタで変更できなくします (見た目は変わりません)",
              &o.locked);
        ui::begin_disabled(locked);
        draw_range_rows(o);
        ui::end_disabled();
    }
    if (o.locked) {
        ui::note(place ? "ロック中 (「ロック」を外すと変更できます)" : "ロック中 (一覧でロック解除すると変更できます)");
    } else if (locked) {
        ui::note("親がロック中 (親のロックを外すと変更できます)");
    }
    if (place && is_group(o) && !o.boolean) {
        ui::note("グループ: 動かすと中身が一緒に動きます。一覧で行をこの行へドラッグすると中に入ります。");
    }
    ui::begin_disabled(locked);
    if (o.type == ObjectType::Light) {
        if (place && ui::section("位置・向き")) draw_light_place_section(o);
        if (tab == ObjectTab::Light) {
            if (ui::section("ライト")) draw_light_section(o);
            if ((o.light.type == LightType::Point || o.light.type == LightType::Spot) && ui::section("配光")) draw_light_profile_section(o);
        }
        if (tab == ObjectTab::Shadow && ui::section("影", true, o.light.casts_shadows && o.light.type != LightType::Ambient ? "落とす" : "なし")) {
            draw_light_shadow_section(o);
        }
        ui::end_disabled();
        return;
    }
    if (o.type == ObjectType::Camera) {
        if (place && ui::section("位置・向き")) draw_camera_place_section(o);
        if (tab == ObjectTab::Lens && ui::section("カメラ")) draw_camera_lens_section(o);
        if (tab == ObjectTab::Blur) {
            if (ui::section("被写界深度", true, on_off_summary(o.camera.dof))) draw_camera_focus_section(o);
            if (ui::section("ぼけの大きさ")) draw_camera_blur_section(o);
            if (ui::section("ぼけの形")) draw_camera_bokeh_section(o);
        }
        ui::end_disabled();
        return;
    }
    if (place && ui::section("位置・回転・大きさ")) {
        const std::string& id = o.id;
        vec3_key("位置", "ピボットの置き場所 (親の座標。親が無ければ X 右・Y 下・Z 奥)", &o.transform.position,
                 {1.0f, 0.0f, 0.0f, "%.1f"}, Vec3{0.0f, 0.0f, 0.0f}, id + ".position");
        vec3_key("回転", "X → Y → Z の順に回す角度", &o.transform.rotation, {0.5f, 0.0f, 0.0f, "%.1f", "°"},
                 Vec3{0.0f, 0.0f, 0.0f}, id + ".rotation");
        vec3_key("拡大率", "X・Y・Z の向きごとの大きさの倍率", &o.transform.scale, percent(0.5f, 0.0f, 100000.0f),
                 Vec3{1.0f, 1.0f, 1.0f}, id + ".scale");
        // ピボット: 変えても見た目の場所は動かさない (位置をずらす)
        Vec3 pivot = o.transform.pivot;
        if (vec3_key("ピボット", "回転・拡大縮小の中心 (オブジェクトの座標)。位置はピボットの置き場所です", &pivot,
                     {1.0f, 0.0f, 0.0f, "%.1f"}, Vec3{0.0f, 0.0f, 0.0f}, id + ".pivot")) {
            move_pivot_keep_place(o.transform, pivot);
        }
        Transform& t = o.transform;
        pivot_buttons(id, [&t](Vec3 p) { move_pivot_keep_place(t, p); });
    }
    if (o.type == ObjectType::Shape) {
        if (place && ui::section("形")) draw_shape_section(o);
        if (tab == ObjectTab::Material && ui::section("質感")) draw_shape_material_section(o);
    }
    if (is_scene_text(o)) {
        draw_scene_text_items(o, tab);
        if (place) {
            draw_text_pieces(o);
            draw_text_kerning(o);
        }
    }
    if (o.type == ObjectType::Volume) draw_volume_sections(o, tab);
    if (o.type == ObjectType::Motes) draw_motes_sections(o, tab);
    if (o.type == ObjectType::Model) draw_model_sections(o, tab);
    if (o.type == ObjectType::Extrude) draw_extrude_sections(o, tab);
    if (o.type == ObjectType::Revolve) draw_revolve_sections(o, tab);
    if (o.type == ObjectType::Sweep) draw_sweep_sections(o, tab);
    if (place) draw_text_part_section(o);
    // くり抜き・合体 (S6-6): グループのオン・オフと中の形の一覧 / 中の形の組み合わせ方
    if (const bool part = in_boolean(o); place && (part || is_group(o)) && ui::section("くり抜き・合体")) {
        if (part) draw_boolean_operand_section(o);
        if (is_group(o)) draw_boolean_group_section(o);
    }
    if (place && has_shape(o) && ui::section("影", true, shadow_summary(o.shadow))) draw_object_shadow_section(o.shadow);
    // くり抜き・合体のグループは、組み合わせた形全体に掛ける (M2-17)。ふつうのグループは散布だけ (M2-51)
    if (tab == ObjectTab::Modifier) draw_modifier_cards(o);
    if (tab == ObjectTab::TextAnim) draw_text_anim_cards(o);  // シーンの文字 (M2-81)
    ui::end_disabled();
}

//---------------------------------------------------------------------
//	整列 (2 つ以上選んでいるとき)
//---------------------------------------------------------------------
struct AlignItem {
    std::string id;
    bool text = false;
    Body body;
    text3d::Mat3 parent;
    bool movable = false;  // ロック中・ダイアログで動かす値 (トラックバーに移動) なら動かさない (基準にはなる)
};

std::vector<AlignItem> align_items() {
    std::vector<AlignItem> items;
    // 親と子を一緒に選んでいたら親だけ (子は親と一緒に動く)
    for (const std::string& id : topmost(g.eval, picked_ids())) {
        const bool text = id == kTextObjectId;
        if (text && !g.has_look) continue;
        const Scene& sc = text ? g.shown : g.eval;
        const Object* o = find_object(sc, id);
        const Object* slot = find_object(g.eval, id);
        if (!o || !slot) continue;
        bool movable = !is_locked(g.eval, *slot);
        if (text) movable = movable && (g.text_moving & kPlacePosition) == 0 && same_vec3(o->transform.pivot, g.text_pivot_host);
        items.push_back({id, text, body_of(sc, *o), parent_linear(sc, *o), movable});
    }
    return items;
}

// 物ごとに axis の向きへ (ワールドで) 動かす
void move_items(const std::vector<AlignItem>& items, int axis, const std::vector<float>& offsets) {
    bool scene_moved = false, text_moved = false, blocked = false;
    for (std::size_t i = 0; i < items.size() && i < offsets.size(); ++i) {
        if (std::abs(offsets[i]) < 1e-4f) continue;
        const AlignItem& it = items[i];
        if (!it.movable) {
            blocked = true;
            continue;
        }
        Object* o = it.text ? shown_text() : eval_object(it.id);
        if (!o) continue;
        Vec3 w{0.0f, 0.0f, 0.0f};
        (axis == 0 ? w.x : axis == 1 ? w.y : w.z) = offsets[i];
        o->transform.position = o->transform.position + world_to_parent(it.parent, w);
        if (it.text) {
            g.look.transform.position = o->transform.position;
            text_moved = true;
        } else {
            g.edited = true;
            scene_moved = true;
        }
        g.view_dirty = true;
    }
    if (scene_moved) {
        if (text_moved) g.pending_place |= kPlacePosition;
        g.pending_commit = true;
    } else if (text_moved) {
        // 文字の配置だけ: 確定でダイアログへ書く (エディタの元に戻すの履歴にも積む)
        g.pending_place |= kPlacePosition;
        g.pending_commit = true;
    }
    if (blocked) notify(L"ロック中のオブジェクトと、ダイアログで動かす値の 3Dテキストは動かしていません");
}

void align_axis(int axis, AlignEdge edge) {
    const std::vector<AlignItem> items = align_items();
    if (items.size() < 2) return;
    std::vector<text3d::Bounds> boxes;
    for (const AlignItem& it : items) boxes.push_back(world_bounds(it.body));
    const std::optional<std::size_t> anchor = g.align_to_active ? std::optional<std::size_t>(items.size() - 1) : std::nullopt;
    move_items(items, axis, align_offsets(boxes, axis, edge, anchor));
}

void distribute_axis(int axis) {
    const std::vector<AlignItem> items = align_items();
    if (items.size() < 3) return;
    std::vector<text3d::Bounds> boxes;
    for (const AlignItem& it : items) boxes.push_back(world_bounds(it.body));
    move_items(items, axis, distribute_offsets(boxes, axis, g.spacing));
}

void draw_align_section(std::size_t count) {
    const std::vector<std::string> ids = picked_ids();
    const bool texts = std::count_if(ids.begin(), ids.end(), [](const std::string& id) {
                           const Object* o = find_object(g.eval, id);
                           return o && o->type == ObjectType::Text;
                       }) >= 2;
    const Object* last = ids.empty() ? nullptr : find_object(g.eval, ids.back());
    ui::note((std::to_string(count) + " 個を選択中 (下の設定は最後に選んだもの)").c_str());
    if (texts && last && last->type == ObjectType::Text) ui::note("文字の項目は、選んだ文字のすべてに入ります");
    if (!ui::section("整列")) return;
    static const char* const kBase[] = {"選択範囲", "最後に選んだもの"};
    int base = g.align_to_active ? 1 : 0;
    ui::prop_row("基準", "揃える位置を、選んだもの全体の範囲で決めるか、最後に選んだものに合わせるか");
    if (ui::combo("##align_base", &base, kBase, 2).changed) g.align_to_active = base == 1;
    static const char* const kRows[3] = {"X 揃え", "Y 揃え", "Z 揃え"};
    static const char* const kRowHelp[3] = {"左右の位置を揃えます (形の外接直方体の端・中心)",
                                            "上下の位置を揃えます (形の外接直方体の端・中心)",
                                            "奥行きの位置を揃えます (形の外接直方体の端・中心)"};
    static const char* const kEdges[3][3] = {{"左", "中央", "右"}, {"上", "中央", "下"}, {"手前", "中央", "奥"}};
    static const char* const kEdgeHelp[3][3] = {{"左端を揃えます", "中心を揃えます", "右端を揃えます"},
                                                {"上端を揃えます", "中心を揃えます", "下端を揃えます"},
                                                {"手前の端を揃えます", "中心を揃えます", "奥の端を揃えます"}};
    constexpr AlignEdge kEdgeOf[3] = {AlignEdge::Min, AlignEdge::Center, AlignEdge::Max};
    for (int axis = 0; axis < 3; ++axis) {
        ImGui::PushID(axis);
        ui::prop_row(kRows[axis], kRowHelp[axis]);
        for (int e = 0; e < 3; ++e) {
            if (e > 0) ImGui::SameLine();
            if (ui::small_button(kEdges[axis][e], kEdgeHelp[axis][e])) align_axis(axis, kEdgeOf[e]);
        }
        ImGui::PopID();
    }
    static const char* const kSpacing[] = {"中心", "隙間"};
    int sp = g.spacing == Spacing::Gaps ? 1 : 0;
    ui::prop_row("間隔", "等間隔にするとき、中心の間を同じにするか、隣どうしの隙間 (形の外接直方体の間) を同じにするか");
    if (ui::combo("##spacing", &sp, kSpacing, 2).changed) g.spacing = sp == 1 ? Spacing::Gaps : Spacing::Centers;
    const bool enough = count >= 3;
    ui::prop_row("等間隔", "並んだ順に、両端のオブジェクトの間へ等間隔に並べます (両端は動かしません)");
    ui::begin_disabled(!enough);
    static const char* const kAxis[3] = {"X", "Y", "Z"};
    static const char* const kAxisHelp[3] = {"左右に等間隔", "上下に等間隔", "奥行きに等間隔"};
    for (int axis = 0; axis < 3; ++axis) {
        if (axis > 0) ImGui::SameLine();
        ImGui::PushID(axis);
        if (ui::small_button(kAxis[axis], enough ? kAxisHelp[axis] : "3 つ以上選ぶと使えます")) distribute_axis(axis);
        ImGui::PopID();
    }
    ui::end_disabled();
}

//---------------------------------------------------------------------
//	左のタブと、一番上の行 (M2-67)
//---------------------------------------------------------------------
ui::Icon tab_icon(ObjectTab tab) {
    switch (tab) {
        case ObjectTab::Place: return ui::Icon::Shape;
        case ObjectTab::Material:
        case ObjectTab::Look: return ui::Icon::Material;
        case ObjectTab::Modifier: return ui::Icon::Modifier;
        case ObjectTab::TextAnim: return ui::Icon::TextAnim;
        case ObjectTab::Effect: return ui::Icon::Effect;
        case ObjectTab::Light: return ui::Icon::LightPoint;
        case ObjectTab::Shadow: return ui::Icon::Shadow;
        case ObjectTab::Lens: return ui::Icon::Camera;
        case ObjectTab::Blur: return ui::Icon::Blur;
    }
    return ui::Icon::Shape;
}

// 区画の左端の列にタブを並べる。押されたら true
bool tab_column(int* cur, const std::vector<ui::TabItem>& items) {
    const float w = std::floor(ui::px(ui::kInspectorTabs)), h = ImGui::GetContentRegionAvail().y, pad = ui::px(ui::space::s), gap = ImGui::GetStyle().ItemSpacing.y;
    const float button = tool_button_size(h, static_cast<int>(items.size()), gap, pad * 2.0f, std::floor(ui::px(ui::kIconButton)), ui::px(ui::kToolButtonMin));
    ui::begin_strip("##tabs", ImVec2(w, h), ui::color::panel_dark);
    ImGui::SetCursorPos(ImVec2(std::floor((w - button) * 0.5f), pad));
    const bool changed = ui::vertical_tabs("##tab", cur, items.data(), static_cast<int>(items.size()), button);
    ui::end_strip();
    return changed;
}

// オブジェクトのタブ。覚えるのは押したタブだけ (作業ごと)。選んだ物に無ければ、覚えたまま一番上を出す
ObjectTab object_tab_column(const Object& o) {
    ObjectTab& wanted = g.arrange.now().object_tab;
    if (g.anim_reveal && o.type == ObjectType::Text) wanted = ObjectTab::TextAnim;  // タイムラインの文字アニメの行が押された
    if (g.text_reveal && o.type == ObjectType::Text) wanted = ObjectTab::Place;     // 視点の文字がダブルクリックされた
    ObjectTab now = shown_tab(o.type, wanted);
    std::vector<ui::TabItem> items;
    int cur = 0;
    for (const ObjectTab t : object_tabs(o.type)) {
        if (t == now) cur = static_cast<int>(items.size());
        items.push_back({tab_icon(t), object_tab_label(o.type, t)});
    }
    if (tab_column(&cur, items)) wanted = now = object_tabs(o.type)[static_cast<std::size_t>(cur)];
    return now;
}

// シーンのタブは、一覧の「シーン」の行 (g.sel) そのもの
const SceneRow& scene_tab_column() {
    const std::span<const SceneRow> tabs = scene_tabs();
    std::vector<ui::TabItem> items;
    int cur = 0;
    for (const SceneRow& t : tabs) {
        if (t.which == g.sel) cur = static_cast<int>(items.size());
        items.push_back({t.icon, t.label});
    }
    if (tab_column(&cur, items)) select_scene(tabs[static_cast<std::size_t>(cur)].which);
    return tabs[static_cast<std::size_t>(cur)];
}

const std::string kRenameTitle = "t:";  // 一番上の行で名前を変えている印 (g.renaming_material) の先頭

// 一番上の行。key: 名前を変えられる物の id (変えられなければ空)、locked: ロック中。名前を変えたら、新しい名前を返す
std::optional<std::string> title_line(ui::TitleRow row, const std::string& key, bool locked = false) {
    if (g.renaming_material.starts_with(kRenameTitle) && g.renaming_material != kRenameTitle + key) g.renaming_material.clear();  // 別の物を選んだ
    const bool renaming = !key.empty() && g.renaming_material == kRenameTitle + key;
    const std::string name = row.name;
    std::string help_text;
    if (!key.empty()) help_text = name + (locked ? "\nロック中は変更できません" : "\nダブルクリックで名前を変更");
    row.name_help = key.empty() ? nullptr : help_text.c_str();
    if (renaming) row.rename = &g.rename_text;
    const ui::TitleResult r = ui::title_row("##title", row);
    if (r.double_clicked && !key.empty() && !locked) {
        g.renaming_material = kRenameTitle + key;
        g.rename_text = name;
        request_frame();
    }
    if (!renaming || !r.rename.finished) return std::nullopt;
    g.renaming_material.clear();
    if (g.rename_text.empty() || g.rename_text == name) return std::nullopt;
    return g.rename_text;
}

// カードを積むタブ (モディファイア・文字アニメ) の「追加」のボタンとメニュー。at: ボタンの左上
void add_card_button(Object& o, ObjectTab tab, ImVec2 at, float width) {
    const bool anim = tab == ObjectTab::TextAnim;
    static_assert(kMaxTextAnimators == 4, "下の説明の数と合わせる");
    const char* why = nullptr;
    if (is_locked(g.eval, o)) {
        why = "ロック中は追加できません";
    } else if (anim && static_cast<int>(text_animators_of(g.eval, o.id).size()) >= kMaxTextAnimators) {
        why = "文字アニメは 1 つの文字に 4 つまでです";
    } else if (!anim && o.id == kTextObjectId && !g.has_look) {
        why = "本体のプレビューにこのオブジェクトが一度表示されると、追加できます";
    }
    ImGui::SetCursorScreenPos(at);
    ui::begin_disabled(why);
    const bool pressed = ui::primary_button("##add_card", ui::Icon::Plus, "追加",
                                            why    ? why
                                            : anim ? o.id == kTextObjectId ? "文字を 1 文字ずつ動かします。上から順に重ねてかかります (ダイアログの文字アニメはその前)"
                                                                           : "文字を 1 文字ずつ動かします。上から順に重ねてかかります"
                                                   : "種類を選んで追加します。上から順に掛かります");
    ui::end_disabled();
    if (pressed) ui::open_menu("##add_card_menu");
    if (!ui::begin_entry_menu("##add_card_menu", ImVec2(at.x + width, at.y + ImGui::GetFrameHeight() + ui::px(ui::space::xs)))) return;
    if (anim) {
        add_text_anim_menu(o);
    } else {
        add_modifier_menu(o);
    }
    ui::end_menu();
}

void object_title(Object& o, ObjectTab tab) {
    const std::string name = object_label(o);
    ui::TitleRow row{object_icon(o), kind_style(object_kind(o)).icon, name.c_str(), object_kind_label(o)};
    const bool cards = tab == ObjectTab::Modifier || tab == ObjectTab::TextAnim;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float right = at.x + ImGui::GetContentRegionAvail().x;
    if (cards) {  // 右端は、種類の名前の代わりに「追加」のボタン
        row.kind = "";
        row.reserve = ui::primary_button_width("追加");
    }
    if (o.id == kTextObjectId) {
        if (name == row.kind) row.kind = "";  // 名前を付けていなければ同じ言葉 (長いので、並べると名前が切れる)
        row.mark_help = with_keys("ここで変えた値はダイアログにも書きます (<{undo} でも>本体の「元に戻す」でも戻せます)。ダイアログの文字アニメは、ダイアログで変えます");
    }
    if (std::optional<std::string> renamed = title_line(row, o.id, is_locked(g.eval, o))) {
        o.name = std::move(*renamed);
        track(true);
    }
    if (cards) add_card_button(o, tab, ImVec2(right - row.reserve, at.y), row.reserve);
}

void scene_title(const SceneRow& tab) {
    const bool overview = tab.which == Selection::None;
    const std::string summary = overview ? scene_summary() : "シーン";
    title_line({tab.icon, ui::color::text_weak, overview ? "シーン" : tab.label, summary.c_str()}, {});
}

// 質感・プリセット (下の区画の一覧で選んだもの)
void material_title() {
    if (g.sel == Selection::Preset) {
        const std::optional<Material> m = preset_material_of(g.sel_preset);
        if (!m) return;
        const PresetItemPtr item = find_user_preset(g.sel_preset);
        const std::string kind = !item ? "プリセット" : is_preset_file(*item) ? std::string("プリセット・") + kUserPresetMark : "PBR セット";
        title_line({ui::Icon::Material, ui::color::text_weak, m->name.c_str(), kind.c_str()}, {});
        return;
    }
    Material* m = eval_material(g.sel_material);
    if (!m) return;
    const int users = material_users(m->id);
    const std::string kind = users > 0 ? "質感・使用中 " + std::to_string(users) + " か所" : "質感・未使用";
    if (std::optional<std::string> renamed = title_line({ui::Icon::Material, ui::color::text_weak, m->name.c_str(), kind.c_str()}, m->id)) {
        m->name = std::move(*renamed);
        track(true);
    }
}

void draw_scene_tab(Selection which) {
    switch (which) {
        case Selection::Camera: draw_camera_inspector(); return;
        case Selection::Lighting: draw_lighting_inspector(); return;
        case Selection::Environment: draw_environment_inspector(); return;
        case Selection::Fog: draw_fog_inspector(); return;
        case Selection::Effects: draw_effects_inspector(); return;
        case Selection::Controls: draw_controls_inspector(); return;
        case Selection::Settings: draw_settings_inspector(); return;
        default: draw_scene_overview(); return;
    }
}

}  // namespace

// 左にタブの列、右に一番上の行 (動かない) とタブの中身。中身の窓はタブごとに分けて、流した場所をそれぞれ覚える
void draw_inspector() {
    const bool text = g.sel == Selection::Text, picked = text || g.sel == Selection::Object;
    const bool material = g.sel == Selection::Material || g.sel == Selection::Preset;
    Object* o = picked ? eval_object(text ? std::string_view(kTextObjectId) : std::string_view(g.sel_id)) : nullptr;
    ObjectTab tab = ObjectTab::Place;
    const SceneRow* scene = nullptr;
    std::string body = "##body_";
    if (o) {
        tab = object_tab_column(*o);
        body += object_tab_label(o->type, tab);
    } else if (!picked && !material) {
        scene = &scene_tab_column();
        body += scene->label;
    }
    if (o || scene) ImGui::SameLine(0.0f, 0.0f);
    ui::begin_strip("##main", ImVec2(0.0f, 0.0f), ui::color::panel);
    ui::begin_title_area();
    if (o) object_title(*o, tab);
    if (scene) scene_title(*scene);
    if (material) material_title();
    ui::end_title_area();
    ui::begin_scroll_body(body.c_str());
    if (o) {
        if (const std::size_t n = picked_ids().size(); n >= 2) draw_align_section(n);
        if (text) {
            draw_text_inspector(tab);
        } else {
            draw_object_inspector(*o, tab);
        }
    } else if (scene) {
        draw_scene_tab(scene->which);
    } else if (material) {
        if (g.sel == Selection::Material) {
            draw_material_inspector();
        } else {
            draw_preset_inspector();
        }
    } else {
        ui::note(text ? "3Dテキスト (ダイアログ) はありません (一覧の「追加」から追加できます)" : "選択中のオブジェクトはありません");
    }
    ui::end_scroll_body();
    ui::end_strip();
    flush_text_items();
    g.card_delete = false;  // 消す相手のカードを出していなかった
    g.text_reveal = false;  // 文字の欄を出していなかった (本体がまだ描いていないダイアログの文字)
}

}  // namespace scene3d::plugin::editor
