// 右の設定: 視点とカメラ (場所・レンズ・ピント・ぼけ)、本体のカメラ制御 (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "scene3d/light.hpp"

namespace scene3d::plugin::editor {

namespace {

// 本体のカメラ制御との連携の状態
void draw_host_camera_section() {
    if (!g.has_host_time) {
        ui::note("本体がまだこのオブジェクトを描いていません");
        return;
    }
    const ObjectTime& h = g.host_time;
    const bool target = h.camera_mode != static_cast<int>(CAMERA_MODE::OFF);
    if (h.host_camera.valid) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "%s (画角 %.1f°・傾き %.1f°)",
                      h.host_space ? "3D配置: 本体の 3D 空間に置いています" : "本体のカメラで描いています",
                      static_cast<double>(h.host_camera.fov), std::abs(h.host_camera.roll) < 0.05f ? 0.0 : static_cast<double>(h.host_camera.roll));
        ui::note(buf);
    } else if (h.placement == HostPlacement::Off) {
        ui::note("ダイアログの「3D配置」がオフです");
    } else if (h.placement == HostPlacement::On || h.controlled) {
        ui::warn("3D配置で描けませんでした (理由は本体のログ)");
    } else if (target) {
        ui::note("本体にカメラ制御を置くと、本体の 3D 空間に置きます");
    } else {
        ui::note("カメラ制御の対象でないため、シーンのカメラで描いています");
    }
    ui::begin_disabled(!h.host_camera.valid);
    if (option("本体のカメラで見る",
               h.host_camera.valid ? "視点を本体のカーソルの時間のカメラにします。その間はマウスでカメラを動かせません。オフの間は描画カメラで見ます"
                                   : "本体のカメラ制御と連携していないため使えません",
               &g.view_host_camera)) {
        g.view_dirty = true;
    }
    ui::end_disabled();
    if (!target && h.placement != HostPlacement::Off && (h.host_space || !h.host_camera.valid)) {
        if (h.host_space) ui::warn("カメラ制御の対象でないため、本体のカメラでは動きません");
        if (ui::button("カメラ制御の対象にする")) later([] { set_camera_target(true); });
    } else if (!h.host_space && h.host_camera.valid && h.camera_mode == static_cast<int>(CAMERA_MODE::ON)) {
        ui::warn("このオブジェクトがカメラ制御の対象なので、2 回写されます");
        if (ui::button("カメラ制御から除外")) later([] { set_camera_target(false); });
    }
}

// エディットカメラの値 (シーンの外。描き直すだけで、確定・元に戻すの履歴には積まない)
bool edit_cam_num(const char* label, const char* help, float* v, const ui::Num& n, float reset) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    const ui::Edit e = ui::drag_number("##v", v, n, reset);
    ImGui::PopID();
    if (e.changed) g.view_dirty = true;
    return e.changed;
}
bool edit_cam_vec3(const char* label, const char* help, Vec3* v, const ui::Num& n, Vec3 reset) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    float a[3] = {v->x, v->y, v->z};
    const float r[3] = {reset.x, reset.y, reset.z};
    const ui::Edit e = ui::drag_vec3("##v", a, n, r);
    if (e.changed) {
        *v = {a[0], a[1], a[2]};
        g.view_dirty = true;
    }
    ImGui::PopID();
    return e.changed;
}

const char* fov_help() {
    return g.lens_keep_size
               ? "縦に写る範囲の角度。大きくすると広角 (遠近が強い)。注視点の大きさは保ちます (カメラ位置が前後に動きます)"
               : "縦に写る範囲の角度。大きくすると広角。カメラ位置はそのままなので、絵が小さくなります";
}

// 描画カメラを id のカメラにする (シーンの値。元に戻すの履歴に積む)
void set_render_camera(const std::string& id) {
    if (g.eval.active_camera == id) return;
    g.eval.active_camera = id;
    track(true);
}

}  // namespace

// 一覧の「視点」: 視点のカメラ (エディットカメラ・描画カメラ)、本体のカメラ制御、マウスの操作 (M2-1)
void draw_camera_inspector() {
    static const Camera kDef;
    const bool render_view = viewing_render_camera();
    const bool linked = host_camera_linked();
    ui::note(showing_host_camera() ? "視点: 本体のカメラ (「本体のカメラ制御」で切り替えます)"
             : linked              ? "視点: 描画カメラ (本体には本体のカメラで出ます)"
             : render_view         ? "視点: 描画カメラ (視点の右クリックのメニューで切り替えます)"
                                   : "視点: エディットカメラ (視点の右クリックのメニューで切り替えます)");
    if (ui::section("エディットカメラ")) {
        ui::note(linked ? kEditCameraLinked
                        : "作業用の視点です。シーンには保存せず、本体にも出ません (本体には描画カメラで出ます)");
        ui::begin_disabled(linked);
        Camera& c = g.edit_cam;
        edit_cam_vec3("位置", "エディットカメラの場所", &c.position, {1.0f, 0.0f, 0.0f, "%.1f"}, kDef.position);
        edit_cam_vec3("注視点", "エディットカメラが見ている点。カメラはいつもここを向きます", &c.target,
                      {1.0f, 0.0f, 0.0f, "%.1f"}, kDef.target);
        const float fov_before = c.fov;
        if (edit_cam_num("画角", fov_help(), &c.fov, ui::Num{0.1f, 1.0f, 170.0f, "%.1f", "°"}.use(0.0f, 120.0f), kDef.fov) && g.lens_keep_size) {
            c.position = dolly_zoom_eye(c.position, c.target, fov_before, c.fov);
        }
        edit_cam_num("傾き", "視線のまわりに回します。正で絵が時計回りに回ります", &c.roll, {0.1f, -180.0f, 180.0f, "%.1f", "°"},
                     kDef.roll);
        if (ui::button("正面へ", "位置・注視点・画角・傾きを初めの値に戻します")) {
            c.position = kDef.position;
            c.target = kDef.target;
            c.fov = kDef.fov;
            c.roll = kDef.roll;
            g.view_dirty = true;
        }
        if (ui::button("描画カメラに合わせる", "エディットカメラを描画カメラと同じ場所・向き・画角にします")) reset_edit_camera();
        ui::end_disabled();
        if (ui::button("カメラを追加", kCameraAddHelp)) add_camera_later();
    }
    if (ui::section("描画カメラ")) {
        // 一覧のカメラから選ぶ (本体に出すカメラ)
        std::vector<const Object*> cams;
        for (const Object& o : g.eval.objects) {
            if (o.type == ObjectType::Camera) cams.push_back(&o);
        }
        if (cams.empty()) {
            ui::note("カメラがありません (本体には正面の既定のカメラで出ます)");
            if (ui::button("カメラを追加##render", kCameraAddHelp)) add_camera_later();
        } else {
            const Object* active = active_camera_object(g.eval);
            std::vector<const char*> names;
            int cur = 0;
            for (std::size_t i = 0; i < cams.size(); ++i) {
                names.push_back(cams[i]->name.c_str());
                if (cams[i] == active) cur = static_cast<int>(i);
            }
            ui::prop_row("カメラ", "本体に出すカメラ (一覧のカメラ)。カメラの設定で「描画カメラにする」を押しても変えられます");
            if (ui::combo("##render_camera", &cur, names.data(), static_cast<int>(names.size())).changed) {
                set_render_camera(cams[static_cast<std::size_t>(cur)]->id);
            }
            if (ui::button("カメラの設定", "一覧で描画カメラを選びます (位置・画角・被写界深度など)")) {
                const std::string id = cams[static_cast<std::size_t>(cur)]->id;
                later([id] { select_object(id); });
            }
        }
    }
    if (ui::section("本体のカメラ制御", false)) draw_host_camera_section();
    if (ui::section("詳細", false)) {
        option("大きさを保つ", "画角を変えても、注視点の大きさを保ちます (カメラ位置が前後に動きます。レンズのような動き)",
               &g.lens_keep_size);
        static const char* const kWheelNames[] = {"カメラ位置", "レンズ (画角)"};
        int wheel = g.wheel_lens ? 1 : 0;
        ui::prop_row("ホイール", "視点の上でホイールを回したときの動き。Ctrl を押しながら回すと、もう一方になります");
        if (ui::combo("##wheel", &wheel, kWheelNames, 2).changed) g.wheel_lens = wheel == 1;
        ui::note("視点の上で: 右ドラッグ = 回り込み / 中ドラッグか Shift + 右ドラッグ = 平行移動 / ホイール = 上で選んだ動き (Ctrl で逆)");
    }
}

// カメラのオブジェクト (M2-1): 位置・向き (拡大率は使わない)。
// 「注視点を向ける」がオンなら注視点を向き、オフなら回転で向く (M2-1c。ライトと同じ形)
void draw_camera_place_section(Object& o) {
    static const Camera kDef;
    const std::string& id = o.id;
    vec3_key("位置", "カメラの場所 (親の座標。親が無ければ X 右・Y 下・Z 奥)", &o.transform.position,
             {1.0f, 0.0f, 0.0f, "%.1f"}, kDef.position, id + ".position");
    const bool aiming = o.camera.aim;
    ui::begin_disabled(aiming);
    vec3_key("回転",
             aiming ? "注視点を向けている間は使いません (向きは位置と注視点で決まります)"
                    : "カメラの向き。回転 0 で奥 (+Z) を見ます (X → Y → Z の順に回す角度。視線まわりは傾きで回します)",
             &o.transform.rotation, {0.5f, 0.0f, 0.0f, "%.1f", "°"}, Vec3{0.0f, 0.0f, 0.0f}, id + ".rotation");
    ui::end_disabled();
    if (check("注視点を向ける",
              "オンにすると、位置や注視点をキーで動かしても、いつも注視点を向きます。オフにすると回転で向きます "
              "(切り替えた時は今の向きのまま)",
              &o.camera.aim)) {
        // 切り替えた時は今の向きのまま (今の時間の値で、回転か注視点を合わせる)
        const Object* e = find_object(g.eval, o.id);
        const Object& now = e ? *e : o;
        const Vec3 pos = now.transform.position;
        if (o.camera.aim) {
            Object off = now;
            off.camera.aim = false;
            o.camera.target = camera_look_point(off);
        } else {
            const Vec3 dir = now.camera.target - pos;
            if (text3d::length(dir) > 1e-3f) o.transform.rotation = rotation_toward(dir);
        }
    }
    ui::begin_disabled(!aiming);
    vec3_key("注視点",
             aiming ? "カメラが見ている点 (位置と同じ座標)。キーで動かすとカメラも向きを変えます"
                    : "「注視点を向ける」がオンのときに使います (オフの間も、ピントの距離が 0 のときの距離に使います)",
             &o.camera.target, {1.0f, 0.0f, 0.0f, "%.1f"}, kDef.target, id + ".target");
    ui::end_disabled();
    if (ui::button("正面へ", "位置・向き・画角・傾きを初めの値に戻します")) {
        o.transform.position = kDef.position;
        o.transform.rotation = Vec3{0.0f, 0.0f, 0.0f};
        o.camera.target = kDef.target;
        o.camera.fov = kDef.fov;
        o.camera.roll = kDef.roll;
        track(true);
    }
    if (ui::button("エディットカメラから", "このカメラを、今のエディットカメラの場所・向き・画角にします (被写界深度はそのまま)")) {
        Camera w = world_camera(g.eval, o);
        w.position = g.edit_cam.position;
        w.target = g.edit_cam.target;
        w.fov = g.edit_cam.fov;
        w.roll = g.edit_cam.roll;
        set_world_camera(g.eval, o, w);
        track(true);
    }
}

namespace {

// シーンの幅 / 高さ
float scene_aspect(const Scene& s) {
    return static_cast<float>(std::max(s.settings.width, 1)) / static_cast<float>(std::max(s.settings.height, 1));
}

}  // namespace

// カメラのオブジェクト: 画角・傾きと、描画カメラの指定
void draw_camera_lens_section(Object& o) {
    static const Camera kDef;
    const std::string& id = o.id;
    CameraProps& c = o.camera;
    const float fov_before = c.fov;
    bool lens = num_key("画角", fov_help(), &c.fov, ui::Num{0.1f, 1.0f, 170.0f, "%.1f", "°"}.use(0.0f, 120.0f), kDef.fov, id + ".fov");
    const float aspect = scene_aspect(g.eval);
    float mm = focal_length_mm(c.fov, aspect);
    if (num_key("焦点距離", "画角を、35 mm 判のカメラのレンズの長さで表した値 (キーは画角と同じもの)。長いほど望遠になり、絞りで決めるぼけも大きくなります",
                &mm, ui::Num{0.2f, 1.0f, 2000.0f, "%.1f", "mm"}.use(0.0f, 200.0f), focal_length_mm(kDef.fov, aspect), id + ".fov")) {
        c.fov = fov_from_focal_length(mm, aspect);
        lens = true;
    }
    if (lens && g.lens_keep_size) {
        // レンズ: 注視点の大きさを保って、遠近の強さだけ変える (広げると近づいて遠近が強くなる)
        o.transform.position = dolly_zoom_eye(o.transform.position, c.target, fov_before, c.fov);
    }
    num_key("傾き", "視線のまわりに回します。正で絵が時計回りに回ります", &c.roll, {0.1f, -180.0f, 180.0f, "%.1f", "°"},
            kDef.roll, id + ".roll");
    const Object* active = active_camera_object(g.eval);
    if (active && active->id == o.id) {
        ui::note("描画カメラです (本体にはこのカメラで出ます)");
    } else if (ui::button("描画カメラに指定", "本体にこのカメラで出します")) {
        set_render_camera(o.id);
    }
}

namespace {

// ピントを合わせる相手を選ぶ行: (なし・) 注視点・距離・一覧のオブジェクト (self = カメラ自身は選べない)。変えたら true
bool focus_target_row(const char* label, const char* help, const std::string& self, bool allow_none, FocusTarget* target, std::string* id) {
    const Object* now = *target == FocusTarget::Object ? find_object(g.eval, *id) : nullptr;
    const char* const shown = *target == FocusTarget::None       ? "なし"
                              : *target == FocusTarget::LookAt   ? "注視点"
                              : *target == FocusTarget::Distance ? "距離"
                              : now                              ? object_label(*now)
                                                                 : "(見つかりません)";
    bool changed = false;
    ui::prop_row(label, help);
    ImGui::PushID(label);
    if (ui::begin_combo("##v", shown)) {
        const auto plain = [&](const char* name, FocusTarget t, const char* what) {
            if (ui::menu_item(name, what, *target == t) && *target != t) {
                *target = t;
                changed = true;
            }
        };
        if (allow_none) plain("なし", FocusTarget::None, "ピントを送りません");
        plain("注視点", FocusTarget::LookAt, "カメラが見ている点");
        plain("距離", FocusTarget::Distance, "カメラからの奥行きを数値で決めます");
        ui::menu_separator();
        for (const TreeRow& row : tree_rows(g.eval)) {  // 開いたときだけ作る
            const Object& o = g.eval.objects[row.index];
            if (o.id == self) continue;
            std::string name;
            for (int i = 0; i < row.depth; ++i) name += "　";  // 一覧と同じ字下げ
            name += object_label(o);
            ImGui::PushID(o.id.c_str());
            if (ui::menu_item(name.c_str(), nullptr, now == &o) && now != &o) {
                *target = FocusTarget::Object;
                *id = o.id;
                changed = true;
            }
            ImGui::PopID();
        }
        ui::end_combo();
    }
    ImGui::PopID();
    return changed;
}

}  // namespace

// カメラのオブジェクト: 被写界深度 (どこにピントが合うか。M2-25b)
void draw_camera_focus_section(Object& o) {
    static const DofProps kDef;
    const std::string& id = o.id;
    CameraProps& c = o.camera;
    check("有効", "ピントの合う奥行きから外れた所をぼかします", &c.dof);
    if (c.dof && !viewing_render_camera()) ui::note("視点では、描画カメラで見ているときだけぼけます");
    ui::begin_disabled(!c.dof);
    Camera before = world_camera(g.eval, o);  // 送り・ずらしの前
    before.pull = 0.0f;
    before.focus_offset = 0.0f;
    if (focus_target_row("ピント対象", "ピントを合わせる相手。オブジェクトなら動いても追いかけます (ピボットの奥行き)", id, false, &c.focus_target,
                         &c.focus_object)) {
        // 数値にしたときは、今の時間のピントの所から始める
        if (c.focus_target == FocusTarget::Distance) c.focus = std::round(camera_focus_depth(g.eval, before));
        track(true);
    }
    const bool by_distance = c.focus_target == FocusTarget::Distance;
    ui::begin_disabled(!by_distance);
    num_key("ピントの距離", unless(by_distance, "ピント対象が「距離」のときに使います", "カメラからピントが合う所までの奥行き。0 なら注視点に合わせます"),
            &c.focus, {1.0f, 0.0f, 100000.0f, "%.0f", "px"}, kDef.focus, id + ".focus");
    ui::end_disabled();
    num_key("ずらし", "合わせた所から、手前 (−) か奥 (+) へずらします", &c.focus_offset, {0.5f, -100000.0f, 100000.0f, "%.0f", "px"},
            kDef.focus_offset, id + ".focus_offset");
    num_key("ピントの幅", "完全に合っている奥行きの幅。この中はぼけません", &c.focus_range, {0.5f, 0.0f, 100000.0f, "%.0f", "px"},
            kDef.focus_range, id + ".focus_range");

    if (focus_target_row("送り先", "ピント送り (フォーカスプル) で、ピントを移す相手", id, true, &c.pull_target, &c.pull_object)) track(true);
    const bool pulls = c.pull_target != FocusTarget::None, to_distance = c.pull_target == FocusTarget::Distance;
    ui::begin_disabled(!to_distance);
    num_key("送り先の距離", unless(to_distance, "送り先が「距離」のときに使います", "カメラから、ピントを移す先までの奥行き"), &c.pull_focus,
            {1.0f, 1.0f, 100000.0f, "%.0f", "px"}, kDef.pull_focus, id + ".pull_focus");
    ui::end_disabled();
    ui::begin_disabled(!pulls);
    num_key("ピント送り", unless(pulls, "「送り先」を選ぶと使えます", "0% でピント対象、100% で送り先に合います。キーで動かします"), &c.pull,
            {0.5f, 0.0f, 100.0f, "%.1f", "%"}, kDef.pull, id + ".pull");
    ui::end_disabled();
    if (c.dof) {
        // 今の時間に、ピントが合って見える範囲 (ぼけの半径が 1 px まで)
        const Camera w = world_camera(g.eval, o);
        const text3d::DofParams p =
            camera_dof_params(w, static_cast<float>(g.eval.settings.width), static_cast<float>(g.eval.settings.height), 1.0f);
        const text3d::DofSharpRange r = text3d::dof_sharp_range(w.focus_depth, p, 1.0f);
        char text[160];
        if (std::isfinite(r.to)) {
            std::snprintf(text, sizeof(text), "ピント: カメラから %.0f px。%.0f〜%.0f px がくっきり見えます", w.focus_depth, r.from, r.to);
        } else {
            std::snprintf(text, sizeof(text), "ピント: カメラから %.0f px。%.0f px より奥がくっきり見えます", w.focus_depth, r.from);
        }
        ui::note(text);
    }
    ui::end_disabled();
}

// カメラのオブジェクト: ぼけの大きさ (ピントから外れた所がどれだけ広がるか。M2-25b)
void draw_camera_blur_section(Object& o) {
    static const DofProps kDef;
    static const char* const kModes[] = {"ぼけの強さ", "絞り"};  // BlurMode の順
    const std::string& id = o.id;
    CameraProps& c = o.camera;
    if (!c.dof) ui::note("被写界深度が無効なので使いません");
    ui::begin_disabled(!c.dof);
    const auto far_radius = [&] {  // 一番奥 (無限に遠い所) のぼけの半径 (出力の px)
        const Camera w = world_camera(g.eval, o);
        return text3d::dof_empty_radius(
            w.focus_depth, camera_dof_params(w, static_cast<float>(g.eval.settings.width), static_cast<float>(g.eval.settings.height), 1.0f));
    };
    const float before = far_radius();
    if (combo_enum("決め方", "絞り = 本物のレンズと同じ決まり方 (ピントから離れるほどゆるやかに増えます)。ぼけの強さ = 半径を直接決めます",
                   &c.blur_mode, kModes, kBlurModeCount) &&
        c.blur_mode == BlurMode::Amount && c.aperture <= 0.0f) {
        c.aperture = std::round(before);  // 0 のままだとぼけが消えるので、今の一番奥のぼけから始める
    }
    const bool lens = c.blur_mode == BlurMode::Lens;
    const char* const kLensOnly = "決め方が「絞り」のときに使います";
    const char* const kAmountOnly = "決め方が「ぼけの強さ」のときに使います";
    ui::begin_disabled(!lens);
    num_key("絞り", unless(lens, kLensOnly, "レンズの F 値。小さいほど大きくぼけます。焦点距離 (「カメラ」) が長いほど、同じ F 値でも大きくぼけます"), &c.f_stop,
            ui::Num{0.02f, 0.1f, 64.0f, "F%.1f"}.use(0.0f, 22.0f), kDef.f_stop, id + ".f_stop");
    num_key("最大ぼけ半径", unless(lens, kLensOnly, "ぼけの半径の上限 (出力の px)。小さいほど軽くなります"), &c.blur_max,
            ui::Num{0.2f, 0.0f, text3d::kDofMaxBlur, "%.1f", "px"}.use(0.0f, 100.0f), kDef.blur_max, id + ".blur_max");
    ui::end_disabled();
    ui::begin_disabled(lens);
    num_key("ぼけの強さ", unless(!lens, kAmountOnly, "一番ぼけた所のぼけの半径 (出力の px)。0 ならぼかしません"), &c.aperture,
            ui::Num{0.1f, 0.0f, text3d::kDofMaxBlur, "%.1f", "px"}.use(0.0f, 100.0f), kDef.aperture, id + ".aperture");
    num_key("ぼけきるまで", unless(!lens, kAmountOnly, "ピントの幅の端から、一番ぼけるまでの奥行き。0 なら幅の外はすぐぼけます"), &c.focus_falloff,
            {1.0f, 0.0f, 100000.0f, "%.0f", "px"}, kDef.focus_falloff, id + ".focus_falloff");
    ui::end_disabled();
    num_key("手前のぼけ", "ピントより手前のぼけの大きさ (前ボケ)。100% でそのまま、0% なら手前はぼけません", &c.blur_near,
            ui::Num{0.5f, 0.0f, 400.0f, "%.0f", "%"}.use(0.0f, 200.0f), kDef.blur_near, id + ".blur_near");
    if (c.dof) {
        char text[96];
        std::snprintf(text, sizeof(text), "一番奥のぼけの半径: %.1f px", far_radius());
        ui::note(text);
    }
    ui::end_disabled();
}

// カメラのオブジェクト: ぼけの形 (広がった光の形と質感。M2-25c)
void draw_camera_bokeh_section(Object& o) {
    static const DofProps kDef;
    static const char* const kShapes[] = {"円", "多角形"};  // ApertureShape の順
    const std::string& id = o.id;
    CameraProps& c = o.camera;
    if (!c.dof) ui::note("被写界深度が無効なので使いません");
    ui::begin_disabled(!c.dof);
    combo_enum("絞り形状", "ぼけた光の形。強い光や金属の照り返しに、はっきり出ます", &c.aperture_shape, kShapes, kApertureShapeCount);
    const bool polygon = c.aperture_shape == ApertureShape::Polygon;
    const char* const kPolygonOnly = "絞り形状が「多角形」のときに使います";
    ui::begin_disabled(!polygon);
    int_num("羽根の枚数", unless(polygon, kPolygonOnly, "多角形の角の数"), &c.blades, 0.05f, kMinBlades, kMaxBlades, "枚", kDef.blades, {0, kMaxBlades});
    num_key("羽根の回転", unless(polygon, kPolygonOnly, "多角形の向き。0 で角の 1 つが真上"), &c.blade_rotation, {0.5f, 0.0f, 0.0f, "%.1f", "°"},
            kDef.blade_rotation, id + ".blade_rotation");
    num_key("羽根の丸み", unless(polygon, kPolygonOnly, "辺のふくらみ。100% で円になります"), &c.blade_round, {0.5f, 0.0f, 100.0f, "%.0f", "%"},
            kDef.blade_round, id + ".blade_round");
    ui::end_disabled();
    num_key("縦横比", "幅 ÷ 高さ。1 より小さいと縦長 (映画のアナモルフィックレンズ)、大きいと横長", &c.bokeh_aspect, ui::Num{0.005f, 0.1f, 10.0f, "%.2f", "倍"}.use(0.0f, 2.0f),
            kDef.bokeh_aspect, id + ".bokeh_aspect");
    num_key("縁の明るさ", "＋ で縁の光る輪、− で中心が明るくやわらかいぼけ", &c.bokeh_rim, {0.5f, -100.0f, 100.0f, "%.0f", "%"},
            kDef.bokeh_rim, id + ".bokeh_rim");
    ui::end_disabled();
}

}  // namespace scene3d::plugin::editor
