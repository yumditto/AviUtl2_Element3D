// 右の設定: モディファイア (変形・くり抜き・合体・散布) (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "scene3d/object_edit.hpp"
#include "scene3d/scatter_surface.hpp"
#include "scene3d/scene_copies.hpp"

namespace scene3d::plugin::editor {

namespace {

//---------------------------------------------------------------------
//	変形 (S6-5)
//---------------------------------------------------------------------
const char* deform_type_help(DeformType type) {
    switch (type) {
    case DeformType::Bend: return "軸に沿って弧に曲げます (アーチ・リング)";
    case DeformType::Twist: return "軸のまわりにねじります";
    case DeformType::Taper: return "軸に沿って先を細く (太く) します";
    case DeformType::Wave: return "軸に沿って波のようにうねらせます";
    case DeformType::Noise: return "ノイズの模様に沿って表面をでこぼこにします (岩・溶けた形)";
    case DeformType::Boolean: return "ほかの形で、ここまでの形をくり抜く・足す・重なった所だけ残す";
    case DeformType::Scatter: return "ここまでの形の写しを、範囲の中に大量に並べます (草・岩・木・星)";
    }
    return "";
}

// 向き (曲げ・波打ち) の説明。軸ごとに 0 度・90 度の向きが違う (deform_frame)
const char* deform_direction_help(DeformAxis axis) {
    switch (axis) {
    case DeformAxis::X: return "曲がる・ずれる向き。0 = 上、90 = 奥、180 = 下、-90 = 手前";
    case DeformAxis::Y: return "曲がる・ずれる向き。0 = 右、90 = 奥、180 = 左、-90 = 手前";
    case DeformAxis::Z: return "曲がる・ずれる向き。0 = 上、90 = 右、180 = 下、-90 = 左";
    }
    return "";
}

const char* const kBooleanOpLabels[kBooleanOpCount] = {"引く", "足す", "重なり"};

// くり抜き・合体のモディファイア (M2-46) を足す: 新しい図形。すぐに動かせるように、くり抜く形を選ぶ
void add_boolean_shape_later(const std::string& host, BasicShapeKind kind) {
    later([host, kind] {
        const Object* o = find_object(g.eval, host);
        if (!o) return;
        const std::string tool = add_boolean_shape(g.scene, host, kind, BooleanOp::Subtract, body_of(g.eval, *o, false).bounds);
        if (tool.empty()) return;
        g.collapsed.erase(host);  // 入れた先を開いて見せる
        select_object(tool);
        structure_changed();
    });
}
// ほかのオブジェクトを使う (見た目の場所を保って、host の中へ移す)
void add_boolean_object_later(const std::string& host, const std::string& tool) {
    later([host, tool] {
        const bool added = hierarchy_op(
            [&](Scene& s) { return !add_boolean_object(s, host, tool, BooleanOp::Subtract, g.time, host_controls()).empty(); });
        if (!added) return;
        g.collapsed.erase(host);
        select_object(tool);
    });
}

// prefix で始まる値にキーがあるか
bool has_keys_under(const std::string& prefix) {
    return std::any_of(g.scene.animation.begin(), g.scene.animation.end(),
                       [&](const Track& t) { return !t.keys.empty() && t.target.rfind(prefix, 0) == 0; });
}

// くり抜き・合体に使う形 o の注意 (隠れている・閉じていない・重なっていない)。d: o を使う段
void boolean_tool_notes(const Object& o, const Deformer& d) {
    if (!o.visible || !o.in_range) {
        ui::note(o.visible ? "出す範囲の外なので、今は組み合わせていません" : "「表示」がオフなので、組み合わせていません");
        return;
    }
    const StackRoot root = stack_root(g.eval, o);
    const std::shared_ptr<const BooleanShapes> res = g.worker && root.object ? g.worker->boolean(root.object->id) : nullptr;
    if (!res) return;
    if (!res->is_closed(o.id)) {
        ui::warn("閉じた立体ではないので組み合わせに使えません (そのまま出します)");
        return;
    }
    const std::shared_ptr<const BuiltShape>* part = res->find(o.id);
    if (d.enabled && d.op == BooleanOp::Subtract && part && *part && (*part)->mesh && (*part)->mesh->empty()) {
        ui::note("元の形と重なっていないので、くり抜かれていません");
    }
}

// くり抜き・合体のモディファイアの中身
void draw_boolean_modifier(Deformer& d, const Object* tool) {
    combo_enum("組み合わせ方", "ここまでの形との組み合わせ方。引く = くり抜く、足す = 合体、重なり = 重なった所だけ残す", &d.op,
               kBooleanOpLabels, kBooleanOpCount);
    if (!tool) return;
    ui::prop_row("形", "組み合わせる形。一覧ではこのオブジェクトの中にあります。場所・大きさ・質感 (切り口の質感) はこの形の設定で変えます");
    if (ui::button(object_label(*tool), "この形を選びます")) later([id = tool->id] { select_object(id); });
    boolean_tool_notes(*tool, d);
}

// くり抜き・合体のモディファイアの結果と注意 (一番下に出す)
void draw_modifier_result(const Object& o) {
    const std::vector<BooleanStep> steps = boolean_steps(g.eval, o);
    if (steps.empty()) return;
    std::vector<std::string> parts;  // 組み合わせに使う形 (グループなら中の形も)
    for (const BooleanStep& s : steps) parts.push_back(s.tool->id);
    for (const Object* x : boolean_operands(g.eval.objects, o)) parts.push_back(x->id);
    parts = with_descendants(g.eval, parts);
    bool moving = std::any_of(parts.begin(), parts.end(), [](const std::string& id) { return has_keys_under(id + "."); });
    for (std::size_t i = 0; i < steps.back().index && !moving; ++i) moving = has_keys_under(o.id + ".deform." + o.deforms[i].id + ".");
    if (moving) ui::note("くり抜き・合体に使う形か、それより上の変形にキーがあるので、動いている間は形を計算し直します (重くなります)。");
    const StackRoot root = stack_root(g.eval, o);
    const std::shared_ptr<const BooleanShapes> res = g.worker && root.object ? g.worker->boolean(root.object->id) : nullptr;
    if (!res) return;
    if (!res->is_closed(o.id)) ui::warn("閉じた立体ではないので、くり抜き・合体を使えません (組み合わせずにそのまま出します)");
    if (!res->ok || root.object->id != o.id) return;
    char buf[96];
    std::snprintf(buf, sizeof(buf), "三角形 %zu・組み合わせ %.1f ms", res->triangles, res->build_ms);
    ui::note(buf);
}

// 散布の結果: 置けた写しの数と、描く三角形の合計 (組み合わせた形は中の形の分も)
struct ScatterTotal {
    std::size_t copies = 0, triangles = 0;
    std::size_t preview_copies = 0, preview_triangles = 0;  // 「プレビューの数」(M2-53) で減らした分
    std::size_t scene_triangles = 0;  // シーンの散布全部の分
    bool shapes = false;              // 並べる形がある
    bool cut = false;                 // 散布の中の散布が多すぎて切った
};
ScatterTotal scatter_total(const Object& host) {
    ScatterTotal t;
    const SceneIds ids(g.eval);
    SceneCopies scattered(g.eval, worker_shape, &ids);
    const bool group = is_plain_group(host);
    for (const Object& x : g.eval.objects) {
        if (!g.worker || !has_shape(x) || !is_visible(g.eval, x, &ids)) continue;
        const std::shared_ptr<const BuiltShape> shape = g.worker->shape(x.id);
        if (!shape || !shape->mesh || shape->mesh->empty()) continue;
        const std::shared_ptr<const CopyList> copies = scattered.get_all(x, *shape->mesh);
        const bool cut = scattered.cut();
        if (!copies) continue;
        const std::size_t triangles = copies->items.size() * shape->mesh->triangle_count;
        t.scene_triangles += triangles;
        const Object* root = stack_root(g.eval, x, &ids).object;
        if (group ? !is_ancestor(g.eval, host.id, x.id) : (root ? root : &x)->id != host.id) continue;
        t.shapes = true;
        t.triangles += triangles;
        if (const auto shown = scattered.get(x, *shape->mesh)) t.preview_triangles += shown->items.size() * shape->mesh->triangle_count;
        t.cut = t.cut || cut;
    }
    if (t.shapes) {
        t.copies = scattered.placed(host);
        const Deformer* step = scatter_step(host);
        t.preview_copies = step ? preview_copy_count(step->scatter.preview, t.copies) : t.copies;
    }
    return t;
}

// 散布で置く面 (M2-50): 一覧から選ぶ。置けないものは薄くして理由を出す
void scatter_surface_row(const Object& o, ScatterSettings& s) {
    const Object* now = find_object(g.eval, s.surface);
    ui::prop_row("置く面", "写しを置くオブジェクト。グループなら、中の見えている形全部に置きます。表示をオフにしても置けます");
    if (!ui::begin_combo("##scatter_surface", now ? object_label(*now) : "未選択")) return;
    const Object* host = find_object(g.eval, o.id);
    const SceneIds ids(g.eval);
    bool changed = false;
    for (const TreeRow& row : tree_rows(g.eval)) {  // 開いたときだけ作る
        const Object& x = g.eval.objects[row.index];
        if (x.id == o.id || !(has_shape(x) || is_group(x))) continue;
        std::string name;
        for (int i = 0; i < row.depth; ++i) name += "　";  // 一覧と同じ字下げ
        name += object_label(x);
        const bool usable = host && can_scatter_on(g.eval, *host, x, &ids);
        ImGui::PushID(x.id.c_str());
        ui::begin_disabled(!usable);
        if (ui::menu_item(name.c_str(), usable ? nullptr : "散布したものと、このオブジェクトの中のもの・くり抜き・合体に使っている形には置けません", now == &x) && now != &x) {
            s.surface = x.id;
            changed = true;
        }
        ui::end_disabled();
        ImGui::PopID();
    }
    ui::end_combo();
    if (changed) track(true);
}

// 散布で、表面に置くときの設定 (M2-50)
void draw_scatter_surface(const Object& o, ScatterSettings& s, const ScatterSettings& r, const std::string& key) {
    static const char* const kFacings[kSurfaceFacingCount] = {surface_facing_label(SurfaceFacing::All), surface_facing_label(SurfaceFacing::Up),
                                                              surface_facing_label(SurfaceFacing::Front)};
    static const char* const kContacts[kSurfaceContactCount] = {
        surface_contact_label(SurfaceContact::Bottom), surface_contact_label(SurfaceContact::Back), surface_contact_label(SurfaceContact::Pivot)};
    scatter_surface_row(o, s);
    combo_enum("面の向き", "上 = 上を向いた面 (地面・岩の上)、正面 = 置く面のオブジェクトの正面 (文字の前面)、すべて = 全部の面", &s.facing, kFacings,
               kSurfaceFacingCount);
    const bool limited = s.facing != SurfaceFacing::All;
    ui::begin_disabled(!limited);
    num_key("傾きの上限", unless(limited, "「面の向き」が「すべて」のときは使いません", "「面の向き」から、この角度まで傾いた面に置きます"), &s.slope,
            ui::Num{0.5f, 0.0f, 180.0f, "%.1f", "°"}.use(0.0f, 180.0f), r.slope, key + "slope");
    ui::end_disabled();
    num_key("面に沿わせる", "100% で面に垂直に立てます。0% では、傾いた面でもまっすぐ上に立てます", &s.align, {0.5f, 0.0f, 100.0f, "%.0f", "%"}, r.align,
            key + "align");
    combo_enum("付ける所", "写しのどこを面に付けるか。底 = 面に立てる、背面 = 面に貼る (平らな星や文字)、ピボット = ピボットを面の上に置く", &s.contact, kContacts,
               kSurfaceContactCount);
    num_key("面からの高さ", "面から離す距離。負の値で埋めます", &s.lift, {0.5f, -100000.0f, 100000.0f, "%.1f", "px"}, r.lift, key + "lift");
}

// グループの散布で、中の物の並べ方 (M2-51)
void draw_scatter_group(const Object& o, ScatterSettings& s) {
    static const char* const kWays[] = {"まとめる", "混ぜる"};
    int way = s.mix ? 1 : 0;
    ui::prop_row("中の並べ方", "まとめる = 中の物を 1 組のまま並べる (幹 + 葉の木など)、混ぜる = 写しごとに、中の物から 1 つを選んで並べる (草・石・花など。グループの中での位置は使いません)");
    const ui::Edit e = ui::combo("##scatter_mix", &way, kWays, 2);
    if (e.changed) s.mix = way == 1;
    track(e);
    if (!s.mix) return;
    for (const Object* c : mix_choices(g.eval, o)) {
        const auto it = std::find_if(s.weights.begin(), s.weights.end(), [&](const MixWeight& w) { return w.object == c->id; });
        float v = it == s.weights.end() ? 1.0f : it->weight;
        ImGui::PushID(c->id.c_str());
        const std::string name = object_label(*c);  // 長い名前は列に収まらないので、説明にも出す
        const std::string tip = "「" + name + "」が選ばれる割合。ほかの物との比で決まります (2 なら、1 の物の 2 倍)。0 で置きません";
        if (num(("割合: " + name).c_str(), tip.c_str(), &v, {0.02f, 0.0f, 1000.0f, "%.2f"}, 1.0f)) {
            if (it != s.weights.end()) it->weight = v;
            else s.weights.push_back({c->id, v});
        }
        ImGui::PopID();
    }
}

// 散布のモディファイア (M2-49) の中身。key: キーの名前の始め
void draw_scatter_modifier(const Object& o, Deformer& d, const Deformer& def, const std::string& key) {
    static const char* const kAreas[kScatterAreaCount] = {scatter_area_label(ScatterArea::Box), scatter_area_label(ScatterArea::Cylinder),
                                                          scatter_area_label(ScatterArea::Sphere), scatter_area_label(ScatterArea::Surface)};
    static const char* const kBy[] = {"数", "密度"};
    ScatterSettings& s = d.scatter;
    const ScatterSettings& r = def.scatter;
    const ui::Num angle{0.5f, -36000.0f, 36000.0f, "%.1f", "°"}, length{1.0f, 0.0f, 100000.0f, "%.1f", "px"};
    const bool group = is_plain_group(o);
    if (group) draw_scatter_group(o, s);
    combo_enum("範囲の形", "写しを並べる範囲の形。直方体・円柱・球の真ん中はピボットです。オブジェクトの表面 = ほかのオブジェクトの上に置きます", &s.area, kAreas,
               kScatterAreaCount);
    const bool surface = s.on_surface();
    if (surface) {
        draw_scatter_surface(o, s, r, key);
    } else {
        vec3_key("範囲", "範囲の横・縦・奥行き。縦を 0 にすると平らな地面に並びます (「ピボットを底へ」で底がそろいます)", &s.size, length, r.size,
                 key + "size");
    }
    int by = s.by_density ? 1 : 0;
    ui::prop_row("数の決め方", surface ? "数 = 決まった数だけ置く、密度 = 置く面の広さに合わせて数を決める"
                                       : "数 = 決まった数だけ置く、密度 = 範囲の広さに合わせて数を決める");
    const ui::Edit e = ui::combo("##scatter_by", &by, kBy, 2);
    if (e.changed) s.by_density = by == 1;
    track(e);
    if (s.by_density) {
        num_key("密度", surface ? "面の 100 px の正方形の中に置く数"
                                 : "100 px の立方体の中に置く数 (範囲に厚みの無い向きがあれば、100 px の正方形の中の数)", &s.density,
                ui::Num{0.01f, 0.0f, 10000.0f, "%.2f", "個"}.use(0.0f, 10.0f), r.density, key + "density");
    } else {
        num_key("数", "置く数。増やしても、前からある写しは動きません", &s.count, ui::Num{0.5f, 0.0f, static_cast<float>(kMaxCopies), "%.0f", "個"}.use(0.0f, 1000.0f),
                r.count, key + "count");
    }
    num_key("間隔", "写しの場所どうしを、これより近づけません (大きさは見ません)。入りきらない分は置きません", &s.spacing, length.use(0.0f, 500.0f), r.spacing,
            key + "spacing");
    int_num("乱数", "並び方を変える番号。場所・回転・大きさが別の並びになります", &s.seed, 0.2f, 1, 100000, nullptr, r.seed);
    vec3_key("回転", "写し全部を、同じだけその場で回します", &s.rotation, angle, r.rotation, key + "rotation");
    vec3_key("ランダム回転", "写しごとに、± この角度までばらばらに回します", &s.rotation_random, angle, r.rotation_random, key + "rotation_random");
    const ui::Num scale = ui::Num{0.5f, 0.0f, 100000.0f, "%.1f", "%"}.use(0.0f, 200.0f);
    num_key("最小の拡大率", "写しごとの大きさを、最小と最大の間でばらばらにします", &s.scale_min, scale, r.scale_min, key + "scale_min");
    num_key("最大の拡大率", "写しごとの大きさを、最小と最大の間でばらばらにします", &s.scale_max, scale, r.scale_max, key + "scale_max");
    num("プレビューの数", "プレビューで描く写しの割合。出力では全部描きます", &s.preview,
        {0.5f, 1.0f, 100.0f, "%.0f", "%"}, r.preview);
    if (in_boolean(o)) {
        ui::warn("くり抜き・合体の中の形なので、この散布は使いません。一番外の形かグループに追加します");
        return;
    }
    const Object* shown = find_object(g.eval, o.id);
    if (!shown || !d.enabled) return;
    if (surface) {
        if (s.surface.empty()) {
            ui::note(group ? "「置く面」を選びます。選ぶまでは、元の 1 組だけを描きます" : "「置く面」を選びます。選ぶまでは、元の 1 つだけを描きます");
            return;
        }
        if (!scatter_surface_object(g.eval, *shown, s)) {
            ui::warn("「置く面」が散布してあるか、このオブジェクトの中にあるか、くり抜き・合体に使われているので置けません。散布せずに描きます");
            return;
        }
    }
    const ScatterTotal total = scatter_total(*shown);
    if (!total.shapes) {  // 形がまだ無い
        if (group) ui::note("グループの中に、見えている形がありません");
        return;
    }
    const int target = scatter_target(s);
    char buf[160];
    if (surface) {
        if (total.copies == 0) ui::note("置ける面がありません。「面の向き」か「傾きの上限」を変えると置けます");
        else if (static_cast<int>(total.copies) < target) {
            std::snprintf(buf, sizeof(buf), "%d 個のうち %zu 個を置いています (間隔が広いか、向きの合う面が少ないため)", target, total.copies);
            ui::note(buf);
        } else if (s.by_density && total.copies >= static_cast<std::size_t>(kMaxCopies)) {
            std::snprintf(buf, sizeof(buf), "写しは %d 個までです", kMaxCopies);
            ui::warn(buf);
        }
    }
    if (total.copies == 0 && (target > 0 || surface)) return;  // 置ける所が無い
    std::snprintf(buf, sizeof(buf), "写し %zu 個・三角形の合計 %zu", total.copies, total.triangles);
    ui::note(buf);
    if (total.preview_triangles < total.triangles) {
        std::snprintf(buf, sizeof(buf), "プレビュー: 写し %zu 個・三角形 %zu", total.preview_copies, total.preview_triangles);
        ui::note(buf);
    }
    if (!surface && static_cast<int>(total.copies) < target) {
        std::snprintf(buf, sizeof(buf), "間隔が広くて入りきらないので、%d 個のうち %zu 個を置いています", target, total.copies);
        ui::note(buf);
    }
    if (s.by_density && scatter_density_count(s) > kMaxCopies) {
        std::snprintf(buf, sizeof(buf), "写しは %d 個までです (この密度では %.0f 個)", kMaxCopies, scatter_density_count(s));
        ui::warn(buf);
    }
    if (total.cut) {
        std::snprintf(buf, sizeof(buf), "散布の中の散布は、1 つの形で %zu 個までです。入りきらない分は描きません", kMaxNestedCopies);
        ui::warn(buf);
    }
    constexpr std::size_t kHeavyTriangles = 3000000;
    if (total.triangles > kHeavyTriangles) ui::warn("三角形の合計が多いので重くなります。数か、形の細かさ (分割・ベベルの段) を減らすと軽くなります。プレビューだけなら「プレビューの数」を下げます");
    if (g.has_host_time && g.host_time.host_space && total.scene_triangles > kHostCopyTriangles) {
        std::snprintf(buf, sizeof(buf), "3D配置では、シーンの散布の三角形を合わせて %zu までに減らして描きます", kHostCopyTriangles);
        ui::warn(buf);
    }
}

}  // namespace

namespace {

ui::Icon deform_icon(DeformType type) {
    switch (type) {
    case DeformType::Bend: return ui::Icon::Bend;
    case DeformType::Twist: return ui::Icon::Twist;
    case DeformType::Taper: return ui::Icon::Taper;
    case DeformType::Wave: return ui::Icon::Wave;
    case DeformType::Noise: return ui::Icon::Noise;
    case DeformType::Boolean: return ui::Icon::Boolean;
    case DeformType::Scatter: return ui::Icon::Scatter;
    }
    return ui::Icon::Modifier;
}
ImU32 deform_color(DeformType type) { return type == DeformType::Boolean ? ui::color::kind_boolean_icon : ui::color::kind_solid_icon; }

// 追加のメニューに出す 1 行の説明 (くわしくは deform_type_help)
const char* deform_type_note(DeformType type) {
    switch (type) {
    case DeformType::Bend: return "弧に曲げる";
    case DeformType::Twist: return "軸のまわりにねじる";
    case DeformType::Taper: return "先を細く・太くする";
    case DeformType::Wave: return "波のようにうねらせる";
    case DeformType::Noise: return "表面をでこぼこにする";
    case DeformType::Boolean: return "ほかの形で引く・足す・重ねる";
    case DeformType::Scatter: return "写しを大量に並べる";
    }
    return "";
}

// 追加のメニューの 1 行。why: 使えない短い理由 (使えるなら null)、help: マウスを乗せたときの説明
ui::MenuEntry deform_entry(DeformType type, const char* why, const char* help) {
    return {deform_icon(type), deform_color(type), deform_type_label(type), why ? why : deform_type_note(type), help, !why};
}

// 足したものを選び、開いて見せる
void reveal_modifier(std::string id) {
    g.picked_modifier = std::move(id);
    g.modifier_reveal = true;
    track(true);
}

// くり抜き・合体の、形を選ぶメニュー
void boolean_shape_menu(const Object& o) {
    for (int k = 0; k < kBasicShapeKindCount; ++k) {
        const auto kind = static_cast<BasicShapeKind>(k);
        const bool solid = kind != BasicShapeKind::Plane;
        if (ui::menu_entry(shape_kind_label(kind), {kind_icon(ObjectType::Shape, k), ui::color::kind_solid_icon, shape_kind_label(kind), nullptr,
                                                    solid ? "新しい図形でくり抜きます。図形はこのオブジェクトの中に入ります" : "厚みが無いので使えません", solid})) {
            add_boolean_shape_later(o.id, kind);
        }
    }
    const std::vector<std::string> others = boolean_tool_choices(g.eval, o);
    if (!others.empty()) ui::menu_separator();
    for (const std::string& id : others) {
        const Object* x = find_object(g.eval, id);
        const bool locked = is_locked(g.eval, *x);
        const std::string name = object_label(*x);
        if (ui::menu_entry(id.c_str(),
                           {object_icon(*x), kind_style(object_kind(*x)).icon, name.c_str(), nullptr,
                            locked ? "ロック中は使えません" : "このオブジェクトの中へ移して、くり抜きに使います (見た目の場所は変わりません)", !locked})) {
            add_boolean_object_later(o.id, id);
        }
    }
}

}  // namespace

std::string deform_name(const Object& o, std::size_t index) {
    return numbered_name(deform_type_label(o.deforms[index].type), o.deforms, index, [](const Deformer& d) { return d.type; });
}

// 右の設定の「追加」のメニュー (一番下に足す)
void add_modifier_menu(Object& o) {
    static const DeformType kTypes[] = {DeformType::Bend, DeformType::Twist, DeformType::Taper, DeformType::Wave,
                                        DeformType::Noise};
    static_assert(kMaxDeformers == 8 && kMaxBooleanSteps == 16 && kMaxScatterSteps == 1, "下の説明の数と合わせる");
    const bool group = is_plain_group(o), scattered = scatter_step_count(o) > 0;
    const char* why = deform_count(o) >= kMaxDeformers ? "合わせて 8 つまで" : group && !scattered ? "先に「散布」を追加" : nullptr;
    const char* why_help = deform_count(o) >= kMaxDeformers ? "曲げ・ねじり・先細り・波打ち・ノイズは、合わせて 8 つまでです"
                                                            : "ふつうのグループでは、散布の並びに掛けます。先に「散布」を追加します";
    for (const DeformType t : kTypes) {
        if (!ui::menu_entry(deform_type_label(t), deform_entry(t, why, why ? why_help : deform_type_help(t)))) continue;
        Deformer d = make_deformer(t);
        d.id = next_deformer_id(o.deforms);
        o.deforms.push_back(d);
        reveal_modifier(d.id);
    }
    ui::menu_separator();
    {
        constexpr DeformType t = DeformType::Scatter;
        const bool inside = in_boolean(o);
        const ui::MenuEntry entry = inside      ? deform_entry(t, "くり抜き・合体の中では使えない", "くり抜き・合体の中の形では使えません。一番外の形かグループに追加します")
                                    : scattered ? deform_entry(t, "1 つまで", "散布は 1 つまでです")
                                                : deform_entry(t, nullptr, deform_type_help(t));
        if (ui::menu_entry(deform_type_label(t), entry)) {
            if (std::string id = add_scatter_step(o); !id.empty()) reveal_modifier(std::move(id));
        }
    }
    constexpr DeformType t = DeformType::Boolean;
    if (group) {
        ui::menu_entry(deform_type_label(t), deform_entry(t, "ふつうのグループでは使えない", "ふつうのグループでは使えません。グループの「くり抜き・合体」をオンにします"));
    } else if (boolean_step_count(o) >= kMaxBooleanSteps) {
        ui::menu_entry(deform_type_label(t), deform_entry(t, "16 まで", "くり抜き・合体は 16 までです"));
    } else if (ui::begin_entry_submenu("boolean", deform_entry(t, nullptr, deform_type_help(t)))) {
        boolean_shape_menu(o);
        ui::end_submenu();
    }
}

namespace {

// カードの中の項目。scatter_at: 効いている散布の段の番号 (無ければ段の数)
void modifier_rows(Object& o, std::size_t at, std::size_t scatter_at) {
    static const char* const kAxes[] = {"X", "Y", "Z"};
    Deformer& d = o.deforms[at];
    const Deformer def = make_deformer(d.type);
    const std::string key = o.id + ".deform." + d.id + ".";
    if (is_plain_group(o) && !d.scatters() && at <= scatter_at) {
        ui::note("ふつうのグループでは使いません。「くり抜き・合体」をオンにするか、変形なら散布より下に置くと使えます");
    }
    if (d.combines()) {
        draw_boolean_modifier(d, find_object(g.eval, d.object));
        return;
    }
    if (d.scatters()) {
        draw_scatter_modifier(o, d, def, key);
        return;
    }
    if (at > scatter_at) ui::note("散布より下なので、写しの場所と向きに掛けます (写し 1 つずつの形は変えません)");
    if (d.type != DeformType::Noise) {
        combo_enum("軸", "変形の軸 (形の座標)。この向きに沿って曲げ・ねじり・先細り・波打ちが変わります", &d.axis, kAxes, 3);
    }
    const ui::Num angle{0.5f, -36000.0f, 36000.0f, "%.1f", "°"};
    switch (d.type) {
    case DeformType::Bend:
        num_key("角度", "基点から両端までで曲げる角度の合計。360 で輪、負で逆へ", &d.amount, angle, def.amount, key + "amount");
        num_key("向き", deform_direction_help(d.axis), &d.direction, angle, def.direction, key + "direction");
        break;
    case DeformType::Twist:
        num_key("角度", "形の端から端までで回す角度。基点は回りません", &d.amount, angle, def.amount, key + "amount");
        break;
    case DeformType::Taper:
        num_key("強さ", "基点から形の長さ 1 つ分離れた所で縮む割合 (基点の両側とも)。100 で点、負で太く", &d.amount,
                {0.5f, -1000.0f, 1000.0f, "%.1f", "%"}, def.amount, key + "amount");
        break;
    case DeformType::Wave:
        num_key("振幅", "波の高さ", &d.amount, {0.5f, -10000.0f, 10000.0f, "%.1f", "px"}, def.amount, key + "amount");
        num_key("波長", "1 つの波の長さ", &d.wavelength, ui::Num{1.0f, 1.0f, 100000.0f, "%.1f", "px"}.use(0.0f, 500.0f), def.wavelength,
                key + "wavelength");
        num_key("位相", "波をずらす角度。キーで動かすと波が流れます", &d.phase, angle, def.phase, key + "phase");
        num_key("向き", deform_direction_help(d.axis), &d.direction, angle, def.direction, key + "direction");
        break;
    case DeformType::Noise: {
        static const char* const kKinds[] = {"なめらか", "とがり"};
        const ui::Num shift{1.0f, -100000.0f, 100000.0f, "%.1f", "px"};
        combo_enum("種類", "なめらか = 丸い盛り上がりとへこみ、とがり = 尾根のようにとがった山 (手前・上・右の面に出ます。反対側は谷)",
                   &d.noise, kKinds, 2);
        num_key("強さ", "表面をずらす量。0 で元の形", &d.amount, {0.5f, -10000.0f, 10000.0f, "%.1f", "px"}, def.amount,
                key + "amount");
        num_key("大きさ", "でこぼこ 1 つの大きさ", &d.wavelength, ui::Num{1.0f, 1.0f, 100000.0f, "%.1f", "px"}.use(0.0f, 500.0f), def.wavelength,
                key + "wavelength");
        int_num("細かさ", "細かいでこぼこを重ねる段の数。増やすと三角形が増えて重くなります", &d.detail, 0.05f, 1,
                text3d::kMaxNoiseDetail, "", def.detail, {0, text3d::kMaxNoiseDetail});
        num_key("変化", "でこぼこの形を変える角度。キーで動かすとうごめき、360 でちょうど元に戻ります", &d.phase, angle, def.phase,
                key + "phase");
        vec3_key("ずらし", "でこぼこの模様の位置。キーで動かすと模様が表面を流れます", &d.offset, shift, def.offset,
                 key + "offset");
        vec3_key("軸ごとの強さ", "X・Y・Z の向きへずらす割合。前面だけをでこぼこにするときは X と Y を 0 にします", &d.axes,
                 {0.5f, -1000.0f, 1000.0f, "%.0f", "%"}, def.axes, key + "axes");
        break;
    }
    case DeformType::Boolean:
    case DeformType::Scatter: break;  // 上で出した
    }
    if (d.type == DeformType::Noise) return;  // 基点と範囲は無い
    num_key("基点", d.type == DeformType::Wave ? "波の始まる所 (形の範囲の %。0 = 始め、50 = 中心、100 = 終わり)"
                                               : "動かない所 (形の範囲の %。0 = 始め、50 = 中心、100 = 終わり)",
            &d.base, {0.2f, -1000.0f, 1000.0f, "%.1f", "%"}, def.base, key + "base");
    deform_range_row(d);
}

}  // namespace

// モディファイアのカード: 変形 (S6-5) と「くり抜き・合体」(M2-46)・「散布」(M2-49)。上から順に掛かる
void draw_modifier_cards(Object& o) {
    std::vector<Deformer>& list = o.deforms;
    if (list.empty()) {
        ui::note(is_plain_group(o) ? "まだありません。右上の「追加」から「散布」を選ぶと、中の物をまとめて、または混ぜて大量に並べます。"
                 : has_shape(o)    ? "まだありません。右上の「追加」から、形の変形・くり抜き・散布を好きな順に重ねます。"
                                   : "まだありません。右上の「追加」から、組み合わせた形全体に、変形・くり抜き・散布を好きな順に重ねます。");
        return;
    }
    std::vector<StackCard> cards;
    for (std::size_t i = 0; i < list.size(); ++i) {
        const Deformer& d = list[i];
        const Object* tool = d.combines() ? find_object(g.eval, d.object) : nullptr;
        cards.push_back({d.id, deform_name(o, i), tool ? object_label(*tool) : std::string(), deform_icon(d.type), deform_color(d.type), d.enabled,
                         d.combines()   ? "オフにすると、組み合わせず、組み合わせる形も描きません"
                         : d.scatters() ? "オフにすると、写しを並べず、元のまま 1 つ描きます"
                                        : "オフにすると、この変形を掛けません",
                         d.combines()   ? "組み合わせをやめます。形は、中のふつうのオブジェクトとして残ります"
                         : d.scatters() ? "散布とそのキーを消します (写しを並べる前に戻ります)"
                                        : "この変形とそのキーを消します"});
    }
    const Deformer* scatter = in_boolean(o) ? nullptr : scatter_step(o);
    const std::size_t scatter_at = scatter ? static_cast<std::size_t>(scatter - list.data()) : list.size();
    CardStack stack;
    stack.drag_type = "scene3d_modifier";
    stack.owner = o.id;
    stack.picked = &g.picked_modifier;
    stack.reveal = std::exchange(g.modifier_reveal, false);
    stack.locked = is_locked(g.eval, o);
    stack.blocked = [&o](std::size_t from, std::size_t to) -> const char* {
        if (can_move_step_to(o, from, to)) return nullptr;
        const Deformer& d = o.deforms[from];
        const bool cut = d.combines() || (d.scatters() && to < from);  // ふつうのグループでも、散布とくり抜き・合体の決まりは同じ
        return is_plain_group(o) && !cut ? "ふつうのグループでは、変形は散布より下にだけ置けます" : "散布は、くり抜き・合体より下にだけ置けます";
    };
    stack.rows = [&o, scatter_at](std::size_t i) { modifier_rows(o, i, scatter_at); };
    const CardEdit e = draw_cards(stack, cards);
    if (e.what == CardEdit::What::Toggle) list[e.at].enabled = !list[e.at].enabled;
    if (e.what == CardEdit::What::Move) move_step(o, e.at, e.to);
    if (e.what == CardEdit::What::Remove) list.erase(list.begin() + static_cast<std::ptrdiff_t>(e.at));
    if (e.what != CardEdit::What::None) track(true);
    draw_modifier_result(o);
}

namespace {

//---------------------------------------------------------------------
//	くり抜き・合体 (S6-6)
//---------------------------------------------------------------------
const char* const kBooleanOpHelp =
    "上の形 (ここまでに組み合わせた形) との組み合わせ方。引く = くり抜く、足す = 合体、重なり = 重なった所だけ残す";

// くり抜き・合体のグループの中の形の順番を 1 つ上 (step < 0)・下へ (一番上の形が元)。間にある、組み合わせない物は飛び越す
void move_operand_later(const std::string& id, int step) {
    later([id, step] {
        hierarchy_op([&](Scene& s) {
            const auto place = [&] {
                const Object* o = find_object(s, id);
                const Object* grp = o ? find_object(s, o->parent) : nullptr;
                if (!grp) return std::ptrdiff_t{-1};
                const std::vector<const Object*> ops = boolean_operands(s.objects, *grp);
                return std::find(ops.begin(), ops.end(), o) - ops.begin();
            };
            const std::ptrdiff_t before = place();
            bool moved = false;
            while (move_among_siblings(s, id, step)) {
                moved = true;
                if (place() != before) break;
            }
            return moved;
        });
    });
}

// くり抜き・合体のグループの中の形 1 つの行 (組み合わせ方・並び)。index: 中の形の順番 (0 = 元)
void draw_boolean_operand_rows(Object& o, std::size_t index, std::size_t count, const BooleanShapes* res) {
    if (index == 0) {
        ui::prop_row("組み合わせ方", "一番上の形が元です。下の形をここから引く・足す・重ねます");
        ui::value_text("元");
    } else {
        combo_enum("組み合わせ方", kBooleanOpHelp, &o.boolean_op, kBooleanOpLabels, kBooleanOpCount);
    }
    ui::prop_row("並び", "一覧の中の順番。一番上の形が元になり、上から順に組み合わせます");
    ui::begin_disabled(index == 0);
    if (ui::small_button("上へ", "1 つ上へ (一番上にすると元になります)")) move_operand_later(o.id, -1);
    ui::end_disabled();
    ImGui::SameLine();
    ui::begin_disabled(index + 1 >= count);
    if (ui::small_button("下へ", "1 つ下へ")) move_operand_later(o.id, 1);
    ui::end_disabled();
    if (res && !res->is_closed(o.id)) {
        ui::warn(index == 0 ? "閉じた立体ではないので元にできません (組み合わせずにそのまま出します)"
                            : "閉じた立体ではないので組み合わせに使えません (そのまま出します)");
    }
}

}  // namespace

// くり抜き・合体の中の形か: グループの中 (S6-6)・親のモディファイアの「くり抜き・合体」で使う形かグループ (M2-46・47。オフのものも)
bool in_boolean(const Object& o) {
    if (is_boolean_operand(g.eval, o)) return true;
    const Object* host = o.parent.empty() ? nullptr : find_object(g.eval, o.parent);
    return host && can_combine(*host) && can_combine(o) && boolean_step_of(*host, o.id) >= 0;
}

// くり抜き・合体の中の形の設定 (右の設定の「くり抜き・合体」)
void draw_boolean_operand_section(Object& o) {
    Object* grp = eval_object(o.parent);
    if (!grp) return;
    if (const int step = boolean_step_of(*grp, o.id); step >= 0) {
        Deformer& d = grp->deforms[static_cast<std::size_t>(step)];
        combo_enum("組み合わせ方", "元の形との組み合わせ方。引く = くり抜く、足す = 合体、重なり = 重なった所だけ残す", &d.op, kBooleanOpLabels,
                   kBooleanOpCount);
        check("使う", "オフにすると、組み合わせず、この形も描きません", &d.enabled);
        ui::prop_row("元の形", "この形でくり抜く・足す相手。掛ける順番は、元の形の「モディファイア」で変えます");
        if (ui::button(object_label(*grp), "元の形を選びます")) later([id = grp->id] { select_object(id); });
        boolean_tool_notes(o, d);
        return;
    }
    const std::vector<const Object*> ops = boolean_operands(g.eval.objects, *grp);
    const auto it = std::find_if(ops.begin(), ops.end(), [&](const Object* x) { return x->id == o.id; });
    if (it == ops.end()) return;
    const StackRoot root = stack_root(g.eval, o);
    const std::shared_ptr<const BooleanShapes> res = g.worker && root.object ? g.worker->boolean(root.object->id) : nullptr;
    draw_boolean_operand_rows(o, static_cast<std::size_t>(it - ops.begin()), ops.size(), res.get());
}

// くり抜き・合体のグループの設定: オン・オフと、中の形の一覧 (組み合わせ方・並び)・結果
void draw_boolean_group_section(Object& o) {
    check("くり抜き・合体", "中の形を、一番上の形から順に引く・足す・重ねて 1 つの形にします。オフでふつうのグループ", &o.boolean);
    if (!o.boolean) return;
    const std::vector<const Object*> ops = boolean_operands(g.eval.objects, o);
    if (ops.empty()) {
        ui::note("中に形がありません。一覧で形をこの行へドラッグすると中に入ります。");
        return;
    }
    const StackRoot root = stack_root(g.eval, o);
    const std::shared_ptr<const BooleanShapes> res = g.worker && root.object ? g.worker->boolean(root.object->id) : nullptr;
    const bool whole = root.object && root.object->id == o.id && boolean_steps(g.eval, o).empty();  // 段があれば、モディファイアの欄に出す
    std::vector<std::string> ids;
    ids.reserve(ops.size());
    for (const Object* x : ops) ids.push_back(x->id);
    for (std::size_t i = 0; i < ids.size(); ++i) {
        Object* x = eval_object(ids[i]);
        if (!x) continue;
        ImGui::PushID(x->id.c_str());
        char title[160];
        std::snprintf(title, sizeof(title), "%zu. %s%s###operand", i + 1, x->name.empty() ? "(名前なし)" : x->name.c_str(),
                      i == 0 ? " (元)" : "");
        if (ui::section(title)) draw_boolean_operand_rows(*x, i, ids.size(), res.get());
        ImGui::PopID();
    }
    if (ops.size() == 1) ui::note("形が 1 つだけです。2 つめの形から組み合わせます。");
    if (res && res->ok && whole) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "三角形 %zu・組み合わせ %.1f ms", res->triangles, res->build_ms);
        ui::note(buf);
    }
}

}  // namespace scene3d::plugin::editor
