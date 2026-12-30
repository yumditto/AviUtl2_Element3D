// 右の設定: 図形・宝石・押し出し・回転体・スイープ (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>

#include "scene3d/keyframe_edit.hpp"
#include "scene3d/object_edit.hpp"

namespace scene3d::plugin::editor {

namespace {

const char* shape_size_help(BasicShapeKind kind) {
    switch (kind) {
        case BasicShapeKind::Box: return "幅・高さ・奥行き";
        case BasicShapeKind::Sphere: return "X・Y・Z の直径 (違うと楕円の玉)";
        case BasicShapeKind::Cylinder: return "X・Z = 直径、Y = 高さ";
        case BasicShapeKind::Cone: return "X・Z = 底の直径、Y = 高さ";
        case BasicShapeKind::Plane: return "幅・高さ (Z は使いません)";
        case BasicShapeKind::Torus: return "X・Y = 外の直径、Z = 輪の太さ";
        case BasicShapeKind::Gem: return "X・Y = 正面から見た幅・高さ、Z = 奥行き";
        case BasicShapeKind::Quartz: return "X・Z = 太さ、Y = 高さ (群晶では真ん中の 1 本の大きさ)";
    }
    return nullptr;
}

// 宝石 (M2-43): カットと割合
void draw_gem_rows(Object& o) {
    GemShape& gem = o.shape.gem;
    const std::string id = o.id + ".shape.";
    static const char* kCuts[kGemCutCount];
    if (!kCuts[0]) {
        for (int k = 0; k < kGemCutCount; ++k) kCuts[k] = gem_cut_label(static_cast<GemCut>(k));
    }
    const GemCut before = gem.cut;
    if (combo_enum("カット", "宝石の削り方。変えると、大きさの比率と下の割合がそのカットの標準になります", &gem.cut, kCuts, kGemCutCount) &&
        gem.cut != before) {
        // 一番長い辺はそのまま。キーを打っている値は変えない
        const GemDefaults from = gem_defaults(before), to = gem_defaults(gem.cut);
        const auto longest = [](Vec3 v) { return std::max({v.x, v.y, v.z}); };
        const auto free = [&](const char* name) { return !find_track(g.scene, id + name); };
        if (free("size")) o.shape.size = to.size * (longest(o.shape.size) / longest(from.size));
        if (free("gem.table")) gem.table = to.shape.table;
        if (free("gem.crown")) gem.crown = to.shape.crown;
        if (free("gem.girdle")) gem.girdle = to.shape.girdle;
    }
    const GemDefaults def = gem_defaults(gem.cut);
    const bool table = gem_uses_table(gem.cut);
    const char* none = "ローズカット・ブリオレットには無い部分です";
    ui::begin_disabled(!table);
    num_key("テーブル", table ? "上の平らな面の大きさ (輪郭に対する割合)" : none, &gem.table, {0.2f, 5.0f, 95.0f, "%.1f", "%"}, def.shape.table,
            id + "gem.table");
    num_key("クラウンの高さ", table ? "輪郭より上の部分の高さ (奥行きに対する割合)。残りが下の部分 (パビリオン)" : none, &gem.crown,
            {0.2f, 1.0f, 95.0f, "%.1f", "%"}, def.shape.crown, id + "gem.crown");
    ui::end_disabled();
    const bool girdle = gem_uses_girdle(gem.cut);
    ui::begin_disabled(!girdle);
    num_key("ガードルの厚み", girdle ? "輪郭の帯の厚み (奥行きに対する割合)" : "ブリオレットには無い部分です", &gem.girdle,
            {0.1f, 0.0f, 95.0f, "%.1f", "%"}, def.shape.girdle, id + "gem.girdle");
    ui::end_disabled();
}

// 水晶 (M2-43)
void draw_quartz_rows(Object& o) {
    static const QuartzShape kDef;
    QuartzShape& q = o.shape.quartz;
    const std::string id = o.id + ".shape.quartz.";
    int_num("本数", "2 本以上で、真ん中の結晶のまわりに生えた群晶 (クラスター) になります", &q.count, 0.1f, 1, kMaxQuartzCount, nullptr, kDef.count, {0, kMaxQuartzCount});
    const bool cluster = q.count > 1;
    ui::begin_disabled(!cluster);
    num_key("広がり", cluster ? "一番外の結晶の傾き" : "本数が 2 以上のときに使います", &q.spread, ui::Num{0.5f, 0.0f, 85.0f, "%.1f", "°"}.use(0.0f, 85.0f), kDef.spread, id + "spread");
    ui::end_disabled();
    int_num("角の数", "柱の面の数。水晶は 6", &q.sides, 0.05f, kMinQuartzSides, kMaxQuartzSides, nullptr, kDef.sides, {0, kMaxQuartzSides});
    num_key("先の長さ", "とがった部分の長さ (高さに対する割合)", &q.tip, {0.2f, 1.0f, q.double_ended ? 50.0f : 99.0f, "%.1f", "%"}, kDef.tip, id + "tip");
    check("両端", "下の端もとがらせます。角の数 4・先の長さ 50%・不揃い 0% で正八面体", &q.double_ended);
    num_key("不揃い", "面の大きさのばらつき。0% で正確な角柱", &q.irregular, {0.5f, 0.0f, 100.0f, "%.0f", "%"}, kDef.irregular, id + "irregular");
    const bool random = q.irregular > 0.0f || cluster;
    ui::begin_disabled(!random);
    int_num("乱数", random ? "ばらつきと並び方を変える番号" : "不揃いが 0% で 1 本のときは使いません", &q.seed, 0.2f, 1, 100000, nullptr, kDef.seed);
    ui::end_disabled();
}

}  // namespace

void draw_shape_section(Object& o) {
    BasicShape& sh = o.shape;
    static const char* kKinds[kBasicShapeKindCount];
    if (!kKinds[0]) {
        for (int k = 0; k < kBasicShapeKindCount; ++k) kKinds[k] = shape_kind_label(static_cast<BasicShapeKind>(k));
    }
    const BasicShapeKind before = sh.kind;
    if (combo_enum("種類", "図形の種類。大きさの意味は種類で変わります", &sh.kind, kKinds, kBasicShapeKindCount) &&
        sh.kind != before && !find_track(g.scene, o.id + ".shape.size")) {
        sh.size = default_shape_size(sh.kind, sh.gem.cut);  // 種類ごとの初めの大きさに (キーを打っていれば変えない)
    }
    vec3_key("大きさ", shape_size_help(sh.kind), &sh.size, {1.0f, 0.0f, 100000.0f, "%.1f"}, default_shape_size(sh.kind, sh.gem.cut),
             o.id + ".shape.size", &sh.size_link);
    if (sh.kind == BasicShapeKind::Gem) draw_gem_rows(o);
    if (sh.kind == BasicShapeKind::Quartz) draw_quartz_rows(o);
    const bool seg = shape_uses_segments(sh);
    ui::begin_disabled(!seg);
    int_num("分割", seg ? "周方向の分割数。多いほどなめらかで、少し重くなります" : "まわりに丸い所が無い形では使いません",
            &sh.segments, 0.2f, kMinShapeSegments, kMaxShapeSegments, nullptr, 48, {0, 128});
    ui::end_disabled();
    const bool rings = shape_uses_rings(sh.kind);
    ui::begin_disabled(!rings);
    int_num("縦の分割", rings ? "球の縦方向・円環の断面の分割数" : "球・円環だけで使います", &sh.rings, 0.2f,
            kMinShapeSegments, kMaxShapeSegments, nullptr, 24, {0, 128});
    ui::end_disabled();
    const bool round = shape_uses_roundness(sh.kind);
    ui::begin_disabled(!round);
    num_key("角の丸み", round ? "角の丸みの半径。大きすぎると収まる大きさに縮めます" : "立方体・円柱・円錐だけで使います",
            &sh.roundness, ui::Num{0.5f, 0.0f, 100000.0f, "%.1f", "px"}.use(0.0f, 100.0f), 0.0f, o.id + ".shape.roundness");
    ui::end_disabled();
    ui::begin_disabled(!round || sh.roundness <= 0.0f);
    int_num("丸みの分割", round ? "角の丸みの分割数 (角の丸みが 0 のときは使いません)" : "立方体・円柱・円錐だけで使います",
            &sh.round_segments, 0.1f, 1, 32, nullptr, 6, {0, 16});
    ui::end_disabled();
}

ui::Edit bevel_profile_grid(int* value, const char* help) {
    using text3d::BevelProfile;
    // 格子の順番 (4 列 2 段) と、絵の線。断面の点は形ごとに 1 回だけ作る
    constexpr BevelProfile kOrder[] = {BevelProfile::Round, BevelProfile::Flat, BevelProfile::Concave, BevelProfile::Step,
                                       BevelProfile::Ogee,  BevelProfile::Bead, BevelProfile::Double,  BevelProfile::Groove};
    static_assert(std::size(kOrder) == static_cast<std::size_t>(text3d::kBevelProfileCount));
    constexpr float kCut = 11.0f, kLeft = 4.5f, kTop = 5.0f, kEnd = 20.5f;  // アイコンのマス (24) の中の、削る幅・側面と前面の場所・線の端
    static std::vector<std::string> names;
    static std::vector<ui::Choice> items;
    static std::vector<std::vector<ImVec2>> lines;
    if (items.empty()) {
        for (const BevelProfile p : kOrder) {
            names.push_back(bevel_profile_label(p));
            // 下から: 側面 → 削った所 → 前面
            std::vector<ImVec2> line{ImVec2(kLeft, kEnd)};
            for (const text3d::BevelProfilePoint& q : text3d::sample_bevel_profile(p, p == BevelProfile::Step ? 3 : 16, kCut, kCut)) {
                line.push_back(ImVec2(kLeft + q.inset, kTop + kCut - q.rise));
            }
            line.push_back(ImVec2(kEnd, kTop));
            lines.push_back(std::move(line));
        }
        for (std::size_t i = 0; i < names.size(); ++i) items.push_back({names[i].c_str(), bevel_profile_dialog_value(kOrder[i])});
    }
    return ui::choice_grid("##bevel_profile", value, items.data(), static_cast<int>(items.size()), 4,
                           [](ImDrawList* dl, int index, ImVec2 c, float size, ImU32 col) {
                               const float s = size / ui::kIconGrid;
                               for (const ImVec2& p : lines[static_cast<std::size_t>(index)]) {
                                   dl->PathLineTo(ImVec2(c.x + p.x * s - size * 0.5f, c.y + p.y * s - size * 0.5f));
                               }
                               dl->PathStroke(col, ImDrawFlags_None, ui::icon_line(size));
                           },
                           help);
}

// ベベルの行 (SVG のモデル・押し出しで共通。文字のダイアログと同じ項目)
void draw_bevel_rows(Object& o) {
    static const char* const kSides[] = {"なし", "前面のみ", "前後"};
    static const char* const kQuality[] = {"標準", "高", "最高"};
    const std::string& id = o.id;
    combo_enum("ベベルの向き", "角を削る面。前後なら奥の面の角も削ります (縁取りのベベルも)", &o.bevel.sides, kSides, 3);
    const bool on = o.bevel.sides != text3d::BevelSides::None;
    ui::begin_disabled(!on);
    int profile = bevel_profile_dialog_value(o.bevel.profile);
    const ui::Edit e = bevel_profile_grid(&profile, on ? "角の削り方 (文字と同じ形)" : "「ベベルの向き」が「なし」のときは使いません");
    if (e.changed) o.bevel.profile = bevel_profile_from_dialog(profile);
    track(e);
    num_key("ベベルの幅", "角を削る幅 (形の内側への量)", &o.bevel.width, ui::Num{0.1f, 0.0f, 1000.0f, "%.1f", "px"}.use(0.0f, 30.0f), 0.0f,
            id + ".bevel.width");
    num_key("ベベルの深さ", "角を削る深さ (奥行きの方向の量)", &o.bevel.depth, ui::Num{0.1f, 0.0f, 1000.0f, "%.1f", "px"}.use(0.0f, 30.0f), 0.0f,
            id + ".bevel.depth");
    combo_enum("ベベルの精度", "曲線とベベルの細かさ。高いほどきれいで重くなります", &o.bevel.quality, kQuality, 3);
    ui::end_disabled();
}

namespace {

//---------------------------------------------------------------------
//	押し出し (S6-1)
//---------------------------------------------------------------------
const char* extrude_size_help(ProfileKind kind) {
    return profile_uses_sides(kind) ? "外接円の幅・高さと、奥行き" : "幅・高さ・奥行き";
}

void draw_extrude_shape_section(Object& o) {
    ExtrudeProps& e = o.extrude;
    const std::string& id = o.id;
    static const char* kKinds[kProfileKindCount];
    if (!kKinds[0]) {
        for (int k = 0; k < kProfileKindCount; ++k) kKinds[k] = profile_kind_label(static_cast<ProfileKind>(k));
    }
    const ProfileKind before = e.kind;
    if (combo_enum("種類", "押し出す 2D の形", &e.kind, kKinds, kProfileKindCount) && e.kind != before) {
        const ExtrudeProps d = default_extrude(e.kind);
        if (!find_track(g.scene, id + ".extrude.size") && profile_uses_size(e.kind)) {
            e.size = {d.size.x, d.size.y, e.size.z};  // 奥行きはそのまま
        }
        if (profile_uses_sides(e.kind) && !profile_uses_sides(before)) e.sides = d.sides;
        if (e.kind == ProfileKind::Path && e.path.empty()) e.path = d.path;
        if (e.kind == ProfileKind::Path) open_path_editor(id);
    }
    const ExtrudeProps def = default_extrude(e.kind);
    if (e.kind == ProfileKind::Path) {
        // パスは描いた大きさのまま (幅・高さは使わない)。奥行きは大きさのキーの Z
        num_key("奥行き", "押し出す厚み。パスの大きさは描いた px のまま (拡大率で変えられます)", &e.size.z,
                ui::Num{1.0f, 0.0f, 100000.0f, "%.1f", "px"}.use(0.0f, 200.0f), def.size.z, id + ".extrude.size");
        ui::prop_row("パス", "点とハンドルで描いた輪郭。重なった輪郭は穴になります");
        if (ui::button("パスを編集", "パスの窓を開きます")) open_path_editor(id);
    } else {
        vec3_key("大きさ", extrude_size_help(e.kind), &e.size, {1.0f, 0.0f, 100000.0f, "%.1f", "px"}, def.size,
                 id + ".extrude.size");
    }
    const bool sides = profile_uses_sides(e.kind);
    ui::begin_disabled(!sides);
    int_num(e.kind == ProfileKind::Star ? "角の数" : "頂点の数", sides ? "多角形の頂点・星のとがった角の数" : "多角形・星だけで使います",
            &e.sides, 0.1f, kMinProfileSides, kMaxProfileSides, nullptr, def.sides, {0, 12});
    ui::end_disabled();
    const bool inner = profile_uses_inner(e.kind);
    ui::begin_disabled(!inner);
    num_key("内側の半径", inner ? "凹んだ角の位置 (外側の半径に対する割合)。小さいほど鋭い星" : "星だけで使います", &e.inner,
            {0.2f, 1.0f, 100.0f, "%.1f", "%"}, def.inner, id + ".extrude.inner");
    ui::end_disabled();
    const bool corner = profile_uses_corner(e.kind);
    ui::begin_disabled(!corner);
    num_key("角の丸め", corner ? "出た角も凹んだ角も、この半径で丸めます。大きすぎると収まる大きさに縮めます"
                               : "楕円には角がありません",
            &e.corner, ui::Num{0.2f, 0.0f, 100000.0f, "%.1f", "px"}.use(0.0f, 100.0f), 0.0f, id + ".extrude.corner");
    ui::end_disabled();
    num_key("枠", "外の形からこの太さだけ残して中を抜きます (額縁・リング)。0 で中まで", &e.frame,
            ui::Num{0.2f, 0.0f, 100000.0f, "%.1f", "px"}.use(0.0f, 100.0f), 0.0f, id + ".extrude.frame");
}

void draw_extrude_border_section(Object& o) {
    static const char* const kJoins[] = {"丸い", "とがった", "平ら"};  // ダイアログと同じ
    static const std::vector<SelectChoice> profiles = bevel_profile_choices();
    int count = static_cast<int>(o.borders.size());
    if (int_num("縁取りの数", "外側に重ねる縁の数 (内側から順)", &count, 0.05f, 0, text3d::kMaxBorderLayers, nullptr, 0)) {
        count = std::clamp(count, 0, text3d::kMaxBorderLayers);
        while (static_cast<int>(o.borders.size()) > count) o.borders.pop_back();
        while (static_cast<int>(o.borders.size()) < count) {
            Border b;
            b.width = 8.0f;
            o.borders.push_back(b);
        }
    }
    if (o.borders.empty()) return;
    combo_enum("縁取りの角", "縁の角の形", &o.border_join, kJoins, 3);
    for (std::size_t i = 0; i < o.borders.size(); ++i) {
        Border& b = o.borders[i];
        ImGui::PushID(static_cast<int>(i));
        char title[32];
        std::snprintf(title, sizeof(title), "縁取り%zu", i + 1);
        if (!ui::section(title, i < 2)) {
            ImGui::PopID();
            continue;
        }
        num_key("太さ", "縁の太さ (1 つ内側の縁からの幅)", &b.width, ui::Num{0.1f, 0.0f, 1000.0f, "%.1f", "px"}.use(0.0f, 30.0f), 8.0f,
                o.id + ".borders." + std::to_string(i) + ".width");
        num("奥ずらし", "内側の前面から、この縁の前面までの奥行き", &b.step_back, ui::Num{0.1f, 0.0f, 1000.0f, "%.1f", "px"}.use(0.0f, 30.0f), 2.0f);
        num("厚み", "縁の厚み。0 で押し出しの奥行きと同じ", &b.thickness, ui::Num{0.1f, 0.0f, 100000.0f, "%.1f", "px"}.use(0.0f, 200.0f), 0.0f);
        num("ベベル", "縁の角を削る幅と深さ。0 でなし", &b.bevel, ui::Num{0.1f, 0.0f, 200.0f, "%.1f", "px"}.use(0.0f, 30.0f), 0.0f);
        ui::begin_disabled(b.bevel <= 0.0f);
        int profile = bevel_profile_dialog_value(b.bevel_profile);
        if (select_row("ベベルの形", "縁の角の削り方", &profile, profiles)) b.bevel_profile = bevel_profile_from_dialog(profile);
        ui::end_disabled();
        ImGui::PopID();
    }
}

// 面・縁取りの質感 1 つ。same: 「前面と同じ」などの名前 (null なら選べない = 前面)
void draw_extrude_material_section(Object& o) {
    slot_material_row(o, kSlotFront, "前面", "手前の面の質感。ほかの面の「前面と同じ」もこれ", nullptr);
    slot_material_row(o, kSlotBevel, "ベベル", "角を削った面の質感", "前面と同じ");
    slot_material_row(o, kSlotSide, "側面", "まわりの面の質感", "前面と同じ");
    slot_material_row(o, kSlotBack, "背面", "奥の面の質感", "側面と同じ");
    for (std::size_t i = 0; i < o.borders.size(); ++i) {
        char label[32];
        std::snprintf(label, sizeof(label), "縁取り%zu", i + 1);
        slot_material_row(o, kSlotBorder + static_cast<int>(i), label, "この縁の質感 (全部の面)", "前面と同じ");
    }
}

}  // namespace

void draw_extrude_sections(Object& o, ObjectTab tab) {
    if (tab == ObjectTab::Material && ui::section("質感")) draw_extrude_material_section(o);
    if (tab != ObjectTab::Place) return;
    if (ui::section("形")) draw_extrude_shape_section(o);
    if (ui::section("ベベル", true, o.bevel.sides == text3d::BevelSides::None ? "なし" : bevel_profile_label(o.bevel.profile))) draw_bevel_rows(o);
    if (ui::section("縁取り", true, count_summary(o.borders.size(), "本"))) draw_extrude_border_section(o);
}

namespace {

//---------------------------------------------------------------------
//	回転体 (S6-3)
//---------------------------------------------------------------------
void draw_revolve_shape_section(Object& o) {
    RevolveProps& r = o.revolve;
    const std::string& id = o.id;
    ui::prop_row("断面", "回す線と輪郭 (パス)。縦の軸 (X = 0) の右側を使います。開いた線は厚みの無い面、閉じた輪郭は中の詰まった立体");
    if (ui::button("断面を編集", "パスの窓を開きます")) open_path_editor(id);
    num_key("角度", "回す角度。360 で一周。小さくすると切り口にふたをします (閉じた輪郭のとき)", &r.angle,
            ui::Num{0.5f, 0.0f, 360.0f, "%.1f", "°"}.use(0.0f, 360.0f), 360.0f, id + ".revolve.angle");
    int_num("分割", "一周を何面に分けるか。少ないと角のある柱・宝石のような形 (1 面が 30° を超えると平らな面)", &r.segments, 0.2f,
            kMinRevolveSegments, kMaxRevolveSegments, nullptr, RevolveProps{}.segments, {0, 128});
    const std::shared_ptr<const BuiltShape> shape = g.worker ? g.worker->shape(id) : nullptr;
    if (shape && !shape->error.empty()) ui::warn(shape->error.c_str());
}

void draw_revolve_material_section(Object& o) {
    slot_material_row(o, kSlotFront, "表", "外側の面の質感。ほかの面の「表と同じ」もこれ", nullptr);
    slot_material_row(o, kSlotBack, "裏", "開いた線の内側 (裏) の面の質感", "表と同じ");
    slot_material_row(o, kSlotSide, "切り口", "角度が 360 より小さいときの、閉じた輪郭の切り口の質感", "表と同じ");
}

}  // namespace

void draw_revolve_sections(Object& o, ObjectTab tab) {
    if (tab == ObjectTab::Place && ui::section("形")) draw_revolve_shape_section(o);
    if (tab == ObjectTab::Material && ui::section("質感")) draw_revolve_material_section(o);
}

namespace {

//---------------------------------------------------------------------
//	スイープ (S6-4)
//---------------------------------------------------------------------
void draw_sweep_shape_section(Object& o) {
    SweepProps& w = o.sweep;
    const std::string& id = o.id;
    ui::prop_row("レール", "断面を沿わせる線 (パス)。正面から見た平面に描きます。開いた線でも、閉じた輪でも");
    if (ui::button("レールを編集", "パスの窓でレールを開きます")) open_path_editor(id, 0);
    static const char* const kSections[kSweepSectionKindCount] = {"パス", "円"};
    combo_enum("断面", "レールに沿わせる形。パス = パスの窓で描いた形、円 = 半径の円 (丸い管。パスを描かずに作れます)",
               &w.section_kind, kSections, kSweepSectionKindCount);
    if (w.section_kind == SweepSectionKind::Circle) {
        num_key("半径", "円の断面の半径", &w.radius, ui::Num{0.2f, kMinSweepRadius, 100000.0f, "%.1f", "px"}.use(0.0f, 100.0f), 24.0f,
                id + ".sweep.radius");
    } else {
        ui::prop_row("断面のパス", "原点がレールの上の点、上が手前。閉じた輪郭は中の詰まった管、開いた線は帯");
        if (ui::button("断面を編集", "パスの窓で断面を開きます")) open_path_editor(id, 1);
    }
    check("端を丸める",
          "レールの端 (始め・終わり) の切り口を、断面を縮めながら閉じた丸い頭にします (円の断面なら半球。カプセルの形)。"
          "穴のある断面・開いた断面 (帯)・閉じた輪のレールを一周作るときは変わりません",
          &w.round_ends);
    num_key("始め", "レールのどこから作るか (長さの %)。キーで動かすと線が伸びるように出せます", &w.start,
            {0.2f, 0.0f, 100.0f, "%.1f", "%"}, 0.0f, id + ".sweep.start");
    num_key("終わり", "レールのどこまで作るか (長さの %)", &w.end, {0.2f, 0.0f, 100.0f, "%.1f", "%"}, 100.0f, id + ".sweep.end");
    num_key("ねじり", "レールの始めから終わりまでに断面を回す角度", &w.twist, {0.5f, -36000.0f, 36000.0f, "%.1f", "°"}, 0.0f,
            id + ".sweep.twist");
    num_key("終わりの大きさ", "レールの終わりの断面の大きさ。始めは 100% で、その間は長さに比例して変わります", &w.scale,
            ui::Num{0.5f, 0.0f, 10000.0f, "%.1f", "%"}.use(0.0f, 200.0f), 100.0f, id + ".sweep.scale");
    // 奥行き・巻き数 (12/22 螺旋)
    num_key("奥行き",
            "レールを 1 周 (開いた線は端から端まで) 進む間に奥へ進む量。0 なら正面の平面のまま。円のレールと巻き数で螺旋になります",
            &w.depth, {1.0f, -1000000.0f, 1000000.0f, "%.1f", "px"}, 0.0f, id + ".sweep.depth");
    num_key("巻き数", "閉じたレール (輪) を何周するか (1〜100。半端な数なら途中で終わる)。開いた線では使いません", &w.turns,
            ui::Num{0.01f, 1.0f, kMaxSweepTurns, "%.2f", "周"}.use(0.0f, 10.0f), 1.0f, id + ".sweep.turns");
    // 巻く半径 (M2-16)。閉じたレールだけ
    const bool open_rail = std::none_of(w.rail.begin(), w.rail.end(), [](const PathContour& c) { return c.closed; });
    static const char* const kOpenRail = "閉じたレール (輪) だけで使います。今のレールは開いた線です";
    const auto help = [open_rail](const char* text) { return open_rail ? kOpenRail : text; };
    ui::begin_disabled(open_rail);
    num_key("始めの半径", help("巻き始めの輪の大きさ。100% = 描いたレールのまま、0% = 輪の中心。断面の太さは変わりません"),
            &w.coil_start, ui::Num{0.5f, 0.0f, kMaxSweepCoil, "%.1f", "%"}.use(0.0f, 200.0f), 100.0f, id + ".sweep.coil_start");
    num_key("始めの長さ", help("始めの半径から描いた大きさになるまでの長さ (巻いた全体の %)"), &w.coil_start_range,
            {0.2f, kMinSweepCoilRange, 100.0f, "%.1f", "%"}, 50.0f, id + ".sweep.coil_start_range");
    num_key("終わりの半径", help("巻き終わりの輪の大きさ。100% = 描いたレールのまま、0% = 輪の中心。断面の太さは変わりません"),
            &w.coil_end, ui::Num{0.5f, 0.0f, kMaxSweepCoil, "%.1f", "%"}.use(0.0f, 200.0f), 100.0f, id + ".sweep.coil_end");
    num_key("終わりの長さ", help("描いた大きさから終わりの半径になるまでの長さ (巻いた全体の %)。100% で全体が円すいになります"),
            &w.coil_end_range, {0.2f, kMinSweepCoilRange, 100.0f, "%.1f", "%"}, 50.0f, id + ".sweep.coil_end_range");
    ui::end_disabled();
    const std::shared_ptr<const BuiltShape> shape = g.worker ? g.worker->shape(id) : nullptr;
    if (shape && !shape->error.empty()) ui::warn(shape->error.c_str());
}

void draw_sweep_material_section(Object& o) {
    slot_material_row(o, kSlotFront, "表", "外側の面の質感。ほかの面の「表と同じ」もこれ", nullptr);
    slot_material_row(o, kSlotBack, "裏", "開いた断面の裏側の面の質感", "表と同じ");
    slot_material_row(o, kSlotSide, "切り口", "閉じた断面の、レールの端 (始め・終わり) のふたの質感 (端を丸めるときは使いません)",
                      "表と同じ");
}

}  // namespace

void draw_sweep_sections(Object& o, ObjectTab tab) {
    if (tab == ObjectTab::Place && ui::section("形")) draw_sweep_shape_section(o);
    if (tab == ObjectTab::Material && ui::section("質感")) draw_sweep_material_section(o);
}

}  // namespace scene3d::plugin::editor
