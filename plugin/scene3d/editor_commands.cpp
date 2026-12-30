// オブジェクトの選択と、追加・複製・分割・グループ・親子・削除などの操作 (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstring>

#include "common.hpp"
#include "scene3d/kerning.hpp"
#include "scene3d/light.hpp"
#include "scene3d/object_edit.hpp"

namespace scene3d::plugin::editor {

namespace {

// id を最後に選んだもの (設定に出すもの) にする。選んでいるものの並びは変えない
void make_active(const std::string& id) {
    g.picked_anim.clear();
    g.picked_modifier.clear();
    if (id == kTextObjectId) {
        g.sel = Selection::Text;
        g.sel_id.clear();
    } else {
        g.sel = Selection::Object;
        g.sel_id = id;
    }
}

}  // namespace

void select_object(const std::string& id) {
    make_active(id);
    g.picked.assign(1, id);
}

void select_scene(Selection which) {
    g.sel = which;
    g.sel_id.clear();
    g.picked.clear();
}

void deselect_objects() {
    if (g.sel == Selection::Object || g.sel == Selection::Text) select_scene(Selection::None);
}

// 選んでいるオブジェクト (シーンにあるものだけ。最後 = 設定に出すもの)
std::vector<std::string> picked_ids() {
    std::vector<std::string> out;
    if (g.sel != Selection::Object && g.sel != Selection::Text) return out;
    const std::string active = g.sel == Selection::Text ? std::string(kTextObjectId) : g.sel_id;
    for (const std::string& id : g.picked) {
        if (id != active && find_object(g.eval, id)) out.push_back(id);
    }
    if (find_object(g.eval, active)) out.push_back(active);
    return out;
}

bool is_picked(const std::string& id) {
    if (g.sel != Selection::Object && g.sel != Selection::Text) return false;
    return std::find(g.picked.begin(), g.picked.end(), id) != g.picked.end();
}

namespace {

// Ctrl + クリック: 選ぶ・外す
void toggle_pick(const std::string& id) {
    std::vector<std::string> ids = picked_ids();
    const auto it = std::find(ids.begin(), ids.end(), id);
    if (it == ids.end()) {
        ids.push_back(id);
    } else if (ids.size() > 1) {
        ids.erase(it);
    }
    g.picked = ids;
    make_active(ids.back());
}

}  // namespace

// 一覧の行 (親の下に子。閉じた親の子は出さない)。検索中は、名前か種類の合う物と、その親だけ
std::vector<TreeRow> outliner_rows() {
    if (const SearchQuery query(g.outliner_query); !query.empty()) {
        return find_tree_rows(g.eval, [&](const Object& o) { return object_matches(query, o, object_label(o)); });
    }
    return tree_rows(g.eval, [](const std::string& id) { return g.collapsed.count(id) > 0; });
}

namespace {

// Shift + クリック (一覧): 最後に選んだものから id までの行 (一覧に見えている並び) をまとめて選ぶ
void range_pick(const std::string& id) {
    const std::vector<std::string> ids = picked_ids();
    if (ids.empty()) {
        select_object(id);
        return;
    }
    const std::vector<TreeRow> rows = outliner_rows();
    const auto index = [&](const std::string& x) {
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (g.eval.objects[rows[i].index].id == x) return i;
        }
        return rows.size();
    };
    const std::size_t a = index(ids.back()), b = index(id);
    if (a >= rows.size() || b >= rows.size()) {
        select_object(id);
        return;
    }
    g.picked.clear();
    for (std::size_t i = std::min(a, b); i <= std::max(a, b); ++i) {
        const std::string& x = g.eval.objects[rows[i].index].id;
        if (x != id && !rows[i].context) g.picked.push_back(x);  // 検索に合わない親は、押したときだけ
    }
    g.picked.push_back(id);
    make_active(id);
}

}  // namespace

// Ctrl+A: オブジェクトを全部選ぶ (最後に選んでいたものはそのまま)。一覧で検索中は、合ったものだけ
void select_all() {
    std::vector<std::string> all;
    if (g.outliner_query.empty()) {
        for (const Object& o : g.eval.objects) all.push_back(o.id);
    } else {
        for (const TreeRow& row : outliner_rows()) {
            if (!row.context) all.push_back(g.eval.objects[row.index].id);
        }
    }
    if (all.empty()) return;
    const std::vector<std::string> before = picked_ids();
    if (const auto it = before.empty() ? all.end() : std::find(all.begin(), all.end(), before.back()); it != all.end()) std::rotate(it, it + 1, all.end());
    g.picked = std::move(all);
    make_active(g.picked.back());
}

// クリックで選ぶ (Ctrl: 足す・外す、Shift: 一覧では範囲・視点では足す・外す)
void click_select(const std::string& id, bool in_list) {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl || (io.KeyShift && !in_list)) {
        toggle_pick(id);
    } else if (io.KeyShift) {
        range_pick(id);
    } else {
        select_object(id);
    }
}

// 文字ごとのカーニング (M2-10) の選んでいる文字
// 文字を選べるオブジェクト (選んでいる文字のオブジェクト。描くシーン g.shown のもの)。無ければ null
const Object* letter_owner() {
    const std::string active = g.sel == Selection::Text     ? std::string(kTextObjectId)
                               : g.sel == Selection::Object ? g.sel_id
                                                            : std::string();
    if (active.empty()) return nullptr;
    const Object* o = find_object(g.shown, active);
    return o && o->type == ObjectType::Text ? o : nullptr;
}

// 選んでいる文字を今の選択・文字列に合わせる (持ち主が選ばれていない・文字列が変わったら空)
void sync_letters() {
    const Object* o = letter_owner();
    if (!o) {
        if (!g.letter_dragging) g.letters.clear();
        return;
    }
    const std::string text = kerning_text(display_text(o->text.string));
    if (o->id != g.letters_of || text != g.letters_text) {
        g.letters.clear();
        g.letters_of = o->id;
        g.letters_text = text;
    }
}

// カーニングを書き換える所 (g.eval のオブジェクト。ダイアログの文字はシーンデータの項目)。番号は今の文字列に合わせる。
// ロック中なら null
Object* kerning_slot(const Object& shown) {
    Object* slot = eval_object(shown.id);
    if (!slot || is_locked(g.eval, *slot)) return nullptr;
    remap_kerning(slot->kerning, display_text(shown.text.string));
    return slot;
}

void add_shape_later(BasicShapeKind kind) {
    later([kind] {
        select_object(add_shape(g.scene, kind));
        structure_changed();
    });
}

void add_extrude_later(ProfileKind kind) {
    later([kind] {
        const std::string id = add_extrude(g.scene, kind);
        select_object(id);
        structure_changed();
        if (kind == ProfileKind::Path) open_path_editor(id);  // 足したらすぐ描けるように
    });
}

void add_revolve_later() {
    later([] {
        const std::string id = add_revolve(g.scene);
        select_object(id);
        structure_changed();
        open_path_editor(id);  // 足したらすぐ断面を描けるように
    });
}

void add_sweep_later() {
    later([] {
        const std::string id = add_sweep(g.scene);
        select_object(id);
        structure_changed();
        open_path_editor(id, 0);  // 足したらすぐレールを描けるように
    });
}

void add_helix_later() {
    later([] {
        select_object(add_helix(g.scene));
        structure_changed();
    });
}

void add_light_later(LightType type) {
    later([type] {
        select_object(add_light(g.scene, type));
        structure_changed();
    });
}

void add_volume_later(VolumePreset preset) {
    later([preset] {
        select_object(add_volume(g.scene, preset));
        structure_changed();
    });
}

void add_motes_later(MotesPreset preset) {
    later([preset] {
        select_object(add_motes(g.scene, preset));
        structure_changed();
    });
}

// カメラを足す (M2-1): 今の視点のカメラの場所・向き・画角で。足したカメラを描画カメラにする
void add_camera_later() {
    later([] {
        Camera world = view_cam_in(g.eval);
        world.id.clear();
        world.name.clear();
        select_object(add_camera(g.scene, world, true));
        structure_changed();
    });
}

// モデルのファイルを選ぶ (glTF・OBJ・SVG)。選ばなければ空
std::wstring choose_model_file() {
    std::wstring chosen;
    if (!choose_open_path(g.hwnd, L"モデル",
                          L"モデル (*.gltf;*.glb;*.obj;*.svg)\0*.gltf;*.glb;*.obj;*.svg\0glTF (*.gltf;*.glb)\0*.gltf;*.glb\0"
                          L"OBJ (*.obj)\0*.obj\0SVG (*.svg)\0*.svg\0すべてのファイル (*.*)\0*.*\0",
                          chosen)) {
        return {};
    }
    return chosen;
}

// 選んだファイルを読む (エディタとメディアオブジェクトの共有の作り置きに入る。裏のスレッドは同じものを使う)
std::shared_ptr<const ModelFile> load_model(const std::string& path) {
    const std::optional<FileStamp> stamp = stat_file(path);
    if (!stamp) {
        auto f = std::make_shared<ModelFile>();
        f->format = model_format_of(path);
        f->error = "ファイルが見つかりません";
        return f;
    }
    return state().shapes.models.get(*stamp);
}

void add_model_later() {
    later([] {
        const std::wstring chosen = choose_model_file();
        if (chosen.empty()) return;
        const std::string path = u8(chosen);
        const std::shared_ptr<const ModelFile> file = load_model(path);
        // 読めなくても足す (代わりの箱と理由を出す。ファイルを選び直せる)
        select_object(add_model(g.scene, make_asset_path(path, project_file()), *file));
        structure_changed();
    });
}

// 選んでいるもののうち、ダイアログの文字以外 (複製・コピーできるもの)
std::vector<std::string> picked_shapes() {
    std::vector<std::string> ids = picked_ids();
    std::erase(ids, std::string(kTextObjectId));
    return ids;
}

// 足した・貼ったものを選ぶ
void select_added(const std::vector<std::string>& added) {
    if (added.empty()) return;
    g.picked = added;
    make_active(added.back());
}

void duplicate_later() {
    // 親と子を一緒に選んでいたら親だけ (子は親と一緒に複製される)
    const std::vector<std::string> ids = topmost(g.scene, picked_shapes());
    if (ids.empty()) return;
    later([ids] {
        std::vector<std::string> added;
        for (const std::string& id : ids) {
            std::string a = duplicate_object(g.scene, id);
            if (!a.empty()) added.push_back(std::move(a));
        }
        if (added.empty()) return;
        select_added(added);
        structure_changed();
    });
}

void copy_selection() {
    // グループ・親は中身 (子孫) も一緒に。ダイアログの文字はコピーに入らない
    const std::vector<std::string> top = topmost(g.scene, picked_shapes());
    if (top.empty()) return;
    const std::vector<std::string> ids = with_descendants(g.scene, top);
    ImGui::SetClipboardText(copy_objects(g.scene, ids).c_str());
}

void paste_later() {
    const char* clip = ImGui::GetClipboardText();
    std::string text = clip ? clip : "";
    later([text = std::move(text)] {
        const std::vector<std::string> added = paste_objects(g.scene, text);
        if (added.empty()) {
            notify(L"貼り付けられるオブジェクトがありません");
            return;
        }
        g.outliner_query.clear();  // 貼った物が、一覧の絞り込みで隠れないように
        select_added(added);
        structure_changed();
    });
}

//---------------------------------------------------------------------
//	親子・グループ (S4-4)
//---------------------------------------------------------------------
// 親子を変える操作 (op が変えたら true)。見た目の場所を保つよう位置・回転・拡大率を直す (core hierarchy)。
// ダイアログの文字の位置・回転・拡大率はダイアログの値なので、操作の前にシーンへ入れておき、変わった分を
// シーンデータと同じ操作でダイアログの「文字の配置」へ書く (本体の Undo 1 回で両方戻る)
bool hierarchy_op(const std::function<bool(Scene&)>& op) {
    Scene s = g.scene;
    const auto text_of = [](Scene& sc) -> Object* {
        for (Object& o : sc.objects) {
            if (o.id == kTextObjectId) return &o;
        }
        return nullptr;
    };
    Object* text = text_of(s);
    // ダイアログの位置が今のピボットのものなら (ピボットを変えて確定前でなければ)、ダイアログの値で直せる
    const bool text_live = text && g.has_look && same_vec3(text->transform.pivot, g.text_pivot_host);
    if (text_live) {
        text->transform.position = g.look.transform.position;
        text->transform.rotation = g.look.transform.rotation;
        text->transform.scale = g.look.transform.scale;
    }
    if (!op(s)) return false;
    if (text_live) {
        if (Object* t = text_of(s)) {
            Transform& look = g.look.transform;
            const Vec3 sv = t->transform.scale;
            const float sc = (sv.x + sv.y + sv.z) / 3.0f;  // ダイアログの拡大率は 1 つ (親の拡大率が軸ごとに違えば平均)
            unsigned mask = 0;
            if (!same_vec3(t->transform.position, look.position)) mask |= kPlacePosition;
            if (!same_vec3(t->transform.rotation, look.rotation)) mask |= kPlaceRotation;
            if (sc != look.scale.x || sv.x != sv.y || sv.y != sv.z) mask |= kPlaceScale;
            look.position = t->transform.position;
            look.rotation = t->transform.rotation;
            look.scale = {sc, sc, sc};
            g.pending_place |= mask;
            // シーンデータのダイアログの文字には位置・回転・拡大率を持たない (ピボットだけ)
            t->transform.position = {0.0f, 0.0f, 0.0f};
            t->transform.rotation = {0.0f, 0.0f, 0.0f};
            t->transform.scale = {1.0f, 1.0f, 1.0f};
        }
    }
    g.scene = std::move(s);
    structure_changed();
    return true;
}

// 選んでいるもののうちロックしていないもの (親のロックも見る)。ロック中のものがあれば locked = true
std::vector<std::string> picked_unlocked(bool* locked) {
    std::vector<std::string> ids;
    for (const std::string& id : picked_ids()) {
        const Object* o = find_object(g.eval, id);
        if (!o) continue;
        if (is_locked(g.eval, *o)) {
            if (locked) *locked = true;
        } else {
            ids.push_back(id);
        }
    }
    return ids;
}

// 出す範囲 (M2-5): 選んだオブジェクトの始め (start) / 終わりを今の時間に (AE の Alt+[ / Alt+])
void trim_picked(bool start) {
    const double t = snap_time(g.time);
    bool changed = false, blocked = false;
    for (const std::string& id : picked_unlocked()) {
        Object* o = id == kTextObjectId ? nullptr : eval_object(id);  // 3Dテキストの範囲は本体のオブジェクトの長さ
        if (!o) continue;
        if (start) {
            if (o->time_out >= 0.0f && time_reached(t, static_cast<double>(o->time_out))) {
                blocked = true;
                continue;
            }
            const std::vector<std::string> one{id};
            move_edge_keys(g.scene, one, static_cast<double>(o->time_in), t, key_tolerance());  // 端のキーもついていく
            o->time_in = static_cast<float>(t);
        } else {
            const double in = o->time_in;
            if (t <= in + same_time_width(in)) {
                blocked = true;
                continue;
            }
            if (o->time_out >= 0.0f) {
                const std::vector<std::string> one{id};
                move_edge_keys(g.scene, one, static_cast<double>(o->time_out), t, key_tolerance());
            }
            o->time_out = static_cast<float>(t);
        }
        changed = true;
    }
    if (changed) track(true);
    if (blocked) notify(L"始めは終わりより前、終わりは始めより後にだけ置けます");
}

// 選んだオブジェクトを今の時間で 2 つに分ける (AE の Ctrl+Shift+D)。ロック中・3Dテキストは分けない
void split_later() {
    std::vector<std::string> ids = topmost(g.scene, picked_unlocked());
    std::erase(ids, std::string(kTextObjectId));
    if (ids.empty()) return;
    const double t = snap_time(g.time);
    later([ids, t] {
        std::vector<std::string> added;
        for (const std::string& id : ids) {
            std::string a = split_object(g.scene, id, t);
            if (!a.empty()) added.push_back(std::move(a));
        }
        if (added.empty()) {
            notify(L"今の時間が出す範囲の中 (端を除く) にあるオブジェクトだけ分けられます");
            return;
        }
        select_added(added);
        structure_changed();
    });
}

// ids (ドラッグで運んだもの・選んでいるもの) の親を parent にする。見た目の場所は変えない
void set_parent_later(std::vector<std::string> ids, std::string parent) {
    later([ids = std::move(ids), parent = std::move(parent)] {
        bool refused = false;
        const bool changed = hierarchy_op([&](Scene& s) {
            bool any = false;
            for (const std::string& id : topmost(s, ids)) {
                const Object* o = find_object(s, id);
                if (!o || o->parent == parent) continue;
                if (is_locked(s, *o) || !can_set_parent(s, id, parent)) {
                    refused = true;
                    continue;
                }
                any |= set_parent_keep_world(s, id, parent, g.time, host_controls());
            }
            return any;
        });
        if (refused) {
            notify(L"ロック中のもの・自分の中 (子や孫) には移せません");
        } else if (changed) {
            clear_notice(Notice::Other);
        }
        if (changed && !parent.empty()) g.collapsed.erase(parent);  // 入れた先を開いて見せる
    });
}

// タイムラインの名前のドラッグ (M2-15): ids を target の前・後ろ (同じ親の中) か、グループの中へまとめて動かす。見た目の場所は変えない
void move_objects_later(std::vector<std::string> ids, std::string target, DropPlace place) {
    later([ids = std::move(ids), target = std::move(target), place] {
        const Object* at = find_object(g.scene, target);
        if (!at) return;
        const std::string parent = place == DropPlace::Into ? target : at->parent;
        std::vector<std::string> free;
        bool refused = false;
        for (const std::string& id : topmost(g.scene, ids)) {
            const Object* o = find_object(g.scene, id);
            if (!o || id == target) continue;
            // 同じ親の中の並べ替えはロック中でもできる (見た目は変わらない)
            if (!can_set_parent(g.scene, id, parent) || (o->parent != parent && is_locked(g.scene, *o))) {
                refused = true;
                continue;
            }
            free.push_back(id);
        }
        const bool changed = !free.empty() && hierarchy_op([&](Scene& s) {
            return move_objects(s, free, target, place, g.time, host_controls());
        });
        if (refused) {
            notify(L"ロック中のもの・自分の中 (子や孫) には移せません");
        } else if (changed) {
            clear_notice(Notice::Other);
        }
        if (changed && place == DropPlace::Into) g.collapsed.erase(target);  // 一覧でも、入れた先を開いて見せる
    });
}

// Ctrl+G: 選んでいるものを新しいグループにまとめる。原点は中身の外接直方体の中心。
// boolean があれば、くり抜き・合体のグループにまとめる (一覧の順で 1 つめが元、ほかはその組み合わせ方。S6-6)
void group_later(std::optional<BooleanOp> boolean) {
    bool locked = false;
    const std::vector<std::string> ids = picked_unlocked(&locked);
    if (locked) notify(L"ロック中のものはグループにまとめられません");
    if (ids.empty()) return;
    later([ids, boolean] {
        hierarchy_op([&](Scene& s) {
            const std::vector<std::string> top = topmost(s, ids);
            if (top.empty()) return false;
            // 中身の外接直方体 (ワールド) の中心。ダイアログの文字は描くシーン (g.shown) の値で
            std::optional<text3d::Bounds> box;
            for (const std::string& id : top) {
                const Object* o = find_object(g.shown, id);
                if (!o) continue;
                const text3d::Bounds b = world_bounds(body_of(g.shown, *o));
                if (!box) {
                    box = b;
                } else {
                    box->min = {std::min(box->min.x, b.min.x), std::min(box->min.y, b.min.y), std::min(box->min.z, b.min.z)};
                    box->max = {std::max(box->max.x, b.max.x), std::max(box->max.y, b.max.y), std::max(box->max.z, b.max.z)};
                }
            }
            const Vec3 center = box ? (box->min + box->max) * 0.5f : Vec3{0.0f, 0.0f, 0.0f};
            const std::string gid = boolean ? make_boolean_group(s, top, *boolean, center, g.time, host_controls())
                                            : group_objects(s, top, center, g.time, host_controls());
            if (gid.empty()) return false;
            select_object(gid);
            return true;
        });
    });
}

// Ctrl+Shift+G: 選んでいるグループを解除する (中身はグループの親へ。見た目は変わらない)。中身を選ぶ
void ungroup_later() {
    std::vector<std::string> groups;
    for (const std::string& id : picked_unlocked()) {
        const Object* o = find_object(g.eval, id);
        if (o && is_group(*o)) groups.push_back(id);
    }
    if (groups.empty()) return;
    later([groups] {
        std::vector<std::string> contents;
        hierarchy_op([&](Scene& s) {
            for (const std::string& id : groups) {
                for (std::string& c : ungroup(s, id, g.time, host_controls())) contents.push_back(std::move(c));
            }
            return true;
        });
        if (!contents.empty()) {
            select_added(contents);
        } else {
            select_scene(Selection::None);
        }
    });
}

// 空のグループを足す (選んでいるものがあれば、その中身にはせず一番上に)。boolean: くり抜き・合体のグループ (S6-6)
void add_group_later(bool boolean) {
    later([boolean] {
        select_object(boolean ? add_boolean_group(g.scene) : add_group(g.scene));
        structure_changed();
    });
}

void delete_later() {
    bool locked = false;
    const std::vector<std::string> ids = picked_unlocked(&locked);
    if (locked) notify(L"ロック中のオブジェクトは削除できません (一覧でロック解除してください)");
    if (ids.empty()) return;
    later([ids] {
        const bool changed = hierarchy_op([&](Scene& s) {
            // グループは中身も消す (ロック中の中身は残す)。ほかの親を消したときの子は残し、上の親へ移す
            std::vector<std::string> doomed;
            for (const std::string& id : ids) {
                const Object* o = find_object(s, id);
                if (!o) continue;
                const std::string one[1] = {id};
                for (const std::string& d : is_group(*o) ? with_descendants(s, one) : std::vector<std::string>{id}) {
                    const Object* x = find_object(s, d);
                    if (x && (d == id || !x->locked) && std::find(doomed.begin(), doomed.end(), d) == doomed.end()) {
                        doomed.push_back(d);
                    }
                }
            }
            return delete_keep_children(s, doomed, g.time, host_controls()) > 0;
        });
        if (!changed) return;
        std::erase_if(g.picked, [&](const std::string& id) { return !find_object(g.scene, id); });
        const bool active_gone = (g.sel == Selection::Object && !find_object(g.scene, g.sel_id)) ||
                                 (g.sel == Selection::Text && !find_object(g.scene, kTextObjectId));
        if (active_gone) {
            if (!g.picked.empty()) {
                make_active(g.picked.back());
            } else {
                select_scene(Selection::None);
            }
        }
    });
}

// 選んでいるモデル (最後にクリックしたものがモデルでなければ null)
const Object* picked_model() {
    const Object* o = g.sel == Selection::Object ? find_object(g.eval, g.sel_id) : nullptr;
    return o && o->type == ObjectType::Model ? o : nullptr;
}

namespace {

// 3Dテキストを足したとき: ダイアログの文字の項目を初めの値にする (次の確定で、シーンデータと同じ操作で書く)。
// 項目の値は本体のオブジェクトに残っているので、前の版で置いた 3Dシーンや、一度消して足し直したときは、
// 前の値 (前の版の初めの値 = 金・黒の縁取りなど) のまま出てしまうため (12/23 ゆむさん)
void reset_text_items() {
    const std::vector<TextItemInfo>& infos = text_item_infos();
    const bool known = g.has_look && g.items.values.size() == infos.size();
    if (!known) g.items.values.assign(infos.size(), ItemValue{});
    for (std::size_t i = 0; i < infos.size(); ++i) {
        // エディタの「元に戻す」で戻せる項目だけ (文字アニメはそのまま。グラデの色は書けないが、グラデーションがオフに戻る)
        if (!undoable_item(i) || (known && g.items.values[i] == infos[i].initial)) continue;
        if (known && infos[i].kind == ItemKind::Text) g.text_before_reset = g.items.values[i].str;
        g.items.values[i] = infos[i].initial;
        g.pending_items.push_back(i);
    }
    g.pending_items_reset = true;
    if (known) apply_items_local();
}

}  // namespace

void add_text_later() {
    later([] {
        if (!add_dialog_text(g.scene)) return;
        reset_text_items();
        select_object(kTextObjectId);
        structure_changed();
    });
}

}  // namespace scene3d::plugin::editor
