// イージングの曲線の窓 (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "scene3d/keyframe_edit.hpp"

namespace scene3d::plugin::editor {

//---------------------------------------------------------------------
//	画面: イージングの曲線 (ベジェ曲線・Elastic・Bounce をグラフで編集する窓。「止める」は形を見るだけ)
//---------------------------------------------------------------------
// 形をグラフで編集できる動き方か
bool has_curve_shape(Ease e) { return e == Ease::Bezier || e == Ease::Elastic || e == Ease::Bounce; }
// 曲線の窓に出せる動き方か (「止める」は段の形を見るだけで、編集はできない。M2-57)
bool has_curve_window(Ease e) { return has_curve_shape(e) || e == Ease::Hold; }

const char* curve_window_name(Ease e) { return e == Ease::Hold ? "曲線を表示" : "曲線を編集"; }
const char* curve_window_help(Ease e) {
    if (e == Ease::Hold) return "段の形を見ます (形は決まっているので編集できません)";
    return has_curve_shape(e) ? "点をドラッグして形を変える窓を開きます" : "形の決まったイージングです (ベジェ曲線・Elastic・Bounce は形を変えられます)";
}

// 曲線の窓を開くボタン (窓に出せない動き方なら何も出さない)。押したら true
bool curve_window_button(Ease e) { return has_curve_window(e) && ui::small_button(curve_window_name(e), curve_window_help(e)); }

namespace {

// 窓で編集している動き方: 選んだキー、または文字アニメ (登場・退場)
EaseCurve* curve_target() {
    if (!g.curve_anim.empty()) {
        for (TextAnimator& a : g.eval.text_animators) {
            if (a.id == g.curve_anim && a.kind == TextAnimKind::Entrance) return &a.curve;
        }
        return nullptr;
    }
    Track* tr = find_track(g.scene, g.key_target);
    if (!tr || g.key_index < 0 || g.key_index >= static_cast<int>(tr->keys.size())) return nullptr;
    return &tr->keys[static_cast<std::size_t>(g.key_index)];
}

}  // namespace

// 窓をキーに向けて開く / 文字アニメに向けて開く
void open_curve_for_key() {
    g.curve_anim.clear();
    g.curve_open = true;
}
void open_curve_for_anim(const std::string& id) {
    g.curve_anim = id;
    g.curve_open = true;
}

namespace {

// 曲線の点の番号。ベジェ曲線: 0 = 始点から出るハンドル、1 = 終点に入るハンドル、
// 2 + 3i = 中継点 i、3 + 3i = その入るハンドル、4 + 3i = その出るハンドル。
// Elastic: 0 = 山の時刻と揺れの減り方のつまみ、1・2 = 山の高さの線の左右の端。Bounce: 0 = 1 回目の谷。
// 位置は反転する前の形で返す (画面に描くときに反転する)
ImVec2 curve_point_pos(const EaseCurve& k, int id) {
    if (k.ease == Ease::Elastic) {
        if (id == 0) return ImVec2(k.elastic.peak, k.elastic.decay);
        return ImVec2(id == 1 ? 0.0f : 1.0f, 1.0f + k.elastic.amplitude);
    }
    if (k.ease == Ease::Bounce) return ImVec2(k.bounce.x, k.bounce.y);
    if (id == 0) return ImVec2(k.bezier[0], k.bezier[1]);
    if (id == 1) return ImVec2(k.bezier[2], k.bezier[3]);
    const CurvePoint& p = k.curve[static_cast<std::size_t>((id - 2) / 3)];
    switch ((id - 2) % 3) {
        case 0: return ImVec2(p.x, p.y);
        case 1: return ImVec2(p.in_x, p.in_y);
        default: return ImVec2(p.out_x, p.out_y);
    }
}
int curve_point_count(const EaseCurve& k) {
    if (k.ease == Ease::Hold) return 0;
    if (k.ease == Ease::Elastic) return 3;
    if (k.ease == Ease::Bounce) return 1;
    return 2 + static_cast<int>(k.curve.size()) * 3;
}

// 点の左右の端 (中継点・ハンドルが時間を戻さないように x を収める範囲)
void curve_neighbors(const EaseCurve& k, std::size_t i, float& lo, float& hi) {
    lo = i == 0 ? 0.0f : k.curve[i - 1].x;
    hi = i + 1 < k.curve.size() ? k.curve[i + 1].x : 1.0f;
}

// ハンドルを連動させる: moved を動かしたら、反対側を一直線に (長さはそのまま)
void mirror_handle(CurvePoint& p, bool moved_out) {
    if (p.split) return;
    const float mx = moved_out ? p.out_x - p.x : p.in_x - p.x;
    const float my = moved_out ? p.out_y - p.y : p.in_y - p.y;
    const float ml = std::sqrt(mx * mx + my * my);
    float& ox = moved_out ? p.in_x : p.out_x;
    float& oy = moved_out ? p.in_y : p.out_y;
    const float ol = std::sqrt((ox - p.x) * (ox - p.x) + (oy - p.y) * (oy - p.y));
    if (ml < 1e-6f) return;
    ox = p.x - mx / ml * ol;
    oy = p.y - my / ml * ol;
}

// (x, y) は反転する前の形の位置
void set_curve_point(EaseCurve& k, int id, float x, float y) {
    if (k.ease == Ease::Elastic) {
        if (id == 0) {
            k.elastic.peak = std::clamp(x, kElasticPeakMin, kElasticPeakMax);
            k.elastic.decay = std::clamp(y, 0.0f, 1.0f);
        } else {
            k.elastic.amplitude = std::clamp(y - 1.0f, 0.0f, kElasticAmplitudeMax);
        }
        return;
    }
    if (k.ease == Ease::Bounce) {
        k.bounce.x = std::clamp(x, 0.05f, 0.98f);
        k.bounce.y = std::clamp(y, 0.02f, 0.99f);
        return;
    }
    y = std::clamp(y, -1.0f, 2.0f);
    if (id == 0 || id == 1) {
        k.bezier[id == 0 ? 0 : 2] = std::clamp(x, 0.0f, 1.0f);
        k.bezier[id == 0 ? 1 : 3] = y;
        return;
    }
    const std::size_t i = static_cast<std::size_t>((id - 2) / 3);
    CurvePoint& p = k.curve[i];
    float lo = 0.0f, hi = 1.0f;
    curve_neighbors(k, i, lo, hi);
    switch ((id - 2) % 3) {
        case 0: {
            // 中継点: ハンドルも一緒に動かす
            const float nx = std::clamp(x, lo + 0.001f, hi - 0.001f);
            const float dx = nx - p.x, dy = y - p.y;
            p.x = nx;
            p.y = y;
            p.in_x += dx;
            p.in_y += dy;
            p.out_x += dx;
            p.out_y += dy;
            break;
        }
        case 1:
            p.in_x = std::clamp(x, lo, p.x);
            p.in_y = y;
            mirror_handle(p, false);
            break;
        default:
            p.out_x = std::clamp(x, p.x, hi);
            p.out_y = y;
            mirror_handle(p, true);
            break;
    }
}

// x の所に中継点を足す (曲線の上に、そこの傾きに沿ったハンドルで)。x は反転する前の形の位置
void add_curve_point(EaseCurve& k, float x) {
    x = std::clamp(x, 0.02f, 0.98f);
    EaseCurve plain = k;
    plain.reverse = false;
    const float y = apply_ease_curve(plain, x);
    const float d = 0.01f;
    const float slope =
        (apply_ease_curve(plain, std::min(x + d, 1.0f)) - apply_ease_curve(plain, std::max(x - d, 0.0f))) / (2.0f * d);
    float lo = 0.0f, hi = 1.0f;
    for (const CurvePoint& p : k.curve) {
        if (p.x < x) lo = p.x;
        else if (p.x > x) {
            hi = p.x;
            break;
        }
    }
    const float h = std::min({0.1f, (x - lo) * 0.5f, (hi - x) * 0.5f});
    CurvePoint p{x, y, x - h, y - slope * h, x + h, y + slope * h, false};
    k.curve.push_back(p);
    std::stable_sort(k.curve.begin(), k.curve.end(), [](const CurvePoint& a, const CurvePoint& b) { return a.x < b.x; });
}

// 曲線を変えたことを知らせる: キーはシーンを直接、文字アニメは画面の値 (g.eval) を変えている
void curve_changed(bool commit) {
    g.view_dirty = true;
    if (!g.curve_anim.empty()) {
        g.edited = true;
        g.request_shapes = true;
    }
    if (commit) g.pending_commit = true;
}

}  // namespace

void draw_curve_editor() {
    g.curve_hovered = false;
    if (!g.curve_open) return;
    EaseCurve* target = curve_target();
    if (!target || !has_curve_window(target->ease)) {
        g.curve_open = false;
        g.curve_drag = -1;
        return;
    }
    EaseCurve& k = *target;
    // 操作の説明はヘルプマーク (?) にまとめる (12/21 ゆむさん)
    const char* about =
        k.ease == Ease::Bezier ? "・点をドラッグ: 形を変える\n・ダブルクリック: 中継点を追加\n・中継点を右クリック: ハンドル分離・削除\n"
                                 "・Ctrl + ホイール: 拡大縮小\n・中ドラッグ: 移動\n・Shift: 縦か横だけ\n・Alt: グリッドに合わせる"
        : k.ease == Ease::Hold ? "・形は決まっているので編集できない\n・Ctrl + ホイール: 拡大縮小\n・中ドラッグ: 移動"
        : k.ease == Ease::Elastic
            ? "・つまみの左右: 揺れの速さ\n・つまみの上下: 揺れの減り方 (下ほど長く揺れる)\n・横線: 最初の山の高さ\n"
              "・Ctrl + ホイール: 拡大縮小\n・中ドラッグ: 移動\n・Shift: 縦か横だけ\n・Alt: グリッドに合わせる"
            : "・1 回目の谷をドラッグ: 左へ寄せるほど跳ねる回数が増え、下げるほど高く跳ねる\n"
              "・Ctrl + ホイール: 拡大縮小\n・中ドラッグ: 移動\n・Shift: 縦か横だけ\n・Alt: グリッドに合わせる";
    std::string editing = g.curve_anim.empty() ? cached_label(g.key_target) + " のキー" : std::string();
    for (std::size_t i = 0; i < g.eval.text_animators.size() && editing.empty(); ++i) {
        if (g.eval.text_animators[i].id == g.curve_anim) editing = text_anim_full_name(g.eval, i);
    }
    ui::WindowFrame frame{ui::Icon::Curve, "イージングの曲線", editing.c_str(), about, ui::kCurveWindowWidth, ui::kCurveWindowHeight};
    frame.min_width = ui::kCurveWindowMinWidth;
    frame.min_height = ui::kCurveWindowMinHeight;
    if (!ui::begin_window(frame, &g.curve_open)) {
        ui::end_window();
        return;
    }
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) g.place_now = place::kNone;
    bool changed = false;
    // 1 行目: 種類と、右端に反転
    static constexpr Ease kKinds[] = {Ease::Bezier, Ease::Elastic, Ease::Bounce, Ease::Hold};
    ui::SegmentItem names[std::size(kKinds)];
    int kind = -1;
    for (std::size_t i = 0; i < std::size(kKinds); ++i) {
        names[i].name = ease_label(kKinds[i]);
        if (kKinds[i] == k.ease) kind = static_cast<int>(i);
    }
    const float reverse_w = ui::check_width("反転"), wide = ui::px(ui::space::l);
    if (ui::segmented("##ease", &kind, names, static_cast<int>(std::size(kKinds)), std::max(ImGui::GetContentRegionAvail().x - reverse_w - wide, ui::px(ui::kMinArea)), true) &&
        kKinds[kind] != k.ease) {
        k.ease = kKinds[kind];
        g.curve_drag = -1;
        changed = true;
    }
    ImGui::SameLine(0.0f, wide);
    const bool hold = k.ease == Ease::Hold;
    ui::begin_disabled(hold);
    if (ui::check_inline("反転", &k.reverse,
                         hold ? "「止める」は形が決まっているので反転できません"
                              : "グラフを 180 度回した形にする (最後に行き過ぎる・跳ねる形 ⇄ 最初に行き過ぎる・跳ねる形)")) {
        changed = true;
    }
    ui::end_disabled();
    // 2 行目: 形への操作と、右端に全体を表示 (拡大していない間も、場所は変えない)
    const float fit_x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - std::floor(ui::px(ui::kFrameHeight));
    if (k.ease == Ease::Bezier) {
        if (ui::button("中継点を追加", "いちばん広い区間の真ん中に点を追加します")) {
            // いちばん広い区間の真ん中に
            float best_lo = 0.0f, best_w = -1.0f, prev = 0.0f;
            for (std::size_t i = 0; i <= k.curve.size(); ++i) {
                const float next = i < k.curve.size() ? k.curve[i].x : 1.0f;
                if (next - prev > best_w) {
                    best_w = next - prev;
                    best_lo = prev;
                }
                prev = next;
            }
            add_curve_point(k, best_lo + best_w * 0.5f);
            changed = true;
        }
        ImGui::SameLine();
        if (ui::button("直線")) {
            k.curve.clear();
            k.bezier = {1.0f / 3.0f, 1.0f / 3.0f, 2.0f / 3.0f, 2.0f / 3.0f};
            changed = true;
        }
        ImGui::SameLine();
        if (ui::button("なめらか", "ゆっくり始まり、ゆっくり止まる形にします")) {
            k.curve.clear();
            k.bezier = {0.25f, 0.1f, 0.25f, 1.0f};
            changed = true;
        }
    } else if (k.ease == Ease::Elastic) {
        if (ui::button("リセット")) {
            k.elastic = ElasticShape{};
            changed = true;
        }
    } else if (k.ease == Ease::Bounce) {
        if (ui::button("リセット")) {
            k.bounce = BounceShape{};
            changed = true;
        }
    } else {
        ui::note_inline("形は決まっています (編集できません)");
    }
    ImGui::SameLine();
    ImGui::SetCursorPosX(fit_x);
    ui::begin_disabled(!g.curve_zoomed);
    if (ui::icon_button("##fit", ui::Icon::Fit, "全体を表示", nullptr, ui::ButtonLook::Plain, g.curve_zoomed ? nullptr : "全体が見えています", ui::kFrameHeight)) {
        g.curve_zoomed = false;
    }
    ui::end_disabled();

    // 反転したときは点も 180 度回して描く
    const auto flip = [&](ImVec2 p) { return k.reverse ? ImVec2(1.0f - p.x, 1.0f - p.y) : p; };
    // 表示範囲: 拡大していなければ、曲線とつまみが入るように縦を決める (ドラッグ中は動かさない)
    if (!g.curve_zoomed && g.curve_drag < 0) {
        float lo = -0.25f, hi = 1.25f;
        for (int i = 0; i <= 200; ++i) {
            const float v = apply_ease_curve(k, static_cast<float>(i) / 200.0f);
            lo = std::min(lo, v - 0.1f);
            hi = std::max(hi, v + 0.1f);
        }
        for (int id = 0; id < curve_point_count(k); ++id) {
            const ImVec2 p = flip(curve_point_pos(k, id));
            lo = std::min(lo, p.y - 0.1f);
            hi = std::max(hi, p.y + 0.1f);
        }
        if (k.ease == Ease::Elastic) {  // 山の高さを上げられるように少し余裕を持たせる
            if (k.reverse) lo = std::min(lo, -k.elastic.amplitude - 0.35f);
            else hi = std::max(hi, 1.0f + k.elastic.amplitude + 0.35f);
        }
        g.curve_x0 = 0.0f;
        g.curve_x1 = 1.0f;
        g.curve_y0 = std::max(lo, -3.0f);
        g.curve_y1 = std::min(hi, 4.0f);
    }

    // グラフ: 横 = 時間、縦 = 進み具合
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 size(std::max(avail.x, ui::px(ui::kMinArea)), std::max(avail.y, ui::px(ui::kMinArea)));
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##curve", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    g.curve_hovered = hovered || ImGui::IsItemActive();
    const float pad_l = ui::px(ui::kCurvePadLeft), pad = ui::px(ui::kCurvePad);
    const float gw = size.x - pad_l - pad, gh = size.y - pad * 2.0f;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // Ctrl+ホイール: カーソルの所を中心に拡大縮小。中ドラッグ: 移動
    {
        const ImGuiIO& io = ImGui::GetIO();
        const float sx = (g.curve_x1 - g.curve_x0) / gw, sy = (g.curve_y1 - g.curve_y0) / gh;
        if (hovered && io.KeyCtrl && io.MouseWheel != 0.0f) {
            const float mx = g.curve_x0 + (mouse.x - o.x - pad_l) * sx;
            const float my = g.curve_y1 - (mouse.y - o.y - pad) * sy;
            const float f = std::pow(0.8f, io.MouseWheel);
            const float w = std::clamp((g.curve_x1 - g.curve_x0) * f, 0.002f, 4.0f);
            const float h = std::clamp((g.curve_y1 - g.curve_y0) * f, 0.002f, 8.0f);
            const float rx = (mx - g.curve_x0) / (g.curve_x1 - g.curve_x0), ry = (my - g.curve_y0) / (g.curve_y1 - g.curve_y0);
            g.curve_x0 = mx - rx * w;
            g.curve_x1 = g.curve_x0 + w;
            g.curve_y0 = my - ry * h;
            g.curve_y1 = g.curve_y0 + h;
            g.curve_zoomed = true;
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f)) {
            g.curve_x0 -= io.MouseDelta.x * sx;
            g.curve_x1 -= io.MouseDelta.x * sx;
            g.curve_y0 += io.MouseDelta.y * sy;
            g.curve_y1 += io.MouseDelta.y * sy;
            g.curve_zoomed = true;
        }
    }
    const float x0 = g.curve_x0, x1 = g.curve_x1, y_min = g.curve_y0, y_max = g.curve_y1;
    const auto to_screen = [&](ImVec2 p) {
        return ImVec2(o.x + pad_l + (p.x - x0) / (x1 - x0) * gw, o.y + pad + (y_max - p.y) / (y_max - y_min) * gh);
    };
    const auto from_screen = [&](ImVec2 q) {
        return ImVec2(x0 + (q.x - o.x - pad_l) / gw * (x1 - x0), y_max - (q.y - o.y - pad) / gh * (y_max - y_min));
    };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(o, ImVec2(o.x + size.x, o.y + size.y), ui::color::bg);
    dl->PushClipRect(ImVec2(o.x + pad_l, o.y + pad), ImVec2(o.x + pad_l + gw, o.y + pad + gh), true);
    // グリッド: 見えている幅に合わせて間隔を細かくする (0.25 → 0.1 → 0.05 → …)。さらに 1/5 の細い線
    const auto grid_step = [](float range) {
        static const float kSteps[] = {0.25f, 0.1f, 0.05f, 0.025f, 0.01f, 0.005f, 0.0025f, 0.001f, 0.0005f};
        for (const float st : kSteps) {
            if (range / st >= 4.0f) return st;
        }
        return 0.0002f;
    };
    const float step_x = grid_step(x1 - x0), step_y = grid_step(y_max - y_min);
    const float fine_x = step_x / 5.0f, fine_y = step_y / 5.0f;
    const float fine_min = ui::px(ui::kCurveFineGrid);
    const bool show_fine_x = fine_x / (x1 - x0) * gw >= fine_min, show_fine_y = fine_y / (y_max - y_min) * gh >= fine_min;
    const auto grid_lines = [&](float lo, float hi, float st, bool vertical, ImU32 col, bool labels) {
        for (float v = std::ceil(lo / st) * st; v <= hi; v += st) {
            const bool edge = std::abs(v) < st * 1e-3f || std::abs(v - 1.0f) < st * 1e-3f;
            const ImU32 c = labels && edge ? ui::color::text_weak : col;
            if (vertical) dl->AddLine(to_screen(ImVec2(v, y_min)), to_screen(ImVec2(v, y_max)), c);
            else dl->AddLine(to_screen(ImVec2(x0, v)), to_screen(ImVec2(x1, v)), c);
        }
    };
    if (show_fine_x) grid_lines(x0, x1, fine_x, true, ui::color::graph_line_fine, false);
    if (show_fine_y) grid_lines(y_min, y_max, fine_y, false, ui::color::graph_line_fine, false);
    grid_lines(x0, x1, step_x, true, ui::color::graph_line, true);
    grid_lines(y_min, y_max, step_y, false, ui::color::graph_line, true);
    dl->PopClipRect();
    // 縦の目盛りの数字
    for (float v = std::ceil(y_min / step_y) * step_y; v <= y_max; v += step_y) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%g", std::abs(v) < step_y * 1e-3f ? 0.0 : static_cast<double>(v));
        const ImVec2 q = to_screen(ImVec2(x0, v));
        dl->AddText(ImVec2(o.x + ui::px(ui::space::xs), q.y - ImGui::GetFontSize() * 0.5f), ui::color::text_weak, buf);
    }
    // Alt で合わせるグリッド (見えている細かい方)
    const float snap_x = show_fine_x ? fine_x : step_x, snap_y = show_fine_y ? fine_y : step_y;
    dl->PushClipRect(ImVec2(o.x + pad_l - ui::px(ui::kCurveClipMargin), o.y), ImVec2(o.x + size.x, o.y + size.y), true);
    // 曲線 (実際の計算で描く。Elastic・Bounce は細かく折れるので点を多めに)
    const std::vector<ImVec2> graph = ease_graph(k, k.ease == Ease::Bezier ? 240 : 800);
    ImVec2 prev = to_screen(ImVec2(0.0f, 0.0f));
    for (std::size_t i = 1; i < graph.size(); ++i) {
        const ImVec2 q = to_screen(graph[i]);
        dl->AddLine(prev, q, ui::color::accent, ui::px(ui::kLineBold));
        prev = q;
    }
    // ハンドルの線
    const ImU32 handle_col = ui::color::text_weak;
    const auto line = [&](ImVec2 a, ImVec2 b) { dl->AddLine(to_screen(flip(a)), to_screen(flip(b)), handle_col); };
    if (k.ease == Ease::Bezier) {
        line(ImVec2(0.0f, 0.0f), curve_point_pos(k, 0));
        line(ImVec2(1.0f, 1.0f), curve_point_pos(k, 1));
        for (const CurvePoint& p : k.curve) {
            line(ImVec2(p.in_x, p.in_y), ImVec2(p.x, p.y));
            line(ImVec2(p.x, p.y), ImVec2(p.out_x, p.out_y));
        }
    } else if (k.ease == Ease::Elastic) {
        line(ImVec2(k.elastic.peak, 1.0f), curve_point_pos(k, 0));
        line(curve_point_pos(k, 1), curve_point_pos(k, 2));
    }
    // 点
    const int count = curve_point_count(k);
    int hit = -1;
    float hit_d = ui::px(ui::kCurveHit);
    for (int id = 0; id < count; ++id) {
        const ImVec2 q = to_screen(flip(curve_point_pos(k, id)));
        const float d = std::sqrt((q.x - mouse.x) * (q.x - mouse.x) + (q.y - mouse.y) * (q.y - mouse.y));
        if (d < hit_d) {
            hit_d = d;
            hit = id;
        }
    }
    if (hit < 0 && k.ease == Ease::Elastic) {
        // 山の高さの線は、端でなくても線の上ならつかめる
        const float ly = to_screen(flip(curve_point_pos(k, 1))).y;
        if (std::abs(mouse.y - ly) < ui::px(ui::kCurveLineHit) && mouse.x >= o.x + pad_l && mouse.x <= o.x + pad_l + gw) hit = 1;
    }
    for (int id = 0; id < count; ++id) {
        const ImVec2 q = to_screen(flip(curve_point_pos(k, id)));
        const bool hot = id == hit || id == g.curve_drag || (k.ease == Ease::Elastic && id >= 1 && (hit >= 1 || g.curve_drag >= 1));
        const bool anchor = k.ease != Ease::Bezier || (id >= 2 && (id - 2) % 3 == 0);
        if (anchor) {
            const float r = ui::px(ui::kCurveAnchor);
            dl->AddRectFilled(ImVec2(q.x - r, q.y - r), ImVec2(q.x + r, q.y + r),
                              hot ? ui::color::text : ui::color::accent);
        } else {
            dl->AddCircleFilled(q, ui::px(ui::kCurveHandle), hot ? ui::color::text : handle_col);
        }
    }
    dl->AddCircleFilled(to_screen(ImVec2(0.0f, 0.0f)), ui::px(ui::kCurveEnd), ui::color::text);
    dl->AddCircleFilled(to_screen(ImVec2(1.0f, 1.0f)), ui::px(ui::kCurveEnd), ui::color::text);
    dl->PopClipRect();

    // 操作
    if (ImGui::IsItemActivated() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        g.curve_drag = hit;
        if (hit >= 0) g.curve_drag_from = flip(curve_point_pos(k, hit));
    }
    if (g.curve_drag >= 0 && g.curve_drag < count && ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        // 画面 (反転した後) の位置で決める: Alt でグリッドに合わせ、Shift で縦か横だけに動かす
        ImVec2 q = from_screen(mouse);
        const ImGuiIO& io = ImGui::GetIO();
        if (io.KeyAlt) {
            q.x = std::round(q.x / snap_x) * snap_x;
            q.y = std::round(q.y / snap_y) * snap_y;
        }
        if (io.KeyShift) {
            const ImVec2 a = to_screen(g.curve_drag_from), b = to_screen(q);
            if (std::abs(b.x - a.x) >= std::abs(b.y - a.y)) q.y = g.curve_drag_from.y;
            else q.x = g.curve_drag_from.x;
        }
        const ImVec2 p = flip(q);
        set_curve_point(k, g.curve_drag, p.x, p.y);
        curve_changed(false);
    }
    if (ImGui::IsItemDeactivated() && g.curve_drag >= 0) {
        g.curve_drag = -1;
        curve_changed(true);
    }
    if (k.ease == Ease::Bezier && hovered && hit < 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        g.curve_drag = -1;
        add_curve_point(k, flip(from_screen(mouse)).x);
        changed = true;
    }
    static int menu_point = -1;
    if (k.ease == Ease::Bezier && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hit >= 2) {
        menu_point = (hit - 2) / 3;
        ui::open_menu("##curvemenu");
    }
    if (ui::begin_menu("##curvemenu")) {
        if (k.ease == Ease::Bezier && menu_point >= 0 && menu_point < static_cast<int>(k.curve.size())) {
            CurvePoint& p = k.curve[static_cast<std::size_t>(menu_point)];
            if (ui::menu_item(p.split ? "ハンドルを連動" : "ハンドルを分離")) {
                p.split = !p.split;
                if (!p.split) mirror_handle(p, true);
                changed = true;
            }
            if (ui::menu_item("中継点を削除")) {
                k.curve.erase(k.curve.begin() + menu_point);
                changed = true;
            }
        }
        ui::end_menu();
    }
    if (changed) curve_changed(true);
    ui::end_window();
}

}  // namespace scene3d::plugin::editor
