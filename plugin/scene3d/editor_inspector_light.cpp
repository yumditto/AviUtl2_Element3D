// 右の設定: ライティングとライト (場所・配光・影)、オブジェクトの影 (docs/code-map.md)
#include "editor_internal.hpp"

#include <cstdio>

#include "common.hpp"
#include "scene3d/light.hpp"

namespace scene3d::plugin::editor {

// ライティング: 露出と、シーンのライトのまとめ (ライトそのものは一覧のオブジェクトで設定する。S4-5)
void draw_lighting_inspector() {
    static const Effects kFx;
    if (ui::section("明るさ")) {
        num_key("露出", "全体の明るさ。1 でそのまま", &g.eval.effects.exposure, ui::Num{0.01f, 0.0f, 8.0f, "%.2f"}.use(0.0f, 2.0f),
                kFx.exposure, "effects.exposure");
    }
    if (!ui::section("ライト")) return;
    const LightRig rig = resolve_lights(g.eval);
    if (rig.fallback) {
        ui::note("ライトが無いので、既定のキーライト (左上手前からのディレクショナル) で照らしています。"
                 "ライトを追加すると既定のキーライトは消えます");
    } else {
        char text[96];
        std::snprintf(text, sizeof(text), "照らしているライト: %zu 個%s", rig.lights.size(),
                      rig.ambient.x + rig.ambient.y + rig.ambient.z > 0.0f ? " + 環境光" : "");
        ui::note(text);
        if (rig.sun) ui::note("大気の太陽を含みます (「環境」の「大気」で設定)");
    }
    if (rig.dropped > 0) {
        char text[128];
        std::snprintf(text, sizeof(text), "ライトは %d 個までです (環境光は数えません)。一覧の下の %d 個は照らしません",
                      kMaxLights, rig.dropped);
        ui::warn(text);
    }
    {
        int shadows = 0;
        for (const ShadeLight& l : rig.lights) shadows += l.shadows ? 1 : 0;
        if (shadows > 0) {
            char text[96];
            std::snprintf(text, sizeof(text), "影を落としているライト: %d 個", shadows);
            ui::note(text);
        }
    }
    if (rig.shadow_dropped > 0) {
        char text[160];
        std::snprintf(text, sizeof(text), "影を落とせるライトは %d 個までです。一覧の下の %d 個は影なしで照らします",
                      kMaxShadowLights, rig.shadow_dropped);
        ui::warn(text);
    }
    ui::note("周りの景色の映り込み (HDRI) は「環境」で変えます");
    if (ui::button("ライトを追加")) ui::open_menu_below("##add_light_menu");
    if (ui::begin_menu("##add_light_menu")) {
        for (int t = 0; t < kLightTypeCount; ++t) {
            const auto type = static_cast<LightType>(t);
            if (ui::menu_item(light_type_label(type), add_item(ObjectType::Light, t).help, false)) add_light_later(type);
        }
        ui::end_menu();
    }
}

namespace {

// ワールドの点を、オブジェクトの位置と同じ座標 (親があれば親の座標) にする
Vec3 point_in_parent(const Object& o, Vec3 world) {
    const Object* parent = o.parent.empty() ? nullptr : find_object(g.eval, o.parent);
    if (!parent) return world;
    const text3d::Mat4 pw = world_matrix(g.eval, *parent);
    // pw の 3x3 (回転・拡大率) で解く (クラメルの公式)
    const float a = pw.m[0][0], b = pw.m[0][1], c = pw.m[0][2];
    const float d = pw.m[1][0], e = pw.m[1][1], f = pw.m[1][2];
    const float h = pw.m[2][0], i = pw.m[2][1], j = pw.m[2][2];
    const float det = a * (e * j - f * i) - b * (d * j - f * h) + c * (d * i - e * h);
    if (std::fabs(det) < 1e-12f) return world;
    const Vec3 v = world - Vec3{pw.m[0][3], pw.m[1][3], pw.m[2][3]};
    return {(v.x * (e * j - f * i) - b * (v.y * j - f * v.z) + c * (v.y * i - e * v.z)) / det,
            (a * (v.y * j - f * v.z) - v.x * (d * j - f * h) + c * (d * v.z - v.y * h)) / det,
            (a * (e * v.z - v.y * i) - b * (d * v.z - v.y * h) + v.x * (d * i - e * h)) / det};
}

// ライトを、ワールドの点 target へ向ける (親があれば親の座標の回転にする)
void aim_light_at(Object& o, Vec3 target) {
    const text3d::Mat4 w = world_matrix(g.eval, o);
    const Vec3 dir = target - Vec3{w.m[0][3], w.m[1][3], w.m[2][3]};
    if (text3d::length(dir) <= 1e-3f) return;
    Vec3 local = dir;
    if (const Object* parent = o.parent.empty() ? nullptr : find_object(g.eval, o.parent)) {
        const text3d::Mat4 pw = world_matrix(g.eval, *parent);
        text3d::Mat3 r;
        for (int c = 0; c < 3; ++c) {
            const Vec3 axis = text3d::normalize(Vec3{pw.m[0][c], pw.m[1][c], pw.m[2][c]});
            r.m[0][c] = axis.x;
            r.m[1][c] = axis.y;
            r.m[2][c] = axis.z;
        }
        local = text3d::transpose(r) * dir;
    }
    o.transform.rotation = rotation_toward(local);
    track(true);
}

}  // namespace

// ライトの位置・向き (拡大率・ピボットは使わない)
void draw_light_place_section(Object& o) {
    const std::string& id = o.id;
    const LightType t = o.light.type;
    const bool place_matters = t == LightType::Point || t == LightType::Spot || t == LightType::Area;
    vec3_key("位置",
             place_matters ? "ライトの場所 (親の座標。親が無ければ X 右・Y 下・Z 奥)"
                           : "視点に出る印の場所です (照らし方には関係しません)",
             &o.transform.position, {1.0f, 0.0f, 0.0f, "%.1f"}, Vec3{0.0f, 0.0f, 0.0f}, id + ".position");
    const bool aims = light_has_direction(o.light);
    const bool aiming = aims && o.light.aim;
    constexpr const char* kNoAim = "ポイントライト (配光なし)・環境光は向きが関係しません";
    ui::begin_disabled(!aims || aiming);
    vec3_key("回転",
             !aims     ? kNoAim
             : aiming ? "注視点を向けている間は使いません (向きは位置と注視点で決まります)"
                      : "照らす向き。回転 0 で奥 (+Z) へ照らします (X → Y → Z の順に回す角度)",
             &o.transform.rotation, {0.5f, 0.0f, 0.0f, "%.1f", "°"}, Vec3{0.0f, 0.0f, 0.0f}, id + ".rotation");
    ui::end_disabled();
    ui::begin_disabled(!aims);
    if (check("注視点を向ける",
              aims ? "オンにすると、位置や注視点をキーで動かしても、いつも注視点を照らし続けます (回転は使いません)" : kNoAim,
              &o.light.aim) &&
        o.light.aim) {
        // オンにした時は今の向きのまま (注視点を今照らしている方向の先に置く。距離はカメラの注視点まで)
        const Object* e = find_object(g.eval, o.id);
        const Vec3 fwd = light_forward(e ? e->transform.rotation : o.transform.rotation);
        float dist = 1000.0f;
        {
            const Camera cam = view_cam_in(g.eval);
            const text3d::Mat4 w = world_matrix(g.eval, e ? *e : o);
            const float d = text3d::length(cam.target - Vec3{w.m[0][3], w.m[1][3], w.m[2][3]});
            if (d > 1.0f) dist = d;
        }
        o.light.target = o.transform.position + fwd * dist;
    }
    ui::begin_disabled(!aiming);
    vec3_key("注視点",
             aiming ? "照らす先の点 (位置と同じ座標。親があれば親の座標)。キーで動かすとライトも向きを変えます"
                    : "「注視点を向ける」がオンのときに使います",
             &o.light.target, {1.0f, 0.0f, 0.0f, "%.1f"}, Vec3{0.0f, 0.0f, 0.0f}, id + ".light.target");
    ui::end_disabled();
    if (ui::button("カメラの注視点へ", !aims    ? kNoAim
                                      : aiming ? "注視点を視点のカメラの注視点に合わせます"
                                               : "視点のカメラの注視点を照らす向きにします (回転を変えます)")) {
        const Camera cam = view_cam_in(g.eval);
        if (aiming) {
            o.light.target = point_in_parent(o, cam.target);
            track(true);
        } else {
            aim_light_at(o, cam.target);
        }
    }
    ui::end_disabled();
}

// ライトの値 (種類ごとに使う項目だけ)
void draw_light_section(Object& o) {
    static const LightProps kDef;
    LightProps& l = o.light;
    const std::string& id = o.id;
    static const char* kTypes[kLightTypeCount];
    if (!kTypes[0]) {
        for (int t = 0; t < kLightTypeCount; ++t) kTypes[t] = light_type_label(static_cast<LightType>(t));
    }
    combo_enum("種類", "照らし方の種類", &l.type, kTypes, kLightTypeCount);
    srgb_key("色", "光の色", &l.color, id + ".light.color");
    num_key("強さ",
            l.type == LightType::Ambient ? "影の部分も含めて、全体を底上げする明るさ"
                                         : "光の強さ。100% で既定のキーライトと同じ明るさ",
            &l.intensity, ui::Num{1.0f, 0.0f, 10000.0f, "%.0f", "%", 100.0f}.use(0.0f, 200.0f), l.type == LightType::Ambient ? 0.3f : kDef.intensity,
            id + ".light.intensity");
    if (l.type == LightType::Spot) {
        num_key("コーン角", "円錐の開きの角度", &l.cone, ui::Num{0.5f, 1.0f, 179.0f, "%.1f", "°"}.use(0.0f, 180.0f), kDef.cone, id + ".light.cone");
        num_key("フェザー", "縁をぼかす幅 (コーン角に対する割合)。0 でくっきり", &l.feather, {0.5f, 0.0f, 100.0f, "%.1f", "%"},
                kDef.feather, id + ".light.feather");
    }
    if (l.type == LightType::Area) {
        static const char* const kShapes[] = {"長方形", "円"};
        combo_enum("形", "光る面の形", &l.area_shape, kShapes, 2);
        const bool disc = l.area_shape == AreaShape::Disc;
        num_key(disc ? "直径" : "幅", disc ? "光る円の直径" : "光る面の幅", &l.width, ui::Num{1.0f, 0.0f, 100000.0f, "%.1f", "px"}.use(0.0f, 1000.0f), kDef.width,
                id + ".light.width");
        ui::begin_disabled(disc);
        num_key("高さ", disc ? "円では使いません" : "光る面の高さ", &l.height, ui::Num{1.0f, 0.0f, 100000.0f, "%.1f", "px"}.use(0.0f, 1000.0f), kDef.height,
                id + ".light.height");
        ui::end_disabled();
        ui::note("面が大きいほど、映り込みのハイライトと影が広く柔らかくなります");
    }
    if (l.type == LightType::Point || l.type == LightType::Spot || l.type == LightType::Area) {
        static const char* const kFalloffs[] = {"なし", "なめらか", "逆 2 乗"};
        combo_enum("減衰", "離れるほど暗くする方法。逆 2 乗は実際の光と同じ減り方です", &l.falloff, kFalloffs, kLightFalloffCount);
        const bool off = l.falloff == LightFalloff::None;
        ui::begin_disabled(off);
        num_key("半径", off ? "減衰が「なし」のときは使いません" : "この距離までは暗くなりません", &l.radius,
                {1.0f, 0.0f, 100000.0f, "%.0f", "px"}, kDef.radius, id + ".light.radius");
        ui::end_disabled();
        const bool smooth = l.falloff == LightFalloff::Smooth;
        ui::begin_disabled(!smooth);
        num_key("減衰の距離", smooth ? "半径の外で、光が 0 になるまでの距離" : "減衰が「なめらか」のときだけ使います",
                &l.falloff_distance, {1.0f, 0.0f, 100000.0f, "%.0f", "px"}, kDef.falloff_distance, id + ".light.falloff_distance");
        ui::end_disabled();
    }
    if (l.type == LightType::Directional) ui::note("太陽のように、どこにも同じ向き・同じ強さで当たります");
    if (l.type == LightType::Ambient) {
        ui::note("周りの景色の映り込み (HDRI) は「環境」で変えます");
    } else {
        const bool fog = g.eval.fog.enabled;
        ui::begin_disabled(!fog);
        num_key("光の筋", unless(fog, "「霧」の「霧を出す」がオンのときに使えます", "このライトが霧を照らす強さ。物の明るさは変わりません。影を落とすライトでは、物で切れた所が筋になります"),
                &l.fog, ui::Num{1.0f, 0.0f, 1000.0f, "%.0f", "%"}.use(0.0f, 200.0f), kDef.fog, id + ".light.fog");
        ui::end_disabled();
    }
}

namespace {

// 配光 (IES ファイル。M2-23): ポイント・スポットの、向きごとの明るさ
void choose_light_profile_later(const std::string& id) {
    later([id] {
        std::wstring chosen;
        if (!choose_open_path(g.hwnd, L"配光 (IES ファイル)", L"IES ファイル (*.ies)\0*.ies\0すべてのファイル (*.*)\0*.*\0", chosen)) return;
        for (Object& x : g.scene.objects) {
            if (x.id == id) x.light.ies = make_asset_path(u8(chosen), project_file());
        }
        g.view_dirty = true;
        g.pending_commit = true;
    });
}

}  // namespace

void draw_light_profile_section(Object& o) {
    LightProps& l = o.light;
    const bool has = !l.ies.empty();
    ui::prop_row("IES ファイル", "照明器具の向きごとの明るさを測ったファイルです。プロジェクトファイルからの相対で持ちます (保存前に選んだものは絶対パス)");
    ui::value_text(has ? asset_shown_path(l.ies).c_str() : "(なし)");
    if (ui::button("ファイルを選択...", "照明のメーカーなどが配っている .ies を選びます。強さ 100% は、一番明るい向きの明るさになります")) {
        choose_light_profile_later(o.id);
    }
    ImGui::SameLine();
    ui::begin_disabled(!has);
    if (ui::button("配光を解除", has ? "どの向きも同じ明るさに戻します" : "ファイルを選んでいません")) {
        l.ies = {};
        track(true);
    }
    ui::end_disabled();
    const std::shared_ptr<const LightProfile> p = load_light_profile(l.ies, project_file());
    if (!p) return;  // 選んでいない・今解除した
    if (!p->ok()) {
        ui::error((p->error + " (配光なしで照らしています)").c_str());
        return;
    }
    char text[160];
    std::snprintf(text, sizeof(text), "最大光度 %s cd・光束 %s lm・ビーム角 %.0f°",
                  with_commas(static_cast<std::size_t>(p->max_candela + 0.5f)).c_str(),
                  with_commas(static_cast<std::size_t>(p->lumens + 0.5f)).c_str(), static_cast<double>(p->beam_angle));
    ui::note(text);
    // 配光曲線: 下 = 照らす向き
    constexpr float kPi = 3.14159265f;
    const auto plane = [&p](float phi) {
        return [&p, phi](float angle) { return p->at(std::fabs(angle), angle >= 0.0f ? phi : phi + kPi); };
    };
    ui::polar_plot("##profile", plane(0.0f), plane(kPi * 0.5f));
    ui::note("配光曲線: 下が照らす向き。青 = 左右の面、灰色 = 上下の面");
}

// ライトの影 (S4-6。After Effects のライトの「シャドウを落とす・暗さ・拡散」と同じ)
void draw_light_shadow_section(Object& o) {
    static const LightProps kDef;
    LightProps& l = o.light;
    const std::string& id = o.id;
    if (l.type == LightType::Ambient) {
        ui::note("環境光は影を落としません");
        return;
    }
    check("影を落とす", "このライトで、オブジェクトの影を出します。影を落とせるライトは 8 個まで", &l.casts_shadows);
    ui::begin_disabled(!l.casts_shadows);
    num_key("影の暗さ", "影の中にこのライトの光がどれだけ届かないか。100% で全く届かない", &l.shadow_darkness,
            {0.5f, 0.0f, 100.0f, "%.0f", "%"}, kDef.shadow_darkness, id + ".light.shadow_darkness");
    const char* diffusion_help =
        l.type == LightType::Directional ? "影の縁のぼけ。物から 1000px 離れた所でのぼけの半径。物に近い所ほどくっきり"
        : l.type == LightType::Area      ? "面の大きさに足す、光る所の半径。大きいほど物から離れた影がぼける"
                                         : "光る所の半径。大きいほど物から離れた影がぼける (物に近い所はくっきり)";
    num_key("影の拡散", diffusion_help, &l.shadow_diffusion, ui::Num{0.5f, 0.0f, 10000.0f, "%.1f", "px"}.use(0.0f, 100.0f),
            new_light_shadow_diffusion(l.type), id + ".light.shadow_diffusion");
    const RenderSettings& render = g.eval.render;
    const bool crystal = render.preview.crystal != CrystalQuality::Light || render.final.crystal != CrystalQuality::Light;
    ui::begin_disabled(!crystal);
    num_key("集光模様", unless(crystal, "「プレビュー」か「出力の品質」の「クリスタル」が標準か高品質のときに使えます",
                               "クリスタルを通った光の強さ。集まった所の明るい模様と、影に付く色。0% でふつうの影"),
            &l.caustics, ui::Num{1.0f, 0.0f, 1000.0f, "%.0f", "%"}.use(0.0f, 200.0f), kDef.caustics, id + ".light.caustics");
    ui::end_disabled();
    ui::end_disabled();
    if (l.type == LightType::Point) ui::note("ポイントライトの影は 6 方向を調べるので、ほかのライトより重くなります");
}

std::string shadow_summary(const ShadowFlags& f) {
    if (f.only) return "影だけ";
    if (f.cast && f.receive) return "落とす・受ける";
    return f.cast ? "落とす" : f.receive ? "受ける" : "なし";
}

// オブジェクトの影 (S4-6。Element 3D の物ごとの「影を落とす・受ける」と Matte Shadow)
void draw_object_shadow_section(ShadowFlags& f) {
    check("影を落とす", "ライトの影をほかのオブジェクトに落とします", &f.cast);
    ui::begin_disabled(f.only);
    bool receive = f.receive || f.only;
    if (check("影を受ける", f.only ? "影だけのときはいつも受けます" : "ほかのオブジェクトの影を受けます", &receive) && !f.only) {
        f.receive = receive;
    }
    ui::end_disabled();
    check("影だけ", "自分は見えず、受けた影だけを出します。床にすると背景に影を落とせます", &f.only);
}

}  // namespace scene3d::plugin::editor
