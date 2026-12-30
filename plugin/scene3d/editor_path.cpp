// パスの窓 (押し出し・回転体の断面・スイープのレール) (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "text3d/tessellate.hpp"

namespace scene3d::plugin::editor {

//---------------------------------------------------------------------
//	画面: パス (S6-2。押し出しの 2D の輪郭・回転体 (S6-3) の断面・スイープ (S6-4) のレールと断面を点とハンドルで描く窓)
//---------------------------------------------------------------------
void open_path_editor(const std::string& id, int part) {
    if (g.path_obj != id || g.path_part != part) {
        g.path_contour = -1;
        g.path_point = -1;
        g.path_new_contour = false;
        g.path_fit = true;
    }
    g.path_obj = id;
    g.path_part = part;
    g.path_open = true;
    g.path_drag = -1;
}

namespace {

// パスを持つオブジェクトか (押し出しのパス・回転体・スイープ)
bool has_path(const Object* o) {
    return o && (o->type == ObjectType::Revolve || o->type == ObjectType::Sweep ||
                 (o->type == ObjectType::Extrude && o->extrude.kind == ProfileKind::Path));
}
// 窓で編集するパス (スイープは g.path_part でレールか断面)
ProfilePath& object_path(Object& o) {
    if (o.type == ObjectType::Sweep) return g.path_part == 1 ? o.sweep.section : o.sweep.rail;
    return o.type == ObjectType::Revolve ? o.revolve.path : o.extrude.path;
}

// 窓で編集しているパスのオブジェクト (画面の値 g.eval の中)。無い・パスでなければ null
Object* path_target() {
    Object* o = eval_object(g.path_obj);
    return has_path(o) ? o : nullptr;
}

PathPoint* selected_path_point(ProfilePath& path) {
    if (g.path_contour < 0 || g.path_contour >= static_cast<int>(path.size())) return nullptr;
    PathContour& c = path[static_cast<std::size_t>(g.path_contour)];
    if (g.path_point < 0 || g.path_point >= static_cast<int>(c.points.size())) return nullptr;
    return &c.points[static_cast<std::size_t>(g.path_point)];
}

// 選んだ点を消す (点が無くなった輪郭も消す)
void delete_path_point(ProfilePath& path) {
    if (!selected_path_point(path)) return;
    PathContour& c = path[static_cast<std::size_t>(g.path_contour)];
    c.points.erase(c.points.begin() + g.path_point);
    if (c.points.empty()) {
        path.erase(path.begin() + g.path_contour);
        g.path_contour = -1;
        g.path_point = -1;
    } else {
        g.path_point = std::max(g.path_point - 1, 0);
    }
}

// グリッドの間隔 (px): 画面で kPathGridGap 以上空く 1・2・5 × 10^n
float path_grid_step(float zoom) {
    const float want = ui::px(ui::kPathGridGap) / std::max(zoom, 1e-6f);
    float step = std::pow(10.0f, std::floor(std::log10(std::max(want, 1e-3f))));
    for (const float k : {1.0f, 2.0f, 5.0f, 10.0f}) {
        if (step * k >= want) return step * k;
    }
    return step * 10.0f;
}

// 同じ幅の 2 つを並べる segmented の幅 (longest: 長い方の名前)
float pair_width(const char* longest) { return (ImGui::CalcTextSize(longest).x + ui::px(ui::space::m) * 2.0f) * 2.0f; }

}  // namespace

void draw_path_editor() {
    g.path_hovered = false;
    if (!g.path_open) return;
    // 一覧でほかのパスを選んだら、そのパスを編集する
    if (g.sel == Selection::Object && g.sel_id != g.path_obj) {
        if (has_path(eval_object(g.sel_id))) open_path_editor(g.sel_id, 0);
    }
    Object* o = path_target();
    if (!o) {
        g.path_open = false;
        g.path_drag = -1;
        return;
    }
    const bool revolve = o->type == ObjectType::Revolve;  // 回転体の断面: 開いた線も描ける・縦の軸 (X = 0) を出す
    const bool sweep = o->type == ObjectType::Sweep;       // スイープ: レールと断面を切り替える。どちらも開いた線を描ける
    if (!sweep) g.path_part = 0;
    const bool rail = sweep && g.path_part == 0;
    const bool open_ok = revolve || sweep;  // 開いた線を描ける (押し出しはいつも閉じて塗る)
    ProfilePath& path = object_path(*o);
    const bool locked = is_locked(g.eval, *o);
    ui::Edit edit;  // この窓で変えた値 (最後に track)
    const auto changed_now = [&edit] { edit.changed = edit.finished = true; };
    // 操作の説明はヘルプマーク (?) にまとめる (12/21 ゆむさん)
    std::string about;
    if (revolve) about += "・縦の線 (X = 0) が回転の軸。軸の左は使いません\n";
    if (rail) about += "・正面から見た線。断面はこの線に沿って、描いた向き (最初の点から) に進みます\n";
    if (sweep && !rail) about += "・原点 (十字) がレールの上の点。右 = レールの進む向きの右、上 = 手前\n";
    about += g.path_pen ? (open_ok ? "・クリック: 点を追加\n・ドラッグ: ハンドルを引き出す\n・端の点をクリック: そこから足す\n"
                                     "・最初の点をクリック: 閉じる\n・Esc: 選択へ\n"
                                   : "・クリック: 点を追加\n・ドラッグ: ハンドルを引き出す\n・点をクリック: その点の次へ足す\n"
                                     "・Esc: 選択へ\n")
                        : "・ドラッグ: 点・ハンドルを動かす\n・線をダブルクリック: 点を追加\n・点をダブルクリック: なめらか⇄角\n"
                          "・右クリック: メニュー\n・Delete: 点を削除\n・点を選ぶと位置を数値で変えられます\n";
    about += "・Ctrl + ホイール: 拡大縮小\n・中ドラッグ: 移動\n・Shift: 縦か横だけ\n・Alt: グリッドに合わせる";
    const std::string editing = o->name + (locked ? " (ロック中)" : "");
    ui::WindowFrame frame{ui::Icon::Path, "パス", editing.c_str(), about.c_str(), ui::kPathWindowWidth, ui::kPathWindowHeight};
    frame.min_width = ui::kPathWindowMinWidth;
    frame.min_height = ui::kPathWindowMinHeight;
    if (!ui::begin_window(frame, &g.path_open)) {
        ui::end_window();
        return;
    }
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) g.place_now = place::kNone;
    // 1 行目: 描くパス (スイープ)・道具・輪郭を追加、右端に全体を表示
    const float gap = ui::px(ui::space::m), fit_x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - std::floor(ui::px(ui::kFrameHeight));
    bool switched = false;  // レールと断面を切り替えた (絵は次のフレームから)
    if (sweep) {
        static constexpr ui::SegmentItem kParts[] = {{"レール", nullptr, "断面を沿わせる線 (正面から見た平面)"},
                                                     {"断面", nullptr, "レールに沿わせる形 (原点がレールの上の点、上が手前)"}};
        int part = g.path_part;
        if (ui::segmented("##part", &part, kParts, 2, pair_width("レール"), true) && part != g.path_part) {
            open_path_editor(o->id, part);
            switched = true;
        }
        ImGui::SameLine(0.0f, gap);
    }
    ui::begin_disabled(locked);
    static constexpr ui::SegmentItem kTools[] = {{"選択", nullptr, "点・ハンドルをドラッグで動かす。線をダブルクリックで点を追加"},
                                                 {"ペン", nullptr, "クリックで選んだ点の次に点を追加。ドラッグでハンドルを引き出す (なめらかな点)"}};
    int tool = g.path_pen ? 1 : 0;
    if (ui::segmented("##tool", &tool, kTools, 2, pair_width("選択"), true)) g.path_pen = tool == 1;
    ImGui::SameLine(0.0f, gap);
    if (ui::button("輪郭を追加", open_ok ? "ペンの次のクリックから新しい線を描きます。最初の点をクリックすると閉じた輪郭になります"
                                         : "ペンの次のクリックから新しい輪郭を描きます。重なった輪郭は穴になります")) {
        g.path_pen = true;
        g.path_new_contour = true;
    }
    ImGui::SameLine();
    ImGui::SetCursorPosX(fit_x);
    if (ui::icon_button("##fit", ui::Icon::Fit, "全体を表示", nullptr, ui::ButtonLook::Plain, nullptr, ui::kFrameHeight)) g.path_fit = true;
    // 2 行目: 選んだ点の値。選んでいない間も同じ高さを空ける (点を押したときに描く所がずれると、つかんだ点まで動いてしまう。M2-72)
    const float row_y = ImGui::GetCursorPosY();
    if (PathPoint* sel = selected_path_point(path)) {
        PathContour& contour = path[static_cast<std::size_t>(g.path_contour)];
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("点の位置");
        ui::help("選んだ点の X・Y (オブジェクトの座標。原点は形の回転・拡大の中心)");
        ImGui::SameLine();
        const float between = ui::px(ui::space::xs);
        const float right = gap + ui::check_width("なめらか") + (open_ok ? gap + ui::check_width("閉じる") : 0.0f);
        const float field = std::max(std::floor((ImGui::GetContentRegionAvail().x - right - between) * 0.5f), ui::px(ui::kMinArea));
        const ui::Num number{1.0f, 0.0f, 0.0f, "%.1f", "px"};
        const auto value = [&](const char* id, float* v, const char* help) {
            const ui::Edit e = ui::drag_number_width(id, v, number, 0.0f, field);
            ui::help(help);
            edit.changed |= e.changed;
            edit.finished |= e.finished;
        };
        value("##x", &sel->p.x, "X");
        ImGui::SameLine(0.0f, between);
        value("##y", &sel->p.y, "Y");
        ImGui::SameLine(0.0f, gap);
        bool smooth = sel->smooth;
        if (ui::check_inline("なめらか", &smooth, "ハンドルを一直線に連動させます。オフにすると角 (ハンドルを消す)")) {
            set_path_point_smooth(contour, static_cast<std::size_t>(g.path_point), smooth);
            changed_now();
        }
        if (open_ok) {
            ImGui::SameLine(0.0f, gap);
            if (ui::check_inline("閉じる", &contour.closed, rail ? "選んだ点の線を閉じて輪にします (始めと終わりがつながる)"
                                                                 : "選んだ点の輪郭を閉じます (中の詰まった立体)。オフで開いた線 (厚みの無い面)")) {
                changed_now();
            }
        }
    } else {
        ui::note_inline(path.empty() ? "「ペン」でクリックすると、点を置けます" : "点を選ぶと、ここで位置を数値で変えられます");
    }
    ImGui::SetCursorPosY(row_y + ImGui::GetFrameHeightWithSpacing());
    if (sweep && !rail && o->sweep.section_kind == SweepSectionKind::Circle) {
        ui::warn("断面が「円」なので、この断面は使われません (右の設定の断面を「パス」にすると使います)");
    }

    // 描く所
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 size(std::max(avail.x, ui::px(ui::kMinArea)), std::max(avail.y, ui::px(ui::kMinArea)));
    const ImVec2 org = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##path", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    g.path_hovered = hovered || active;
    const ImGuiIO& io = ImGui::GetIO();
    // 表示を形に合わせる (原点も入れる)
    if (g.path_fit) {
        text3d::Vec2 lo{0.0f, 0.0f}, hi{0.0f, 0.0f};
        text3d::Vec2 plo, phi;
        if (path_bounds(path, plo, phi)) {
            lo = {std::min(lo.x, plo.x), std::min(lo.y, plo.y)};
            hi = {std::max(hi.x, phi.x), std::max(hi.y, phi.y)};
        } else {
            lo = {-200.0f, -200.0f};
            hi = {200.0f, 200.0f};
        }
        const float pad = ui::px(ui::kPathPad);
        const float w = std::max(hi.x - lo.x, 1.0f), h = std::max(hi.y - lo.y, 1.0f);
        g.path_zoom = std::clamp(std::min((size.x - pad * 2.0f) / w, (size.y - pad * 2.0f) / h), 0.001f, 1000.0f);
        g.path_cx = (lo.x + hi.x) * 0.5f;
        g.path_cy = (lo.y + hi.y) * 0.5f;
        g.path_fit = false;
    }
    const ImVec2 mid(org.x + size.x * 0.5f, org.y + size.y * 0.5f);
    const auto to_screen = [&](text3d::Vec2 p) {
        return ImVec2(mid.x + (p.x - g.path_cx) * g.path_zoom, mid.y + (p.y - g.path_cy) * g.path_zoom);
    };
    const auto from_screen = [&](ImVec2 q) {
        return text3d::Vec2{g.path_cx + (q.x - mid.x) / g.path_zoom, g.path_cy + (q.y - mid.y) / g.path_zoom};
    };
    // Ctrl+ホイール: カーソルの所を中心に拡大縮小。中ドラッグ: 移動
    if (hovered && io.KeyCtrl && io.MouseWheel != 0.0f) {
        const text3d::Vec2 m = from_screen(io.MousePos);
        g.path_zoom = std::clamp(g.path_zoom * std::pow(1.25f, io.MouseWheel), 0.001f, 1000.0f);
        g.path_cx = m.x - (io.MousePos.x - mid.x) / g.path_zoom;
        g.path_cy = m.y - (io.MousePos.y - mid.y) / g.path_zoom;
    }
    if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f)) {
        g.path_cx -= io.MouseDelta.x / g.path_zoom;
        g.path_cy -= io.MouseDelta.y / g.path_zoom;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(org, ImVec2(org.x + size.x, org.y + size.y), ui::color::bg);
    dl->PushClipRect(org, ImVec2(org.x + size.x, org.y + size.y), true);
    // グリッド (細かい線と、5 つごとの線) と原点の線
    const float step = path_grid_step(g.path_zoom);
    const text3d::Vec2 v0 = from_screen(org), v1 = from_screen(ImVec2(org.x + size.x, org.y + size.y));
    for (int axis = 0; axis < 2; ++axis) {
        const float lo = axis == 0 ? v0.x : v0.y, hi = axis == 0 ? v1.x : v1.y;
        for (float v = std::ceil(lo / step) * step; v <= hi; v += step) {
            const bool major = std::abs(std::remainder(v, step * 5.0f)) < step * 1e-3f;
            const bool zero = std::abs(v) < step * 1e-3f;
            const ImU32 col = zero ? ui::color::text_weak : major ? ui::color::graph_line : ui::color::graph_line_fine;
            if (axis == 0) dl->AddLine(to_screen({v, v0.y}), to_screen({v, v1.y}), col);
            else dl->AddLine(to_screen({v0.x, v}), to_screen({v1.x, v}), col);
        }
    }
    // 形 (角の丸め・枠をかけた結果) を薄く塗る。値が変わったときだけ作り直す
    {
        static std::string cached_key;
        static text3d::FlatShape flat;
        ProfileParams params;
        if (rail) {
            // レール: 塗らない (線だけ)
            params.kind = ProfileKind::Path;
        } else if (open_ok) {
            // 回転体・スイープの断面: 閉じた輪郭だけを塗る (開いた線は面にならない)
            params.kind = ProfileKind::Path;
            for (const PathContour& c : path) {
                if (c.closed) params.path.push_back(c);
            }
        } else {
            params = profile_params(o->extrude);
        }
        // 曲線の細かさは画面の 0.5px 程度 (2 の累乗に丸めて、拡大縮小のたびには作り直さない)
        const float tol = std::exp2(std::round(std::log2(0.5f / std::max(g.path_zoom, 0.001f))));
        std::string key;
        append_profile_key(key, params);
        key += std::to_string(tol);
        if (open_ok) key += 'R';
        if (key != cached_key) {
            cached_key = key;
            flat = params.path.empty() && open_ok ? text3d::FlatShape{} : text3d::tessellate(build_profile_outline(params, tol));
        }
        const ImU32 fill = ui::color::with_alpha(ui::color::accent, ui::kPathFillAlpha);
        for (std::size_t i = 0; i + 2 < flat.cap_indices.size(); i += 3) {
            dl->AddTriangleFilled(to_screen(flat.cap_vertices[flat.cap_indices[i]]), to_screen(flat.cap_vertices[flat.cap_indices[i + 1]]),
                                  to_screen(flat.cap_vertices[flat.cap_indices[i + 2]]), fill);
        }
    }
    if (sweep && !rail) {
        // スイープの断面: 原点 (レールの上の点) に印
        const ImVec2 o0 = to_screen({0.0f, 0.0f});
        const float r = ui::px(ui::kPathOriginMark);
        dl->AddCircle(o0, r, ui::color::text, 0, ui::px(ui::kLine));
        dl->AddLine(ImVec2(o0.x - r * 1.8f, o0.y), ImVec2(o0.x + r * 1.8f, o0.y), ui::color::text, ui::px(ui::kLine));
        dl->AddLine(ImVec2(o0.x, o0.y - r * 1.8f), ImVec2(o0.x, o0.y + r * 1.8f), ui::color::text, ui::px(ui::kLine));
    }
    if (revolve) {
        // 回転体: 軸の左 (使わない所) を暗くし、軸の線と、軸で折り返した断面 (回した形の輪郭) を薄く出す
        const ImVec2 axis_top = to_screen({0.0f, v0.y}), axis_bottom = to_screen({0.0f, v1.y});
        if (axis_top.x > org.x) {
            const ImU32 cut = ui::color::with_alpha(ui::color::bg, ui::kPathCutAlpha);
            dl->AddRectFilled(org, ImVec2(std::min(axis_top.x, org.x + size.x), org.y + size.y), cut);
        }
        dl->AddLine(axis_top, axis_bottom, ui::color::text_weak, ui::px(ui::kLineBold));
        const auto mirror = [&](text3d::Vec2 p) { return to_screen({-p.x, p.y}); };
        for (const PathContour& c : path) {
            const std::size_t n = c.points.size();
            for (std::size_t i = 0; i < path_segment_count(c); ++i) {
                const PathPoint& a = c.points[i];
                const PathPoint& b = c.points[(i + 1) % n];
                dl->AddBezierCubic(mirror(a.p), mirror(a.p + a.out), mirror(b.p + b.in), mirror(b.p), ui::color::text_weak,
                                   ui::px(ui::kLine));
            }
        }
    }
    {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "グリッド %g px", static_cast<double>(step));
        dl->AddText(ImVec2(org.x + ui::px(ui::space::s), org.y + ui::px(ui::space::xs)), ui::color::text_weak, buf);
    }
    // パスの線 (区間ごとに 3 次ベジェ。開いた輪郭は最後から最初へ戻らない)
    for (const PathContour& c : path) {
        const std::size_t n = c.points.size();
        for (std::size_t i = 0; i < path_segment_count(c); ++i) {
            const PathPoint& a = c.points[i];
            const PathPoint& b = c.points[(i + 1) % n];
            dl->AddBezierCubic(to_screen(a.p), to_screen(a.p + a.out), to_screen(b.p + b.in), to_screen(b.p), ui::color::accent,
                               ui::px(ui::kLineBold));
        }
    }
    // つかめる物: 選んだ点のハンドルと、その前後の点の、選んだ点の側のハンドル
    struct Grip {
        int contour, point, kind;  // kind: 0 = 点、1 = 入るハンドル、2 = 出るハンドル
        ImVec2 at;
    };
    std::vector<Grip> grips;
    for (std::size_t ci = 0; ci < path.size(); ++ci) {
        const PathContour& c = path[ci];
        const int n = static_cast<int>(c.points.size());
        for (int i = 0; i < n; ++i) {
            const PathPoint& p = c.points[static_cast<std::size_t>(i)];
            grips.push_back({static_cast<int>(ci), i, 0, to_screen(p.p)});
        }
        if (static_cast<int>(ci) != g.path_contour || g.path_point < 0 || g.path_point >= n) continue;
        const int s = g.path_point;
        const auto handle = [&](int i, int kind) {
            const PathPoint& p = c.points[static_cast<std::size_t>(i)];
            const text3d::Vec2 h = kind == 1 ? p.in : p.out;
            if (h.x == 0.0f && h.y == 0.0f) return;
            grips.push_back({static_cast<int>(ci), i, kind, to_screen(p.p + h)});
            dl->AddLine(to_screen(p.p), to_screen(p.p + h), ui::color::text_weak);
        };
        handle(s, 1);
        handle(s, 2);
        if (n > 1) {
            if (c.closed || s > 0) handle((s + n - 1) % n, 2);
            if (c.closed || s + 1 < n) handle((s + 1) % n, 1);
        }
    }
    // マウスの下の物 (ハンドルを点より先に)
    int hit = -1;
    float hit_d = ui::px(ui::kCurveHit);
    for (int pass = 0; pass < 2 && hit < 0; ++pass) {
        for (std::size_t i = 0; i < grips.size(); ++i) {
            if ((grips[i].kind == 0) != (pass == 1)) continue;
            const float dx = grips[i].at.x - io.MousePos.x, dy = grips[i].at.y - io.MousePos.y;
            const float d = std::sqrt(dx * dx + dy * dy);
            if (d < hit_d) {
                hit_d = d;
                hit = static_cast<int>(i);
            }
        }
    }
    for (std::size_t i = 0; i < grips.size(); ++i) {
        const Grip& gr = grips[i];
        const bool hot = static_cast<int>(i) == hit;
        const bool selected = gr.kind == 0 && gr.contour == g.path_contour && gr.point == g.path_point;
        if (gr.kind == 0) {
            const float r = ui::px(ui::kCurveAnchor);
            const bool smooth = path[static_cast<std::size_t>(gr.contour)].points[static_cast<std::size_t>(gr.point)].smooth;
            const ImU32 col = hot || selected ? ui::color::text : ui::color::accent;
            if (smooth) {
                if (selected) dl->AddCircleFilled(gr.at, r, col);
                else dl->AddCircle(gr.at, r, col, 0, ui::px(ui::kLineBold));
            } else {
                if (selected) dl->AddRectFilled(ImVec2(gr.at.x - r, gr.at.y - r), ImVec2(gr.at.x + r, gr.at.y + r), col);
                else dl->AddRect(ImVec2(gr.at.x - r, gr.at.y - r), ImVec2(gr.at.x + r, gr.at.y + r), col, 0.0f, 0, ui::px(ui::kLineBold));
            }
        } else {
            dl->AddCircleFilled(gr.at, ui::px(ui::kCurveHandle), hot ? ui::color::text : ui::color::text_weak);
        }
    }
    dl->PopClipRect();

    // つかんだ物の新しい位置 (始めの位置 + マウスの動き): Alt でグリッドに合わせ、Shift で縦か横だけ
    const auto place = [&]() {
        const text3d::Vec2 from = g.path_drag_from;
        text3d::Vec2 q = from + (from_screen(io.MousePos) - g.path_grab);
        if (io.KeyAlt) {
            q.x = std::round(q.x / step) * step;
            q.y = std::round(q.y / step) * step;
        }
        if (io.KeyShift) {
            if (std::abs(q.x - from.x) >= std::abs(q.y - from.y)) q.y = from.y;
            else q.x = from.x;
        }
        return q;
    };
    if (!locked) {
        const bool double_click = hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
        if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !double_click) {
            g.path_grab = from_screen(io.MousePos);
            // ペンで開いた線の端からもう一方の端をクリック: 閉じる (回転体・スイープ)
            bool closed_now = false;
            if (hit >= 0 && g.path_pen && open_ok && grips[static_cast<std::size_t>(hit)].kind == 0 &&
                grips[static_cast<std::size_t>(hit)].contour == g.path_contour && selected_path_point(path)) {
                PathContour& c = path[static_cast<std::size_t>(g.path_contour)];
                const int n = static_cast<int>(c.points.size());
                const int at = grips[static_cast<std::size_t>(hit)].point;
                if (!c.closed && n >= 3 && ((g.path_point == n - 1 && at == 0) || (g.path_point == 0 && at == n - 1))) {
                    c.closed = true;
                    g.path_point = at;
                    g.path_drag = -1;
                    closed_now = true;
                    changed_now();
                }
            }
            if (closed_now) {
                // 閉じただけ (点は動かさない)
            } else if (hit >= 0) {
                const Grip& gr = grips[static_cast<std::size_t>(hit)];
                g.path_contour = gr.contour;
                g.path_point = gr.point;
                g.path_drag = gr.kind;
                g.path_new_contour = false;
                const PathPoint& p = path[static_cast<std::size_t>(gr.contour)].points[static_cast<std::size_t>(gr.point)];
                g.path_drag_from = gr.kind == 0 ? p.p : p.p + (gr.kind == 1 ? p.in : p.out);
            } else if (g.path_pen) {
                // 点を足す: 選んだ点の次 (無ければ / 新しい輪郭なら、新しい輪郭の最初)
                g.path_drag_from = g.path_grab;
                const text3d::Vec2 q = place();
                PathPoint np;
                np.p = q;
                if (g.path_new_contour || !selected_path_point(path)) {
                    if (static_cast<int>(path.size()) < kMaxPathContours) {
                        path.push_back(PathContour{});
                        path.back().closed = !open_ok;  // 回転体・スイープの新しい線は開いたまま (最初の点をクリックで閉じる)
                        path.back().points.push_back(np);
                        g.path_contour = static_cast<int>(path.size()) - 1;
                        g.path_point = 0;
                    }
                } else {
                    PathContour& c = path[static_cast<std::size_t>(g.path_contour)];
                    if (static_cast<int>(c.points.size()) < kMaxPathPoints) {
                        if (!c.closed && g.path_point == 0 && c.points.size() > 1) {
                            c.points.insert(c.points.begin(), np);  // 開いた線の最初の点から: 前へ伸ばす
                        } else {
                            c.points.insert(c.points.begin() + g.path_point + 1, np);
                            ++g.path_point;
                        }
                    }
                }
                g.path_new_contour = false;
                g.path_drag = 3;
                g.path_drag_from = q;
                g.path_grab = q;
                edit.changed = true;
            } else {
                g.path_contour = -1;
                g.path_point = -1;
            }
        }
        PathPoint* sel = selected_path_point(path);
        if (g.path_drag >= 0 && sel && active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (g.path_drag == 0) {
                const text3d::Vec2 q = place();
                if (q.x != sel->p.x || q.y != sel->p.y) {
                    sel->p = q;
                    edit.changed = true;
                }
            } else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, ui::px(ui::kDragThreshold))) {
                // ハンドル: 点からの差。ペンで引き出すときは、なめらかな点にして両側へ
                const text3d::Vec2 h = place() - sel->p;
                if (g.path_drag == 3) {
                    sel->smooth = true;
                    sel->out = h;
                    sel->in = h * -1.0f;
                } else {
                    move_path_handle(*sel, g.path_drag == 2, h);
                }
                edit.changed = true;
            }
        }
        if (ImGui::IsItemDeactivated() && g.path_drag >= 0) {
            g.path_drag = -1;
            edit.finished = true;
        }
        if (double_click) {
            g.path_drag = -1;
            if (hit >= 0 && grips[static_cast<std::size_t>(hit)].kind == 0) {
                // 点: なめらか ⇄ 角
                const Grip& gr = grips[static_cast<std::size_t>(hit)];
                PathContour& c = path[static_cast<std::size_t>(gr.contour)];
                set_path_point_smooth(c, static_cast<std::size_t>(gr.point), !c.points[static_cast<std::size_t>(gr.point)].smooth);
                g.path_contour = gr.contour;
                g.path_point = gr.point;
                changed_now();
            } else if (hit < 0 && !g.path_pen) {
                // 線: そこに点を足す (形は変わらない)
                const PathHit h = nearest_path_segment(path, from_screen(io.MousePos));
                if (h.contour >= 0 && h.distance * g.path_zoom < ui::px(ui::kCurveHit)) {
                    PathContour& c = path[static_cast<std::size_t>(h.contour)];
                    if (static_cast<int>(c.points.size()) < kMaxPathPoints) {
                        g.path_contour = h.contour;
                        g.path_point = static_cast<int>(insert_path_point(c, static_cast<std::size_t>(h.segment), h.t));
                        changed_now();
                    }
                }
            }
        }
        // 右クリック: 点のメニュー
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hit >= 0 && grips[static_cast<std::size_t>(hit)].kind == 0) {
            g.path_contour = grips[static_cast<std::size_t>(hit)].contour;
            g.path_point = grips[static_cast<std::size_t>(hit)].point;
            ui::open_menu("##pathmenu");
        }
        if (ui::begin_menu("##pathmenu")) {
            if (PathPoint* p = selected_path_point(path)) {
                PathContour& c = path[static_cast<std::size_t>(g.path_contour)];
                if (ui::menu_item(p->smooth ? "角の点へ" : "なめらかな点へ")) {
                    set_path_point_smooth(c, static_cast<std::size_t>(g.path_point), !p->smooth);
                    changed_now();
                }
                const char* open_help = rail ? "輪を開いた線にします" : "閉じた輪郭を開いた線にします (厚みの無い面)";
                const char* close_help = rail ? "最後の点と最初の点をつなぎます (輪)" : "最後の点と最初の点をつなぎます (中の詰まった立体)";
                if (open_ok && ui::menu_item(c.closed ? "輪郭を開く" : "輪郭を閉じる", c.closed ? open_help : close_help)) {
                    c.closed = !c.closed;
                    changed_now();
                }
                if (ui::menu_item("点を削除")) {
                    delete_path_point(path);
                    changed_now();
                } else if (ui::menu_item("輪郭を削除", "この点の輪郭を全部消します")) {
                    path.erase(path.begin() + g.path_contour);
                    g.path_contour = -1;
                    g.path_point = -1;
                    changed_now();
                }
            }
            ui::end_menu();
        }
        if (ImGui::IsWindowFocused() && !io.WantTextInput) {
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) {
                if (selected_path_point(path)) {
                    delete_path_point(path);
                    changed_now();
                }
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                if (g.path_pen) g.path_pen = false;
                else {
                    g.path_contour = -1;
                    g.path_point = -1;
                }
            }
        }
    }
    ui::end_disabled();
    track(edit);
    ui::end_window();
    if (switched) {
        g.path_fit = true;  // このフレームは前のパスに合わせてしまったので、もう一度
        request_frame();
    }
}

}  // namespace scene3d::plugin::editor
