#include "scenes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <utility>

#include "scene3d/animation.hpp"
#include "scene3d/camera_object.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/kerning.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/light.hpp"
#include "scene3d/material_preview.hpp"
#include "scene3d/model.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/material_preset.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/pbr_set.hpp"
#include "scene3d/perf_scenes.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/scene_text.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/solo.hpp"
#include "scene3d/text_look.hpp"
#include "scene3d/text_split.hpp"
#include "scene3d/motes.hpp"
#include "scene3d/volume.hpp"
#include "glyph_factory.hpp"
#include "plugin_state.hpp"
#include "text_items.hpp"
#include "text_items_check.hpp"

namespace scene3d::render_test {

namespace {

using text3d::MaterialPreset;

Settings base_settings() {
    Settings s;
    s.width = 1920;
    s.height = 1080;
    s.fps = 60.0;
    s.duration = 5.0;
    return s;
}

Object& object(Scene& s, const std::string& id) {
    for (Object& o : s.objects) {
        if (o.id == id) return o;
    }
    throw std::runtime_error("見た目のテスト: オブジェクトが無い: " + id);
}

// 足したオブジェクトに金の質感を付ける (M2-12 からは質感なし = 白で足すので、前からのシーンの見た目を保つ)
Object& golden(Scene& s, const std::string& id) {
    Object& o = object(s, id);
    shape_material(s, o);
    return o;
}

// 基本図形を足して置く (エディタの「オブジェクトを追加」と同じ add_shape)
Object& shape(Scene& s, BasicShapeKind kind, Vec3 position, MaterialPreset preset, Vec3 color = {1.0f, 1.0f, 1.0f}) {
    Object& o = golden(s, add_shape(s, kind));
    o.transform.position = position;
    set_shape_material(s, o, preset, color);
    return o;
}

Object& light(Scene& s, LightType type, Vec3 position, Vec3 aim_at) {
    Object& o = object(s, add_light(s, type));
    o.light.shadow_diffusion = 0.0f;  // くっきりした影から始める (柔らかくする場面だけ決める)
    o.transform.position = position;
    if (type != LightType::Point && type != LightType::Ambient) o.transform.rotation = rotation_toward(aim_at - position);
    return o;
}

// エディタでファイルを選んだときと同じ add_model (ファイルの質感をシーンの質感にする)。
// パスはプロジェクト (assets/render_test.aup2) のフォルダからの相対
Object& model(Scene& s, const std::string& assets_dir, const std::string& file, Vec3 position) {
    AssetPath path;
    path.path = file;
    Object& o = object(s, add_model(s, path, load_model_file(assets_dir + "/" + file)));
    o.transform.position = position;
    return o;
}

// 描画カメラ (M2-1 からは一覧のカメラのオブジェクト)
CameraProps& render_camera(Scene& s) { return active_camera_object(s)->camera; }

// 描画カメラを、一番ぼけた所の半径 (px) で決める被写界深度にする
CameraProps& blur_camera(Scene& s, float px) {
    CameraProps& c = render_camera(s);
    c.dof = true;
    c.blur_mode = BlurMode::Amount;
    c.aperture = px;
    return c;
}

void set_camera(Scene& s, Vec3 position, Vec3 target) {
    Object& c = *active_camera_object(s);
    c.transform.position = position;
    c.camera.target = target;
}

// ダイアログの文字の既定 (フォントはどの Windows にもある Arial)
TextLook text_look(const char* text) {
    TextLook look;
    look.text.string = text;
    look.text.font = "Arial";
    look.text.size = 360.0f;
    look.text.depth = 70.0f;
    look.bevel.width = 10.0f;
    look.bevel.depth = 10.0f;
    look.bevel.profile = text3d::BevelProfile::Round;
    return look;
}

// 本体のメディアオブジェクトと同じ道で、描く瞬間のシーンにする
Scene frame_of(const Scene& base, double time, const TextLook* look) {
    Scene shown = evaluate_frame(base, time, std::span<const float>{});
    if (look) shown = compose_text_scene(std::move(shown), *look);
    compose_scene_texts(shown, time);
    plugin::DWriteGlyphFactory glyphs{plugin::state().dwrite.Get()};
    PieceCache pieces;
    apply_text_animators(base, time, shown, [&](const Object& o) { return pieces.get(o, glyphs); });  // 文字分解 (M2-84)
    return shown;
}

// 文字 id に、文字アニメ a を足す (エディタの「追加」と同じ。id は振り直す)
TextAnimator& animate_text(Scene& s, const std::string& id, TextAnimator a) {
    a.id = make_unique_id(s, "textanim");
    a.object = id;
    s.text_animators.push_back(std::move(a));
    return s.text_animators.back();
}
// シーンの文字の全部に、同じ文字アニメを 1 つずつ足す
void animate_texts(Scene& s, const TextAnimator& a) {
    for (const Object& o : s.objects) {
        if (o.type == ObjectType::Text) animate_text(s, o.id, a);
    }
}

TestScene make(std::string name, std::string about, Scene scene) {
    TestScene t;
    t.name = std::move(name);
    t.about = std::move(about);
    t.scene = std::move(scene);
    t.quality = t.scene.render.preview;
    return t;
}

// 1. ダイアログの 3D テキスト: ベベル・縁取り 2 本・金 (既定のキーライトとスタジオの環境)
TestScene text_gold() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    TextLook look = text_look("3D");
    look.border_count = 2;
    look.borders[0].width = 14.0f;
    look.borders[0].material = MaterialPreset::BlackPlastic;
    look.borders[1].width = 10.0f;
    look.borders[1].bevel = 3.0f;
    look.borders[1].material = MaterialPreset::RedMetal;
    look.transform.rotation = {-12.0f, 24.0f, 0.0f};
    return make("text_gold", "3Dテキスト: ベベル・縁取り 2 本・金", frame_of(s, 0.0, &look));
}

// 2. 文字の質感の効果: グラデーション・シャイン・発光・模様・縁取りの発光、ブルーム・グリント (ネオンの環境)
TestScene text_effects() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    s.environment.preset = text3d::EnvPreset::Neon;
    s.effects.bloom.intensity = 0.8f;
    s.effects.bloom.threshold = 0.9f;
    s.effects.glint.intensity = 0.6f;
    s.effects.glint.threshold = 1.2f;
    TextLook look = text_look("Ag");
    look.face_material = MaterialPreset::Silver;
    look.side_material = MaterialPreset::Chrome;
    look.gradient.enabled = true;
    look.shine.strength = 1.2f;
    look.shine.position = 0.45f;
    look.glow.strength = 0.35f;
    look.pattern_count = 1;
    look.patterns[0].type = text3d::PatternType::Hairline;
    look.border_count = 1;
    look.borders[0].width = 10.0f;
    look.borders[0].material = MaterialPreset::ColorMetal;
    look.borders[0].color = {0.5f, 0.1f, 0.9f};
    look.borders[0].glow = 0.8f;
    look.transform.rotation = {-8.0f, -18.0f, 0.0f};
    return make("text_effects", "文字の効果: グラデ・シャイン・発光・模様・ブルーム・グリント", frame_of(s, 0.0, &look));
}

// 3. 基本図形 6 種・質感・角の丸み・親子・キー (0.5 秒目)・透ける質感 (奥から重ねる)
TestScene shapes() {
    Scene s = make_default_stage(base_settings());
    Object& box = shape(s, BasicShapeKind::Box, {-400.0f, -170.0f, 0.0f}, MaterialPreset::Chrome);
    box.shape.roundness = 24.0f;
    s.animation.push_back(Track{box.id + ".rotation", {Key(0.0, {0.0f, 0.0f, 0.0f}), Key(1.0, {40.0f, 90.0f, 0.0f})}});
    shape(s, BasicShapeKind::Sphere, {0.0f, -170.0f, 0.0f}, MaterialPreset::Gold);
    shape(s, BasicShapeKind::Cylinder, {400.0f, -170.0f, 0.0f}, MaterialPreset::RedMetal).transform.rotation = {25.0f, 0.0f, 0.0f};
    shape(s, BasicShapeKind::Cone, {-400.0f, 180.0f, 0.0f}, MaterialPreset::BlueMetal).transform.rotation = {-20.0f, 0.0f, 0.0f};
    shape(s, BasicShapeKind::Plane, {0.0f, 180.0f, 0.0f}, MaterialPreset::WhitePlastic).transform.rotation = {0.0f, 35.0f, 0.0f};
    // 円環は回した親 (空のオブジェクト) の子: 親の位置・回転が子に掛かる
    Object parent;
    parent.id = make_unique_id(s, "o");
    parent.name = "親";
    parent.type = ObjectType::Empty;
    parent.transform.position = {400.0f, 180.0f, 0.0f};
    parent.transform.rotation = {0.0f, 0.0f, 30.0f};
    const std::string parent_id = parent.id;
    s.objects.push_back(std::move(parent));
    Object& torus = shape(s, BasicShapeKind::Torus, {0.0f, 0.0f, 0.0f}, MaterialPreset::PinkGold);
    torus.parent = parent_id;
    torus.transform.rotation = {35.0f, 0.0f, 0.0f};
    // 手前のクリスタル (透けて後ろの図形が見える)
    Object& crystal = shape(s, BasicShapeKind::Sphere, {-200.0f, 0.0f, -250.0f}, MaterialPreset::Crystal);
    crystal.shape.size = {260.0f, 260.0f, 260.0f};
    return make("shapes", "基本図形 6 種・親子・キー・クリスタル", frame_of(s, 0.5, nullptr));
}

// 4. ライトと影: ディレクショナル (くっきり)・スポット (拡散あり)・ポイント (影なし・減衰)・環境光・影を受けない物・影だけの壁
TestScene shadows() {
    Scene s = make_default_stage(base_settings());
    set_camera(s, {0.0f, -420.0f, -950.0f}, {0.0f, 60.0f, 150.0f});
    s.environment.intensity = 0.35f;  // 環境の光を弱めて、ライトと影をはっきり見せる
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 150.0f, 100.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {2400.0f, 1600.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    shape(s, BasicShapeKind::Box, {-300.0f, 50.0f, 0.0f}, MaterialPreset::Gold);
    shape(s, BasicShapeKind::Sphere, {0.0f, 50.0f, 150.0f}, MaterialPreset::Silver);
    Object& torus = shape(s, BasicShapeKind::Torus, {300.0f, 30.0f, 0.0f}, MaterialPreset::RedMetal);
    torus.transform.rotation = {0.0f, 30.0f, 0.0f};
    torus.shadow.receive = false;
    Object& wall = shape(s, BasicShapeKind::Plane, {0.0f, -150.0f, 450.0f}, MaterialPreset::WhitePlastic);
    wall.shape.size = {2400.0f, 800.0f, 0.0f};
    wall.shadow.only = true;  // 影だけ (後ろの絵に影を落とす)

    Object& sun = light(s, LightType::Directional, {-500.0f, -700.0f, -300.0f}, {0.0f, 100.0f, 200.0f});
    sun.light.intensity = 1.0f;
    Object& spot = light(s, LightType::Spot, {600.0f, -600.0f, -200.0f}, {200.0f, 150.0f, 100.0f});
    spot.light.color = {1.0f, 0.8f, 0.6f};
    spot.light.cone = 70.0f;
    spot.light.shadow_diffusion = 25.0f;
    spot.light.shadow_darkness = 80.0f;
    Object& point = light(s, LightType::Point, {-150.0f, -150.0f, -350.0f}, {});
    point.light.color = {0.4f, 0.6f, 1.0f};
    point.light.casts_shadows = false;
    point.light.falloff = LightFalloff::Smooth;
    point.light.radius = 200.0f;
    point.light.falloff_distance = 700.0f;
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.2f;
    return make("lights_shadows", "ライトと影: 平行・スポット (拡散)・ポイント・環境光・影だけの壁", frame_of(s, 0.0, nullptr));
}

// 5. 読み込んだモデル: OBJ (+MTL 2 質感)・glTF (埋め込み)・SVG (押し出し・ベベル・穴)・無いファイル (代わりの箱)
TestScene models(const std::string& assets_dir) {
    Scene s = make_default_stage(base_settings());
    Object& gem = model(s, assets_dir, "gem.obj", {-420.0f, -110.0f, 0.0f});
    gem.model.size = 260.0f;
    gem.transform.rotation = {15.0f, 20.0f, 0.0f};
    Object& pyramid = model(s, assets_dir, "pyramid.gltf", {-80.0f, -110.0f, 0.0f});
    pyramid.model.size = 260.0f;
    pyramid.transform.rotation = {-10.0f, 30.0f, 0.0f};
    Object& svg = model(s, assets_dir, "star.svg", {330.0f, -110.0f, 0.0f});
    svg.model.size = 460.0f;
    svg.model.depth = 50.0f;
    svg.bevel.width = 6.0f;
    svg.bevel.depth = 6.0f;
    svg.transform.rotation = {-15.0f, -25.0f, 0.0f};
    model(s, assets_dir, "missing.obj", {0.0f, 200.0f, 0.0f}).model.size = 160.0f;
    return make("models", "モデル: OBJ・glTF・SVG・無いファイルの代わりの箱", frame_of(s, 0.0, nullptr));
}

// 6. カメラの効果: 被写界深度 (奥・手前がぼける)・すき間の陰り (AO)・高品質の縮小 (SSAA 2 倍)
TestScene camera_fx() {
    Scene s = make_default_stage(base_settings());
    set_camera(s, {0.0f, -300.0f, -1100.0f}, {0.0f, 50.0f, 0.0f});
    CameraProps& cam = blur_camera(s, 14.0f);
    cam.focus_range = 40.0f;
    cam.focus_falloff = 300.0f;
    s.effects.ao.strength = 0.9f;
    s.effects.ao.radius = 40.0f;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 150.0f, 200.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {2600.0f, 2400.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    const std::array<MaterialPreset, 5> presets = {MaterialPreset::Gold, MaterialPreset::Silver, MaterialPreset::Copper,
                                                   MaterialPreset::BlueMetal, MaterialPreset::GreenMetal};
    for (int i = 0; i < 5; ++i) {
        const float z = -450.0f + 300.0f * static_cast<float>(i);
        shape(s, BasicShapeKind::Box, {-360.0f + 180.0f * static_cast<float>(i), 50.0f, z}, presets[static_cast<std::size_t>(i)]);
    }
    shape(s, BasicShapeKind::Sphere, {0.0f, 50.0f, -100.0f}, MaterialPreset::WhitePlastic).shape.size = {160.0f, 160.0f, 160.0f};
    TestScene t = make("camera_fx", "被写界深度・AO・SSAA 2 倍", frame_of(s, 0.0, nullptr));
    t.quality.ssaa = 2;
    return t;
}

// 7. エディタの文字アニメの重ね掛け (S5): 範囲 (なめらか)・波・ばらつき・タイプライター (フェード中の半透明の文字)
TestScene text_anims() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    TextAnimator range = make_text_animator(TextAnimKind::Range, "textanim1");
    range.range_start = 0.0f;
    range.range_end = 45.0f;
    range.position = {0.0f, -60.0f, -80.0f};
    range.rotation = {0.0f, 0.0f, -10.0f};
    range.scale = 135.0f;
    s.text_animators.push_back(range);
    TextAnimator wave = make_text_animator(TextAnimKind::Wave, "textanim2");
    wave.position = {0.0f, 30.0f, 0.0f};
    wave.rotation = {20.0f, 0.0f, 0.0f};
    wave.wave_length = 5.0f;
    s.text_animators.push_back(wave);
    TextAnimator scatter = make_text_animator(TextAnimKind::Scatter, "textanim3");
    scatter.position = {0.0f, 0.0f, 60.0f};
    scatter.rotation = {0.0f, 25.0f, 12.0f};
    s.text_animators.push_back(scatter);
    TextAnimator type = make_text_animator(TextAnimKind::Typewriter, "textanim4");
    type.start = 0.0f;
    type.type_speed = 12.0f;
    type.type_fade = 0.1f;
    s.text_animators.push_back(type);
    TextLook look = text_look("ANIMATE");
    look.text.size = 200.0f;
    look.text.depth = 40.0f;
    look.face_material = MaterialPreset::Silver;
    look.border_count = 1;
    look.borders[0].width = 8.0f;
    look.borders[0].material = MaterialPreset::BlueMetal;
    // 0.5 秒目: 6 文字目はフェードの途中 (半透明)、7 文字目はまだ出ていない
    return make("text_anims", "文字アニメ: 範囲・波・ばらつき・タイプライターの重ね掛け", frame_of(s, 0.5, &look));
}

// 8. 押し出し (S6-1): 5 種の形・角の丸め・枠・ベベル・縁取り・面ごとの質感・大きさのキー
TestScene extrudes() {
    Scene s = make_default_stage(base_settings());
    const auto add = [&](ProfileKind kind, Vec3 position, MaterialPreset preset) -> Object& {
        Object& o = golden(s, add_extrude(s, kind));
        o.transform.position = position;
        o.transform.rotation = {-15.0f, 25.0f, 0.0f};
        set_slot_material(s, o, kSlotFront, preset, {1.0f, 1.0f, 1.0f});
        return o;
    };
    // 星: 縁取り 2 本 (銀・金) と、側面だけクロム
    Object& star = add(ProfileKind::Star, {-380.0f, -160.0f, 0.0f}, MaterialPreset::Gold);
    star.extrude.corner = 4.0f;
    for (const float w : {10.0f, 8.0f}) {
        Border b;
        b.width = w;
        b.bevel = 2.0f;
        star.borders.push_back(b);
    }
    set_slot_material(s, star, kSlotSide, MaterialPreset::Chrome, {1.0f, 1.0f, 1.0f});
    set_slot_material(s, star, kSlotBorder, MaterialPreset::Silver, {1.0f, 1.0f, 1.0f});
    set_slot_material(s, star, kSlotBorder + 1, MaterialPreset::Gold, {1.0f, 1.0f, 1.0f});
    // ハート: 大きなベベル・ベベルだけピンクゴールド
    Object& heart = add(ProfileKind::Heart, {0.0f, -160.0f, 0.0f}, MaterialPreset::RedMetal);
    heart.bevel.width = 12.0f;
    heart.bevel.depth = 10.0f;
    set_slot_material(s, heart, kSlotBevel, MaterialPreset::PinkGold, {1.0f, 1.0f, 1.0f});
    // 角丸の額縁 (枠)
    Object& frame = add(ProfileKind::Rectangle, {380.0f, -160.0f, 0.0f}, MaterialPreset::Silver);
    frame.extrude.corner = 30.0f;
    frame.extrude.frame = 28.0f;
    // 6 角形 (大きさのキー: 0.5 秒で 200 → 260)
    Object& hex = add(ProfileKind::Polygon, {-250.0f, 190.0f, 0.0f}, MaterialPreset::BlueMetal);
    hex.extrude.corner = 12.0f;
    s.animation.push_back(Track{hex.id + ".extrude.size", {Key(0.0, {200.0f, 200.0f, 30.0f}), Key(1.0, {320.0f, 320.0f, 90.0f})}});
    // 楕円のリング (前後のベベル)
    Object& ring = add(ProfileKind::Ellipse, {250.0f, 190.0f, 0.0f}, MaterialPreset::Copper);
    ring.extrude.size = {300.0f, 220.0f, 50.0f};
    ring.extrude.frame = 40.0f;
    ring.bevel.sides = text3d::BevelSides::Both;
    ring.bevel.width = 6.0f;
    ring.bevel.depth = 6.0f;
    return make("extrudes", "押し出し 5 種: 角の丸め・枠・ベベル・縁取り・面ごとの質感・大きさのキー", frame_of(s, 0.5, nullptr));
}

// パスの点 (位置・入る / 出るハンドル)。smooth はハンドルがあるとき
PathPoint pt(float x, float y, float ix = 0.0f, float iy = 0.0f, float ox = 0.0f, float oy = 0.0f) {
    return {{x, y}, {ix, iy}, {ox, oy}, ix != 0.0f || iy != 0.0f || ox != 0.0f || oy != 0.0f};
}

// 円 (なめらかな 4 点)
PathContour path_circle(float cx, float cy, float r) {
    const float h = r * 0.5522847f;
    PathContour c;
    c.points = {pt(cx, cy - r, -h, 0.0f, h, 0.0f), pt(cx + r, cy, 0.0f, -h, 0.0f, h), pt(cx, cy + r, h, 0.0f, -h, 0.0f),
                pt(cx - r, cy, 0.0f, h, 0.0f, -h)};
    return c;
}

// 9. パス (S6-2): 描いた輪郭 (直線と曲線)・重なった輪郭の穴・角の丸め・枠・ベベル・縁取り
TestScene paths() {
    Scene s = make_default_stage(base_settings());
    const auto add = [&](ProfilePath path, Vec3 position, MaterialPreset preset) -> Object& {
        Object& o = golden(s, add_extrude(s, ProfileKind::Path));
        o.extrude.path = std::move(path);
        o.transform.position = position;
        o.transform.rotation = {-15.0f, 25.0f, 0.0f};
        set_slot_material(s, o, kSlotFront, preset, {1.0f, 1.0f, 1.0f});
        return o;
    };
    // 初めの形 (盾): 縁取り 1 本 (銀)
    Object& shield = add(default_profile_path(), {-380.0f, -150.0f, 0.0f}, MaterialPreset::Gold);
    Border b;
    b.width = 10.0f;
    b.bevel = 3.0f;
    shield.borders.push_back(b);
    set_slot_material(s, shield, kSlotBorder, MaterialPreset::Silver, {1.0f, 1.0f, 1.0f});
    // 稲妻 (直線だけ): 角の丸め・大きなベベル
    PathContour bolt;
    bolt.points = {pt(30.0f, -140.0f), pt(-70.0f, 20.0f), pt(-5.0f, 20.0f), pt(-40.0f, 140.0f), pt(80.0f, -30.0f), pt(10.0f, -30.0f),
                   pt(60.0f, -140.0f)};
    Object& lightning = add({bolt}, {0.0f, -150.0f, 0.0f}, MaterialPreset::Chrome);
    lightning.extrude.corner = 4.0f;
    lightning.bevel.width = 8.0f;
    lightning.bevel.depth = 8.0f;
    // 円 3 つ (重なった所は穴): 外の円 + 中の円 = リング、横にはみ出した円で欠ける
    Object& rings = add({path_circle(0.0f, 0.0f, 130.0f), path_circle(0.0f, 0.0f, 80.0f), path_circle(110.0f, -60.0f, 45.0f)},
                        {380.0f, -150.0f, 0.0f}, MaterialPreset::Copper);
    rings.bevel.sides = text3d::BevelSides::Both;
    // しずく (曲線と 1 つの角): 枠
    PathContour drop;
    drop.points = {pt(0.0f, -150.0f), pt(100.0f, 40.0f, 0.0f, -70.0f, 0.0f, 60.0f), pt(0.0f, 130.0f, 60.0f, 0.0f, -60.0f, 0.0f),
                   pt(-100.0f, 40.0f, 0.0f, 60.0f, 0.0f, -70.0f)};
    Object& frame = add({drop}, {-200.0f, 190.0f, 0.0f}, MaterialPreset::BlueMetal);
    frame.extrude.frame = 24.0f;
    frame.extrude.corner = 6.0f;
    // 原点から離れた所に描いた四角 (原点のまわりに回す: 位置は原点のまま)
    PathContour sq;
    sq.points = {pt(60.0f, -80.0f), pt(260.0f, -80.0f), pt(260.0f, 80.0f), pt(60.0f, 80.0f)};
    Object& off = add({sq}, {150.0f, 190.0f, 0.0f}, MaterialPreset::RedMetal);
    off.extrude.corner = 20.0f;
    return make("paths", "パス: 直線と曲線・重なった輪郭の穴・角の丸め・枠・ベベル・縁取り・原点から離れた形", frame_of(s, 0.0, nullptr));
}

// 10. 回転体 (S6-3): 開いた線 (両面)・閉じた輪郭・切り口のふた・平らな面 (分割が少ない)・角度のキー
TestScene revolves() {
    Scene s = make_default_stage(base_settings());
    const auto add = [&](ProfilePath path, Vec3 position, Vec3 rotation, MaterialPreset preset) -> Object& {
        Object& o = golden(s, add_revolve(s));
        if (!path.empty()) o.revolve.path = std::move(path);
        o.transform.position = position;
        o.transform.rotation = rotation;
        set_slot_material(s, o, kSlotFront, preset, {1.0f, 1.0f, 1.0f});
        return o;
    };
    const auto open = [](PathContour c) {
        c.closed = false;
        return c;
    };
    // 初めの断面 (つぼ、開いた線): 上から少しのぞき (X の正の回転で上が手前へ)、裏 (内側) は銀
    Object& vase = add({}, {-470.0f, -110.0f, 0.0f}, {25.0f, 0.0f, 0.0f}, MaterialPreset::Gold);
    vase.transform.scale = {0.85f, 0.85f, 0.85f};
    set_slot_material(s, vase, kSlotBack, MaterialPreset::Silver, {1.0f, 1.0f, 1.0f});
    // 軸から離した円 (閉じた輪郭) = トーラス
    add({path_circle(80.0f, 0.0f, 28.0f)}, {-150.0f, -170.0f, 0.0f}, {-60.0f, 0.0f, 0.0f}, MaterialPreset::Silver);
    // 閉じた輪郭を 270 度 (切り口のふたはクロム)。欠けた 90 度が手前に来るよう Y に回す
    PathContour dome;
    dome.points = {pt(0.0f, -110.0f), pt(60.0f, -110.0f, 0.0f, 0.0f, 50.0f, 0.0f), pt(110.0f, 0.0f, 0.0f, -60.0f, 0.0f, 50.0f),
                   pt(60.0f, 100.0f), pt(0.0f, 100.0f)};
    Object& cut = add({dome}, {160.0f, -130.0f, 0.0f}, {20.0f, 120.0f, 0.0f}, MaterialPreset::Copper);
    cut.revolve.angle = 270.0f;
    set_slot_material(s, cut, kSlotSide, MaterialPreset::Chrome, {1.0f, 1.0f, 1.0f});
    // 宝石 (直線の閉じた輪郭・分割 8 = 平らな面)
    PathContour gem;
    gem.points = {pt(0.0f, -55.0f), pt(70.0f, -55.0f), pt(105.0f, -15.0f), pt(0.0f, 95.0f)};
    Object& jewel = add({gem}, {470.0f, -140.0f, 0.0f}, {25.0f, 10.0f, 0.0f}, MaterialPreset::RedMetal);
    jewel.revolve.segments = 8;
    // グラス (開いた線: 口 → 脚 → 台)。角度のキー: 1 秒で 0 → 360 (0.5 秒 = 180 度)。欠けた半分を手前に向け、裏 (内側の青) を見せる
    PathContour glass = open({});
    glass.points = {pt(80.0f, -130.0f), pt(8.0f, 0.0f, 70.0f, -30.0f), pt(8.0f, 90.0f), pt(70.0f, 120.0f, -40.0f, -10.0f),
                    pt(0.0f, 120.0f)};
    Object& wine = add({glass}, {-200.0f, 200.0f, 0.0f}, {15.0f, 180.0f, 0.0f}, MaterialPreset::Chrome);
    set_slot_material(s, wine, kSlotBack, MaterialPreset::BlueMetal, {1.0f, 1.0f, 1.0f});
    s.animation.push_back(Track{wine.id + ".revolve.angle", {Key(0.0, {0.0f}), Key(1.0, {360.0f})}});
    // こま (なめらかな閉じた輪郭・分割 10 = 平らな面と、断面の角)
    PathContour top;
    top.points = {pt(0.0f, -110.0f), pt(14.0f, -110.0f), pt(14.0f, -40.0f), pt(120.0f, 0.0f, 0.0f, -30.0f, 0.0f, 20.0f),
                  pt(0.0f, 90.0f, 60.0f, -10.0f, 0.0f, 0.0f)};
    Object& koma = add({top}, {220.0f, 200.0f, 0.0f}, {20.0f, 0.0f, 0.0f}, MaterialPreset::GreenMetal);
    koma.revolve.segments = 10;
    return make("revolves", "回転体: 開いた線 (表と裏)・閉じた輪郭・270 度の切り口・平らな面 (分割 8・10)・角度のキー", frame_of(s, 0.5, nullptr));
}

// 11. スイープ (S6-4): 曲線のレールの管・角のある閉じたレール (額縁)・開いた断面のねじり (帯の表と裏)・範囲のキー・
//     終わりの大きさ (先細り)・閉じたレールと半円の断面
TestScene sweeps() {
    Scene s = make_default_stage(base_settings());
    const auto add = [&](ProfilePath section, ProfilePath rail, Vec3 position, Vec3 rotation, MaterialPreset preset) -> Object& {
        Object& o = golden(s, add_sweep(s));
        if (!section.empty()) o.sweep.section = std::move(section);
        if (!rail.empty()) o.sweep.rail = std::move(rail);
        o.transform.position = position;
        o.transform.rotation = rotation;
        set_slot_material(s, o, kSlotFront, preset, {1.0f, 1.0f, 1.0f});
        return o;
    };
    const auto open = [](PathContour c) {
        c.closed = false;
        return c;
    };
    const auto rect = [](float x0, float y0, float x1, float y1) {
        PathContour c;
        c.points = {pt(x0, y0), pt(x1, y0), pt(x1, y1), pt(x0, y1)};
        return c;
    };
    // 初めのスイープ (円の断面・S 字のレール): 少し上からのぞく。小さくして左上へ
    Object& tube = add({}, {}, {-380.0f, -190.0f, 0.0f}, {-20.0f, 0.0f, 0.0f}, MaterialPreset::Gold);
    tube.transform.scale = {0.7f, 0.7f, 0.7f};
    // 角のある閉じたレール (正方形) と四角の断面 = 額縁 (角は二等分で折る)。断面の上に段を付ける
    PathContour frame_sec;
    frame_sec.points = {pt(-18.0f, -10.0f), pt(-6.0f, -10.0f), pt(-6.0f, -20.0f), pt(18.0f, -20.0f), pt(18.0f, 12.0f), pt(-18.0f, 12.0f)};
    PathContour square = rect(-110.0f, -110.0f, 110.0f, 110.0f);
    add({frame_sec}, {square}, {300.0f, -170.0f, 0.0f}, {-25.0f, 20.0f, 0.0f}, MaterialPreset::Chrome);
    // 開いた断面 (平らな線) を 180 度ねじった帯: 表は金、裏は青
    Object& ribbon = add({open(PathContour{{pt(-34.0f, 0.0f), pt(34.0f, 0.0f)}})}, {open(PathContour{{pt(-240.0f, 0.0f), pt(240.0f, 0.0f)}})},
                         {-40.0f, 40.0f, 0.0f}, {-10.0f, 0.0f, 0.0f}, MaterialPreset::Gold);
    ribbon.sweep.twist = 180.0f;
    set_slot_material(s, ribbon, kSlotBack, MaterialPreset::BlueMetal, {1.0f, 1.0f, 1.0f});
    // 範囲のキー: うずまきのレールを 1 秒で 0 → 100% 伸ばす (0.5 秒 = 半分)。切り口はクロム
    PathContour spiral = open({});
    spiral.points = {pt(0.0f, -110.0f, 0.0f, 0.0f, 80.0f, 0.0f), pt(100.0f, 0.0f, 0.0f, -70.0f, 0.0f, 70.0f),
                     pt(0.0f, 80.0f, 55.0f, 0.0f, -55.0f, 0.0f), pt(-70.0f, 0.0f, 0.0f, 45.0f, 0.0f, -45.0f),
                     pt(0.0f, -50.0f, -30.0f, 0.0f, 30.0f, 0.0f), pt(40.0f, 0.0f, 0.0f, -25.0f, 0.0f, 0.0f)};
    Object& grow = add({path_circle(0.0f, 0.0f, 12.0f)}, {spiral}, {-460.0f, 200.0f, 0.0f}, {-15.0f, 0.0f, 0.0f}, MaterialPreset::RedMetal);
    set_slot_material(s, grow, kSlotSide, MaterialPreset::Chrome, {1.0f, 1.0f, 1.0f});
    s.animation.push_back(Track{grow.id + ".sweep.end", {Key(0.0, {0.0f}), Key(1.0, {100.0f})}});
    // 終わりの大きさ 10% (先細りの角): 星の形の断面を弧に沿わせ、少しねじる
    PathContour star;
    for (int i = 0; i < 10; ++i) {
        const float a = static_cast<float>(i) * 3.14159265f / 5.0f;
        const float r = i % 2 == 0 ? 46.0f : 20.0f;
        star.points.push_back(pt(std::sin(a) * r, -std::cos(a) * r));
    }
    PathContour arc = open({});
    arc.points = {pt(-120.0f, 60.0f, 0.0f, 0.0f, 0.0f, -110.0f), pt(120.0f, 40.0f, -40.0f, -150.0f, 0.0f, 0.0f)};
    Object& horn = add({star}, {arc}, {170.0f, 210.0f, 0.0f}, {-10.0f, 0.0f, 0.0f}, MaterialPreset::PinkGold);
    horn.sweep.scale = 10.0f;
    horn.sweep.twist = 90.0f;
    // 閉じた円のレールと半円の断面 (上 = 手前へふくらむ): 平らな背の輪
    const float h = 26.0f * 0.5522847f;
    PathContour dome;
    dome.points = {pt(-26.0f, 6.0f), pt(-26.0f, 0.0f, 0.0f, 0.0f, 0.0f, -h), pt(0.0f, -26.0f, -h, 0.0f, h, 0.0f),
                   pt(26.0f, 0.0f, 0.0f, -h, 0.0f, 0.0f), pt(26.0f, 6.0f)};
    add({dome}, {path_circle(0.0f, 0.0f, 90.0f)}, {480.0f, 190.0f, 0.0f}, {-30.0f, -20.0f, 0.0f}, MaterialPreset::GreenMetal);
    return make("sweeps", "スイープ: 管・角のある額縁・ねじった帯 (表と裏)・範囲のキー・先細り・半円の断面の輪", frame_of(s, 0.5, nullptr));
}

// 12. 変形 (S6-5): ダイアログの文字のアーチ (曲げ)・ねじった柱・曲げて輪にした棒・先細りの円柱・波打つ板 (位相のキー)・
//     重ねる順 (ねじり → 曲げ)。平行ライトの影 (影だけの床) で影にも変形が掛かるか見る
TestScene deforms() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    TextLook look = text_look("ARCH");
    look.text.size = 220.0f;
    look.text.depth = 40.0f;
    look.bevel.width = 6.0f;
    look.bevel.depth = 6.0f;
    look.border_count = 1;
    look.borders[0].width = 8.0f;
    look.borders[0].material = MaterialPreset::Silver;
    look.transform.position = {0.0f, -200.0f, 0.0f};
    const auto add_deform = [](Object& o, DeformType type, DeformAxis axis, float amount, float base) -> Deformer& {
        Deformer d = make_deformer(type);
        d.id = next_deformer_id(o.deforms);
        d.axis = axis;
        d.amount = amount;
        d.base = base;
        o.deforms.push_back(std::move(d));
        return o.deforms.back();
    };
    // アーチ: 両端が下がる (向き 0 = 上なので負の角度)
    add_deform(object(s, kTextObjectId), DeformType::Bend, DeformAxis::X, -70.0f, 50.0f);
    // ねじった柱 (軸 Y・180 度)
    Object& column = shape(s, BasicShapeKind::Box, {-500.0f, 150.0f, 0.0f}, MaterialPreset::Gold);
    column.shape.size = {70.0f, 300.0f, 70.0f};
    column.transform.rotation = {15.0f, 20.0f, 0.0f};
    add_deform(column, DeformType::Twist, DeformAxis::Y, 180.0f, 50.0f);
    // 曲げて輪にした棒 (360 度。向き 90 = 奥へ曲げて、上から見る)
    Object& ring = shape(s, BasicShapeKind::Box, {-250.0f, 150.0f, 0.0f}, MaterialPreset::Chrome);
    ring.shape.size = {520.0f, 24.0f, 24.0f};
    ring.transform.rotation = {35.0f, 0.0f, 0.0f};
    add_deform(ring, DeformType::Bend, DeformAxis::X, 360.0f, 50.0f).direction = 90.0f;
    // 先細りの円柱 (軸 Y・基点 = 下 → 上が細い)
    Object& cone = shape(s, BasicShapeKind::Cylinder, {-20.0f, 150.0f, 0.0f}, MaterialPreset::RedMetal);
    cone.shape.size = {150.0f, 260.0f, 150.0f};
    cone.transform.rotation = {15.0f, 0.0f, 0.0f};
    add_deform(cone, DeformType::Taper, DeformAxis::Y, 85.0f, 100.0f);
    // 波打つ板 (奥へ。位相のキー: 1 秒で 0 → 360 度、0.5 秒 = 180 度)
    Object& flag = shape(s, BasicShapeKind::Box, {250.0f, 140.0f, 0.0f}, MaterialPreset::BlueMetal);
    flag.shape.size = {300.0f, 160.0f, 6.0f};
    flag.transform.rotation = {35.0f, -25.0f, 0.0f};
    Deformer& wave = add_deform(flag, DeformType::Wave, DeformAxis::X, 22.0f, 0.0f);
    wave.wavelength = 150.0f;
    wave.direction = 90.0f;
    s.animation.push_back(Track{flag.id + ".deform." + wave.id + ".phase", {Key(0.0, {0.0f}), Key(1.0, {360.0f})}});
    // 重ねる順: ねじってから曲げる
    Object& twisted = shape(s, BasicShapeKind::Box, {500.0f, 150.0f, 0.0f}, MaterialPreset::PinkGold);
    twisted.shape.size = {240.0f, 50.0f, 20.0f};
    add_deform(twisted, DeformType::Twist, DeformAxis::X, 180.0f, 0.0f);
    add_deform(twisted, DeformType::Bend, DeformAxis::X, 120.0f, 50.0f);
    // 影だけの床と平行ライト (影の変形を見る)
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 330.0f, 100.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {2400.0f, 1600.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    floor.shadow.only = true;
    light(s, LightType::Directional, {-300.0f, -800.0f, -400.0f}, {0.0f, 150.0f, 100.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    return make("deforms", "変形: アーチ (文字)・ねじり・360 度の曲げ・先細り・波打ち (位相のキー)・ねじり → 曲げ・影", frame_of(s, 0.5, &look));
}

// 13. くり抜き・合体 (S6-6): ダイアログの文字に斜めの溝 (切り口は赤)・球と円柱の合体・2 本の穴・箱と球の重なり・
//     曲げた円柱でくり抜いた曲がった溝 (変形は形に焼き込む)。平行ライトの影 (影だけの床)
TestScene booleans() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    TextLook look = text_look("CUT");
    look.text.size = 200.0f;
    look.text.depth = 60.0f;
    look.bevel.width = 5.0f;
    look.bevel.depth = 5.0f;
    look.border_count = 1;
    look.borders[0].width = 8.0f;
    look.borders[0].material = MaterialPreset::Silver;
    look.transform.position = {-330.0f, -150.0f, 0.0f};
    look.transform.rotation = {0.0f, -20.0f, 0.0f};
    // くり抜き・合体のグループ (原点に置いて回すだけ。中身はグループの座標)
    const auto group = [&s](Vec3 position, Vec3 rotation) {
        const std::string id = add_boolean_group(s);
        Object& g = object(s, id);
        g.transform.position = position;
        g.transform.rotation = rotation;
        return id;
    };
    const auto member = [&s](const std::string& gid, BasicShapeKind kind, Vec3 position, Vec3 size, MaterialPreset preset,
                             BooleanOp op) -> Object& {
        Object& o = shape(s, kind, position, preset);
        o.shape.size = size;
        o.parent = gid;
        o.boolean_op = op;
        return o;
    };
    // 文字から斜めの板を引く: 前の面に溝 (溝の壁は板の質感 = 赤)
    {
        const std::string gid = group({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
        object(s, kTextObjectId).parent = gid;
        Object& slab = member(gid, BasicShapeKind::Box, {-330.0f, -150.0f, -40.0f}, {700.0f, 36.0f, 60.0f},
                              MaterialPreset::RedMetal, BooleanOp::Subtract);
        slab.transform.rotation = {0.0f, -20.0f, -12.0f};
    }
    // 球と横の円柱の合体
    {
        const std::string gid = group({330.0f, -150.0f, 0.0f}, {-20.0f, 25.0f, 0.0f});
        member(gid, BasicShapeKind::Sphere, {0.0f, 0.0f, 0.0f}, {200.0f, 200.0f, 200.0f}, MaterialPreset::PinkGold,
               BooleanOp::Subtract);
        Object& bar = member(gid, BasicShapeKind::Cylinder, {0.0f, 0.0f, 0.0f}, {90.0f, 380.0f, 90.0f},
                             MaterialPreset::Silver, BooleanOp::Union);
        bar.transform.rotation = {0.0f, 0.0f, 90.0f};
    }
    // 箱に 2 本の穴 (奥へ・横へ)。穴の壁はクロム
    {
        const std::string gid = group({-430.0f, 170.0f, 0.0f}, {-25.0f, 35.0f, 0.0f});
        member(gid, BasicShapeKind::Box, {0.0f, 0.0f, 0.0f}, {200.0f, 200.0f, 200.0f}, MaterialPreset::Gold,
               BooleanOp::Subtract);
        Object& a = member(gid, BasicShapeKind::Cylinder, {0.0f, 0.0f, 0.0f}, {110.0f, 300.0f, 110.0f},
                           MaterialPreset::Chrome, BooleanOp::Subtract);
        a.transform.rotation = {90.0f, 0.0f, 0.0f};
        Object& b = member(gid, BasicShapeKind::Cylinder, {0.0f, 40.0f, 0.0f}, {70.0f, 300.0f, 70.0f},
                           MaterialPreset::Chrome, BooleanOp::Subtract);
        b.transform.rotation = {0.0f, 0.0f, 90.0f};
    }
    // 箱と球の重なり (角の丸い箱)
    {
        const std::string gid = group({0.0f, 170.0f, 0.0f}, {-25.0f, 35.0f, 0.0f});
        member(gid, BasicShapeKind::Box, {0.0f, 0.0f, 0.0f}, {200.0f, 200.0f, 200.0f}, MaterialPreset::BlueMetal,
               BooleanOp::Subtract);
        member(gid, BasicShapeKind::Sphere, {0.0f, 0.0f, 0.0f}, {270.0f, 270.0f, 270.0f}, MaterialPreset::GreenMetal,
               BooleanOp::Intersect);
    }
    // 曲げた円柱で板をくり抜く (曲がった溝)
    {
        const std::string gid = group({430.0f, 170.0f, 0.0f}, {-35.0f, 20.0f, 0.0f});
        member(gid, BasicShapeKind::Box, {0.0f, 0.0f, 0.0f}, {280.0f, 200.0f, 80.0f}, MaterialPreset::WhitePlastic,
               BooleanOp::Subtract);
        Object& rod = member(gid, BasicShapeKind::Cylinder, {0.0f, 0.0f, -40.0f}, {50.0f, 300.0f, 50.0f},
                             MaterialPreset::Gold, BooleanOp::Subtract);
        Deformer d = make_deformer(DeformType::Bend);
        d.id = "d1";
        d.axis = DeformAxis::Y;
        d.amount = 120.0f;
        d.direction = 0.0f;
        rod.deforms.push_back(d);
    }
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 330.0f, 100.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {2400.0f, 1600.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    floor.shadow.only = true;
    light(s, LightType::Directional, {-300.0f, -800.0f, -400.0f}, {0.0f, 150.0f, 100.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    return make("booleans", "くり抜き・合体: 文字の溝 (切り口は赤)・球と円柱の合体・2 本の穴・箱と球の重なり・曲げた円柱の溝・影",
                frame_of(s, 0.0, &look));
}

// 14. スイープの断面「円」と端を丸める (M2-7): 円の断面の S 字 (端は半球)・平らな切り口との比べ・
//     範囲で切って先細りにした管の丸い頭・四角の断面の丸い頭
TestScene sweep_round() {
    Scene s = make_default_stage(base_settings());
    const auto add = [&](Vec3 position, Vec3 rotation, MaterialPreset preset) -> Object& {
        Object& o = golden(s, add_sweep(s));
        o.transform.position = position;
        o.transform.rotation = rotation;
        set_slot_material(s, o, kSlotFront, preset, {1.0f, 1.0f, 1.0f});
        return o;
    };
    // 上の左: 円の断面 (半径 30) の S 字・端を丸める (カプセルの形)。上の右: 同じで平らな切り口 (クロム)
    Object& rope = add({-300.0f, -170.0f, 0.0f}, {-25.0f, 0.0f, 0.0f}, MaterialPreset::Gold);
    rope.sweep.section_kind = SweepSectionKind::Circle;
    rope.sweep.radius = 30.0f;
    rope.sweep.round_ends = true;
    rope.transform.scale = {0.8f, 0.8f, 0.8f};
    Object& cut = add({300.0f, -170.0f, 0.0f}, {-25.0f, 0.0f, 0.0f}, MaterialPreset::Gold);
    cut.sweep.section_kind = SweepSectionKind::Circle;
    cut.sweep.radius = 30.0f;
    cut.transform.scale = {0.8f, 0.8f, 0.8f};
    set_slot_material(s, cut, kSlotSide, MaterialPreset::Chrome, {1.0f, 1.0f, 1.0f});
    // 下の左: 範囲で切って (15〜80%) 先細り (終わり 40%) にした管の丸い頭。斜め横から
    Object& taper = add({-300.0f, 190.0f, 0.0f}, {-20.0f, 40.0f, 0.0f}, MaterialPreset::RedMetal);
    taper.sweep.section_kind = SweepSectionKind::Circle;
    taper.sweep.radius = 36.0f;
    taper.sweep.start = 15.0f;
    taper.sweep.end = 80.0f;
    taper.sweep.scale = 40.0f;
    taper.sweep.round_ends = true;
    // 下の右: 四角の断面 (描いたパス) の丸い頭 (断面を縮めながら閉じる)
    Object& bar = add({300.0f, 190.0f, 0.0f}, {-30.0f, -35.0f, 0.0f}, MaterialPreset::PinkGold);
    PathContour sq;
    sq.points = {pt(-28.0f, -28.0f), pt(28.0f, -28.0f), pt(28.0f, 28.0f), pt(-28.0f, 28.0f)};
    bar.sweep.section = {sq};
    PathContour straight;
    straight.closed = false;
    straight.points = {pt(-170.0f, 0.0f), pt(170.0f, 0.0f)};
    bar.sweep.rail = {straight};
    bar.sweep.round_ends = true;
    return make("sweep_round", "スイープの断面「円」と端を丸める: 半球の頭の S 字・平らな切り口・先細りの丸い頭・四角の断面の丸い頭",
                frame_of(s, 0.0, nullptr));
}

// 15. 質感ごとに描き分ける (M1-2): 半透明 (不透明度 0.4 の箱の奥に金の球)・両面 (手前の開いた箱: 両面は内側が見え、片面は見えない)・
//     切り抜き (しきい値未満の赤い箱は見えず影も落とさない)・スペキュラー (1 と 0)・側面だけ半透明の押し出し (枠ごとの描き分け)・
//     屈折の強さ (1 と 0 のクリスタル)・質感 40 個のモデル (37 個目以降も自分の色)・両面の半透明の球
TestScene materials_basic(const std::string& assets_dir) {
    Scene s = make_default_stage(base_settings());
    const auto mat = [&s](const std::string& id) -> Material& {
        for (Material& m : s.materials) {
            if (m.id == id) return m;
        }
        throw std::runtime_error("見た目のテスト: 質感が無い: " + id);
    };
    // 上の段: 不透明度 0.4 の箱の奥に金の球
    shape(s, BasicShapeKind::Sphere, {-450.0f, -180.0f, 150.0f}, MaterialPreset::Gold).shape.size = {130.0f, 130.0f, 130.0f};
    Object& glass_box = shape(s, BasicShapeKind::Box, {-480.0f, -180.0f, -60.0f}, MaterialPreset::WhitePlastic);
    glass_box.transform.rotation = {-20.0f, 30.0f, 0.0f};
    glass_box.shape.size = {110.0f, 110.0f, 110.0f};
    Material& glass = mat(glass_box.materials.front);
    glass.alpha_mode = AlphaMode::Blend;
    glass.opacity = 0.4f;
    // 手前の開いた箱 (左: 両面で内側が見える、右: 片面なので内側が見えない)
    for (const bool both : {true, false}) {
        Object& box = model(s, assets_dir, "open_box.obj", {both ? -290.0f : -110.0f, -180.0f, 0.0f});
        box.model.size = 140.0f;
        box.transform.rotation = {-25.0f, 25.0f, 0.0f};
        mat(box.model.materials.front()).double_sided = both;
    }
    // 切り抜き: 不透明度 0.3 < しきい値 0.5 の赤い箱 (見えない・影も無い) の奥に銀の球
    shape(s, BasicShapeKind::Sphere, {110.0f, -180.0f, 100.0f}, MaterialPreset::Silver).shape.size = {140.0f, 140.0f, 140.0f};
    Object& cut_box = shape(s, BasicShapeKind::Box, {110.0f, -180.0f, -80.0f}, MaterialPreset::RedMetal);
    cut_box.shape.size = {130.0f, 130.0f, 130.0f};
    Material& cut = mat(cut_box.materials.front);
    cut.alpha_mode = AlphaMode::Mask;
    cut.opacity = 0.3f;
    // スペキュラー 1 と 0 (黒いプラスチック)
    for (const float spec : {1.0f, 0.0f}) {
        Object& ball = shape(s, BasicShapeKind::Sphere, {spec > 0.5f ? 320.0f : 490.0f, -180.0f, 0.0f}, MaterialPreset::BlackPlastic);
        ball.shape.size = {130.0f, 130.0f, 130.0f};
        mat(ball.materials.front).specular = spec;
    }
    // 下の段: 側面だけ半透明の星の押し出し (前面は金・ベベルは赤)
    Object& star = golden(s, add_extrude(s, ProfileKind::Star));
    star.transform.position = {-460.0f, 190.0f, 0.0f};
    star.transform.rotation = {-15.0f, 25.0f, 0.0f};
    star.extrude.size = {220.0f, 220.0f, 70.0f};
    star.bevel.width = 8.0f;
    star.bevel.depth = 8.0f;
    set_slot_material(s, star, kSlotFront, MaterialPreset::Gold, {1.0f, 1.0f, 1.0f});
    set_slot_material(s, star, kSlotBevel, MaterialPreset::RedMetal, {1.0f, 1.0f, 1.0f});
    set_slot_material(s, star, kSlotSide, MaterialPreset::WhitePlastic, {1.0f, 1.0f, 1.0f});
    Material& side = mat(star.materials.side);
    side.alpha_mode = AlphaMode::Blend;
    side.opacity = 0.35f;
    // 屈折の強さ 1 と 0 のクリスタル
    for (const float refr : {1.0f, 0.0f}) {
        Object& ball = shape(s, BasicShapeKind::Sphere, {refr > 0.5f ? -240.0f : -90.0f, 190.0f, 0.0f}, MaterialPreset::Crystal);
        ball.shape.size = {130.0f, 130.0f, 130.0f};
        mat(ball.materials.front).refraction = refr;
    }
    // 質感 40 個のモデル
    Object& tiles = model(s, assets_dir, "many_materials.obj", {160.0f, 190.0f, 0.0f});
    tiles.model.size = 300.0f;
    tiles.transform.rotation = {-15.0f, 20.0f, 0.0f};
    // 両面の半透明の球 (奥の面も透けて見える)
    Object& bubble = shape(s, BasicShapeKind::Sphere, {450.0f, 190.0f, 0.0f}, MaterialPreset::WhitePlastic);
    bubble.shape.size = {170.0f, 170.0f, 170.0f};
    Material& b = mat(bubble.materials.front);
    b.base_color = {0.1f, 0.35f, 0.9f};
    b.roughness = 0.1f;
    b.alpha_mode = AlphaMode::Blend;
    b.opacity = 0.4f;
    b.double_sided = true;
    // 影 (切り抜きの箱は影を落とさない)
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 330.0f, 100.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {2600.0f, 1600.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    floor.shadow.only = true;
    light(s, LightType::Directional, {-300.0f, -800.0f, -400.0f}, {0.0f, 150.0f, 100.0f}).light.intensity = 0.6f;
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    return make("materials_basic",
                "質感の描き分け: 半透明・両面 (開いた箱の内側)・切り抜き (見えず影も無い)・スペキュラー 1/0・側面だけ半透明・"
                "屈折の強さ 1/0・質感 40 個のモデル・両面の半透明",
                frame_of(s, 0.0, nullptr));
}

// 16. 縁取りの背面のベベル (M2-8): ベベルが前後なら縁取りも背面を削る。後ろから見た星・ハートと、前面だけの比べ
TestScene border_back() {
    Scene s = make_default_stage(base_settings());
    const auto add = [&](ProfileKind kind, Vec3 position, Vec3 rotation, text3d::BevelSides sides) -> Object& {
        Object& o = golden(s, add_extrude(s, kind));
        o.transform.position = position;
        o.transform.rotation = rotation;
        o.extrude.size = {240.0f, 240.0f, 40.0f};
        o.bevel.sides = sides;
        o.bevel.width = 6.0f;
        o.bevel.depth = 6.0f;
        for (const float w : {12.0f, 10.0f}) {
            Border b;
            b.width = w;
            b.bevel = 4.0f;
            o.borders.push_back(b);
        }
        set_slot_material(s, o, kSlotFront, MaterialPreset::Gold, {1.0f, 1.0f, 1.0f});
        set_slot_material(s, o, kSlotBorder, MaterialPreset::Silver, {1.0f, 1.0f, 1.0f});
        set_slot_material(s, o, kSlotBorder + 1, MaterialPreset::Copper, {1.0f, 1.0f, 1.0f});
        return o;
    };
    // 上: 後ろから見る (左 = 前面だけ、右 = 前後。右だけ縁取りの背面の角が削れる)
    add(ProfileKind::Star, {-300.0f, -150.0f, 0.0f}, {-20.0f, 160.0f, 0.0f}, text3d::BevelSides::Front);
    add(ProfileKind::Star, {300.0f, -150.0f, 0.0f}, {-20.0f, 160.0f, 0.0f}, text3d::BevelSides::Both);
    // 下: 斜め横から見るハート (前後)
    add(ProfileKind::Heart, {-300.0f, 180.0f, 0.0f}, {20.0f, 115.0f, 0.0f}, text3d::BevelSides::Both);
    add(ProfileKind::Heart, {300.0f, 180.0f, 0.0f}, {20.0f, -65.0f, 0.0f}, text3d::BevelSides::Both);
    return make("border_back", "縁取りの背面のベベル: 後ろから見た星 (前面だけ / 前後)・斜めのハート (前後)", frame_of(s, 0.0, nullptr));
}

// 17. 質感の窓のプレビュー (M1-3): 右の設定のプレビューの「文字」の形 (Aa・ベベル付き) が収まって描ける。
// サムネイルの球・箱も同じシーンの作り方 (make_material_preview_scene)。絵は正方形なので横は余る
TestScene material_preview() {
    Scene src = make_default_stage(base_settings());
    Material m = make_preset_material("m1", MaterialPreset::Gold, 1.0f, {1.0f, 1.0f, 1.0f});
    m.name = "金";
    const Scene s = make_material_preview_scene(src, m, PreviewShape::Text, "Arial");
    return make("material_preview", "質感のプレビュー: 文字 (Aa・ベベル) の形が真ん中に収まる", s);
}

// 18. カット (M2-5): 0.75 秒の絵。0.5 秒で終わる箱は出ない・0.5 秒から出る球は出る・分割した円柱は後ろのコピーだけ。
//     描画カメラ (正面) は 0.5 秒まで、0.5 秒からは斜め上のカメラ (範囲の中のカメラに切り替わる)
TestScene cuts() {
    Scene s = make_default_stage(base_settings());
    Object& box = shape(s, BasicShapeKind::Box, {-250.0f, 0.0f, 0.0f}, MaterialPreset::RedMetal);
    box.shape.size = {160.0f, 160.0f, 160.0f};
    box.time_out = 0.5f;
    Object& ball = shape(s, BasicShapeKind::Sphere, {0.0f, 0.0f, 0.0f}, MaterialPreset::Gold);
    ball.shape.size = {200.0f, 200.0f, 200.0f};
    ball.time_in = 0.5f;
    Object& pole = shape(s, BasicShapeKind::Cylinder, {250.0f, 0.0f, 0.0f}, MaterialPreset::Silver);
    pole.shape.size = {120.0f, 260.0f, 120.0f};
    const std::string pole_id = pole.id;
    // 分割: 前は 0.6 秒まで (青)、後ろのコピーは 0.6 秒から (金のまま。0.75 秒ではこちらだけ)
    const std::string copy = split_object(s, pole_id, 0.6);
    set_slot_material(s, object(s, pole_id), kSlotFront, MaterialPreset::BlueMetal, {1.0f, 1.0f, 1.0f});
    object(s, copy).transform.rotation = {0.0f, 0.0f, 20.0f};
    // カメラ: 描画カメラ c1 (正面) は 0.5 秒まで。0.5 秒からは斜め上のカメラ
    active_camera_object(s)->time_out = 0.5f;
    Camera high;
    high.position = {500.0f, -700.0f, -900.0f};
    const std::string c2 = add_camera(s, high, false);
    object(s, c2).time_in = 0.5f;
    return make("cuts", "カット: 範囲の外の箱は出ない・範囲の中の球・分割した後ろの円柱・範囲でカメラを切り替える", frame_of(s, 0.75, nullptr));
}

// 19. 注視点を向けないカメラ (M2-1c): 「注視点を向ける」をオフにして、回転のキーで向きを変える。
//     0.5 秒の絵 (回転は 0 秒 (0, 0, 0) → 1 秒 (-20, 50, 0) の間)。右下 (Y は下が正) を向くので、箱・球・円柱は画面の上・左寄りに写る
TestScene camera_free() {
    Scene s = make_default_stage(base_settings());
    Object& box = shape(s, BasicShapeKind::Box, {-300.0f, 0.0f, 0.0f}, MaterialPreset::RedMetal);
    box.shape.size = {160.0f, 160.0f, 160.0f};
    Object& ball = shape(s, BasicShapeKind::Sphere, {0.0f, 0.0f, 0.0f}, MaterialPreset::Gold);
    ball.shape.size = {200.0f, 200.0f, 200.0f};
    Object& pole = shape(s, BasicShapeKind::Cylinder, {300.0f, -100.0f, 0.0f}, MaterialPreset::Silver);
    pole.shape.size = {120.0f, 400.0f, 120.0f};
    set_camera(s, {-200.0f, 0.0f, -900.0f}, {0.0f, 0.0f, 0.0f});
    Object& cam = *active_camera_object(s);
    cam.camera.aim = false;
    const std::string target = cam.id + ".rotation";
    const float r0[3] = {0.0f, 0.0f, 0.0f};
    const float r1[3] = {-20.0f, 50.0f, 0.0f};
    set_key(s, target, 0.0, r0, 1e-6);
    set_key(s, target, 1.0, r1, 1e-6);
    return make("camera_free", "注視点を向けないカメラ: 回転のキーで向きを変える (0.5 秒。右下を向き、物は上・左寄り)", frame_of(s, 0.5, nullptr));
}

// 20. 文字ごとのカーニング (M2-10): ダイアログの文字 2 行。1 行目は A から後ろを詰め (キーで 0 → -80 の真ん中 = -40)、
//     E だけ上げる。2 行目は s から後ろを空け、t だけ下げる。縁取りはずらした文字でつながる
TestScene kerning() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    TextLook look = text_look("WAVE\n1st");
    look.text.size = 220.0f;
    look.text.depth = 50.0f;
    look.bevel.width = 6.0f;
    look.bevel.depth = 6.0f;
    look.border_count = 1;
    look.borders[0].width = 10.0f;
    look.borders[0].material = MaterialPreset::BlackPlastic;
    look.transform.rotation = {-10.0f, 18.0f, 0.0f};
    Object& slot = object(s, kTextObjectId);
    slot.kerning.text = kerning_text(display_text(look.text.string));
    kern_at(slot.kerning, 1);                    // A (x はキーで)
    kern_at(slot.kerning, 3).y = -60.0f;         // E だけ上げる
    kern_at(slot.kerning, 6).x = 30.0f;          // s から後ろを空ける
    kern_at(slot.kerning, 7).y = 40.0f;          // t だけ下げる
    const std::string target = std::string(kTextObjectId) + ".kern." + find_kern(slot.kerning, 1)->id;
    const float from[2] = {0.0f, 0.0f}, to[2] = {-80.0f, 0.0f};
    set_key(s, target, 0.0, from, 1e-6);
    set_key(s, target, 1.0, to, 1e-6);
    return make("kerning", "文字ごとのカーニング: A から後ろを詰める (キーの真ん中)・E だけ上げる・2 行目は s から空けて t だけ下げる",
                frame_of(s, 0.5, &look));
}

// 21. エディタの視点のグリッド (12/22): 描いた絵に床 (y = 0) のグリッドを重ねる。
//     床に半分埋まった箱 (左) と床に乗った球 (右) の手前の面より奥の線は隠れる。軸の線 (赤 X・青 Z) も同じ
TestScene view_grid() {
    Scene s = make_default_stage(base_settings());
    Object& box = shape(s, BasicShapeKind::Box, {-220.0f, 0.0f, 0.0f}, MaterialPreset::RedMetal);
    box.shape.size = {200.0f, 200.0f, 200.0f};
    Object& ball = shape(s, BasicShapeKind::Sphere, {180.0f, -100.0f, 50.0f}, MaterialPreset::Gold);
    ball.shape.size = {200.0f, 200.0f, 200.0f};
    set_camera(s, {150.0f, -550.0f, -900.0f}, {0.0f, 0.0f, 0.0f});
    TestScene t = make("view_grid", "エディタのグリッド: 箱・球の手前の面より奥の線は隠れる (床に埋まった所も)", frame_of(s, 0.0, nullptr));
    t.view_grid = true;
    return t;
}

// 22. UV チェッカー (M1-4): 質感の代わりに UV の市松模様で描く (1 枚 = 8x8、右ほど赤・下ほど緑)。
//     上 = 箱 (角の丸み)・球・円柱・円錐・円環、下 = ダイアログの文字 (大きなベベル・縁取り)・回転体・スイープ・箱から球を引いた形
TestScene uv_checker() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    const auto place = [](Object& o, Vec3 position) {
        o.transform = {};
        o.transform.position = position;
        o.transform.rotation = {-25.0f, 30.0f, 0.0f};
    };
    const BasicShapeKind kinds[] = {BasicShapeKind::Box, BasicShapeKind::Sphere, BasicShapeKind::Cylinder, BasicShapeKind::Cone,
                                    BasicShapeKind::Torus};
    float x = -480.0f;
    for (const BasicShapeKind k : kinds) {
        Object& o = shape(s, k, {}, MaterialPreset::WhitePlastic);
        o.shape.size = {170.0f, 170.0f, k == BasicShapeKind::Torus ? 60.0f : 170.0f};
        o.shape.roundness = k == BasicShapeKind::Box ? 18.0f : 0.0f;
        place(o, {x, -170.0f, 0.0f});
        x += 240.0f;
    }
    TextLook look = text_look("UV");
    look.text.size = 190.0f;
    look.text.depth = 50.0f;
    look.bevel.width = 10.0f;
    look.bevel.depth = 16.0f;
    look.border_count = 1;
    look.borders[0].width = 10.0f;
    look.transform.position = {-440.0f, 160.0f, 0.0f};
    look.transform.rotation = {-15.0f, 20.0f, 0.0f};
    Object& vase = golden(s, add_revolve(s));
    place(vase, {-130.0f, 160.0f, 0.0f});
    vase.transform.scale = {0.65f, 0.65f, 0.65f};
    Object& tube = golden(s, add_sweep(s));
    place(tube, {150.0f, 160.0f, 0.0f});
    tube.transform.scale = {0.45f, 0.45f, 0.45f};
    const std::string gid = add_boolean_group(s);
    place(object(s, gid), {470.0f, 160.0f, 0.0f});
    for (const bool ball : {false, true}) {
        Object& o = shape(s, ball ? BasicShapeKind::Sphere : BasicShapeKind::Box, {}, MaterialPreset::WhitePlastic);
        o.shape.size = {180.0f, 180.0f, 180.0f};
        o.transform = {};
        if (ball) o.transform.position = {60.0f, -60.0f, -60.0f};
        o.parent = gid;
    }
    TestScene t = make("uv_checker", "UV チェッカー: 図形・文字 (ベベル・縁取り)・回転体・スイープ・くり抜きの UV", frame_of(s, 0.0, &look));
    t.uv_checker = true;
    return t;
}

// 23. 投影 (M1-4): 上 = 平面、下 = 三面投影。左から 箱・球・UV の無いモデル (assets/gem.obj)・ねじった箱・星の押し出し。
//     ねじっても貼る軸は変わらない (変形する前の形から決める)
TestScene uv_projection(const std::string& assets_dir) {
    Scene s = make_default_stage(base_settings());
    const auto finish = [&](Object& o, UvProjection projection, Vec3 position) {
        o.transform.position = position;
        o.transform.rotation = {-25.0f, 30.0f, 0.0f};
        for_each_material_ref(o, [&](std::string& ref) {
            for (Material& m : s.materials) {
                if (m.id == ref) m.projection = projection;
            }
        });
    };
    for (const UvProjection p : {UvProjection::Planar, UvProjection::Box}) {
        const float y = p == UvProjection::Planar ? -165.0f : 165.0f;
        for (const BasicShapeKind k : {BasicShapeKind::Box, BasicShapeKind::Sphere}) {
            Object& o = shape(s, k, {}, MaterialPreset::WhitePlastic);
            o.shape.size = {170.0f, 140.0f, 170.0f};
            finish(o, p, {k == BasicShapeKind::Box ? -480.0f : -240.0f, y, 0.0f});
        }
        Object& gem = model(s, assets_dir, "gem.obj", {});
        gem.model.size = 180.0f;
        finish(gem, p, {0.0f, y, 0.0f});
        Object& rod = shape(s, BasicShapeKind::Box, {}, MaterialPreset::WhitePlastic);
        rod.shape.size = {90.0f, 200.0f, 90.0f};
        Deformer d = make_deformer(DeformType::Twist);
        d.id = next_deformer_id(rod.deforms);
        d.axis = DeformAxis::Y;
        d.amount = 90.0f;
        rod.deforms.push_back(std::move(d));
        finish(rod, p, {240.0f, y, 0.0f});
        Object& star = golden(s, add_extrude(s, ProfileKind::Star));
        star.extrude.size = {200.0f, 200.0f, 60.0f};
        star.bevel.width = 12.0f;
        star.bevel.depth = 12.0f;
        finish(star, p, {480.0f, y, 0.0f});
    }
    TestScene t = make("uv_projection", "投影: 平面 (上)・三面投影 (下) の 箱・球・UV の無いモデル・ねじり・押し出し", frame_of(s, 0.0, nullptr));
    t.uv_checker = true;
    return t;
}

// 24. 螺旋 (12/22。スイープの奥行き・巻き数): 左 = 追加メニューの「螺旋」(円のレール 4 周・1 周で奥へ 80) を斜めから。
//     真ん中 = 2.5 周で終わりの大きさ 30% (細くなる螺旋)・端を丸める。右 = 開いた S 字のレールを奥へ 400 (奥へ流れる管)
TestScene helix() {
    Scene s = make_default_stage(base_settings());
    Object& spring = golden(s, add_helix(s));
    spring.transform.position = {-420.0f, 0.0f, 0.0f};
    spring.transform.rotation = {-15.0f, 60.0f, 0.0f};
    spring.transform.scale = {0.8f, 0.8f, 0.8f};
    set_slot_material(s, spring, kSlotFront, MaterialPreset::Gold, {1.0f, 1.0f, 1.0f});
    Object& cone = golden(s, add_helix(s));
    cone.transform.position = {0.0f, -70.0f, 0.0f};
    cone.transform.rotation = {-70.0f, 0.0f, 0.0f};
    cone.transform.scale = {0.8f, 0.8f, 0.8f};
    cone.sweep.turns = 2.5f;
    cone.sweep.depth = 120.0f;
    cone.sweep.scale = 30.0f;
    cone.sweep.round_ends = true;
    set_slot_material(s, cone, kSlotFront, MaterialPreset::Silver, {1.0f, 1.0f, 1.0f});
    Object& flow = golden(s, add_sweep(s));
    flow.transform.position = {420.0f, 0.0f, 0.0f};
    flow.transform.rotation = {-25.0f, 50.0f, 0.0f};
    flow.transform.scale = {0.5f, 0.5f, 0.5f};
    flow.sweep.section_kind = SweepSectionKind::Circle;
    flow.sweep.radius = 30.0f;
    flow.sweep.depth = 400.0f;
    flow.sweep.round_ends = true;
    set_slot_material(s, flow, kSlotFront, MaterialPreset::RedMetal, {1.0f, 1.0f, 1.0f});
    return make("helix", "螺旋: バネ (4 周)・細くなる螺旋 (2.5 周・端を丸める)・奥へ流れる S 字", frame_of(s, 0.0, nullptr));
}

// 25. 質感の画像 (M1-5)。画像は assets/tex_*.png・.hdr (tex_color は左上に F、向きが分かる)
//     上 = 基本色 (箱)・法線マップ (球。左は OpenGL 式、右は同じ画像を DirectX 式として読む = へこんで見える)・
//          金属感・粗さ・AO のまとめ画像 (球)・三面投影で拡大率と回転 (箱)・無いファイル (画像なしの赤い箱)
//     下 = 切り抜き (両面の箱。穴から内側が見え、影にも穴があく)・不透明度 (板。右ほど濃い) の奥に金の球・
//          HDR の発光 (球)・鏡の繰り返しと前面だけの画像 (星)・フェード途中の文字 (前面だけ画像、側面は銀)
//     床は繰り返しの多い画像 (遠くは縮小版でぼける)
TestScene materials_textures() {
    Scene s = make_default_stage(base_settings());
    const auto mat = [&s](const Object& o) -> Material& {
        for (Material& m : s.materials) {
            if (m.id == o.materials.front) return m;
        }
        throw std::runtime_error("見た目のテスト: 質感が無い: " + o.materials.front);
    };
    const auto put = [](Material& m, TextureKind kind, const char* file) -> TextureSlot& {
        TextureSlot& t = m.texture(kind);
        t.file.path = file;
        return t;
    };
    const auto add = [&](BasicShapeKind kind, Vec3 position, MaterialPreset preset, float size) -> Object& {
        Object& o = shape(s, kind, position, preset);
        o.shape.size = {size, size, size};
        if (kind != BasicShapeKind::Sphere) o.transform.rotation = {-22.0f, 28.0f, 0.0f};
        return o;
    };
    // 上の段
    put(mat(add(BasicShapeKind::Box, {-500.0f, -190.0f, 0.0f}, MaterialPreset::WhitePlastic, 140.0f)), TextureKind::BaseColor,
        "tex_color.png");
    for (const bool directx : {false, true}) {
        Material& m = mat(add(BasicShapeKind::Sphere, {directx ? -110.0f : -300.0f, -190.0f, 0.0f}, MaterialPreset::Silver, 160.0f));
        m.roughness = 0.35f;
        TextureSlot& t = put(m, TextureKind::Normal, "tex_normal.png");
        t.scale_x = 3.0f;
        t.scale_y = 1.5f;
        t.invert = directx;
    }
    {
        Material& m = mat(add(BasicShapeKind::Sphere, {90.0f, -190.0f, 0.0f}, MaterialPreset::Gold, 160.0f));
        m.metallic = 1.0f;
        m.roughness = 1.0f;
        for (const TextureKind k : {TextureKind::MetallicRoughness, TextureKind::Occlusion}) {
            TextureSlot& t = put(m, k, "tex_orm.png");
            t.scale_x = 2.0f;
        }
    }
    {
        Material& m = mat(add(BasicShapeKind::Box, {290.0f, -190.0f, 0.0f}, MaterialPreset::WhitePlastic, 140.0f));
        m.projection = UvProjection::Box;
        TextureSlot& t = put(m, TextureKind::BaseColor, "tex_color.png");
        t.scale_x = t.scale_y = 1.6f;
        t.rotation = 30.0f;
        t.offset_x = 0.1f;
        t.wrap = TextureWrap::Clamp;
        t.strength = 0.8f;
    }
    put(mat(add(BasicShapeKind::Box, {490.0f, -190.0f, 0.0f}, MaterialPreset::RedMetal, 130.0f)), TextureKind::BaseColor,
        "missing.png");
    // 下の段
    {
        Material& m = mat(add(BasicShapeKind::Box, {-500.0f, 110.0f, 0.0f}, MaterialPreset::WhitePlastic, 160.0f));
        m.alpha_mode = AlphaMode::Mask;
        m.double_sided = true;
        put(m, TextureKind::BaseColor, "tex_cutout.png");
    }
    add(BasicShapeKind::Sphere, {-250.0f, 110.0f, 160.0f}, MaterialPreset::Gold, 130.0f);
    {
        Object& pane = add(BasicShapeKind::Plane, {-250.0f, 110.0f, -40.0f}, MaterialPreset::WhitePlastic, 190.0f);
        pane.transform.rotation = {0.0f, 15.0f, 0.0f};
        Material& m = mat(pane);
        m.base_color = {0.1f, 0.35f, 0.9f};
        m.alpha_mode = AlphaMode::Blend;
        put(m, TextureKind::Opacity, "tex_fade.png");
    }
    {
        Material& m = mat(add(BasicShapeKind::Sphere, {-30.0f, 110.0f, 0.0f}, MaterialPreset::BlackPlastic, 150.0f));
        m.emission = {1.0f, 1.0f, 1.0f};
        m.emission_strength = 0.5f;
        put(m, TextureKind::Emission, "tex_glow.hdr").scale_x = 2.0f;
    }
    {
        Object& star = golden(s, add_extrude(s, ProfileKind::Star));
        star.transform.position = {180.0f, 110.0f, 0.0f};
        star.transform.rotation = {-15.0f, 25.0f, 0.0f};
        star.extrude.size = {200.0f, 200.0f, 50.0f};
        set_slot_material(s, star, kSlotFront, MaterialPreset::WhitePlastic, {1.0f, 1.0f, 1.0f});
        set_slot_material(s, star, kSlotSide, MaterialPreset::Copper, {1.0f, 1.0f, 1.0f});
        TextureSlot& t = put(mat(star), TextureKind::BaseColor, "tex_color.png");
        t.scale_x = t.scale_y = 2.0f;
        t.wrap = TextureWrap::Mirror;
    }
    // 床 (影を受ける)
    {
        Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 230.0f, 300.0f}, MaterialPreset::WhitePlastic);
        floor.shape.size = {2600.0f, 1400.0f, 0.0f};
        floor.transform.rotation = {90.0f, 0.0f, 0.0f};
        Material& m = mat(floor);
        m.base_color = {0.25f, 0.25f, 0.25f};
        TextureSlot& t = put(m, TextureKind::BaseColor, "tex_color.png");
        t.scale_x = 13.0f;
        t.scale_y = 7.0f;
        t.strength = 0.6f;
    }
    light(s, LightType::Directional, {-300.0f, -800.0f, -500.0f}, {0.0f, 150.0f, 100.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    set_camera(s, {0.0f, -250.0f, -1150.0f}, {0.0f, 0.0f, 0.0f});
    // 文字: 0.5 秒目は 2 文字目がフェードの途中 (半透明の文字も面ごとに画像を読む)
    add_dialog_text(s);
    TextAnimator type = make_text_animator(TextAnimKind::Typewriter, "textanim1");
    type.start = 0.0f;
    type.type_speed = 3.0f;
    type.type_fade = 0.4f;
    s.text_animators.push_back(type);
    TextLook look = text_look("AB");
    look.text.size = 190.0f;
    look.text.depth = 40.0f;
    look.bevel.width = 5.0f;
    look.bevel.depth = 5.0f;
    look.face_material = MaterialPreset::Silver;
    look.transform.position = {440.0f, 110.0f, 0.0f};
    look.transform.rotation = {0.0f, 25.0f, 0.0f};
    Scene shown = frame_of(s, 0.5, &look);
    // ダイアログの文字へ画像を付ける操作はまだ無い (M1-10) ので、描く瞬間のシーンで前面の質感を差し替える
    Material face = make_preset_material("tex_face", MaterialPreset::WhitePlastic, 1.0f, {1.0f, 1.0f, 1.0f});
    put(face, TextureKind::BaseColor, "tex_color.png");
    shown.materials.push_back(face);
    Object& text = object(shown, kTextObjectId);
    text.materials.bevel = text.materials.side = text.materials.front;
    text.materials.front = face.id;
    // フェード中の文字は一覧の順に描くので、床が透けて見えるように一覧の最後へ移す
    const auto at = std::find_if(shown.objects.begin(), shown.objects.end(), [](const Object& o) { return o.id == kTextObjectId; });
    std::rotate(at, at + 1, shown.objects.end());
    return make("materials_textures",
                "質感の画像: 基本色・法線 (OpenGL / DirectX)・金属感 / 粗さ / AO・三面投影・切り抜きと影・不透明度・HDR の発光・"
                "鏡の繰り返し・フェード中の文字・無いファイル",
                std::move(shown));
}

// 26. 画像の形式 (M1-5b): 環境 = EXR の HDRI (赤・緑・青・橙の柱)。
//     上 = TGA の基本色 (箱)・16 ビットの PNG の法線 (銀の球)・同じ値の 16 ビットの TIFF (左と同じに見える)
//     下 = 粗さの EXR (白黒。左から右へ粗くなる球)・同じ値の浮動小数の TIFF (左と同じに見える)・読めない圧縮の EXR (画像なしの赤い箱)
TestScene image_formats() {
    Scene s = make_default_stage(base_settings());
    s.environment.file.path = "env_strips.exr";
    const auto add = [&s](BasicShapeKind kind, Vec3 position, MaterialPreset preset, float size) -> Material& {
        Object& o = shape(s, kind, position, preset);
        o.shape.size = {size, size, size};
        if (kind != BasicShapeKind::Sphere) o.transform.rotation = {-22.0f, 28.0f, 0.0f};
        for (Material& m : s.materials) {
            if (m.id == o.materials.front) return m;
        }
        throw std::runtime_error("見た目のテスト: 質感が無い");
    };
    add(BasicShapeKind::Box, {-380.0f, -170.0f, 0.0f}, MaterialPreset::WhitePlastic, 190.0f).texture(TextureKind::BaseColor).file.path =
        "tex_color.tga";
    for (const bool tiff : {false, true}) {
        Material& m = add(BasicShapeKind::Sphere, {tiff ? 380.0f : 0.0f, -170.0f, 0.0f}, MaterialPreset::Chrome, 270.0f);
        TextureSlot& t = m.texture(TextureKind::Normal);
        t.file.path = tiff ? "tex_normal16.tif" : "tex_normal16.png";
        t.scale_x = 4.0f;
        t.scale_y = 2.0f;
    }
    for (const bool tiff : {false, true}) {
        Material& m = add(BasicShapeKind::Sphere, {tiff ? 0.0f : -380.0f, 150.0f, 0.0f}, MaterialPreset::Silver, 270.0f);
        m.roughness = 1.0f;
        TextureSlot& t = m.texture(TextureKind::Roughness);
        t.file.path = tiff ? "tex_rough_float.tif" : "tex_rough.exr";
        t.scale_x = 2.0f;  // 見えている半分に画像 1 枚
        t.offset_x = 0.5f;
        t.wrap = TextureWrap::Mirror;
    }
    add(BasicShapeKind::Box, {380.0f, 150.0f, 0.0f}, MaterialPreset::RedMetal, 190.0f).texture(TextureKind::BaseColor).file.path =
        "unsupported_dwaa.exr";
    set_camera(s, {0.0f, -40.0f, -1150.0f}, {0.0f, 0.0f, 0.0f});
    return make("image_formats",
                "画像の形式: EXR の環境・TGA の基本色・16 ビットの PNG と TIFF の法線・EXR と浮動小数の TIFF の粗さ・読めない圧縮の EXR",
                frame_of(s, 0.0, nullptr));
}

// 27. PBR セット (M1-5b): assets/pbr_set の画像をファイルの名前で振り分けて作った 3 つの質感。
//     左 = Plate01 (ambientCG の名前。青い塗装の板に金色の丸い鋲。鋲は金属で出っ張る)・
//     真ん中 = old_brick (Poly Haven の名前。まとめ画像と DirectX 式の法線。目地がへこむ。緑色に見えたら小さい解像度を選んでいる)・
//     右 = leaf (光沢の画像と不透明度。葉の形に切り抜いた板と影)
TestScene materials_pbr_set(const std::string& assets_dir) {
    Scene s = make_default_stage(base_settings());
    std::vector<std::string> files;
    for (const auto& f : std::filesystem::directory_iterator(std::filesystem::path(assets_dir) / "pbr_set")) {
        files.push_back(assets_dir + "\\pbr_set\\" + f.path().filename().string());
    }
    const std::vector<PbrSet> sets = find_pbr_sets(files);
    const auto material = [&](const std::string& name) {
        for (const PbrSet& set : sets) {
            if (set.name == name) return add_pbr_set(s, set, assets_dir + "\\render_test.aup2");
        }
        throw std::runtime_error("見た目のテスト: PBR セットが無い: " + name);
    };
    const std::string plate = material("Plate01"), brick = material("old_brick"), leaf = material("leaf");
    const auto add = [&](BasicShapeKind kind, Vec3 position, Vec3 size, Vec3 rotation, const std::string& id) {
        Object& o = shape(s, kind, position, MaterialPreset::WhitePlastic);
        o.shape.size = size;
        o.transform.rotation = rotation;
        o.materials.front = id;
    };
    add(BasicShapeKind::Box, {-440.0f, -150.0f, 0.0f}, {210.0f, 210.0f, 210.0f}, {-22.0f, 28.0f, 0.0f}, plate);
    add(BasicShapeKind::Sphere, {-440.0f, 140.0f, 0.0f}, {250.0f, 250.0f, 250.0f}, {}, plate);
    add(BasicShapeKind::Box, {0.0f, -150.0f, 0.0f}, {210.0f, 210.0f, 210.0f}, {-22.0f, 28.0f, 0.0f}, brick);
    add(BasicShapeKind::Cylinder, {0.0f, 140.0f, 0.0f}, {210.0f, 230.0f, 210.0f}, {-15.0f, 0.0f, 0.0f}, brick);
    add(BasicShapeKind::Plane, {440.0f, -150.0f, 0.0f}, {260.0f, 260.0f, 0.0f}, {0.0f, 20.0f, 20.0f}, leaf);
    add(BasicShapeKind::Plane, {440.0f, 120.0f, 0.0f}, {260.0f, 260.0f, 0.0f}, {0.0f, -25.0f, -15.0f}, leaf);
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 280.0f, 300.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {2600.0f, 1400.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    light(s, LightType::Directional, {-300.0f, -800.0f, -500.0f}, {0.0f, 150.0f, 100.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    set_camera(s, {0.0f, -250.0f, -1150.0f}, {0.0f, 0.0f, 0.0f});
    return make("materials_pbr_set",
                "PBR セット: ファイルの名前で振り分けた 鉄板 (ambientCG の名前)・レンガ (Poly Haven の名前、まとめ画像と DirectX 式の法線)・"
                "切り抜いた葉 (光沢と不透明度)",
                frame_of(s, 0.0, nullptr));
}

// 28. 環境の解像度 (M1-5b): 4096 で読んだ環境 (assets/env_lines.png。細い線の格子) を、鏡の板と球に映す。
//     板に映る線が細くくっきり見える (1024 で読むと太くにじむ)
TestScene environment_resolution() {
    Scene s = make_default_stage(base_settings());
    s.environment.file.path = "env_lines.png";
    s.environment.resolution = 4096;
    const auto mirror = [&s](BasicShapeKind kind, Vec3 position, Vec3 size, Vec3 rotation) {
        Object& o = shape(s, kind, position, MaterialPreset::Chrome);
        o.shape.size = size;
        o.transform.rotation = rotation;
        for (Material& m : s.materials) {
            if (m.id == o.materials.front) m.roughness = 0.0f;
        }
    };
    mirror(BasicShapeKind::Plane, {-250.0f, 0.0f, 0.0f}, {900.0f, 760.0f, 0.0f}, {0.0f, 12.0f, 0.0f});
    mirror(BasicShapeKind::Sphere, {520.0f, 0.0f, 0.0f}, {460.0f, 460.0f, 460.0f}, {});
    set_camera(s, {0.0f, 0.0f, -1400.0f}, {0.0f, 0.0f, 0.0f});
    return make("environment_resolution", "環境の解像度: 横 4096 で読んだ細い線の格子が、鏡の板に細くくっきり映る", frame_of(s, 0.0, nullptr));
}

// 29. ガラス (M1-6): 縞の柱の手前に、透過の値を変えた形を並べる。上の段 = 青いガラスの板の厚み 0 / 100 / 400 (厚いほど
//     後ろの柱も中の光も濃い青になる) と、厚みのあるハートの押し出し。下の段 = 赤い球の厚み 0 / 200 (透けて見える割合 0 = 環境だけ)・
//     分散の強い球・屈折率 1.0 と 2.4・透過 0.5 の球・クリスタルの星
TestScene materials_glass() {
    Scene s = make_default_stage(base_settings());
    const auto mat = [&s](const std::string& id) -> Material& {
        for (Material& m : s.materials) {
            if (m.id == id) return m;
        }
        throw std::runtime_error("見た目のテスト: 質感が無い: " + id);
    };
    // 後ろの柱 (金と白を交互に)
    for (int i = 0; i < 15; ++i) {
        Object& bar = shape(s, BasicShapeKind::Box, {-840.0f + 120.0f * static_cast<float>(i), 0.0f, 260.0f},
                            i % 2 == 0 ? MaterialPreset::Gold : MaterialPreset::WhitePlastic);
        bar.shape.size = {50.0f, 900.0f, 50.0f};
    }
    const auto glass = [](Material& m, Vec3 color, float thickness, float see_through) {
        m.base_color = color;
        m.metallic = 0.0f;
        m.roughness = 0.03f;
        m.transmission = 1.0f;
        m.ior = 1.5f;
        m.dispersion = 0.0f;
        m.see_through = see_through;
        m.thickness = thickness;
    };
    const Vec3 blue{0.25f, 0.6f, 0.95f}, red{0.9f, 0.25f, 0.2f};
    float x = -470.0f;
    for (const float thickness : {0.0f, 100.0f, 400.0f}) {
        Object& plate = shape(s, BasicShapeKind::Box, {x, -150.0f, 0.0f}, MaterialPreset::Crystal);
        plate.shape.size = {190.0f, 200.0f, 40.0f};
        plate.shape.roundness = 12.0f;
        plate.transform.rotation = {-8.0f, 14.0f, 0.0f};
        glass(mat(plate.materials.front), blue, thickness, 0.85f);
        x += 235.0f;
    }
    Object& heart = golden(s, add_extrude(s, ProfileKind::Heart));
    heart.transform.position = {330.0f, -150.0f, 0.0f};
    heart.transform.rotation = {-8.0f, -14.0f, 0.0f};
    heart.extrude.size = {240.0f, 220.0f, 60.0f};
    heart.bevel.width = 22.0f;
    heart.bevel.depth = 22.0f;
    set_slot_material(s, heart, kSlotFront, MaterialPreset::Crystal, {1.0f, 1.0f, 1.0f});
    glass(mat(heart.materials.front), red, 60.0f, 0.85f);
    // 下の段の球
    x = -520.0f;
    const auto ball = [&](MaterialPreset preset) -> Material& {
        Object& o = shape(s, BasicShapeKind::Sphere, {x, 150.0f, 0.0f}, preset);
        o.shape.size = {150.0f, 150.0f, 150.0f};
        x += 172.0f;
        return mat(o.materials.front);
    };
    glass(ball(MaterialPreset::Crystal), red, 0.0f, 0.0f);
    glass(ball(MaterialPreset::Crystal), red, 200.0f, 0.0f);
    Material& prism = ball(MaterialPreset::Diamond);
    prism.dispersion = 0.25f;
    prism.see_through = 0.0f;
    for (const float ior : {1.0f, 2.4f}) {
        Material& m = ball(MaterialPreset::Crystal);
        glass(m, {1.0f, 1.0f, 1.0f}, 0.0f, 0.85f);
        m.ior = ior;
    }
    Material& half = ball(MaterialPreset::Crystal);
    glass(half, {0.2f, 0.8f, 0.45f}, 100.0f, 0.85f);
    half.transmission = 0.5f;
    Object& star = golden(s, add_extrude(s, ProfileKind::Star));
    star.transform.position = {x, 150.0f, 0.0f};
    star.transform.rotation = {-10.0f, -18.0f, 0.0f};
    star.extrude.size = {190.0f, 190.0f, 50.0f};
    star.bevel.width = 14.0f;
    star.bevel.depth = 14.0f;
    set_slot_material(s, star, kSlotFront, MaterialPreset::Crystal, {1.0f, 1.0f, 1.0f});
    return make("materials_glass",
                "ガラス: 厚み 0 / 100 / 400 の青い板・厚みのあるハート・厚み 0 / 200 の赤い球 (環境だけ)・分散・屈折率 1.0 / 2.4・"
                "透過 0.5・クリスタルの星 (後ろに縞の柱)",
                frame_of(s, 0.0, nullptr));
}

// 30. 後ろの物の屈折 (M1-6): 格子の手前に厚みのあるガラス。上の段 = 縁取りが金の星 (後ろの格子と自分の縁取りが曲がって見える)・
//     粗いガラスの板 (ぼける)・分散の強い球・ガラスの板の手前のガラスの球 (重なったガラスも見える)。
//     下の段 = 文字アニメでフェード中の文字を含むガラスの文字
TestScene glass_refraction() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    TextAnimator type = make_text_animator(TextAnimKind::Typewriter, "textanim1");
    type.start = 0.0f;
    type.type_speed = 9.0f;
    type.type_fade = 0.3f;
    s.text_animators.push_back(type);
    const auto edit = [](Scene& scene, const std::string& id, Vec3 color, float thickness, float roughness, float dispersion) {
        for (Material& m : scene.materials) {
            if (m.id != id) continue;
            m.base_color = color;
            m.metallic = 0.0f;
            m.roughness = roughness;
            m.transmission = 1.0f;
            m.ior = 1.5f;
            m.dispersion = dispersion;
            m.see_through = 0.9f;
            m.thickness = thickness;
            return;
        }
        throw std::runtime_error("見た目のテスト: 質感が無い: " + id);
    };
    // 後ろの格子 (縦 = 白、横 = 赤)
    for (int i = 0; i < 15; ++i) {
        Object& bar = shape(s, BasicShapeKind::Box, {-840.0f + 120.0f * static_cast<float>(i), 0.0f, 200.0f}, MaterialPreset::WhitePlastic);
        bar.shape.size = {30.0f, 960.0f, 20.0f};
    }
    for (int i = 0; i < 8; ++i) {
        Object& bar = shape(s, BasicShapeKind::Box, {0.0f, -420.0f + 120.0f * static_cast<float>(i), 220.0f}, MaterialPreset::RedMetal);
        bar.shape.size = {1800.0f, 30.0f, 20.0f};
    }
    const Vec3 clear{1.0f, 1.0f, 1.0f}, blue{0.55f, 0.8f, 1.0f};
    Object& star = golden(s, add_extrude(s, ProfileKind::Star));
    star.transform.position = {-430.0f, -140.0f, 0.0f};
    star.transform.rotation = {-6.0f, 12.0f, 0.0f};
    star.extrude.size = {280.0f, 280.0f, 60.0f};
    star.bevel.width = 26.0f;
    star.bevel.depth = 26.0f;
    star.borders.emplace_back();
    star.borders.back().width = 14.0f;
    set_slot_material(s, star, kSlotFront, MaterialPreset::Crystal, {1.0f, 1.0f, 1.0f});
    set_slot_material(s, star, kSlotBorder, MaterialPreset::Gold, {1.0f, 1.0f, 1.0f});
    edit(s, star.materials.front, blue, 90.0f, 0.02f, 0.0f);
    Object& frost = shape(s, BasicShapeKind::Box, {-140.0f, -140.0f, 0.0f}, MaterialPreset::Crystal);
    frost.shape.size = {220.0f, 240.0f, 40.0f};
    frost.shape.roundness = 14.0f;
    edit(s, frost.materials.front, clear, 60.0f, 0.4f, 0.0f);
    Object& prism = shape(s, BasicShapeKind::Sphere, {140.0f, -140.0f, 0.0f}, MaterialPreset::Crystal);
    prism.shape.size = {240.0f, 240.0f, 240.0f};
    edit(s, prism.materials.front, clear, 160.0f, 0.02f, 0.12f);
    Object& plate = shape(s, BasicShapeKind::Box, {450.0f, -140.0f, 60.0f}, MaterialPreset::Crystal);
    plate.shape.size = {260.0f, 220.0f, 30.0f};
    plate.shape.roundness = 10.0f;
    plate.transform.rotation = {0.0f, 0.0f, 12.0f};
    edit(s, plate.materials.front, {1.0f, 0.55f, 0.25f}, 80.0f, 0.02f, 0.0f);
    Object& front = shape(s, BasicShapeKind::Sphere, {450.0f, -120.0f, -120.0f}, MaterialPreset::Crystal);
    front.shape.size = {130.0f, 130.0f, 130.0f};
    edit(s, front.materials.front, clear, 100.0f, 0.02f, 0.0f);
    TextLook look = text_look("GLASS");
    look.text.size = 230.0f;
    look.text.depth = 50.0f;
    look.bevel.width = 14.0f;
    look.bevel.depth = 14.0f;
    look.transform.position = {0.0f, 170.0f, 0.0f};
    look.face_material = MaterialPreset::Crystal;
    look.side_material = MaterialPreset::Crystal;
    // 0.45 秒目: 4 文字目がフェードの途中 (半透明)
    Scene shown = frame_of(s, 0.45, &look);
    for (const Material& m : std::vector<Material>(shown.materials)) {
        if (m.id.starts_with("_text_") && m.transmission > 0.0f) edit(shown, m.id, {0.6f, 1.0f, 0.8f}, 70.0f, 0.02f, 0.03f);
    }
    return make("glass_refraction",
                "後ろの物の屈折: 金の縁取りのガラスの星・粗いガラス・分散の球・ガラス越しのガラス・フェード中のガラスの文字 (後ろに格子)",
                std::move(shown));
}

// 31. 小さな鏡面 (M1-6 の後のちらつき対策): 映り込みが 1 画素より細かくなる小さな球・細い管・輪・小さな金文字。
//     点々 (モアレ) にならず、なめらかに縮んで見える
TestScene small_mirrors() {
    Scene s = make_default_stage(base_settings());
    const auto ball = [&s](float x, float y, float size, float roughness, MaterialPreset preset) {
        Object& o = shape(s, BasicShapeKind::Sphere, {x, y, 0.0f}, preset);
        o.shape.size = {size, size, size};
        for (Material& m : s.materials) {
            if (m.id == o.materials.front) m.roughness = roughness;
        }
    };
    const float sizes[6] = {20.0f, 30.0f, 45.0f, 65.0f, 90.0f, 120.0f};  // 画面で約 7〜44 画素
    float x = -620.0f;
    for (const float size : sizes) {
        x += size * 0.5f;
        ball(x, -260.0f, size, 0.0f, MaterialPreset::Chrome);   // 粗さ 0 の鏡
        ball(x, -120.0f, size, 0.1f, MaterialPreset::Gold);     // 鏡の段と粗さ 1 段目の間
        ball(x, 20.0f, size, 0.0f, MaterialPreset::Crystal);    // 屈折した環境
        x += size * 0.5f + 20.0f;
    }
    for (int i = 0; i < 5; ++i) {
        const float w = 5.0f + 6.0f * static_cast<float>(i);
        Object& rod = shape(s, BasicShapeKind::Cylinder, {-60.0f + 60.0f * static_cast<float>(i), -120.0f, 0.0f}, MaterialPreset::Chrome);
        rod.shape.size = {w, 400.0f, w};
        rod.transform.rotation = {0.0f, 0.0f, 8.0f};
    }
    Object& ring = shape(s, BasicShapeKind::Torus, {440.0f, -120.0f, 0.0f}, MaterialPreset::Chrome);
    ring.shape.size = {280.0f, 280.0f, 24.0f};
    ring.transform.rotation = {60.0f, 20.0f, 0.0f};
    add_dialog_text(s);
    TextLook look = text_look("SMALL GOLD");
    look.text.size = 80.0f;
    look.text.depth = 16.0f;
    look.bevel.width = 4.0f;
    look.bevel.depth = 4.0f;
    look.transform.position = {0.0f, 230.0f, 0.0f};
    look.face_material = MaterialPreset::Gold;
    return make("small_mirrors", "小さな鏡面: 映り込みが 1 画素より細かくなる球 (鏡・金・クリスタル)・細い管・輪・小さな金文字が、点々にならない",
                frame_of(s, 0.0, &look));
}

// 32. メッシュごとの質感 (M1-7): 左 = ファイルのまま、中 = 腕は金・足は赤い金属・頭はクリスタル (後ろの棒が透ける)、
//     右 = 胴 (ファイルの質感 2 つ) を 1 つの質感に・台は空のスロット (質感 1 と同じ)
TestScene model_meshes(const std::string& assets_dir) {
    Scene s = make_default_stage(base_settings());
    const auto robot = [&](float x) -> std::string {
        Object& o = model(s, assets_dir, "robot.obj", {x, -10.0f, 0.0f});
        o.model.size = 480.0f;
        o.transform.rotation = {-12.0f, 28.0f, 0.0f};
        return o.id;
    };
    const auto assign = [&](const std::string& id, std::vector<std::string> meshes, MaterialPreset preset) {
        const std::string m = add_material(s, "割り当て", preset);
        if (assign_mesh_material(s, object(s, id), meshes, m).empty()) throw std::runtime_error("見た目のテスト: 割り当てられない");
    };
    robot(-430.0f);
    const std::string middle = robot(0.0f);
    assign(middle, {"Arm.L", "Arm.R"}, MaterialPreset::Gold);
    assign(middle, {"Leg.L", "Leg.R"}, MaterialPreset::RedMetal);
    assign(middle, {"Head"}, MaterialPreset::Crystal);
    const std::string right = robot(430.0f);
    assign(right, {"Body"}, MaterialPreset::BlueMetal);
    Object& r = object(s, right);
    const std::vector<std::string> base{"Base"};
    assign_mesh_slot(r, base, add_model_slot(r));
    Object& bar = shape(s, BasicShapeKind::Box, {0.0f, -190.0f, 160.0f}, MaterialPreset::PinkGold);
    bar.shape.size = {1100.0f, 24.0f, 24.0f};
    return make("model_meshes", "メッシュごとの質感: ファイルのまま・腕と足と頭に別々の質感・質感 2 つの胴を 1 つに (台は空のスロット)",
                frame_of(s, 0.0, nullptr));
}

// 33. 内蔵のプリセット (M1-8 で足した 8 つ)。上の段 = アルミ・プラスチック・ゴム・セラミック・発光 (ブルーム付き) の球。
//     下の段 = 木目の箱と星の押し出し・コンクリートの箱と円環 (画像は計算で作る。どの面でも模様の大きさがそろう)・
//     ガラスの球 (後ろの棒が曲がって見える)
TestScene materials_presets() {
    Scene s = make_default_stage(base_settings());
    s.effects.bloom.intensity = 0.4f;
    const auto add = [&s](BasicShapeKind kind, Vec3 position, MaterialPreset preset, Vec3 size) -> Object& {
        Object& o = shape(s, kind, position, preset);
        o.shape.size = size;
        return o;
    };
    const Vec3 ball{190.0f, 190.0f, 190.0f};
    float x = -480.0f;
    for (const MaterialPreset p : {MaterialPreset::Aluminum, MaterialPreset::Plastic, MaterialPreset::Rubber, MaterialPreset::Ceramic,
                                   MaterialPreset::Emissive}) {
        add(BasicShapeKind::Sphere, {x, -160.0f, 0.0f}, p, ball);
        x += 240.0f;
    }
    const Vec3 tilt{-22.0f, 32.0f, 0.0f};
    for (const bool wood : {true, false}) {
        Object& box = add(BasicShapeKind::Box, {wood ? -450.0f : -20.0f, 130.0f, 0.0f}, wood ? MaterialPreset::Wood : MaterialPreset::Concrete,
                          {160.0f, 160.0f, 160.0f});
        box.shape.roundness = 8.0f;
        box.transform.rotation = tilt;
    }
    Object& star = golden(s, add_extrude(s, ProfileKind::Star));
    star.transform.position = {-235.0f, 130.0f, 0.0f};
    star.transform.rotation = {-12.0f, 24.0f, 0.0f};
    star.extrude.size = {220.0f, 220.0f, 60.0f};
    star.bevel.width = 14.0f;
    star.bevel.depth = 14.0f;
    set_slot_material(s, star, kSlotFront, MaterialPreset::Wood, {1.0f, 1.0f, 1.0f});
    add(BasicShapeKind::Torus, {215.0f, 130.0f, 0.0f}, MaterialPreset::Concrete, {200.0f, 200.0f, 72.0f}).transform.rotation = {-35.0f, 15.0f, 0.0f};
    for (int i = 0; i < 3; ++i) {
        add(BasicShapeKind::Box, {410.0f + 70.0f * static_cast<float>(i), 130.0f, 160.0f}, MaterialPreset::Gold, {24.0f, 300.0f, 24.0f});
    }
    add(BasicShapeKind::Sphere, {480.0f, 130.0f, 0.0f}, MaterialPreset::Glass, ball);
    return make("materials_presets",
                "内蔵のプリセット (M1-8): アルミ・プラスチック・ゴム・セラミック・発光の球、木目の箱と星・コンクリートの箱と円環・ガラスの球",
                frame_of(s, 0.0, nullptr));
}

// 34. ホログラム (M1-8): 半透明の走査線と輪郭の発光。上の段 = フレネル 0 / 50 / 100% の発光の球 (不透明) と、走査線をずらしたホログラムの球。
//     下の段 = ホログラムの星の押し出し・箱・円環 (後ろの金の棒が透ける)
TestScene materials_hologram() {
    Scene s = make_default_stage(base_settings());
    s.effects.bloom.intensity = 0.4f;
    const auto mat = [&s](const Object& o) -> Material& {
        for (Material& m : s.materials) {
            if (m.id == o.materials.front) return m;
        }
        throw std::runtime_error("見た目のテスト: 質感が無い");
    };
    for (int i = 0; i < 4; ++i) {
        const float x = -420.0f + 280.0f * static_cast<float>(i);
        Object& o = shape(s, BasicShapeKind::Sphere, {x, -150.0f, 0.0f}, i < 3 ? MaterialPreset::Emissive : MaterialPreset::Hologram);
        o.shape.size = {210.0f, 210.0f, 210.0f};
        if (i < 3) {
            mat(o).emission_edge = 0.5f * static_cast<float>(i);
        } else {
            mat(o).texture(TextureKind::Opacity).offset_y = 0.25f;
            mat(o).emission = {1.0f, 0.15f, 0.6f};
        }
    }
    shape(s, BasicShapeKind::Box, {0.0f, 150.0f, 180.0f}, MaterialPreset::Gold).shape.size = {1250.0f, 40.0f, 40.0f};
    Object& star = golden(s, add_extrude(s, ProfileKind::Star));
    star.transform.position = {-380.0f, 150.0f, 0.0f};
    star.transform.rotation = {-12.0f, 24.0f, 0.0f};
    star.extrude.size = {280.0f, 280.0f, 70.0f};
    star.bevel.width = 16.0f;
    star.bevel.depth = 16.0f;
    set_slot_material(s, star, kSlotFront, MaterialPreset::Hologram, {1.0f, 1.0f, 1.0f});
    Object& box = shape(s, BasicShapeKind::Box, {0.0f, 150.0f, 0.0f}, MaterialPreset::Hologram);
    box.shape.size = {180.0f, 180.0f, 180.0f};
    box.shape.roundness = 8.0f;
    box.transform.rotation = {-20.0f, 32.0f, 0.0f};
    Object& ring = shape(s, BasicShapeKind::Torus, {380.0f, 150.0f, 0.0f}, MaterialPreset::Hologram);
    ring.shape.size = {260.0f, 260.0f, 70.0f};
    ring.transform.rotation = {-30.0f, 20.0f, 0.0f};
    return make("materials_hologram", "ホログラム (M1-8): フレネル 0 / 50 / 100% の発光・走査線をずらした球・星・箱・円環 (後ろの棒が透ける)",
                frame_of(s, 0.0, nullptr));
}

// 35. モデルの画像 (M1-9)。上 = textured.glb (画像は全部 GLB に埋め込み): 基本色・金属感と粗さと AO のまとめ画像 + 法線 (3×1.5 枚)・
//     切り抜き (両面)・2 組目の UV を回して鏡で並べた画像・半透明の板 (後ろに金の棒)。
//     下 = textured.gltf: 外の画像ファイル (端で止める・4 分の 1 の大きさ)・データ URI の光沢の画像 (古い拡張)・発光の画像
TestScene model_textures(const std::string& assets_dir) {
    Scene s = make_default_stage(base_settings());
    Object& top = model(s, assets_dir, "textured.glb", {0.0f, -140.0f, 0.0f});
    top.model.size = 1160.0f;
    shape(s, BasicShapeKind::Box, {490.0f, -140.0f, 120.0f}, MaterialPreset::Gold).shape.size = {280.0f, 40.0f, 40.0f};
    Object& bottom = model(s, assets_dir, "textured.gltf", {0.0f, 170.0f, 0.0f});
    bottom.model.size = 700.0f;
    light(s, LightType::Directional, {-300.0f, -800.0f, -700.0f}, {0.0f, 0.0f, 0.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    return make("model_textures", "モデルの画像: GLB に埋め込んだ画像 (基本色・ORM + 法線・切り抜き・UV の変換・半透明)、外のファイル・データ URI・発光",
                frame_of(s, 0.0, nullptr));
}

// 36. OBJ の質感 (M1-9)。textured.mtl の画像の指定。上 = 拡大とずらし (左下が原点)・PBR 拡張 (map_Pr・map_Pm・norm)・
//     まとめ画像 + 法線マップの map_Bump・切り抜き (map_d) と光沢 (map_Ns)。
//     下 = 端で止める・発光 (map_Ke)・半透明 (d。後ろに金の棒)・ほかの PC の絶対パス (同じ名前の画像を探す) + αで切り抜き
TestScene model_mtl(const std::string& assets_dir) {
    Scene s = make_default_stage(base_settings());
    Object& o = model(s, assets_dir, "textured.obj", {0.0f, 0.0f, 0.0f});
    o.model.size = 1080.0f;
    shape(s, BasicShapeKind::Box, {140.0f, 140.0f, 150.0f}, MaterialPreset::Gold).shape.size = {280.0f, 40.0f, 40.0f};
    light(s, LightType::Directional, {-300.0f, -800.0f, -700.0f}, {0.0f, 0.0f, 0.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    return make("model_mtl", "OBJ の質感: 画像の拡大・ずらし、PBR 拡張、まとめ画像 + 法線、切り抜き、端で止める、発光、半透明、見つけ直した画像",
                frame_of(s, 0.0, nullptr));
}

// 37. glTF の KHR_materials_* の値 (M1-9)。khr_materials.glb。後ろに金・青・赤の棒。
//     上 = 薄い透過 (曲がらない)・厚みと減衰の色・同じものを半分の大きさで作ってノードで 2 倍 (左と同じに見える)・すりガラス・分散。
//     下 = 虹色の膜・スペキュラー 0・屈折率 2.5 (映り込みが強い)・発光の強さ 3・照らさない画像 (unlit)
TestScene model_khr(const std::string& assets_dir) {
    Scene s = make_default_stage(base_settings());
    Object& o = model(s, assets_dir, "khr_materials.glb", {0.0f, 0.0f, 0.0f});
    o.model.size = 1160.0f;
    const MaterialPreset colors[] = {MaterialPreset::Gold, MaterialPreset::BlueMetal, MaterialPreset::RedMetal};
    for (int i = 0; i < 3; ++i) {
        shape(s, BasicShapeKind::Box, {0.0f, -190.0f + 60.0f * static_cast<float>(i), 200.0f}, colors[i]).shape.size = {1200.0f, 20.0f, 20.0f};
    }
    light(s, LightType::Directional, {-300.0f, -800.0f, -700.0f}, {0.0f, 0.0f, 0.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    return make("model_khr", "glTF の拡張: 薄い透過・厚みと減衰・ノードの拡大・すりガラス・分散、虹色・スペキュラー・屈折率・発光の強さ・照らさない画像",
                frame_of(s, 0.0, nullptr));
}

// 38. モデルの「両面」(M1-9)。上 = 手前の開いた箱: 両面・片面 (内側が見えない)・両面のまま質感を金に・両面の半透明。
//     下 = 両面の閉じた形: 半透明 (奥の面は表の面に隠れる)・ガラス・質感 40 個 (後ろの 3 個は半透明)。後ろに金の棒
TestScene model_two_sided(const std::string& assets_dir) {
    Scene s = make_default_stage(base_settings());
    const auto add = [&](const char* file, float x, float y, float size, bool both) -> Object& {
        Object& o = model(s, assets_dir, file, {x, y, 0.0f});
        o.model.size = size;
        o.model.double_sided = both;
        o.transform.rotation = {-25.0f, 25.0f, 0.0f};
        return o;
    };
    const auto mat = [&s](const std::string& id) -> Material& {
        for (Material& m : s.materials) {
            if (m.id == id) return m;
        }
        throw std::runtime_error("見た目のテスト: 質感が無い: " + id);
    };
    const auto blend = [](Material& m) {
        m.alpha_mode = AlphaMode::Blend;
        m.opacity = 0.4f;
    };
    add("open_box.obj", -420.0f, -150.0f, 170.0f, true);
    add("open_box.obj", -140.0f, -150.0f, 170.0f, false);
    apply_preset_values(mat(add("open_box.obj", 140.0f, -150.0f, 170.0f, true).model.materials.front()), MaterialPreset::Gold);
    blend(mat(add("open_box.obj", 420.0f, -150.0f, 170.0f, true).model.materials.front()));
    {
        Object& o = add("gem.obj", -400.0f, 150.0f, 230.0f, true);
        for (const std::string& id : o.model.materials) blend(mat(id));
    }
    {
        Object& o = add("gem.obj", -80.0f, 150.0f, 230.0f, true);
        for (const std::string& id : o.model.materials) apply_preset_values(mat(id), MaterialPreset::Crystal);
    }
    {
        Object& o = add("many_materials.obj", 310.0f, 150.0f, 400.0f, true);
        const std::size_t n = o.model.materials.size();
        for (std::size_t i = n - 3; i < n; ++i) blend(mat(o.model.materials[i]));
    }
    for (const float y : {-150.0f, 150.0f}) {
        shape(s, BasicShapeKind::Box, {0.0f, y, 260.0f}, MaterialPreset::Gold).shape.size = {1300.0f, 30.0f, 30.0f};
    }
    light(s, LightType::Directional, {-300.0f, -800.0f, -700.0f}, {0.0f, 0.0f, 0.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    return make("model_two_sided", "モデルの両面: 開いた箱 (両面・片面・金・半透明)、閉じた形 (半透明・ガラス・質感 40 個)", frame_of(s, 0.0, nullptr));
}

// 39. 質感の総点検 (M1-10): 形の種類 (列) × 質感の種類 (行)。形 = 文字 (縁取り付き)・図形 (ねじり)・押し出し (縁取り付き)・パス・
//     回転体 (開いた線)・スイープ・OBJ・SVG・くり抜き (球で箱を引く。壁は同じ質感)。
//     質感 = 画像 (基本色・法線)・半透明・画像の切り抜き (両面)・厚みのあるガラス・虹色とフレネルの発光。後ろの壁に影が落ちる
TestScene materials_all(const std::string& assets_dir) {
    Scene s = make_default_stage(base_settings());
    enum Kind { Textured, Blend, Cutout, Glass, Film, Kinds };
    std::array<std::string, Kinds> ids;
    for (int k = 0; k < Kinds; ++k) {
        Material m;
        m.name = std::to_string(k);
        m.metallic = 0.0f;
        m.roughness = 0.3f;
        switch (k) {
            case Textured:
                m.texture(TextureKind::BaseColor).file.path = "tex_color.png";
                m.texture(TextureKind::Normal).file.path = "tex_normal.png";
                break;
            case Blend:
                m.base_color = {0.9f, 0.15f, 0.1f};
                m.opacity = 0.45f;
                m.alpha_mode = AlphaMode::Blend;
                break;
            case Cutout:
                m.base_color = {0.2f, 0.75f, 0.3f};
                m.alpha_mode = AlphaMode::Mask;
                m.double_sided = true;
                m.projection = UvProjection::Box;
                m.texture(TextureKind::BaseColor).file.path = "tex_cutout.png";
                break;
            case Glass:
                apply_preset_values(m, MaterialPreset::Glass);
                m.base_color = {0.3f, 0.7f, 0.95f};
                break;
            default:
                m.base_color = {0.05f, 0.05f, 0.05f};
                m.metallic = 1.0f;
                m.iridescence = 1.0f;
                m.film_thickness = 450.0f;
                m.emission = {0.9f, 0.35f, 0.05f};
                m.emission_edge = 1.0f;
                break;
        }
        ids[static_cast<std::size_t>(k)] = add_material(s, std::move(m));
    }
    for (int k = 0; k < Kinds; ++k) {
        const std::string& mat = ids[static_cast<std::size_t>(k)];
        const float y = -270.0f + 135.0f * static_cast<float>(k);
        int column = 0;
        const auto place = [&](Object& o) {
            o.transform.position = {-545.0f + 136.0f * static_cast<float>(column++), y, 0.0f};
            o.transform.rotation = {-20.0f, 25.0f, 0.0f};
        };
        const auto paint = [&](Object& o) {
            for (const int slot : material_slots_of(o)) assign_slot_material(s, o, slot, mat);
        };
        {
            Object t;
            t.id = make_unique_id(s, "o");
            t.name = "文字";
            t.type = ObjectType::Text;
            t.text.string = "R";
            t.text.font = "Arial";
            t.text.size = 105.0f;
            t.text.depth = 30.0f;
            t.bevel.width = t.bevel.depth = 4.0f;
            t.borders.push_back({});
            t.borders.back().width = 6.0f;
            t.borders.back().material = mat;
            t.materials = {mat, mat, mat, mat};
            place(t);
            s.objects.push_back(std::move(t));
        }
        {
            Object& o = golden(s, add_shape(s, BasicShapeKind::Box));
            o.shape.size = {60.0f, 95.0f, 60.0f};
            Deformer d = make_deformer(DeformType::Twist);
            d.id = "d1";
            d.axis = DeformAxis::Y;
            d.amount = 70.0f;
            o.deforms.push_back(d);
            place(o);
            paint(o);
        }
        {
            Object& o = golden(s, add_extrude(s, ProfileKind::Star));
            o.extrude.size = {100.0f, 100.0f, 30.0f};
            o.borders.push_back({});
            o.borders.back().width = 6.0f;
            place(o);
            paint(o);
        }
        {
            Object& o = golden(s, add_extrude(s, ProfileKind::Path));
            o.transform.scale = {0.42f, 0.42f, 0.8f};
            place(o);
            paint(o);
        }
        {
            Object& o = golden(s, add_revolve(s));
            o.transform.scale = {0.32f, 0.32f, 0.32f};
            place(o);
            paint(o);
        }
        {
            Object& o = golden(s, add_sweep(s));
            o.transform.scale = {0.24f, 0.24f, 0.6f};
            place(o);
            paint(o);
        }
        for (const char* file : {"textured.obj", "star.svg"}) {
            Object& o = model(s, assets_dir, file, {});
            o.model.size = 115.0f;
            place(o);
            paint(o);
        }
        {
            const std::string gid = add_boolean_group(s);
            place(object(s, gid));
            for (const bool hole : {false, true}) {
                Object& o = golden(s, add_shape(s, hole ? BasicShapeKind::Sphere : BasicShapeKind::Box));
                const float size = hole ? 105.0f : 85.0f;
                o.shape.size = {size, size, size};
                o.parent = gid;
                paint(o);
            }
        }
    }
    Object& wall = shape(s, BasicShapeKind::Plane, {0.0f, 0.0f, 130.0f}, MaterialPreset::WhitePlastic);
    wall.shape.size = {1700.0f, 1000.0f, 0.0f};
    Material matte;  // 半透明・ガラスが見分けられる、灰色のつや消し
    matte.base_color = {0.16f, 0.17f, 0.2f};
    matte.metallic = 0.0f;
    matte.roughness = 0.9f;
    assign_slot_material(s, wall, 0, add_material(s, std::move(matte)));
    light(s, LightType::Directional, {-250.0f, -350.0f, -700.0f}, {0.0f, 0.0f, 0.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.2f;
    remove_unused_materials(s);
    return make("materials_all",
                "質感の総点検: 文字・図形 (ねじり)・押し出し・パス・回転体・スイープ・OBJ・SVG・くり抜き × 画像・半透明・切り抜き・ガラス・虹色",
                frame_of(s, 0.0, nullptr));
}

// 40. フェード中の文字の切り抜き (M1-10): 左の 2 文字はそのまま、右の 2 文字は不透明度 55%。文字ごとに見えない所と両面がそろうか。
//     左上 = 前面が見えない (切り抜き・不透明度 0。側面と後ろの棒が見える)、右上 = 縁取りが見えない (半透明・不透明度 0)、
//     左下 = 前面を画像で切り抜き、側面だけ両面 (穴から側面の内側は見え、青い背面は見えない)、右下 = 全部見えない縁取りと画像の前面。
//     後ろの壁の影も同じ形に抜ける
TestScene letters_cutout_fade() {
    Scene s = make_default_stage(base_settings());
    const auto material = [&s](Vec3 color, float metallic) {
        Material m;
        m.base_color = color;
        m.metallic = metallic;
        m.roughness = 0.35f;
        return m;
    };
    const auto hidden = [&](AlphaMode mode) {
        Material m = material({1.0f, 0.0f, 1.0f}, 0.0f);
        m.opacity = 0.0f;
        m.alpha_mode = mode;
        return add_material(s, std::move(m));
    };
    const std::string gold = add_material(s, "金", MaterialPreset::Gold);
    const std::string blue = add_material(s, material({0.05f, 0.2f, 0.9f}, 0.0f));
    Material both = material({0.85f, 0.12f, 0.08f}, 0.0f);
    both.double_sided = true;
    const std::string red = add_material(s, std::move(both));
    Material holes = material({0.2f, 0.75f, 0.3f}, 0.0f);
    holes.alpha_mode = AlphaMode::Mask;
    holes.texture(TextureKind::BaseColor).file.path = "tex_cutout.png";
    const std::string cutout = add_material(s, std::move(holes));
    const auto text = [&](Vec3 position, const FaceMaterialIds& faces, const std::string& border) {
        Object t;
        t.id = make_unique_id(s, "o");
        t.name = "文字";
        t.type = ObjectType::Text;
        t.text.string = "BOBO";
        t.text.font = "Arial";
        t.text.size = 175.0f;
        t.text.depth = 60.0f;
        t.text.letter_spacing = 14.0f;
        t.bevel.width = t.bevel.depth = 3.0f;
        t.borders.push_back({});
        t.borders.back().width = 10.0f;
        t.borders.back().material = border;
        t.materials = faces;
        t.transform.position = position;
        t.transform.rotation = {-14.0f, 20.0f, 0.0f};
        s.objects.push_back(std::move(t));
    };
    text({-320.0f, -140.0f, 0.0f}, {hidden(AlphaMode::Mask), gold, gold, gold}, blue);
    text({270.0f, -140.0f, 0.0f}, {gold, gold, gold, gold}, hidden(AlphaMode::Blend));
    text({-320.0f, 140.0f, 0.0f}, {cutout, red, red, blue}, red);
    text({270.0f, 140.0f, 0.0f}, {cutout, gold, gold, gold}, hidden(AlphaMode::Mask));
    TextAnimator fade = make_text_animator(TextAnimKind::Range, "textanim1");
    fade.range_start = 50.0f;
    fade.range_end = 100.0f;
    fade.position = fade.rotation = {0.0f, 0.0f, 0.0f};
    fade.scale = 100.0f;
    fade.range_shape = text3d::RangeShape::Square;
    fade.opacity = 55.0f;
    animate_texts(s, fade);
    for (const float y : {-140.0f, 140.0f}) {
        shape(s, BasicShapeKind::Box, {0.0f, y, 150.0f}, MaterialPreset::RedMetal).shape.size = {1300.0f, 36.0f, 36.0f};
    }
    Object& wall = shape(s, BasicShapeKind::Plane, {0.0f, 0.0f, 260.0f}, MaterialPreset::WhitePlastic);
    wall.shape.size = {1900.0f, 1200.0f, 0.0f};
    Material matte = material({0.16f, 0.17f, 0.2f}, 0.0f);
    matte.roughness = 0.9f;
    assign_slot_material(s, wall, 0, add_material(s, std::move(matte)));
    light(s, LightType::Directional, {-250.0f, -350.0f, -700.0f}, {0.0f, 0.0f, 0.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.2f;
    remove_unused_materials(s);
    return make("letters_cutout_fade",
                "フェード中の文字 (各 4 文字の右 2 つ) と質感: 見えない前面・見えない縁取り・画像の切り抜きと側面だけ両面・両方。影も同じ形",
                frame_of(s, 0.0, nullptr));
}

// 41. 3Dテキストへ割り当てた一覧の質感と、文字の効果の重なり (M1-10)。ダイアログの文字 1 つ:
//     前面 = 画像 (基本色・法線) + グラデーション (乗算) とシャイン、ベベル = 前面と同じ、側面 = 木目、背面 = 側面と同じ、
//     縁取り 1 = 虹色の金属 + 厚みの分割 (底は 1 つ内側 = 文字の側面の質感。画像は付かない)、縁取り 2 = ガラス、
//     縁取り 3 = 割り当てなし (ダイアログの質感・色)
TestScene text_materials() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    TextLook look = text_look("Gg3");
    look.text.size = 420.0f;
    look.text.letter_spacing = 60.0f;
    look.text.depth = 110.0f;
    look.border_count = 3;
    // 外の縁ほど薄く、奥にずらす (文字と縁取り 1 の側面も見えるように)
    look.borders[0].width = 14.0f;
    look.borders[0].thickness = 60.0f;
    look.borders[0].step_back = 26.0f;
    look.borders[0].splits = 2;
    look.borders[0].split_width = 10.0f;
    look.borders[0].split_depth = 100.0f;
    look.borders[1].width = 14.0f;
    look.borders[1].thickness = 14.0f;
    look.borders[1].step_back = 42.0f;
    look.borders[2].width = 8.0f;
    look.borders[2].thickness = 14.0f;
    look.borders[2].material = MaterialPreset::ColorMetal;
    look.borders[2].color = {0.1f, 0.35f, 0.9f};
    look.gradient.enabled = true;
    look.gradient.count = 2;
    look.gradient.stops[0] = {{1.0f, 1.0f, 1.0f}, 0.3f};
    look.gradient.stops[1] = {{1.0f, 0.1f, 0.05f}, 1.0f};
    look.gradient.blend = text3d::GradientBlend::Multiply;
    look.shine.strength = 0.8f;
    look.shine.position = 0.5f;
    look.transform.position = {-60.0f, 10.0f, 0.0f};
    look.transform.rotation = {-16.0f, 34.0f, 0.0f};

    Material picture;
    picture.metallic = 0.0f;
    picture.roughness = 0.3f;
    picture.texture(TextureKind::BaseColor).file.path = "tex_color.png";
    picture.texture(TextureKind::Normal).file.path = "tex_normal.png";
    Material film;
    film.base_color = {0.7f, 0.7f, 0.7f};
    film.metallic = 1.0f;
    film.iridescence = 1.0f;
    film.film_thickness = 520.0f;
    const auto assign = [&s](int slot, Material m) {
        for (Object& o : s.objects) {
            if (o.id == kTextObjectId) assign_slot_material(s, o, slot, add_material(s, std::move(m)));
        }
    };
    for (Object& o : s.objects) {
        if (o.id == kTextObjectId) reserve_text_borders(o, look.border_count);
    }
    assign(kSlotFront, picture);
    assign(kSlotSide, make_named_preset(MaterialPreset::Wood));
    assign(kSlotBorder, film);
    assign(kSlotBorder + 1, make_named_preset(MaterialPreset::Glass));
    return make("text_materials",
                "3Dテキストへ割り当てた質感と文字の効果: 前面 = 画像 × グラデ + シャイン、側面 = 木目、縁取り = 虹色 (溝の底は内側の側面)・ガラス・ダイアログの質感",
                frame_of(s, 0.0, &look));
}

// 42. 高さの画像 (M1-11)。画像は assets/tex_height.png (レンガ。値は 60〜200 だけ)
//     上 = 高さの強さ 0 / 5% / 15% / 反転 (目地が出っ張る) の箱。画像は高さだけ (陰影も高さから付く)
//     下 = 金の球・三面投影のねじった箱・高さと法線と基本色の星 (前面だけ)・切り抜きと高さの箱・3Dテキストの前面
//     床 = 遠くまで続くレンガ (浅い角度。遠くは縮小版で平らになる)
TestScene materials_height() {
    Scene s = make_default_stage(base_settings());
    const auto mat = [&s](const Object& o) -> Material& {
        for (Material& m : s.materials) {
            if (m.id == o.materials.front) return m;
        }
        throw std::runtime_error("見た目のテスト: 質感が無い: " + o.materials.front);
    };
    const auto height = [](Material& m, float scale, float amount) -> TextureSlot& {
        TextureSlot& t = m.texture(TextureKind::Height);
        t.file.path = "tex_height.png";
        t.scale_x = t.scale_y = scale;
        m.height_scale = amount;
        return t;
    };
    const auto add = [&](BasicShapeKind kind, Vec3 position, MaterialPreset preset, float size) -> Object& {
        Object& o = shape(s, kind, position, preset);
        o.shape.size = {size, size, size};
        if (kind != BasicShapeKind::Sphere) o.transform.rotation = {-24.0f, 38.0f, 0.0f};
        return o;
    };
    // 上の段
    for (int i = 0; i < 4; ++i) {
        Material& m = mat(add(BasicShapeKind::Box, {-480.0f + 320.0f * static_cast<float>(i), -190.0f, 0.0f},
                              MaterialPreset::WhitePlastic, 190.0f));
        m.base_color = {0.35f, 0.09f, 0.05f};
        m.roughness = 0.5f;
        constexpr float kAmount[4] = {0.0f, 0.05f, 0.15f, 0.1f};
        height(m, 1.0f, kAmount[i]).invert = i == 3;
    }
    // 下の段
    height(mat(add(BasicShapeKind::Sphere, {-500.0f, 100.0f, 0.0f}, MaterialPreset::Gold, 210.0f)), 1.0f, 0.05f).scale_x = 3.0f;
    {
        Object& o = add(BasicShapeKind::Box, {-270.0f, 100.0f, 0.0f}, MaterialPreset::Copper, 170.0f);
        Deformer d = make_deformer(DeformType::Twist);
        d.amount = 40.0f;
        d.id = next_deformer_id(o.deforms);
        d.axis = DeformAxis::Y;
        o.deforms.push_back(std::move(d));
        Material& m = mat(o);
        m.projection = UvProjection::Box;
        m.roughness = 0.35f;
        height(m, 1.0f, 0.08f);
    }
    {
        Object& star = golden(s, add_extrude(s, ProfileKind::Star));
        star.transform.position = {-20.0f, 100.0f, 0.0f};
        star.transform.rotation = {-24.0f, 38.0f, 0.0f};
        star.extrude.size = {240.0f, 240.0f, 50.0f};
        set_slot_material(s, star, kSlotFront, MaterialPreset::WhitePlastic, {1.0f, 1.0f, 1.0f});
        set_slot_material(s, star, kSlotSide, MaterialPreset::Silver, {1.0f, 1.0f, 1.0f});
        Material& m = mat(star);
        height(m, 2.0f, 0.15f);
        m.texture(TextureKind::BaseColor).file.path = "tex_color.png";
        TextureSlot& n = m.texture(TextureKind::Normal);
        n.file.path = "tex_normal.png";
        n.scale_x = n.scale_y = 2.0f;
    }
    {
        Material& m = mat(add(BasicShapeKind::Box, {240.0f, 100.0f, 0.0f}, MaterialPreset::WhitePlastic, 170.0f));
        m.alpha_mode = AlphaMode::Mask;
        m.double_sided = true;
        m.texture(TextureKind::BaseColor).file.path = "tex_cutout.png";
        height(m, 1.0f, 0.1f);
    }
    // 床
    {
        Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 230.0f, 700.0f}, MaterialPreset::WhitePlastic);
        floor.shape.size = {3600.0f, 2400.0f, 0.0f};
        floor.transform.rotation = {90.0f, 0.0f, 0.0f};
        Material& m = mat(floor);
        m.base_color = {0.09f, 0.09f, 0.1f};
        m.roughness = 0.6f;
        TextureSlot& t = height(m, 1.0f, 0.08f);
        t.scale_x = 12.0f;
        t.scale_y = 8.0f;
    }
    light(s, LightType::Directional, {-500.0f, -700.0f, -500.0f}, {0.0f, 100.0f, 100.0f}).light.intensity = 0.8f;
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.2f;
    set_camera(s, {0.0f, -200.0f, -1150.0f}, {0.0f, 0.0f, 0.0f});
    // 3Dテキスト: 前面に割り当て
    add_dialog_text(s);
    TextLook look = text_look("B");
    look.text.size = 260.0f;
    look.text.depth = 50.0f;
    look.bevel.width = 6.0f;
    look.bevel.depth = 6.0f;
    look.face_material = MaterialPreset::Silver;
    look.transform.position = {490.0f, 100.0f, 0.0f};
    look.transform.rotation = {-20.0f, 32.0f, 0.0f};
    Material face = make_named_preset(MaterialPreset::Gold);
    face.roughness = 0.3f;
    height(face, 1.5f, 0.1f);
    const std::string face_id = add_material(s, std::move(face));
    for (Object& o : s.objects) {
        if (o.id == kTextObjectId) assign_slot_material(s, o, kSlotFront, face_id);
    }
    return make("materials_height",
                "高さの画像: 強さ 0 / 5% / 15% / 反転、金の球・三面投影とねじり・法線と基本色の星・切り抜き・3Dテキスト、遠くまで続く床",
                frame_of(s, 0.0, &look));
}

// 43. 質感「なし」(M2-12): 足したままのオブジェクトと、新しい 3Dテキストの初めの状態 (縁取り・ベベル・質感なし) は白 (非金属)
TestScene materials_unassigned() {
    Scene s = make_default_stage(base_settings());
    const auto place = [&](const std::string& id, Vec3 position, Vec3 rotation) -> Object& {
        Object& o = object(s, id);
        o.transform.position = position;
        o.transform.rotation = rotation;
        return o;
    };
    place(add_shape(s, BasicShapeKind::Box), {-430.0f, -180.0f, 0.0f}, {-15.0f, 30.0f, 0.0f});
    place(add_extrude(s, ProfileKind::Star), {-140.0f, -180.0f, 0.0f}, {-15.0f, 25.0f, 0.0f});
    place(add_revolve(s), {150.0f, -180.0f, 0.0f}, {-20.0f, 0.0f, 0.0f});
    // 側面だけ割り当てると、前面は「なし」のまま
    Object& heart = place(add_extrude(s, ProfileKind::Heart), {430.0f, -180.0f, 0.0f}, {-15.0f, -40.0f, 0.0f});
    set_slot_material(s, heart, kSlotSide, MaterialPreset::Gold, {1.0f, 1.0f, 1.0f});
    add_dialog_text(s);
    TextLook look = text_look("Text");
    look.text.size = 300.0f;
    look.bevel.width = 0.0f;
    look.face_material = look.side_material = kUnassignedLook;
    look.transform.position = {0.0f, 170.0f, 0.0f};
    look.transform.rotation = {-10.0f, 20.0f, 0.0f};
    return make("materials_unassigned", "質感「なし」: 足したままの箱・星・回転体、側面だけ金のハート、初めの状態の 3Dテキスト",
                frame_of(s, 0.0, &look));
}

// 44. 巻く半径 (M2-16。始めの半径・終わりの半径): 左 = 円すい (終わり 0%・長さ 100%)、中の左 = 両端が細い形 (始め・終わり 0%・
//     端を丸める)、中の右 = 平らなうずまき (奥行き 0・終わり 8%)、右 = 四角いレールと四角い断面 (終わり 30%。角・まっすぐな辺)
TestScene helix_coil() {
    Scene s = make_default_stage(base_settings());
    const auto coil = [&](Vec3 position, Vec3 rotation, float scale, MaterialPreset preset) -> Object& {
        Object& o = object(s, add_helix(s));
        o.transform.position = position;
        o.transform.rotation = rotation;
        o.transform.scale = {scale, scale, scale};
        set_slot_material(s, o, kSlotFront, preset, {1.0f, 1.0f, 1.0f});
        return o;
    };
    Object& cone = coil({-480.0f, 130.0f, 0.0f}, {70.0f, 0.0f, 0.0f}, 0.9f, MaterialPreset::Gold);
    cone.sweep.turns = 5.0f;
    cone.sweep.depth = 60.0f;
    cone.sweep.coil_end = 0.0f;
    cone.sweep.coil_end_range = 100.0f;
    Object& spindle = coil({-160.0f, 180.0f, 0.0f}, {80.0f, 0.0f, 0.0f}, 0.8f, MaterialPreset::Silver);
    spindle.sweep.turns = 8.0f;
    spindle.sweep.depth = 56.0f;
    spindle.sweep.coil_start = 0.0f;
    spindle.sweep.coil_end = 0.0f;
    spindle.sweep.round_ends = true;
    Object& flat = coil({160.0f, 0.0f, 0.0f}, {-20.0f, 25.0f, 0.0f}, 0.9f, MaterialPreset::RedMetal);
    flat.sweep.depth = 0.0f;
    flat.sweep.coil_end = 8.0f;
    flat.sweep.coil_end_range = 100.0f;
    flat.sweep.round_ends = true;
    Object& square = coil({470.0f, 90.0f, 0.0f}, {65.0f, 0.0f, 20.0f}, 0.7f, MaterialPreset::Gold);
    square.sweep.section_kind = SweepSectionKind::Path;
    const auto box = [](float r) {
        PathContour c;
        c.closed = true;
        for (const text3d::Vec2 p : {text3d::Vec2{-r, -r}, {r, -r}, {r, r}, {-r, r}}) c.points.push_back({p, {}, {}, false});
        return ProfilePath{c};
    };
    square.sweep.section = box(14.0f);
    square.sweep.rail = box(140.0f);
    square.sweep.depth = 70.0f;
    square.sweep.coil_end = 30.0f;
    square.sweep.coil_end_range = 100.0f;
    return make("helix_coil", "巻く半径: 円すい・両端が細い螺旋・平らなうずまき・四角いレール", frame_of(s, 0.0, nullptr));
}

// 45. くり抜き・合体したグループの変形 (M2-17): 溝を彫った文字のアーチ (縁取り・切り口も一緒に曲がる)・穴の開いた柱のねじり・
//     回したグループの中で曲げた子と一緒に先細り・合体した棒の波打ち。平行ライトの影 (影だけの床)
TestScene boolean_deforms() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    TextLook look = text_look("GROOVE");
    look.text.size = 200.0f;
    look.text.depth = 60.0f;
    look.bevel.width = 5.0f;
    look.bevel.depth = 5.0f;
    look.border_count = 1;
    look.borders[0].width = 8.0f;
    look.borders[0].material = MaterialPreset::Silver;
    const auto group = [&s](Vec3 position, Vec3 rotation) {
        const std::string id = add_boolean_group(s);
        Object& g = object(s, id);
        g.transform.position = position;
        g.transform.rotation = rotation;
        return id;
    };
    const auto member = [&s](const std::string& gid, BasicShapeKind kind, Vec3 position, Vec3 size, MaterialPreset preset,
                             BooleanOp op) -> Object& {
        Object& o = shape(s, kind, position, preset);
        o.shape.size = size;
        o.parent = gid;
        o.boolean_op = op;
        return o;
    };
    const auto deform = [&s](const std::string& id, DeformType type, DeformAxis axis, float amount, float base) -> Deformer& {
        Object& o = object(s, id);
        Deformer d = make_deformer(type);
        d.id = next_deformer_id(o.deforms);
        d.axis = axis;
        d.amount = amount;
        d.base = base;
        o.deforms.push_back(std::move(d));
        return o.deforms.back();
    };
    // 文字の横の溝 (切り口は赤) ごとアーチにする
    {
        const std::string gid = group({0.0f, -170.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
        object(s, kTextObjectId).parent = gid;
        member(gid, BasicShapeKind::Box, {0.0f, 0.0f, -40.0f}, {1200.0f, 30.0f, 60.0f}, MaterialPreset::RedMetal,
               BooleanOp::Subtract);
        deform(gid, DeformType::Bend, DeformAxis::X, -70.0f, 50.0f);
    }
    // 前から 3 つ穴を開けた柱を 90 度ねじる
    {
        const std::string gid = group({-450.0f, 170.0f, 0.0f}, {-10.0f, 20.0f, 0.0f});
        member(gid, BasicShapeKind::Box, {0.0f, 0.0f, 0.0f}, {110.0f, 300.0f, 110.0f}, MaterialPreset::Gold,
               BooleanOp::Subtract);
        for (const float y : {-90.0f, 0.0f, 90.0f}) {
            Object& hole = member(gid, BasicShapeKind::Cylinder, {0.0f, y, 0.0f}, {60.0f, 300.0f, 60.0f},
                                  MaterialPreset::Chrome, BooleanOp::Subtract);
            hole.transform.rotation = {90.0f, 0.0f, 0.0f};
        }
        deform(gid, DeformType::Twist, DeformAxis::Y, 90.0f, 50.0f);
    }
    // 自分で曲げた円柱 (形に焼き込む) で彫った板を、グループの変形で先細りにする
    {
        const std::string gid = group({-90.0f, 180.0f, 0.0f}, {-25.0f, 25.0f, 10.0f});
        member(gid, BasicShapeKind::Box, {0.0f, 0.0f, 0.0f}, {260.0f, 260.0f, 80.0f}, MaterialPreset::BlueMetal,
               BooleanOp::Subtract);
        Object& rod = member(gid, BasicShapeKind::Cylinder, {0.0f, 0.0f, -40.0f}, {50.0f, 360.0f, 50.0f},
                             MaterialPreset::Gold, BooleanOp::Subtract);
        deform(rod.id, DeformType::Bend, DeformAxis::Y, 120.0f, 50.0f);
        deform(gid, DeformType::Taper, DeformAxis::Y, 60.0f, 100.0f);
    }
    // 球と 2 本の棒の合体を波打たせる (子は回転・拡大率つき)
    {
        const std::string gid = group({350.0f, 170.0f, 0.0f}, {-20.0f, -20.0f, 0.0f});
        Object& ball = member(gid, BasicShapeKind::Sphere, {0.0f, 0.0f, 0.0f}, {100.0f, 100.0f, 100.0f},
                              MaterialPreset::PinkGold, BooleanOp::Subtract);
        ball.transform.scale = {1.4f, 1.4f, 1.4f};
        for (const float y : {-26.0f, 26.0f}) {
            Object& bar = member(gid, BasicShapeKind::Cylinder, {0.0f, y, 0.0f}, {36.0f, 460.0f, 36.0f},
                                 MaterialPreset::Silver, BooleanOp::Union);
            bar.transform.rotation = {0.0f, 0.0f, 90.0f};
        }
        Deformer& wave = deform(gid, DeformType::Wave, DeformAxis::X, 30.0f, 0.0f);
        wave.wavelength = 230.0f;
    }
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 340.0f, 100.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {2400.0f, 1600.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    floor.shadow.only = true;
    light(s, LightType::Directional, {-300.0f, -800.0f, -400.0f}, {0.0f, 150.0f, 100.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    return make("boolean_deforms", "くり抜き・合体の変形: 溝のある文字のアーチ・穴の開いた柱のねじり・曲げた溝と先細り・合体の波打ち・影",
                frame_of(s, 0.0, &look));
}

// 46. 厚みの分割の底「1 つ内側と同じ」に、内側の縁のグラデーション・発光も出る (M2-19)。ダイアログの文字 1 つ:
//     文字 = 前面・ベベル・側面のグラデーション (上が黄、下が緑)
//     縁取り 1 = 赤 → 青のグラデーションで光る + 底まで切った溝 (底は文字の側面 = 黄 → 緑)
//     縁取り 2 = 灰色の縁 + 底まで切った溝 (底は縁取り 1 = 赤 → 青で光る)
//     縁取り 3 = 白い縁 + 外へ出した段の帯 (底は縁取り 2 = 灰色のまま、光らない)
TestScene text_groove_inner() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    TextLook look = text_look("G3");
    look.text.size = 420.0f;
    look.text.letter_spacing = 90.0f;
    look.text.depth = 200.0f;
    look.side_material = MaterialPreset::WhitePlastic;
    look.border_count = 3;
    const auto border = [&look](int i, float thickness, float step_back, Vec3 color) -> BorderLook& {
        BorderLook& b = look.borders[static_cast<std::size_t>(i)];
        b.width = 16.0f;
        b.thickness = thickness;
        b.step_back = step_back;
        b.material = MaterialPreset::WhitePlastic;
        b.color = color;
        b.splits = 2;
        b.split_width = 18.0f;
        b.split_depth = 100.0f;
        return b;
    };
    BorderLook& b1 = border(0, 150.0f, 14.0f, {1.0f, 0.03f, 0.02f});
    b1.gradient = true;
    b1.gradient_color = {0.02f, 0.06f, 1.0f};
    b1.glow = 0.5f;
    border(1, 110.0f, 72.0f, {0.18f, 0.2f, 0.22f});
    BorderLook& b3 = border(2, 45.0f, 62.0f, {0.7f, 0.7f, 0.7f});
    b3.splits = 1;
    b3.split_height = 8.0f;
    look.gradient.enabled = true;
    look.gradient.count = 2;
    look.gradient.stops[0] = {{1.0f, 0.75f, 0.05f}, 0.2f};
    look.gradient.stops[1] = {{0.05f, 0.7f, 0.2f}, 0.8f};
    look.gradient.blend = text3d::GradientBlend::Replace;
    look.gradient.target = text3d::GradientTarget::TextWithSide;
    look.transform.position = {-60.0f, 0.0f, 0.0f};
    look.transform.rotation = {-16.0f, 56.0f, 0.0f};
    return make("text_groove_inner",
                "厚みの分割の底「1つ内側と同じ」: 縁取り 1 の底 = 文字のグラデ、縁取り 2 の底 = 縁取り 1 のグラデと発光、縁取り 3 の帯 = 縁取り 2 の灰色",
                frame_of(s, 0.0, &look));
}

// 61・62. 太陽の強い画像の景色 (assets/env_sun.hdr。太陽 = (140000, 118000, 60000) で、16 ビットの小数の上限 65504 を超える) を背景に:
//     左 = 厚いガラスの箱、真ん中 = 金の球、右 = 鏡の球。太陽が映る所に黒や青の点が出ないこと。
//     effects: 被写界深度・ブルーム・グリントを付けても、色の塊 (数でない値が広がったもの) が出ず、画面の端が暗くならないこと
TestScene environment_sun(bool effects) {
    Scene s = make_default_stage(base_settings());
    s.environment.file.path = "env_sun.hdr";
    s.environment.background.show = true;
    Object& box = shape(s, BasicShapeKind::Box, {-420.0f, 20.0f, 120.0f}, MaterialPreset::Glass);
    box.shape.size = {300.0f, 300.0f, 300.0f};
    box.shape.roundness = 40.0f;
    box.transform.rotation = {0.0f, 35.0f, 0.0f};
    for (Material& m : s.materials) {
        if (m.id == box.materials.front) m.thickness = 100.0f;
    }
    shape(s, BasicShapeKind::Sphere, {0.0f, 20.0f, 0.0f}, MaterialPreset::Gold).shape.size = {300.0f, 300.0f, 300.0f};
    shape(s, BasicShapeKind::Sphere, {330.0f, 0.0f, -260.0f}, MaterialPreset::Chrome).shape.size = {260.0f, 260.0f, 260.0f};
    set_camera(s, {0.0f, -80.0f, -1300.0f}, {0.0f, 0.0f, 0.0f});
    if (effects) {
        CameraProps& cam = blur_camera(s, 24.0f);
        cam.focus_target = FocusTarget::Distance;
        cam.focus = 1070.0f;
        s.effects.bloom.intensity = 0.8f;
        s.effects.glint.intensity = 1.0f;
        s.effects.glint.threshold = 2.0f;
        s.effects.glint.length = 0.1f;
    }
    return make(effects ? "environment_sun_effects" : "environment_sun",
                effects ? "太陽の強い景色 (65504 を超える) + 被写界深度・ブルーム・グリント: 青や黒の塊・画面の端の暗い帯が無いこと"
                        : "太陽の強い景色 (65504 を超える): ガラスの箱・金の球・鏡の球の、太陽が映る所に点が出ないこと",
                frame_of(s, 0.0, nullptr));
}

// 47. 環境を背景に (M2-20)。画像の景色 (assets/env_lines.png。細い線の格子) を、向きと傾きのあるカメラで背景に描く:
//     左 = 鏡の球 (同じ景色が映る)、真ん中 = 金の円環、右 = 半透明の箱、下 = 影だけの床 (影が背景に落ちる)。
//     ガラス・被写界深度なし (背景を最後に敷き、そのまま書き出す道)
TestScene environment_background() {
    Scene s = make_default_stage(base_settings());
    s.environment.file.path = "env_lines.png";
    s.environment.resolution = 4096;
    s.environment.rotation = 35.0f;
    s.environment.background.show = true;
    const auto put = [&s](BasicShapeKind kind, Vec3 position, Vec3 size, MaterialPreset preset) -> Material& {
        Object& o = shape(s, kind, position, preset);
        o.shape.size = size;
        for (Material& m : s.materials) {
            if (m.id == o.materials.front) return m;
        }
        throw std::runtime_error("見た目のテスト: 質感が無い");
    };
    put(BasicShapeKind::Sphere, {-460.0f, 40.0f, 0.0f}, {340.0f, 340.0f, 340.0f}, MaterialPreset::Chrome).roughness = 0.0f;
    put(BasicShapeKind::Torus, {0.0f, 40.0f, -60.0f}, {340.0f, 340.0f, 90.0f}, MaterialPreset::Gold);
    Material& film = put(BasicShapeKind::Box, {450.0f, 40.0f, 0.0f}, {260.0f, 260.0f, 260.0f}, MaterialPreset::WhitePlastic);
    film.alpha_mode = AlphaMode::Blend;
    film.opacity = 0.5f;
    put(BasicShapeKind::Plane, {0.0f, 220.0f, 0.0f}, {3000.0f, 2000.0f, 0.0f}, MaterialPreset::WhitePlastic);
    Object& floor = s.objects.back();
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    floor.shadow.only = true;
    light(s, LightType::Directional, {-300.0f, -900.0f, -400.0f}, {0.0f, 0.0f, 0.0f});
    set_camera(s, {500.0f, -260.0f, -1250.0f}, {0.0f, 40.0f, 0.0f});
    for (Object& o : s.objects) {
        if (o.type == ObjectType::Camera) o.camera.roll = 8.0f;
    }
    return make("environment_background", "環境を背景に: 傾いたカメラ・鏡の球・金の円環・半透明の箱・影だけの床",
                frame_of(s, 0.0, nullptr));
}

// 48. 環境を背景に (M2-20): ネオンの景色をぼかし (30%)・暗く (60%)・少し透かす (不透明度 80%)。被写界深度は背景にも掛かり、
//     手前にぼけた球の縁と背景がなめらかに混ざる。右の手前 = 厚いガラスの球 (背景と円環が曲がって透ける)
TestScene environment_background_blur() {
    Scene s = make_default_stage(base_settings());
    s.environment.preset = text3d::EnvPreset::Neon;
    EnvironmentBackground& bg = s.environment.background;
    bg.show = true;
    bg.blur = 0.3f;
    bg.brightness = 0.6f;
    bg.opacity = 0.8f;
    shape(s, BasicShapeKind::Torus, {0.0f, 0.0f, 0.0f}, MaterialPreset::Gold).shape.size = {420.0f, 420.0f, 120.0f};
    shape(s, BasicShapeKind::Sphere, {-330.0f, 60.0f, -620.0f}, MaterialPreset::Chrome).shape.size = {200.0f, 200.0f, 200.0f};
    shape(s, BasicShapeKind::Box, {620.0f, -80.0f, 900.0f}, MaterialPreset::RedMetal).shape.size = {300.0f, 300.0f, 300.0f};
    Object& ball = shape(s, BasicShapeKind::Sphere, {250.0f, 130.0f, -260.0f}, MaterialPreset::Glass);
    ball.shape.size = {260.0f, 260.0f, 260.0f};
    for (Material& m : s.materials) {
        if (m.id != ball.materials.front) continue;
        m.thickness = 150.0f;
        m.see_through = 1.0f;
    }
    set_camera(s, {0.0f, -60.0f, -1400.0f}, {0.0f, 0.0f, 0.0f});
    blur_camera(s, 14.0f);
    return make("environment_background_blur", "環境を背景に: ぼかし 30%・明るさ 60%・不透明度 80%、被写界深度 (手前と奥の物・背景がぼける)、厚いガラスの球",
                frame_of(s, 0.0, nullptr));
}

// 49. 環境の詳しい調節 (M2-21): 屋外の景色を傾け (X 12 度・Z 18 度)、橙色・彩度 40%・コントラスト 140%、映り込み 60%・拡散 180%。
//     鏡の球・金の円環 (映り込みだけ暗い)、白い箱 (拡散だけ明るい)、ガラスの球 (透けた景色は背景と同じ色)
TestScene environment_adjust() {
    Scene s = make_default_stage(base_settings());
    s.environment.preset = text3d::EnvPreset::Sky;
    s.environment.rotation = 50.0f;
    s.environment.background.show = true;
    text3d::EnvAdjust& a = s.environment.adjust;
    a.tilt_x = 12.0f;
    a.tilt_z = 18.0f;
    a.reflection = 0.6f;
    a.diffuse = 1.8f;
    a.tint = {1.0f, 0.82f, 0.62f};
    a.saturation = 0.4f;
    a.contrast = 1.4f;
    shape(s, BasicShapeKind::Sphere, {-480.0f, 0.0f, 0.0f}, MaterialPreset::Chrome).shape.size = {300.0f, 300.0f, 300.0f};
    shape(s, BasicShapeKind::Torus, {-150.0f, 0.0f, 0.0f}, MaterialPreset::Gold).shape.size = {300.0f, 300.0f, 90.0f};
    Object& box = shape(s, BasicShapeKind::Box, {180.0f, 0.0f, 0.0f}, MaterialPreset::WhitePlastic);
    box.shape.size = {220.0f, 220.0f, 220.0f};
    box.transform.rotation = {20.0f, 35.0f, 0.0f};
    shape(s, BasicShapeKind::Sphere, {500.0f, 0.0f, 0.0f}, MaterialPreset::Glass).shape.size = {300.0f, 300.0f, 300.0f};
    set_camera(s, {0.0f, -80.0f, -1300.0f}, {0.0f, 0.0f, 0.0f});
    return make("environment_adjust", "環境の詳しい調節: 傾き・色・彩度・コントラスト、映り込みと拡散の強さ (鏡の球・金の円環・白い箱・ガラスの球)",
                frame_of(s, 0.0, nullptr));
}

// 大気の場面に置く物: 鏡の球・金の円環・白い箱と、地面と同じ色の床
void atmosphere_objects(Scene& s) {
    shape(s, BasicShapeKind::Sphere, {-430.0f, 20.0f, 0.0f}, MaterialPreset::Chrome).shape.size = {320.0f, 320.0f, 320.0f};
    shape(s, BasicShapeKind::Torus, {0.0f, 20.0f, 0.0f}, MaterialPreset::Gold).shape.size = {320.0f, 320.0f, 90.0f};
    Object& box = shape(s, BasicShapeKind::Box, {420.0f, 60.0f, 0.0f}, MaterialPreset::WhitePlastic);
    box.shape.size = {240.0f, 240.0f, 240.0f};
    box.transform.rotation = {0.0f, 35.0f, 0.0f};
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 180.0f, 0.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {2400.0f, 1600.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
}

// 63. 大気 (M2-22) の太陽を望遠 (画角 10 度) で: 半分沈んだ直径 2 度の太陽と地平線、傾けたカメラ。
//     空は画像を引き伸ばさずに画素ごとに計算するので、太陽の縁と地平線がくっきりする
TestScene atmosphere_sun() {
    Scene s = make_default_stage(base_settings());
    s.environment.preset = text3d::EnvPreset::Atmosphere;
    s.environment.rotation = -141.0f;
    s.environment.background.show = true;
    s.environment.atmosphere.sky.sun_elevation = 0.3f;
    s.environment.atmosphere.sky.sun_size = 2.0f;
    shape(s, BasicShapeKind::Torus, {-420.0f, 40.0f, 0.0f}, MaterialPreset::Gold).shape.size = {300.0f, 300.0f, 80.0f};
    set_camera(s, {0.0f, 0.0f, -6000.0f}, {0.0f, 0.0f, 0.0f});
    for (Object& o : s.objects) {
        if (o.type != ObjectType::Camera) continue;
        o.camera.fov = 10.0f;
        o.camera.roll = 10.0f;
    }
    return make("atmosphere_sun", "大気の太陽を望遠で: 半分沈んだ太陽の縁と地平線がくっきり (画角 10 度・傾き 10 度)", frame_of(s, 0.0, nullptr));
}

// 50. 大気 (M2-22) の昼: 太陽の高さ 40 度 (左手前)。青空と地平線、太陽の色の光と影 (床)、鏡の球に映る太陽
TestScene atmosphere_day() {
    Scene s = make_default_stage(base_settings());
    s.environment.preset = text3d::EnvPreset::Atmosphere;
    s.environment.atmosphere.sky.sun_elevation = 40.0f;
    s.environment.background.show = true;
    atmosphere_objects(s);
    set_camera(s, {0.0f, -160.0f, -1300.0f}, {0.0f, -20.0f, 0.0f});
    return make("atmosphere_day", "大気の昼: 太陽の高さ 40 度。青空・太陽の光と影・鏡の球に映る太陽 (鏡の球・金の円環・白い箱・床)",
                frame_of(s, 0.0, nullptr));
}

// 51. 大気 (M2-22) の夕方: 太陽 (直径 3 度) が奥の地平線の近く (キーで 20 → 0 度の途中 = 4 度)、もや 200%。
//     逆光の赤い光と手前へ伸びる影、赤い地平線
TestScene atmosphere_sunset() {
    Scene s = make_default_stage(base_settings());
    s.environment.preset = text3d::EnvPreset::Atmosphere;
    s.environment.rotation = -160.0f;
    s.environment.background.show = true;
    EnvironmentAtmosphere& a = s.environment.atmosphere;
    a.sky.sun_size = 3.0f;
    a.sky.dust = 2.0f;
    a.sun_intensity = 1.5f;
    s.animation.push_back(Track{"environment.atmosphere.sun_elevation", {Key(0.0, {20.0f}), Key(1.0, {0.0f})}});
    atmosphere_objects(s);
    set_camera(s, {0.0f, -120.0f, -1300.0f}, {0.0f, -60.0f, 0.0f});
    return make("atmosphere_sunset", "大気の夕方: 奥の低い太陽 (4 度、キーの途中)・もや 200%・逆光の影 (鏡の球・金の円環・白い箱・床)",
                frame_of(s, 0.8, nullptr));
}

// 52. 配光 (IES。M2-23): 暗い部屋の壁と床。左 = 下向きのポイント (輪のある下向きの光)、中 = 同じ配光のスポット (コーン角で切る)、
//     右 = 注視点で壁へ向けたポイント (5 枚の花びら。右の 1 枚だけ明るい = 向きが合っているか)。箱の影も配光の中に出る
TestScene light_profile() {
    Scene s = make_default_stage(base_settings());
    s.environment.intensity = 0.12f;
    shape(s, BasicShapeKind::Plane, {0.0f, 0.0f, 260.0f}, MaterialPreset::WhitePlastic).shape.size = {2600.0f, 1300.0f, 0.0f};
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 330.0f, 0.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {2600.0f, 1200.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    shape(s, BasicShapeKind::Box, {-560.0f, 260.0f, 60.0f}, MaterialPreset::Gold).shape.size = {110.0f, 140.0f, 110.0f};
    const auto lamp = [&s](LightType type, Vec3 position, Vec3 target, const char* file) -> LightProps& {
        light(s, type, position, target);
        Object& o = s.objects.back();
        o.transform.position = position;
        o.light.type = type;
        o.light.aim = true;
        o.light.target = target;
        o.light.casts_shadows = true;
        o.light.intensity = 2.5f;
        o.light.ies.path = file;
        return o.light;
    };
    lamp(LightType::Point, {-560.0f, -330.0f, 120.0f}, {-560.0f, 330.0f, 121.0f}, "light_downlight.ies").color = {1.0f, 0.86f, 0.7f};
    lamp(LightType::Spot, {-60.0f, -330.0f, 120.0f}, {-60.0f, 330.0f, 121.0f}, "light_downlight.ies").cone = 60.0f;
    lamp(LightType::Point, {500.0f, 0.0f, -260.0f}, {500.0f, 0.0f, 260.0f}, "light_petals.ies").color = {0.7f, 0.85f, 1.0f};
    set_camera(s, {0.0f, -60.0f, -1300.0f}, {0.0f, 0.0f, 0.0f});
    return make("light_profile", "配光 (IES): 輪のある下向きの光のポイントとスポット、壁へ向けた花びらの光 (右の 1 枚だけ明るい)、箱の影",
                frame_of(s, 0.0, nullptr));
}

// 広くぼかした影 (M2-24): 平行な光、拡散 200。床の影に粒が出ず、物に接する所はくっきり
TestScene soft_shadow() {
    Scene s = make_default_stage(base_settings());
    s.environment.intensity = 0.25f;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 200.0f, 0.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {2600.0f, 2000.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    shape(s, BasicShapeKind::Box, {-330.0f, 60.0f, 0.0f}, MaterialPreset::Gold).shape.size = {120.0f, 280.0f, 60.0f};
    shape(s, BasicShapeKind::Torus, {60.0f, 0.0f, 0.0f}, MaterialPreset::RedMetal).shape.size = {260.0f, 260.0f, 60.0f};
    Object& l = light(s, LightType::Directional, {-500.0f, -700.0f, 500.0f}, {0.0f, 100.0f, 0.0f});
    l.light.intensity = 1.5f;
    l.light.shadow_diffusion = 200.0f;
    set_camera(s, {0.0f, -500.0f, -900.0f}, {0.0f, 80.0f, -50.0f});
    return make("soft_shadow", "広くぼかした影 (拡散 200) に粒が出ない", frame_of(s, 0.0, nullptr));
}

// ポイントライトの影 (M2-24): ライトの斜め (面の角の方向) にある文字と箱の影が切れない。広い床・傾いた板
TestScene shadow_point() {
    Scene s = make_default_stage(base_settings());
    s.environment.intensity = 0.12f;
    add_dialog_text(s);
    TextLook look = text_look("3D");
    look.transform.position = {-120.0f, 20.0f, 0.0f};
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 200.0f, 0.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {4000.0f, 3000.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    shape(s, BasicShapeKind::Box, {330.0f, 130.0f, -120.0f}, MaterialPreset::RedMetal).shape.size = {120.0f, 140.0f, 120.0f};
    Object& board = shape(s, BasicShapeKind::Box, {520.0f, 60.0f, 260.0f}, MaterialPreset::WhitePlastic);
    board.shape.size = {300.0f, 20.0f, 300.0f};
    board.transform.rotation = {55.0f, 0.0f, 0.0f};
    Object& l = light(s, LightType::Point, {-700.0f, -650.0f, -700.0f}, {});
    l.light.intensity = 2.2f;
    l.light.shadow_diffusion = 60.0f;
    set_camera(s, {0.0f, -450.0f, -1000.0f}, {40.0f, 60.0f, 0.0f});
    return make("shadow_point", "ポイントライトの影: 斜めの物の影が切れない・広い床でも縁が細かい・傾いた板が黒ずまない", frame_of(s, 0.0, &look));
}

// 被写界深度の層 (M2-25): 手前の大きくぼけた柱がピントの合った箱・床になめらかに重なり、奥の小さな光る球が一様な円になる
TestScene dof_layers() {
    Scene s = make_default_stage(base_settings());
    set_camera(s, {0.0f, -60.0f, -900.0f}, {0.0f, 0.0f, 0.0f});
    CameraProps& cam = blur_camera(s, 26.0f);
    cam.focus_range = 200.0f;
    cam.focus_falloff = 400.0f;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 150.0f, 900.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {5000.0f, 3400.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    shape(s, BasicShapeKind::Box, {-120.0f, 40.0f, 0.0f}, MaterialPreset::Gold).shape.size = {200.0f, 220.0f, 120.0f};
    shape(s, BasicShapeKind::Torus, {210.0f, 20.0f, 60.0f}, MaterialPreset::Silver).shape.size = {240.0f, 240.0f, 60.0f};
    Object& pole = shape(s, BasicShapeKind::Cylinder, {-60.0f, 0.0f, -480.0f}, MaterialPreset::RedMetal);
    pole.shape.size = {40.0f, 700.0f, 40.0f};
    pole.transform.rotation = {0.0f, 0.0f, 12.0f};
    for (int i = 0; i < 9; ++i) {
        Object& o = shape(s, BasicShapeKind::Sphere, {-1200.0f + 300.0f * static_cast<float>(i), -330.0f + 130.0f * static_cast<float>(i % 3), 1500.0f},
                          MaterialPreset::Emissive);
        o.shape.size = {26.0f, 26.0f, 26.0f};
        Material& m = *std::find_if(s.materials.begin(), s.materials.end(), [&](const Material& v) { return v.id == o.materials.front; });
        m.emission = i % 2 == 0 ? Vec3{1.0f, 0.6f, 0.25f} : Vec3{0.4f, 0.7f, 1.0f};
        m.emission_strength = 30.0f;
    }
    return make("dof_layers", "被写界深度: 手前の柱・ピントの箱と輪・奥の光の球", frame_of(s, 0.0, nullptr));
}

// 65. ピントとぼけの大きさ (M2-25b): 85 mm F1.4 のレンズ。ピントは手前の銅の箱から、斜めの列の 3 つ目の金の箱 (グループの中) へ
// 送り終えたところ。手前のぼけは 60%、半径は 24 px まで
TestScene dof_lens() {
    Scene s = make_default_stage(base_settings());
    set_camera(s, {0.0f, -260.0f, -1500.0f}, {0.0f, 0.0f, 0.0f});
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 110.0f, 900.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {6000.0f, 5000.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    Object group;
    group.id = make_unique_id(s, "o");
    group.type = ObjectType::Empty;
    group.transform.position = {0.0f, 0.0f, 300.0f};
    s.objects.push_back(group);
    const std::array<MaterialPreset, 6> presets = {MaterialPreset::Copper, MaterialPreset::BlueMetal, MaterialPreset::Gold,
                                                   MaterialPreset::GreenMetal, MaterialPreset::RedMetal, MaterialPreset::Silver};
    std::array<std::string, 6> ids;
    for (std::size_t i = 0; i < presets.size(); ++i) {
        const float t = static_cast<float>(i);
        Object& o = shape(s, BasicShapeKind::Box, {-125.0f + 95.0f * t, 40.0f, -900.0f + 330.0f * t}, presets[i]);
        o.shape.size = {90.0f, 140.0f, 90.0f};
        o.parent = group.id;
        ids[i] = o.id;
    }
    CameraProps& cam = render_camera(s);
    cam.dof = true;
    cam.fov = fov_from_focal_length(85.0f, static_cast<float>(s.settings.width) / static_cast<float>(s.settings.height));
    cam.focus_target = FocusTarget::Object;
    cam.focus_object = ids[0];
    cam.pull_target = FocusTarget::Object;
    cam.pull_object = ids[2];
    cam.pull = 100.0f;
    cam.f_stop = 1.4f;
    cam.blur_max = 24.0f;
    cam.blur_near = 60.0f;
    return make("dof_lens", "被写界深度: 85 mm F1.4、ピントを手前の箱から 3 つ目の金の箱へ送った、手前のぼけ 60%", frame_of(s, 0.0, nullptr));
}

// 66. ぼけの形 (M2-25c): 5 枚羽根 (丸み 15%・縁の明るさ 40%・縦横比 0.8)。奥の灰色の壁の前と空の前の光の点が、
// 真ん中だけ明るくならず五角形になる (角が上)。手前の光の点は上下が逆
TestScene dof_bokeh() {
    Scene s = make_default_stage(base_settings());
    set_camera(s, {0.0f, 0.0f, -1000.0f}, {0.0f, 0.0f, 0.0f});
    Object& wall = shape(s, BasicShapeKind::Plane, {-1300.0f, 0.0f, 2600.0f}, MaterialPreset::BlackPlastic);
    wall.shape.size = {2600.0f, 4000.0f, 0.0f};
    shape(s, BasicShapeKind::Torus, {0.0f, 40.0f, 0.0f}, MaterialPreset::Gold).shape.size = {260.0f, 260.0f, 70.0f};
    const auto light = [&](Vec3 at, float size, Vec3 color, float strength) {
        Object& o = shape(s, BasicShapeKind::Sphere, at, MaterialPreset::Emissive);
        o.shape.size = {size, size, size};
        Material& m = *std::find_if(s.materials.begin(), s.materials.end(), [&](const Material& v) { return v.id == o.materials.front; });
        m.emission = color;
        m.emission_strength = strength;
    };
    for (int i = 0; i < 8; ++i) {
        const float t = static_cast<float>(i);
        light({-1050.0f + 300.0f * t, i % 2 == 0 ? -430.0f : -230.0f, 1500.0f}, 30.0f, i % 2 == 0 ? Vec3{1.0f, 0.55f, 0.2f} : Vec3{0.35f, 0.65f, 1.0f}, 40.0f);
    }
    light({-120.0f, 105.0f, -550.0f}, 8.0f, {1.0f, 0.5f, 0.7f}, 60.0f);
    light({120.0f, 105.0f, -550.0f}, 8.0f, {0.5f, 1.0f, 0.6f}, 60.0f);
    CameraProps& cam = blur_camera(s, 130.0f);  // 奥の光の半径は、壁・空の約 半分
    cam.focus_range = 200.0f;
    cam.focus_falloff = 2600.0f;
    cam.blur_near = 250.0f;
    cam.aperture_shape = ApertureShape::Polygon;
    cam.blades = 5;
    cam.blade_round = 15.0f;
    cam.bokeh_aspect = 0.8f;
    cam.bokeh_rim = 40.0f;
    return make("dof_bokeh", "ぼけの形: 5 枚羽根・丸み 15%・縁の明るさ 40%・縦横比 0.8。奥は角が上、手前は逆", frame_of(s, 0.0, nullptr));
}

// 67. 高品質 (M2-25d): レンズの位置をずらして 37 回描いた平均。手前の箱の上の面と、柱・箱・輪の裏に隠れた光が、縁から見える。
// 厚いガラスの球は後ろの物を曲げて見せ、背景の環境もぼける。ピントの範囲 (150 px)・最大ぼけ半径・手前のぼけ 80% も効く
TestScene dof_high() {
    Scene s = make_default_stage(base_settings());
    s.environment.preset = text3d::EnvPreset::Neon;
    s.environment.background.show = true;
    s.environment.background.brightness = 0.5f;
    set_camera(s, {0.0f, -100.0f, -1000.0f}, {0.0f, 0.0f, 0.0f});
    shape(s, BasicShapeKind::Box, {-250.0f, 10.0f, -380.0f}, MaterialPreset::Copper).shape.size = {170.0f, 170.0f, 170.0f};
    shape(s, BasicShapeKind::Torus, {60.0f, 0.0f, 0.0f}, MaterialPreset::Gold).shape.size = {260.0f, 260.0f, 80.0f};
    Object& pole = shape(s, BasicShapeKind::Cylinder, {110.0f, 0.0f, -480.0f}, MaterialPreset::RedMetal);
    pole.shape.size = {30.0f, 700.0f, 30.0f};
    pole.transform.rotation = {0.0f, 0.0f, 12.0f};
    Object& ball = shape(s, BasicShapeKind::Sphere, {290.0f, 60.0f, -160.0f}, MaterialPreset::Glass);
    ball.shape.size = {200.0f, 200.0f, 200.0f};
    for (Material& m : s.materials) {
        if (m.id != ball.materials.front) continue;
        m.thickness = 120.0f;
        m.see_through = 1.0f;
    }
    for (int i = 0; i < 12; ++i) {
        Object& o = shape(s, BasicShapeKind::Sphere, {-1100.0f + 200.0f * static_cast<float>(i), -260.0f + 190.0f * static_cast<float>(i % 3), 1500.0f},
                          MaterialPreset::Emissive);
        o.shape.size = {30.0f, 30.0f, 30.0f};
        Material& m = *std::find_if(s.materials.begin(), s.materials.end(), [&](const Material& v) { return v.id == o.materials.front; });
        m.emission = i % 2 == 0 ? Vec3{1.0f, 0.6f, 0.25f} : Vec3{0.4f, 0.7f, 1.0f};
        m.emission_strength = 40.0f;
    }
    CameraProps& cam = render_camera(s);
    cam.dof = true;
    cam.f_stop = 0.7f;
    cam.focus_range = 150.0f;
    cam.blur_max = 90.0f;
    cam.blur_near = 80.0f;
    cam.aperture_shape = ApertureShape::Polygon;
    cam.blades = 6;
    cam.bokeh_rim = 30.0f;
    TestScene t = make("dof_high", "被写界深度の高品質 (37 回): 手前の箱の上の面・柱と箱に隠れた光・ガラスの球・背景", frame_of(s, 0.0, nullptr));
    t.quality.dof = DofQuality::High;
    return t;
}

// 55. シェーダーの種類 (M2-26)。列 = 標準の金・トゥーン (非金属)・トゥーン (金属、4 段)・フレネル (ガラス)・ベルベット・フラット。
// 上 = 球、下 = 輪 (木目の画像。フレネルはガラスのまま)。横からの光と影つき
TestScene shader_types() {
    Scene s = make_default_stage(base_settings());
    s.environment.intensity = 0.8f;
    const auto front = [&s](const Object& o) -> Material& {
        return *std::find_if(s.materials.begin(), s.materials.end(), [&](const Material& v) { return v.id == o.materials.front; });
    };
    Object& wall = shape(s, BasicShapeKind::Plane, {0.0f, 0.0f, 160.0f}, MaterialPreset::Plastic);
    wall.shape.size = {2600.0f, 1400.0f, 0.0f};
    front(wall).base_color = {0.06f, 0.07f, 0.10f};
    struct Look {
        MaterialPreset preset;
        ShaderType shader;
        Vec3 color;
    };
    const Look looks[] = {
        {MaterialPreset::Gold, ShaderType::Standard, {1.0f, 0.766f, 0.336f}},
        {MaterialPreset::Plastic, ShaderType::Toon, {0.85f, 0.08f, 0.06f}},
        {MaterialPreset::Gold, ShaderType::Toon, {1.0f, 0.70f, 0.18f}},
        {MaterialPreset::Glass, ShaderType::Fresnel, {0.95f, 0.97f, 1.0f}},
        {MaterialPreset::Plastic, ShaderType::Velvet, {0.25f, 0.0f, 0.03f}},
        {MaterialPreset::Plastic, ShaderType::Flat, {0.05f, 0.35f, 0.80f}},
    };
    for (int row = 0; row < 2; ++row) {
        for (int i = 0; i < static_cast<int>(std::size(looks)); ++i) {
            const Look& look = looks[i];
            const Vec3 at{-425.0f + 170.0f * static_cast<float>(i), row == 0 ? -110.0f : 110.0f, 0.0f};
            Object& o = shape(s, row == 0 ? BasicShapeKind::Sphere : BasicShapeKind::Torus, at, look.preset);
            o.shape.size = row == 0 ? Vec3{160.0f, 160.0f, 160.0f} : Vec3{170.0f, 170.0f, 56.0f};
            Material& m = front(o);
            if (row == 1 && look.shader != ShaderType::Fresnel) {
                m.texture(TextureKind::BaseColor).file.path = "builtin:wood_color";
                m.projection = UvProjection::Box;
            }
            m.base_color = row == 1 && look.shader != ShaderType::Fresnel ? look.color * 2.0f : look.color;
            m.shader = look.shader;
            if (i == 2) m.toon.steps = 4;
            m.fresnel.brightness = 1.5f;
            m.velvet.color = {1.0f, 0.45f, 0.5f};
        }
    }
    Object& l = light(s, LightType::Directional, {-600.0f, -500.0f, -700.0f}, {0.0f, 0.0f, 0.0f});
    l.light.intensity = 0.8f;
    set_camera(s, {0.0f, 0.0f, -820.0f}, {0.0f, 0.0f, 0.0f});
    return make("shader_types", "シェーダーの種類: 標準・トゥーン (非金属・金属)・フレネル (ガラス)・ベルベット・フラット。下の段は木目の画像",
                frame_of(s, 0.0, nullptr));
}

// 56. シェーダーの種類 (M2-26) の描く道: 左 = 文字 (前面は金のトゥーン + グラデーション、縁取りはフラット、2 文字目はフェードの途中)、
// 右 = モデルのメッシュごとの質感 (胴 = ベルベット、頭 = フレネルのガラス、腕 = トゥーン、ほかはファイルのまま = 標準)
Scene shader_objects_scene(const std::string& assets_dir) {
    Scene s = make_default_stage(base_settings());
    Object& robot = model(s, assets_dir, "robot.obj", {330.0f, -10.0f, 0.0f});
    robot.model.size = 480.0f;
    robot.transform.rotation = {-12.0f, 28.0f, 0.0f};
    const std::string robot_id = robot.id;
    const auto assign = [&](std::vector<std::string> meshes, MaterialPreset preset, ShaderType shader, Vec3 color) {
        const std::string id = add_material(s, "割り当て", preset);
        for (Material& m : s.materials) {
            if (m.id != id) continue;
            m.shader = shader;
            m.base_color = color;
        }
        if (assign_mesh_material(s, object(s, robot_id), meshes, id).empty()) throw std::runtime_error("見た目のテスト: 割り当てられない");
    };
    assign({"Body"}, MaterialPreset::Plastic, ShaderType::Velvet, {0.10f, 0.02f, 0.25f});
    assign({"Head"}, MaterialPreset::Glass, ShaderType::Fresnel, {0.95f, 0.97f, 1.0f});
    assign({"Arm.L", "Arm.R"}, MaterialPreset::Plastic, ShaderType::Toon, {0.9f, 0.25f, 0.05f});
    light(s, LightType::Directional, {-300.0f, -600.0f, -500.0f}, {0.0f, 0.0f, 0.0f});
    add_dialog_text(s);
    TextAnimator type = make_text_animator(TextAnimKind::Typewriter, "textanim1");
    type.start = 0.0f;
    type.type_speed = 3.0f;
    type.type_fade = 0.4f;
    s.text_animators.push_back(type);
    TextLook look = text_look("SH");
    look.text.size = 300.0f;
    look.text.letter_spacing = 60.0f;
    look.face_material = MaterialPreset::Gold;
    look.border_count = 1;
    look.borders[0].width = 14.0f;
    look.borders[0].material = MaterialPreset::ColorMetal;
    look.borders[0].color = {0.02f, 0.05f, 0.30f};
    look.gradient.enabled = true;
    look.gradient.count = 2;
    look.gradient.stops[0] = {{1.0f, 0.95f, 0.4f}, 0.1f};
    look.gradient.stops[1] = {{0.95f, 0.25f, 0.05f}, 0.9f};
    look.gradient.blend = text3d::GradientBlend::Replace;
    look.transform.position = {-270.0f, 0.0f, 0.0f};
    look.transform.rotation = {-8.0f, 24.0f, 0.0f};
    Scene shown = frame_of(s, 0.5, &look);
    // ダイアログの文字の質感の種類を変える操作は無いので、描く瞬間のシーンで変える
    Object& text = object(shown, kTextObjectId);
    const std::string face = text.materials.front, border = text.borders.at(0).material;
    for (Material& m : shown.materials) {
        if (m.id == face) m.shader = ShaderType::Toon;
        if (m.id == border) m.shader = ShaderType::Flat;
    }
    return shown;
}

TestScene shader_objects(const std::string& assets_dir) {
    return make("shader_objects",
                "シェーダーの種類: 文字 (前面トゥーン + グラデ・縁取りフラット・フェード中) とモデル (胴ベルベット・頭フレネル・腕トゥーン・ほかは標準)",
                shader_objects_scene(assets_dir));
}

// 68. 同じシーンを被写界深度の高品質 (M2-25d) で: 奥行きの区切りに分けて何回も描いても、種類の付いた文字・フェード中の文字・
// モデルが欠けない。ピントは文字の後ろの端のあたり
TestScene shader_dof_high(const std::string& assets_dir) {
    Scene s = shader_objects_scene(assets_dir);
    CameraProps& cam = render_camera(s);
    cam.dof = true;
    cam.focus_target = FocusTarget::Distance;
    cam.focus = 1150.0f;
    cam.blur_mode = BlurMode::Lens;
    cam.f_stop = 0.5f;
    TestScene t = make("shader_dof_high", "シェーダーの種類 + 被写界深度の高品質 (19 回): 文字・フェード中の文字・モデルが欠けない", std::move(s));
    t.quality.dof = DofQuality::High;
    t.quality.dof_views = 19;
    return t;
}

// 57. シェーダーの種類の 2 本目 (M2-27)。列 = クリアコート (赤いメタル)・ヘアライン (銀、斜め)・ヘアライン (金、円に沿う)・ラメ (青)・
// サブサーフェス・ハーフトーン。上 = 球、下 = 板・円盤・輪。左手前からの光と、右奥からの光 (サブサーフェスの透け)
TestScene shader_layers() {
    Scene s = make_default_stage(base_settings());
    s.environment.intensity = 0.8f;
    const auto front = [&s](const Object& o) -> Material& {
        return *std::find_if(s.materials.begin(), s.materials.end(), [&](const Material& v) { return v.id == o.materials.front; });
    };
    Object& wall = shape(s, BasicShapeKind::Plane, {0.0f, 0.0f, 220.0f}, MaterialPreset::Plastic);
    wall.shape.size = {2600.0f, 1400.0f, 0.0f};
    front(wall).base_color = {0.06f, 0.07f, 0.10f};
    struct Look {
        MaterialPreset preset;
        ShaderType shader;
        Vec3 color;
        float roughness;
        BasicShapeKind below;
    };
    const Look looks[] = {
        {MaterialPreset::RedMetal, ShaderType::Clearcoat, {0.80f, 0.04f, 0.03f}, 0.5f, BasicShapeKind::Torus},
        {MaterialPreset::Silver, ShaderType::Hairline, {0.92f, 0.93f, 0.95f}, 0.25f, BasicShapeKind::Box},
        {MaterialPreset::Gold, ShaderType::Hairline, {1.0f, 0.766f, 0.336f}, 0.25f, BasicShapeKind::Cylinder},
        {MaterialPreset::Plastic, ShaderType::Glitter, {0.02f, 0.05f, 0.35f}, 0.3f, BasicShapeKind::Box},
        {MaterialPreset::Plastic, ShaderType::Subsurface, {0.30f, 0.20f, 0.15f}, 0.35f, BasicShapeKind::Torus},
        {MaterialPreset::Plastic, ShaderType::Halftone, {0.95f, 0.75f, 0.10f}, 0.4f, BasicShapeKind::Box},
    };
    for (int row = 0; row < 2; ++row) {
        for (int i = 0; i < static_cast<int>(std::size(looks)); ++i) {
            const Look& look = looks[i];
            const BasicShapeKind kind = row == 0 ? BasicShapeKind::Sphere : look.below;
            const Vec3 at{-425.0f + 170.0f * static_cast<float>(i), row == 0 ? -110.0f : 110.0f, 0.0f};
            Object& o = shape(s, kind, at, look.preset);
            o.shape.size = {160.0f, 160.0f, 160.0f};
            if (kind == BasicShapeKind::Torus) o.shape.size = {170.0f, 170.0f, 56.0f};
            if (kind == BasicShapeKind::Box) {
                o.shape.size = {140.0f, 140.0f, 50.0f};
                o.transform.rotation = {-14.0f, 24.0f, 0.0f};
            }
            if (kind == BasicShapeKind::Cylinder) {
                o.shape.size = {150.0f, 50.0f, 150.0f};
                o.transform.rotation = {70.0f, 0.0f, 0.0f};  // 平らな面をこちらへ
            }
            Material& m = front(o);
            m.shader = look.shader;
            m.base_color = look.color;
            m.roughness = look.roughness;
            m.hairline.angle = 30.0f;
            m.hairline.size = m.glitter.size = 5.0f;
            m.halftone.size = 28.0f;
            m.halftone.border = row == 0 ? 1.0f : 2.0f;
            if (i == 2) m.hairline.shape = text3d::HairlineShape::CircleY;
        }
    }
    light(s, LightType::Directional, {-600.0f, -500.0f, -700.0f}, {0.0f, 0.0f, 0.0f}).light.intensity = 0.8f;
    light(s, LightType::Directional, {900.0f, -300.0f, 500.0f}, {0.0f, 0.0f, 0.0f}).light.intensity = 1.0f;
    set_camera(s, {0.0f, 0.0f, -820.0f}, {0.0f, 0.0f, 0.0f});
    return make("shader_layers",
                "シェーダーの種類: クリアコート・ヘアライン (斜め / 円)・ラメ・サブサーフェス・ハーフトーン。右奥からの光つき",
                frame_of(s, 0.0, nullptr));
}

// 文字のヘアライン・ラメ・クリアコート (M2-27)。文字ごとに回る動きの途中でも、筋と粒が文字に貼り付いて一緒に回る
TestScene shader_text() {
    Scene s = make_default_stage(base_settings());
    light(s, LightType::Directional, {-300.0f, -600.0f, -500.0f}, {0.0f, 0.0f, 0.0f});
    add_dialog_text(s);
    TextAnimator swing = make_text_animator(TextAnimKind::Wiggle, "textanim1");
    swing.rotation = {0.0f, 25.0f, 40.0f};
    s.text_animators.push_back(swing);
    TextLook look = text_look("777");
    look.text.size = 480.0f;
    look.text.letter_spacing = 40.0f;
    look.face_material = MaterialPreset::Gold;
    look.border_count = 2;
    look.borders[0].width = 12.0f;
    look.borders[0].material = MaterialPreset::RedMetal;
    look.borders[1].width = 12.0f;
    look.borders[1].material = MaterialPreset::ColorMetal;
    look.borders[1].color = {0.02f, 0.05f, 0.30f};
    look.transform.rotation = {-8.0f, 20.0f, 0.0f};
    Scene shown = frame_of(s, 0.6, &look);
    Object& text = object(shown, kTextObjectId);
    const std::string face = text.materials.front, inner = text.borders.at(0).material, outer = text.borders.at(1).material;
    for (Material& m : shown.materials) {
        if (m.id == face) m.shader = ShaderType::Hairline;
        if (m.id == inner) m.shader = ShaderType::Clearcoat;
        if (m.id == outer) m.shader = ShaderType::Glitter;
    }
    return make("shader_text", "シェーダーの種類: 文字の前面ヘアライン・内側の縁クリアコート・外側の縁ラメ。文字ごとに回っている途中",
                std::move(shown));
}

// 変形のノイズ (M2-28): 縁取り・ベベルつきの文字 (縁取りと文字がずれずに一緒に動く)・なめらかな球・とがった球・
// 前面だけでこぼこの箱 (側面はまっすぐ)・ノイズの後にねじった柱・横の溝を彫ったグループ。平行ライトの影も同じ形
TestScene deform_noise() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    TextLook look = text_look("NOISE");
    look.text.size = 230.0f;
    look.text.depth = 60.0f;
    look.bevel.width = 6.0f;
    look.bevel.depth = 6.0f;
    look.border_count = 1;
    look.borders[0].width = 10.0f;
    look.borders[0].material = MaterialPreset::Silver;
    look.transform.position = {0.0f, -190.0f, 0.0f};
    const auto add_noise = [](Object& o, float amount, float size, int detail) -> Deformer& {
        Deformer d = make_deformer(DeformType::Noise);
        d.id = next_deformer_id(o.deforms);
        d.amount = amount;
        d.wavelength = size;
        d.detail = detail;
        o.deforms.push_back(std::move(d));
        return o.deforms.back();
    };
    add_noise(object(s, kTextObjectId), 24.0f, 110.0f, 2);
    Object& rock = shape(s, BasicShapeKind::Sphere, {-490.0f, 140.0f, 0.0f}, MaterialPreset::Chrome);
    rock.shape.size = {210.0f, 210.0f, 210.0f};
    add_noise(rock, 45.0f, 120.0f, 1);
    Object& spiky = shape(s, BasicShapeKind::Sphere, {-240.0f, 140.0f, 0.0f}, MaterialPreset::WhitePlastic);
    spiky.shape.size = {210.0f, 210.0f, 210.0f};
    add_noise(spiky, 45.0f, 130.0f, 3).noise = text3d::NoiseKind::Ridged;
    Object& front = shape(s, BasicShapeKind::Box, {10.0f, 140.0f, 0.0f}, MaterialPreset::Gold);
    front.shape.size = {200.0f, 200.0f, 80.0f};
    front.transform.rotation = {0.0f, 25.0f, 0.0f};
    add_noise(front, 30.0f, 60.0f, 2).axes = {0.0f, 0.0f, 100.0f};
    Object& column = shape(s, BasicShapeKind::Box, {250.0f, 140.0f, 0.0f}, MaterialPreset::RedMetal);
    column.shape.size = {100.0f, 250.0f, 100.0f};
    Deformer& moving = add_noise(column, 16.0f, 70.0f, 2);
    moving.phase = 130.0f;
    moving.offset = {20.0f, 40.0f, 0.0f};
    Deformer twist = make_deformer(DeformType::Twist);
    twist.id = next_deformer_id(column.deforms);
    twist.axis = DeformAxis::Y;
    twist.amount = 120.0f;
    column.deforms.push_back(twist);
    const std::string gid = add_boolean_group(s);
    object(s, gid).transform.position = {480.0f, 140.0f, 0.0f};
    object(s, gid).transform.rotation = {0.0f, -25.0f, 0.0f};
    Object& body = shape(s, BasicShapeKind::Box, {0.0f, 0.0f, 0.0f}, MaterialPreset::BlueMetal);
    body.shape.size = {180.0f, 200.0f, 120.0f};
    body.parent = gid;
    Object& groove = shape(s, BasicShapeKind::Box, {0.0f, 0.0f, -60.0f}, MaterialPreset::Gold);
    groove.shape.size = {240.0f, 50.0f, 70.0f};
    groove.parent = gid;
    groove.boolean_op = BooleanOp::Subtract;
    add_noise(object(s, gid), 22.0f, 90.0f, 2);
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 290.0f, 0.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {2600.0f, 1200.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    light(s, LightType::Directional, {-400.0f, -700.0f, -500.0f}, {0.0f, 0.0f, 0.0f}).light.shadow_diffusion = 0.0f;
    return make("deform_noise", "変形のノイズ: 文字・球 (なめらか / とがり)・前面だけの箱・ねじりとの重ね・くり抜いたグループ・影",
                frame_of(s, 0.0, &look));
}

// 高さの画像で形も凹凸 (M2-29。質感の「形も凹凸」): 文字の前面・側面、同じ質感で「形も凹凸」だけがオフの箱 (模様だけ) とオンの箱、
// 球、角の丸い箱、彫ってからねじった柱、横の溝を彫ったグループ。輪郭と、平行ライトの影も凹凸になる
TestScene height_relief() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    TextLook look = text_look("RELIEF");
    look.text.size = 230.0f;
    look.text.depth = 60.0f;
    look.bevel.width = 5.0f;
    look.bevel.depth = 5.0f;
    look.transform.position = {0.0f, -190.0f, 0.0f};
    look.transform.rotation = {0.0f, 18.0f, 0.0f};
    const auto relief = [&s](const Object& o, float scale, float amount) -> Material& {
        const auto m = std::find_if(s.materials.begin(), s.materials.end(), [&](const Material& x) { return x.id == o.materials.front; });
        if (m == s.materials.end()) throw std::runtime_error("見た目のテスト: 質感が無い: " + o.materials.front);
        TextureSlot& t = m->texture(TextureKind::Height);
        t.file.path = "tex_height.png";
        t.scale_x = t.scale_y = scale;
        m->height_scale = amount;
        m->relief = true;
        return *m;
    };
    {
        Object& text = object(s, kTextObjectId);
        const std::string id = add_material(s, "彫った金", MaterialPreset::Gold);
        for (const int slot : {kSlotFront, kSlotBevel, kSlotSide, kSlotBack}) assign_slot_material(s, text, slot, id);
        relief(text, 1.0f, 0.06f).projection = UvProjection::Box;
    }
    const auto box = [&](float x, float amount, float roundness) -> Object& {
        Object& o = shape(s, BasicShapeKind::Box, {x, 130.0f, 0.0f}, MaterialPreset::WhitePlastic);
        o.shape.size = {170.0f, 170.0f, 170.0f};
        o.shape.roundness = roundness;
        o.transform.rotation = {-20.0f, 35.0f, 0.0f};
        Material& m = relief(o, 1.0f, amount);
        m.base_color = {0.35f, 0.09f, 0.05f};
        m.roughness = 0.5f;
        return o;
    };
    {
        const std::string id = box(-520.0f, 0.1f, 0.0f).materials.front;
        for (Material& m : s.materials) {
            if (m.id == id) m.relief = false;
        }
    }
    box(-310.0f, 0.1f, 0.0f);
    Object& ball = shape(s, BasicShapeKind::Sphere, {-100.0f, 130.0f, 0.0f}, MaterialPreset::Chrome);
    ball.shape.size = {190.0f, 190.0f, 190.0f};
    {
        // 法線の画像もある質感。輪郭の先に見える山の陰影が、途中で裏返らない
        Material& m = relief(ball, 1.0f, 0.06f);
        m.texture(TextureKind::Height).scale_x = 3.0f;
        m.texture(TextureKind::Normal).file.path = "tex_normal.png";
        m.normal_scale = 0.5f;
    }
    box(115.0f, 0.12f, 14.0f);
    Object& column = shape(s, BasicShapeKind::Box, {310.0f, 130.0f, 0.0f}, MaterialPreset::Copper);
    column.shape.size = {100.0f, 230.0f, 100.0f};
    relief(column, 1.0f, 0.08f).projection = UvProjection::Box;
    Deformer twist = make_deformer(DeformType::Twist);
    twist.id = next_deformer_id(column.deforms);
    twist.axis = DeformAxis::Y;
    twist.amount = 90.0f;
    column.deforms.push_back(twist);
    const std::string gid = add_boolean_group(s);
    object(s, gid).transform.position = {500.0f, 130.0f, 0.0f};
    object(s, gid).transform.rotation = {-15.0f, -30.0f, 0.0f};
    Object& body = shape(s, BasicShapeKind::Box, {0.0f, 0.0f, 0.0f}, MaterialPreset::BlueMetal);
    body.shape.size = {170.0f, 190.0f, 120.0f};
    body.parent = gid;
    relief(body, 1.0f, 0.08f);
    Object& groove = shape(s, BasicShapeKind::Cylinder, {0.0f, 0.0f, -60.0f}, MaterialPreset::Gold);
    groove.shape.size = {100.0f, 100.0f, 100.0f};
    groove.transform.rotation = {90.0f, 0.0f, 0.0f};
    groove.parent = gid;
    groove.boolean_op = BooleanOp::Subtract;
    relief(groove, 1.0f, 0.04f).projection = UvProjection::Box;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 270.0f, 0.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {2600.0f, 1200.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    light(s, LightType::Directional, {-400.0f, -700.0f, -500.0f}, {0.0f, 0.0f, 0.0f}).light.shadow_diffusion = 0.0f;
    return make("height_relief", "形も凹凸 (高さの画像): 文字・模様だけの箱と彫った箱・球・角の丸い箱・ねじった柱・くり抜いたグループ・影",
                frame_of(s, 0.0, &look));
}

// レイトレーシング (M2-34) のシーンは、同じ絵を 16 回だけ描いて平均する (粒が残る。WARP の時間を抑えるため)。
// くじは画素と回の番号だけで決まるので、描くたびに同じ粒になる。計算機による最後の 1 桁の違いで粒の位置が変わることがあるので、
// 許容差は広くする
TestScene ray_traced(TestScene t) {
    t.quality.ray_passes = 16;
    t.tolerance = {24, 0.01, 1.0};
    return t;
}

Material& front_material(Scene& s, const Object& o) {
    const auto m = std::find_if(s.materials.begin(), s.materials.end(), [&](const Material& v) { return v.id == o.materials.front; });
    if (m == s.materials.end()) throw std::runtime_error("見た目のテスト: 質感が無い: " + o.materials.front);
    return *m;
}

// 69. レイトレーシング: 磨いた床に立てた文字 (グラデーション・縁取り 2 本)・厚いクリスタルの球・鏡の球・光る球。
// 床と 2 つの球に文字の横や裏まで映り、クリスタルは後ろの物を上下逆に曲げて見せ、光る球が床と文字の側面を橙色に照らす
TestScene ray_reflections() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    TextLook look = text_look("3D");
    look.text.size = 380.0f;
    look.border_count = 2;
    look.borders[0].width = 14.0f;
    look.borders[0].material = MaterialPreset::BlackPlastic;
    look.borders[1].width = 10.0f;
    look.borders[1].bevel = 3.0f;
    look.borders[1].material = MaterialPreset::RedMetal;
    look.gradient.enabled = true;
    look.gradient.count = 2;
    look.gradient.stops[0] = {{1.0f, 0.95f, 0.5f}, 0.1f};
    look.gradient.stops[1] = {{1.0f, 0.35f, 0.08f}, 0.95f};
    look.gradient.blend = text3d::GradientBlend::Multiply;
    look.transform.position = {-120.0f, -10.0f, 60.0f};
    look.transform.rotation = {0.0f, 24.0f, 0.0f};
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 175.0f, 300.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {4000.0f, 3000.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).base_color = {0.16f, 0.16f, 0.18f};
    front_material(s, floor).roughness = 0.08f;
    Object& crystal = shape(s, BasicShapeKind::Sphere, {270.0f, 75.0f, -180.0f}, MaterialPreset::Crystal);
    crystal.shape.size = {200.0f, 200.0f, 200.0f};
    front_material(s, crystal).thickness = 200.0f;
    front_material(s, crystal).roughness = 0.0f;
    Object& mirror = shape(s, BasicShapeKind::Sphere, {430.0f, 45.0f, 160.0f}, MaterialPreset::Chrome);
    mirror.shape.size = {260.0f, 260.0f, 260.0f};
    front_material(s, mirror).roughness = 0.0f;
    Object& glow = shape(s, BasicShapeKind::Sphere, {-430.0f, 115.0f, -160.0f}, MaterialPreset::Emissive);
    glow.shape.size = {110.0f, 110.0f, 110.0f};
    front_material(s, glow).emission = {1.0f, 0.45f, 0.12f};
    front_material(s, glow).emission_strength = 6.0f;
    set_camera(s, {60.0f, -150.0f, -1150.0f}, {0.0f, 20.0f, 0.0f});
    return ray_traced(make("ray_reflections", "レイトレーシング: 磨いた床に映る文字・後ろを曲げて見せるクリスタルの球・文字と床が映る鏡の球・床を照らす光る球",
                           frame_of(s, 0.0, &look)));
}

// 70. レイトレーシングの、光線の先で見える質感: 後ろの大きな鏡に、手前の物の裏側が映る。
// モデル (メッシュごとの質感)・木目 (画像。鏡の中では平均の色) のねじった箱・フェード中の文字 (前面グラデーション)・半透明の箱・
// トゥーンの球・くり抜いた箱。映った形・色・透け方が、手前の物と合っている
TestScene ray_mirror(const std::string& assets_dir) {
    Scene s = make_default_stage(base_settings());
    Object& mirror = shape(s, BasicShapeKind::Plane, {0.0f, 0.0f, 420.0f}, MaterialPreset::Chrome);
    mirror.shape.size = {2000.0f, 1000.0f, 0.0f};
    mirror.transform.rotation = {0.0f, -14.0f, 0.0f};
    front_material(s, mirror).roughness = 0.0f;
    front_material(s, mirror).base_color = {0.75f, 0.78f, 0.8f};
    Object& robot = model(s, assets_dir, "robot.obj", {-440.0f, 60.0f, 0.0f});
    robot.model.size = 420.0f;
    robot.transform.rotation = {-8.0f, 30.0f, 0.0f};
    const std::string robot_id = robot.id;
    const auto assign = [&](std::vector<std::string> meshes, MaterialPreset preset) {
        const std::string id = add_material(s, "割り当て", preset);
        if (assign_mesh_material(s, object(s, robot_id), meshes, id).empty()) throw std::runtime_error("見た目のテスト: 割り当てられない");
    };
    assign({"Arm.L", "Arm.R"}, MaterialPreset::Gold);
    assign({"Head"}, MaterialPreset::Emissive);
    assign({"Leg.L", "Leg.R"}, MaterialPreset::RedMetal);
    Object& wood = shape(s, BasicShapeKind::Box, {-150.0f, 160.0f, 0.0f}, MaterialPreset::Plastic);
    wood.shape.size = {90.0f, 260.0f, 90.0f};
    front_material(s, wood).base_color = {2.0f, 2.0f, 2.0f};
    front_material(s, wood).texture(TextureKind::BaseColor).file.path = "builtin:wood_color";
    Deformer twist = make_deformer(DeformType::Twist);
    twist.id = next_deformer_id(wood.deforms);
    twist.axis = DeformAxis::Y;
    twist.amount = 120.0f;
    wood.deforms.push_back(twist);
    Object& film = shape(s, BasicShapeKind::Box, {60.0f, 190.0f, 0.0f}, MaterialPreset::Plastic);
    film.shape.size = {130.0f, 130.0f, 130.0f};
    film.transform.rotation = {0.0f, 25.0f, 0.0f};
    front_material(s, film).base_color = {0.1f, 0.5f, 0.9f};
    front_material(s, film).alpha_mode = AlphaMode::Blend;
    front_material(s, film).opacity = 0.5f;
    Object& toon = shape(s, BasicShapeKind::Sphere, {240.0f, 190.0f, 0.0f}, MaterialPreset::Plastic);
    toon.shape.size = {140.0f, 140.0f, 140.0f};
    front_material(s, toon).base_color = {0.85f, 0.08f, 0.35f};
    front_material(s, toon).shader = ShaderType::Toon;
    const std::string cut = add_boolean_group(s);
    object(s, cut).transform.position = {430.0f, 180.0f, 0.0f};
    object(s, cut).transform.rotation = {0.0f, 30.0f, 0.0f};
    Object& body = shape(s, BasicShapeKind::Box, {0.0f, 0.0f, 0.0f}, MaterialPreset::GreenMetal);
    body.shape.size = {150.0f, 150.0f, 150.0f};
    body.parent = cut;
    Object& hole = shape(s, BasicShapeKind::Cylinder, {0.0f, 0.0f, 0.0f}, MaterialPreset::Gold);
    hole.shape.size = {90.0f, 400.0f, 90.0f};
    hole.transform.rotation = {90.0f, 0.0f, 0.0f};
    hole.parent = cut;
    hole.boolean_op = BooleanOp::Subtract;
    add_dialog_text(s);
    TextAnimator type = make_text_animator(TextAnimKind::Typewriter, "textanim1");
    type.start = 0.0f;
    type.type_speed = 6.0f;
    type.type_fade = 0.4f;
    s.text_animators.push_back(type);
    TextLook look = text_look("RAY");
    look.text.size = 230.0f;
    look.text.letter_spacing = 20.0f;
    look.border_count = 1;
    look.borders[0].width = 12.0f;
    look.borders[0].material = MaterialPreset::ColorMetal;
    look.borders[0].color = {0.05f, 0.15f, 0.7f};
    look.gradient.enabled = true;
    look.gradient.count = 2;
    look.gradient.stops[0] = {{1.0f, 0.9f, 0.2f}, 0.1f};
    look.gradient.stops[1] = {{0.95f, 0.1f, 0.4f}, 0.9f};
    look.gradient.blend = text3d::GradientBlend::Replace;
    look.transform.position = {180.0f, -120.0f, 60.0f};
    look.transform.rotation = {0.0f, 26.0f, 0.0f};
    light(s, LightType::Directional, {-300.0f, -600.0f, -500.0f}, {0.0f, 0.0f, 0.0f});
    set_camera(s, {-180.0f, -430.0f, -980.0f}, {0.0f, 20.0f, 60.0f});
    return ray_traced(make("ray_mirror",
                           "レイトレーシング: 鏡に映る裏側。モデルのメッシュごとの質感・木目のねじった箱・半透明の箱・トゥーンの球・くり抜いた箱・フェード中の文字",
                           frame_of(s, 0.45, &look)));
}

// 71. レイトレーシングと背景・被写界深度・影だけの床: 環境 (屋外) を背景に敷き、レンズの位置をずらしながら光線を追う。
// 手前の銅の箱と奥の光がぼけ、ガラスの箱が背景を曲げて見せ、影だけの床には影の濃さだけが落ちる (床に色や映り込みが付かない)
TestScene ray_dof() {
    Scene s = make_default_stage(base_settings());
    s.environment.preset = text3d::EnvPreset::Sky;
    s.environment.background.show = true;
    s.environment.background.brightness = 0.6f;
    shape(s, BasicShapeKind::Torus, {0.0f, 20.0f, 0.0f}, MaterialPreset::Gold).shape.size = {260.0f, 260.0f, 80.0f};
    Object& box = shape(s, BasicShapeKind::Box, {-250.0f, 80.0f, -420.0f}, MaterialPreset::Copper);
    box.shape.size = {140.0f, 140.0f, 140.0f};
    box.transform.rotation = {0.0f, 20.0f, 0.0f};
    Object& glass = shape(s, BasicShapeKind::Box, {290.0f, 40.0f, 0.0f}, MaterialPreset::Glass);
    glass.shape.size = {190.0f, 220.0f, 190.0f};
    glass.shape.roundness = 16.0f;
    glass.transform.rotation = {0.0f, 30.0f, 0.0f};
    front_material(s, glass).thickness = 190.0f;
    front_material(s, glass).base_color = {0.75f, 0.95f, 0.85f};
    for (int i = 0; i < 5; ++i) {
        const float t = static_cast<float>(i);
        Object& o = shape(s, BasicShapeKind::Sphere, {-900.0f + 420.0f * t, i % 2 == 0 ? -330.0f : -230.0f, 1300.0f}, MaterialPreset::Emissive);
        o.shape.size = {36.0f, 36.0f, 36.0f};
        front_material(s, o).emission = i % 2 == 0 ? Vec3{1.0f, 0.6f, 0.25f} : Vec3{0.4f, 0.7f, 1.0f};
        front_material(s, o).emission_strength = 12.0f;
    }
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 155.0f, 0.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {1600.0f, 1400.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    floor.shadow.only = true;
    light(s, LightType::Directional, {-300.0f, -700.0f, -300.0f}, {0.0f, 0.0f, 0.0f}).light.shadow_diffusion = 60.0f;
    CameraProps& cam = render_camera(s);
    cam.dof = true;
    cam.f_stop = 1.4f;
    cam.blur_max = 60.0f;
    set_camera(s, {0.0f, -160.0f, -1000.0f}, {0.0f, 20.0f, 0.0f});
    return ray_traced(make("ray_dof", "レイトレーシング + 被写界深度: 手前の箱と奥の光のぼけ・背景を曲げるガラスの箱・影だけの床 (柔らかい影の濃さだけ)",
                           frame_of(s, 0.0, nullptr)));
}

// 74. レイトレーシングで、粒が消えた画素を途中で終える (M2-36。17 回以上のときだけ): 少し透かした背景・ガラスの球・フェード中の文字・
// 粗い金の円環・映り込む床。終えた画素とまだ描いている画素の境目に、欠け・明るさの段・縁のにじみが出ない
TestScene ray_early() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    TextLook look = text_look("RAY");
    look.text.size = 300.0f;
    TextAnimator type = make_text_animator(TextAnimKind::Typewriter, "textanim1");
    type.start = 0.0f;
    type.type_speed = 6.0f;
    type.type_fade = 0.4f;
    s.text_animators.push_back(type);
    look.transform.position = {-60.0f, -90.0f, 200.0f};
    s.environment.preset = text3d::EnvPreset::Neon;
    s.environment.background.show = true;
    s.environment.background.opacity = 0.7f;
    Object& ring = shape(s, BasicShapeKind::Torus, {-330.0f, 60.0f, -80.0f}, MaterialPreset::Gold);
    ring.shape.size = {260.0f, 260.0f, 80.0f};
    front_material(s, ring).roughness = 0.35f;
    Object& ball = shape(s, BasicShapeKind::Sphere, {260.0f, 70.0f, -220.0f}, MaterialPreset::Glass);
    ball.shape.size = {230.0f, 230.0f, 230.0f};
    front_material(s, ball).thickness = 150.0f;
    front_material(s, ball).see_through = 1.0f;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 190.0f, 200.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {1500.0f, 1100.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).roughness = 0.15f;
    light(s, LightType::Directional, {-300.0f, -600.0f, -500.0f}, {0.0f, 0.0f, 0.0f});
    set_camera(s, {80.0f, -220.0f, -1150.0f}, {0.0f, 20.0f, 0.0f});
    TestScene t = ray_traced(make("ray_early", "レイトレーシングの途中で終える画素: 透かした背景・ガラスの球・フェード中の文字・粗い金・映り込む床",
                                  frame_of(s, 0.45, &look)));
    t.quality.ray_passes = 48;
    return t;
}

// クリスタル (M2-35) のシーンの床と光: 磨いた暗い床・平行ライト 1 つ・軽いブルームとグリント
void crystal_stage(Scene& s, float floor_y) {
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, floor_y, 300.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {5000.0f, 3400.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).base_color = {0.16f, 0.16f, 0.18f};
    front_material(s, floor).roughness = 0.18f;
    Object& sun = light(s, LightType::Directional, {-500.0f, -900.0f, -500.0f}, {0.0f, 0.0f, 0.0f});
    sun.light.intensity = 0.8f;
    sun.light.shadow_diffusion = 20.0f;
    sun.light.caustics = 0.0f;  // 中を通る光だけを見る (集光模様は 75〜)
    s.effects.bloom.intensity = 0.35f;
    s.effects.bloom.threshold = 1.2f;
    s.effects.glint.intensity = 0.35f;
    s.effects.glint.threshold = 3.0f;
}

// 値だけを変えたクリスタルの質感
Material crystal(Vec3 color, float thickness, float roughness) {
    Material m;
    apply_preset_values(m, MaterialPreset::Crystal);
    m.base_color = color;
    m.thickness = thickness;
    m.roughness = roughness;
    return m;
}

// 宝石の形: 上が平らで下がとがった断面を、segments 面で回した立体 (r = 一番広い所の半径)
Object& crystal_gem(Scene& s, Vec3 position, Vec3 rotation, float r, int segments) {
    Object& o = golden(s, add_revolve(s));
    PathContour section;
    section.points = {pt(0.0f, -0.32f * r), pt(0.56f * r, -0.32f * r), pt(r, 0.0f), pt(0.0f, 0.86f * r)};
    o.revolve.path = {section};
    o.revolve.segments = segments;
    o.transform.position = position;
    o.transform.rotation = rotation;
    set_slot_material(s, o, kSlotFront, MaterialPreset::Diamond, {1.0f, 1.0f, 1.0f});
    return o;
}

// 72. クリスタルの標準 (M2-35): 水色の星・ダイヤの形・赤い宝石・クリスタルの球・紫の六角柱を、色の付いた柱の前に置く。
// 奥の面が中に折り重なって見え、柱が中で曲がり (球の中では左右が逆)、中を長く通った所ほど色が濃い。粒は出ない
TestScene crystal_gems() {
    Scene s = make_default_stage(base_settings());
    crystal_stage(s, 200.0f);
    const Vec3 colors[4] = {{0.9f, 0.1f, 0.1f}, {0.1f, 0.35f, 0.9f}, {0.95f, 0.75f, 0.1f}, {0.1f, 0.7f, 0.3f}};
    for (int i = 0; i < 9; ++i) {
        Object& bar = shape(s, BasicShapeKind::Box, {-880.0f + 220.0f * static_cast<float>(i), 60.0f, 420.0f}, MaterialPreset::WhitePlastic);
        bar.shape.size = {60.0f, 280.0f, 30.0f};
        front_material(s, bar).base_color = colors[i % 4];
    }
    Object& star = golden(s, add_extrude(s, ProfileKind::Star));
    star.transform.position = {-560.0f, 10.0f, 0.0f};
    star.transform.rotation = {-6.0f, 22.0f, 0.0f};
    star.extrude.size = {330.0f, 330.0f, 60.0f};
    star.bevel.width = 45.0f;
    star.bevel.depth = 40.0f;
    star.bevel.profile = text3d::BevelProfile::Flat;
    star.bevel.sides = text3d::BevelSides::Both;
    star.materials.front = add_material(s, crystal({0.55f, 0.8f, 1.0f}, 60.0f, 0.02f));
    crystal_gem(s, {-210.0f, 0.0f, -60.0f}, {-28.0f, 12.0f, 0.0f}, 170.0f, 8);
    Object& ruby = crystal_gem(s, {160.0f, 40.0f, -60.0f}, {-60.0f, 10.0f, 12.0f}, 150.0f, 12);
    Material red = crystal({0.95f, 0.06f, 0.14f}, 80.0f, 0.02f);
    red.ior = 1.77f;
    ruby.materials.front = add_material(s, std::move(red));
    shape(s, BasicShapeKind::Sphere, {470.0f, 80.0f, -40.0f}, MaterialPreset::Crystal).shape.size = {230.0f, 230.0f, 230.0f};
    Object& prism = shape(s, BasicShapeKind::Cylinder, {720.0f, 40.0f, 60.0f}, MaterialPreset::Crystal);
    prism.shape.size = {150.0f, 320.0f, 150.0f};
    prism.shape.segments = 6;
    prism.transform.rotation = {0.0f, 20.0f, 8.0f};
    prism.materials.front = add_material(s, crystal({0.8f, 0.6f, 1.0f}, 100.0f, 0.02f));
    remove_unused_materials(s);
    set_camera(s, {0.0f, -190.0f, -1250.0f}, {0.0f, 30.0f, 0.0f});
    TestScene t = make("crystal_gems", "クリスタルの標準: 星・ダイヤの形・赤い宝石・球・六角柱の中で、奥の面と後ろの柱が曲がって見える。長く通った所ほど濃い",
                       frame_of(s, 0.0, nullptr));
    t.quality.ssaa = 2;
    t.quality.crystal = CrystalQuality::Standard;
    return t;
}

// 73. クリスタルの高品質 (M2-35) とほかの機能の組み合わせ: 金の縁取りの文字 (右の 2 つはフェード中)・中に金の球がある箱・すりガラスの球・
// 色の違う 3 枚の板・虹の出るダイヤの星を、環境の背景の前に置く。中の球が箱の面ごとに分かれて見え、フェード中の文字は後ろがそのまま透ける
TestScene crystal_mix() {
    Scene s = make_default_stage(base_settings());
    s.environment.preset = text3d::EnvPreset::Neon;
    s.environment.background.show = true;
    crystal_stage(s, 220.0f);
    const std::string gold = add_material(s, "金", MaterialPreset::Gold);
    const std::string blue = add_material(s, crystal({0.4f, 0.7f, 1.0f}, 60.0f, 0.03f));
    Object text;
    text.id = make_unique_id(s, "o");
    text.name = "文字";
    text.type = ObjectType::Text;
    text.text.string = "GEMS";
    text.text.font = "Arial";
    text.text.size = 330.0f;
    text.text.depth = 80.0f;
    text.bevel.width = text.bevel.depth = 18.0f;
    text.bevel.profile = text3d::BevelProfile::Flat;
    text.borders.push_back({});
    text.borders.back().width = 10.0f;
    text.borders.back().material = gold;
    text.materials = {blue, blue, blue, blue};
    text.transform.position = {0.0f, -130.0f, 0.0f};
    text.transform.rotation = {-8.0f, 16.0f, 0.0f};
    s.objects.push_back(std::move(text));
    TextAnimator fade = make_text_animator(TextAnimKind::Range, "textanim1");
    fade.range_start = 50.0f;
    fade.range_end = 100.0f;
    fade.position = fade.rotation = {0.0f, 0.0f, 0.0f};
    fade.scale = 100.0f;
    fade.range_shape = text3d::RangeShape::Square;
    fade.opacity = 45.0f;
    animate_texts(s, fade);
    Object& box = shape(s, BasicShapeKind::Box, {-420.0f, 110.0f, -80.0f}, MaterialPreset::Crystal);
    box.shape.size = {190.0f, 190.0f, 190.0f};
    box.transform.rotation = {12.0f, 35.0f, 0.0f};
    shape(s, BasicShapeKind::Sphere, {-420.0f, 110.0f, -80.0f}, MaterialPreset::Gold).shape.size = {90.0f, 90.0f, 90.0f};
    Object& frost = shape(s, BasicShapeKind::Sphere, {-150.0f, 120.0f, -60.0f}, MaterialPreset::Crystal);
    frost.shape.size = {190.0f, 190.0f, 190.0f};
    frost.materials.front = add_material(s, crystal({1.0f, 1.0f, 1.0f}, 0.0f, 0.35f));
    const Vec3 tints[3] = {{1.0f, 0.5f, 0.5f}, {0.5f, 1.0f, 0.6f}, {0.5f, 0.6f, 1.0f}};
    for (int i = 0; i < 3; ++i) {
        const float t = static_cast<float>(i);
        Object& plate = shape(s, BasicShapeKind::Box, {80.0f + 45.0f * t, 120.0f, -120.0f + 90.0f * t}, MaterialPreset::Crystal);
        plate.shape.size = {130.0f, 170.0f, 16.0f};
        plate.materials.front = add_material(s, crystal(tints[i], 0.0f, 0.02f));
    }
    Object& star = golden(s, add_extrude(s, ProfileKind::Star));
    star.transform.position = {420.0f, 110.0f, -60.0f};
    star.extrude.size = {260.0f, 260.0f, 60.0f};
    star.bevel.width = 35.0f;
    star.bevel.depth = 35.0f;
    star.bevel.profile = text3d::BevelProfile::Flat;
    star.bevel.sides = text3d::BevelSides::Both;
    set_slot_material(s, star, kSlotFront, MaterialPreset::Diamond, {1.0f, 1.0f, 1.0f});
    remove_unused_materials(s);
    set_camera(s, {0.0f, -120.0f, -1100.0f}, {0.0f, 0.0f, 0.0f});
    TestScene t = make("crystal_mix", "クリスタルの高品質: 金の縁取りの文字 (右の 2 つはフェード中)・金の球が入った箱・すりガラスの球・色ガラスの板・ダイヤの星・環境の背景",
                       frame_of(s, 0.0, nullptr));
    t.quality.ssaa = 2;
    t.quality.crystal = CrystalQuality::High;
    return t;
}

// 集光模様の舞台 (M2-37): 灰色のつやの無い床と壁を、弱い環境の光で暗めにする
void caustic_stage(Scene& s, float floor_y, bool wall) {
    s.environment.intensity = 0.3f;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, floor_y, 300.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {5000.0f, 3400.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).base_color = {0.32f, 0.31f, 0.3f};
    front_material(s, floor).roughness = 0.9f;
    if (!wall) return;
    Object& back = shape(s, BasicShapeKind::Plane, {0.0f, floor_y - 600.0f, 420.0f}, MaterialPreset::WhitePlastic);
    back.shape.size = {5000.0f, 1200.0f, 0.0f};
    front_material(s, back).base_color = {0.28f, 0.3f, 0.34f};
    front_material(s, back).roughness = 0.9f;
}

// 75. 集光模様と色の付いた影 (M2-37): 斜めからの日差しの中に、球・ダイヤの形・赤い宝石・三角柱・重ねた色ガラスの板を置く。
// 球の影の中に明るい点、ダイヤの周りに虹の付いた光の筋、赤い宝石の下に赤い模様、板の影は板の色 (重なる所は掛けた色)。粒は出ない
TestScene crystal_caustics() {
    Scene s = make_default_stage(base_settings());
    caustic_stage(s, 200.0f, false);
    Object& sun = light(s, LightType::Directional, {-300.0f, -900.0f, 260.0f}, {0.0f, 0.0f, 0.0f});
    sun.light.intensity = 1.2f;
    sun.light.shadow_diffusion = 12.0f;
    shape(s, BasicShapeKind::Sphere, {-640.0f, 40.0f, -20.0f}, MaterialPreset::Crystal).shape.size = {250.0f, 250.0f, 250.0f};
    crystal_gem(s, {-290.0f, 0.0f, -20.0f}, {-24.0f, 12.0f, 0.0f}, 150.0f, 8);
    Object& ruby = crystal_gem(s, {30.0f, 40.0f, -20.0f}, {-40.0f, 10.0f, 12.0f}, 120.0f, 12);
    Material red = crystal({0.95f, 0.06f, 0.14f}, 80.0f, 0.02f);
    red.ior = 1.77f;
    ruby.materials.front = add_material(s, std::move(red));
    Object& prism = shape(s, BasicShapeKind::Cylinder, {290.0f, 20.0f, -20.0f}, MaterialPreset::Crystal);
    prism.shape.size = {110.0f, 230.0f, 110.0f};
    prism.shape.segments = 3;
    prism.transform.rotation = {90.0f, 20.0f, 0.0f};
    Material clear = crystal({1.0f, 1.0f, 1.0f}, 0.0f, 0.0f);
    clear.dispersion = 0.12f;
    prism.materials.front = add_material(s, std::move(clear));
    const Vec3 tints[2] = {{0.15f, 0.45f, 1.0f}, {1.0f, 0.85f, 0.1f}};
    for (int i = 0; i < 2; ++i) {
        const float t = static_cast<float>(i);
        Object& plate = shape(s, BasicShapeKind::Box, {530.0f + 80.0f * t, 60.0f - 40.0f * t, 40.0f + 40.0f * t}, MaterialPreset::Crystal);
        plate.shape.size = {170.0f, 200.0f, 10.0f};
        plate.transform.rotation = {-60.0f, 12.0f, 0.0f};
        plate.materials.front = add_material(s, crystal(tints[i], 0.0f, 0.0f));
    }
    remove_unused_materials(s);
    set_camera(s, {40.0f, -640.0f, -1150.0f}, {20.0f, 90.0f, -60.0f});
    TestScene t = make("crystal_caustics", "集光模様と色の付いた影 (標準): 球の影の中の明るい点・ダイヤの周りの虹の筋・赤い宝石の赤い模様・三角柱の虹・色ガラスの板の色の影",
                       frame_of(s, 0.0, nullptr));
    t.quality.ssaa = 2;
    t.quality.crystal = CrystalQuality::Standard;
    return t;
}

// 76. ポイント・スポット・エリアの集光模様 (M2-37): 3 つのライトが、それぞれの前のクリスタルを照らす。スポットは円錐の外へ光が漏れず、
// エリアの模様はぼけ、箱はその後ろの床への光を遮る (箱の上にも模様が出る)。鏡の球には、床の模様も映る
TestScene crystal_caustics_lamps() {
    Scene s = make_default_stage(base_settings());
    caustic_stage(s, 200.0f, true);
    const auto lamp = [&](LightType type, Vec3 at, Vec3 aim, Vec3 color, float intensity) -> Object& {
        Object& o = light(s, type, at, aim);
        o.light.color = color;
        o.light.intensity = intensity;
        o.light.radius = 600.0f;
        o.light.falloff_distance = 900.0f;
        return o;
    };
    lamp(LightType::Point, {-620.0f, -420.0f, 60.0f}, {}, {1.0f, 0.8f, 0.55f}, 1.2f).light.shadow_diffusion = 8.0f;
    Object& spot = lamp(LightType::Spot, {80.0f, -640.0f, 160.0f}, {0.0f, 100.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, 2.0f);
    spot.light.cone = 32.0f;
    spot.light.feather = 20.0f;
    spot.light.shadow_diffusion = 6.0f;
    Object& panel = lamp(LightType::Area, {620.0f, -520.0f, 120.0f}, {560.0f, 100.0f, 0.0f}, {0.55f, 0.75f, 1.0f}, 2.5f);
    panel.light.width = panel.light.height = 70.0f;
    shape(s, BasicShapeKind::Sphere, {-520.0f, 30.0f, -20.0f}, MaterialPreset::Crystal).shape.size = {210.0f, 210.0f, 210.0f};
    Object& ring = golden(s, add_extrude(s, ProfileKind::Star));
    ring.transform.position = {0.0f, 40.0f, 0.0f};
    ring.transform.rotation = {60.0f, 0.0f, 15.0f};
    ring.extrude.size = {240.0f, 240.0f, 60.0f};
    ring.bevel.width = ring.bevel.depth = 25.0f;
    ring.bevel.profile = text3d::BevelProfile::Round;
    ring.materials.front = add_material(s, crystal({0.6f, 0.95f, 0.75f}, 60.0f, 0.02f));
    crystal_gem(s, {540.0f, 20.0f, -10.0f}, {-20.0f, 0.0f, 0.0f}, 130.0f, 10);
    for (const Vec3 at : {Vec3{-430.0f, 165.0f, -150.0f}, Vec3{-40.0f, 170.0f, -90.0f}}) {
        Object& box = shape(s, BasicShapeKind::Box, at, MaterialPreset::WhitePlastic);
        box.shape.size = {60.0f, 60.0f, 60.0f};
        box.transform.rotation = {0.0f, 30.0f, 0.0f};
    }
    Object& mirror = shape(s, BasicShapeKind::Sphere, {-300.0f, 125.0f, -70.0f}, MaterialPreset::Chrome);
    mirror.shape.size = {150.0f, 150.0f, 150.0f};
    front_material(s, mirror).roughness = 0.0f;
    remove_unused_materials(s);
    set_camera(s, {0.0f, -640.0f, -1100.0f}, {0.0f, 90.0f, -40.0f});
    TestScene t = make("crystal_caustics_lamps", "ポイント・スポット・エリアの集光模様: スポットは円錐の外へ漏れない・エリアはぼける・箱が光を遮り、箱の上にも模様が出る・鏡の球に床の模様が映る",
                       frame_of(s, 0.0, nullptr));
    t.quality.ssaa = 2;
    t.quality.crystal = CrystalQuality::Standard;
    t.quality.reflection = ReflectionQuality::Standard;
    return t;
}

// 77. 影だけの床と、文字の集光模様 (M2-37、高品質): クリスタルの文字 (右の 2 つはフェード中)・金の箱・すりガラスの球・影を落とさない球を、
// 影だけの床に置く。文字の色の影と光の筋が背景の上に足され、フェード中の文字の影は薄く、金の箱の影は濃いまま。すりガラスはぼける。
// 影を落とさない球は床を変えない
TestScene crystal_caustics_text() {
    Scene s = make_default_stage(base_settings());
    s.environment.intensity = 0.5f;
    s.environment.background.show = true;
    s.environment.background.brightness = 0.8f;
    s.environment.background.blur = 0.8f;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 180.0f, 200.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {4000.0f, 3000.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    floor.shadow.only = true;
    front_material(s, floor).base_color = {0.25f, 0.25f, 0.25f};  // 足す光の明るさ。背景の床の明るさに合わせる
    Object& sun = light(s, LightType::Directional, {-250.0f, -600.0f, 700.0f}, {0.0f, 0.0f, 0.0f});
    sun.light.shadow_diffusion = 8.0f;
    sun.light.caustics = 150.0f;
    const std::string blue = add_material(s, crystal({0.3f, 0.65f, 1.0f}, 0.0f, 0.02f));
    Object text;
    text.id = make_unique_id(s, "o");
    text.name = "文字";
    text.type = ObjectType::Text;
    text.text.string = "GEMS";
    text.text.font = "Arial";
    text.text.size = 300.0f;
    text.text.depth = 60.0f;
    text.bevel.width = text.bevel.depth = 14.0f;
    text.bevel.profile = text3d::BevelProfile::Round;
    text.materials = {blue, blue, blue, blue};
    text.transform.position = {-60.0f, 40.0f, 60.0f};
    text.transform.rotation = {-14.0f, 0.0f, 0.0f};
    s.objects.push_back(std::move(text));
    TextAnimator fade = make_text_animator(TextAnimKind::Range, "textanim1");
    fade.range_start = 50.0f;
    fade.range_end = 100.0f;
    fade.position = fade.rotation = {0.0f, 0.0f, 0.0f};
    fade.scale = 100.0f;
    fade.range_shape = text3d::RangeShape::Square;
    fade.opacity = 45.0f;
    animate_texts(s, fade);
    Object& frost = shape(s, BasicShapeKind::Sphere, {470.0f, 70.0f, 20.0f}, MaterialPreset::Crystal);
    frost.shape.size = {180.0f, 180.0f, 180.0f};
    frost.materials.front = add_material(s, crystal({1.0f, 0.55f, 0.75f}, 90.0f, 0.3f));
    Object& ghost = shape(s, BasicShapeKind::Sphere, {-640.0f, 70.0f, 20.0f}, MaterialPreset::Crystal);
    ghost.shape.size = {180.0f, 180.0f, 180.0f};
    ghost.shadow.cast = false;
    shape(s, BasicShapeKind::Box, {-430.0f, 140.0f, -60.0f}, MaterialPreset::Gold).shape.size = {70.0f, 80.0f, 70.0f};
    remove_unused_materials(s);
    set_camera(s, {0.0f, -560.0f, -1050.0f}, {-40.0f, 60.0f, -20.0f});
    TestScene t = make("crystal_caustics_text", "影だけの床の集光模様 (高品質): 文字の色の影と光の筋が背景の上に足される・金の箱の影は濃いまま・すりガラスはぼける・影を落とさない球は何も落とさない",
                       frame_of(s, 0.0, nullptr));
    t.quality.ssaa = 2;
    t.quality.crystal = CrystalQuality::High;
    return t;
}

// 80. 映り込みの標準 (M2-39): 金の文字・鏡の球・つやのある黒い床・粗い銅の筒に、色の付いた箱と文字どうしが映る。
// 画面の外の箱 (右の手前) も鏡の球に映り、粗い筒には接した所ほどくっきり、離れるほどぼけて映る。粒は出ない
TestScene reflect_metals() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    TextLook look = text_look("GOLD");
    look.text.size = 230.0f;
    look.text.depth = 90.0f;
    look.transform.position = {-250.0f, -30.0f, 60.0f};
    look.transform.rotation = {0.0f, 24.0f, 0.0f};
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 180.0f, 200.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {2600.0f, 1800.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).roughness = 0.08f;
    Object& ball = shape(s, BasicShapeKind::Sphere, {250.0f, 40.0f, -120.0f}, MaterialPreset::Chrome);
    ball.shape.size = {280.0f, 280.0f, 280.0f};
    front_material(s, ball).roughness = 0.0f;
    const Vec3 colors[4] = {{0.9f, 0.08f, 0.08f}, {0.08f, 0.3f, 0.9f}, {0.95f, 0.7f, 0.08f}, {0.08f, 0.65f, 0.25f}};
    const Vec3 at[4] = {{60.0f, 120.0f, -330.0f}, {470.0f, 100.0f, -260.0f}, {520.0f, 60.0f, 260.0f}, {900.0f, 0.0f, -700.0f}};
    for (int i = 0; i < 4; ++i) {
        Object& box = shape(s, BasicShapeKind::Box, at[i], MaterialPreset::WhitePlastic);
        const float r = i == 3 ? 320.0f : i == 2 ? 200.0f : 110.0f;
        box.shape.size = {r, r, r};
        box.transform.rotation = {0.0f, 30.0f * static_cast<float>(i), 0.0f};
        front_material(s, box).base_color = colors[i];
    }
    Object& can = shape(s, BasicShapeKind::Cylinder, {-560.0f, 60.0f, -160.0f}, MaterialPreset::Copper);
    can.shape.size = {170.0f, 240.0f, 170.0f};
    front_material(s, can).roughness = 0.4f;
    Object& post = shape(s, BasicShapeKind::Box, {-430.0f, 100.0f, -280.0f}, MaterialPreset::WhitePlastic);
    post.shape.size = {50.0f, 160.0f, 50.0f};
    front_material(s, post).base_color = {0.1f, 0.8f, 0.8f};
    light(s, LightType::Directional, {-400.0f, -800.0f, -500.0f}, {0.0f, 0.0f, 0.0f});
    remove_unused_materials(s);
    set_camera(s, {0.0f, -160.0f, -1100.0f}, {0.0f, 20.0f, 0.0f});
    TestScene t = make("reflect_metals", "映り込みの標準: 金の文字・鏡の球・黒い床・粗い銅の筒に、色の付いた箱と画面の外の箱が映る", frame_of(s, 0.0, &look));
    t.quality.reflection = ReflectionQuality::Standard;
    return t;
}

// 81 映り込みの高品質 (M2-39): 鏡の壁に、フェード中の文字・クリスタル・半透明・種類の違う質感・変形した形が映る
TestScene reflect_mix() {
    Scene s = make_default_stage(base_settings());
    Object& mirror = shape(s, BasicShapeKind::Plane, {0.0f, -60.0f, 420.0f}, MaterialPreset::Chrome);
    mirror.shape.size = {1700.0f, 760.0f, 0.0f};
    mirror.transform.rotation = {0.0f, 8.0f, 0.0f};
    front_material(s, mirror).roughness = 0.02f;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 230.0f, 0.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {2600.0f, 1600.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).roughness = 0.25f;
    const std::string gold = add_material(s, "金", MaterialPreset::Gold);
    const std::string red = add_material(s, "赤", MaterialPreset::RedMetal);
    Object text;
    text.id = make_unique_id(s, "o");
    text.name = "文字";
    text.type = ObjectType::Text;
    text.text.string = "FADE";
    text.text.font = "Arial";
    text.text.size = 240.0f;
    text.text.depth = 60.0f;
    text.bevel.width = text.bevel.depth = 10.0f;
    text.borders.push_back({});
    text.borders.back().width = 10.0f;
    text.borders.back().material = red;
    text.materials = {gold, gold, gold, gold};
    text.transform.position = {-60.0f, -170.0f, 90.0f};
    text.transform.rotation = {0.0f, 14.0f, 0.0f};
    s.objects.push_back(std::move(text));
    TextAnimator fade = make_text_animator(TextAnimKind::Range, "textanim1");
    fade.range_start = 50.0f;
    fade.range_end = 100.0f;
    fade.position = fade.rotation = {0.0f, 0.0f, 0.0f};
    fade.scale = 100.0f;
    fade.range_shape = text3d::RangeShape::Square;
    fade.opacity = 45.0f;
    animate_texts(s, fade);
    const auto ball = [&s](float x, float z, MaterialPreset preset) -> Material& {
        Object& o = shape(s, BasicShapeKind::Sphere, {x, 130.0f, z}, preset);
        o.shape.size = {200.0f, 200.0f, 200.0f};
        return front_material(s, o);
    };
    ball(-480.0f, 0.0f, MaterialPreset::Crystal);
    Material& veil = ball(-240.0f, -40.0f, MaterialPreset::BlueMetal);  // 半透明の金属
    veil.opacity = 0.5f;
    veil.alpha_mode = AlphaMode::Blend;
    Material& coat = ball(0.0f, 0.0f, MaterialPreset::Plastic);
    coat.shader = ShaderType::Clearcoat;
    coat.base_color = {0.7f, 0.03f, 0.05f};
    coat.roughness = 0.7f;
    Material& toon = ball(240.0f, -40.0f, MaterialPreset::Plastic);  // 自分には映さず、ほかの物には映る
    toon.shader = ShaderType::Toon;
    toon.base_color = {0.1f, 0.7f, 0.3f};
    Material& wood = ball(480.0f, 0.0f, MaterialPreset::Plastic);
    wood.texture(TextureKind::BaseColor).file.path = "builtin:wood_color";
    wood.projection = UvProjection::Box;
    Object& bar = shape(s, BasicShapeKind::Box, {560.0f, -120.0f, 60.0f}, MaterialPreset::Silver);
    bar.shape.size = {90.0f, 380.0f, 90.0f};
    Deformer twist = make_deformer(DeformType::Twist);
    twist.id = next_deformer_id(bar.deforms);
    twist.axis = DeformAxis::Y;
    twist.amount = 180.0f;
    bar.deforms.push_back(std::move(twist));
    light(s, LightType::Directional, {-300.0f, -700.0f, -600.0f}, {0.0f, 0.0f, 0.0f}).light.caustics = 0.0f;  // 集光模様は 75〜77 で見る
    remove_unused_materials(s);
    set_camera(s, {-60.0f, -160.0f, -1200.0f}, {0.0f, -20.0f, 0.0f});
    TestScene t = make("reflect_mix", "映り込みの高品質: 鏡の壁とつやのある床に、フェード中の文字・クリスタル・半透明の金属・クリアコート・トゥーン・木目の画像・ねじった棒が映る",
                       frame_of(s, 0.0, nullptr));
    t.quality.ssaa = 2;
    t.quality.crystal = CrystalQuality::High;
    t.quality.reflection = ReflectionQuality::High;
    return t;
}

// 82 被写界深度の高品質と一緒に使う: レンズの位置を変えた何十枚のどれでも、物が映る
TestScene reflect_dof() {
    Scene s = make_default_stage(base_settings());
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 150.0f, 300.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {2600.0f, 2200.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).roughness = 0.05f;
    const MaterialPreset presets[3] = {MaterialPreset::Chrome, MaterialPreset::Gold, MaterialPreset::Copper};
    for (int i = 0; i < 3; ++i) {
        const float t = static_cast<float>(i);
        Object& ball = shape(s, BasicShapeKind::Sphere, {-300.0f + 300.0f * t, 20.0f, -420.0f + 420.0f * t}, presets[i]);
        ball.shape.size = {260.0f, 260.0f, 260.0f};
        Object& box = shape(s, BasicShapeKind::Box, {-60.0f + 300.0f * t, 90.0f, -520.0f + 420.0f * t}, MaterialPreset::WhitePlastic);
        box.shape.size = {110.0f, 110.0f, 110.0f};
        box.transform.rotation = {0.0f, 35.0f, 0.0f};
        front_material(s, box).base_color = i == 0 ? Vec3{0.9f, 0.1f, 0.08f} : i == 1 ? Vec3{0.08f, 0.35f, 0.9f} : Vec3{0.1f, 0.7f, 0.25f};
    }
    light(s, LightType::Directional, {-400.0f, -800.0f, -500.0f}, {0.0f, 0.0f, 0.0f});
    set_camera(s, {0.0f, -140.0f, -1100.0f}, {0.0f, 20.0f, 0.0f});
    CameraProps& cam = render_camera(s);
    cam.dof = true;
    cam.f_stop = 1.0f;
    cam.focus_range = 100.0f;
    cam.blur_max = 60.0f;
    cam.blur_near = 60.0f;
    TestScene t = make("reflect_dof", "映り込みと被写界深度の高品質: 手前・真ん中・奥の金属の球とつやのある床に箱が映り、ぼけても映った物が消えない",
                       frame_of(s, 0.0, nullptr));
    t.quality.dof = DofQuality::High;
    t.quality.dof_views = 19;
    t.quality.reflection = ReflectionQuality::Standard;
    return t;
}

// 図形の宝石・水晶 (M2-43) に、光が通る質感を付けて置く
Object& cut_stone(Scene& s, BasicShapeKind kind, Vec3 position, Vec3 rotation, Material m) {
    add_shape(s, kind);
    Object& o = s.objects.back();
    o.transform.position = position;
    o.transform.rotation = rotation;
    o.materials.front = add_material(s, std::move(m));
    return o;
}

// 83. 宝石のカット (M2-43): 図形の「宝石」10 種を 2 段に並べ、クリスタルの標準で描く。輪郭と面の並びがカットごとに違い、
// どの面も平らで、奥の面 (パビリオン) が中に折り重なって見える
TestScene gem_cuts() {
    Scene s = make_default_stage(base_settings());
    crystal_stage(s, 330.0f);
    const Vec3 colors[kGemCutCount] = {{1.0f, 1.0f, 1.0f},   {0.75f, 0.9f, 1.0f},  {0.15f, 0.8f, 0.4f}, {1.0f, 0.75f, 0.2f}, {0.7f, 0.4f, 1.0f},
                                       {0.2f, 0.45f, 1.0f}, {0.95f, 0.08f, 0.2f}, {0.2f, 0.85f, 0.9f}, {0.8f, 0.1f, 0.15f}, {1.0f, 0.6f, 0.75f}};
    for (int i = 0; i < kGemCutCount; ++i) {
        const Vec3 at{-560.0f + 280.0f * static_cast<float>(i % 5), i < 5 ? -170.0f : 130.0f, 0.0f};
        Material m = crystal(colors[i], i == 0 ? 0.0f : 60.0f, 0.02f);
        m.ior = 1.77f;
        Object& o = cut_stone(s, BasicShapeKind::Gem, at, {-24.0f, 14.0f, 0.0f}, std::move(m));
        const GemDefaults d = gem_defaults(static_cast<GemCut>(i));
        o.shape.gem = d.shape;
        o.shape.size = d.size * 1.2f;
    }
    remove_unused_materials(s);
    set_camera(s, {0.0f, -60.0f, -1350.0f}, {0.0f, 0.0f, 0.0f});
    TestScene t = make("gem_cuts", "宝石のカット 10 種 (クリスタルの標準): 上の段 ラウンド・プリンセス・エメラルド・クッション・マーキス、下の段 ペア・ハート・トリリアント・ローズ・ブリオレット。面が平らで奥の面が折り重なる",
                       frame_of(s, 0.0, nullptr));
    t.quality.ssaa = 2;
    t.quality.crystal = CrystalQuality::Standard;
    return t;
}

// 84. 水晶 (M2-43): 1 本・群晶 (12 本)・両端のとがった群晶・正八面体・金属の群晶。重なった結晶は 1 つの立体に合わせてあるので、
// 中に余計な面が見えない
TestScene quartz_clusters() {
    Scene s = make_default_stage(base_settings());
    crystal_stage(s, 180.0f);
    Object& one = cut_stone(s, BasicShapeKind::Quartz, {-600.0f, 20.0f, 0.0f}, {0.0f, 18.0f, 0.0f}, crystal({0.95f, 0.97f, 1.0f}, 60.0f, 0.02f));
    one.shape.size = {130.0f, 320.0f, 112.0f};
    Object& cluster = cut_stone(s, BasicShapeKind::Quartz, {-220.0f, 20.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, crystal({0.6f, 0.35f, 0.95f}, 60.0f, 0.02f));
    cluster.shape.size = {120.0f, 320.0f, 104.0f};
    cluster.shape.quartz.count = 12;
    Object& star = cut_stone(s, BasicShapeKind::Quartz, {130.0f, -20.0f, 0.0f}, {0.0f, 0.0f, 20.0f}, crystal({0.35f, 0.75f, 1.0f}, 60.0f, 0.02f));
    star.shape.size = {60.0f, 340.0f, 52.0f};
    star.shape.quartz.count = 9;
    star.shape.quartz.double_ended = true;
    star.shape.quartz.spread = 85.0f;
    Object& octa = cut_stone(s, BasicShapeKind::Quartz, {430.0f, 30.0f, -40.0f}, {-10.0f, 25.0f, 0.0f}, crystal({0.3f, 0.9f, 0.5f}, 60.0f, 0.02f));
    octa.shape.size = {170.0f, 240.0f, 170.0f};
    octa.shape.quartz = {4, 50.0f, true, 0.0f, 1, 45.0f, 1};
    Object& metal = cut_stone(s, BasicShapeKind::Quartz, {700.0f, 60.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {});
    set_slot_material(s, metal, kSlotFront, MaterialPreset::Gold, {1.0f, 1.0f, 1.0f});
    metal.shape.size = {80.0f, 240.0f, 70.0f};
    metal.shape.quartz.count = 7;
    metal.shape.quartz.seed = 3;
    remove_unused_materials(s);
    set_camera(s, {0.0f, -260.0f, -1300.0f}, {0.0f, 20.0f, 0.0f});
    TestScene t = make("quartz_clusters", "水晶 (クリスタルの標準): 1 本・紫の群晶・両端のとがった水色の群晶・緑の正八面体・金の群晶。重なった所の中に余計な面が無い",
                       frame_of(s, 0.0, nullptr));
    t.quality.ssaa = 2;
    t.quality.crystal = CrystalQuality::Standard;
    return t;
}

// 85. 宝石のプリセット (M2-44): ダイヤと色の付いた宝石 14 種を、丸いカットの宝石に付けて並べる。
//     上から順に ダイヤ・ルビー・ガーネット・ピンクサファイア・ローズクォーツ / トパーズ・シトリン・ペリドット・エメラルド・パライバトルマリン /
//     アクアマリン・サファイア・タンザナイト・アメジスト・スモーキークォーツ
TestScene gem_presets() {
    Scene s = make_default_stage(base_settings());
    crystal_stage(s, 430.0f);
    int i = 0;
    for (const MaterialPreset p : listed_presets()) {
        if (!is_gem_preset(p)) continue;
        const Vec3 at{-560.0f + 280.0f * static_cast<float>(i % 5), -300.0f + 260.0f * static_cast<float>(i / 5), 0.0f};
        cut_stone(s, BasicShapeKind::Gem, at, {-24.0f, 14.0f, 0.0f}, make_named_preset(p)).shape.size = gem_defaults(GemCut::Round).size * 1.15f;
        ++i;
    }
    remove_unused_materials(s);
    set_camera(s, {0.0f, -120.0f, -1350.0f}, {0.0f, -40.0f, 0.0f});
    TestScene t = make("gem_presets", "宝石のプリセット 15 種 (クリスタルの標準): 色がどれも違い、丸いカットの奥の面が折り重なって見える。ローズクォーツだけ少し濁る",
                       frame_of(s, 0.0, nullptr));
    t.quality.ssaa = 2;
    t.quality.crystal = CrystalQuality::Standard;
    return t;
}

// 86. 質感の一覧の小さな絵 (M2-44): 光が中を通る質感は宝石の形で、中を通る光をたどって描く
TestScene material_thumb_gem() {
    Scene src = make_default_stage(base_settings());
    src.render.preview.crystal = CrystalQuality::Standard;
    Material m = make_named_preset(MaterialPreset::Ruby);
    m.id = "m1";
    TestScene t = make("material_thumb_gem", "質感の一覧の小さな絵 (ルビー): 宝石の形で、奥の面が中に折り重なって見える",
                       make_material_preview_scene(src, m, PreviewShape::Auto));
    t.quality.ssaa = 2;
    return t;
}

// 90. フェード中の文字の後ろ (M2-41): 一覧で文字より後にある物も、透けた文字の後ろに見える。
//     左 = 不透明な棒、中 = 半透明の板 (文字の奥と手前)、右 = 2 つの文字が前後に重なる (前の文字が一覧で先)。
//     床の影だけの面も文字より後
TestScene letters_fade_behind() {
    Scene s = make_default_stage(base_settings());
    const auto text = [&](const char* string, Vec3 position, MaterialPreset preset) {
        Object t;
        t.id = make_unique_id(s, "o");
        t.name = "文字";
        t.type = ObjectType::Text;
        t.text.string = string;
        t.text.font = "Arial";
        t.text.size = 190.0f;
        t.text.depth = 40.0f;
        t.bevel.width = t.bevel.depth = 4.0f;
        t.transform.position = position;
        t.materials = {add_material(s, "文字", preset), {}, {}, {}};
        s.objects.push_back(std::move(t));
    };
    text("AB", {-420.0f, 0.0f, 0.0f}, MaterialPreset::Gold);
    text("CD", {0.0f, 0.0f, 0.0f}, MaterialPreset::WhitePlastic);
    text("EF", {420.0f, 40.0f, 0.0f}, MaterialPreset::Gold);
    text("GH", {440.0f, -40.0f, 160.0f}, MaterialPreset::BlueMetal);
    TextAnimator fade = make_text_animator(TextAnimKind::Range, "textanim1");
    fade.range_start = 0.0f;
    fade.range_end = 100.0f;
    fade.position = fade.rotation = {0.0f, 0.0f, 0.0f};
    fade.scale = 100.0f;
    fade.range_shape = text3d::RangeShape::Square;
    fade.opacity = 45.0f;
    animate_texts(s, fade);
    for (const float y : {-45.0f, 45.0f}) {
        shape(s, BasicShapeKind::Box, {-420.0f, y, 150.0f}, MaterialPreset::RedMetal).shape.size = {360.0f, 40.0f, 40.0f};
    }
    const auto plate = [&](Vec3 position, Vec3 color) {
        Material m;
        m.base_color = color;
        m.metallic = 0.0f;
        m.roughness = 0.5f;
        m.alpha_mode = AlphaMode::Blend;
        m.opacity = 0.6f;
        Object& o = shape(s, BasicShapeKind::Box, position, MaterialPreset::WhitePlastic);
        o.shape.size = {330.0f, 70.0f, 10.0f};
        assign_slot_material(s, o, 0, add_material(s, std::move(m)));
    };
    plate({0.0f, 50.0f, -120.0f}, {0.1f, 0.8f, 0.2f});
    plate({0.0f, -50.0f, 150.0f}, {0.9f, 0.3f, 0.05f});
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 150.0f, 100.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {2400.0f, 1200.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    floor.shadow.only = true;
    light(s, LightType::Directional, {-250.0f, -700.0f, -500.0f}, {0.0f, 0.0f, 0.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    remove_unused_materials(s);
    return make("letters_fade_behind", "フェード中の文字の後ろに、一覧で後にある不透明な棒・半透明の板・別の文字が見える (手前の板は文字の上)",
                frame_of(s, 0.0, nullptr));
}

// 91. 強い変形 (M2-42): 厚い形を強く曲げても、面の明暗が裏返らない。
//     上 = 厚い箱・厚い文字・球を 170 度、下 = 箱 (奥へ 170 度)・箱 (300 度)・先細り 180 % とねじり
TestScene deform_strong() {
    Scene s = make_default_stage(base_settings());
    const auto deform = [](Object& o, DeformType type, DeformAxis axis, float amount, float direction, float base) {
        Deformer d = make_deformer(type);
        d.id = next_deformer_id(o.deforms);
        d.axis = axis;
        d.amount = amount;
        d.direction = direction;
        d.base = base;
        o.deforms.push_back(std::move(d));
    };
    Material matte;
    matte.base_color = {0.1f, 0.25f, 0.4f};
    matte.metallic = 0.0f;
    matte.roughness = 0.6f;
    const std::string clay = add_material(s, std::move(matte));
    const auto box = [&](Vec3 position, Vec3 size, Vec3 rotation) -> Object& {
        Object& o = shape(s, BasicShapeKind::Box, position, MaterialPreset::WhitePlastic);
        assign_slot_material(s, o, 0, clay);
        o.shape.size = size;
        o.transform.rotation = rotation;
        return o;
    };
    deform(box({-420.0f, -160.0f, 0.0f}, {260.0f, 220.0f, 120.0f}, {-15.0f, 25.0f, 0.0f}), DeformType::Bend, DeformAxis::X, 170.0f, 0.0f, 50.0f);
    {
        Object t;
        t.id = make_unique_id(s, "o");
        t.name = "文字";
        t.type = ObjectType::Text;
        t.text.string = "BO";
        t.text.font = "Arial";
        t.text.size = 260.0f;
        t.text.depth = 70.0f;
        t.bevel.width = t.bevel.depth = 6.0f;
        t.materials = {add_material(s, "金", MaterialPreset::Gold), {}, {}, {}};
        t.transform.position = {0.0f, -160.0f, 0.0f};
        t.transform.rotation = {-15.0f, 20.0f, 0.0f};
        deform(t, DeformType::Bend, DeformAxis::X, 170.0f, 0.0f, 50.0f);
        s.objects.push_back(std::move(t));
    }
    {
        Object& ball = shape(s, BasicShapeKind::Sphere, {420.0f, -160.0f, 0.0f}, MaterialPreset::RedMetal);
        ball.shape.size = {240.0f, 240.0f, 240.0f};
        deform(ball, DeformType::Bend, DeformAxis::X, 170.0f, 0.0f, 50.0f);
    }
    deform(box({-420.0f, 170.0f, 0.0f}, {260.0f, 160.0f, 200.0f}, {-30.0f, 25.0f, 0.0f}), DeformType::Bend, DeformAxis::X, 170.0f, 90.0f, 50.0f);
    deform(box({0.0f, 170.0f, 0.0f}, {300.0f, 120.0f, 100.0f}, {-20.0f, 25.0f, 0.0f}), DeformType::Bend, DeformAxis::X, 300.0f, 0.0f, 50.0f);
    {
        Object& horn = box({420.0f, 170.0f, 0.0f}, {120.0f, 260.0f, 120.0f}, {-15.0f, 25.0f, 0.0f});
        deform(horn, DeformType::Taper, DeformAxis::Y, 180.0f, 0.0f, 100.0f);
        deform(horn, DeformType::Twist, DeformAxis::Y, 120.0f, 0.0f, 100.0f);
    }
    light(s, LightType::Directional, {-300.0f, -500.0f, -700.0f}, {0.0f, 0.0f, 0.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    remove_unused_materials(s);
    return make("deform_strong", "強い変形: 厚い箱・文字・球を 170 度・奥へ 170 度・300 度・先細りとねじり", frame_of(s, 0.0, nullptr));
}

// 92. 変形を 5 つ以上重ねる (M2-45): 左 = 22.5 度のねじりを 8 つ重ねた柱、その右 = 180 度のねじり 1 つの柱 (同じ形に見える)、
// 右 = 6 つ重ねた文字 (先細り → ねじり → 曲げ → 波打ち → ノイズ → 曲げ)、下 = 8 つ重ねた棒。影も同じ形で落ちる
TestScene deform_stack() {
    Scene s = make_default_stage(base_settings());
    const auto deform = [](Object& o, DeformType type, DeformAxis axis, float amount, float base) -> Deformer& {
        Deformer d = make_deformer(type);
        d.id = next_deformer_id(o.deforms);
        d.axis = axis;
        d.amount = amount;
        d.base = base;
        o.deforms.push_back(std::move(d));
        return o.deforms.back();
    };
    for (const bool many : {true, false}) {
        Object& column = shape(s, BasicShapeKind::Box, {many ? -560.0f : -360.0f, -40.0f, 0.0f}, MaterialPreset::Gold);
        column.shape.size = {90.0f, 420.0f, 90.0f};
        column.transform.rotation = {15.0f, 20.0f, 0.0f};
        for (int i = 0; i < (many ? 8 : 1); ++i) deform(column, DeformType::Twist, DeformAxis::Y, many ? 22.5f : 180.0f, 50.0f);
    }
    {
        Object t;
        t.id = make_unique_id(s, "o");
        t.name = "文字";
        t.type = ObjectType::Text;
        t.text.string = "STACK";
        t.text.font = "Arial";
        t.text.size = 240.0f;
        t.text.depth = 50.0f;
        t.bevel.width = t.bevel.depth = 6.0f;
        Border edge;
        edge.width = 8.0f;
        edge.material = add_material(s, "銀", MaterialPreset::Silver);
        t.borders.push_back(edge);
        t.materials = {add_material(s, "赤", MaterialPreset::RedMetal), {}, {}, {}};
        t.transform.position = {250.0f, -120.0f, 0.0f};
        deform(t, DeformType::Taper, DeformAxis::X, 40.0f, 0.0f);
        deform(t, DeformType::Twist, DeformAxis::X, 40.0f, 50.0f);
        deform(t, DeformType::Bend, DeformAxis::X, -60.0f, 50.0f);
        Deformer& wave = deform(t, DeformType::Wave, DeformAxis::X, 14.0f, 0.0f);
        wave.wavelength = 260.0f;
        Deformer& noise = deform(t, DeformType::Noise, DeformAxis::X, 10.0f, 50.0f);
        noise.wavelength = 120.0f;
        deform(t, DeformType::Bend, DeformAxis::X, 50.0f, 50.0f).direction = 90.0f;
        s.objects.push_back(std::move(t));
    }
    {
        // 曲げ (60 度) を 6 つ → ねじり → 先細り: 上限の 8 つ
        Object& rod = shape(s, BasicShapeKind::Box, {200.0f, 210.0f, 0.0f}, MaterialPreset::Chrome);
        rod.shape.size = {700.0f, 40.0f, 40.0f};
        rod.transform.rotation = {30.0f, 0.0f, 0.0f};
        for (int i = 0; i < 6; ++i) deform(rod, DeformType::Bend, DeformAxis::X, i % 2 == 0 ? 60.0f : -30.0f, 50.0f).direction = i % 2 == 0 ? 90.0f : 0.0f;
        deform(rod, DeformType::Twist, DeformAxis::X, 360.0f, 50.0f);
        deform(rod, DeformType::Taper, DeformAxis::X, 80.0f, 50.0f);
    }
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 330.0f, 100.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {2400.0f, 1600.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    floor.shadow.only = true;
    light(s, LightType::Directional, {-300.0f, -800.0f, -400.0f}, {0.0f, 150.0f, 100.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    remove_unused_materials(s);
    return make("deform_stack", "変形を 8 つまで重ねる: 8 つのねじり = 1 つのねじり・6 つ重ねた文字・8 つ重ねた棒・影", frame_of(s, 0.0, nullptr));
}

// 93. 形のモディファイアの「くり抜き・合体」(M2-46)。上の段 = 順番: 穴を 3 つ開けてから曲げた板 (穴も曲がる)、曲げてから穴を開けた板
// (穴はまっすぐ)、文字を曲げてから溝を彫り、全体をねじる。下の段 = くり抜き・合体と変形を交互に 5 段・くり抜く形の中のくり抜き・重なり → 先細り、
// オフの段 (くり抜かず、くり抜く形も描かない)。影も同じ形で落ちる
TestScene modifiers() {
    Scene s = make_default_stage(base_settings());
    const auto deform = [&s](const std::string& id, DeformType type, DeformAxis axis, float amount) -> Deformer& {
        Object& o = object(s, id);
        Deformer d = make_deformer(type);
        d.id = next_deformer_id(o.deforms);
        d.axis = axis;
        d.amount = amount;
        o.deforms.push_back(std::move(d));
        return o.deforms.back();
    };
    const auto body = [&s](Vec3 position, Vec3 size, Vec3 rotation, MaterialPreset preset) {
        Object& o = shape(s, BasicShapeKind::Box, position, preset);
        o.shape.size = size;
        o.transform.rotation = rotation;
        return o.id;
    };
    // host の中に形を足して、組み合わせる段を一番下に足す
    const auto combine = [&s](const std::string& host, BooleanOp op, BasicShapeKind kind, Vec3 position, Vec3 size, Vec3 rotation,
                              MaterialPreset preset) {
        Object& o = shape(s, kind, position, preset);
        o.shape.size = size;
        o.transform.rotation = rotation;
        o.parent = host;
        const std::string id = o.id;
        add_boolean_step(s, host, id, op);
        return id;
    };
    for (const bool cut_first : {true, false}) {
        const std::string plate = body({cut_first ? -450.0f : -90.0f, -190.0f, 0.0f}, {330.0f, 130.0f, 50.0f}, {-35.0f, 0.0f, 0.0f}, MaterialPreset::Gold);
        const auto bend = [&] { deform(plate, DeformType::Bend, DeformAxis::X, 150.0f).direction = 90.0f; };
        if (!cut_first) bend();
        for (const float x : {-100.0f, 0.0f, 100.0f}) {
            combine(plate, BooleanOp::Subtract, BasicShapeKind::Cylinder, {cut_first ? x : x * 0.75f, 0.0f, 0.0f}, {64.0f, 600.0f, 64.0f},
                    {90.0f, 0.0f, 0.0f}, MaterialPreset::RedMetal);
        }
        if (cut_first) bend();
    }
    {
        Object t;
        t.id = make_unique_id(s, "o");
        t.name = "文字";
        t.type = ObjectType::Text;
        t.text.string = "MOD";
        t.text.font = "Arial";
        t.text.size = 200.0f;
        t.text.depth = 60.0f;
        t.bevel.width = t.bevel.depth = 5.0f;
        Border edge;
        edge.width = 8.0f;
        edge.material = add_material(s, "銀", MaterialPreset::Silver);
        t.borders.push_back(edge);
        t.materials = {add_material(s, "青", MaterialPreset::BlueMetal), {}, {}, {}};
        t.transform.position = {360.0f, -190.0f, 0.0f};
        const std::string id = t.id;
        s.objects.push_back(std::move(t));
        deform(id, DeformType::Bend, DeformAxis::X, -60.0f);
        combine(id, BooleanOp::Subtract, BasicShapeKind::Box, {0.0f, 0.0f, -40.0f}, {700.0f, 26.0f, 60.0f}, {0.0f, 0.0f, 0.0f}, MaterialPreset::RedMetal);
        deform(id, DeformType::Twist, DeformAxis::X, 50.0f);
    }
    {
        // ねじり → 横穴 → 曲げ → 球を合体 → 先細り
        const std::string column = body({-480.0f, 150.0f, 0.0f}, {90.0f, 330.0f, 90.0f}, {-10.0f, 20.0f, 0.0f}, MaterialPreset::Silver);
        deform(column, DeformType::Twist, DeformAxis::Y, 90.0f);
        combine(column, BooleanOp::Subtract, BasicShapeKind::Cylinder, {0.0f, -40.0f, 0.0f}, {56.0f, 300.0f, 56.0f}, {90.0f, 0.0f, 0.0f}, MaterialPreset::RedMetal);
        deform(column, DeformType::Bend, DeformAxis::Y, 60.0f);
        combine(column, BooleanOp::Union, BasicShapeKind::Sphere, {30.0f, 120.0f, 0.0f}, {150.0f, 150.0f, 150.0f}, {}, MaterialPreset::PinkGold);
        deform(column, DeformType::Taper, DeformAxis::Y, 45.0f);
    }
    {
        // くり抜く形 (円柱) を、先に箱でくり抜いておく = 穴の中に箱の形が残る
        const std::string block = body({-160.0f, 160.0f, 0.0f}, {220.0f, 220.0f, 120.0f}, {-20.0f, 30.0f, 0.0f}, MaterialPreset::BlueMetal);
        const std::string tool = combine(block, BooleanOp::Subtract, BasicShapeKind::Cylinder, {0.0f, 0.0f, 0.0f}, {170.0f, 300.0f, 170.0f}, {90.0f, 0.0f, 0.0f}, MaterialPreset::Gold);
        combine(tool, BooleanOp::Subtract, BasicShapeKind::Box, {0.0f, 0.0f, 0.0f}, {60.0f, 400.0f, 60.0f}, {0.0f, 45.0f, 0.0f}, MaterialPreset::RedMetal);
        deform(block, DeformType::Twist, DeformAxis::X, 40.0f);
    }
    {
        const std::string gem = body({170.0f, 160.0f, 0.0f}, {200.0f, 200.0f, 200.0f}, {-25.0f, 35.0f, 0.0f}, MaterialPreset::GreenMetal);
        combine(gem, BooleanOp::Intersect, BasicShapeKind::Sphere, {}, {260.0f, 260.0f, 260.0f}, {}, MaterialPreset::Gold);
        deform(gem, DeformType::Taper, DeformAxis::Y, 60.0f).base = 100.0f;
    }
    {
        const std::string plain = body({450.0f, 160.0f, 0.0f}, {170.0f, 170.0f, 170.0f}, {-25.0f, 35.0f, 0.0f}, MaterialPreset::Copper);
        combine(plain, BooleanOp::Subtract, BasicShapeKind::Sphere, {0.0f, 0.0f, -85.0f}, {120.0f, 120.0f, 120.0f}, {}, MaterialPreset::Gold);
        combine(plain, BooleanOp::Subtract, BasicShapeKind::Cylinder, {}, {260.0f, 300.0f, 260.0f}, {}, MaterialPreset::Gold);
        object(s, plain).deforms.back().enabled = false;
    }
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 330.0f, 100.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {2400.0f, 1600.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    floor.shadow.only = true;
    light(s, LightType::Directional, {-300.0f, -800.0f, -400.0f}, {0.0f, 150.0f, 100.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    remove_unused_materials(s);
    return make("modifiers", "形のモディファイア: 穴 → 曲げ と 曲げ → 穴・溝を彫った文字・交互に 5 段・入れ子・重なり・オフの段・影", frame_of(s, 0.0, nullptr));
}

// 94. くり抜き・合体のグループの中の「始め・終わり」(M2-48)。1.5 秒の絵。左 = 範囲の中の円柱 (1〜2 秒) は穴を開ける。
// 真ん中 = 範囲の外の円柱 (2〜3 秒) は開けない。右 = 元の球が範囲の外 (0〜1 秒) なので、次の箱が元になり、円柱が穴を開ける
TestScene boolean_range() {
    Scene s = make_default_stage(base_settings());
    const auto group = [&s](float x) {
        const std::string id = add_boolean_group(s);
        Object& g = object(s, id);
        g.transform.position = {x, 0.0f, 0.0f};
        g.transform.rotation = {-25.0f, 35.0f, 0.0f};
        return id;
    };
    const auto member = [&s](const std::string& gid, BasicShapeKind kind, Vec3 size, MaterialPreset preset, float in, float out) -> Object& {
        Object& o = shape(s, kind, {}, preset);
        o.shape.size = size;
        o.parent = gid;
        o.boolean_op = BooleanOp::Subtract;
        o.time_in = in;
        o.time_out = out;
        return o;
    };
    const auto box_and_hole = [&](const std::string& gid, float in, float out) {
        Object& box = shape(s, BasicShapeKind::Box, {}, MaterialPreset::Gold);
        box.shape.size = {220.0f, 220.0f, 220.0f};
        box.parent = gid;
        member(gid, BasicShapeKind::Cylinder, {130.0f, 400.0f, 130.0f}, MaterialPreset::RedMetal, in, out).transform.rotation = {90.0f, 0.0f, 0.0f};
    };
    box_and_hole(group(-390.0f), 1.0f, 2.0f);
    box_and_hole(group(0.0f), 2.0f, 3.0f);
    const std::string g = group(390.0f);
    member(g, BasicShapeKind::Sphere, {300.0f, 300.0f, 300.0f}, MaterialPreset::BlueMetal, 0.0f, 1.0f);
    box_and_hole(g, 1.0f, 2.0f);
    light(s, LightType::Directional, {-300.0f, -800.0f, -400.0f}, {0.0f, 150.0f, 100.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    remove_unused_materials(s);
    return make("boolean_range", "くり抜き・合体のグループの「始め・終わり」: 範囲の外の形は穴を開けない・元が範囲の外なら次の形が元", frame_of(s, 1.5, nullptr));
}

// 95. くり抜き・合体のグループのモディファイア (M2-47)。左 = 溝を彫った文字 (初めの組み合わせ) を曲げてから丸い穴を開け、ねじる。
// 真ん中 = ねじった十字のグループでくり抜いた板を曲げる。右 = 球と柱の合体を波打たせてから角を落とす (重なり)
TestScene modifier_groups() {
    Scene s = make_default_stage(base_settings());
    const auto deform = [&s](const std::string& id, DeformType type, DeformAxis axis, float amount) -> Deformer& {
        Object& o = object(s, id);
        Deformer d = make_deformer(type);
        d.id = next_deformer_id(o.deforms);
        d.axis = axis;
        d.amount = amount;
        o.deforms.push_back(std::move(d));
        return o.deforms.back();
    };
    const auto group = [&s](const std::string& parent, Vec3 position, Vec3 rotation) {
        const std::string id = add_boolean_group(s);
        Object& g = object(s, id);
        g.parent = parent;
        g.transform.position = position;
        g.transform.rotation = rotation;
        return id;
    };
    const auto part = [&s](const std::string& parent, BasicShapeKind kind, Vec3 position, Vec3 size, Vec3 rotation, MaterialPreset preset, BooleanOp op) {
        Object& o = shape(s, kind, position, preset);
        o.shape.size = size;
        o.transform.rotation = rotation;
        o.parent = parent;
        o.boolean_op = op;
        return o.id;
    };
    {
        const std::string g = group({}, {-350.0f, 0.0f, 0.0f}, {-10.0f, 15.0f, 0.0f});
        Object t;
        t.id = make_unique_id(s, "o");
        t.name = "文字";
        t.parent = g;
        t.type = ObjectType::Text;
        t.text.string = "GO";
        t.text.font = "Arial";
        t.text.size = 260.0f;
        t.text.depth = 70.0f;
        t.bevel.width = t.bevel.depth = 6.0f;
        t.materials = {add_material(s, "金", MaterialPreset::Gold), {}, {}, {}};
        s.objects.push_back(std::move(t));
        part(g, BasicShapeKind::Box, {0.0f, 0.0f, -45.0f}, {700.0f, 26.0f, 60.0f}, {}, MaterialPreset::RedMetal, BooleanOp::Subtract);
        const std::string hole = part(g, BasicShapeKind::Cylinder, {110.0f, 85.0f, 0.0f}, {50.0f, 600.0f, 50.0f}, {90.0f, 0.0f, 0.0f}, MaterialPreset::BlueMetal, BooleanOp::Subtract);
        deform(g, DeformType::Bend, DeformAxis::X, -50.0f);
        add_boolean_step(s, g, hole, BooleanOp::Subtract);
        deform(g, DeformType::Twist, DeformAxis::X, 40.0f);
    }
    {
        Object& o = shape(s, BasicShapeKind::Box, {60.0f, 0.0f, 0.0f}, MaterialPreset::Silver);
        o.shape.size = {280.0f, 280.0f, 90.0f};
        o.transform.rotation = {-20.0f, 25.0f, 0.0f};
        const std::string plate = o.id;
        const std::string cross = group(plate, {}, {});
        part(cross, BasicShapeKind::Box, {}, {60.0f, 200.0f, 300.0f}, {}, MaterialPreset::RedMetal, BooleanOp::Subtract);
        part(cross, BasicShapeKind::Box, {}, {200.0f, 60.0f, 300.0f}, {}, MaterialPreset::Gold, BooleanOp::Union);
        deform(cross, DeformType::Twist, DeformAxis::Z, 100.0f);
        add_boolean_step(s, plate, cross, BooleanOp::Subtract);
        deform(plate, DeformType::Bend, DeformAxis::X, 60.0f).direction = 90.0f;
    }
    {
        const std::string g = group({}, {430.0f, 0.0f, 0.0f}, {-20.0f, 25.0f, 0.0f});
        part(g, BasicShapeKind::Cylinder, {}, {110.0f, 400.0f, 110.0f}, {}, MaterialPreset::GreenMetal, BooleanOp::Subtract);
        part(g, BasicShapeKind::Sphere, {}, {220.0f, 220.0f, 220.0f}, {}, MaterialPreset::PinkGold, BooleanOp::Union);
        const std::string edge = part(g, BasicShapeKind::Box, {}, {170.0f, 360.0f, 170.0f}, {}, MaterialPreset::BlueMetal, BooleanOp::Subtract);
        Deformer& wave = deform(g, DeformType::Wave, DeformAxis::Y, 25.0f);
        wave.wavelength = 400.0f;
        add_boolean_step(s, g, edge, BooleanOp::Intersect);
    }
    light(s, LightType::Directional, {-300.0f, -800.0f, -400.0f}, {0.0f, 150.0f, 100.0f});
    light(s, LightType::Ambient, {0.0f, -400.0f, 0.0f}, {}).light.intensity = 0.3f;
    remove_unused_materials(s);
    return make("modifier_groups", "グループのモディファイア: 溝を彫った文字を曲げて穴を開けてねじる・十字のグループでくり抜く・合体 → 波打ち → 重なり", frame_of(s, 0.0, nullptr));
}

// 散布 (M2-49) を足して、設定を返す
ScatterSettings& scatter(Object& o, ScatterArea area, Vec3 size, float count) {
    if (add_scatter_step(o).empty()) throw std::runtime_error("見た目のテスト: 散布を足せない: " + o.id);
    ScatterSettings& f = o.deforms.back().scatter;
    f.area = area;
    f.size = size;
    f.count = count;
    return f;
}

// ピボットを底にして地面 y へ置く (「ピボットを底へ」と同じ)
void stand_on(Object& o, float x, float y, float z) {
    o.transform.pivot = {0.0f, o.shape.size.y * 0.5f, 0.0f};
    o.transform.position = {x, y, z};
}

// 96. 散布 (M2-49): 地面の草・でこぼこの岩 (密度・間隔)・空の星・溝を彫った輪 (グループの散布を曲げて並べる)・
// 奥から重なる半透明の球・縁取りとグラデーションの文字。どれも影を落とし、影を受ける
TestScene scatter_field() {
    Scene s = make_default_stage(base_settings());
    Object& ground = shape(s, BasicShapeKind::Box, {0.0f, 240.0f, 100.0f}, MaterialPreset::WhitePlastic);
    ground.shape.size = {2600.0f, 20.0f, 1500.0f};
    front_material(s, ground).base_color = {0.1f, 0.075f, 0.05f};
    {
        Object& grass = shape(s, BasicShapeKind::Cone, {}, MaterialPreset::GreenMetal);
        grass.shape.size = {18.0f, 90.0f, 18.0f};
        stand_on(grass, 0.0f, 230.0f, 60.0f);
        ScatterSettings& f = scatter(grass, ScatterArea::Cylinder, {2000.0f, 0.0f, 1000.0f}, 400.0f);
        f.rotation_random = {14.0f, 180.0f, 14.0f};
        f.scale_min = 50.0f;
        f.scale_max = 150.0f;
    }
    {
        Object& rock = shape(s, BasicShapeKind::Sphere, {}, MaterialPreset::Silver);
        rock.shape.size = {120.0f, 80.0f, 100.0f};
        stand_on(rock, 0.0f, 240.0f, 0.0f);
        front_material(s, rock).roughness = 0.7f;
        Deformer rough = make_deformer(DeformType::Noise);
        rough.id = next_deformer_id(rock.deforms);
        rough.amount = 22.0f;
        rough.wavelength = 60.0f;
        rock.deforms.push_back(rough);
        ScatterSettings& f = scatter(rock, ScatterArea::Box, {1800.0f, 0.0f, 900.0f}, 0.0f);
        f.by_density = true;
        f.density = 0.1f;
        f.spacing = 220.0f;
        f.seed = 3;
        f.scale_min = 50.0f;
        f.scale_max = 130.0f;
    }
    {
        Object& star = golden(s, add_extrude(s, ProfileKind::Star));
        star.extrude.size = {60.0f, 60.0f, 16.0f};
        star.bevel.width = star.bevel.depth = 5.0f;
        star.transform.position = {0.0f, -300.0f, 100.0f};
        ScatterSettings& f = scatter(star, ScatterArea::Box, {1700.0f, 260.0f, 300.0f}, 60.0f);
        f.rotation_random = {180.0f, 180.0f, 180.0f};
        f.scale_min = 40.0f;
    }
    {
        const std::string group = add_boolean_group(s);
        object(s, group).transform.position = {0.0f, 60.0f, -60.0f};
        Object& disc = shape(s, BasicShapeKind::Cylinder, {}, MaterialPreset::RedMetal);
        disc.shape.size = {70.0f, 40.0f, 70.0f};
        disc.parent = group;
        Object& slot = shape(s, BasicShapeKind::Box, {}, MaterialPreset::Gold);
        slot.shape.size = {30.0f, 100.0f, 30.0f};
        slot.parent = group;
        slot.boolean_op = BooleanOp::Subtract;
        Object& g = object(s, group);
        ScatterSettings& f = scatter(g, ScatterArea::Box, {700.0f, 0.0f, 0.0f}, 40.0f);
        f.spacing = 45.0f;
        f.rotation_random = {60.0f, 0.0f, 0.0f};
        f.scale_min = f.scale_max = 90.0f;
        Deformer arch = make_deformer(DeformType::Bend);  // 散布より後ろ: 並びだけを弧に曲げる
        arch.id = next_deformer_id(g.deforms);
        arch.amount = 200.0f;
        g.deforms.push_back(arch);
    }
    {
        Object& bubble = shape(s, BasicShapeKind::Sphere, {620.0f, -20.0f, -60.0f}, MaterialPreset::Plastic);
        bubble.shape.size = {90.0f, 90.0f, 90.0f};
        Material& m = front_material(s, bubble);
        m.base_color = {0.15f, 0.45f, 0.95f};
        m.opacity = 0.45f;
        m.alpha_mode = AlphaMode::Blend;
        scatter(bubble, ScatterArea::Sphere, {340.0f, 340.0f, 340.0f}, 24.0f).spacing = 50.0f;
    }
    {
        Object t;
        t.id = make_unique_id(s, "o");
        t.name = "文字";
        t.type = ObjectType::Text;
        t.text.string = "GO";
        t.text.font = "Arial";
        t.text.size = 110.0f;
        t.text.depth = 30.0f;
        t.bevel.width = t.bevel.depth = 4.0f;
        t.borders.push_back({});
        t.borders.back().width = 6.0f;
        t.borders.back().material = add_material(s, "縁", MaterialPreset::BlueMetal);
        t.materials = {add_material(s, "面", MaterialPreset::Gold), {}, {}, {}};
        t.transform.position = {-640.0f, -20.0f, -80.0f};
        ScatterSettings& f = scatter(t, ScatterArea::Box, {360.0f, 300.0f, 200.0f}, 9.0f);
        f.spacing = 130.0f;
        f.rotation_random = {10.0f, 40.0f, 20.0f};
        s.objects.push_back(std::move(t));
    }
    light(s, LightType::Directional, {-500.0f, -800.0f, -500.0f}, {0.0f, 150.0f, 100.0f});
    light(s, LightType::Point, {150.0f, -60.0f, -250.0f}, {}).light.intensity = 0.5f;
    remove_unused_materials(s);
    set_camera(s, {0.0f, -160.0f, -1150.0f}, {0.0f, 20.0f, 0.0f});
    return make("scatter_field", "散布: 草 400・でこぼこの岩 (密度・間隔)・星・曲げて並べたグループの輪・奥から重なる半透明の球・縁取りの文字と、その影", frame_of(s, 0.0, nullptr));
}

// 散布した宝石・金の球・色の箱・光る粒を、つやのある黒い床に置く (97・99 で使う)
Scene scatter_gems() {
    Scene s = make_default_stage(base_settings());
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 180.0f, 200.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {2600.0f, 1800.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).roughness = 0.1f;
    {
        Object& gem = crystal_gem(s, {-20.0f, 60.0f, -140.0f}, {}, 70.0f, 8);
        gem.materials.front = add_material(s, crystal({0.6f, 0.85f, 1.0f}, 80.0f, 0.0f));
        ScatterSettings& f = scatter(gem, ScatterArea::Box, {1000.0f, 160.0f, 240.0f}, 12.0f);
        f.spacing = 130.0f;
        f.rotation_random = {60.0f, 180.0f, 60.0f};
    }
    {
        Object& ball = shape(s, BasicShapeKind::Sphere, {}, MaterialPreset::Gold);
        ball.shape.size = {90.0f, 90.0f, 90.0f};
        stand_on(ball, 0.0f, 180.0f, 160.0f);
        front_material(s, ball).roughness = 0.05f;
        ScatterSettings& f = scatter(ball, ScatterArea::Box, {1500.0f, 0.0f, 500.0f}, 30.0f);
        f.spacing = 110.0f;
        f.scale_min = 60.0f;
        f.scale_max = 160.0f;
    }
    {
        Object& box = shape(s, BasicShapeKind::Box, {}, MaterialPreset::WhitePlastic);
        box.shape.size = {60.0f, 200.0f, 60.0f};
        stand_on(box, 0.0f, 180.0f, 430.0f);
        front_material(s, box).base_color = {0.9f, 0.1f, 0.08f};
        ScatterSettings& f = scatter(box, ScatterArea::Box, {1800.0f, 0.0f, 100.0f}, 14.0f);
        f.spacing = 100.0f;
    }
    Object& sun = light(s, LightType::Directional, {-400.0f, -900.0f, -500.0f}, {0.0f, 0.0f, 0.0f});
    sun.light.intensity = 0.9f;
    sun.light.shadow_diffusion = 20.0f;
    remove_unused_materials(s);
    set_camera(s, {0.0f, -190.0f, -1050.0f}, {0.0f, 50.0f, 0.0f});
    return s;
}

// 97. 散布 (M2-49) とクリスタル・映り込み・集光模様: 宝石の中と後ろに、ほかの写しが曲がって見える。床と金の球に写しが映る。
// 宝石の写しごとに、集光模様と色の付いた影が落ちる
TestScene scatter_crystal() {
    TestScene t = make("scatter_crystal", "散布した宝石・金の球・箱: 中を通る光・床と金への映り込み・写しごとの集光模様", frame_of(scatter_gems(), 0.0, nullptr));
    t.quality.crystal = CrystalQuality::Standard;
    t.quality.reflection = ReflectionQuality::Standard;
    return t;
}

// 98. 散布 (M2-49) と被写界深度の高品質: レンズの位置を変えた何十枚のどれでも、全部の写しが同じ所に出る
TestScene scatter_dof() {
    Scene s = make_default_stage(base_settings());
    s.environment.preset = text3d::EnvPreset::Neon;
    set_camera(s, {0.0f, -100.0f, -1000.0f}, {0.0f, 0.0f, 0.0f});
    Object& box = shape(s, BasicShapeKind::Box, {0.0f, 40.0f, 0.0f}, MaterialPreset::Copper);
    box.shape.size = {70.0f, 70.0f, 70.0f};
    ScatterSettings& f = scatter(box, ScatterArea::Box, {1100.0f, 300.0f, 1100.0f}, 40.0f);
    f.spacing = 120.0f;
    f.rotation_random = {180.0f, 180.0f, 180.0f};
    Object& veil = shape(s, BasicShapeKind::Sphere, {260.0f, -60.0f, -200.0f}, MaterialPreset::Plastic);
    veil.shape.size = {110.0f, 110.0f, 110.0f};
    front_material(s, veil).base_color = {0.2f, 0.9f, 0.4f};
    front_material(s, veil).opacity = 0.5f;
    front_material(s, veil).alpha_mode = AlphaMode::Blend;
    scatter(veil, ScatterArea::Sphere, {400.0f, 300.0f, 700.0f}, 9.0f).spacing = 90.0f;
    Object& spark = shape(s, BasicShapeKind::Sphere, {0.0f, -200.0f, 1400.0f}, MaterialPreset::Emissive);
    spark.shape.size = {26.0f, 26.0f, 26.0f};
    front_material(s, spark).emission = {1.0f, 0.6f, 0.25f};
    front_material(s, spark).emission_strength = 40.0f;
    scatter(spark, ScatterArea::Box, {2600.0f, 900.0f, 300.0f}, 30.0f).spacing = 150.0f;
    light(s, LightType::Directional, {-400.0f, -900.0f, -500.0f}, {0.0f, 0.0f, 0.0f});
    CameraProps& cam = render_camera(s);
    cam.dof = true;
    cam.f_stop = 0.7f;
    cam.focus_range = 100.0f;
    cam.blur_max = 60.0f;
    cam.blur_near = 80.0f;
    remove_unused_materials(s);
    TestScene t = make("scatter_dof", "散布と被写界深度の高品質: 手前と奥の銅の箱・半透明の球・遠くの光の粒", frame_of(s, 0.0, nullptr));
    t.quality.dof = DofQuality::High;
    return t;
}

// 99. 散布 (M2-49) とレイトレーシング: 写しどうしが、床・金の球・宝石の中に映る
TestScene scatter_rays() {
    return ray_traced(make("scatter_rays", "散布した宝石・金の球・箱のレイトレーシング: 写しどうしの映り込み・屈折・影", frame_of(scatter_gems(), 0.0, nullptr)));
}

// 100. ほかのオブジェクトの表面に置く散布 (M2-50): でこぼこの地面の草 (半分だけ沿わせる)・球の全部の面のとげ・文字の前面に貼った星・
// 隠した輪の面に並べた金の粒・くり抜いた台の上のピン (穴には立たない)・曲げた板の上のタイル
ScatterSettings& scatter_on(Object& o, const std::string& target, float count) {
    ScatterSettings& f = scatter(o, ScatterArea::Surface, ScatterSettings{}.size, count);
    f.surface = target;
    return f;
}

TestScene scatter_surface() {
    Scene s = make_default_stage(base_settings());
    {
        Object& ground = shape(s, BasicShapeKind::Box, {0.0f, 260.0f, 150.0f}, MaterialPreset::WhitePlastic);
        ground.shape.size = {2600.0f, 20.0f, 1500.0f};
        front_material(s, ground).base_color = {0.1f, 0.075f, 0.05f};
        Deformer hills = make_deformer(DeformType::Noise);
        hills.id = next_deformer_id(ground.deforms);
        hills.amount = 110.0f;
        hills.wavelength = 520.0f;
        hills.detail = 1;
        hills.axes = {0.0f, 100.0f, 0.0f};
        ground.deforms.push_back(hills);
        const std::string on = ground.id;
        Object& grass = shape(s, BasicShapeKind::Cone, {}, MaterialPreset::GreenMetal);
        grass.shape.size = {16.0f, 80.0f, 16.0f};
        ScatterSettings& f = scatter_on(grass, on, 900.0f);
        f.align = 50.0f;
        f.rotation_random = {12.0f, 180.0f, 12.0f};
        f.scale_min = 50.0f;
        f.scale_max = 140.0f;
    }
    {
        Object& ball = shape(s, BasicShapeKind::Sphere, {-560.0f, 30.0f, -60.0f}, MaterialPreset::RedMetal);
        ball.shape.size = {200.0f, 200.0f, 200.0f};
        const std::string on = ball.id;
        Object& spike = shape(s, BasicShapeKind::Cone, {}, MaterialPreset::Silver);
        spike.shape.size = {20.0f, 55.0f, 20.0f};
        ScatterSettings& f = scatter_on(spike, on, 90.0f);
        f.facing = SurfaceFacing::All;
        f.spacing = 32.0f;
    }
    {
        Object t;
        t.id = make_unique_id(s, "o");
        t.name = "文字";
        t.type = ObjectType::Text;
        t.text.string = "GO";
        t.text.font = "Arial";
        t.text.size = 330.0f;
        t.text.depth = 60.0f;
        t.bevel.width = t.bevel.depth = 6.0f;
        t.materials = {add_material(s, "面", MaterialPreset::BlueMetal), {}, {}, {}};
        t.transform.position = {-60.0f, -90.0f, 60.0f};
        t.transform.rotation = {-8.0f, 18.0f, 0.0f};
        const std::string on = t.id;
        s.objects.push_back(std::move(t));
        Object& star = golden(s, add_extrude(s, ProfileKind::Star));
        star.extrude.size = {30.0f, 30.0f, 10.0f};
        star.bevel.width = star.bevel.depth = 2.0f;
        ScatterSettings& f = scatter_on(star, on, 90.0f);
        f.facing = SurfaceFacing::Front;
        f.slope = 5.0f;
        f.contact = SurfaceContact::Back;
        f.spacing = 26.0f;
        f.scale_min = 60.0f;
    }
    {
        Object& ring = shape(s, BasicShapeKind::Torus, {470.0f, -210.0f, 0.0f}, MaterialPreset::Gold);
        ring.shape.size = {260.0f, 260.0f, 60.0f};
        ring.transform.rotation = {20.0f, -30.0f, 0.0f};
        ring.visible = false;  // 面だけを使う
        const std::string on = ring.id;
        Object& bead = shape(s, BasicShapeKind::Sphere, {}, MaterialPreset::Gold);
        bead.shape.size = {22.0f, 22.0f, 22.0f};
        ScatterSettings& f = scatter_on(bead, on, 260.0f);
        f.facing = SurfaceFacing::All;
        f.spacing = 17.0f;
        f.scale_min = 40.0f;
        f.scale_max = 110.0f;
    }
    {
        Object& plate = shape(s, BasicShapeKind::Box, {390.0f, 90.0f, -180.0f}, MaterialPreset::Silver);
        plate.shape.size = {330.0f, 40.0f, 240.0f};
        plate.transform.rotation = {24.0f, 12.0f, 0.0f};
        const std::string on = plate.id;
        Object& hole = shape(s, BasicShapeKind::Cylinder, {-50.0f, 0.0f, 0.0f}, MaterialPreset::Gold);
        hole.shape.size = {130.0f, 200.0f, 130.0f};
        hole.parent = on;
        add_boolean_step(s, on, hole.id, BooleanOp::Subtract);
        Object& pin = shape(s, BasicShapeKind::Cylinder, {}, MaterialPreset::RedMetal);
        pin.shape.size = {14.0f, 40.0f, 14.0f};
        ScatterSettings& f = scatter_on(pin, on, 0.0f);
        f.by_density = true;
        f.density = 9.0f;
        f.spacing = 18.0f;
        f.scale_min = 60.0f;
        f.scale_max = 140.0f;
    }
    {
        Object& arch = shape(s, BasicShapeKind::Box, {-440.0f, -300.0f, 260.0f}, MaterialPreset::WhitePlastic);
        arch.shape.size = {620.0f, 12.0f, 140.0f};
        Deformer bend = make_deformer(DeformType::Bend);
        bend.id = next_deformer_id(arch.deforms);
        bend.amount = -130.0f;
        arch.deforms.push_back(bend);
        const std::string on = arch.id;
        Object& tile = shape(s, BasicShapeKind::Box, {}, MaterialPreset::BlueMetal);
        tile.shape.size = {34.0f, 34.0f, 8.0f};
        ScatterSettings& f = scatter_on(tile, on, 60.0f);
        f.facing = SurfaceFacing::All;
        f.contact = SurfaceContact::Back;
        f.spacing = 40.0f;
        f.lift = 14.0f;
        f.scale_min = f.scale_max = 100.0f;
    }
    light(s, LightType::Directional, {-500.0f, -800.0f, -500.0f}, {0.0f, 150.0f, 100.0f});
    light(s, LightType::Point, {150.0f, -60.0f, -350.0f}, {}).light.intensity = 0.5f;
    remove_unused_materials(s);
    set_camera(s, {0.0f, -260.0f, -1150.0f}, {0.0f, 0.0f, 0.0f});
    return make("scatter_surface", "表面に置く散布: でこぼこの地面の草・球のとげ・文字の前面の星・隠した輪の金の粒・くり抜いた台のピン・曲げた板から浮かせたタイル", frame_of(s, 0.0, nullptr));
}

// 101. グループの散布 (M2-51): 葉を散らした木を、さらに地面へ散らす (散布の中の散布)・草と石と花 (茎 + 花のグループ) を割合を変えて混ぜる・
// 箱と金の球と半透明の球を混ぜて、並びを弧に曲げる
Object& member(Scene& s, const std::string& group, BasicShapeKind kind, Vec3 at, Vec3 size, MaterialPreset preset) {
    Object& o = shape(s, kind, at, preset);
    o.shape.size = size;
    o.parent = group;
    return o;
}

TestScene scatter_groups() {
    Scene s = make_default_stage(base_settings());
    std::string ground_id;
    {
        Object& ground = shape(s, BasicShapeKind::Box, {0.0f, 260.0f, 250.0f}, MaterialPreset::WhitePlastic);
        ground.shape.size = {3000.0f, 20.0f, 1700.0f};
        front_material(s, ground).base_color = {0.05f, 0.09f, 0.03f};
        Deformer hills = make_deformer(DeformType::Noise);
        hills.id = next_deformer_id(ground.deforms);
        hills.amount = 130.0f;
        hills.wavelength = 700.0f;
        hills.detail = 1;
        hills.axes = {0.0f, 100.0f, 0.0f};
        ground.deforms.push_back(hills);
        ground_id = ground.id;
    }
    {
        const std::string tree = add_group(s);
        front_material(s, member(s, tree, BasicShapeKind::Cylinder, {0.0f, -60.0f, 0.0f}, {16.0f, 140.0f, 16.0f}, MaterialPreset::WhitePlastic)).base_color = {0.16f, 0.07f, 0.03f};
        Object& crown = member(s, tree, BasicShapeKind::Sphere, {0.0f, -170.0f, 0.0f}, {120.0f, 150.0f, 120.0f}, MaterialPreset::WhitePlastic);
        front_material(s, crown).base_color = {0.02f, 0.07f, 0.02f};
        const std::string on = crown.id;
        Object& leaf = member(s, tree, BasicShapeKind::Cone, {}, {22.0f, 34.0f, 6.0f}, MaterialPreset::GreenMetal);
        ScatterSettings& l = scatter_on(leaf, on, 90.0f);
        l.facing = SurfaceFacing::All;
        l.align = 70.0f;
        ScatterSettings& f = scatter_on(object(s, tree), ground_id, 34.0f);
        f.align = 0.0f;
        f.spacing = 170.0f;
        f.lift = -10.0f;
        f.scale_min = 60.0f;
        f.scale_max = 130.0f;
        f.seed = 5;
    }
    {
        const std::string field = add_group(s);
        const std::string grass = member(s, field, BasicShapeKind::Cone, {-200.0f, 0.0f, 0.0f}, {9.0f, 44.0f, 9.0f}, MaterialPreset::GreenMetal).id;
        const std::string rock = member(s, field, BasicShapeKind::Sphere, {300.0f, 90.0f, 0.0f}, {46.0f, 30.0f, 38.0f}, MaterialPreset::Silver).id;
        const std::string flower = add_group(s);
        object(s, flower).parent = field;
        object(s, flower).transform.position = {0.0f, -400.0f, 0.0f};
        member(s, flower, BasicShapeKind::Cylinder, {0.0f, -25.0f, 0.0f}, {3.0f, 50.0f, 3.0f}, MaterialPreset::GreenMetal);
        member(s, flower, BasicShapeKind::Sphere, {0.0f, -56.0f, 0.0f}, {24.0f, 14.0f, 24.0f}, MaterialPreset::RedMetal);
        ScatterSettings& f = scatter_on(object(s, field), ground_id, 900.0f);
        f.mix = true;
        f.weights = {{grass, 7.0f}, {rock, 0.6f}, {flower, 1.5f}};
        f.align = 40.0f;
        f.rotation_random = {10.0f, 180.0f, 10.0f};
    }
    {
        const std::string chain = add_group(s);
        Object& c = object(s, chain);
        c.transform.position = {0.0f, -330.0f, 0.0f};
        ScatterSettings& f = scatter(c, ScatterArea::Box, {1300.0f, 40.0f, 60.0f}, 44.0f);
        f.mix = true;
        f.spacing = 34.0f;
        f.rotation_random = {180.0f, 180.0f, 180.0f};
        Deformer bend = make_deformer(DeformType::Bend);
        bend.id = next_deformer_id(c.deforms);
        bend.amount = -100.0f;
        c.deforms.push_back(bend);
        member(s, chain, BasicShapeKind::Box, {}, {34.0f, 34.0f, 34.0f}, MaterialPreset::BlueMetal);
        member(s, chain, BasicShapeKind::Sphere, {0.0f, 100.0f, 0.0f}, {38.0f, 38.0f, 38.0f}, MaterialPreset::Gold);
        Material& bubble = front_material(s, member(s, chain, BasicShapeKind::Sphere, {0.0f, -100.0f, 0.0f}, {54.0f, 54.0f, 54.0f}, MaterialPreset::Plastic));
        bubble.base_color = {0.95f, 0.25f, 0.35f};
        bubble.opacity = 0.45f;
        bubble.alpha_mode = AlphaMode::Blend;
    }
    light(s, LightType::Directional, {-500.0f, -800.0f, -500.0f}, {0.0f, 150.0f, 100.0f});
    remove_unused_materials(s);
    set_camera(s, {0.0f, -240.0f, -1150.0f}, {0.0f, 0.0f, 0.0f});
    return make("scatter_groups", "グループの散布: 葉を散らした木を地面へ散らす・草と石と花を割合を変えて混ぜる・箱と金の球と半透明の球を混ぜて弧に曲げる", frame_of(s, 0.0, nullptr));
}

// 102. 散布の軽量化 (M2-52): カメラもポイントライトも、岩と箱と半透明の球の群れの中。画面の外の写しと、影の絵 (6 面) の 1 枚ずつに
// 入らない写しを描かなくても、画面の縁で欠けない・影が消えない・透ける球が奥から重なる
TestScene scatter_inside() {
    Scene s = make_default_stage(base_settings());
    {
        Object& ground = shape(s, BasicShapeKind::Box, {0.0f, 330.0f, 0.0f}, MaterialPreset::WhitePlastic);
        ground.shape.size = {4200.0f, 20.0f, 4200.0f};
        front_material(s, ground).base_color = {0.35f, 0.3f, 0.26f};
    }
    {
        Object& rock = shape(s, BasicShapeKind::Sphere, {0.0f, 0.0f, 0.0f}, MaterialPreset::WhitePlastic);
        rock.shape.size = {60.0f, 46.0f, 52.0f};
        rock.shape.segments = 14;
        rock.shape.rings = 8;
        front_material(s, rock).base_color = {0.5f, 0.47f, 0.42f};
        Deformer dents = make_deformer(DeformType::Noise);
        dents.id = next_deformer_id(rock.deforms);
        dents.amount = 12.0f;
        dents.wavelength = 50.0f;
        rock.deforms.push_back(dents);
        ScatterSettings& f = scatter(rock, ScatterArea::Box, {3600.0f, 1500.0f, 3600.0f}, 2200.0f);
        f.spacing = 70.0f;
        f.rotation_random = {180.0f, 180.0f, 180.0f};
        f.scale_min = 40.0f;
        f.scale_max = 200.0f;
    }
    {
        Object& bar = shape(s, BasicShapeKind::Box, {0.0f, 0.0f, 0.0f}, MaterialPreset::Gold);  // 細長い物は、真ん中が画面の外でも端が写る
        bar.shape.size = {14.0f, 700.0f, 14.0f};
        ScatterSettings& f = scatter(bar, ScatterArea::Cylinder, {2600.0f, 900.0f, 2600.0f}, 90.0f);
        f.spacing = 160.0f;
        f.rotation_random = {60.0f, 180.0f, 60.0f};
        f.seed = 3;
    }
    {
        Object& bubble = shape(s, BasicShapeKind::Sphere, {0.0f, 0.0f, 0.0f}, MaterialPreset::Plastic);
        bubble.shape.size = {110.0f, 110.0f, 110.0f};
        Material& m = front_material(s, bubble);
        m.base_color = {0.2f, 0.55f, 0.95f};
        m.opacity = 0.45f;
        m.alpha_mode = AlphaMode::Blend;
        ScatterSettings& f = scatter(bubble, ScatterArea::Sphere, {2400.0f, 1000.0f, 2400.0f}, 160.0f);
        f.spacing = 130.0f;
        f.seed = 8;
    }
    Object& lamp = light(s, LightType::Point, {-330.0f, -260.0f, 120.0f}, {});
    lamp.light.intensity *= 2.0f;
    remove_unused_materials(s);
    set_camera(s, {-60.0f, -40.0f, -260.0f}, {60.0f, 20.0f, 400.0f});
    return make("scatter_inside", "散布の軽量化: カメラとポイントライトが群れの中。画面の外・影の絵の外の写しを省いても、縁で欠けず影も消えない", frame_of(s, 0.0, nullptr));
}

// 103. 散布の「プレビューの数」(M2-53): 101 と同じシーンで、木を 50%・葉を 40%・混ぜた草花と箱を 20% に減らす。残った写しは 101 と同じ所にあり、
// 木は幹と葉がそろって減る
TestScene scatter_preview() {
    TestScene t = scatter_groups();
    t.name = "scatter_preview";
    t.about = "散布のプレビューの数: 木 50%・葉 40%・混ぜた物 20%。残った写しは scatter_groups と同じ所";
    for (Object& o : t.scene.objects) {
        for (Deformer& d : o.deforms) {
            if (d.scatters()) d.scatter.preview = !is_plain_group(o) ? 40.0f : d.scatter.mix ? 20.0f : 50.0f;
        }
    }
    return t;
}

// 104. 霧 (M2-54): 奥へ並ぶ柱が、遠いほど・低いほど霧に隠れる。環境の背景にも掛かる。ムラは時間で流れた後の形
TestScene fog_depth() {
    Scene s = make_default_stage(base_settings());
    s.environment.preset = text3d::EnvPreset::Sky;
    s.environment.background.show = true;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 260.0f, 3000.0f}, MaterialPreset::Plastic);
    floor.shape.size = {12000.0f, 8000.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).base_color = {0.12f, 0.16f, 0.1f};
    for (int i = 0; i < 5; ++i) {
        const float t = static_cast<float>(i), z = 700.0f * t;
        for (const float x : {-520.0f, 520.0f}) {
            Object& o = shape(s, BasicShapeKind::Box, {x, 0.0f, z}, x < 0.0f ? MaterialPreset::RedMetal : MaterialPreset::Gold);
            o.shape.size = {150.0f, 520.0f, 150.0f};
            o.transform.rotation = {0.0f, 20.0f * t, 0.0f};
        }
    }
    light(s, LightType::Directional, {-500.0f, -800.0f, -600.0f}, {0.0f, 0.0f, 0.0f}).light.shadow_diffusion = 60.0f;
    s.fog.enabled = true;
    s.fog.density = 45.0f;
    s.fog.start = 700.0f;
    s.fog.range = 9000.0f;
    s.fog.height_base = 260.0f;
    s.fog.height_fade = 700.0f;
    s.fog.noise = 80.0f;
    s.fog.noise_size = 500.0f;
    set_camera(s, {0.0f, -120.0f, -1100.0f}, {0.0f, -20.0f, 1000.0f});
    return make("fog_depth", "霧: 奥へ並ぶ柱が遠いほど隠れる・上ほど薄い・ムラ・何も無い所と環境の背景にも掛かる", frame_of(s, 1.5, nullptr));
}

// 105. 光の筋 (M2-54): 文字のすぐ後ろのスポットの光が、文字のすき間から手前へ筋になって広がる。右は配光 (IES) の形が霧に出る。
// 環境の背景は無く、霧は透明な画像のαになる
TestScene fog_shafts() {
    Scene s = make_default_stage(base_settings());
    s.environment.intensity = 0.05f;
    add_dialog_text(s);
    TextLook look = text_look("RAY");
    look.transform.position = {-160.0f, 0.0f, 0.0f};
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 330.0f, 200.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {4000.0f, 3000.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    Object& lamp = light(s, LightType::Spot, {-160.0f, -20.0f, 190.0f}, {-160.0f, 0.0f, 0.0f});
    lamp.light.cone = 150.0f;
    lamp.light.intensity = 8.0f;
    lamp.light.radius = 300.0f;
    lamp.light.color = {1.0f, 0.78f, 0.45f};
    Object& down = light(s, LightType::Point, {700.0f, -420.0f, 100.0f}, {});
    down.light.ies.path = "light_downlight.ies";
    down.light.aim = true;
    down.light.target = {700.0f, 330.0f, 101.0f};
    down.light.intensity = 1.5f;
    down.light.color = {0.55f, 0.75f, 1.0f};
    down.light.fog = 200.0f;
    s.fog.enabled = true;
    s.fog.density = 30.0f;
    s.fog.range = 4000.0f;
    s.fog.anisotropy = 45.0f;
    s.fog.ambient = 50.0f;
    set_camera(s, {150.0f, -60.0f, -1300.0f}, {0.0f, -20.0f, 0.0f});
    return make("fog_shafts", "光の筋: 文字のすき間から手前へ広がるスポットの光・霧に出る配光 (IES) の形。霧は透明な画像のαになる", frame_of(s, 0.0, &look));
}

// 106. 霧とほかの描き方 (M2-54): 81 と同じシーンに霧。クリスタルの奥・映り込み・フェード中の文字・半透明・すき間の陰りが、霧の中で浮かない
TestScene fog_mix() {
    TestScene t = reflect_mix();
    t.name = "fog_mix";
    t.about = "霧とほかの描き方: クリスタルの中と奥・屈折の写し・映り込み・フェード中の文字・半透明・すき間の陰り・影だけの床";
    t.quality.ssaa = 1;
    t.quality.crystal = CrystalQuality::Standard;
    t.quality.reflection = ReflectionQuality::Standard;
    t.quality.fog = FogQuality::High;
    Scene& s = t.scene;
    s.environment.background.show = true;
    s.effects.ao.strength = 0.8f;
    Object& pane = shape(s, BasicShapeKind::Box, {-560.0f, -190.0f, -160.0f}, MaterialPreset::Glass);
    pane.shape.size = {240.0f, 240.0f, 40.0f};
    Object& base = shape(s, BasicShapeKind::Plane, {0.0f, 228.0f, -520.0f}, MaterialPreset::WhitePlastic);
    base.shape.size = {2600.0f, 500.0f, 0.0f};
    base.transform.rotation = {90.0f, 0.0f, 0.0f};
    base.shadow.only = true;
    s.fog.enabled = true;
    s.fog.color = {0.75f, 0.88f, 1.0f};
    s.fog.density = 55.0f;
    s.fog.start = 500.0f;
    s.fog.range = 3000.0f;
    return t;
}

// 107. 霧とレイトレース・被写界深度 (M2-54): 71 と同じシーンに霧。レンズの位置を変えた何十回で同じ格子を使う
TestScene fog_rays() {
    TestScene t = ray_dof();
    t.name = "fog_rays";
    t.about = "霧とレイトレース・被写界深度: 71 (ray_dof) に霧。奥の光る球ほど霧に隠れ、影だけの床と背景にも掛かる";
    t.scene.fog.enabled = true;
    t.scene.fog.density = 50.0f;
    t.scene.fog.range = 4000.0f;
    return t;
}

// 108. 窓から差す日差し (M2-54): 壁の窓を通った平行な光が、霧の中で筋になる。影を受ける物は無く、薄い板 (厚みなし) と球の影も霧に伸びる
TestScene fog_sun() {
    Scene s = make_default_stage(base_settings());
    s.environment.intensity = 0.12f;
    const auto block = [&s](Vec3 position, Vec3 size, MaterialPreset preset) {
        Object& o = shape(s, BasicShapeKind::Box, position, preset);
        o.shape.size = size;
        o.shadow.receive = false;
    };
    block({-700.0f, -1160.0f, 500.0f}, {60.0f, 1500.0f, 4600.0f}, MaterialPreset::WhitePlastic);  // 窓の上
    block({-700.0f, 1410.0f, 500.0f}, {60.0f, 3000.0f, 4600.0f}, MaterialPreset::WhitePlastic);     // 窓の下
    for (int i = 0; i < 12; ++i) block({-700.0f, -250.0f, -1700.0f + 400.0f * static_cast<float>(i)}, {60.0f, 340.0f, 190.0f}, MaterialPreset::WhitePlastic);
    Object& board = shape(s, BasicShapeKind::Plane, {-260.0f, 0.0f, 250.0f}, MaterialPreset::Gold);  // 厚みなし
    board.shape.size = {200.0f, 200.0f, 0.0f};
    board.transform.rotation = {0.0f, 70.0f, 0.0f};
    board.shadow.receive = false;
    Object& ball = shape(s, BasicShapeKind::Sphere, {-120.0f, 60.0f, -80.0f}, MaterialPreset::Chrome);
    ball.shape.size = {170.0f, 170.0f, 170.0f};
    ball.shadow.receive = false;
    Object& sun = light(s, LightType::Directional, {-1000.0f, -480.0f, 100.0f}, {0.0f, 0.0f, 0.0f});
    sun.light.intensity = 2.5f;
    sun.light.color = {1.0f, 0.88f, 0.65f};
    s.fog.enabled = true;
    s.fog.density = 40.0f;
    s.fog.range = 4000.0f;
    set_camera(s, {520.0f, -120.0f, -1250.0f}, {-240.0f, 40.0f, 200.0f});
    return make("fog_sun", "窓から差す日差し: 壁の窓を通った平行な光が霧の中で筋になる・厚みの無い板と球の影も霧に伸びる (影を受ける物は無い)",
                frame_of(s, 0.0, nullptr));
}

Object& volume(Scene& s, VolumePreset preset, Vec3 position, Vec3 size) {
    add_volume(s, preset);
    Object& o = s.objects.back();
    o.transform.position = position;
    o.volume.size = size;
    return o;
}

// 109. 雲 (M2-55): 晴れた空に雲。範囲の形 3 種・ムラの細かさ・もこもこ・自分の影。金の球は雲に半分埋まり、銅の輪は後ろに隠れる
TestScene volume_clouds() {
    Scene s = make_default_stage(base_settings());
    s.environment.preset = text3d::EnvPreset::Sky;
    s.environment.background.show = true;
    Object& big = volume(s, VolumePreset::Cloud, {-330.0f, -40.0f, 200.0f}, {900.0f, 420.0f, 500.0f});
    big.volume.shape = text3d::VolumeShape::Sphere;
    Object& flat = volume(s, VolumePreset::Cloud, {520.0f, 190.0f, 300.0f}, {900.0f, 200.0f, 600.0f});
    flat.volume.shape = text3d::VolumeShape::Box;
    flat.volume.puff = 0.0f;
    flat.volume.noise_size = 160.0f;
    flat.volume.color = {1.0f, 0.86f, 0.74f};
    Object& tube = volume(s, VolumePreset::Cloud, {470.0f, -260.0f, 100.0f}, {260.0f, 620.0f, 260.0f});
    tube.volume.shape = text3d::VolumeShape::Cylinder;
    tube.volume.detail = 2;
    tube.transform.rotation = {0.0f, 0.0f, 70.0f};
    Object& ball = shape(s, BasicShapeKind::Sphere, {-190.0f, -10.0f, 130.0f}, MaterialPreset::Gold);
    ball.shape.size = {260.0f, 260.0f, 260.0f};
    Object& ring = shape(s, BasicShapeKind::Torus, {-480.0f, -190.0f, 620.0f}, MaterialPreset::Copper);
    ring.shape.size = {620.0f, 110.0f, 620.0f};
    ring.transform.rotation = {70.0f, 0.0f, 20.0f};
    light(s, LightType::Directional, {-600.0f, -900.0f, -350.0f}, {0.0f, 0.0f, 0.0f}).light.intensity = 1.6f;
    set_camera(s, {0.0f, 40.0f, -1500.0f}, {0.0f, -40.0f, 0.0f});
    return make("volume_clouds", "雲: 範囲の形 3 種・ムラの細かさ・もこもこ・自分の影。金の球は雲に半分埋まり、銅の輪は後ろに隠れる", frame_of(s, 0.0, nullptr));
}

// 110. 煙 (M2-55): 環境の背景なし (煙は透明な画像のαになる)。後ろのスポットの光が箱の列で切れて煙に筋の影を作る。発光・流れた後の形・
// 透ける板の手前と奥・縁のなめらかさ (MSAA)
TestScene volume_smoke() {
    Scene s = make_default_stage(base_settings());
    s.environment.intensity = 0.15f;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 330.0f, 200.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {4000.0f, 3000.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    Object& column = volume(s, VolumePreset::Smoke, {-330.0f, -30.0f, 0.0f}, {420.0f, 760.0f, 420.0f});
    column.volume.density = 65.0f;
    Object& ember = volume(s, VolumePreset::Smoke, {390.0f, 150.0f, -60.0f}, {420.0f, 360.0f, 420.0f});
    ember.volume.color = {0.25f, 0.22f, 0.2f};
    ember.volume.glow = 60.0f;
    ember.volume.glow_color = {1.0f, 0.3f, 0.05f};
    ember.volume.density = 80.0f;
    for (int i = 0; i < 5; ++i) {
        Object& bar = shape(s, BasicShapeKind::Box, {-620.0f, -260.0f + 130.0f * static_cast<float>(i), 60.0f}, MaterialPreset::Chrome);
        bar.shape.size = {40.0f, 60.0f, 700.0f};
    }
    for (const float z : {-330.0f, 260.0f}) {
        Object& pane = shape(s, BasicShapeKind::Box, {z < 0.0f ? 250.0f : 520.0f, -20.0f, z}, MaterialPreset::Plastic);
        pane.shape.size = {200.0f, 420.0f, 12.0f};
        Material& m = front_material(s, pane);
        m.base_color = {0.2f, 0.55f, 0.95f};
        m.opacity = 0.4f;
        m.alpha_mode = AlphaMode::Blend;
    }
    Object& post = shape(s, BasicShapeKind::Cylinder, {-330.0f, 60.0f, 0.0f}, MaterialPreset::Gold);
    post.shape.size = {90.0f, 540.0f, 90.0f};
    Object& lamp = light(s, LightType::Spot, {-1300.0f, -160.0f, 80.0f}, {-330.0f, 20.0f, 0.0f});
    lamp.light.cone = 60.0f;
    lamp.light.intensity = 6.0f;
    lamp.light.color = {1.0f, 0.8f, 0.5f};
    light(s, LightType::Point, {560.0f, -420.0f, -420.0f}, {}).light.color = {0.5f, 0.7f, 1.0f};
    set_camera(s, {80.0f, -60.0f, -1300.0f}, {0.0f, 0.0f, 0.0f});
    return make("volume_smoke", "煙: 透明な画像のα・箱の列で切れた光の筋の影・発光・流れた後の形・透ける板の手前と奥・煙の中の金の棒", frame_of(s, 1.5, nullptr));
}

// 111. 煙・雲とほかの描き方 (M2-55): 106 (fog_mix) と同じシーンに煙と雲。クリスタル・屈折・映り込み・フェード中の文字の間に挟まる。
// すき間の陰りは煙を暗くしない。霧は煙にも掛かる
TestScene volume_mix() {
    TestScene t = fog_mix();
    t.name = "volume_mix";
    t.about = "煙・雲とほかの描き方: 霧・クリスタルの奥・屈折の写し・半透明・フェード中の文字・すき間の陰り・影だけの床 (高品質)";
    volume(t.scene, VolumePreset::Smoke, {-120.0f, 0.0f, 210.0f}, {500.0f, 520.0f, 300.0f});
    Object& front = volume(t.scene, VolumePreset::Cloud, {420.0f, 130.0f, -260.0f}, {420.0f, 200.0f, 240.0f});
    front.volume.density = 60.0f;
    front.volume.noise_size = 110.0f;
    return t;
}

// 112. 煙・雲とレイトレース・被写界深度 (M2-55): 71 (ray_dof) と同じシーンに雲。最初に見える面の手前に重なる
TestScene volume_rays() {
    TestScene t = ray_dof();
    t.name = "volume_rays";
    t.about = "煙・雲とレイトレース・被写界深度: 71 (ray_dof) に雲。最初に見える面の手前に重なり、奥の雲ほどぼける";
    volume(t.scene, VolumePreset::Cloud, {-260.0f, 60.0f, -150.0f}, {420.0f, 220.0f, 260.0f}).volume.noise_size = 120.0f;
    volume(t.scene, VolumePreset::Smoke, {260.0f, -40.0f, 700.0f}, {600.0f, 700.0f, 400.0f});
    return t;
}

// 113・114. 被写界深度 (M2-55): 手前・ピントの合う所・奥の雲。標準 (深度からぼかす) と、高品質 (レンズの位置をずらす)
TestScene volume_dof(bool lens) {
    Scene s = make_default_stage(base_settings());
    s.environment.preset = text3d::EnvPreset::Sky;
    s.environment.background.show = true;
    for (int i = 0; i < 3; ++i) {
        const float t = static_cast<float>(i);
        Object& o = volume(s, VolumePreset::Cloud, {-520.0f + 480.0f * t, 90.0f - 60.0f * t, -650.0f + 750.0f * t}, {380.0f + 200.0f * t, 240.0f + 120.0f * t, 260.0f});
        o.volume.noise_size = 120.0f + 60.0f * t;
        Object& box = shape(s, BasicShapeKind::Box, {-330.0f + 480.0f * t, 60.0f - 60.0f * t, -650.0f + 750.0f * t}, MaterialPreset::RedMetal);
        box.shape.size = {110.0f, 260.0f + 100.0f * t, 110.0f};
        box.transform.rotation = {0.0f, 30.0f, 10.0f};
    }
    light(s, LightType::Directional, {-500.0f, -800.0f, -600.0f}, {0.0f, 0.0f, 0.0f});
    set_camera(s, {0.0f, -80.0f, -1500.0f}, {0.0f, 0.0f, 100.0f});  // ピントは真ん中の雲
    CameraProps& cam = render_camera(s);
    cam.dof = true;
    cam.f_stop = 1.0f;
    cam.focus_range = 200.0f;
    cam.blur_max = 40.0f;
    cam.blur_near = 40.0f;
    TestScene t = make(lens ? "volume_dof_lens" : "volume_dof", lens ? "雲と被写界深度の高品質: volume_dof と同じ物を、レンズの位置をずらして描く"
                                                                     : "雲と被写界深度の標準: 手前と奥の雲がぼけ、真ん中の雲ははっきり見える", frame_of(s, 0.0, nullptr));
    if (lens) {
        t.quality.dof = DofQuality::High;
        t.quality.dof_views = 19;
    }
    return t;
}

Object& motes(Scene& s, MotesPreset preset, Vec3 position, Vec3 size) {
    add_motes(s, preset);
    Object& o = s.objects.back();
    o.transform.position = position;
    o.motes.size = size;
    return o;
}

// 115. 日差しの中のほこり (M2-56): 108 (fog_sun) と同じ部屋に、薄い霧とほこり。光の筋の中のほこりだけが明るい。環境の背景は無く、
// ほこりは透明な画像のαになる
TestScene motes_dust() {
    TestScene t = fog_sun();
    t.name = "motes_dust";
    t.about = "日差しの中のほこり: 窓を通った光に当たる粒だけが明るく、板と球の影に入った粒は暗い。粒は透明な画像のαになる";
    t.scene.fog.density = 12.0f;
    Object& dust = motes(t.scene, MotesPreset::Dust, {-160.0f, 0.0f, 100.0f}, {1000.0f, 1000.0f, 1600.0f});
    dust.motes.count = 6000.0f;
    dust.motes.mote_size = 5.0f;
    return t;
}

// 116. 雪 (M2-56): 流れた後の並び・透ける板の手前と奥・雲の手前と奥・床に近い粒は切れずに消える・縁のなめらかさ (MSAA)・範囲の形 (円柱)
TestScene motes_snow() {
    Scene s = make_default_stage(base_settings());
    s.environment.preset = text3d::EnvPreset::Sky;
    s.environment.background.show = true;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 300.0f, 400.0f}, MaterialPreset::Plastic);
    floor.shape.size = {5000.0f, 4000.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).base_color = {0.1f, 0.14f, 0.2f};
    Object& ball = shape(s, BasicShapeKind::Sphere, {-420.0f, 130.0f, 100.0f}, MaterialPreset::RedMetal);
    ball.shape.size = {340.0f, 340.0f, 340.0f};
    for (const float z : {-350.0f, 350.0f}) {
        Object& pane = shape(s, BasicShapeKind::Box, {z < 0.0f ? 60.0f : 420.0f, 40.0f, z}, MaterialPreset::Plastic);
        pane.shape.size = {260.0f, 460.0f, 12.0f};
        Material& m = front_material(s, pane);
        m.base_color = {0.9f, 0.45f, 0.1f};
        m.opacity = 0.6f;
        m.alpha_mode = AlphaMode::Blend;
    }
    volume(s, VolumePreset::Cloud, {-60.0f, -230.0f, 250.0f}, {900.0f, 240.0f, 300.0f});
    Object& snow = motes(s, MotesPreset::Snow, {0.0f, -60.0f, 100.0f}, {2400.0f, 1100.0f, 2000.0f});
    snow.motes.shape = text3d::VolumeShape::Cylinder;
    snow.motes.mote_size = 12.0f;
    light(s, LightType::Directional, {-600.0f, -900.0f, -350.0f}, {0.0f, 0.0f, 0.0f});
    set_camera(s, {0.0f, -40.0f, -1300.0f}, {0.0f, 0.0f, 0.0f});
    TestScene t = make("motes_snow", "雪: 流れた後の並び・透ける板と雲の手前と奥・床に近い粒は切れずに消える・範囲は円柱", frame_of(s, 1.5, nullptr));
    t.quality.ssaa = 1;
    return t;
}

// 117. 浮遊物とほかの描き方 (M2-56): 111 (volume_mix) と同じシーンに光の粒。クリスタル・屈折・映り込み・フェード中の文字・煙・雲の間に挟まる
TestScene motes_mix() {
    TestScene t = volume_mix();
    t.name = "motes_mix";
    t.about = "浮遊物とほかの描き方: 霧・煙・雲・クリスタルの奥・屈折の写し・半透明・フェード中の文字の間の光の粒 (ブルーム)";
    Object& dots = motes(t.scene, MotesPreset::Glow, {0.0f, 0.0f, 0.0f}, {1700.0f, 800.0f, 1200.0f});
    dots.motes.count = 500.0f;
    t.scene.effects.bloom.intensity = 0.6f;
    return t;
}

// 118. 浮遊物とレイトレース・被写界深度 (M2-56): 71 (ray_dof) と同じシーンに光の粒。レンズの位置を変えた何十回で、奥の粒ほどぼける
TestScene motes_rays() {
    TestScene t = ray_dof();
    t.name = "motes_rays";
    t.about = "浮遊物とレイトレース・被写界深度: 71 (ray_dof) に光の粒。最初に見える面の手前に重なり、ピントから離れた粒ほどぼける";
    Object& dots = motes(t.scene, MotesPreset::Glow, {0.0f, 0.0f, 100.0f}, {1500.0f, 800.0f, 1800.0f});
    dots.motes.count = 200.0f;
    return t;
}

// 119・120. 玉ぼけ (M2-56): ピントから離れた光の粒が、絞りの形 (六角形) に広がる。標準 (粒を広げて薄くする) と、高品質 (レンズの位置をずらす)。
// 奥の粒は手前の物に隠れる
TestScene motes_dof(bool lens) {
    Scene s = make_default_stage(base_settings());
    s.environment.intensity = 0.3f;
    for (int i = 0; i < 3; ++i) {
        const float t = static_cast<float>(i);
        Object& box = shape(s, BasicShapeKind::Box, {-420.0f + 420.0f * t, 60.0f - 60.0f * t, -500.0f + 500.0f * t}, MaterialPreset::Chrome);
        box.shape.size = {130.0f, 260.0f + 100.0f * t, 130.0f};
        box.transform.rotation = {0.0f, 30.0f, 10.0f};
    }
    Object& dots = motes(s, MotesPreset::Glow, {0.0f, 0.0f, 500.0f}, {2600.0f, 1400.0f, 3200.0f});
    dots.motes.count = 400.0f;
    dots.motes.glow = 1500.0f;
    dots.motes.soft = 40.0f;
    light(s, LightType::Directional, {-500.0f, -800.0f, -600.0f}, {0.0f, 0.0f, 0.0f});
    set_camera(s, {0.0f, -80.0f, -1500.0f}, {0.0f, 0.0f, 0.0f});
    CameraProps& cam = render_camera(s);
    cam.dof = true;
    cam.f_stop = 1.0f;
    cam.focus_range = 200.0f;
    cam.blur_max = 40.0f;
    cam.blur_near = 40.0f;
    cam.aperture_shape = ApertureShape::Polygon;
    cam.blades = 6;
    cam.blade_rotation = 15.0f;
    TestScene t = make(lens ? "motes_dof_lens" : "motes_dof", lens ? "玉ぼけの高品質: motes_dof と同じ物を、レンズの位置をずらして描く"
                                                                   : "玉ぼけ: ピントから離れた光の粒が六角形に広がる。奥の粒は手前の物に隠れる", frame_of(s, 0.0, nullptr));
    if (lens) {
        t.quality.dof = DofQuality::High;
        t.quality.dof_views = 37;
    }
    return t;
}

// 121〜125. 重さの計測の場面 (M2-59。docs/performance.md): 前の計測と比べられるよう、場面の中身が変わっていないこと
TestScene perf_scene(PerfScene id, const char* name) {
    const Scene base = load_perf_scene(id);
    TestScene t = make(name, std::string("計測の場面「") + perf_scene_label(id) + "」: 前の計測と比べられるよう、中身が変わっていない",
                       perf_scene_frame(id, base, 20));
    t.quality = t.scene.render.final;
    return t;
}

// 126〜128 の出力の枠: 絵の真ん中に 16:9
constexpr PixelRect kViewFrame{64, 36, 352, 198};

// 126. 出力の枠の外まで描く (M2-66): エディタの視点の描き方。枠の線をまたぐ物・枠の外だけにある物が続いて見え、
//      ブルーム・グリント・被写界深度・すき間の陰り・霧は枠の大きさで決まる (枠の外の光は、枠の中へにじまない)
TestScene view_frame() {
    TestScene t = camera_fx();
    t.name = "view_frame";
    t.about = "出力の枠の外まで描く: 枠 (352×198) をまたぐ物・外だけにある光る球。ブルーム・グリント・被写界深度・すき間の陰り・霧は枠の大きさで決まる";
    t.quality.ssaa = 1;
    t.frame = kViewFrame;
    Scene& s = t.scene;
    const auto lamp = [&s](Vec3 position) {
        Object& o = shape(s, BasicShapeKind::Sphere, position, MaterialPreset::WhitePlastic);
        o.shape.size = {90.0f, 90.0f, 90.0f};
        front_material(s, o).emission = {6.0f, 4.0f, 1.5f};
    };
    lamp({-850.0f, -60.0f, 0.0f});  // 枠の外だけ
    lamp({700.0f, -160.0f, 0.0f});  // 枠の線の上
    s.environment.intensity = 0.3f;
    s.effects.bloom.intensity = 0.6f;
    s.effects.glint.intensity = 0.6f;
    s.fog.enabled = true;
    s.fog.density = 12.0f;
    s.fog.range = 4000.0f;
    return t;
}

// 127. プレビューの背景 (M2-66): グラデーション (上が明るく、下が暗い) の上に、透ける物とグリッド。
//      グリッドは、背景が明るい所では暗い線、暗い所では明るい線になる。物の奥の線は隠れたまま
TestScene view_backdrop() {
    TestScene t = view_grid();
    t.name = "view_backdrop";
    t.about = "プレビューの背景「グラデーション」: 枠の上の端〜下の端で色が変わる。ガラスは透けて重なり、グリッドの線は明るい所で暗く、暗い所で明るい";
    t.frame = kViewFrame;
    Object& pane = shape(t.scene, BasicShapeKind::Box, {0.0f, -160.0f, -200.0f}, MaterialPreset::Glass);
    pane.shape.size = {160.0f, 240.0f, 30.0f};
    PreviewBackground b;
    b.kind = PreviewBackgroundKind::Gradient;
    b.gradient_top = 0xF4F6FA;
    b.gradient_bottom = 0x101318;
    t.background = b;
    return t;
}

// 128. プレビューの背景「画像」(M2-66): 枠の中に、縦横比を保って全部が入る大きさで敷く。余る所と枠の外は灰色
TestScene view_backdrop_image(const std::string& assets_dir) {
    TestScene t = view_backdrop();
    t.name = "view_backdrop_image";
    t.about = "プレビューの背景「画像」: 枠の中に収める大きさで敷き、余る所と枠の外は灰色。ガラスは透けて重なる";
    t.view_grid = false;
    t.background->kind = PreviewBackgroundKind::Image;
    t.background->image = assets_dir + "/tex_color.png";
    t.background->fit = ImageFit::Contain;
    return t;
}

// 129. 効果のスイッチ (M2-67): 2 と同じ文字で、ブルーム・グリント・すき間の陰りを「オフ」にする。強さが残っていても描かない
TestScene effects_off() {
    TestScene t = text_effects();
    t.name = "effects_off";
    t.about = "効果をオフ: 強さが残っていても、ブルーム・グリント・すき間の陰りが出ない (文字の質感の効果は残る)";
    Effects& e = t.scene.effects;
    e.ao.strength = 1.0f;
    e.ao.radius = 60.0f;
    e.bloom.enabled = e.glint.enabled = e.ao.enabled = false;
    return t;
}

// ソロ表示 (M2-73) の 2 つの場面で使うシーン
struct SoloStage {
    Scene scene;
    std::string floor, spikes, box, ball, ring, spot;  // ソロにする物
};
SoloStage solo_stage() {
    SoloStage t;
    Scene& s = t.scene;
    s = make_default_stage(base_settings());
    Object& floor = shape(s, BasicShapeKind::Box, {0.0f, 210.0f, 60.0f}, MaterialPreset::WhitePlastic);
    floor.shape.size = {1600.0f, 20.0f, 900.0f};
    front_material(s, floor).base_color = {0.28f, 0.28f, 0.28f};
    t.floor = floor.id;
    // 球の表面にとげを散らす (とげだけのソロでも、球の表面に置く)
    Object& hill = shape(s, BasicShapeKind::Sphere, {-500.0f, 70.0f, 40.0f}, MaterialPreset::RedMetal);
    hill.shape.size = {240.0f, 240.0f, 240.0f};
    const std::string on = hill.id;
    Object& spikes = shape(s, BasicShapeKind::Cone, {}, MaterialPreset::Gold);
    spikes.shape.size = {24.0f, 70.0f, 24.0f};
    scatter_on(spikes, on, 90.0f).facing = SurfaceFacing::All;
    t.spikes = spikes.id;
    // 箱から球をくり抜く (箱だけを選んでも、穴のあいた箱が出る)
    const std::string group = add_boolean_group(s);
    object(s, group).transform.position = {-120.0f, 80.0f, 0.0f};
    object(s, group).transform.rotation = {0.0f, 30.0f, 0.0f};
    Object& box = shape(s, BasicShapeKind::Box, {}, MaterialPreset::BlueMetal);
    box.shape.size = {230.0f, 230.0f, 230.0f};
    box.parent = group;
    t.box = box.id;
    Object& bite = shape(s, BasicShapeKind::Sphere, {-60.0f, -70.0f, -90.0f}, MaterialPreset::Gold);
    bite.shape.size = {240.0f, 240.0f, 240.0f};
    bite.parent = group;
    bite.boolean_op = BooleanOp::Subtract;
    // 円錐 (親) の先に浮かぶ輪 (子)
    Object& cone = shape(s, BasicShapeKind::Cone, {150.0f, 40.0f, 260.0f}, MaterialPreset::GreenMetal);
    cone.shape.size = {200.0f, 320.0f, 200.0f};
    cone.transform.rotation = {0.0f, 0.0f, 12.0f};
    const std::string parent = cone.id;
    Object& ring = shape(s, BasicShapeKind::Torus, {0.0f, -190.0f, 0.0f}, MaterialPreset::PinkGold);
    ring.shape.size = {200.0f, 200.0f, 50.0f};
    ring.transform.rotation = {60.0f, 0.0f, 0.0f};
    ring.parent = parent;
    t.ring = ring.id;
    // 鏡の球と、そのとなりの赤い柱 (床の影と球の映り込みにも出ないか)
    Object& ball = shape(s, BasicShapeKind::Sphere, {330.0f, 90.0f, -60.0f}, MaterialPreset::Chrome);
    ball.shape.size = {220.0f, 220.0f, 220.0f};
    t.ball = ball.id;
    Object& post = shape(s, BasicShapeKind::Box, {580.0f, 20.0f, 0.0f}, MaterialPreset::RedMetal);
    post.shape.size = {130.0f, 360.0f, 130.0f};
    Object& smoke = object(s, add_volume(s, VolumePreset::Smoke));
    smoke.transform.position = {150.0f, -60.0f, 60.0f};
    smoke.volume.size = {420.0f, 420.0f, 300.0f};
    object(s, add_motes(s, MotesPreset::Dust));
    light(s, LightType::Directional, {-400.0f, -700.0f, -500.0f}, {0.0f, 0.0f, 0.0f}).light.intensity = 1.6f;
    Object& warm = light(s, LightType::Point, {500.0f, -260.0f, -260.0f}, {});
    warm.light.color = {1.0f, 0.6f, 0.3f};
    warm.light.radius = 260.0f;
    Object& spot = light(s, LightType::Spot, {-200.0f, -620.0f, -420.0f}, {-60.0f, 60.0f, 0.0f});
    spot.light.color = {0.45f, 0.65f, 1.0f};
    spot.light.intensity = 3.0f;
    spot.light.cone = 50.0f;
    spot.light.feather = 30.0f;
    t.spot = spot.id;
    remove_unused_materials(s);
    set_camera(s, {60.0f, -330.0f, -1250.0f}, {20.0f, 40.0f, 0.0f});
    return t;
}
// エディタの視点と同じく、描く写しにだけ印を付ける
TestScene solo_scene(std::string name, std::string about, const Scene& scene, const std::vector<std::string>& picked) {
    const std::optional<Solo> solo = start_solo(scene, picked);
    if (!solo) throw std::runtime_error("見た目のテスト: ソロにできない: " + name);
    Scene shown = frame_of(scene, 0.0, nullptr);
    apply_solo(*solo, shown);
    TestScene t = make(std::move(name), std::move(about), std::move(shown));
    t.quality.ssaa = 2;
    return t;
}

// 130. 形のソロ (M2-73): 床・とげ・くり抜きの箱・輪・鏡の球だけ。とげの付く球、輪の親の円錐、赤い柱、煙、ほこりは、影・映り込み・すき間の陰りにも出ない
TestScene solo_objects() {
    SoloStage stage = solo_stage();
    stage.scene.effects.ao.enabled = true;
    stage.scene.effects.ao.strength = 1.0f;
    stage.scene.effects.ao.radius = 80.0f;
    TestScene t = solo_scene("solo_objects", "形のソロ: 床・とげ・穴のあいた箱・輪・鏡の球だけが、元の場所に出る。隠れた球・円錐・赤い柱・煙・ほこりは、影・映り込み・すき間の陰りにも出ない",
                             stage.scene, {stage.floor, stage.spikes, stage.box, stage.ring, stage.ball});
    t.quality.reflection = ReflectionQuality::High;
    return t;
}

// 131. ライトだけのソロ (M2-73): 形は全部残し、青いスポットだけで照らす。ほかのライトと大気の太陽は消え、空の映り込みと明るさは残る
TestScene solo_light() {
    SoloStage stage = solo_stage();
    stage.scene.environment.preset = text3d::EnvPreset::Atmosphere;
    stage.scene.environment.atmosphere.sky.sun_elevation = 35.0f;
    stage.scene.environment.background.show = true;
    stage.scene.environment.intensity = 0.4f;
    return solo_scene("solo_light", "ライトのソロ: 形は全部残り、青いスポットだけで照らす。ディレクショナル・ポイント・大気の太陽は消え、空は残る", stage.scene, {stage.spot});
}

// 132. 先読みの絵 (M2-76): 127 と同じ場面を、残して戻した絵で。直接描いた絵と 1 画素も違わない (透ける所の α も)。グリッドも同じ所で隠れる
TestScene play_cache_view() {
    TestScene t = view_backdrop();
    t.name = "play_cache_view";
    t.about = "先読み: 残して戻した絵が、直接描いた絵と同じ画素。ガラスは背景が透け、物の奥のグリッドは隠れる";
    t.kept = true;
    return t;
}

// 133. 先読みの絵とほかの機能 (M2-76): 散布・くり抜き・グループ・煙・ほこり・霧・ブルーム・すき間の陰りの上に、床のグリッド。MSAA なし
TestScene play_cache_mix() {
    SoloStage stage = solo_stage();
    Scene& s = stage.scene;
    s.fog.enabled = true;
    s.fog.density = 12.0f;
    s.effects.bloom.intensity = 0.6f;
    s.effects.ao.enabled = true;
    s.effects.ao.strength = 1.0f;
    s.effects.ao.radius = 80.0f;
    TestScene t = make("play_cache_mix", "先読み: 散布・くり抜き・煙・ほこり・霧・ブルームの絵も、残して戻して同じ画素。グリッドは床の箱より奥が隠れる", frame_of(s, 0.0, nullptr));
    t.quality.msaa = 1;
    t.view_grid = true;
    t.kept = true;
    return t;
}

// 134. 先読みの「縦横を半分にする」(M2-78): 127 と同じ場面を半分の大きさで描き、残して、広げて出す。ぼやけるだけで、ずれない
TestScene play_cache_half() {
    TestScene t = view_backdrop();
    t.name = "play_cache_half";
    t.about = "先読み: 縦横半分に描いた絵を、広げて出す。直接描いた絵 (play_cache_view) より少しぼやけるだけで、場所はずれない。物の奥のグリッドは隠れる";
    t.kept = t.kept_half = true;
    return t;
}

// ---- 文字ごとの質感の効果 (M2-79。docs/m3-text.md) ----

// 3Dテキストを、自分の見た目 (質感・縁取り・効果) でもう 1 つ足す。今のシーンデータには 1 つしか入らないので、描く瞬間のシーンに直接入れる
Object& extra_text(Scene& shown, const std::string& id, const TextLook& look) {
    const auto own = [&](std::string& material) {
        if (material.starts_with(kTextMaterialPrefix)) material = id + "_" + material.substr(std::string_view(kTextMaterialPrefix).size());
    };
    Object o = make_text_object(look);
    o.id = o.name = id;
    for (std::string* m : {&o.materials.front, &o.materials.bevel, &o.materials.side, &o.materials.back}) own(*m);
    for (Border& b : o.borders) own(b.material);
    for (Material& m : make_text_materials(look)) {
        own(m.id);
        shown.materials.push_back(std::move(m));
    }
    shown.objects.push_back(std::move(o));
    return shown.objects.back();
}

// 効果のまったく違う 3 つの見た目
std::array<TextLook, 3> three_looks() {
    std::array<TextLook, 3> looks;
    // 1: 金に、上から下への 3 色のグラデーションとシャイン
    TextLook& a = looks[0] = text_look("AB");
    a.gradient.enabled = true;
    a.shine.strength = 1.6f;
    a.shine.position = 0.42f;
    a.shine.width = 70.0f;
    a.border_count = 1;
    a.borders[0].width = 12.0f;
    a.borders[0].material = MaterialPreset::BlackPlastic;
    // 2: 銀に、縁取りまで続く青い水玉の模様。太い縁取りの側面を 3 本の溝で底まで切り、底は赤。
    // 底を少し下げて本物の段にする (段の無い溝は、光線の先では省く)
    TextLook& b = looks[1] = text_look("CD");
    b.face_material = b.side_material = MaterialPreset::Silver;
    b.pattern_count = 1;
    b.patterns[0].type = text3d::PatternType::Dot;
    b.patterns[0].target = text3d::PatternTarget::Everything;
    b.patterns[0].scale = 24.0f;
    b.patterns[0].strength = 0.9f;
    b.patterns[0].color = {0.02f, 0.05f, 0.45f};
    b.border_count = 1;
    b.borders[0].width = 16.0f;
    b.borders[0].bevel = 0.0f;
    b.borders[0].material = MaterialPreset::WhitePlastic;
    b.borders[0].splits = 3;
    b.borders[0].split_width = 16.0f;
    b.borders[0].split_depth = 100.0f;
    b.borders[0].split_height = -5.0f;
    b.borders[0].split_material = static_cast<int>(MaterialPreset::WhitePlastic);
    b.borders[0].split_color = {0.9f, 0.04f, 0.03f};
    // 3: 文字ごとの横向きのグラデーション (緑)・文字の発光・縁取りのグラデーションの発光 (水色 → 桃色)・縁取りの浅い溝
    TextLook& c = looks[2] = text_look("EF");
    c.face_material = MaterialPreset::WhitePlastic;
    c.gradient.enabled = true;
    c.gradient.count = 2;
    c.gradient.stops[0] = {{0.02f, 0.35f, 0.08f}, 0.0f};
    c.gradient.stops[1] = {{0.55f, 1.0f, 0.2f}, 1.0f};
    c.gradient.angle = 90.0f;
    c.gradient.range = text3d::GradientRange::PerGlyph;
    c.gradient.target = text3d::GradientTarget::TextWithSide;
    c.glow.strength = 0.35f;
    c.glow.mode = text3d::TextGlowColor::Surface;
    c.border_count = 1;
    c.borders[0].width = 16.0f;
    c.borders[0].material = MaterialPreset::WhitePlastic;
    c.borders[0].color = {0.05f, 0.75f, 0.95f};
    c.borders[0].gradient = true;
    c.borders[0].gradient_color = {1.0f, 0.12f, 0.5f};
    c.borders[0].glow = 0.6f;
    c.borders[0].splits = 2;
    c.borders[0].split_width = 14.0f;
    c.borders[0].split_depth = 60.0f;
    for (TextLook& look : looks) look.text.size = 300.0f;
    return looks;
}

// 135. 効果の違う 3 つの文字を並べる。真ん中の下に、効果の無い金の文字も置く: どの文字にも、ほかの文字の効果は出ない
TestScene texts_effects() {
    Scene s = make_default_stage(base_settings());
    s.effects.bloom.intensity = 0.3f;
    set_camera(s, {0.0f, -60.0f, -1300.0f}, {0.0f, 0.0f, 0.0f});
    light(s, LightType::Directional, {-300.0f, -700.0f, -600.0f}, {0.0f, 0.0f, 0.0f});
    Scene shown = frame_of(s, 0.0, nullptr);
    const std::array<TextLook, 3> looks = three_looks();
    for (int i = 0; i < 3; ++i) {
        Object& o = extra_text(shown, "text" + std::to_string(i + 1), looks[static_cast<std::size_t>(i)]);
        o.transform.position = {-530.0f + 530.0f * static_cast<float>(i), -110.0f, 0.0f};
        o.transform.rotation = {-14.0f, 26.0f, 0.0f};
    }
    TextLook plain = text_look("PLAIN");
    plain.text.size = 170.0f;
    plain.text.depth = 50.0f;
    extra_text(shown, "text4", plain).transform.position = {0.0f, 230.0f, 0.0f};
    TestScene t = make("texts_effects", "文字ごとの効果: 左 = 3 色のグラデーションとシャイン・中 = 水玉と底の赤い溝・右 = 文字ごとの緑のグラデーションと光る縁取り・下 = 効果なし。混ざらない", std::move(shown));
    t.text_effects = 3;
    return t;
}

// 136・137 の場面: 3 つの文字が、奥の鏡の壁 (裏と側面) とつやのある床に映る
Scene texts_and_mirror() {
    Scene s = make_default_stage(base_settings());
    Object& mirror = shape(s, BasicShapeKind::Plane, {0.0f, -80.0f, 420.0f}, MaterialPreset::Chrome);
    mirror.shape.size = {2000.0f, 760.0f, 0.0f};
    front_material(s, mirror).roughness = 0.02f;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 180.0f, 0.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {3000.0f, 1800.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).roughness = 0.08f;
    light(s, LightType::Directional, {-300.0f, -700.0f, -600.0f}, {0.0f, 0.0f, 0.0f});
    remove_unused_materials(s);
    set_camera(s, {-200.0f, -330.0f, -1250.0f}, {0.0f, 10.0f, 60.0f});
    Scene shown = frame_of(s, 0.0, nullptr);
    const std::array<TextLook, 3> looks = three_looks();
    for (int i = 0; i < 3; ++i) {
        Object& o = extra_text(shown, "text" + std::to_string(i + 1), looks[static_cast<std::size_t>(i)]);
        o.transform.position = {-500.0f + 500.0f * static_cast<float>(i), 20.0f, 60.0f};
        o.transform.rotation = {0.0f, 150.0f, 0.0f};  // 表の面を鏡へ向ける
    }
    return shown;
}

// 136. 映り込み: 鏡の中の文字も、それぞれ自分のグラデーション・溝の底・発光・シャインで映る
TestScene texts_reflect() {
    TestScene t = make("texts_reflect", "文字ごとの効果の映り込み: 鏡と床に映った 3 つの文字も、それぞれ自分のグラデーション・溝の底の色・発光・シャイン。混ざらない (写しに無い所の模様と浅い溝は、前から省く)", texts_and_mirror());
    t.quality.reflection = ReflectionQuality::Standard;
    t.text_effects = 3;
    return t;
}

// 137. レイトレーシングでも同じ
TestScene texts_rays() {
    TestScene t = ray_traced(make("texts_rays", "文字ごとの効果のレイトレーシング: 136 と同じ場面。見えている面も、鏡と床の中も、それぞれ自分の効果", texts_and_mirror()));
    t.text_effects = 3;
    return t;
}

// 138. 混ぜた場面: 被写界深度の高品質・クリスタルの球と文字・フェード中の文字・影・集光模様・映り込み・霧。
// 右の 2 つの小さな文字は中身が同じなので、効果の組は 1 つにまとまる
TestScene texts_mix() {
    Scene s = make_default_stage(base_settings());
    s.environment.background.show = true;
    s.environment.background.blur = 0.6f;
    s.fog.enabled = true;
    s.fog.density = 4.0f;
    CameraProps& cam = blur_camera(s, 10.0f);
    cam.focus_range = 200.0f;
    cam.focus_falloff = 500.0f;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 180.0f, 100.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {3400.0f, 2200.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).base_color = {0.2f, 0.2f, 0.22f};
    front_material(s, floor).roughness = 0.12f;
    Object& ball = shape(s, BasicShapeKind::Sphere, {-80.0f, 60.0f, -330.0f}, MaterialPreset::Crystal);
    ball.shape.size = {230.0f, 230.0f, 230.0f};
    front_material(s, ball).thickness = 230.0f;
    front_material(s, ball).roughness = 0.0f;
    Object& sun = light(s, LightType::Directional, {500.0f, -800.0f, 200.0f}, {0.0f, 0.0f, 0.0f});
    sun.light.caustics = 100.0f;
    remove_unused_materials(s);
    set_camera(s, {60.0f, -300.0f, -1250.0f}, {0.0f, 20.0f, 0.0f});
    // 後半の文字を薄くするのは、足した文字の全部にかける
    TextAnimator fade = make_text_animator(TextAnimKind::Range, "textanim1");
    fade.range_start = 50.0f;
    fade.range_end = 100.0f;
    fade.position = fade.rotation = {0.0f, 0.0f, 0.0f};
    fade.scale = 100.0f;
    fade.range_shape = text3d::RangeShape::Square;
    fade.opacity = 45.0f;
    for (const char* id : {"text1", "text2", "text3", "twin1", "twin2"}) animate_text(s, id, fade);
    Scene shown = frame_of(s, 0.0, nullptr);
    std::array<TextLook, 3> looks = three_looks();
    // 真ん中は、縁取りの溝の底だけがクリスタルの文字
    looks[1].borders[0].split_material = static_cast<int>(MaterialPreset::Crystal);
    looks[1].borders[0].split_color = {1.0f, 0.5f, 0.4f};
    const Vec3 at[3] = {{-430.0f, 20.0f, 180.0f}, {60.0f, 20.0f, 120.0f}, {430.0f, 20.0f, 330.0f}};
    const float turn[3] = {18.0f, -30.0f, -24.0f};
    for (std::size_t i = 0; i < 3; ++i) {
        Object& o = extra_text(shown, "text" + std::to_string(i + 1), looks[i]);
        o.transform.position = at[i];
        o.transform.rotation = {0.0f, turn[i], 0.0f};
    }
    TextLook twin = text_look("ii");
    twin.text.size = 170.0f;
    twin.text.depth = 40.0f;
    twin.gradient.enabled = true;
    twin.gradient.angle = 90.0f;
    for (int i = 0; i < 2; ++i) {
        extra_text(shown, "twin" + std::to_string(i + 1), twin).transform.position = {380.0f + 150.0f * static_cast<float>(i), 110.0f, -160.0f};
    }
    apply_text_animators(s, 0.0, shown);
    TestScene t = make("texts_mix", "文字ごとの効果の混ぜた場面: 被写界深度の高品質・クリスタルの球越し・フェード中の半透明・溝の底だけクリスタル・影・集光模様・床の映り込み・霧。同じ文字 2 つは効果の組が 1 つ", std::move(shown));
    t.quality.dof_views = 19;
    t.quality.crystal = CrystalQuality::Standard;
    t.quality.reflection = ReflectionQuality::Standard;
    t.text_effects = 4;
    return t;
}

// ---- シーンの文字 (M2-80。docs/m3-text.md の「PR 2」) ----

// シーンデータに書いて読み直す (保存・プロジェクトを開くのと同じ)。落ちる値や警告があれば止める
Scene saved(const Scene& s) {
    Scene back;
    const LoadResult r = parse_scene(write_scene_compact(s), back);
    if (!r.ok || !r.warnings.empty()) throw std::runtime_error("見た目のテスト: 保存したシーンを読めない: " + (r.warnings.empty() ? r.error : r.warnings.front()));
    return back;
}

// シーンの文字を足す。値はダイアログの項目と同じもの
Object& scene_text(Scene& s, const std::string& id, const TextLook& look) {
    Object o;
    o.id = o.name = id;
    o.type = ObjectType::Text;
    set_text_look(o, look);
    s.objects.push_back(std::move(o));
    return s.objects.back();
}

// 139. 135 (texts_effects) と同じ 4 つの文字を、シーンデータの文字として保存して読み直す。絵は 135 と同じ
TestScene texts_saved() {
    Scene s = make_default_stage(base_settings());
    s.effects.bloom.intensity = 0.3f;
    set_camera(s, {0.0f, -60.0f, -1300.0f}, {0.0f, 0.0f, 0.0f});
    light(s, LightType::Directional, {-300.0f, -700.0f, -600.0f}, {0.0f, 0.0f, 0.0f});
    const std::array<TextLook, 3> looks = three_looks();
    for (int i = 0; i < 3; ++i) {
        Object& o = scene_text(s, "text" + std::to_string(i + 1), looks[static_cast<std::size_t>(i)]);
        o.transform.position = {-530.0f + 530.0f * static_cast<float>(i), -110.0f, 0.0f};
        o.transform.rotation = {-14.0f, 26.0f, 0.0f};
    }
    TextLook plain = text_look("PLAIN");
    plain.text.size = 170.0f;
    plain.text.depth = 50.0f;
    scene_text(s, "text4", plain).transform.position = {0.0f, 230.0f, 0.0f};
    TestScene t = make("texts_saved", "シーンの文字: 効果の違う 4 つの文字を保存して読み直す。texts_effects と同じ絵", frame_of(saved(s), 0.0, nullptr));
    t.same = texts_effects().scene;
    t.text_effects = 3;
    return t;
}

// 140. 全部の値を使った 1 つの文字を、ダイアログの文字と、保存したシーンの文字で描く。シャインと文字アニメは動いている途中 (出す範囲の 0.9 秒目)
TestScene texts_dialog_same() {
    Scene base = make_default_stage(base_settings());
    set_camera(base, {-160.0f, -200.0f, -1200.0f}, {0.0f, -10.0f, 0.0f});
    light(base, LightType::Directional, {-300.0f, -700.0f, -600.0f}, {0.0f, 0.0f, 0.0f});
    Material blue = make_preset_material("m_blue", MaterialPreset::ColorMetal, 1.0f, {0.05f, 0.2f, 0.9f}, {});
    blue.name = "青";
    base.materials.push_back(blue);
    TextLook look = text_look("ABC\n<s150>12<p0,-40>34");
    look.text.size = 280.0f;
    look.text.letter_spacing = 12.0f;
    look.text.line_spacing = 20.0f;
    look.text.align = text3d::Align::Right;
    look.face_material = MaterialPreset::ColorMetal;
    look.side_material = MaterialPreset::Copper;
    look.roughness_scale = 1.4f;
    look.color = {0.9f, 0.5f, 0.6f};
    look.bevel.profile = text3d::BevelProfile::Step;
    look.gradient.enabled = true;
    look.gradient.blend = text3d::GradientBlend::Multiply;
    look.gradient.angle = 40.0f;
    look.glow.strength = 0.2f;
    look.shine.strength = 1.5f;
    look.shine.duration = 1.6f;
    look.shine.delay = 0.1f;
    look.shine.target = text3d::ShineTarget::AllFrontBevel;
    look.pattern_count = 2;
    look.patterns[0].type = text3d::PatternType::Stripe;
    look.patterns[0].scale = 14.0f;
    look.patterns[1].type = text3d::PatternType::Hex;
    look.patterns[1].target = text3d::PatternTarget::Border2;
    look.patterns[1].scale = 18.0f;
    look.border_join = text3d::BorderJoin::Miter;
    look.border_count = 3;
    for (int i = 0; i < 3; ++i) look.borders[static_cast<std::size_t>(i)].width = 10.0f + 4.0f * static_cast<float>(i);
    look.borders[0].material = MaterialPreset::BlackPlastic;
    look.borders[1].material = MaterialPreset::WhitePlastic;
    look.borders[1].gradient = true;
    look.borders[1].gradient_color = {0.1f, 0.8f, 0.3f};
    look.borders[1].gradient_angle = 90.0f;
    look.borders[1].splits = 2;
    look.borders[1].split_width = 12.0f;
    look.borders[1].split_depth = 100.0f;
    look.borders[1].split_height = 4.0f;
    look.borders[1].split_material = static_cast<int>(MaterialPreset::Gold);
    look.borders[2].step_back = 12.0f;
    look.borders[2].thickness = 90.0f;
    look.anim.enabled = true;
    look.anim.duration = 1.8f;
    look.anim.easing = text3d::Easing::EaseInOut;
    look.anim.order = text3d::AnimOrder::CenterOut;
    look.transform.position = {20.0f, -40.0f, 0.0f};
    look.transform.rotation = {-10.0f, 14.0f, 4.0f};
    // 一覧の質感を 3 本目の縁取りに割り当てる。カーニングは 2 文字目から
    const auto common = [](Object& o) {
        reserve_text_borders(o, 3);
        o.borders[2].material = "m_blue";
        o.kerning.text = "ABC\n1234";
        o.kerning.letters.push_back({"k1", 1, 24.0f, -16.0f});
        o.transform.pivot = {30.0f, 0.0f, 0.0f};
    };
    Scene dialog = base;
    add_dialog_text(dialog);
    common(object(dialog, kTextObjectId));
    TextLook now = look;
    resolve_shine_time(now, 0.9);
    resolve_text_anim(now, 0.9, 3.0);
    Scene s = base;
    Object& o = scene_text(s, "text1", look);
    common(o);
    o.time_in = 1.0f;
    o.time_out = 4.0f;
    TestScene t = make("texts_dialog_same", "シーンの文字: 全部の値を使った文字 (制御文字・ベベル・縁取り 3 本・グラデーション・模様・動いているシャインと文字アニメ・割り当てた質感・カーニング) が、同じ値のダイアログの文字と同じ絵",
                       frame_of(saved(s), 1.9, nullptr));
    t.same = frame_of(dialog, 0.0, &now);
    t.text_effects = 1;
    return t;
}

// 141. 混ぜた場面: 文字列のキー・出す範囲から測るシャインと退場・値のキーを、変形・くり抜き・散布・グループ・ほかの文字アニメ・被写界深度・映り込み・霧と一緒に。
// 保存して読み直し、2 秒目を描く
TestScene texts_keys_mix() {
    Scene s = make_default_stage(base_settings());
    s.environment.background.show = true;
    s.environment.background.blur = 0.6f;
    s.fog.enabled = true;
    s.fog.density = 3.0f;
    CameraProps& cam = blur_camera(s, 6.0f);
    cam.focus_range = 300.0f;
    cam.focus_falloff = 600.0f;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 200.0f, 100.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {3400.0f, 2200.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).roughness = 0.12f;
    light(s, LightType::Directional, {-400.0f, -800.0f, -500.0f}, {0.0f, 0.0f, 0.0f});
    remove_unused_materials(s);
    set_camera(s, {80.0f, -260.0f, -1250.0f}, {0.0f, -10.0f, 0.0f});
    const std::array<TextLook, 3> looks = three_looks();
    const auto key = [&s](const std::string& target, double time, std::initializer_list<float> v) {
        if (set_key(s, target, time, std::vector<float>(v), 1e-6) < 0) throw std::runtime_error("見た目のテスト: キーを打てない: " + target);
    };
    const auto say = [&s](const std::string& id, double time, const char* string) {
        if (set_text_string_key(s, id, time, string, 1e-6) < 0) throw std::runtime_error("見た目のテスト: 文字列のキーを打てない: " + id);
    };
    // 左: 「3」→「2」→「15」と変わる文字の 3 つ目。グラデーションの角度と色もキー。ひねって、円柱でくり抜く (縁取りのある文字は閉じた立体でないので、くり抜けない)
    {
        TextLook look = looks[0];
        look.text.string = "3";
        look.border_count = 0;
        Object& o = scene_text(s, "text1", look);
        o.transform.position = {-470.0f, -40.0f, 60.0f};
        o.transform.rotation = {0.0f, 20.0f, 0.0f};
        o.style.shine.duration = 1.0f;
        o.style.shine.delay = 0.25f;
        o.style.shine.interval = 1.0f;
        o.time_in = 0.5f;
        Deformer twist = make_deformer(DeformType::Twist);
        twist.id = next_deformer_id(o.deforms);
        twist.amount = 20.0f;
        o.deforms.push_back(twist);
        const std::string hole = add_boolean_shape(s, "text1", BasicShapeKind::Cylinder, BooleanOp::Subtract, {{-90.0f, -110.0f, -35.0f}, {90.0f, 110.0f, 35.0f}});
        if (hole.empty()) throw std::runtime_error("見た目のテスト: 文字をくり抜けない");
        object(s, hole).shape.size.x = object(s, hole).shape.size.z = 80.0f;
        object(s, hole).transform.position = {165.0f, 25.0f, 0.0f};
        say("text1", 0.0, "3");
        say("text1", 1.0, "2");
        say("text1", 2.0, "15");
        key("text1.look.gradient.angle", 0.0, {0.0f});
        key("text1.look.gradient.angle", 4.0, {180.0f});
        key("text1.look.gradient.stops.0.color", 0.0, {1.0f, 0.6f, 0.05f});
        key("text1.look.gradient.stops.0.color", 4.0, {0.05f, 0.6f, 1.0f});
    }
    // 中: グループの中で退場していく文字 (出す範囲は 2.6 秒まで)。縁取りの太さと溝の底の高さがキー
    {
        Object group;
        group.id = group.name = "group1";
        group.type = ObjectType::Empty;
        group.transform.position = {20.0f, -20.0f, 160.0f};
        group.transform.rotation = {0.0f, -16.0f, 0.0f};
        s.objects.push_back(group);
        TextLook look = looks[1];
        look.text.string = "GOLD";
        look.text.size = 210.0f;
        look.anim.enabled = true;
        look.anim.duration = -1.2f;
        look.anim.unit = text3d::AnimUnit::Characters;
        look.anim.transform.position = {0.0f, -260.0f, 0.0f};
        Object& o = scene_text(s, "text2", look);
        o.parent = "group1";
        o.time_out = 2.6f;
        key("text2.borders.0.width", 0.0, {6.0f});
        key("text2.borders.0.width", 4.0, {26.0f});
        key("text2.borders.0.split_height", 0.0, {-10.0f});
        key("text2.borders.0.split_height", 4.0, {14.0f});
    }
    // 右: 散布した小さな文字。発光の色と縁取りの色がキー
    {
        TextLook look = looks[2];
        look.text.string = "7";
        look.text.size = 150.0f;
        look.text.depth = 40.0f;
        Object& o = scene_text(s, "text3", look);
        o.transform.position = {480.0f, 0.0f, 0.0f};
        scatter(o, ScatterArea::Box, {380.0f, 260.0f, 300.0f}, 7.0f).spacing = 110.0f;
        key("text3.look.glow.strength", 0.0, {0.0f});
        key("text3.look.glow.strength", 4.0, {1.0f});
        key("text3.borders.0.color", 0.0, {0.05f, 0.75f, 0.95f});
        key("text3.borders.0.color", 4.0, {0.95f, 0.75f, 0.05f});
    }
    TextAnimator wave = make_text_animator(TextAnimKind::Wave, "textanim1");
    wave.position = {0.0f, 14.0f, 0.0f};
    wave.rotation = {0.0f, 0.0f, 0.0f};
    animate_texts(s, wave);
    TestScene t = make("texts_keys_mix", "シーンの文字の混ぜた場面: 左 = 文字列のキー (3 → 2 → 15) とグラデーションのキー、ひねりとくり抜き・中 = グループの中で退場する文字と縁取りのキー・右 = 散布した文字。波の文字アニメ・被写界深度・床の映り込み・霧",
                       frame_of(saved(s), 2.0, nullptr));
    t.quality.dof_views = 19;
    t.quality.reflection = ReflectionQuality::Standard;
    t.text_effects = 3;
    return t;
}

// ---- 文字アニメの持ち主 (M2-81。docs/m3-text.md の「PR 3」) ----

// 142. 文字ごとに違う文字アニメ (8 種類を 2 つずつ)。何も掛けていない文字は動かない。保存して読み直す。
// 同じ絵: 文字を 1 つずつ別のシーンで計算して、集めたもの (ほかの文字の文字アニメが混ざれば違う絵になる)
TestScene texts_anims() {
    constexpr double kTime = 1.0;
    Scene s = make_default_stage(base_settings());
    set_camera(s, {0.0f, -60.0f, -1300.0f}, {0.0f, 0.0f, 0.0f});
    light(s, LightType::Directional, {-300.0f, -700.0f, -600.0f}, {0.0f, 0.0f, 0.0f});
    const auto text = [&s](const char* id, const char* string, MaterialPreset preset, Vec3 position) {
        TextLook look = text_look(string);
        look.text.size = 190.0f;
        look.text.depth = 40.0f;
        look.bevel.width = look.bevel.depth = 5.0f;
        look.face_material = look.side_material = preset;
        scene_text(s, id, look).transform.position = position;
    };
    text("text1", "ARCWAVE", MaterialPreset::Gold, {-400.0f, -190.0f, 0.0f});
    text("text2", "TYPING", MaterialPreset::RedMetal, {410.0f, -200.0f, 0.0f});
    text("text3", "ENTER", MaterialPreset::BlueMetal, {-400.0f, 60.0f, 0.0f});
    text("text4", "DELAY", MaterialPreset::Copper, {410.0f, 60.0f, 0.0f});
    text("text5", "STILL", MaterialPreset::Chrome, {0.0f, 260.0f, 0.0f});
    // 足す順は文字をまたいで交互 (一覧では、ほかの文字のものが間に入る)
    const auto add = [&s](const char* id, TextAnimKind kind) -> TextAnimator& { return animate_text(s, id, make_text_animator(kind, {})); };
    add("text1", TextAnimKind::Arc).bend = 110.0f;
    {
        TextAnimator& a = add("text2", TextAnimKind::Typewriter);
        a.start = 0.2f;
        a.type_speed = 5.0f;
        a.type_fade = 0.4f;
    }
    {
        TextAnimator& a = add("text3", TextAnimKind::Entrance);
        a.start = 0.4f;
        a.duration = 1.2f;
        a.position = {0.0f, -160.0f, 0.0f};
        a.rotation = {0.0f, 90.0f, 0.0f};
        a.opacity = 20.0f;
    }
    {
        TextAnimator& a = add("text4", TextAnimKind::Delay);
        a.delay = 0.15f;
        for (const auto& [time, y] : {std::pair{0.0, 90.0f}, std::pair{0.8, -90.0f}, std::pair{1.6, 90.0f}}) {
            if (set_key(s, a.id + ".position", time, std::vector<float>{0.0f, y, 0.0f}, 1e-6) < 0) throw std::runtime_error("見た目のテスト: ディレイのキーを打てない");
        }
    }
    {
        TextAnimator& a = add("text1", TextAnimKind::Wave);
        a.position = {0.0f, 24.0f, 0.0f};
        a.rotation = {0.0f, 0.0f, 0.0f};
    }
    {
        TextAnimator& a = add("text2", TextAnimKind::Scatter);
        a.position = {10.0f, 40.0f, 60.0f};
        a.rotation = {0.0f, 0.0f, 30.0f};
    }
    {
        TextAnimator& a = add("text3", TextAnimKind::Wiggle);
        a.position = {0.0f, 30.0f, 0.0f};
        a.rotation = {0.0f, 0.0f, 20.0f};
    }
    {
        TextAnimator& a = add("text4", TextAnimKind::Range);
        a.range_start = 40.0f;
        a.range_end = 100.0f;
        a.position = {0.0f, 0.0f, 0.0f};
        a.rotation = {0.0f, 0.0f, 0.0f};
        a.scale = 150.0f;
    }
    Scene gathered = s;
    gathered.text_animators.clear();
    gathered.animation.clear();
    gathered = frame_of(gathered, kTime, nullptr);
    for (const char* id : {"text1", "text2", "text3", "text4"}) {
        Scene alone = s;
        std::erase_if(alone.objects, [&](const Object& o) { return o.type == ObjectType::Text && o.id != id; });
        std::erase_if(alone.text_animators, [&](const TextAnimator& a) { return a.object != id; });
        alone = frame_of(alone, kTime, nullptr);
        std::vector<TextAnimLayer>& layers = object(alone, id).effects.anim.layers;
        if (layers.size() != 2) throw std::runtime_error("見た目のテスト: 文字アニメが 2 つ掛からない: " + std::string(id));
        object(gathered, id).effects.anim.layers = std::move(layers);
    }
    TestScene t = make("texts_anims", "文字ごとの文字アニメ: 左上 = 弧と波・右上 = タイプライターとばらつき・左 = 登場とゆらぎ・右 = ディレイと範囲 (後ろほど大きい)・下 = なし。1 つずつ計算した絵と同じで、混ざらない",
                       frame_of(saved(s), kTime, nullptr));
    t.same = std::move(gathered);
    return t;
}

// 143. 混ぜた場面: ダイアログの文字と、グループごと複製して後ろへずらした文字・途中で分割した文字に、それぞれの文字アニメ。
// 縁取り・ひねり・被写界深度・床の映り込み・霧と一緒に。保存して読み直し、2 秒目を描く
TestScene texts_anims_mix() {
    Scene s = make_default_stage(base_settings());
    add_dialog_text(s);
    s.environment.background.show = true;
    s.environment.background.blur = 0.6f;
    s.fog.enabled = true;
    s.fog.density = 3.0f;
    CameraProps& cam = blur_camera(s, 6.0f);
    cam.focus_range = 300.0f;
    cam.focus_falloff = 600.0f;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 230.0f, 100.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {3400.0f, 2200.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).roughness = 0.12f;
    light(s, LightType::Directional, {-400.0f, -800.0f, -500.0f}, {0.0f, 0.0f, 0.0f});
    remove_unused_materials(s);
    set_camera(s, {80.0f, -260.0f, -1250.0f}, {0.0f, -10.0f, 0.0f});
    const auto key = [&s](const std::string& target, double time, std::initializer_list<float> v) {
        if (set_key(s, target, time, std::vector<float>(v), 1e-6) < 0) throw std::runtime_error("見た目のテスト: キーを打てない: " + target);
    };
    const auto look_of = [](const char* string, MaterialPreset preset) {
        TextLook look = text_look(string);
        look.text.size = 190.0f;
        look.text.depth = 45.0f;
        look.bevel.width = look.bevel.depth = 5.0f;
        look.face_material = look.side_material = preset;
        return look;
    };
    // ダイアログの文字: 波 (id を書かない、今までの形のまま)
    TextLook dialog = look_of("DIALOG", MaterialPreset::Silver);
    dialog.transform.position = {0.0f, 120.0f, -60.0f};
    {
        TextAnimator wave = make_text_animator(TextAnimKind::Wave, "textanim1");
        wave.position = {0.0f, 30.0f, 0.0f};
        wave.rotation = {0.0f, 0.0f, 0.0f};
        s.text_animators.push_back(wave);
    }
    // グループの中の文字: タイプライターと、キーで作ったディレイ。グループごと複製して 0.8 秒後ろへずらすと、複製は遅れて同じ動きをする
    {
        Object group;
        group.id = group.name = "group1";
        group.type = ObjectType::Empty;
        group.transform.position = {-420.0f, -130.0f, 60.0f};
        group.transform.rotation = {0.0f, 22.0f, 0.0f};
        s.objects.push_back(group);
        TextLook look = look_of("COPY", MaterialPreset::Gold);
        look.border_count = 1;
        look.borders[0].width = 10.0f;
        look.borders[0].material = MaterialPreset::RedMetal;
        Object& o = scene_text(s, "text1", look);
        o.parent = "group1";
        o.time_in = 0.2f;
        Deformer twist = make_deformer(DeformType::Twist);
        twist.id = next_deformer_id(o.deforms);
        twist.amount = 14.0f;
        o.deforms.push_back(twist);
        TextAnimator& type = animate_text(s, "text1", make_text_animator(TextAnimKind::Typewriter, {}));
        type.start = 0.2f;
        type.type_speed = 2.0f;
        type.type_fade = 0.5f;
        const std::string delay = animate_text(s, "text1", make_text_animator(TextAnimKind::Delay, {})).id;
        key(delay + ".position", 0.2, {0.0f, -160.0f, 0.0f});
        key(delay + ".position", 2.2, {0.0f, 0.0f, 0.0f});
    }
    const std::string copy = duplicate_object(s, "group1");
    if (copy.empty()) throw std::runtime_error("見た目のテスト: グループを複製できない");
    object(s, copy).transform.position = {470.0f, -130.0f, 60.0f};
    object(s, copy).transform.rotation = {0.0f, -22.0f, 0.0f};
    if (const std::vector<std::string> ids{copy}; slide_objects(s, ids, 0.8) != 0.8) throw std::runtime_error("見た目のテスト: 複製をずらせない");
    // 曲がり方のキーの途中で分割した文字: 後ろの半分だけが見えて、曲げの続きをする
    {
        scene_text(s, "text9", look_of("SPLIT", MaterialPreset::BlueMetal)).transform.position = {0.0f, -40.0f, 420.0f};
        const std::string arc = animate_text(s, "text9", make_text_animator(TextAnimKind::Arc, {})).id;
        key(arc + ".bend", 0.0, {0.0f});
        key(arc + ".bend", 4.0, {-300.0f});
        if (split_object(s, "text9", 1.5).empty()) throw std::runtime_error("見た目のテスト: 文字を分割できない");
    }
    if (s.text_animators.size() != 7) throw std::runtime_error("見た目のテスト: 文字アニメの写しの数が違う");
    TestScene t = make("texts_anims_mix", "文字アニメの持ち主の混ぜた場面: 手前 = ダイアログの文字の波・左 = 1 文字ずつ落ちてくる文字・右 = グループごと複製して 0.8 秒ずらした文字 (遅れて同じ動き)・奥 = 分割した後ろ半分の弧。ひねり・縁取り・被写界深度・床の映り込み・霧",
                       frame_of(saved(s), 2.0, &dialog));
    t.quality.dof_views = 19;
    t.quality.reflection = ReflectionQuality::Standard;
    return t;
}

// ---- 右の設定の項目で作った文字 (M2-82。docs/m3-text.md の「PR 4」) ----

// 項目 i の、k 番目の文字の値。どの項目も、文字ごとに違う値にする (読める大きさ・重さの範囲で)
plugin::ItemValue item_sample(const plugin::TextItemInfo& in, std::size_t i, int k) {
    using plugin::ItemKind;
    struct Usable {
        std::string_view label;
        double lo, hi;
    };
    static constexpr Usable kUsable[] = {{"サイズ", 130, 170}, {"字間", -6, 14}, {"行間", 0, 0}, {"奥行き", 20, 70}, {"ベベルの幅", 1, 6}, {"ベベルの深さ", 1, 9}, {"ベベルの段数", 0, 6},
                                         {"粗さの倍率", 50, 200}, {"文字の発光", 0, 60}, {"強さ", 20, 100}, {"位置", 10, 90}, {"流れる時間", 0.6, 1.4}, {"開始", 0, 0.3}, {"間隔", 0, 1},
                                         {"幅", 20, 80}, {"大きさ", 8, 30}, {"太さ", 4, 9}, {"奥ずらし", 0, 8}, {"厚み", 20, 60}, {"ベベル", 0, 3}, {"発光", 0, 50}, {"厚みの分割数", 0, 3},
                                         {"分割の幅", 3, 8}, {"分割の底の高さ", -2, 4}};
    // 0〜1 の、文字と項目ごとに散らばる数
    const double spread = std::fmod(0.6180339887 * k + 0.3247179572 * static_cast<double>(i), 1.0);
    const auto pick = [&](std::size_t count) { return (static_cast<std::size_t>(k) + i) % count; };
    const auto color = [&](double hue) {
        const auto wave = [&](double shift) { return static_cast<int>(std::lround(255.0 * std::clamp(0.55 + 0.5 * std::cos(6.2831853 * (hue + shift)), 0.0, 1.0))); };
        return (wave(0.0) << 16) | (wave(1.0 / 3.0) << 8) | wave(2.0 / 3.0);
    };
    plugin::ItemValue v = in.initial;
    switch (in.kind) {
        case ItemKind::Track: {
            double lo = in.lo, hi = in.hi;
            for (const Usable& u : kUsable) {
                if (in.label == u.label) lo = u.lo, hi = u.hi;
            }
            v.num = std::round((lo + (hi - lo) * spread) / in.step) * in.step;
            break;
        }
        case ItemKind::Check: v.num = static_cast<double>(pick(2)); break;
        case ItemKind::Select:
            v.num = in.choices[in.label == "縁取りの数" ? static_cast<std::size_t>(k % 4) : in.label == "模様の数" ? static_cast<std::size_t>(k % 3) : pick(in.choices.size())].value;
            break;
        case ItemKind::Color: v.num = color(spread); break;
        case ItemKind::ColorList:
            v.stops.clear();
            for (int n = 0; n < 2 + k % 4; ++n) v.stops.push_back({color(spread + 0.23 * n), 10000 * n / (1 + k % 4)});
            break;
        case ItemKind::Text: v.str = {static_cast<wchar_t>(L'A' + k), static_cast<wchar_t>(L'0' + k % 10)}; break;
        case ItemKind::Font: v.str = L"Arial"; break;
        default: break;
    }
    return v;
}

// 144. 20 個の文字を右の設定の項目で作り、全部の項目を違う値にする。同じ値のダイアログの文字を 20 個並べた絵と同じ (効果が混ざらない)
TestScene texts_items() {
    prepare_text_items();
    const std::vector<plugin::TextItemInfo>& infos = plugin::text_item_infos();
    Scene base = make_default_stage(base_settings());
    base.effects.bloom.intensity = 0.2f;
    set_camera(base, {-120.0f, -160.0f, -1500.0f}, {0.0f, 0.0f, 0.0f});
    light(base, LightType::Directional, {-300.0f, -700.0f, -600.0f}, {0.0f, 0.0f, 0.0f});
    const auto place = [](Object& o, int k) {
        o.transform.position = {-720.0f + 360.0f * static_cast<float>(k % 5), -330.0f + 220.0f * static_cast<float>(k / 5), 0.0f};
        o.transform.rotation = {-10.0f, 18.0f, 0.0f};
    };
    Scene scene = base, dialog = frame_of(base, 0.5, nullptr);
    for (int k = 0; k < 20; ++k) {
        plugin::TextItemValues values = plugin::initial_text_items();
        const TextLook first = plugin::text_look_from_values(values);
        const std::string id = add_text(scene, first);  // 追加メニューと同じ
        Object& o = scene.objects.back();
        for (std::size_t i = 0; i < infos.size(); ++i) {
            // 文字の配置は、シーンの文字では「位置・回転・大きさ」で決める
            if (infos[i].anim || infos[i].kind == plugin::ItemKind::Group || !infos[i].name) continue;
            if (infos[i].label == "文字のX") break;
            if (std::wcscmp(infos[i].name, plugin::kItemTextEnabled) == 0) continue;
            values.values[i] = item_sample(infos[i], i, k);
            // 右の設定で 1 つ変えるのと同じ
            TextLook look = text_look_of(o);
            plugin::set_text_look_item(look, i, values.values[i]);
            set_text_look_values(o, look);
            if (infos[i].kind == plugin::ItemKind::Text) shown_text_string(o.text) = look.text.string;
        }
        place(o, k);
        TextLook look = plugin::text_look_from_values(values);
        resolve_shine_time(look, 0.5);
        place(extra_text(dialog, id, look), k);
    }
    TestScene t = make("texts_items", "右の設定の項目で作った 20 個の文字: 全部の項目が文字ごとに違う。同じ値のダイアログの文字を並べた絵と同じで、効果が混ざらない", frame_of(saved(scene), 0.5, nullptr));
    t.same = std::move(dialog);
    t.text_effects = 20;
    return t;
}

// 145. 混ぜた場面: 画面の操作と同じ関数で作った文字。追加・項目の変更・時間の途中での文字列の変更・グラデーションの色の追加と削除・複製・別のシーンからの貼り付け・
// 分割に、曲げ・散布・くり抜き・グループ・被写界深度・床の映り込み・霧を重ねる。保存して読み直し、2 秒目を描く
TestScene texts_edit_mix() {
    prepare_text_items();
    const auto stage = [] {
        Scene s = make_default_stage(base_settings());
        s.environment.background.show = true;
        s.environment.background.blur = 0.6f;
        s.fog.enabled = true;
        s.fog.density = 3.0f;
        CameraProps& cam = blur_camera(s, 6.0f);
        cam.focus_range = 300.0f;
        cam.focus_falloff = 600.0f;
        Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 220.0f, 100.0f}, MaterialPreset::BlackPlastic);
        floor.shape.size = {3400.0f, 2200.0f, 0.0f};
        floor.transform.rotation = {90.0f, 0.0f, 0.0f};
        front_material(s, floor).roughness = 0.12f;
        light(s, LightType::Directional, {-400.0f, -800.0f, -500.0f}, {0.0f, 0.0f, 0.0f});
        remove_unused_materials(s);
        set_camera(s, {80.0f, -260.0f, -1250.0f}, {0.0f, -10.0f, 0.0f});
        return s;
    };
    // 右の設定で 1 つ変える (名前はダイアログの設定名)
    const auto item = [](Scene& s, const std::string& id, std::wstring_view name, const plugin::ItemValue& v) {
        const std::vector<plugin::TextItemInfo>& infos = plugin::text_item_infos();
        const auto at = std::find_if(infos.begin(), infos.end(), [&](const plugin::TextItemInfo& i) { return i.name && name == i.name; });
        if (at == infos.end()) throw std::runtime_error("見た目のテスト: 文字の項目が無い");
        Object& o = object(s, id);
        TextLook look = text_look_of(o);
        plugin::set_text_look_item(look, static_cast<std::size_t>(at - infos.begin()), v);
        set_text_look_values(o, look);
    };
    const auto num = [](double v) {
        plugin::ItemValue out;
        out.num = v;
        return out;
    };
    const auto add = [&](Scene& s, const char* string, MaterialPreset preset) {
        const std::string id = add_text(s, plugin::text_look_from_values(plugin::initial_text_items()));
        plugin::ItemValue font;
        font.str = L"Arial";
        item(s, id, L"フォント", font);
        item(s, id, L"サイズ", num(190.0));
        item(s, id, L"奥行き", num(45.0));
        item(s, id, L"ベベルの幅", num(5.0));
        item(s, id, plugin::kItemMaterial, num(static_cast<int>(preset)));
        object(s, id).text.string = string;
        return id;
    };
    const auto check = [](bool ok, const char* what) {
        if (!ok) throw std::runtime_error(std::string("見た目のテスト: ") + what);
    };
    const auto key = [&check](Scene& s, const std::string& target, double time, std::initializer_list<float> v) {
        check(set_key(s, target, time, std::vector<float>(v), 1e-6) >= 0, "キーを打てない");
    };
    Scene s = stage();
    // 真ん中: 1 秒目で 2 行の文字に変える。グラデーションは 3 色から 1 色足し、キーのある 2 色目を消す (3 色目のキーは付いていく)
    const std::string middle = add(s, "OLD", MaterialPreset::Silver);
    {
        item(s, middle, L"グラデーション", num(1.0));
        const std::string stops = middle + ".look.gradient.stops.";
        key(s, stops + "1.color", 0.0, {0.0f, 1.0f, 0.0f});
        key(s, stops + "2.position", 0.0, {1.0f});
        key(s, stops + "2.position", 4.0, {0.4f});
        check(add_gradient_stop(s, middle) && remove_gradient_stop(s, middle, 1), "グラデーションの色を足す・消すができない");
        check(find_track(s, stops + "1.position") && !find_track(s, stops + "1.color"), "グラデーションの色のキーが付いていかない");
        check(set_text_string_key(s, middle, 0.0, "OLD", 1e-6) >= 0, "文字列のキーを打てない");
        const Scene seen = evaluate(s, 1.0);
        Scene typed = seen;
        shown_text_string(object(typed, middle).text) = "NEW\nLINE";
        s = apply_edit(s, seen, typed, 1.0, 1e-6);
        object(s, middle).transform.position = {0.0f, -20.0f, 160.0f};
    }
    // 右: 複製して、縁取りを 2 本に。曲げて、グループに入れて回す
    {
        const std::string copy = duplicate_object(s, middle);
        check(!copy.empty(), "文字を複製できない");
        item(s, copy, L"縁取りの数", num(2.0));
        item(s, copy, L"縁取り1::質感", num(static_cast<int>(MaterialPreset::RedMetal)));
        item(s, copy, L"サイズ", num(130.0));
        Object& o = object(s, copy);
        o.transform.position = {430.0f, -60.0f, 0.0f};
        Deformer bend = make_deformer(DeformType::Bend);
        bend.id = next_deformer_id(o.deforms);
        bend.amount = 50.0f;
        o.deforms.push_back(bend);
        const std::vector<std::string> ids{copy};
        const std::string group = group_objects(s, ids, {430.0f, -60.0f, 0.0f}, 0.0);
        check(!group.empty(), "文字をグループにできない");
        object(s, group).transform.rotation = {0.0f, -24.0f, 8.0f};
    }
    // 左: 別のシーンの文字を貼り付ける。円柱でくり抜き、途中で分割した後ろの半分
    {
        Scene other = stage();
        const std::string from = add(other, "CUT", MaterialPreset::Gold);
        const std::string hole = add_boolean_shape(other, from, BasicShapeKind::Cylinder, BooleanOp::Subtract, {{-160.0f, -90.0f, -25.0f}, {160.0f, 90.0f, 25.0f}});
        check(!hole.empty(), "文字をくり抜けない");
        object(other, hole).shape.size.x = object(other, hole).shape.size.z = 70.0f;
        const std::vector<std::string> ids{from};
        const std::vector<std::string> pasted = paste_objects(s, copy_objects(other, with_descendants(other, ids)));
        const auto text = std::find_if(pasted.begin(), pasted.end(), [&](const std::string& id) { return object(s, id).type == ObjectType::Text; });
        check(pasted.size() == 2 && text != pasted.end(), "別のシーンの文字を貼り付けられない");
        object(s, *text).transform.position = {-440.0f, -30.0f, 0.0f};
        object(s, *text).transform.rotation = {0.0f, 20.0f, 0.0f};
        const std::string rest = split_object(s, *text, 1.0);
        check(!rest.empty() && object(s, rest).deforms.size() == 1, "くり抜いた文字を分割できない");
        item(s, rest, L"文字の発光(%)", num(15.0));  // 分けた後は、別々に変えられる
    }
    // 奥: 散布した小さな文字
    {
        const std::string id = add(s, "*", MaterialPreset::Chrome);
        object(s, id).transform.position = {0.0f, -170.0f, 480.0f};
        scatter(object(s, id), ScatterArea::Box, {1500.0f, 260.0f, 200.0f}, 14.0f).spacing = 120.0f;
    }
    TestScene t = make("texts_edit_mix", "画面の操作で作った文字の混ぜた場面: 真ん中 = 途中で 2 行に変えた文字とグラデーションの色の追加・削除・右 = 複製して縁取りを足し、曲げてグループに入れた文字・左 = 別のシーンから貼り付け、くり抜いて分割した後ろ半分・奥 = 散布。被写界深度・床の映り込み・霧",
                       frame_of(saved(s), 2.0, nullptr));
    t.quality.dof_views = 19;
    t.quality.reflection = ReflectionQuality::Standard;
    return t;
}

// ---- 1文字ずつに分解・輪郭をパスに変換 (M2-83。docs/m3-text.md の「PR 6」) ----

// 文字 id を分ける (画面の右クリックと同じ関数)。できなければ失敗にする
TextSplitResult split(Scene& s, const std::string& id, TextSplit kind, double time = 0.0) {
    plugin::DWriteGlyphFactory glyphs{plugin::state().dwrite.Get()};
    TextSplitResult r = split_text(s, id, kind, time, std::span<const float>{}, glyphs);
    if (!r.ok) throw std::runtime_error("見た目のテスト: 文字を分けられない: " + r.error);
    return r;
}

// 全文字でつながっていた縁取りは、分けると文字ごとになり、1 つおきに 0.25 px 奥へ下がる。文字と縁の境目の点が変わる分だけ、許容差を広げる
// (縁取りの無い文字と、前から文字ごとの縁取りの文字は、1 画素も変わらない)
constexpr double kSplitBorders = 0.003;

// 文字分解をオンにしたとき、重なる縁どうしは前面の奥行きを 0.25〜0.5 px ずらす。その縁の光る線の点が変わる分
constexpr double kPieceBorders = 0.005;

// 分ける文字の共通の舞台
Scene split_stage() {
    Scene s = make_default_stage(base_settings());
    s.effects.bloom.intensity = 0.3f;
    set_camera(s, {-60.0f, -120.0f, -1400.0f}, {0.0f, 0.0f, 0.0f});
    light(s, LightType::Directional, {-300.0f, -700.0f, -600.0f}, {0.0f, 0.0f, 0.0f});
    return s;
}

TextLook split_look(const char* string, MaterialPreset preset, float size) {
    TextLook look = text_look(string);
    look.text.size = size;
    look.text.depth = 40.0f;
    look.bevel.width = look.bevel.depth = 5.0f;
    look.face_material = look.side_material = preset;
    return look;
}

// 146. 1文字ずつに分解: 分けた絵は、分ける前と同じ。文字列全体のグラデーション・シャイン・模様・1 枚の画像・縁取り、
// 曲げとひねり、文字アニメの順番、字ごとの大きさと斜体、散布のどれも、元の文字列の範囲と順番のまま
TestScene texts_split() {
    Scene s = split_stage();
    const auto add = [&](const std::string& id, TextLook look, Vec3 position, Vec3 rotation) -> Object& {
        Object& o = scene_text(s, id, look);
        o.transform.position = position;
        o.transform.rotation = rotation;
        return o;
    };
    {  // 左上: 3 色のグラデーション・シャイン・縁取りのグラデーション
        TextLook look = split_look("GOLD", MaterialPreset::Gold, 190.0f);
        look.text.letter_spacing = 24.0f;  // 縁取りが隣と重ならない間 (重なる所は、分けると文字ごとの縁になる)
        look.gradient.enabled = true;
        look.gradient.angle = 90.0f;
        look.shine.strength = 1.6f;
        look.shine.position = 0.55f;
        look.shine.width = 70.0f;
        look.border_count = 1;
        look.borders[0].width = 9.0f;
        look.borders[0].material = MaterialPreset::WhitePlastic;
        look.borders[0].gradient = true;
        look.borders[0].gradient_color = {1.0f, 0.12f, 0.5f};
        add("text1", look, {-380.0f, -240.0f, 0.0f}, {-10.0f, 22.0f, 0.0f});
    }
    {  // 右上: 1 枚の画像を文字列全体に貼る (平面の投影)
        Object& o = add("text2", split_look("IMAGE", MaterialPreset::WhitePlastic, 190.0f), {380.0f, -240.0f, 0.0f}, {-10.0f, -22.0f, 0.0f});
        Material m = make_preset_material("m_image", MaterialPreset::WhitePlastic, 1.0f);
        m.name = "画像";
        m.projection = UvProjection::Planar;
        m.texture(TextureKind::BaseColor).file.path = "tex_color.png";
        o.materials.front = m.id;
        s.materials.push_back(m);
    }
    {  // 左下: 曲げとひねり
        Object& o = add("text3", split_look("BENDING", MaterialPreset::Silver, 150.0f), {-380.0f, 30.0f, 0.0f}, {-16.0f, 0.0f, 0.0f});
        Deformer bend = make_deformer(DeformType::Bend);
        bend.id = "d1";
        bend.amount = 130.0f;
        bend.direction = 90.0f;
        Deformer twist = make_deformer(DeformType::Twist);
        twist.id = "d2";
        twist.amount = 50.0f;
        o.deforms = {bend, twist};
    }
    {  // 右下: 1 文字ずつ出る文字アニメと、語ごとの波。縁取りつき
        TextLook look = split_look("ONE TWO", MaterialPreset::BlueMetal, 150.0f);
        look.border_count = 1;
        look.borders[0].width = 10.0f;
        look.borders[0].material = MaterialPreset::Gold;
        add("text4", look, {380.0f, 20.0f, 0.0f}, {-10.0f, -18.0f, 0.0f});
        TextAnimator& type = animate_text(s, "text4", make_text_animator(TextAnimKind::Typewriter, {}));
        type.type_speed = 4.0f;
        type.type_fade = 0.9f;
        TextAnimator& wave = animate_text(s, "text4", make_text_animator(TextAnimKind::Wave, {}));
        wave.unit = text3d::AnimUnit::Words;
        wave.position = {0.0f, 60.0f, 0.0f};
        wave.rotation = {0.0f, 0.0f, 25.0f};
    }
    {  // 下: 字ごとの大きさ・斜体・奥行きのずれ・2 行
        add("text5", split_look("S<s150>I<s80,,I>ZE<s>\n<p,,-60>lo<p,,60>w", MaterialPreset::Copper, 110.0f), {-380.0f, 280.0f, 0.0f}, {0.0f, 30.0f, 0.0f});
    }
    {  // 右の下: 散布した文字列 (写しは文字列ごと)
        Object& o = add("text6", split_look("ab", MaterialPreset::Chrome, 70.0f), {400.0f, 270.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
        scatter(o, ScatterArea::Box, {620.0f, 150.0f, 150.0f}, 12.0f);
        Deformer twist = make_deformer(DeformType::Twist);
        twist.id = "d9";
        twist.amount = 40.0f;
        o.deforms.push_back(twist);
    }
    Scene parts = s;
    for (int i = 1; i <= 6; ++i) split(parts, "text" + std::to_string(i), TextSplit::Letters);
    TestScene t = make("texts_split", "1文字ずつに分解: 文字列全体のグラデーションとシャイン・1 枚の画像・曲げとひねり・文字アニメの順番・字ごとの大きさと奥行き・散布が、分ける前と同じ絵になる", frame_of(saved(parts), 1.3, nullptr));
    t.same = frame_of(s, 1.3, nullptr);
    t.tolerance.fraction = kSplitBorders;
    t.text_effects = 1;  // 左上の文字列の 1 組だけ。4 文字に分けても増えない (main.cpp は、分ける前の場面の数も確かめる)
    return t;
}

// 147. 輪郭をパスに変換: 1つにまとめる (左)・1文字ずつ (右)。質感・ベベル・縁取り・変形の絵は、変える前の文字と同じ
TestScene texts_paths() {
    Scene s = split_stage();
    const std::array<const char*, 4> strings{"R&B8", "aegs@", "Q%i", "WAVE"};
    for (int i = 0; i < 4; ++i) {
        TextLook look = split_look(strings[static_cast<std::size_t>(i)], i == 0 ? MaterialPreset::Gold : i == 1 ? MaterialPreset::RedMetal : i == 2 ? MaterialPreset::Silver : MaterialPreset::BlueMetal, 210.0f);
        if (i == 1) look.side_material = MaterialPreset::BlackPlastic;
        if (i == 2 || i == 3) {
            look.text.letter_spacing = 20.0f;
            look.border_count = 1;
            look.borders[0].width = 8.0f;
            look.borders[0].material = MaterialPreset::WhitePlastic;
            look.borders[0].color = {0.05f, 0.35f, 0.95f};
        }
        Object& o = scene_text(s, "text" + std::to_string(i + 1), look);
        o.transform.position = {i % 2 ? 370.0f : -370.0f, i / 2 ? 170.0f : -170.0f, 0.0f};
        o.transform.rotation = {-12.0f, i % 2 ? -20.0f : 20.0f, 0.0f};
        if (i >= 2) {
            Deformer bend = make_deformer(DeformType::Bend);
            bend.id = "d1";
            bend.amount = 60.0f;
            bend.direction = 90.0f;
            o.deforms = {bend};
        }
    }
    Scene paths = s;
    for (int i = 0; i < 4; ++i) split(paths, "text" + std::to_string(i + 1), i % 2 ? TextSplit::LetterPaths : TextSplit::OnePath);
    TestScene t = make("texts_paths", "輪郭をパスに変換: 左 = 1 つの押し出しにまとめたもの・右 = 1文字ずつの押し出し。穴・点・質感・ベベル・縁取り・曲げが、変える前の文字と同じ絵になる", frame_of(saved(paths), 0.0, nullptr));
    t.same = frame_of(s, 0.0, nullptr);
    t.tolerance.fraction = kSplitBorders;
    return t;
}

// 148. 混ぜた場面: 分けた文字を 1 つずつ動かす。落ちて積もる文字 (キー)・文字列の大きさのキーの途中で分けた文字・分けた後に複製したグループ・
// 1 文字だけ質感を変えたもの・パスの点を動かした文字・まとめたパスのくり抜き。被写界深度・床の映り込み・霧と一緒に。2 秒目を描く
TestScene texts_split_mix() {
    Scene s = make_default_stage(base_settings());
    s.environment.background.show = true;
    s.environment.background.blur = 0.6f;
    s.fog.enabled = true;
    s.fog.density = 3.0f;
    CameraProps& cam = blur_camera(s, 6.0f);
    cam.focus_range = 300.0f;
    cam.focus_falloff = 600.0f;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 230.0f, 100.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {3400.0f, 2200.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).roughness = 0.12f;
    light(s, LightType::Directional, {-400.0f, -800.0f, -500.0f}, {0.0f, 0.0f, 0.0f});
    remove_unused_materials(s);
    set_camera(s, {80.0f, -260.0f, -1250.0f}, {0.0f, -10.0f, 0.0f});
    const auto check = [](bool ok, const char* what) {
        if (!ok) throw std::runtime_error(std::string("見た目のテスト: ") + what);
    };
    const auto key = [&](const std::string& target, double time, std::initializer_list<float> v) {
        check(set_key(s, target, time, std::vector<float>(v), 1e-6) >= 0, "キーを打てない");
    };
    {  // 真ん中: グラデーションの文字を分けて、1 文字ずつ別々に落とす。元の位置のキーは、グループに残る
        TextLook look = split_look("FALL", MaterialPreset::Gold, 220.0f);
        look.gradient.enabled = true;
        look.text.letter_spacing = 16.0f;
        look.border_count = 1;
        look.borders[0].width = 10.0f;
        look.borders[0].material = MaterialPreset::RedMetal;
        scene_text(s, "text1", look);
        key("text1.position", 0.0, {-60.0f, -300.0f, 60.0f});
        key("text1.position", 2.0, {0.0f, 20.0f, 60.0f});
        const std::vector<std::string> parts = split(s, "text1", TextSplit::Letters, 1.0).parts;
        check(parts.size() == 4 && find_track(s, "text1.position"), "分けた文字の位置のキーが残らない");
        for (std::size_t i = 0; i < parts.size(); ++i) {
            const Vec3 at = object(s, parts[i]).transform.position;
            const float k = static_cast<float>(i);
            key(parts[i] + ".position", 0.0, {at.x, at.y, at.z});
            key(parts[i] + ".position", 4.0, {at.x + 30.0f * (k - 1.5f), at.y + 50.0f * k, at.z - 60.0f * k});
            key(parts[i] + ".rotation", 0.0, {0.0f, 0.0f, 0.0f});
            key(parts[i] + ".rotation", 4.0, {20.0f * k, -40.0f + 30.0f * k, 50.0f * (k - 1.5f)});
        }
        // 1 文字だけ質感と範囲を変える
        Material m = make_preset_material("m_one", MaterialPreset::BlueMetal, 1.0f);
        s.materials.push_back(m);
        object(s, parts[2]).materials.front = m.id;
        object(s, parts[3]).part_own = true;
    }
    {  // 左: 大きさのキーの途中で分けて (その大きさで止まる)、グループごと複製する
        TextLook look = split_look("BIG", MaterialPreset::Silver, 120.0f);
        Object& o = scene_text(s, "text2", look);
        o.transform.position = {-470.0f, -130.0f, 120.0f};
        o.transform.rotation = {0.0f, 28.0f, 0.0f};
        key("text2.text.size", 0.0, {60.0f});
        key("text2.text.size", 2.0, {220.0f});
        check(split(s, "text2", TextSplit::Letters, 1.0).stopped_keys, "大きさのキーを止めたことが分からない");
        const std::string copy = duplicate_object(s, "text2");
        check(!copy.empty(), "分けた文字のグループを複製できない");
        object(s, copy).transform.position = {-430.0f, 110.0f, -40.0f};
        object(s, copy).transform.scale = {0.8f, 0.8f, 0.8f};
    }
    {  // 右: パスにした文字の、点を動かす
        Object& o = scene_text(s, "text3", split_look("XO", MaterialPreset::Chrome, 230.0f));
        o.transform.position = {450.0f, -120.0f, 80.0f};
        o.transform.rotation = {0.0f, -26.0f, 0.0f};
        const std::vector<std::string> parts = split(s, "text3", TextSplit::LetterPaths).parts;
        ProfilePath& path = object(s, parts.front()).extrude.path;
        check(path.size() == 1 && path.front().points.size() > 3, "X の輪郭の数が違う");
        path.front().points.front().p = path.front().points.front().p + text3d::Vec2{-50.0f, -50.0f};
    }
    {  // 右下: まとめたパスを、円柱でくり抜く
        Object& o = scene_text(s, "text4", split_look("CUT", MaterialPreset::Copper, 150.0f));
        o.transform.position = {400.0f, 140.0f, -80.0f};
        split(s, "text4", TextSplit::OnePath);
        const std::string hole = add_boolean_shape(s, "text4", BasicShapeKind::Cylinder, BooleanOp::Subtract, {{-130.0f, -70.0f, -25.0f}, {130.0f, 70.0f, 25.0f}});
        check(!hole.empty(), "パスにした文字をくり抜けない");
        object(s, hole).shape.size.x = object(s, hole).shape.size.z = 60.0f;
    }
    TestScene t = make("texts_split_mix", "分けた文字の混ぜた場面: 真ん中 = 1 文字ずつ落ちるグラデーションの文字 (1 つは質感を変え、1 つは自分の範囲)・左 = 大きさのキーの途中で分けて複製したグループ・右 = パスの点を動かした X と O・右下 = まとめたパスのくり抜き。被写界深度・床の映り込み・霧",
                       frame_of(saved(s), 2.0, nullptr));
    t.quality.dof_views = 19;
    t.quality.reflection = ReflectionQuality::Standard;
    return t;
}

// ---- 文字分解・パーツずつに分解 (M2-84。docs/m3-text.md の「PR 7」) ----

// 149. 文字分解をオンにしただけ (動きは 0): 形はパーツごとに分かれるが、絵はオフと同じ。重なる縁取り 2 本・前後のベベル・島のある字・
// 文字ごとの縁取り・グラデーションとシャイン・曲げで確かめる
TestScene text_pieces() {
    Scene s = split_stage();
    const auto add = [&](const std::string& id, TextLook look, Vec3 position, Vec3 rotation) -> Object& {
        Object& o = scene_text(s, id, look);
        o.transform.position = position;
        o.transform.rotation = rotation;
        animate_text(s, id, make_text_animator(TextAnimKind::Delay, {}));  // キーが無いので動かない
        return o;
    };
    const auto border = [](TextLook& look, std::size_t i, float width, MaterialPreset preset) {
        look.border_count = static_cast<int>(i) + 1;
        look.borders[i].width = width;
        look.borders[i].material = preset;
    };
    {  // 左上: 縁取り 2 本。点と棒の縁が重なる
        TextLook look = split_look("iΞj%", MaterialPreset::Gold, 210.0f);
        look.gradient.enabled = true;
        look.shine.strength = 1.4f;
        look.shine.position = 0.5f;
        look.shine.width = 60.0f;
        look.text.letter_spacing = 30.0f;
        border(look, 0, 8.0f, MaterialPreset::WhitePlastic);
        border(look, 1, 9.0f, MaterialPreset::RedMetal);
        add("text1", look, {-370.0f, -210.0f, 0.0f}, {-14.0f, 20.0f, 0.0f});
    }
    {  // 右上: 太い縁 1 本と、前後のベベル
        TextLook look = split_look("ü÷?", MaterialPreset::Silver, 210.0f);
        look.bevel.sides = text3d::BevelSides::Both;
        look.text.letter_spacing = 40.0f;
        border(look, 0, 18.0f, MaterialPreset::BlueMetal);
        look.borders[0].bevel = 4.0f;
        add("text2", look, {370.0f, -210.0f, 0.0f}, {-14.0f, -20.0f, 0.0f});
    }
    add("text3", split_look("©8®", MaterialPreset::Copper, 170.0f), {-380.0f, 60.0f, 0.0f}, {-10.0f, 18.0f, 0.0f});  // 左: 輪の中の島。縁取りなし
    {  // 右: 縁取りは文字ごと
        TextLook look = split_look("iΞi", MaterialPreset::WhitePlastic, 190.0f);
        look.text.letter_spacing = 40.0f;
        border(look, 0, 9.0f, MaterialPreset::BlueMetal);
        border(look, 1, 8.0f, MaterialPreset::Gold);
        add("text4", look, {380.0f, 60.0f, 0.0f}, {-10.0f, -18.0f, 0.0f}).pieces.letter_borders = true;
    }
    {  // 下: 曲げとひねり
        Object& o = add("text5", split_look("Ξij=Ξ", MaterialPreset::RedMetal, 130.0f), {0.0f, 290.0f, 0.0f}, {-20.0f, 0.0f, 0.0f});
        Deformer bend = make_deformer(DeformType::Bend);
        bend.id = "d1";
        bend.amount = 100.0f;
        bend.direction = 90.0f;
        Deformer twist = make_deformer(DeformType::Twist);
        twist.id = "d2";
        twist.amount = 40.0f;
        o.deforms = {bend, twist};
    }
    Scene on = s;
    for (Object& o : on.objects) o.pieces.enabled = o.type == ObjectType::Text;
    TestScene t = make("text_pieces", "文字分解: オンにしただけ (動きなし) の絵が、オフと同じ。重なる縁取り 2 本・前後のベベル・輪の中の島・文字ごとの縁取り・グラデーションとシャイン・曲げ", frame_of(saved(on), 0.0, nullptr));
    for (const Object& o : t.scene.objects) {
        if (o.type == ObjectType::Text && !o.effects.anim.pieces) throw std::runtime_error("見た目のテスト: 文字分解が効いていない: " + o.id);
    }
    t.same = frame_of(s, 0.0, nullptr);
    t.tolerance.fraction = kPieceBorders;
    t.text_effects = 1;
    return t;
}

// 150. パーツごとの動き: 順番 (左から・大きい順・ランダム)・数え方・中心・近いパーツをまとめる・手でまとめる・文字ごとの動きとの重ね掛け・
// 文字ごとの縁取り・半透明。1文字ずつに分解しても同じ絵になる (順番を受け継ぐ)
TestScene text_pieces_move() {
    Scene s = split_stage();
    const auto add = [&](const std::string& id, TextLook look, Vec3 position, TextAnimKind kind) -> std::pair<Object&, TextAnimator&> {
        look.text.letter_spacing = 30.0f;
        Object& o = scene_text(s, id, look);
        o.transform.position = position;
        o.pieces.enabled = true;
        return {o, animate_text(s, id, make_text_animator(kind, {}))};
    };
    const auto key = [&](const std::string& target, double time, std::initializer_list<float> v) {
        if (set_key(s, target, time, std::vector<float>(v), 1e-6) < 0) throw std::runtime_error("見た目のテスト: キーを打てない: " + target);
    };
    {  // 左上: ディレイ。文字列を通して 1 つずつ落ちてくる
        TextLook look = split_look("iΞü%", MaterialPreset::Gold, 190.0f);
        look.gradient.enabled = true;
        look.border_count = 1;
        look.borders[0].width = 8.0f;
        look.borders[0].material = MaterialPreset::WhitePlastic;
        auto [o, a] = add("text1", look, {-380.0f, -200.0f, 0.0f}, TextAnimKind::Delay);
        a.delay = 0.1f;
        const std::string id = a.id;
        key(id + ".position", 0.0, {0.0f, -170.0f, -200.0f});
        key(id + ".position", 1.0, {0.0f, 0.0f, 0.0f});
        key(id + ".rotation", 0.0, {0.0f, 0.0f, 70.0f});
        key(id + ".rotation", 1.0, {0.0f, 0.0f, 0.0f});
    }
    {  // 右上: 1文字ごとに始めから・大きい順。文字の中心から広がる途中 (半透明)
        auto [o, a] = add("text2", split_look("©%Ξ", MaterialPreset::Silver, 190.0f), {380.0f, -200.0f, 0.0f}, TextAnimKind::Entrance);
        o.pieces.order = text3d::PieceOrder::Large;
        o.pieces.restart = o.pieces.letter_pivot = true;
        a.duration = 2.0f;
        a.scale = 300.0f;
        a.opacity = 0.0f;
        a.rotation = {0.0f, 0.0f, -90.0f};
        a.position = {0.0f, 0.0f, 0.0f};
    }
    {  // 左下: パーツごとのゆらぎと、文字ごとの波の重ね掛け。近いパーツをまとめ (i の点)、1 文字だけ手でまとめる (Ξ)
        auto [o, a] = add("text3", split_look("i=Ξi", MaterialPreset::RedMetal, 180.0f), {-380.0f, 190.0f, 0.0f}, TextAnimKind::Wiggle);
        a.position = {22.0f, 22.0f, 60.0f};
        a.rotation = {0.0f, 50.0f, 40.0f};
        o.pieces.merge = 12.0f;
        o.pieces.text = "i=Ξi";
        o.pieces.letters = {{2, {0, 1, 0}}};
        TextAnimator& wave = animate_text(s, "text3", make_text_animator(TextAnimKind::Wave, {}));
        wave.by_letter = true;
        wave.position = {0.0f, 50.0f, 0.0f};
        wave.rotation = {0.0f, 0.0f, 20.0f};
    }
    {  // 右下: ランダムのタイプライター。縁取りは文字ごと (最初のパーツと一緒に出る)
        TextLook look = split_look("Ξ%ij", MaterialPreset::BlueMetal, 180.0f);
        look.border_count = 2;
        look.borders[0].width = 7.0f;
        look.borders[0].material = MaterialPreset::WhitePlastic;
        look.borders[1].width = 7.0f;
        look.borders[1].material = MaterialPreset::Gold;
        auto [o, a] = add("text4", look, {380.0f, 190.0f, 0.0f}, TextAnimKind::Typewriter);
        o.pieces.letter_borders = true;
        o.pieces.order = text3d::PieceOrder::Random;
        a.order = text3d::AnimOrder::Random;
        a.type_speed = 7.0f;
        a.type_fade = 0.5f;
    }
    Scene parts = s;
    for (int i = 1; i <= 4; ++i) split(parts, "text" + std::to_string(i), TextSplit::Letters);
    TestScene t = make("text_pieces_move", "文字分解: パーツごとのディレイ (左上)・文字の中心から広がる登場、大きい順、1文字ごとに始めから (右上)・文字ごとの波との重ね掛けと、まとめたパーツ (左下)・ランダムのタイプライターと文字ごとの縁取り (右下)。1文字ずつに分解しても同じ絵",
                       frame_of(saved(s), 0.8, nullptr));
    t.same = frame_of(saved(parts), 0.8, nullptr);
    return t;
}

// 151. 混ぜた場面: パーツごとに落ちる題字・パーツずつに分解して 1 つずつ動かした文字・パーツごとに動く散布・くり抜きに使っていて文字分解が効かない文字。
// 被写界深度・床の映り込み・霧・影と一緒に
TestScene text_pieces_mix() {
    Scene s = make_default_stage(base_settings());
    s.environment.background.show = true;
    s.environment.background.blur = 0.6f;
    s.fog.enabled = true;
    s.fog.density = 3.0f;
    CameraProps& cam = blur_camera(s, 6.0f);
    cam.focus_range = 300.0f;
    cam.focus_falloff = 600.0f;
    Object& floor = shape(s, BasicShapeKind::Plane, {0.0f, 230.0f, 100.0f}, MaterialPreset::BlackPlastic);
    floor.shape.size = {3400.0f, 2200.0f, 0.0f};
    floor.transform.rotation = {90.0f, 0.0f, 0.0f};
    front_material(s, floor).roughness = 0.12f;
    light(s, LightType::Directional, {-400.0f, -800.0f, -500.0f}, {0.0f, 0.0f, 0.0f});
    remove_unused_materials(s);
    set_camera(s, {80.0f, -260.0f, -1250.0f}, {0.0f, -10.0f, 0.0f});
    const auto key = [&](const std::string& target, double time, std::initializer_list<float> v) {
        if (set_key(s, target, time, std::vector<float>(v), 1e-6) < 0) throw std::runtime_error("見た目のテスト: キーを打てない: " + target);
    };
    {  // 真ん中: パーツごとに落ちる
        TextLook look = split_look("Ξi%", MaterialPreset::Gold, 250.0f);
        look.gradient.enabled = true;
        look.text.letter_spacing = 30.0f;
        look.border_count = 1;
        look.borders[0].width = 10.0f;
        look.borders[0].material = MaterialPreset::RedMetal;
        Object& o = scene_text(s, "text1", look);
        o.transform.position = {0.0f, 20.0f, 60.0f};
        o.pieces.enabled = true;
        const std::string a = animate_text(s, "text1", make_text_animator(TextAnimKind::Delay, {})).id;
        key(a + ".delay", 0.0, {0.12f});
        key(a + ".position", 0.0, {0.0f, -300.0f, -160.0f});
        key(a + ".position", 1.0, {0.0f, 0.0f, 0.0f});
        key(a + ".rotation", 0.0, {40.0f, 50.0f, 0.0f});
        key(a + ".rotation", 1.0, {0.0f, 0.0f, 0.0f});
    }
    {  // 左: パーツずつに分けて、1 つずつ動かす
        TextLook look = split_look("©ü", MaterialPreset::Silver, 190.0f);
        look.border_count = 1;
        look.borders[0].width = 9.0f;
        look.borders[0].material = MaterialPreset::BlueMetal;
        Object& o = scene_text(s, "text2", look);
        o.transform.position = {-450.0f, 20.0f, 80.0f};
        o.transform.rotation = {0.0f, 26.0f, 0.0f};
        const TextSplitResult r = split(s, "text2", TextSplit::Pieces);
        if (r.groups.size() != 2 || r.parts.size() != 5) throw std::runtime_error("見た目のテスト: パーツの数が違う: " + std::to_string(r.parts.size()));
        for (std::size_t i = 0; i < r.parts.size(); ++i) {
            const Vec3 at = object(s, r.parts[i]).transform.position;
            const float k = static_cast<float>(i);
            key(r.parts[i] + ".position", 0.0, {at.x, at.y - 200.0f, at.z});
            key(r.parts[i] + ".position", 1.6, {at.x, at.y + 12.0f * k, at.z - 30.0f * k});
            key(r.parts[i] + ".rotation", 0.0, {0.0f, 0.0f, 0.0f});
            key(r.parts[i] + ".rotation", 1.6, {0.0f, 10.0f * k, 12.0f * (k - 2.0f)});
        }
    }
    {  // 右: 散布した文字の、パーツごとの波
        Object& o = scene_text(s, "text3", split_look("i=", MaterialPreset::Chrome, 80.0f));
        o.transform.position = {450.0f, -60.0f, 80.0f};
        o.pieces.enabled = true;
        scatter(o, ScatterArea::Box, {360.0f, 330.0f, 200.0f}, 14.0f);
        TextAnimator& wave = animate_text(s, "text3", make_text_animator(TextAnimKind::Wave, {}));
        wave.position = {0.0f, 26.0f, 0.0f};
        wave.rotation = {0.0f, 60.0f, 0.0f};
        wave.wave_length = 3.0f;
    }
    {  // 奥の上: 円柱でくり抜いた文字。文字分解はオンでも効かず、文字ごとに動く
        Object& o = scene_text(s, "text4", split_look("iΞi", MaterialPreset::Copper, 170.0f));
        o.transform.position = {60.0f, -280.0f, 260.0f};
        o.pieces.enabled = true;
        TextAnimator& wave = animate_text(s, "text4", make_text_animator(TextAnimKind::Wave, {}));
        wave.position = {0.0f, 20.0f, 0.0f};
        const std::string hole = add_boolean_shape(s, "text4", BasicShapeKind::Cylinder, BooleanOp::Subtract, {{-130.0f, -70.0f, -25.0f}, {130.0f, 70.0f, 25.0f}});
        if (hole.empty()) throw std::runtime_error("見た目のテスト: 文字をくり抜けない");
        object(s, hole).shape.size.x = object(s, hole).shape.size.z = 70.0f;
    }
    TestScene t = make("text_pieces_mix", "文字分解の混ぜた場面: 真ん中 = パーツごとに落ちる題字・左 = パーツずつに分解して 1 つずつ動かした文字・右 = 散布した文字のパーツごとの波・奥の上 = くり抜いた文字 (文字分解は効かない)。被写界深度・床の映り込み・霧・影",
                       frame_of(saved(s), 0.9, nullptr));
    if (object(t.scene, "text4").effects.anim.pieces) throw std::runtime_error("見た目のテスト: くり抜いた文字で文字分解が効いている");
    t.quality.dof_views = 19;
    t.quality.reflection = ReflectionQuality::Standard;
    return t;
}

}  // namespace

std::vector<TestScene> make_test_scenes(const std::string& assets_dir) {
    std::vector<TestScene> v;
    v.push_back(text_gold());
    v.push_back(text_effects());
    v.push_back(shapes());
    v.push_back(shadows());
    v.push_back(models(assets_dir));
    v.push_back(camera_fx());
    v.push_back(text_anims());
    v.push_back(extrudes());
    v.push_back(paths());
    v.push_back(revolves());
    v.push_back(sweeps());
    v.push_back(deforms());
    v.push_back(booleans());
    v.push_back(sweep_round());
    v.push_back(materials_basic(assets_dir));
    v.push_back(border_back());
    v.push_back(material_preview());
    v.push_back(cuts());
    v.push_back(camera_free());
    v.push_back(kerning());
    v.push_back(view_grid());
    v.push_back(uv_checker());
    v.push_back(uv_projection(assets_dir));
    v.push_back(helix());
    v.push_back(materials_textures());
    v.push_back(image_formats());
    v.push_back(materials_pbr_set(assets_dir));
    v.push_back(environment_resolution());
    v.push_back(materials_glass());
    v.push_back(glass_refraction());
    v.push_back(small_mirrors());
    v.push_back(model_meshes(assets_dir));
    v.push_back(materials_presets());
    v.push_back(materials_hologram());
    v.push_back(model_textures(assets_dir));
    v.push_back(model_mtl(assets_dir));
    v.push_back(model_khr(assets_dir));
    v.push_back(model_two_sided(assets_dir));
    v.push_back(materials_all(assets_dir));
    v.push_back(letters_cutout_fade());
    v.push_back(text_materials());
    v.push_back(materials_height());
    v.push_back(materials_unassigned());
    v.push_back(helix_coil());
    v.push_back(boolean_deforms());
    v.push_back(text_groove_inner());
    v.push_back(environment_sun(false));
    v.push_back(environment_sun(true));
    v.push_back(environment_background());
    v.push_back(environment_background_blur());
    v.push_back(environment_adjust());
    v.push_back(atmosphere_sun());
    v.push_back(atmosphere_day());
    v.push_back(atmosphere_sunset());
    v.push_back(light_profile());
    v.push_back(soft_shadow());
    v.push_back(shadow_point());
    v.push_back(dof_layers());
    v.push_back(dof_lens());
    v.push_back(dof_bokeh());
    v.push_back(dof_high());
    v.push_back(shader_types());
    v.push_back(shader_objects(assets_dir));
    v.push_back(shader_layers());
    v.push_back(shader_text());
    v.push_back(shader_dof_high(assets_dir));
    v.push_back(deform_noise());
    v.push_back(height_relief());
    v.push_back(ray_reflections());
    v.push_back(ray_mirror(assets_dir));
    v.push_back(ray_dof());
    v.push_back(ray_early());
    v.push_back(crystal_gems());
    v.push_back(crystal_mix());
    v.push_back(crystal_caustics());
    v.push_back(crystal_caustics_lamps());
    v.push_back(crystal_caustics_text());
    v.push_back(reflect_metals());
    v.push_back(reflect_mix());
    v.push_back(reflect_dof());
    v.push_back(gem_cuts());
    v.push_back(quartz_clusters());
    v.push_back(gem_presets());
    v.push_back(material_thumb_gem());
    v.push_back(letters_fade_behind());
    v.push_back(deform_strong());
    v.push_back(deform_stack());
    v.push_back(modifiers());
    v.push_back(boolean_range());
    v.push_back(modifier_groups());
    v.push_back(scatter_field());
    v.push_back(scatter_crystal());
    v.push_back(scatter_dof());
    v.push_back(scatter_rays());
    v.push_back(scatter_surface());
    v.push_back(scatter_groups());
    v.push_back(scatter_inside());
    v.push_back(scatter_preview());
    v.push_back(fog_depth());
    v.push_back(fog_shafts());
    v.push_back(fog_mix());
    v.push_back(fog_rays());
    v.push_back(fog_sun());
    v.push_back(volume_clouds());
    v.push_back(volume_smoke());
    v.push_back(volume_mix());
    v.push_back(volume_rays());
    v.push_back(volume_dof(false));
    v.push_back(volume_dof(true));
    v.push_back(motes_dust());
    v.push_back(motes_snow());
    v.push_back(motes_mix());
    v.push_back(motes_rays());
    v.push_back(motes_dof(false));
    v.push_back(motes_dof(true));
    v.push_back(perf_scene(PerfScene::Text, "perf_text"));
    v.push_back(perf_scene(PerfScene::Models, "perf_models"));
    v.push_back(perf_scene(PerfScene::Crystal, "perf_crystal"));
    v.push_back(perf_scene(PerfScene::Fog, "perf_fog"));
    v.push_back(perf_scene(PerfScene::Scatter, "perf_scatter"));
    v.push_back(view_frame());
    v.push_back(view_backdrop());
    v.push_back(view_backdrop_image(assets_dir));
    v.push_back(effects_off());
    v.push_back(solo_objects());
    v.push_back(solo_light());
    v.push_back(play_cache_view());
    v.push_back(play_cache_mix());
    v.push_back(play_cache_half());
    v.push_back(texts_effects());
    v.push_back(texts_reflect());
    v.push_back(texts_rays());
    v.push_back(texts_mix());
    v.push_back(texts_saved());
    v.push_back(texts_dialog_same());
    v.push_back(texts_keys_mix());
    v.push_back(texts_anims());
    v.push_back(texts_anims_mix());
    v.push_back(texts_items());
    v.push_back(texts_edit_mix());
    v.push_back(texts_split());
    v.push_back(texts_paths());
    v.push_back(texts_split_mix());
    v.push_back(text_pieces());
    v.push_back(text_pieces_move());
    v.push_back(text_pieces_mix());
    return v;
}

}  // namespace scene3d::render_test
