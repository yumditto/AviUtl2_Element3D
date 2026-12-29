// 左の一覧: 行・右クリックのメニュー・追加の道具 (docs/code-map.md)
#include "editor_internal.hpp"

#include <cstdio>
#include <cstring>

#include "scene3d/light.hpp"
#include "scene3d/object_edit.hpp"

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

}  // namespace

// 行の右クリックのメニュー (選んでいるものに対して。ダイアログの文字は複製・コピーできない)
void object_menu() {
    const bool shapes = !picked_shapes().empty();
    const char* text_help = "3Dテキスト (ダイアログの文字) は 1 つだけなので複製・コピーできません";
    add_object_menu();
    if (menu_command(Command::Duplicate, shapes ? nullptr : text_help, shapes)) duplicate_later();
    if (menu_command(Command::Copy, shapes ? nullptr : text_help, shapes)) copy_selection();
    if (menu_command(Command::Paste, "コピーしたオブジェクトを追加します (別の 3Dシーンからも貼れます)")) paste_later();
    if (const Object* o = picked_model(); o && ui::command("プリセットとして保存", nullptr, kSaveModelHelp)) save_model_preset_later(o->id);
    const std::vector<std::string> free = picked_unlocked();
    bool has_group = false, has_parent = false;
    for (const std::string& id : free) {
        const Object* o = find_object(g.eval, id);
        has_group |= o && is_group(*o);
        has_parent |= o && !o->parent.empty();
    }
    const char* locked_help = "ロック中は変更できません";
    if (menu_command(Command::Group, free.empty() ? locked_help : "選んだものを 1 つのグループにまとめます (見た目は変わりません)",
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
                    free.empty() ? locked_why : "今の時間で前と後ろの 2 つに分けます (名前・キーは同じ。3Dテキストは分けません)",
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
    if (!o.name.empty()) return o.name.c_str();
    if (o.id == kTextObjectId) return "3Dテキスト";
    if (is_boolean_group(o)) return "くり抜き・合体";
    return is_group(o) ? "グループ" : "(名前なし)";
}

const KindStyle& kind_style(ObjectKind kind) {
    static const KindStyle kSolid{ui::color::kind_solid, ui::color::kind_solid_picked, 0, "立体物"};
    static const KindStyle kCamera{ui::color::kind_camera, ui::color::kind_camera_picked, 0, "カメラ"};
    static const KindStyle kLight{ui::color::kind_light, ui::color::kind_light_picked, 0, "ライト"};
    static const KindStyle kGroup{ui::color::kind_group, ui::color::kind_group_picked, ui::color::kind_group_band, "グループ"};
    static const KindStyle kBoolean{ui::color::kind_boolean, ui::color::kind_boolean_picked, ui::color::kind_boolean_band,
                                    "くり抜き・合体"};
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

// 一覧の 1 行: 開く・閉じる・名前・表示・ロック。行をドラッグして別の行に落とすと、その子にする。
// badge: くり抜き・合体の中の形の組み合わせ方 (名前の右の端に出す。無ければ null)
void object_row(Object& o, float right, const TreeRow& row, const char* badge) {
    ImGui::PushID(o.id.c_str());
    const bool selected = is_picked(o.id);
    const char* name = object_label(o);
    const bool open = g.collapsed.count(o.id) == 0;
    if (ui::tree_toggle("##open", open, row.has_children)) {
        if (open) {
            g.collapsed.insert(o.id);
        } else {
            g.collapsed.erase(o.id);
        }
    }
    if (ui::list_item(name, selected, right, badge, ui::color::kind_boolean_picked)) click_select(o.id, true);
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
    if (badge) ui::help(badge_help(badge).c_str());
    if (ui::begin_item_menu("##menu")) {
        if (!selected) select_object(o.id);  // 選んでいない行なら、その行だけを選ぶ
        object_menu();
        ui::end_menu();
    }
    if (ui::icon_toggle("##visible", ui::Icon::Visible, o.visible,
                        o.visible ? "非表示" : "表示")) {
        o.visible = !o.visible;
        track(true);
    }
    if (ui::icon_toggle("##lock", ui::Icon::Lock, o.locked,
                        o.locked ? "ロック解除" : "ロック (エディタで変更できなくする。見た目は変わらない)")) {
        o.locked = !o.locked;
        track(true);
    }
    ImGui::PopID();
}

void scene_row(const char* label, Selection which) {
    if (ui::list_item(label, g.sel == which)) {
        g.sel = which;
        g.sel_id.clear();
        g.picked.clear();
    }
}

const char* const kShapeHelp[kBasicShapeKindCount] = {"幅・高さ・奥行きのある箱", "球 (大きさを変えると楕円体)",
                                                       "Y 軸に立つ円柱",          "先が上 (-Y) の円錐",
                                                       "両面の板",                "穴のあいた輪 (トーラス)",
                                                       "カットした宝石 (ブリリアント・ハートなど 10 種)", "六角柱の先がとがった結晶。本数を増やすと群晶 (クラスター)"};

const char* const kExtrudeHelp[kProfileKindCount] = {"長方形の板。角の丸めで角丸の板", "楕円・円の板",
                                                      "正多角形の板 (頂点の数を選べる)", "星の板 (角の数・内側の半径を選べる)",
                                                      "ハートの板", "自分で描いた形の板 (パスの窓で点とハンドルを描く)"};
const char* const kRevolveAddHelp = "描いた断面 (パス) を縦の軸のまわりに回した形 (つぼ・グラス・こま・リングなど)";
const char* const kSweepAddHelp = "描いた断面 (パス) を、描いたレール (正面の線) に沿わせた形 (管・リボン・線・枠など)";
const char* const kHelixAddHelp = "円のレールを何周も回りながら奥へ進む管 (バネの形)。スイープの「巻き数」「奥行き」で作ります";
const char* const kModelAddHelp = "glTF (.gltf / .glb)・OBJ・SVG を読み込みます。SVG は押し出して立体にします";
const char* const kBooleanAddHelp =
    "空のくり抜き・合体のグループ。一覧で中へドラッグした形を、一番上の形から順に引く・足す・重ねて 1 つの形にします";

const char* const kVolumeHelp[kVolumePresetCount] = {
    "立ちのぼる煙。物として置き、大きさ・濃さ・流れを変えられます",
    "もこもこした雲。物として置き、大きさ・濃さ・流れを変えられます",
};
const char* const kMotesHelp[kMotesPresetCount] = {
    "ライトの光に照らされて見えるほこり。光の筋の中に置くと、当たった粒だけが光ります",
    "またたきながら漂う、光る粒。ブルームや被写界深度 (玉ぼけ) と組み合わせると映えます",
    "揺れながら降る雪",
};
const char* const kTextAddHelp = "本体のダイアログの文字を 3D で置きます (1 つだけ)";
const char* const kTextAddedHelp = "3Dテキストはもう追加しています (ダイアログの文字は 1 つだけ)";

}  // namespace

// 追加するものの並び (「オブジェクトを追加」のメニューの中身。Shift+A では、これだけをマウスの所に開く)
void add_object_items() {
    if (ui::begin_submenu("図形")) {
        for (int k = 0; k < kBasicShapeKindCount; ++k) {
            const auto kind = static_cast<BasicShapeKind>(k);
            if (ui::command(shape_kind_label(kind), nullptr, kShapeHelp[k])) add_shape_later(kind);
        }
        ui::end_submenu();
    }
    if (ui::begin_submenu("ライト")) {
        for (int t = 0; t < kLightTypeCount; ++t) {
            const auto type = static_cast<LightType>(t);
            if (ui::command(light_type_label(type), nullptr, kLightHelp[t])) add_light_later(type);
        }
        ui::end_submenu();
    }
    if (ui::begin_submenu("煙・雲")) {
        for (int k = 0; k < kVolumePresetCount; ++k) {
            const auto preset = static_cast<VolumePreset>(k);
            if (ui::command(volume_preset_label(preset), nullptr, kVolumeHelp[k])) add_volume_later(preset);
        }
        ui::end_submenu();
    }
    if (ui::begin_submenu("浮遊物")) {
        for (int k = 0; k < kMotesPresetCount; ++k) {
            const auto preset = static_cast<MotesPreset>(k);
            if (ui::command(motes_preset_label(preset), nullptr, kMotesHelp[k])) add_motes_later(preset);
        }
        ui::end_submenu();
    }
    if (ui::begin_submenu("押し出し")) {
        for (int k = 0; k < kProfileKindCount; ++k) {
            const auto kind = static_cast<ProfileKind>(k);
            if (ui::command(profile_kind_label(kind), nullptr, kExtrudeHelp[k])) add_extrude_later(kind);
        }
        ui::end_submenu();
    }
    if (ui::command("カメラ", nullptr, kCameraAddHelp)) add_camera_later();
    if (ui::command("回転体", nullptr, kRevolveAddHelp)) add_revolve_later();
    if (ui::command("スイープ", nullptr, kSweepAddHelp)) add_sweep_later();
    if (ui::command("螺旋", nullptr, kHelixAddHelp)) add_helix_later();
    const bool has_text = find_object(g.scene, kTextObjectId) != nullptr;
    if (ui::command("3Dテキスト", nullptr, has_text ? kTextAddedHelp : kTextAddHelp, !has_text)) add_text_later();
    if (ui::command("モデル...", nullptr, kModelAddHelp)) add_model_later();
    if (ui::command("グループ", nullptr, "空のグループ (形の無い親)。一覧で中へドラッグしたものが一緒に動きます")) add_group_later();
    if (ui::command("くり抜き・合体", nullptr, kBooleanAddHelp)) add_group_later(true);
}

// 「オブジェクトを追加」のメニュー (一覧・視点の右クリック)
void add_object_menu() {
    if (!ui::begin_submenu("オブジェクトを追加")) return;
    add_object_items();
    ui::end_submenu();
}

namespace {

ui::ToolIcon shape_icon(BasicShapeKind kind) {
    switch (kind) {
        case BasicShapeKind::Box: return ui::ToolIcon::Box;
        case BasicShapeKind::Sphere: return ui::ToolIcon::Sphere;
        case BasicShapeKind::Cylinder: return ui::ToolIcon::Cylinder;
        case BasicShapeKind::Cone: return ui::ToolIcon::Cone;
        case BasicShapeKind::Plane: return ui::ToolIcon::Plane;
        case BasicShapeKind::Torus: return ui::ToolIcon::Torus;
        case BasicShapeKind::Gem: return ui::ToolIcon::Gem;
        case BasicShapeKind::Quartz: return ui::ToolIcon::Quartz;
    }
    return ui::ToolIcon::Box;
}

ui::ToolIcon profile_icon(ProfileKind kind) {
    return static_cast<ui::ToolIcon>(static_cast<int>(ui::ToolIcon::ExtrudeRectangle) + static_cast<int>(kind));
}

// 一覧の上の追加のアイコン: 図形 (左クリックで追加、右クリックで種類) と 3Dテキスト
void draw_add_tools() {
    static std::string shape_help;
    static BasicShapeKind help_kind = BasicShapeKind::Torus;
    if (shape_help.empty() || help_kind != g.tool_shape) {  // 説明は図形を変えたときだけ作る
        help_kind = g.tool_shape;
        shape_help = std::string(shape_kind_label(g.tool_shape)) + "を追加 (右クリックで図形を選ぶ)";
    }
    const int click = ui::tool_icon("##add_shape", shape_icon(g.tool_shape), shape_help.c_str());
    if (click == 1) add_shape_later(g.tool_shape);
    if (click == 2) ui::open_menu("##shape_kind");
    if (ui::begin_menu("##shape_kind")) {
        for (int k = 0; k < kBasicShapeKindCount; ++k) {
            const auto kind = static_cast<BasicShapeKind>(k);
            if (ui::menu_item(shape_kind_label(kind), kShapeHelp[k], kind == g.tool_shape)) g.tool_shape = kind;
        }
        ui::end_menu();
    }
    static std::string extrude_help;
    static ProfileKind help_profile = ProfileKind::Heart;
    if (extrude_help.empty() || help_profile != g.tool_profile) {
        help_profile = g.tool_profile;
        extrude_help = std::string(profile_kind_label(g.tool_profile)) + "の押し出しを追加 (右クリックで形を選ぶ)";
    }
    const int extrude_click =
        ui::tool_icon("##add_extrude", profile_icon(g.tool_profile), extrude_help.c_str(), true, true);
    if (extrude_click == 1) add_extrude_later(g.tool_profile);
    if (extrude_click == 2) ui::open_menu("##profile_kind");
    if (ui::begin_menu("##profile_kind")) {
        for (int k = 0; k < kProfileKindCount; ++k) {
            const auto kind = static_cast<ProfileKind>(k);
            if (ui::menu_item(profile_kind_label(kind), kExtrudeHelp[k], kind == g.tool_profile)) g.tool_profile = kind;
        }
        ui::end_menu();
    }
    if (ui::tool_icon("##add_revolve", ui::ToolIcon::Revolve, "回転体を追加", true, true) == 1) add_revolve_later();
    if (ui::tool_icon("##add_sweep", ui::ToolIcon::Sweep, "スイープを追加", true, true) == 1) add_sweep_later();
    static std::string light_help;
    static LightType help_light = LightType::Ambient;
    if (light_help.empty() || help_light != g.tool_light) {
        help_light = g.tool_light;
        light_help = std::string(light_type_label(g.tool_light)) + "を追加 (右クリックでライトを選ぶ)";
    }
    const int light_click = ui::tool_icon("##add_light", ui::ToolIcon::Light, light_help.c_str(), true, true);
    if (light_click == 1) add_light_later(g.tool_light);
    if (light_click == 2) ui::open_menu("##light_kind");
    if (ui::begin_menu("##light_kind")) {
        for (int t = 0; t < kLightTypeCount; ++t) {
            const auto type = static_cast<LightType>(t);
            if (ui::menu_item(light_type_label(type), kLightHelp[t], type == g.tool_light)) g.tool_light = type;
        }
        ui::end_menu();
    }
    static std::string volume_help;
    static VolumePreset help_volume = VolumePreset::Cloud;
    if (volume_help.empty() || help_volume != g.tool_volume) {
        help_volume = g.tool_volume;
        volume_help = std::string(volume_preset_label(g.tool_volume)) + "を追加 (右クリックで煙・雲を選ぶ)";
    }
    const int volume_click = ui::tool_icon("##add_volume", ui::ToolIcon::Cloud, volume_help.c_str(), true, true);
    if (volume_click == 1) add_volume_later(g.tool_volume);
    if (volume_click == 2) ui::open_menu("##volume_kind");
    if (ui::begin_menu("##volume_kind")) {
        for (int k = 0; k < kVolumePresetCount; ++k) {
            const auto preset = static_cast<VolumePreset>(k);
            if (ui::menu_item(volume_preset_label(preset), kVolumeHelp[k], preset == g.tool_volume)) g.tool_volume = preset;
        }
        ui::end_menu();
    }
    static std::string motes_help;
    static MotesPreset help_motes = MotesPreset::Snow;
    if (motes_help.empty() || help_motes != g.tool_motes) {
        help_motes = g.tool_motes;
        motes_help = std::string(motes_preset_label(g.tool_motes)) + "を追加 (右クリックで浮遊物を選ぶ)";
    }
    const int motes_click = ui::tool_icon("##add_motes", ui::ToolIcon::Motes, motes_help.c_str(), true, true);
    if (motes_click == 1) add_motes_later(g.tool_motes);
    if (motes_click == 2) ui::open_menu("##motes_kind");
    if (ui::begin_menu("##motes_kind")) {
        for (int k = 0; k < kMotesPresetCount; ++k) {
            const auto preset = static_cast<MotesPreset>(k);
            if (ui::menu_item(motes_preset_label(preset), kMotesHelp[k], preset == g.tool_motes)) g.tool_motes = preset;
        }
        ui::end_menu();
    }
    if (ui::tool_icon("##add_camera", ui::ToolIcon::Camera, "カメラを追加 (今の視点から。描画カメラになります)", true, true) == 1) {
        add_camera_later();
    }
    const bool has_text = find_object(g.scene, kTextObjectId) != nullptr;
    if (ui::tool_icon("##add_text", ui::ToolIcon::Text, has_text ? kTextAddedHelp : "3Dテキストを追加", !has_text, true) == 1) {
        add_text_later();
    }
    if (ui::tool_icon("##add_model", ui::ToolIcon::Model, "モデルを追加 (glTF・OBJ・SVG)", true, true) == 1) add_model_later();
}

// 一覧のオブジェクトの行。グループ・くり抜き・合体のまとまりは、タイムラインと同じ帯と線で見せる (12/23 ゆむさん)
void draw_object_rows(float right) {
    const std::vector<TreeRow> list = outliner_rows();
    const std::unordered_map<std::string_view, const char*> badges = boolean_badges(g.eval);
    std::vector<TreeLook::Row> looks;
    for (const TreeRow& row : list) {
        const Object& o = g.eval.objects[row.index];
        looks.push_back({row.depth, &kind_style(object_kind(o))});
        if (o.id == kTextObjectId) looks.push_back({row.depth + 1, nullptr});  // 文字アニメの行
    }
    const TreeLook look(std::move(looks));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float x0 = ImGui::GetCursorScreenPos().x, x1 = x0 + ImGui::GetContentRegionAvail().x;
    const float step = ImGui::GetStyle().IndentSpacing, gap = ImGui::GetStyle().ItemSpacing.y;
    std::size_t at = 0;
    // 次の行の帯と線を描く (行の上下のすき間の半分ずつも塗って、つながって見せる)。toggle: 三角のある行
    const auto back = [&](bool toggle) {
        const float y = ImGui::GetCursorScreenPos().y, h = ui::row_height();
        const float top = std::floor(y - gap * 0.5f), bottom = std::floor(y + h + gap * 0.5f);
        for (const TreeLook::Band& b : look.bands[at]) dl->AddRectFilled(ImVec2(x0, top), ImVec2(x1, bottom), b.color);
        const float left = x0 + step * static_cast<float>(look.rows[at].depth);
        look.draw_guides(dl, at, x0, step, top, std::floor(y + h * 0.5f), bottom, left + (toggle ? 0.0f : ui::icon_width() * 0.6f));
        ++at;
    };
    for (const TreeRow& row : list) {
        Object& o = g.eval.objects[row.index];
        for (int i = 0; i < row.depth; ++i) ui::begin_indent();
        back(row.has_children);
        const auto badge = badges.find(o.id);
        object_row(o, right, row, badge != badges.end() ? badge->second : nullptr);
        if (o.id == kTextObjectId) {
            ui::begin_indent();
            back(true);  // 三角の場所が無いので、線は名前の手前まで
            scene_row("文字アニメ", Selection::TextAnim);
            ui::end_indent();
        }
        for (int i = 0; i < row.depth; ++i) ui::end_indent();
    }
}

}  // namespace

void draw_outliner() {
    draw_add_tools();
    if (ui::section("オブジェクト")) {
        const float right = (ui::icon_width() + ui::px(ui::space::xs)) * 2.0f;
        if (g.eval.objects.empty()) ui::note("右クリック → オブジェクトを追加、または上のアイコンで追加");
        draw_object_rows(right);
        std::string dropped;
        if (ui::drop_space("##drop_top", kDragObjects, "ここに置くと一番上へ", &dropped)) set_parent_later(split_ids(dropped), "");
    }
    if (ui::section("シーン")) {
        scene_row("視点", Selection::Camera);
        scene_row("ライティング", Selection::Lighting);
        scene_row("環境", Selection::Environment);
        scene_row("霧", Selection::Fog);
        scene_row("効果", Selection::Effects);
        scene_row("コントロール", Selection::Controls);
        scene_row("設定", Selection::Settings);
    }
    // 何も無い所の右クリック
    if (ui::begin_area_menu("##outliner_menu")) {
        add_object_menu();
        if (menu_command(Command::Paste, "コピーしたオブジェクトを追加します (別の 3Dシーンからも貼れます)")) paste_later();
        ui::end_menu();
    }
}

}  // namespace scene3d::plugin::editor
