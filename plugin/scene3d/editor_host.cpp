// 本体とのやり取り: 時間・シーンを開く・保存・確定・元に戻す・ダイアログの文字の項目の書き戻し (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <any>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

#include "common.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene_store.hpp"

namespace scene3d::plugin::editor {

// オブジェクトの最新の形 (まだ無ければ null)。描画・枠・当たり判定と、散布で置く面 (M2-50) に使う
std::shared_ptr<const BuiltShape> worker_shape(const Object& o) { return g.worker ? g.worker->shape(o.id) : nullptr; }

//---------------------------------------------------------------------
//	小物
//---------------------------------------------------------------------
std::string u8(const std::wstring& s) { return to_utf8(s); }

void request_frame() {
    g.extra_frames = std::max(g.extra_frames, 2);
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

// フレームを描き終えてから行う (WM_APP_DEFERRED)
void later(std::function<void()> fn) { g.deferred.push_back(std::move(fn)); }

//---------------------------------------------------------------------
//	時間
//---------------------------------------------------------------------
double edit_fps() {
    const double fps = g.has_host_time ? g.host_time.fps : g.scene.settings.fps;
    return fps > 0.0 ? fps : 60.0;
}
// 同じ時間とみなす幅 (半フレーム)
double key_tolerance() { return 0.5 / edit_fps(); }
// フレームの境目に合わせる
double snap_time(double t) { return std::max(std::round(t * edit_fps()) / edit_fps(), 0.0); }

// 本体の「コントロール1〜4」の値 (まだ本体が描いていなければ、シーンの既定値)
std::span<const float> host_controls() {
    if (!g.has_host_time) return {};
    const std::size_t n = std::min(g.scene.controls.size(), kControlCount);
    return std::span<const float>(g.host_time.controls.data(), n);
}

// その瞬間のシーンを作り直す
void refresh_eval() { g.eval = evaluate(g.scene, g.time, host_controls()); }

// メディアオブジェクトが描いた時間を読む (本体のカーソルが動いた・再生中)
void refresh_host_time() {
    ObjectTime t;
    std::uint64_t version = 0;
    if (!g.object || !find_object_time(g.object, t, version)) return;
    if (g.has_host_time && version == g.host_time_version) return;
    g.host_time = t;
    g.host_time_version = version;
    g.has_host_time = true;
    if (!g.scrubbing && !g.seek_pending && !g.playing) g.time = t.scene_time;
    g.view_dirty = true;
}

//---------------------------------------------------------------------
//	本体とのやり取り
//---------------------------------------------------------------------
// 本体の現在のシーンの設定 (新しいシーン用)
Settings host_settings() {
    Settings s;
    if (state().edit && state().edit->get_edit_info) {
        EDIT_INFO info{};
        state().edit->get_edit_info(&info, static_cast<int>(sizeof(info)));
        s = settings_from_edit_info(info);
    }
    return s;
}

// 選択中のオブジェクトを調べ直す
void refresh_focus() {
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_read_section_param) return;
    struct Param {
        OBJECT_HANDLE focus = nullptr;
        bool ours = false;
        std::string data;
    } p;
    edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        q.focus = es->get_focus_object ? es->get_focus_object() : nullptr;
        if (!q.focus || !es->find_effect) return;
        EFFECT_HANDLE effect = es->find_effect(q.focus, kFilterName);
        q.ours = effect != nullptr;
        if (effect && es->get_effect_item_value) {
            if (const char* v = es->get_effect_item_value(effect, kItemSceneData)) q.data = v;
        }
    });
    g.focus = p.focus;
    g.focus_is_ours = p.ours;
    g.focus_data = std::move(p.data);
    if (edit->get_edit_state) g.edit_state = edit->get_edit_state();
}

namespace {

// このオブジェクトを描き直させる (内部データの版を変える。本体の Undo に 1 つ積まれる)
bool bump_host_revision() {
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_edit_section_param || !g.object) return false;
    struct Param {
        OBJECT_HANDLE object = nullptr;
        bool ok = false;
    } p;
    p.object = g.object;
    const bool called = edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
        if (!effect || !es->set_effect_data_value) return;
        InternalData d;
        if (es->get_effect_data_value) es->get_effect_data_value(effect, kItemInternal, &d, static_cast<int>(sizeof(d)));
        d.version = 1;
        ++d.revision;
        q.ok = es->set_effect_data_value(effect, kItemInternal, &d, static_cast<int>(sizeof(d)));
    });
    return called && p.ok;
}

}  // namespace

// 本体が持つフォント (本体のフォントフォルダの分を含む) を、裏のスレッドで使えるように覚える
void remember_scene_fonts() {
    EDIT_HANDLE* edit = state().edit;
    if (!g.glyphs || !edit || !edit->call_read_section_param) return;
    // ダイアログの文字とシーンの文字 (M2-80)。制御文字 <s…,フォント> のフォントも
    std::vector<std::string> wanted = scene_text_fonts(g.scene);
    if (g.has_look) add_text_fonts(g.look.text, wanted);
    std::erase_if(wanted, [](const std::string& name) { return g.glyphs->knows_font(name); });
    if (wanted.empty()) return;
    struct Param {
        std::vector<std::string>* names;
        DWriteGlyphFactory* glyphs;
    } p{&wanted, g.glyphs.get()};
    edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        if (!es->get_font) return;
        for (const std::string& n : *q.names) {
            const std::wstring w = from_utf8(n);
            q.glyphs->remember_font(n, es->get_font(w.c_str()));
        }
    });
}

//---------------------------------------------------------------------
//	シーンを開く・保存する・確定する
//---------------------------------------------------------------------
// 表示用の名前を作り直させる (確定・開く・元に戻す・やり直す。名前・値の数が変わるのはこのときだけ)
void invalidate_labels() {
    g.label_cache.clear();
    g.targets_cache.clear();
    g.targets_cached = false;
}

namespace {

void close_document() {
    clear_play_cache();
    if (g.has_doc && g.object) SceneStore::instance().release(g.object);
    g.has_doc = false;
    for (std::string& t : g.trouble) t.clear();  // エラーはどれも、開いていたシーンのもの
    g.loaded_data.clear();
    g.scene = Scene{};
    g.solo.reset();
    g.committed = Scene{};
    g.committed_host.reset();
    g.pending_items.clear();
    g.pending_items_reset = false;
    g.text_before_reset.clear();
    g.raw_texts.clear();
    g.history.clear();
    g.has_host_time = false;
    g.host_time_version = 0;
    g.time = 0.0;
    g.playing = false;
    g.key_target.clear();
    g.key_index = -1;
    g.item_editing = -1;
    g.item_pending = -1;
    g.items = TextItemValues{};
    g.removed_borders.clear();
    g.path_open = false;
    g.sel_material.clear();
    g.sel_preset.clear();
    g.renaming_material.clear();
    g.view_dirty = true;
}

void select_first() {
    const bool text = find_object(g.scene, kTextObjectId) != nullptr;
    g.sel = text ? Selection::Text : Selection::None;
    g.sel_id.clear();
    g.picked.clear();
    if (text) g.picked.push_back(kTextObjectId);
}

void read_text_tracks();

}  // namespace

bool same_vec3(Vec3 a, Vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

namespace {

HostState host_state_now();

}  // namespace

// ダイアログの文字を読み直す。変わっていれば描き直す
void refresh_look() {
    if (g.item_editing >= 0) return;  // エディタで項目を変えている間は、変えた値の見た目のまま
    TextLook look;
    TextItemValues items;
    std::uint64_t version = 0;
    if (!g.object || !find_text_look(g.object, look, version, &items)) {
        if (g.has_look) {
            g.has_look = false;
            g.request_shapes = true;
            g.view_dirty = true;
        }
        return;
    }
    if (g.has_look && version == g.look_version) return;
    g.look = std::move(look);
    g.items = std::move(items);
    g.look_version = version;
    g.has_look = true;
    // 本体が描き直した値 (エディタで書いた値か、ダイアログで変えた値) を次の操作の「前」にする
    if (!g.gizmo_dragging) g.committed_host = host_state_now();
    read_text_tracks();
    remember_scene_fonts();
    g.request_shapes = true;
    g.view_dirty = true;
}

// 本体のカメラ制御と連携している (本体が最後に描いたとき、本体のカメラで描いた)
bool host_camera_linked() { return g.has_host_time && g.host_time.host_camera.valid; }

// 「本体のカメラで見る」がオンで、視点を本体のカメラに固定している
bool showing_host_camera() { return g.view_host_camera && host_camera_linked(); }

// 視点を描画カメラで見ている (本体のカメラで見ているときも。本体のカメラは描画カメラを置き換えるため)。
// 本体のカメラ制御と連携している間は、エディットカメラでは見られない (12/22 ゆむさん)。連携が切れたら前の選択に戻る
bool viewing_render_camera() { return g.view_render || host_camera_linked(); }

// 視点で見るカメラ (ワールドの値)。scene: 描くなら g.shown、編集なら g.eval。
// 描画カメラで見ていてカメラが 1 台も無ければ、本体と同じ正面 1000 の既定のカメラ
Camera view_cam_in(const Scene& scene) {
    if (!viewing_render_camera()) return g.edit_cam;
    return active_camera(scene).value_or(Camera{});
}

namespace {

// ダイアログの文字アニメ・自動のシャインを、エディタの時間 (time) に合わせ直した見た目。
// 本体が知らせた見た目は本体のカーソルの時間で進み具合が決まっているので、エディタ内の再生では
// エディタの時間 → オブジェクトの時間に直して決め直す (時間の指定が直接指定なら直せないのでそのまま)
TextLook look_at_editor_time(double time) {
    TextLook look = g.look;
    if (!g.has_host_time) return look;
    const ObjectTime& h = g.host_time;
    if (!(h.object_total > 0.0)) return look;  // 古い知らせ (長さなし)
    const std::optional<double> ot =
        object_time_for_scene_time(h.mode, time, h.offset, h.speed, g.scene.settings.duration, h.object_time);
    if (!ot) return look;
    resolve_text_anim(look, *ot, h.object_total);
    resolve_shine_time(look, *ot);
    return look;
}

}  // namespace

// 文字分解 (M2-84) の分け方の表。フォントを本体で探し直したら、字の形が変わったかもしれないので作り直す
std::shared_ptr<const text3d::PieceTable> piece_table_of(const Object& text) {
    if (!g.glyphs) return nullptr;
    if (const std::size_t fonts = g.glyphs->font_count(); fonts != g.pieces_fonts) {
        g.pieces.clear();
        g.pieces_fonts = fonts;
    }
    return g.pieces.get(text, *g.glyphs);
}

// 時間 time に描くシーン: シーン (文字以外) + ダイアログの文字。まだ本体が描いていなければ文字なし。
// 使う値を足したら、editor_play_cache.cpp の refresh_play_source にも足す (先読みの青い線が古いままになる)
Scene shown_at(double time) {
    Scene shown = evaluate(g.scene, time, host_controls());
    compose_scene_texts(shown, time);  // シーンの文字 (M2-80)。ダイアログの文字とは関係なく、いつも
    if (g.has_look) {
        shown = compose_text_scene(std::move(shown), look_at_editor_time(time));
        // ピボットを変えたがダイアログの位置はまだ前のピボットのまま: 見た目の場所を保つ位置で描く
        for (Object& o : shown.objects) {
            if (o.id != kTextObjectId || same_vec3(o.transform.pivot, g.text_pivot_host)) continue;
            const Vec3 pivot = o.transform.pivot;
            o.transform.pivot = g.text_pivot_host;
            move_pivot_keep_place(o.transform, pivot);
        }
    } else {
        // ダイアログの文字がまだ届いていない: その項目 (中身なし) だけ外す。エディタで足した文字は描く
        std::erase_if(shown.objects, [](const Object& o) { return o.id == kTextObjectId; });
    }
    apply_text_animators(g.scene, time, shown, piece_table_of);  // エディタの文字アニメはエディタの時間で動く
    if (showing_host_camera()) {
        // 本体が最後に描いたときのカメラで見る (本体のカーソルの時間のカメラ。描画カメラを置き換える)
        Camera c = active_camera(shown).value_or(Camera{});
        apply_linked_camera(g.host_time.host_camera, c);
        override_active_camera(shown, c);
    }
    // ソロ表示 (M2-73): 描く写しにだけ印を付ける (g.scene・g.eval に付けると、本体の絵や保存に出てしまう)
    if (g.solo) apply_solo(*g.solo, shown);
    return shown;
}

void update_shown() {
    if (g.solo && !follow_solo(*g.solo, g.scene)) {
        g.solo.reset();
        request_frame();  // 視点の上の「ソロ」を消す
    }
    g.shown = shown_at(g.time);
    watch_piece_edits();
}

void toggle_solo() {
    if (g.solo) return end_solo();
    if (!g.has_doc) return;
    const std::vector<std::string> ids = picked_ids();
    g.solo = start_solo(g.eval, ids);
    if (!g.solo) {
        notify(ids.empty() ? L"ソロにする物を選んでください" : L"カメラと空のグループは、ソロにできません");
        return;
    }
    g.view_dirty = true;
    request_frame();
}

void end_solo() {
    if (!g.solo) return;
    g.solo.reset();
    g.view_dirty = true;
    request_frame();
}

bool solo_hides(std::string_view id) {
    if (!g.solo) return false;
    const Object* o = find_object(g.shown, id);
    return o && o->solo_hidden;
}

// このオブジェクトを本体のカメラ制御の対象にする (3D配置)・対象から外す (本体のカメラで 2 回写されないように)。本体の Undo に積まれる
void set_camera_target(bool on) {
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_edit_section_param || !g.object) return;
    struct Param {
        OBJECT_HANDLE object;
        bool on;
        bool ok = false;
    } p{g.object, on};
    const bool called = edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        if (!es->set_object_flag) return;
        const bool same = es->get_object_flag && es->get_object_flag(q.object, OBJECT_FLAG_TYPE::ENABLE_CAMERA) == q.on;
        if (!same) es->set_object_flag(q.object, OBJECT_FLAG_TYPE::ENABLE_CAMERA, q.on);
        q.ok = true;
    });
    if (!called || !p.ok) notify(L"カメラ制御の対象を変えられません (再生・出力中?)");
}

namespace {

// ダイアログの文字の項目 index (text_item_infos の番号) に、エディタで変えた値を書く
// (本体の Undo に 1 つ積まれ、オブジェクトが描き直される)。書けなければ本体の値へ戻す
struct ItemWrite {
    int written = 0;
    int moving = 0;       // トラックバーに移動が付いていて書かなかった
    int unsupported = 0;  // 書き方が分からない
    int failed = 0;
    std::wstring first_bad;  // 書けなかった項目の名前 (知らせる用)
};

// es の中で、ダイアログの文字の項目 (text_item_infos の番号) に今の値 (g.items) を書く
ItemWrite write_items_in(EDIT_SECTION* es, EFFECT_HANDLE effect, const std::vector<std::size_t>& indices) {
    ItemWrite r;
    const std::vector<TextItemInfo>& infos = text_item_infos();
    for (const std::size_t i : indices) {
        if (i >= infos.size() || i >= g.items.values.size()) continue;
        const LPCWSTR name = infos[i].name;
        const auto bad = [&](int& counter) {
            ++counter;
            if (r.first_bad.empty()) r.first_bad = name;
        };
        if (!effect || !es->set_effect_item_value) {
            bad(r.failed);
            continue;
        }
        TRACK_INFO info{};
        if (infos[i].kind == ItemKind::Track && es->get_effect_track_info &&
            es->get_effect_track_info(effect, name, &info, static_cast<int>(sizeof(info))) && info.mode) {
            bad(r.moving);
            continue;
        }
        const char* current = es->get_effect_item_value ? es->get_effect_item_value(effect, name) : nullptr;
        if (infos[i].kind == ItemKind::Text) {
            if (current && g.text_before_reset.find(L'\n') != std::wstring::npos) {
                g.raw_texts[g.text_before_reset] = current;
            }
            g.text_before_reset.clear();
        }
        std::string v = text_item_value_text(i, g.items.values[i], current);
        if (v.empty() && infos[i].kind == ItemKind::Text) {
            if (const auto raw = g.raw_texts.find(g.items.values[i].str); raw != g.raw_texts.end()) v = raw->second;
        }
        if (v.empty()) {
            bad(r.unsupported);
        } else if (es->set_effect_item_value(effect, name, v.c_str())) {
            ++r.written;
        } else {
            bad(r.failed);
        }
    }
    return r;
}

// 書けなかった項目があれば知らせ、本体が最後に描いた値へ戻す
void report_item_write(const ItemWrite& r) {
    if (r.unsupported > 0) {
        notify(L"この値はダイアログで変えてください: " + r.first_bad);
    } else if (r.moving > 0) {
        notify(L"トラックバーに移動が付いている値は、ダイアログで変えてください: " + r.first_bad);
    } else if (r.failed > 0) {
        notify(L"本体のダイアログを書き換えられません (再生・出力中?): " + r.first_bad);
    } else {
        return;
    }
    g.look_version = 0;
    refresh_look();
}

//---------------------------------------------------------------------
//	ダイアログの文字の配置 (位置・回転・拡大率) をエディタから書き戻す
//---------------------------------------------------------------------
constexpr double kPlaceMin[7] = {-100000.0, -100000.0, -100000.0, -3600.0, -3600.0, -3600.0, 0.0};
constexpr double kPlaceMax[7] = {100000.0, 100000.0, 100000.0, 3600.0, 3600.0, 3600.0, 10000.0};

// シーンの _text のピボット (無ければ 0)
Vec3 text_slot_pivot(const Scene& s) {
    const Object* o = find_object(s, kTextObjectId);
    return o ? o->transform.pivot : Vec3{0.0f, 0.0f, 0.0f};
}

// 配置の項目 i (kTextPlaceItems の並び) に書く値
double place_value(const Transform& t, int i) {
    switch (i) {
        case 0: return t.position.x;
        case 1: return t.position.y;
        case 2: return t.position.z;
        case 3: return t.rotation.x;
        case 4: return t.rotation.y;
        case 5: return t.rotation.z;
        default: return static_cast<double>(t.scale.x) * 100.0;
    }
}

// 今の値 (エイリアスの書き方) と同じ小数の桁数で書く
std::string place_text(const char* current, double v) {
    int decimals = 2;
    if (current) {
        const char* dot = std::strchr(current, '.');
        decimals = dot ? static_cast<int>(std::strlen(dot + 1)) : 0;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", std::clamp(decimals, 0, 4), v);
    return buf;
}

struct PlaceWrite {
    int written = 0;
    int moving = 0;  // トラックバーに移動が付いていて書かなかった
    int failed = 0;
};
// es の中で、ダイアログの文字の配置の mask の項目を書く。トラックバーに移動が付いている項目は書かない
PlaceWrite write_place_items(EDIT_SECTION* es, EFFECT_HANDLE effect, unsigned mask, const Transform& t) {
    PlaceWrite r;
    if (!effect || !es->set_effect_item_value) {
        r.failed = 1;
        return r;
    }
    for (int i = 0; i < 7; ++i) {
        if (!(mask & (1u << i))) continue;
        const wchar_t* item = kTextPlaceItems[i];
        TRACK_INFO info{};
        if (es->get_effect_track_info && es->get_effect_track_info(effect, item, &info, static_cast<int>(sizeof(info))) &&
            info.mode) {
            ++r.moving;
            continue;
        }
        const char* current = es->get_effect_item_value ? es->get_effect_item_value(effect, item) : nullptr;
        if (current && std::strchr(current, ',')) {  // 移動ありの書き方 (念のため)
            ++r.moving;
            continue;
        }
        const std::string v = place_text(current, std::clamp(place_value(t, i), kPlaceMin[i], kPlaceMax[i]));
        if (es->set_effect_item_value(effect, item, v.c_str())) {
            ++r.written;
        } else {
            ++r.failed;
        }
    }
    return r;
}

void report_place_write(const PlaceWrite& r) {
    if (r.moving > 0) {
        notify(L"文字の配置のトラックバーに移動が付いている値は、ダイアログで変えてください");
    } else if (r.failed > 0) {
        notify(L"本体のダイアログの文字の配置を書き換えられません (再生・出力中?)");
    }
}

// ダイアログの文字の配置のどの項目にトラックバーの移動が付いているか読む
void read_text_tracks() {
    g.text_moving = 0;
    g.item_moving.assign(text_item_infos().size(), 0);
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_read_section_param || !g.object) return;
    struct Param {
        OBJECT_HANDLE object;
        unsigned moving = 0;
        std::vector<char> items;
    } p{g.object, 0u, std::vector<char>(text_item_infos().size(), 0)};
    edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
        if (!effect || !es->get_effect_track_info) return;
        for (int i = 0; i < 7; ++i) {
            TRACK_INFO info{};
            if (es->get_effect_track_info(effect, kTextPlaceItems[i], &info, static_cast<int>(sizeof(info))) && info.mode) {
                q.moving |= 1u << i;
            }
        }
        // エディタで見せる項目 (文字アニメ以外のトラックバー)
        const std::vector<TextItemInfo>& infos = text_item_infos();
        for (std::size_t i = 0; i < infos.size(); ++i) {
            if (infos[i].kind != ItemKind::Track || infos[i].anim) continue;
            TRACK_INFO info{};
            if (es->get_effect_track_info(effect, infos[i].name, &info, static_cast<int>(sizeof(info))) && info.mode) {
                q.items[i] = 1;
            }
        }
    });
    g.text_moving = p.moving;
    g.item_moving = std::move(p.items);
}

// シーンデータは変えずに、ダイアログの文字の配置 (mask) と項目 (items) を書く
// (本体の Undo に 1 つ積まれ、オブジェクトが描き直される)
void write_text_state(unsigned mask, Transform t, const std::vector<std::size_t>& items) {
    EDIT_HANDLE* edit = state().edit;
    PlaceWrite r;
    ItemWrite ir;
    r.failed = mask != 0 ? 1 : 0;
    ir.failed = items.empty() ? 0 : 1;
    if (edit && edit->call_edit_section_param && g.object) {
        struct Param {
            OBJECT_HANDLE object;
            unsigned mask;
            const Transform* t;
            const std::vector<std::size_t>* items;
            PlaceWrite r;
            ItemWrite ir;
        } p{g.object, mask, &t, &items, {}, {}};
        if (edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
                auto& q = *static_cast<Param*>(param);
                EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
                if (q.mask != 0) q.r = write_place_items(es, effect, q.mask, *q.t);
                if (!q.items->empty()) q.ir = write_items_in(es, effect, *q.items);
            })) {
            r = p.r;
            ir = p.ir;
        } else if (ir.failed > 0) {
            ir.first_bad = L"(呼び出し)";
        }
    }
    if (r.moving > 0 || r.failed > 0) {
        report_place_write(r);
        g.look_version = 0;  // 本体が最後に描いた値へ戻す
        refresh_look();
    }
    report_item_write(ir);
}

//---------------------------------------------------------------------
//	ダイアログの文字の項目を出す・隠す (見えないチェック「3Dテキスト」)
//---------------------------------------------------------------------
bool item_is_on(const char* v) { return v && std::atoi(v) != 0; }

// es の中で、チェックが違っていれば書く
void write_text_enabled(EDIT_SECTION* es, EFFECT_HANDLE effect, bool on) {
    if (!effect || !es->set_effect_item_value) return;
    const char* current = es->get_effect_item_value ? es->get_effect_item_value(effect, kItemTextEnabled) : nullptr;
    if (current && item_is_on(current) == on) return;
    if (!es->set_effect_item_value(effect, kItemTextEnabled, on ? "1" : "0")) {
        log_warn(L"[scene3d] ダイアログの「3Dテキスト」を書き換えられません");
    }
}

// 開いたシーンに合わせる (古いプロジェクトはチェックが無くオフなので、開いたときに 1 回だけ書く。本体の Undo に積まれる)
void sync_text_enabled() {
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_read_section_param || !edit->call_edit_section_param || !g.object) return;
    struct Param {
        OBJECT_HANDLE object;
        bool on;
        bool differs = false;
    } p{g.object, find_object(g.scene, kTextObjectId) != nullptr};
    edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
        if (!effect || !es->get_effect_item_value) return;
        q.differs = item_is_on(es->get_effect_item_value(effect, kItemTextEnabled)) != q.on;
    });
    if (!p.differs) return;
    edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        write_text_enabled(es, es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr, q.on);
    });
}

// 「シーンデータ」の中身 → 編集中のシーン
Scene scene_of_data(const std::string& data) {
    std::string error;
    Scene s = scene_from_item_data(data.c_str(), host_settings(), error);
    const std::wstring why = error.empty() ? std::wstring() : L"シーンデータを読めません (既定のシーンにしました): " + from_utf8(error);
    set_trouble(Trouble::SceneData, why);
    if (!why.empty()) log_warn(L"[scene3d] " + why);
    return s;
}

}  // namespace

// エディットカメラを描画カメラの場所・向き・画角にする (被写界深度は使わない。名前・id は持たない)
void reset_edit_camera() {
    const Scene at = evaluate(g.scene, g.time, host_controls());
    Camera c = active_camera(at).value_or(Camera{});
    c.id.clear();
    c.name.clear();
    c.dof = false;
    g.edit_cam = c;
    g.view_dirty = true;
}

namespace {

// オブジェクトのシーンを開く (data = そのオブジェクトの「シーンデータ」)
void open_document(OBJECT_HANDLE object, const std::string& data) {
    invalidate_labels();
    if (g.has_doc && g.object == object) {
        if (data == g.loaded_data) return;
        // 本体の Undo などで外から変わった: 読み直す (エディタの履歴は残す)
        g.scene = scene_of_data(data);
        g.committed = g.scene;
        g.committed_host = host_state_now();
        g.loaded_data = data;
        g.text_pivot_host = text_slot_pivot(g.scene);  // 本体の Undo ではダイアログの位置も一緒に戻る
        remember_scene_fonts();
        g.request_shapes = true;
        g.view_dirty = true;
        return;
    }
    close_document();
    g.has_doc = true;
    g.object = object;
    identify_play_object();
    g.scene = scene_of_data(data);
    g.committed = g.scene;
    g.loaded_data = data;
    g.text_pivot_host = text_slot_pivot(g.scene);
    reset_edit_camera();
    g.view_render = active_camera_object(g.scene) != nullptr;  // カメラが 1 台も無ければ、動かせるエディットカメラから
    sync_text_enabled();
    select_first();
    g.has_look = false;
    refresh_look();
    refresh_host_time();
    remember_scene_fonts();
    g.request_shapes = true;
    g.view_dirty = true;
}

// 「シーンデータ」を書き換える (本体の Undo に積まれ、オブジェクトが描き直される)
// place_mask が 0 でなければ、同じ操作でダイアログの文字の配置も書く (本体の Undo 1 回で両方戻るように)
// items が空でなければ、同じ操作でダイアログの文字の項目 (エディタで変えた値・元に戻した値) も書く
bool write_scene_data(const std::string& data, bool text_enabled, unsigned place_mask = 0,
                      const Transform* place = nullptr, PlaceWrite* place_result = nullptr,
                      const std::vector<std::size_t>* items = nullptr, ItemWrite* item_result = nullptr) {
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_edit_section_param || !g.object) return false;
    struct Param {
        OBJECT_HANDLE object;
        const std::string* data;
        unsigned place_mask;
        const Transform* place;
        PlaceWrite place_result;
        bool text_enabled;
        const std::vector<std::size_t>* items;
        ItemWrite item_result;
        bool ok = false;
        bool same = true;
    } p{g.object, &data, place ? place_mask : 0u, place, {}, text_enabled, items, {}};
    const bool called = edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
        if (!effect || !es->set_effect_item_value) return;
        q.ok = es->set_effect_item_value(effect, kItemSceneData, q.data->c_str());
        if (q.ok && q.place_mask != 0) q.place_result = write_place_items(es, effect, q.place_mask, *q.place);
        if (q.ok && q.items && !q.items->empty()) q.item_result = write_items_in(es, effect, *q.items);
        // 3Dテキストを追加・削除した: ダイアログの文字の項目を出す・隠す (同じ操作で。本体の Undo 1 回で両方戻る)
        if (q.ok) write_text_enabled(es, effect, q.text_enabled);
        // 書いた値がそのまま読み戻せるか (文字列の項目の長さや文字の制限が分からないため確かめる)
        if (q.ok && es->get_effect_item_value) {
            const char* back = es->get_effect_item_value(effect, kItemSceneData);
            q.same = back && *q.data == back;
        }
    });
    if (called && p.ok && !p.same) {
        log_warn(L"[scene3d] シーンデータが書いたとおりに保存されていません (長さ " + std::to_wstring(data.size()) +
                 L" バイト)。この表示が出たら教えてください");
    }
    if (place_result) *place_result = p.place_result;
    if (item_result) *item_result = p.item_result;
    return called && p.ok;
}

}  // namespace

// 本体へ今の中身を渡す (live: ドラッグ中の途中経過。「シーンデータ」は書き換えない)
void push_to_host(bool live) {
    if (!g.object) return;
    if (live) {
        SceneStore::instance().publish(g.object, std::make_shared<const Scene>(g.scene));
        bump_host_revision();
        return;
    }
    const std::string data = write_scene_compact(g.scene);
    const bool unchanged = data == g.loaded_data;
    // ギズモ・整列でダイアログの文字も動かした: 同じ操作でダイアログの文字の配置も書く (本体の Undo 1 回で戻るように)
    const unsigned extra = g.has_look ? g.pending_place : 0u;
    g.pending_place = 0;
    // エディタで変えた・元に戻したダイアログの文字の項目も、同じ操作で書く
    std::vector<std::size_t> items;
    if (g.has_look || g.pending_items_reset) items.swap(g.pending_items);
    g.pending_items.clear();
    g.pending_items_reset = false;
    std::sort(items.begin(), items.end());
    items.erase(std::unique(items.begin(), items.end()), items.end());
    ItemWrite item_result;
    const bool had_live = SceneStore::instance().get(g.object).scene != nullptr;
    // ダイアログの文字のピボットが変わった: 見た目の場所を保つよう、ダイアログの位置も同じ操作で書く
    const Vec3 pivot = text_slot_pivot(g.scene);
    const bool pivot_moved = !unchanged && g.has_look && find_object(g.scene, kTextObjectId) &&
                             !same_vec3(pivot, g.text_pivot_host);
    Transform place = g.look.transform;
    if (pivot_moved) {
        place.pivot = g.text_pivot_host;
        move_pivot_keep_place(place, pivot);
    }
    PlaceWrite place_result;
    const unsigned place_mask = (pivot_moved ? kPlacePosition : 0u) | extra;
    const bool written =
        unchanged || write_scene_data(data, find_object(g.scene, kTextObjectId) != nullptr, place_mask, &place,
                                      &place_result, &items, &item_result);
    if (written) {
        g.loaded_data = data;
        SceneStore::instance().release(g.object);
        // 値は同じだがドラッグ中に途中のシーンを送っていた: 本体を項目の中身に戻して描き直させる
        if (unchanged && had_live) bump_host_revision();
        set_trouble(Trouble::HostPaused, {});
        set_trouble(Trouble::HostWrite, {});
        if (!unchanged) set_trouble(Trouble::SceneData, {});  // 読めなかったデータは、今のシーンで置き換わった
        // シーンデータは同じ: 文字の配置・項目だけ書く
        if (unchanged && (extra != 0 || !items.empty())) write_text_state(extra, place, items);
        if (!unchanged && !items.empty()) report_item_write(item_result);
        if (!unchanged) {
            // 書けた位置は、本体が描き直すまでの間もエディタで使う (書けなければ文字の見た目が動く)
            if (pivot_moved && place_result.written == 3) g.look.transform.position = place.position;
            if (place_mask != 0) report_place_write(place_result);
            if (extra != 0 && (place_result.moving > 0 || place_result.failed > 0)) {
                g.look_version = 0;  // 書けなかった文字の配置は、本体が最後に描いた値へ戻す
                refresh_look();
            }
            g.text_pivot_host = pivot;
            g.view_dirty = true;
        }
    } else {
        if (extra != 0 || !items.empty()) {
            g.look_version = 0;
            refresh_look();
        }
        if (g.edit_state == EDIT_HANDLE::EDIT_STATE_EDIT) {
            set_trouble(Trouble::HostWrite, L"本体へ反映できませんでした (オブジェクトが消えた?)");
        } else {
            set_trouble(Trouble::HostPaused, L"再生・出力中は本体へ反映できません (止めると反映します)");
        }
    }
}

namespace {

// 元に戻す・やり直すでダイアログの文字の親が変わった (グループ化・解除・親を変えたのを戻した): ダイアログの
// 「文字の配置」はエディタの履歴に入っていないので、見た目の場所を保つ値 (= 操作の前の値) を同じ操作で書く
void keep_text_place(const Scene& before) {
    const Object* a = find_object(before, kTextObjectId);
    const Object* b = find_object(g.scene, kTextObjectId);
    if (!a || !b || a->parent == b->parent || !g.has_look) return;
    if (!same_vec3(a->transform.pivot, g.text_pivot_host) || !same_vec3(b->transform.pivot, g.text_pivot_host)) return;
    Scene from = evaluate(before, g.time, host_controls());
    Scene to = evaluate(g.scene, g.time, host_controls());
    for (Scene* sc : {&from, &to}) {
        for (Object& o : sc->objects) {
            if (o.id != kTextObjectId) continue;
            o.transform.position = g.look.transform.position;
            o.transform.rotation = g.look.transform.rotation;
            o.transform.scale = g.look.transform.scale;
        }
    }
    const std::optional<Transform> t = transform_keeping_world(from, to, kTextObjectId);
    if (!t) return;
    Transform& look = g.look.transform;
    const float sc = (t->scale.x + t->scale.y + t->scale.z) / 3.0f;  // ダイアログの拡大率は 1 つ
    unsigned mask = 0;
    if (!same_vec3(t->position, look.position)) mask |= kPlacePosition;
    if (!same_vec3(t->rotation, look.rotation)) mask |= kPlaceRotation;
    if (sc != look.scale.x) mask |= kPlaceScale;
    look.position = t->position;
    look.rotation = t->rotation;
    look.scale = {sc, sc, sc};
    g.pending_place |= mask;
}

// ダイアログの配置の項目 (kTextPlaceItems) の番号。配置の項目でなければ -1
int place_slot(std::size_t index) {
    static std::vector<int> slots;
    const std::vector<TextItemInfo>& infos = text_item_infos();
    if (slots.size() != infos.size()) {
        slots.assign(infos.size(), -1);
        for (std::size_t i = 0; i < infos.size(); ++i) {
            for (int k = 0; k < 7; ++k) {
                if (infos[i].name && std::wcscmp(infos[i].name, kTextPlaceItems[k]) == 0) slots[i] = k;
            }
        }
    }
    return index < slots.size() ? slots[index] : -1;
}

// 今のダイアログの文字の項目の値 (元に戻すの履歴に一緒に覚える)。配置はギズモで動かした値 (g.look) にする。
// 本体がまだ描いていなければ空
HostState host_state_now() {
    if (!g.has_look || g.items.values.size() != text_item_infos().size()) return {};
    TextItemValues v = g.items;
    for (std::size_t i = 0; i < v.values.size(); ++i) {
        const int k = place_slot(i);
        if (k >= 0) v.values[i].num = place_value(g.look.transform, k);
    }
    return v;
}

// 操作 1 つ分のダイアログの文字の項目 (前と後)。元に戻すとき、この操作で変わった項目だけを戻す
// (ダイアログで直接変えたほかの項目は戻さない)
struct ItemsStep {
    TextItemValues before, after;
};

}  // namespace

// 1 つの操作を確定する: 元に戻すの履歴に積み、保存し、本体に描き直させる。
// ダイアログの文字の項目 (エディタで変えた値・ギズモ・整列・親子で動かした配置) も一緒に覚える (エディタの元に戻すで戻るように)
void commit() {
    if (!g.has_doc) return;
    invalidate_labels();
    HostState after = host_state_now();
    HostState step;
    const auto* b = std::any_cast<TextItemValues>(&g.committed_host);
    const auto* a = std::any_cast<TextItemValues>(&after);
    if (b && a && b->values.size() == a->values.size() && !(b->values == a->values)) step = ItemsStep{*b, *a};
    g.history.commit(g.committed, std::move(step));
    g.committed = g.scene;
    g.committed_host = std::move(after);
    remember_scene_fonts();
    push_to_host(false);
}

// エディタで変えられる項目 (文字アニメ・見えない項目・色のリストは除く)。元に戻すで書くのはこれだけ
bool undoable_item(std::size_t i) {
    const TextItemInfo& in = text_item_infos()[i];
    if (in.anim || !in.name || std::wcscmp(in.name, kItemTextEnabled) == 0) return false;
    switch (in.kind) {
        case ItemKind::Track:
        case ItemKind::Check:
        case ItemKind::Select:
        case ItemKind::Color:
        case ItemKind::Font:
        case ItemKind::Text: return true;
        default: return false;
    }
}

namespace {

// 元に戻す・やり直すで、その操作で変わったダイアログの文字の項目を戻した先の値にし、シーンデータと同じ操作で書く。
// 操作に項目の値が無い (本体がまだ描いていなかった・項目を変えていない) なら false
bool restore_host_state(const HostState& op, bool undo_step) {
    const ItemsStep* st = std::any_cast<ItemsStep>(&op);
    if (!st || !g.has_look) return false;  // 3Dテキストが無くても戻す (追加で初めの値にした項目。隠れているだけ)
    const TextItemValues& to = undo_step ? st->before : st->after;
    const TextItemValues& from = undo_step ? st->after : st->before;
    const HostState now_state = host_state_now();
    const TextItemValues* now = std::any_cast<TextItemValues>(&now_state);
    if (!now || to.values.size() != now->values.size() || from.values.size() != now->values.size()) return false;
    TextItemValues next = *now;
    unsigned mask = 0;
    for (std::size_t i = 0; i < to.values.size(); ++i) {
        if (to.values[i] == from.values[i] || to.values[i] == now->values[i] || !undoable_item(i)) continue;
        next.values[i] = to.values[i];
        const int k = place_slot(i);
        if (k >= 0) {
            mask |= 1u << k;  // 配置はギズモと同じ書き方 (トラックバーの移動・ピボットを見る)
        } else {
            g.pending_items.push_back(i);
        }
    }
    if (mask == 0 && g.pending_items.empty()) return true;
    g.items = std::move(next);
    apply_items_local();     // 見た目 (配置も) を戻した値で作り直す
    remember_scene_fonts();  // フォントを戻したときのため (形を作る裏のスレッドで使えるように)
    g.pending_place |= mask;
    return true;
}

// 元に戻す・やり直す (undo_step: true = 元に戻す)
void step_history(bool undo_step) {
    if (!g.has_doc) return;
    const Scene before = g.scene;
    HostState op;
    if (!(undo_step ? g.history.undo(g.scene, &op) : g.history.redo(g.scene, &op))) return;
    // その操作で変わったダイアログの項目を戻す。覚えていない (本体がまだ描いていなかった) 操作で 3Dテキストの親が
    // 変わったなら、見た目の場所を保つ値に
    if (!restore_host_state(op, undo_step)) keep_text_place(before);
    invalidate_labels();
    g.committed = g.scene;
    g.committed_host = host_state_now();
    g.request_shapes = true;
    g.view_dirty = true;
    push_to_host(false);
}

}  // namespace

void undo() { step_history(true); }
void redo() { step_history(false); }

// 選択中のオブジェクトが変わった・「エディタで開く」が押された・本体で何か変わった: そのシーンを開く
void follow_focus(bool forced, OBJECT_HANDLE forced_object) {
    refresh_focus();
    if (forced && forced_object && forced_object != g.focus) {
        // ボタンから: 選択がまだ移っていなくても、押されたオブジェクトを開く
        g.focus = forced_object;
        g.focus_is_ours = true;
        g.focus_data.clear();
        EDIT_HANDLE* edit = state().edit;
        if (edit && edit->call_read_section_param) {
            struct Param {
                OBJECT_HANDLE object;
                std::string data;
            } p{forced_object, {}};
            edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
                auto& q = *static_cast<Param*>(param);
                EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
                if (effect && es->get_effect_item_value) {
                    if (const char* v = es->get_effect_item_value(effect, kItemSceneData)) q.data = v;
                }
            });
            g.focus_data = std::move(p.data);
        }
    }
    if (g.focus && g.focus_is_ours) {
        open_document(g.focus, g.focus_data);
    }
    request_frame();
}

Object* eval_object(std::string_view id) {
    for (Object& o : g.eval.objects) {
        if (o.id == id) return &o;
    }
    return nullptr;
}

// 描くシーンのダイアログの文字 (ギズモで動かしている間、値を直接書き換える)
Object* shown_text() {
    for (Object& o : g.shown.objects) {
        if (o.id == kTextObjectId) return &o;
    }
    return nullptr;
}

// 一覧の形が変わる操作 (足す・消す・複製・貼り付け) の後: 描き直して確定する
void structure_changed() {
    g.request_shapes = true;
    g.view_dirty = true;
    g.pending_commit = true;
}

}  // namespace scene3d::plugin::editor
