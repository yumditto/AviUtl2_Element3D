// タイムライン: 再生・時間の目盛り・行・キー・範囲のバー (docs/code-map.md)。上の 1 行は editor_timeline_bar.cpp
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

#include "common.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/timeline_layout.hpp"

namespace scene3d::plugin::editor {

//---------------------------------------------------------------------
//	画面: 下 (タイムライン)
//---------------------------------------------------------------------
// 本体のカーソルを今の時間へ動かす (フレームの外で。call_edit_section を使うため)
void seek_host() {
    g.seek_pending = false;
    g.last_seek = std::chrono::steady_clock::now();
    if (!g.object || !g.has_host_time) return;
    const ObjectTime& h = g.host_time;
    const std::optional<double> ot =
        object_time_for_scene_time(h.mode, g.time, h.offset, h.speed, g.scene.settings.duration, h.object_time);
    if (!ot) {
        notify(h.mode == TimeMode::Direct ? L"「時間の指定」が直接指定なので、本体のカーソルは動かしません"
                                          : L"この時間は本体のオブジェクトの前です (開始のずらし・速さを見てください)",
               Notice::Cursor);
        return;
    }
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_edit_section_param) return;
    struct Param {
        OBJECT_HANDLE object;
        double object_time;
        double fps;
        int start, end, layer;
        bool clamped = false;
        bool moved = false;
    } p{g.object, *ot, h.fps, h.frame_start, h.frame_end, h.layer};
    const bool called = edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        if (es->get_object_layer_frame) {
            const OBJECT_LAYER_FRAME lf = es->get_object_layer_frame(q.object);
            q.start = lf.start;
            q.end = lf.end;
            q.layer = lf.layer;
        }
        if (!es->set_cursor_layer_frame) return;
        long long frame = q.start + std::llround(q.object_time * q.fps);
        if (frame > q.end) {
            frame = q.end;
            q.clamped = true;
        }
        es->set_cursor_layer_frame(q.layer, static_cast<int>(frame));
        q.moved = true;
    });
    if (!called || !p.moved) {
        notify(L"本体のカーソルを動かせませんでした (再生・出力中?)", Notice::Cursor);
    } else if (p.clamped) {
        notify(L"この時間は本体のオブジェクトの後です (カーソルはオブジェクトの終わりに置きました)", Notice::Cursor);
    } else {
        clear_notice(Notice::Cursor);
    }
}

namespace {

void set_time(double t) {
    g.playing = false;
    g.time = snap_time(t);
    g.seek_pending = true;
    g.view_dirty = true;
    g.request_shapes = true;
}

}  // namespace

// 再生の長さ: 「設定」の長さ (0 ならキーの最後まで)
double play_length() {
    double len = g.scene.settings.duration;
    if (len <= 0.0) {
        for (const Track& t : g.scene.animation) {
            if (!t.keys.empty()) len = std::max(len, t.keys.back().t);
        }
    }
    return len;
}

void start_playback() {
    if (play_length() <= 0.0) return;
    g.playing = true;
    g.play_from = g.time >= play_length() - 0.5 / edit_fps() ? 0.0 : g.time;
    g.play_wall = std::chrono::steady_clock::now();
    request_frame();
}

void stop_playback() {
    if (!g.playing) return;
    g.playing = false;
    g.time = snap_time(g.time);
    g.seek_pending = true;  // 止めた所へ本体のカーソルを合わせる
    g.view_dirty = true;
    request_frame();
}

// 再生中: 実時間で進め、長さの終わりで先頭に戻る
void advance_playback() {
    if (!g.playing) return;
    const double len = play_length();
    if (len <= 0.0) {
        stop_playback();
        return;
    }
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - g.play_wall).count();
    const double t = std::fmod(g.play_from + elapsed, len);
    const double snapped = snap_time(t);
    if (snapped != g.time) {
        g.time = snapped;
        g.view_dirty = true;
    }
}

namespace {

double timeline_length() {
    double len = g.scene.settings.duration;
    for (const Track& t : g.scene.animation) {
        if (!t.keys.empty()) len = std::max(len, t.keys.back().t);
    }
    return std::max({len, g.time, 1.0});
}

}  // namespace

// 動き方のグラフの点 (横 = 時間、縦 = 進み具合。0〜1 を steps 個に分ける)。
// 「止める」は段の角をそのまま返す (等間隔に計算すると、最後の 1 つが斜めの線になる)
std::vector<ImVec2> ease_graph(const EaseCurve& curve, int steps) {
    if (curve.ease == Ease::Hold) return {ImVec2(0.0f, 0.0f), ImVec2(1.0f, 0.0f), ImVec2(1.0f, 1.0f)};
    std::vector<ImVec2> points;
    points.reserve(static_cast<std::size_t>(steps) + 1);
    for (int i = 0; i <= steps; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(steps);
        points.push_back(ImVec2(u, apply_ease_curve(curve, u)));
    }
    return points;
}

namespace {

// シーンの設定の持ち主 (環境・霧・効果)
Selection timeline_group_selection(const std::string& id) {
    if (id == "environment") return Selection::Environment;
    if (id == "fog") return Selection::Fog;
    if (id == "effects") return Selection::Effects;
    return Selection::None;
}

// タイムラインの持ち主の行 (M2-4): 一覧のオブジェクト (一覧と同じ並び・字下げ)、文字アニメ (3Dテキストの下)、
// そのほかキーのある持ち主 (質感・環境・効果)。tracks: その持ち主のキーの行 (g.scene.animation の番号)
struct TimelineGroup {
    std::string id;
    int depth = 0;
    bool object = false;
    ObjectKind kind = ObjectKind::Solid;  // object のときの種類 (バーの色。M2-14)
    const char* badge = nullptr;          // くり抜き・合体の中の形: 組み合わせ方 (元・引く・足す・重なり)
    // 一覧と同じ、種類のアイコンと色 (M2-69)。weak: 隠している (親を隠した中も) ので薄く出す
    ui::Icon icon = ui::Icon::Material;
    ImU32 icon_color = ui::color::text_weak;
    bool weak = false;
    std::vector<std::size_t> tracks;
};

// オブジェクトでない持ち主 (文字アニメ・環境・霧・効果・質感) のアイコン
void set_owner_icon(TimelineGroup& gr) {
    for (const TextAnimator& a : g.scene.text_animators) {
        if (a.id != gr.id) continue;
        gr.icon = text_anim_icon(a.kind);
        gr.icon_color = ui::color::kind_solid_icon;
        return;
    }
    const Selection which = timeline_group_selection(gr.id);
    if (which == Selection::None) return;
    for (const SceneRow& row : scene_rows()) {
        if (row.which == which) gr.icon = row.icon;
    }
}

std::vector<TimelineGroup> timeline_groups() {
    std::unordered_map<std::string, std::vector<std::size_t>> by_owner;
    std::vector<std::string> order;  // キーのある持ち主 (出てきた順)
    for (std::size_t i = 0; i < g.scene.animation.size(); ++i) {
        const std::string& t = g.scene.animation[i].target;
        std::string owner = t.substr(0, t.find('.'));
        auto [it, added] = by_owner.try_emplace(owner);
        if (added) order.push_back(std::move(owner));
        it->second.push_back(i);
    }
    std::vector<TimelineGroup> out;
    std::unordered_set<std::string> placed;
    const auto take = [&](const std::string& id, int depth, bool object) {
        TimelineGroup gr;
        gr.id = id;
        gr.depth = depth;
        gr.object = object;
        if (const auto it = by_owner.find(id); it != by_owner.end()) gr.tracks = it->second;
        if (!object) set_owner_icon(gr);
        placed.insert(id);
        out.push_back(std::move(gr));
    };
    int hidden_depth = std::numeric_limits<int>::max();  // 隠している物の段。これより深い行も隠れている
    const std::unordered_map<std::string_view, const char*> badges = boolean_badges(g.scene);
    const std::vector<char> solo = g.solo ? solo_hidden(*g.solo, g.scene) : std::vector<char>(g.scene.objects.size(), 0);
    for (const TreeRow& row : tree_rows(g.scene)) {
        const Object& o = g.scene.objects[row.index];
        take(o.id, row.depth, true);
        out.back().kind = object_kind(o);
        out.back().icon = object_icon(o);
        out.back().icon_color = kind_style(out.back().kind).icon;
        if (row.depth <= hidden_depth) hidden_depth = o.visible ? std::numeric_limits<int>::max() : row.depth;
        out.back().weak = hidden_depth != std::numeric_limits<int>::max() || solo[row.index];
        if (const auto it = badges.find(o.id); it != badges.end()) out.back().badge = it->second;
        if (o.id != kTextObjectId) continue;
        for (const TextAnimator& a : g.scene.text_animators) {
            if (by_owner.count(a.id)) take(a.id, row.depth + 1, false);
        }
    }
    for (const std::string& id : order) {
        if (!placed.count(id)) take(id, 0, false);
    }
    return out;
}

bool is_text_animator(const std::string& id) {
    const std::vector<TextAnimator>& list = g.scene.text_animators;
    return std::any_of(list.begin(), list.end(), [&](const TextAnimator& a) { return a.id == id; });
}
bool timeline_group_selected(const std::string& id) {
    if (g.picked_anim == id) return g.sel == Selection::Text;
    const Selection s = timeline_group_selection(id);
    return s != Selection::None && g.sel == s;
}
// 持ち主の行を押したとき: 一覧・右の設定でそれを選ぶ
void select_timeline_group(const TimelineGroup& gr) {
    if (gr.object) {
        select_object(gr.id);
        return;
    }
    if (is_text_animator(gr.id)) {  // 文字の設定の「文字アニメ」の、その見出しまで流す
        select_object(kTextObjectId);
        g.picked_anim = gr.id;
        g.anim_reveal = true;
        return;
    }
    const Selection s = timeline_group_selection(gr.id);
    if (s == Selection::None) return;
    select_scene(s);
}

// 直前の部品 (行の名前) の説明: 種類・くり抜き・合体での組み合わせ方と、操作 (M2-14)
void timeline_name_help(const TimelineGroup& gr, const char* how) {
    if (!ImGui::IsItemHovered()) return;
    std::string text;
    if (gr.object) text = std::string(kind_style(gr.kind).label) + "\n";
    if (gr.badge) text += badge_help(gr.badge) + "\n";
    text += how;
    ui::help(text.c_str());
}

// 行のバーの絵 (色は種類ごと。選んだ物は明るく、アクセントの枠。M2-14)
void timeline_bar_shape(ImDrawList* dl, float x0, float x1, ImVec2 row, float row_h, const KindStyle& style, bool picked) {
    const ImVec2 a(x0, row.y + row_h * 0.2f), b(std::max(x1, x0 + 1.0f), row.y + row_h * 0.8f);
    dl->AddRectFilled(a, b, picked ? style.picked : style.bar, ui::px(ui::kRadiusFrame));
    if (picked) dl->AddRect(a, b, ui::color::accent, ui::px(ui::kRadiusFrame), 0, ui::px(ui::kLine));
}

// 3Dテキスト (ダイアログの文字) の行のバー (M2-14): 本体のオブジェクトの長さで出るので端は無く、押すと選ぶだけ
void timeline_text_bar(const std::string& id, ImVec2 row, float row_h, float area_x0, float area_w, bool picked) {
    timeline_bar_shape(ImGui::GetWindowDrawList(), area_x0, area_x0 + area_w, row, row_h, kind_style(ObjectKind::Solid), picked);
    ImGui::SetCursorScreenPos(ImVec2(area_x0, row.y + row_h * 0.2f));
    if (ImGui::InvisibleButton("##bar", ImVec2(area_w, row_h * 0.6f), ImGuiButtonFlags_AllowOverlap)) select_object(id);
    ImGui::SetItemTooltip("押して選ぶ (3Dテキストは本体のオブジェクトの長さで出るので、範囲はありません)");
}

// オブジェクトの行の出す範囲のバー (M2-5。AE のレイヤーのバー)。端をドラッグで始め・終わりを変える (フレームに合わせる)
template <class XOf, class TOf>
void timeline_range_bar(Object& o, ImVec2 row, float row_h, float area_x0, float area_w, bool picked, const XOf& x_of,
                        const TOf& t_of) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool has_out = o.time_out >= 0.0f;
    const float x0 = std::max(x_of(static_cast<double>(o.time_in)), area_x0);
    const float x1 = has_out ? std::min(x_of(static_cast<double>(o.time_out)), area_x0 + area_w) : area_x0 + area_w;
    timeline_bar_shape(dl, x0, x1, row, row_h, kind_style(object_kind(o)), picked);
    const float hw = ui::px(ui::kTimelineRangeHandle);
    // バー: 左クリックで選ぶ・右クリックでメニュー (12/22)。端の持ち手と、同じ行の閉じた ◆ に重なりを譲る
    {
        const std::string id = o.id;
        const float bx0 = x0 + hw * 0.5f, bx1 = std::max(x1 - hw * 0.5f, bx0 + 1.0f);
        ImGui::SetCursorScreenPos(ImVec2(bx0, row.y + row_h * 0.2f));
        ImGui::InvisibleButton("##bar", ImVec2(bx1 - bx0, row_h * 0.6f),
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_AllowOverlap);
        ImGui::SetItemTooltip("押して選ぶ・ドラッグで範囲とキーをまとめてずらす・右クリックでカットなどのメニュー");
        // 押したら選ぶ (選んでいるものの上なら、ドラッグで選んでいるもの全部をずらせるよう、離すまで選び直さない)
        if (ImGui::IsItemActivated()) {
            if (!is_picked(id)) select_object(id);
            g.slide_ids = is_picked(id) && !is_locked(g.eval, o) ? picked_unlocked() : std::vector<std::string>{};
            g.slide_grab = t_of(ImGui::GetIO().MousePos.x) - static_cast<double>(o.time_in);
            g.slide_moved = false;
        }
        // ドラッグ: 範囲とキーをまとめてずらす (12/22。AE のレイヤーを動かす。フレームに合わせる)
        if (ImGui::IsItemActive() && !g.slide_ids.empty() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, ui::px(ui::kDragThreshold))) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            if (const Object* so = find_object(g.scene, id)) {
                const double want = std::max(snap_time(t_of(ImGui::GetIO().MousePos.x) - g.slide_grab), 0.0);
                const double delta = want - static_cast<double>(so->time_in);
                if (std::abs(delta) > 1e-9 && slide_objects(g.scene, g.slide_ids, delta) != 0.0) {
                    g.slide_moved = true;
                    g.view_dirty = true;
                    g.request_shapes = true;
                }
            }
        }
        if (ImGui::IsItemDeactivated()) {
            if (g.slide_moved) {
                g.pending_commit = true;
            } else if (ImGui::IsItemHovered()) {
                select_object(id);  // 押して離しただけ: それだけを選ぶ
            }
            g.slide_ids.clear();
            g.slide_moved = false;
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            if (!is_picked(id)) select_object(id);
            ui::open_menu("##bar_menu");
        }
        if (ui::begin_menu("##bar_menu")) {
            if (const Object* mo = find_object(g.eval, id)) timeline_object_menu(*mo);
            ui::end_menu();
        }
    }
    if (is_locked(g.eval, o)) return;
    const double frame = 1.0 / edit_fps();
    for (int end = 0; end < 2; ++end) {
        const float x = end == 0 ? x0 : x1;
        ImGui::SetCursorScreenPos(ImVec2(x - hw * 0.5f, row.y));
        ImGui::InvisibleButton(end == 0 ? "##in" : "##out", ImVec2(hw, row_h));
        const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
        if (hot) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            dl->AddLine(ImVec2(x, row.y + row_h * 0.1f), ImVec2(x, row.y + row_h * 0.9f), ui::color::accent, ui::px(ui::kLineBold));
        }
        if (end == 0) {
            ImGui::SetItemTooltip("始め %.2f 秒 (%s)", static_cast<double>(o.time_in),
                                  with_keys("ドラッグで変える<・{trim_start} で今の時間に>。始めのキーもついていく"));
        } else if (has_out) {
            ImGui::SetItemTooltip("終わり %.2f 秒 (%s)", static_cast<double>(o.time_out),
                                  with_keys("ドラッグで変える<・{trim_end} で今の時間に>。終わりのキーもついていく"));
        } else {
            ImGui::SetItemTooltip("終わりなし (%s)", with_keys("ドラッグで終わりを決める<・{trim_end} で今の時間に>"));
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
            const double t = snap_time(t_of(ImGui::GetIO().MousePos.x));
            if (end == 0) {
                const double hi = has_out ? static_cast<double>(o.time_out) - frame : 1.0e9;
                const float v = static_cast<float>(std::clamp(t, 0.0, std::max(hi, 0.0)));
                if (v != o.time_in) {
                    const std::vector<std::string> one{o.id};
                    move_edge_keys(g.scene, one, static_cast<double>(o.time_in), static_cast<double>(v), key_tolerance());
                    o.time_in = v;
                    g.edited = true;
                    g.view_dirty = true;
                }
            } else {
                const float v = static_cast<float>(std::max(t, static_cast<double>(o.time_in) + frame));
                if (v != o.time_out) {
                    if (has_out) {
                        const std::vector<std::string> one{o.id};
                        move_edge_keys(g.scene, one, static_cast<double>(o.time_out), static_cast<double>(v), key_tolerance());
                    }
                    o.time_out = v;
                    g.edited = true;
                    g.view_dirty = true;
                }
            }
        }
        // 動かしたときだけ確定する (押しただけでは元に戻すの履歴に積まない)
        static float grabbed = 0.0f;
        if (ImGui::IsItemActivated()) grabbed = end == 0 ? o.time_in : o.time_out;
        if (ImGui::IsItemDeactivated() && grabbed != (end == 0 ? o.time_in : o.time_out)) g.pending_commit = true;
    }
}

}  // namespace

// 選んだオブジェクトの始め (start) / 終わりが今の時間に来るよう、範囲とキーをまとめてずらす (12/22。AE の [ / ])
void slide_picked_to_now(bool start) {
    std::vector<std::string> ids = topmost(g.scene, picked_unlocked());
    std::erase(ids, std::string(kTextObjectId));
    if (ids.empty()) return;
    const double t = snap_time(g.time);
    later([ids, t, start] {
        const Object* first = find_object(g.scene, ids.front());
        if (!first) return;
        if (!start && first->time_out < 0.0f) {
            notify(from_utf8(with_keys("終わりの無いオブジェクトは {slide_end} でずらせません ({trim_end} で終わりを決めてから)")));
            return;
        }
        const double from = start ? static_cast<double>(first->time_in) : static_cast<double>(first->time_out);
        if (slide_objects(g.scene, ids, t - from) == 0.0) {
            if (std::abs(t - from) > 1e-9) notify(L"始めは 0 秒より前にできません");
            return;
        }
        structure_changed();
    });
}

void delete_selected_key() {
    if (g.key_index < 0) return;
    remove_key(g.scene, g.key_target, g.key_index);
    g.key_index = -1;
    g.view_dirty = true;
    g.request_shapes = true;
    g.pending_commit = true;
}

void go_to_key(bool next) {
    const std::optional<double> t = next ? next_key_time(g.scene, g.time, key_tolerance()) : previous_key_time(g.scene, g.time, key_tolerance());
    if (t) set_time(*t);
}

namespace {

// 時間を並べる範囲 (画面の座標)
struct TimeArea {
    float left = 0.0f, right = 0.0f;  // 名前の列の右端から、区画の右の端まで
    float x0 = 0.0f, w = 1.0f;        // 0 秒の場所と、length 秒の長さ (左右は、端のキーと印が切れないように空ける)
    double length = 1.0;

    float x_of(double t) const { return x0 + static_cast<float>(t / length) * w; }
    double t_of(float x) const { return std::clamp(static_cast<double>((x - x0) / w) * length, 0.0, length); }
};

// 時間の目盛りと、再生位置の線の上の札。どこをドラッグしても時間が動く (本体のカーソルも)。
// 札をつかんだときは、つかんだ所からの動きの分だけ動かす (押しただけでは動かない)
void draw_ruler(const TimeArea& area, float top, float h) {
    const auto mark_text = [] {
        // 動かしている間は、フレーム数も
        static char text[64];
        if (g.scrubbing) {
            std::snprintf(text, sizeof(text), "%.2f 秒  %lld フレーム", g.time, static_cast<long long>(std::llround(g.time * edit_fps())));
        } else {
            std::snprintf(text, sizeof(text), "%.2f", g.time);
        }
        return text;
    };
    struct Mark {
        ImVec2 mn, mx;
    };
    const auto mark_box = [&](const char* text) {
        const float w = ImGui::CalcTextSize(text).x + ui::px(ui::space::s) * 2.0f, mark_h = std::floor(ui::px(ui::kTimeMarkHeight));
        const float x = std::floor(centered_label(area.x_of(g.time), w, area.left, area.right)), y = std::floor(top + (h - mark_h) * 0.5f);
        return Mark{ImVec2(x, y), ImVec2(x + w, y + mark_h)};
    };
    ui::push_note_font();
    const Mark before = mark_box(mark_text());
    ui::pop_font();
    ImGui::SetCursorScreenPos(ImVec2(area.left, top));
    ImGui::InvisibleButton("##ruler", ImVec2(std::max(area.right - area.left, 1.0f), h));
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool on_mark = ImGui::IsItemHovered() && mouse.x >= before.mn.x && mouse.x < before.mx.x;
    static float grab = 0.0f;  // つかんだ所と、再生位置の線の差
    if (ImGui::IsItemActivated()) grab = on_mark ? mouse.x - area.x_of(g.time) : 0.0f;
    if (ImGui::IsItemActive()) {
        g.playing = false;
        g.scrubbing = true;
        const double t = snap_time(area.t_of(mouse.x - grab));
        if (t != g.time) set_time(t);
    }
    if (ImGui::IsItemDeactivated()) {
        g.scrubbing = false;
        g.seek_pending = true;
    }
    const bool held = ImGui::IsItemActive();
    if (on_mark || held) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (!held) ui::help("ドラッグで時間を動かす (本体のカーソルも動きます)");

    // 目盛り: 数字の所は長い線、その間は短い線
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const TimeRuler ruler = time_ruler(area.length, area.w, ui::px(ui::kTimelineTickGap));
    const float text_y = std::floor(top + (h - ImGui::GetTextLineHeight()) * 0.5f), bottom = top + h;
    for (int i = 0;; ++i) {
        const double t = ruler.step * i / ruler.parts;
        if (t > area.length + 1e-9) break;
        const float x = std::floor(area.x_of(t));
        if (i % ruler.parts != 0) {
            dl->AddLine(ImVec2(x, top + h * 0.7f), ImVec2(x, bottom), ui::color::graph_line, ui::px(ui::kLine));
            continue;
        }
        dl->AddLine(ImVec2(x, top + h * 0.3f), ImVec2(x, bottom), ui::color::graph_line, ui::px(ui::kLine));
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%gs", t);
        const float text_x = x + ui::px(ui::space::xs);
        if (text_x + ImGui::CalcTextSize(buf).x <= area.right) dl->AddText(ImVec2(text_x, text_y), ui::color::text_weak, buf);
    }
    // シーンの長さ (設定の「長さ」) の終わり
    if (g.scene.settings.duration > 0.0 && g.scene.settings.duration < area.length) {
        const float x = area.x_of(g.scene.settings.duration);
        dl->AddLine(ImVec2(x, top), ImVec2(x, bottom), ui::color::text_weak, ui::px(ui::kLineBold));
    }

    // 再生位置の線と札 (目盛りの上に重ねる)
    ui::push_note_font();
    const char* const text = mark_text();
    const Mark mark = mark_box(text);
    const float x = area.x_of(g.time);
    dl->AddLine(ImVec2(x, mark.mn.y), ImVec2(x, bottom), ui::color::accent, ui::px(ui::kLineBold));
    dl->AddRectFilled(mark.mn, mark.mx, held ? ui::color::accent_active : on_mark ? ui::color::accent_hover : ui::color::accent, ui::px(ui::kRadiusFrame));
    dl->AddText(ImVec2(mark.mn.x + ui::px(ui::space::s), std::floor((mark.mn.y + mark.mx.y - ImGui::GetTextLineHeight()) * 0.5f)),
                ui::color::on_accent, text);
    ui::pop_font();
}

}  // namespace

void draw_timeline(float names_right) {
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float ruler_h = std::floor(ImGui::GetFrameHeight());
    TimeArea area;
    area.left = names_right;
    area.right = origin.x + ImGui::GetContentRegionAvail().x;
    area.x0 = area.left + ui::px(ui::space::m);
    area.w = std::max(area.right - ui::px(ui::space::l) - area.x0, ui::px(ui::kMinArea));  // 右は、流れる棒の分
    area.length = timeline_length();
    const auto x_of = [&](double t) { return area.x_of(t); };
    const auto t_of = [&](float x) { return area.t_of(x); };
    const float area_x0 = area.x0, area_w = area.w;

    // 目盛りから下は、区画の端まで一番奥の色 (上の行は panel_dark)
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 win = ImGui::GetWindowPos(), win_end(win.x + ImGui::GetWindowWidth(), win.y + ImGui::GetWindowHeight());
    dl->PushClipRect(win, win_end, false);
    dl->AddRectFilled(ImVec2(win.x, origin.y), win_end, ui::color::bg);
    dl->PopClipRect();
    draw_ruler(area, origin.y, ruler_h);

    // トラック (1 行 = 1 つのプロパティ)
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + ruler_h));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::color::bg);
    ImGui::BeginChild("##tracks", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    ImGui::PopStyleColor();
    ImDrawList* rdl = ImGui::GetWindowDrawList();
    const float row_h = std::floor(ui::px(ui::kRowHeight));
    // 見えている行か (見えない行は、部品だけを置いて描かない。つかんだまま流しても続けられるように)
    const float clip_top = rdl->GetClipRectMin().y, clip_bottom = rdl->GetClipRectMax().y;
    const auto in_view = [&](float y) { return y + row_h > clip_top && y < clip_bottom; };
    const float text_top = std::floor((row_h - ImGui::GetFontSize()) * 0.5f);
    const float names_end = area.left - ui::px(ui::space::xs);  // 名前を切る所
    bool changed_keys = false;
    // まとまりの帯 (M2-14)。行はすき間なく並ぶので、つながって 1 つの帯に見える
    const auto draw_bands = [&](ImVec2 row, const std::vector<TreeLook::Band>& bands) {
        for (const TreeLook::Band& b : bands) rdl->AddRectFilled(row, ImVec2(area.right, row.y + row_h), b.color);
    };
    // 値 1 つの行 (キーの ◆。name_x: 名前の左端)
    const auto track_row = [&](std::size_t ti, float name_x, const std::vector<TreeLook::Band>& bands) {
        Track& tr = g.scene.animation[ti];
        ImGui::PushID(static_cast<int>(ti));
        const ImVec2 row = ImGui::GetCursorScreenPos();
        const bool selected_row = tr.target == g.key_target;
        const bool shown = in_view(row.y);
        if (shown) {
            if (selected_row) rdl->AddRectFilled(ImVec2(area.left, row.y), ImVec2(area.right, row.y + row_h), ui::color::accent_bg);
            draw_bands(row, bands);
            ui::clipped_text(rdl, row, ImVec2(names_end, row.y + row_h), ImVec2(name_x, row.y + text_top),
                             selected_row ? ui::color::text : ui::color::text_weak, cached_value_label(tr.target).c_str());
        }
        // キーとキーの間に線 (動いている区間 = 実線、止めている区間 = 破線)
        for (std::size_t k = 1; shown && k < tr.keys.size(); ++k) {
            const float y = row.y + row_h * 0.5f;
            const float from = x_of(tr.keys[k - 1].t), to = x_of(tr.keys[k].t);
            if (tr.keys[k - 1].ease == Ease::Hold) {
                ui::draw_dashed_hline(rdl, from, to, y, ui::px(ui::kTimelineHoldDash), ui::px(ui::kTimelineHoldGap),
                                      ui::color::text_weak, ui::px(ui::kLine));
            } else {
                rdl->AddLine(ImVec2(from, y), ImVec2(to, y), ui::color::text_weak, ui::px(ui::kLine));
            }
        }
        for (std::size_t k = 0; k < tr.keys.size(); ++k) {
            const ImVec2 c(x_of(tr.keys[k].t), row.y + row_h * 0.5f);
            ImGui::SetCursorScreenPos(ImVec2(c.x - row_h * 0.4f, row.y));
            ImGui::PushID(static_cast<int>(k));
            ImGui::InvisibleButton("##key", ImVec2(row_h * 0.8f, row_h),
                                   ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
            const bool selected = selected_row && g.key_index == static_cast<int>(k);
            if (ImGui::IsItemActivated() || ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                g.key_target = tr.target;
                g.key_index = static_cast<int>(k);
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ui::open_menu("##keymenu");
            // キーは文字の色、選んだキーはアクセント色 (マウスが乗ると明るく)
            ImU32 col = selected ? ui::color::accent : ui::color::text_weak;
            if (ImGui::IsItemHovered() && !selected) col = ui::color::text;
            if (shown) ui::draw_diamond(rdl, c, ui::px(ui::kTimelineKeyRadius), col, true);
            if (shown && selected) ui::draw_diamond(rdl, c, ui::px(ui::kTimelineKeyRing), ui::color::accent, false);
            ImGui::SetItemTooltip("%.2f 秒 (ドラッグで移動・右クリックでイージング)", tr.keys[k].t);
            // ドラッグで時間を動かす (動かしている間はキーの番号が変わるので、下でまとめて扱う)
            if (ImGui::IsItemActive() && !g.key_dragging && ImGui::IsMouseDragging(ImGuiMouseButton_Left, ui::px(ui::kDragThreshold))) {
                g.key_target = tr.target;
                g.key_index = static_cast<int>(k);
                g.key_dragging = true;
            }
            if (ui::begin_menu("##keymenu")) {
                ui::note_inline("このキーから次のキーまでのイージング");
                if (!changed_keys && ease_menu_items(tr.keys[k].ease, kHoldKeyHelp)) {
                    if (has_curve_shape(tr.keys[k].ease)) {
                        g.key_target = tr.target;
                        g.key_index = static_cast<int>(k);
                        open_curve_for_key();
                    }
                    g.view_dirty = true;
                    g.pending_commit = true;
                }
                ui::menu_separator();
                if (!changed_keys && has_curve_window(tr.keys[k].ease) &&
                    ui::menu_item(curve_window_name(tr.keys[k].ease), curve_window_help(tr.keys[k].ease))) {
                    g.key_target = tr.target;
                    g.key_index = static_cast<int>(k);
                    open_curve_for_key();
                }
                if (ui::menu_item("キーを削除")) {
                    remove_key(g.scene, tr.target, static_cast<int>(k));
                    g.key_index = -1;
                    g.view_dirty = true;
                    g.request_shapes = true;
                    g.pending_commit = true;
                    changed_keys = true;
                }
                ui::end_menu();
            }
            ImGui::PopID();
            if (changed_keys) break;
        }
        ImGui::SetCursorScreenPos(ImVec2(row.x, row.y + row_h));
        ImGui::PopID();
    };
    // 持ち主の行 (M2-4。AE のレイヤーのように、開くと値ごとのキーの行が出る。閉じているときはキーの時間をまとめて出す)
    const float indent_w = ui::icon_width();
    const std::vector<TimelineGroup> groups = timeline_groups();
    std::vector<TreeLook::Row> looks;
    for (const TimelineGroup& gr : groups) looks.push_back({gr.depth, gr.object ? &kind_style(gr.kind) : nullptr});
    const TreeLook look(std::move(looks));
    for (std::size_t gi = 0; gi < groups.size(); ++gi) {
        const TimelineGroup& gr = groups[gi];
        if (changed_keys) break;
        ImGui::PushID(gr.id.c_str());
        const ImVec2 row = ImGui::GetCursorScreenPos();
        const bool has = !gr.tracks.empty();
        const bool open = has && g.timeline_closed.count(gr.id) == 0;
        const bool picked = gr.object ? is_picked(gr.id) : timeline_group_selected(gr.id);
        const float indent = indent_w * static_cast<float>(gr.depth);
        const bool shown = in_view(row.y);
        if (shown) draw_bands(row, look.bands[gi]);
        // 開く・閉じる三角と名前 (名前を押すと一覧・右の設定でそれを選ぶ)
        ImGui::SetCursorScreenPos(ImVec2(row.x + indent, row.y + (row_h - ui::row_height()) * 0.5f));
        if (ui::tree_toggle("##open", open, has)) {
            if (open) {
                g.timeline_closed.insert(gr.id);
            } else {
                g.timeline_closed.erase(gr.id);
            }
        }
        const ImVec2 name_at = ImGui::GetCursorScreenPos();
        const float name_w = std::max(names_end - name_at.x, 1.0f);
        const float glyph = ui::px(ui::kIconSize), text_x = name_at.x + ui::px(ui::space::xs) + glyph + ui::px(ui::space::s);
        ImGui::SetCursorScreenPos(ImVec2(name_at.x, row.y));
        const std::string& name = cached_owner_label(gr.id);
        if (ImGui::InvisibleButton("##name", ImVec2(name_w, row_h))) {
            if (gr.object) {
                click_select(gr.id, true);
            } else {
                select_timeline_group(gr);
            }
        }
        const bool name_hovered = ImGui::IsItemHovered();
        // 名前をドラッグ: 並べ替え・グループへの出し入れ (M2-15)。選んでいる行なら選んでいるもの全部を運ぶ
        if (gr.object) {
            const std::vector<std::string> ids = picked ? picked_ids() : std::vector<std::string>{gr.id};
            std::string payload;
            for (const std::string& id : ids) payload += (payload.empty() ? "" : "\n") + id;
            char label[64];
            if (ids.size() > 1) std::snprintf(label, sizeof(label), "%zu 個", ids.size());
            ui::drag_source(kDragObjects, payload, ids.size() > 1 ? label : name.c_str());
        }
        timeline_name_help(
            gr, !gr.object ? "押すと選びます。左の三角で値ごとのキーの行を開く・閉じる"
                : has      ? "押すと選びます。ドラッグで並べ替え (グループの上に置くと中へ)。左の三角で値ごとのキーの行を開く・閉じる"
                           : "押すと選びます。ドラッグで並べ替え (グループの上に置くと中へ)");
        // 名前の右クリック: 一覧の行と同じメニュー (範囲の操作のメニューは、バーの右クリック)
        if (gr.object && ui::begin_item_menu("##menu")) {
            if (!is_picked(gr.id)) select_object(gr.id);
            object_menu();
            ui::end_menu();
        }
        if (shown) {
            // 一覧の行と同じ見た目: 種類のアイコンと名前、右の端に組み合わせ方 (元・引く・足す・重なり)
            const ImVec2 mn(name_at.x, row.y), mx(names_end, row.y + row_h);
            if (picked || name_hovered) {
                const ImU32 back = !picked ? ui::color::raised_hover : name_hovered ? ui::color::accent_bg_hover : ui::color::accent_bg;
                rdl->AddRectFilled(mn, mx, back, ui::px(ui::kRadiusButton));
            }
            const auto faded = [&](ImU32 col) { return gr.weak ? ui::color::with_alpha(col, ui::color::weak_icon_alpha) : col; };
            ui::draw_icon(rdl, gr.icon, ImVec2(name_at.x + ui::px(ui::space::xs) + glyph * 0.5f, row.y + row_h * 0.5f), glyph, faded(gr.icon_color));
            float name_right = names_end;
            if (gr.badge) {
                const float w = ImGui::CalcTextSize(gr.badge).x;
                rdl->AddText(ImVec2(name_right - w - ui::px(ui::space::xs), row.y + text_top),
                             picked ? ui::color::text : faded(ui::color::kind_boolean_icon), gr.badge);
                name_right -= w + ui::px(ui::space::s);
            }
            ui::clipped_text(rdl, mn, ImVec2(std::max(name_right, mn.x), mx.y), ImVec2(text_x, row.y + text_top),
                             gr.weak && !picked && !name_hovered ? ui::color::text_weak : ui::color::text, name.c_str());
        }
        if (gr.object && gr.id == kTextObjectId) {
            timeline_text_bar(gr.id, row, row_h, area_x0, area_w, picked);
        } else if (gr.object) {
            if (Object* ro = eval_object(gr.id)) timeline_range_bar(*ro, row, row_h, area_x0, area_w, picked, x_of, t_of);
        }
        if (has && !open) {
            // 閉じている: 値のキーの時間をまとめた ◆ (押すとその時間へ)
            std::vector<double> times;
            for (const std::size_t ti : gr.tracks) {
                for (const Key& k : g.scene.animation[ti].keys) times.push_back(k.t);
            }
            std::sort(times.begin(), times.end());
            double last = -1.0e30;
            int n = 0;
            for (const double t : times) {
                if (t - last <= key_tolerance()) continue;
                last = t;
                const ImVec2 c(x_of(t), row.y + row_h * 0.5f);
                ImGui::SetCursorScreenPos(ImVec2(c.x - row_h * 0.4f, row.y));
                ImGui::PushID(n++);
                if (ImGui::InvisibleButton("##sum", ImVec2(row_h * 0.8f, row_h))) set_time(t);
                ui::draw_diamond(rdl, c, ui::px(ui::kTimelineKeyRadius) * 0.8f,
                                 ImGui::IsItemHovered() ? ui::color::text : ui::color::text_weak, true);
                ImGui::SetItemTooltip("%.2f 秒 (押すとこの時間へ。開くとキーを動かせます)", t);
                ImGui::PopID();
            }
        }
        ImGui::SetCursorScreenPos(ImVec2(row.x, row.y + row_h));
        if (open) {
            for (const std::size_t ti : gr.tracks) {
                track_row(ti, text_x + ui::px(ui::space::s), look.bands[gi]);
                if (changed_keys) break;
            }
        }
        // 並べ替えの行き先 (M2-15)
        if (gr.object) {
            const ImVec2 end(area.right, ImGui::GetCursorScreenPos().y);
            std::string payload;
            bool dropped = false;
            const ui::DropSpot spot =
                ui::drop_spot("##drop", kDragObjects, row, end, row_h, kind_style(gr.kind).band != 0, &payload, &dropped);
            std::size_t at = gi;
            DropPlace place = DropPlace::Before;
            float line_y = row.y;
            if (spot == ui::DropSpot::Into) {
                place = DropPlace::Into;
                ui::drop_frame(row, ImVec2(end.x, row.y + row_h));
            } else if (spot == ui::DropSpot::After) {
                line_y = end.y;
                // 次のオブジェクトの行 (文字アニメの行は飛ばす)
                std::size_t next = gi + 1;
                while (next < groups.size() && !groups[next].object && groups[next].depth > gr.depth) ++next;
                const int next_depth = next < groups.size() && groups[next].object ? groups[next].depth : 0;
                if (next_depth > gr.depth) {
                    at = next;  // 開いた親のすぐ下 = 1 つめの子の前
                } else {
                    // 一番後ろの子の下: マウスを左へ寄せると、その親の後ろ (グループの外) へ
                    place = DropPlace::After;
                    const float mouse_x = ImGui::GetIO().MousePos.x;
                    while (groups[at].depth > next_depth && mouse_x < row.x + indent_w * static_cast<float>(groups[at].depth)) {
                        const int depth = groups[at].depth;
                        while (at > 0 && groups[at].depth >= depth) --at;
                    }
                }
            }
            if (spot == ui::DropSpot::Before || spot == ui::DropSpot::After) {
                ui::drop_line(row.x + indent_w * static_cast<float>(groups[at].depth), end.x, line_y);
            }
            if (dropped && spot != ui::DropSpot::None) move_objects_later(split_ids(payload), groups[at].id, place);
        }
        if (const float next = ImGui::GetCursorScreenPos().y; next > clip_top && row.y < clip_bottom) {
            look.draw_guides(rdl, gi, row.x, indent_w, row.y, std::floor(row.y + row_h * 0.5f), next, row.x + indent + (has ? 0.0f : indent_w * 0.6f));
        }
        ImGui::PopID();
    }
    float line_bottom = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y;  // 再生位置の線の下の端 (注の字には重ねない)
    if (g.scene.animation.empty()) {
        line_bottom = std::min(line_bottom, ImGui::GetCursorScreenPos().y);
        ui::note("キーはまだありません。右の設定の ◇ を押すと、今の時間にキーを打てます。");
    }
    // 行の下の空いた所へ: 一番上の段の一番後ろ (グループの外) へ (M2-15)
    if (ImGui::GetDragDropPayload()) {
        const ImVec2 mn = ImGui::GetCursorScreenPos();
        const float bottom = std::max(ImGui::GetWindowPos().y + ImGui::GetWindowSize().y, mn.y + row_h);
        std::size_t last = groups.size();
        for (std::size_t i = 0; i < groups.size(); ++i) {
            if (groups[i].object && groups[i].depth == 0) last = i;
        }
        std::string payload;
        bool dropped = false;
        if (last < groups.size() &&
            ui::drop_spot("##drop_end", kDragObjects, mn, ImVec2(area.right, bottom), row_h, false, &payload, &dropped) !=
                ui::DropSpot::None) {
            ui::drop_line(mn.x, area.right, mn.y);
            if (dropped) move_objects_later(split_ids(payload), groups[last].id, DropPlace::After);
        }
    }
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
    ui::drag_scroll(kDragObjects);
    // キーのドラッグ: 選んだキーをマウスの時間へ。別のキーがある時間には置かない (飛び越えはする)
    if (g.key_dragging) {
        Track* dragged = find_track(g.scene, g.key_target);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || !dragged || g.key_index < 0 ||
            g.key_index >= static_cast<int>(dragged->keys.size())) {
            g.key_dragging = false;
            g.pending_commit = true;
        } else {
            const double t = snap_time(t_of(ImGui::GetIO().MousePos.x));
            const int other = find_key(*dragged, t, key_tolerance());
            if (t != dragged->keys[static_cast<std::size_t>(g.key_index)].t && (other < 0 || other == g.key_index)) {
                g.key_index = move_key(g.scene, g.key_target, g.key_index, t, key_tolerance());
                g.view_dirty = true;
            }
        }
    }
    // 今の時間の線
    {
        const float x = x_of(g.time);
        rdl->AddLine(ImVec2(x, ImGui::GetWindowPos().y), ImVec2(x, line_bottom), ui::color::accent, ui::px(ui::kLineBold));
    }
    if (ImGui::IsWindowFocused()) g.place_now = g.place_now.value_or(place::kNone) | place::kKeys;  // Delete で選んだキーを消す
    ImGui::EndChild();
}

}  // namespace scene3d::plugin::editor
