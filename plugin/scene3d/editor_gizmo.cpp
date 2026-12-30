// 視点のギズモ (移動・回転・拡大縮小・文字のカーニング)・吸着・外接直方体 (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>

#include "common.hpp"
#include "scene3d/kerning.hpp"
#include "scene3d/light.hpp"
#include "scene3d/number_input.hpp"
#include "scene3d/scene_copies.hpp"

namespace scene3d::plugin::editor {

// 吸着・整列・選んだものの枠で使う形の外接直方体とワールド行列。グループは中身全体 (見えるもの)、
// 形がまだ無いものはピボットの点。scattered = false なら、o の散布 (M2-49) の写しを入れない (元の 1 つだけ。中の物の散布は入れる)
Body body_of(const Scene& scene, const Object& o, bool scattered, bool shown_only) {
    Body b;
    b.world = world_matrix(scene, o);
    SceneCopies copies(scene, worker_shape);
    const Object* const stop = scattered ? nullptr : &o;  // o より内側の散布は、どちらでも入れる
    if (is_group(o)) {
        std::deque<text3d::Bounds> keep;  // 調べ終わるまで外接直方体を持っておく
        const std::optional<text3d::Bounds> box = subtree_bounds(scene, o, [&](const Object& x) -> const text3d::Bounds* {
            if (shown_only && solo_hides(x.id)) return nullptr;
            // 変形したくり抜き・合体 (M2-17・M2-46) は、組み合わせる座標で変形した外接直方体 (中の形ごとに囲むと回転の分だけ大きくなる)
            const auto stack_box = [&](const Object* root) -> std::optional<text3d::Bounds> {
                if (!root || root->deforms.empty() || !g.worker) return std::nullopt;
                return deformed_stack_bounds(*root, g.worker->boolean(root->id).get(), copies, stop);
            };
            const Object* root = stack_root(scene, x).object;
            // 組み合わせの一番外が o の中にあるときだけ (o が、ほかの形をくり抜くグループなら、中の形ごとに囲む)
            if (root && root->id != o.id && !is_ancestor(scene, o.id, root->id)) root = nullptr;
            if (x.type == ObjectType::Volume) return &keep.emplace_back(volume_bounds(x.volume));
            if (x.type == ObjectType::Motes) return &keep.emplace_back(motes_bounds(x.motes));
            if (const auto b2 = stack_box(root)) return root == &x ? &keep.emplace_back(model_draw_bounds(x, *b2)) : nullptr;
            std::shared_ptr<const BuiltShape> sh = g.worker ? g.worker->shape(x.id) : nullptr;
            if (!sh || !sh->mesh || sh->mesh->empty()) return nullptr;
            return &keep.emplace_back(model_draw_bounds(x, copies.drawn_bounds(x, *sh->mesh, stop)));  // モデルは見た目の大きさにする
        });
        b.bounds = box ? *box : text3d::Bounds{o.transform.pivot, o.transform.pivot};
        return b;
    }
    if (o.type == ObjectType::Volume) {  // 煙・雲 (M2-55) は範囲
        b.bounds = volume_bounds(o.volume);
        return b;
    }
    if (o.type == ObjectType::Motes) {  // 浮遊物 (M2-56) も
        b.bounds = motes_bounds(o.motes);
        return b;
    }
    const std::shared_ptr<const BuiltShape> shape = g.worker ? g.worker->shape(o.id) : nullptr;
    if (shape && shape->mesh && !shape->mesh->empty()) {
        // 変形 (S6-5) したものは変形した形を囲む
        b.bounds = model_draw_bounds(o, copies.drawn_bounds(o, *shape->mesh, stop));  // モデルは見た目の大きさにする (形は基準の大きさ)
    } else {
        b.bounds = {o.transform.pivot, o.transform.pivot};
    }
    return b;
}

namespace {

// 今のスナップ (刻みはエディタの設定。Ctrl を押している間はオンとオフが逆)
GizmoSnap snap_now() {
    const ViewSettings& v = g.settings.view;
    return {g.snap_grid != ImGui::GetIO().KeyCtrl, v.snap_move, v.snap_angle, v.snap_scale};
}

// id のオブジェクトをギズモで動かせるなら、その場所
GizmoTarget gizmo_target_of(const std::string& id) {
    if (id == kTextObjectId) {
        const Object* slot = find_object(g.eval, kTextObjectId);
        if (!slot || is_locked(g.eval, *slot) || !g.has_look) return {};
        const Object* shown = find_object(g.shown, kTextObjectId);
        if (!shown || !is_shown(g.shown, *shown)) return {};
        return {&g.shown, shown, true};
    }
    const Object* o = eval_object(id);
    if (!o || is_locked(g.eval, *o) || !is_visible(g.eval, *o) || solo_hides(id)) return {};
    // 描画カメラで見ているときの、そのカメラ自身: 視点そのものなのでギズモは出さない (再生中に点滅していた)
    if (o->type == ObjectType::Camera && viewing_render_camera() && o == active_camera_object(g.eval)) return {};
    return {&g.eval, o, false};
}

}  // namespace

GizmoTarget gizmo_target() {
    if (g.select_only) return {};
    if (g.sel == Selection::Text) return gizmo_target_of(kTextObjectId);
    if (g.sel != Selection::Object) return {};
    return gizmo_target_of(g.sel_id);
}

namespace {

// ギズモの種類で書き換えるダイアログの文字の配置の項目
unsigned place_mask_of(GizmoMode m) {
    switch (m) {
        case GizmoMode::Move: return kPlacePosition;
        case GizmoMode::Rotate: return kPlaceRotation;
        case GizmoMode::Scale: return kPlaceScale;
    }
    return 0;
}

}  // namespace

void set_gizmo_tool(std::optional<GizmoMode> mode) {
    if (g.gizmo_dragging || g.letter_dragging) return;
    g.select_only = !mode;
    if (mode) g.gizmo_mode = *mode;
}

namespace {

// ダイアログの文字をギズモで動かせない理由 (動かせるなら null)
const wchar_t* text_gizmo_blocked(const Object& shown_text_obj, GizmoMode mode) {
    if ((g.text_moving & place_mask_of(mode)) != 0) {
        return L"文字の配置のトラックバーに移動が付いている値は、ダイアログで変えてください";
    }
    if (!same_vec3(shown_text_obj.transform.pivot, g.text_pivot_host)) {
        return L"ピボットの変更を本体へ反映してから動かしてください";
    }
    return nullptr;
}

// 動かしているオブジェクトに値を入れる (ダイアログの文字は、本体が描き直すまでの間もエディタはこの値で描く)
void set_gizmo_transform(Object& o, Transform t, bool text) {
    if (text) {
        // ダイアログの文字の拡大率は 1 つ: 動かした軸の倍率を 3 つともに使う
        const GizmoHandle h = g.gizmo_drag.handle;
        const float sc = h == GizmoHandle::Y ? t.scale.y : h == GizmoHandle::Z ? t.scale.z : t.scale.x;
        t.scale = {sc, sc, sc};
    }
    const Transform& c = o.transform;
    if (same_vec3(t.position, c.position) && same_vec3(t.rotation, c.rotation) && same_vec3(t.scale, c.scale)) return;
    o.transform = t;
    if (text) {
        g.look.transform.position = t.position;
        g.look.transform.rotation = t.rotation;
        g.look.transform.scale = t.scale;
    } else {
        g.edited = true;
    }
    g.view_dirty = true;
}

Object* gizmo_object(const std::string& id) { return id == kTextObjectId ? shown_text() : eval_object(id); }

// 複数選んでいるとき、一緒に動かすほかのオブジェクトを覚える (ロック中・非表示・動かせない文字は動かさない)
void begin_gizmo_group() {
    g.gizmo_group.clear();
    // 親と子を一緒に選んでいたら親だけを動かす (子は親と一緒に動く)。ギズモの持ち主が選んだ親の子なら、
    // 持ち主は直接動かさない (持ち主の動きの量で親を動かす)
    const std::vector<std::string> top = topmost(g.eval, picked_ids());
    g.gizmo_lead_moves = std::find(top.begin(), top.end(), g.gizmo_id) != top.end() ||
                         !find_object(g.eval, g.gizmo_id);
    for (const std::string& id : top) {
        if (id == g.gizmo_id) continue;
        const GizmoTarget t = gizmo_target_of(id);
        if (!t) continue;
        if (t.text && text_gizmo_blocked(*t.object, g.gizmo_mode)) continue;
        g.gizmo_group.push_back({id, t.object->transform, parent_linear(*t.scene, *t.object)});
    }
}

// ドラッグ中に打った数値 (数字・小数点・符号・四則演算。Backspace で 1 文字消す)
void read_typed_number() {
    if (g.gizmo_drag.mode == GizmoMode::Move && g.gizmo_drag.handle == GizmoHandle::All) return;  // 向きが無い
    ImGuiIO& io = ImGui::GetIO();
    for (ImWchar c : io.InputQueueCharacters) {
        if (c >= 0xFF10 && c <= 0xFF19) c = static_cast<ImWchar>('0' + (c - 0xFF10));  // 全角の数字
        if (c == 0xFF0E) c = '.';
        if (c == 0xFF0D || c == 0x2212) c = '-';
        if ((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+' || c == '*' || c == '/') {
            g.gizmo_typed += static_cast<char>(c);
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !g.gizmo_typed.empty()) g.gizmo_typed.pop_back();
}

// 打った数値 (移動: 単位、回転: 度、拡大縮小: % → 倍率)。読めなければ無し (マウスで動かす)
std::optional<float> typed_amount() {
    if (g.gizmo_typed.empty()) return std::nullopt;
    const bool scale = g.gizmo_drag.mode == GizmoMode::Scale;
    const std::optional<double> v = eval_number(g.gizmo_typed, scale ? 100.0 : 0.0);
    if (!v) return std::nullopt;
    return static_cast<float>(scale ? *v / 100.0 : *v);
}

// 吸着: 動かしているオブジェクト (今の値 t) をほかのオブジェクトの角・面に付ける
Transform snap_move(const Scene& scene, const Object& o, Transform t, ImVec2 size, text3d::Vec2 mouse) {
    Object moved = o;
    moved.transform = t;
    const Body mb = body_of(scene, moved, true, true);
    std::vector<Body> others;
    // 動いているもの (選んでいるもの・その中身) とグループ (中身の枠と重なる)、輪郭のない煙・雲と浮遊物には吸い付かない
    const auto moving = [&](const Object& x) {
        if (x.id == o.id || is_picked(x.id) || is_ancestor(g.shown, o.id, x.id)) return true;
        return std::any_of(g.picked.begin(), g.picked.end(), [&](const std::string& p) { return is_ancestor(g.shown, p, x.id); });
    };
    for (const Object& x : g.shown.objects) {
        if (is_group(x) || x.type == ObjectType::Light || x.type == ObjectType::Camera || x.type == ObjectType::Volume || x.type == ObjectType::Motes || moving(x) || !is_shown(g.shown, x)) continue;
        others.push_back(body_of(g.shown, x));
    }
    const GizmoFrame& f = g.gizmo_drag.frame;
    const GizmoHandle h = g.gizmo_drag.handle;
    const int i = h == GizmoHandle::X ? 0 : h == GizmoHandle::Y ? 1 : h == GizmoHandle::Z ? 2 : -1;
    const text3d::Vec4 gp = mb.world * text3d::Vec4{t.pivot.x, t.pivot.y, t.pivot.z, 1.0f};
    const SnapResult r = snap_to_bodies(mb, others, view_camera(size), size.x, size.y, mouse, ui::px(ui::kSnapRadius),
                                        {gp.x, gp.y, gp.z}, i >= 0 ? &f.axes[static_cast<std::size_t>(i)] : nullptr);
    if (r.kind == SnapKind::None) return t;
    g.gizmo_hit = r;
    t.position = t.position + world_to_parent(g.gizmo_drag.parent, r.offset);
    return t;
}

// Esc: ドラッグをやめて動かす前に戻す (元に戻すの履歴にも本体にも残さない)
void cancel_gizmo() {
    g.gizmo_dragging = false;
    g.gizmo_hit = {};
    g.gizmo_typed.clear();
    const bool had_text = g.gizmo_id == kTextObjectId ||
                          std::any_of(g.gizmo_group.begin(), g.gizmo_group.end(),
                                      [](const Editor::GizmoMember& m) { return m.id == kTextObjectId; });
    g.gizmo_group.clear();
    g.scene = g.committed;
    refresh_eval();
    g.eval_before = g.eval;
    g.edited = false;
    if (had_text) {
        g.look_version = 0;  // 本体が最後に描いた値へ戻す
        refresh_look();
    }
    g.view_dirty = true;
    later([] { push_to_host(false); });  // ドラッグ中に本体へ途中のシーンを送っていたら戻す
}

// 離した: 1 回のドラッグ = 元に戻す 1 回分。ダイアログの文字も動かしたなら、シーンデータと同じ操作で書く
void finish_gizmo() {
    g.gizmo_dragging = false;
    g.gizmo_hit = {};
    g.gizmo_typed.clear();
    const unsigned mask = place_mask_of(g.gizmo_drag.mode);
    const auto moved = [](const Transform& a, const Transform& b) {
        return !same_vec3(a.position, b.position) || !same_vec3(a.rotation, b.rotation) || !same_vec3(a.scale, b.scale);
    };
    bool text_moved = false, scene_moved = false;
    if (g.gizmo_id == kTextObjectId) {
        text_moved = moved(g.look.transform, g.gizmo_drag.start);
    } else {
        scene_moved = true;
    }
    for (const Editor::GizmoMember& m : g.gizmo_group) {
        if (m.id == kTextObjectId) {
            text_moved |= moved(g.look.transform, m.start);
        } else {
            scene_moved = true;
        }
    }
    g.gizmo_group.clear();
    if (scene_moved) {
        if (text_moved) g.pending_place |= mask;
        g.pending_commit = true;
    } else if (text_moved) {
        // 文字の配置だけ: 確定でダイアログへ書く (エディタの元に戻すの履歴にも積む)
        g.pending_place |= mask;
        g.pending_commit = true;
    }
}

}  // namespace

// ギズモの操作 (視点の InvisibleButton の直後に呼ぶ)。動かした値は eval へ (フレームの終わりにシーンへ戻す)
void handle_gizmo(ImVec2 size, const GizmoFrame& frame, const GizmoTarget& target) {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mn = ImGui::GetItemRectMin();
    const text3d::Vec2 mouse{io.MousePos.x - mn.x, io.MousePos.y - mn.y};
    if (!g.gizmo_dragging) {
        g.gizmo_hover = target && ImGui::IsItemHovered()
                            ? hit_gizmo(frame, g.gizmo_mode, mouse, ui::px(ui::kGizmoHit), ui::px(ui::kGizmoCenter))
                            : GizmoHandle::None;
    }
    if (ImGui::IsItemActivated()) g.gizmo_pressed = false;
    if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && target &&
        g.gizmo_hover != GizmoHandle::None) {
        g.gizmo_pressed = true;
        const bool light = target.object->type == ObjectType::Light;
        const wchar_t* why = target.text ? text_gizmo_blocked(*target.object, g.gizmo_mode) : nullptr;
        if (light && g.gizmo_mode == GizmoMode::Scale) why = L"ライトは拡大縮小しません (エリアライトの大きさは右の設定の幅・高さで変えます)";
        if (light && g.gizmo_mode == GizmoMode::Rotate && light_aims(target.object->light)) {
            why = L"注視点を向けているライトは回せません (右の設定の注視点で向きを変えます)";
        }
        if (target.object->type == ObjectType::Camera && g.gizmo_mode == GizmoMode::Scale) {
            why = L"カメラは拡大縮小しません (写る範囲は画角で変えます)";
        }
        if (target.object->type == ObjectType::Camera && g.gizmo_mode == GizmoMode::Rotate && target.object->camera.aim) {
            why = L"注視点を向けているカメラは回せません (注視点で向きを変えるか、「注視点を向ける」をオフにします)";
        }
        if (why) {
            notify(why);
        } else {
            g.gizmo_drag = begin_gizmo_drag(*target.scene, *target.object, g.gizmo_mode, g.gizmo_hover, frame, mouse);
            g.gizmo_id = target.object->id;
            g.gizmo_dragging = true;
            g.gizmo_typed.clear();
            g.gizmo_hit = {};
            begin_gizmo_group();
        }
    }
    if (!g.gizmo_dragging) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        cancel_gizmo();
        return;
    }
    const bool text = g.gizmo_id == kTextObjectId;
    if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        Object* o = gizmo_object(g.gizmo_id);
        if (!o || (text && !g.has_look)) {
            g.gizmo_dragging = false;
            g.gizmo_group.clear();
            return;
        }
        read_typed_number();
        g.gizmo_hit = {};
        Transform t;
        if (const std::optional<float> typed = typed_amount()) {
            t = typed_gizmo(g.gizmo_drag, *typed);
        } else {
            const GizmoSnap snap = snap_now();
            t = drag_gizmo(g.gizmo_drag, view_camera(size), size.x, size.y, mouse, snap);
            if (g.snap_objects && g.gizmo_drag.mode == GizmoMode::Move) {
                t = snap_move(text ? g.shown : g.eval, *o, t, size, mouse);
            }
        }
        if (g.gizmo_lead_moves) set_gizmo_transform(*o, t, text);
        for (const Editor::GizmoMember& m : g.gizmo_group) {
            if (Object* mo = gizmo_object(m.id)) {
                set_gizmo_transform(*mo, follow_gizmo(g.gizmo_drag, t, m.start, m.parent), m.id == kTextObjectId);
            }
        }
        return;
    }
    finish_gizmo();
}

// 選んだ文字を動かすギズモ (M2-10)。持ち主がギズモで動かせて (選んでいる・見えている・ロックしていない)、文字を選んでいれば
// 原点 = 選んだ文字の中心 (ドラッグ中は動かした所)。軸はワールドの X・Y・Z (文字の座標に直して横・縦だけ使う)
std::optional<GizmoFrame> letter_gizmo(ImVec2 size, float length) {
    sync_letters();
    if (g.letters.empty() || g.gizmo_dragging || g.select_only) return std::nullopt;
    const Object* owner = letter_owner();
    if (!owner || !gizmo_target_of(owner->id)) return std::nullopt;
    if (!g.letter_dragging) {
        const std::optional<text3d::Bounds> b = picked_letters_bounds(*owner);
        if (!b) return std::nullopt;
        const text3d::Mat4 w = world_matrix(g.shown, *owner);
        const Vec3 c = (b->min + b->max) * 0.5f;
        const text3d::Vec4 p = w * text3d::Vec4{c.x, c.y, c.z, 1.0f};
        g.letter_center = {p.x, p.y, p.z};
    }
    Object proxy;  // 選んだ文字の中心に置いた、親の無い点 (ギズモの計算だけに使う)
    proxy.transform.position = g.letter_center;
    return make_gizmo(g.shown, proxy, g.gizmo_mode, view_camera(size), size.x, size.y, length);
}

void handle_letter_gizmo(ImVec2 size, const GizmoFrame& frame) {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mn = ImGui::GetItemRectMin();
    const text3d::Vec2 mouse{io.MousePos.x - mn.x, io.MousePos.y - mn.y};
    const Object* owner = letter_owner();
    if (!g.letter_dragging) {
        g.gizmo_hover = owner && ImGui::IsItemHovered()
                            ? hit_gizmo(frame, g.gizmo_mode, mouse, ui::px(ui::kGizmoHit), ui::px(ui::kGizmoCenter))
                            : GizmoHandle::None;
    }
    if (ImGui::IsItemActivated()) g.gizmo_pressed = false;
    if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && owner &&
        g.gizmo_hover != GizmoHandle::None) {
        g.gizmo_pressed = true;
        Object* slot = kerning_slot(*owner);
        if (g.gizmo_mode != GizmoMode::Move) {
            notify(from_utf8(with_keys("選んだ文字は動かすだけです (移動< {tool_move}>。横はカーニング、縦はベースラインシフト)")));
        } else if (!slot) {
            notify(L"ロック中の文字は動かせません");
        } else {
            Object proxy;
            proxy.transform.position = g.letter_center;
            g.gizmo_drag = begin_gizmo_drag(g.shown, proxy, GizmoMode::Move, g.gizmo_hover, frame, mouse);
            g.letter_dragging = true;
            g.letter_start = slot->kerning;
            const text3d::Mat4 w = world_matrix(g.shown, *owner);
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) g.letter_linear.m[r][c] = w.m[r][c];
            }
        }
    }
    if (!g.letter_dragging) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        g.letter_dragging = false;
        cancel_gizmo();  // シーンを確定したときに戻す
        return;
    }
    Object* slot = owner ? eval_object(owner->id) : nullptr;
    if (!slot) {
        g.letter_dragging = false;
        return;
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const GizmoSnap snap = snap_now();
        const Transform t = drag_gizmo(g.gizmo_drag, view_camera(size), size.x, size.y, mouse, snap);
        const Vec3 moved = t.position - g.gizmo_drag.start.position;
        g.letter_center = t.position;
        const Vec3 d = world_to_parent(g.letter_linear, moved);  // 文字の座標で動かした量
        Kerning k = g.letter_start;
        move_letters(k, g.letters, display_text(owner->text.string), d.x, d.y);
        slot->kerning = std::move(k);
        track(true);
        g.pending_commit = false;  // 離したときに 1 回だけ確定する
        return;
    }
    g.letter_dragging = false;
    g.pending_commit = true;
}

namespace {

ImU32 axis_color(int i, bool hot) {
    if (hot) return ui::color::text;
    return i == 0 ? ui::color::axis_x : i == 1 ? ui::color::axis_y : ui::color::axis_z;
}

}  // namespace

void draw_gizmo(ImDrawList* dl, ImVec2 pos, const GizmoFrame& gz) {
    if (!gz.visible) return;
    const GizmoHandle active = g.gizmo_dragging ? g.gizmo_drag.handle : g.gizmo_hover;
    const auto at = [&](text3d::Vec2 p) { return ImVec2(pos.x + p.x, pos.y + p.y); };
    const ImVec2 o = at(gz.origin);
    const float line = ui::px(ui::kLineBold), tip = ui::px(ui::kGizmoTip);
    constexpr GizmoHandle kAxes[3] = {GizmoHandle::X, GizmoHandle::Y, GizmoHandle::Z};
    for (int i = 0; i < 3; ++i) {
        const auto k = static_cast<std::size_t>(i);
        const ImU32 col = axis_color(i, active == kAxes[i]);
        if (g.gizmo_mode == GizmoMode::Rotate) {
            const std::vector<text3d::Vec2>& ring = gz.rings[k];
            for (std::size_t j = 1; j < ring.size(); ++j) {
                if (std::isnan(ring[j - 1].x) || std::isnan(ring[j].x)) continue;
                dl->AddLine(at(ring[j - 1]), at(ring[j]), col, line);
            }
            continue;
        }
        if (!gz.tip_visible[k]) continue;
        const ImVec2 t = at(gz.tips[k]);
        dl->AddLine(o, t, col, line);
        const float dx = t.x - o.x, dy = t.y - o.y;
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len < 1.0f) continue;
        const ImVec2 d(dx / len, dy / len), n(-d.y, d.x);
        if (g.gizmo_mode == GizmoMode::Move) {
            // 矢印の先
            dl->AddTriangleFilled(ImVec2(t.x + d.x * tip * 1.6f, t.y + d.y * tip * 1.6f),
                                  ImVec2(t.x + n.x * tip * 0.7f, t.y + n.y * tip * 0.7f),
                                  ImVec2(t.x - n.x * tip * 0.7f, t.y - n.y * tip * 0.7f), col);
        } else {
            dl->AddRectFilled(ImVec2(t.x - tip * 0.6f, t.y - tip * 0.6f), ImVec2(t.x + tip * 0.6f, t.y + tip * 0.6f), col);
        }
    }
    if (g.gizmo_mode != GizmoMode::Rotate) {
        const float c = ui::px(ui::kGizmoCenter);
        const ImU32 col = active == GizmoHandle::All ? ui::color::accent : ui::color::text;
        dl->AddRect(ImVec2(o.x - c, o.y - c), ImVec2(o.x + c, o.y + c), col, 0.0f, 0, ui::px(ui::kLine));
    }
}

// ピボット (回転・拡大縮小の中心) の点
void draw_pivot(ImDrawList* dl, ImVec2 pos, const GizmoFrame& gz) {
    if (!gz.visible) return;
    const ImVec2 o(pos.x + gz.origin.x, pos.y + gz.origin.y);
    dl->AddCircleFilled(o, ui::px(ui::kPivotDot), ui::color::text);
    dl->AddCircle(o, ui::px(ui::kPivotDot), ui::color::bg, 0, ui::px(ui::kLine));
}

// ドラッグ中に動かした量 (打っているときは打った数値) をマウスの横に出す
void draw_gizmo_amount(ImDrawList* dl, ImVec2 pos, ImVec2 size) {
    if (!g.gizmo_dragging) return;
    const Object* o = g.gizmo_id == kTextObjectId ? find_object(g.shown, kTextObjectId) : eval_object(g.gizmo_id);
    if (!o) return;
    const Transform& s0 = g.gizmo_drag.start;
    const Transform& now = o->transform;
    const GizmoHandle h = g.gizmo_drag.handle;
    const int i = h == GizmoHandle::X ? 0 : h == GizmoHandle::Y ? 1 : h == GizmoHandle::Z ? 2 : -1;
    const char* const kAxis[3] = {"X", "Y", "Z"};
    const auto comp = [](Vec3 v, int k) { return k == 0 ? v.x : k == 1 ? v.y : v.z; };
    char buf[128];
    const bool typing = !g.gizmo_typed.empty();
    const char* unit = g.gizmo_drag.mode == GizmoMode::Rotate ? "°" : g.gizmo_drag.mode == GizmoMode::Scale ? "%" : "";
    const char* name = i >= 0 ? kAxis[i] : "XYZ";
    if (typing) {
        std::snprintf(buf, sizeof(buf), "%s  %s%s", name, g.gizmo_typed.c_str(), unit);
    } else if (g.gizmo_drag.mode == GizmoMode::Move) {
        const Vec3 d = g.gizmo_drag.parent * (now.position - s0.position);  // ワールドで動かした量
        if (i >= 0) {
            std::snprintf(buf, sizeof(buf), "%s  %+.1f", name, static_cast<double>(comp(d, i)));
        } else {
            std::snprintf(buf, sizeof(buf), "X %+.1f  Y %+.1f  Z %+.1f", static_cast<double>(d.x),
                          static_cast<double>(d.y), static_cast<double>(d.z));
        }
    } else if (g.gizmo_drag.mode == GizmoMode::Rotate) {
        std::snprintf(buf, sizeof(buf), "%s  %+.1f°", name, static_cast<double>(comp(now.rotation - s0.rotation, std::max(i, 0))));
    } else {
        const int k = std::max(i, 0);
        const float from = comp(s0.scale, k);
        const float ratio = std::abs(from) > 1e-6f ? comp(now.scale, k) / from : 1.0f;
        std::snprintf(buf, sizeof(buf), "%s  %.1f%%", name, static_cast<double>(ratio * 100.0f));
    }
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 ts = ImGui::CalcTextSize(buf);
    const float pad = ui::px(ui::space::xs), off = ui::px(ui::kDragLabelOffset);
    ImVec2 at(io.MousePos.x + off, io.MousePos.y + off);
    at.x = std::min(at.x, pos.x + size.x - ts.x - pad * 2.0f);
    at.y = std::min(at.y, pos.y + size.y - ts.y - pad * 2.0f);
    dl->AddRectFilled(at, ImVec2(at.x + ts.x + pad * 2.0f, at.y + ts.y + pad * 2.0f), ui::color::raised,
                      ui::px(ui::kRadiusFrame));
    dl->AddText(ImVec2(at.x + pad, at.y + pad), typing ? ui::color::accent : ui::color::text, buf);
}

// 吸い付いた所の印 (点: ◇、面: 四角)
void draw_snap_mark(ImDrawList* dl, ImVec2 pos, ImVec2 size) {
    if (!g.gizmo_dragging || g.gizmo_hit.kind == SnapKind::None) return;
    const text3d::ScreenPoint p = text3d::project_to_screen(view_camera(size).view_proj, g.gizmo_hit.at, size.x, size.y);
    if (!p.visible) return;
    const ImVec2 c(pos.x + p.x, pos.y + p.y);
    const float r = ui::px(ui::kSnapMark);
    if (g.gizmo_hit.kind == SnapKind::Point) {
        ui::draw_diamond(dl, c, r, ui::color::accent, true);
    } else {
        dl->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), ui::color::accent, 0.0f, 0, ui::px(ui::kLineBold));
    }
}

}  // namespace scene3d::plugin::editor
