// 先読みの鍵: 絵を決める値が変われば、必ず変わる (M2-76)。抜けると、再生で古い絵が出る
#include <doctest.h>

#include <algorithm>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/animation.hpp"
#include "scene3d/basic_shape.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/light.hpp"
#include "scene3d/model.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/motes.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/picture_key.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/scene_text.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/solo.hpp"
#include "scene3d/text_look.hpp"
#include "scene3d/volume.hpp"

using namespace scene3d;

namespace {

Object object(const char* id, ObjectType type) {
    Object o;
    o.id = id;
    o.name = id;
    o.type = type;
    return o;
}

// どの種類のオブジェクトも、質感の画像も、文字アニメもあるシーン
Scene everything() {
    Scene s = make_default_stage(Settings{});
    Material m;
    m.id = "m1";
    m.name = "質感";
    for (int k = 0; k < kTextureKindCount; ++k) m.textures[static_cast<std::size_t>(k)].file.path = "tex" + std::to_string(k) + ".png";
    s.materials.push_back(m);

    Object text = object("text1", ObjectType::Text);
    text.text.string = "あいう";
    text.text.font = "Meiryo";
    text.bevel.width = text.bevel.depth = 3.0f;
    text.borders.resize(2);
    text.borders[0].width = text.borders[1].width = 4.0f;
    text.borders[0].bevel = 1.0f;
    text.borders[1].thickness = 12.0f;
    text.borders[0].material = text.borders[1].material = "m1";
    text.materials = {"m1", "m1", "m1", "m1"};
    text.style.shine.strength = 1.0f;  // 位置で決める
    text.kerning.text = "あいう";
    text.kerning.letters.push_back({"k1", 1, 5.0f, -2.0f});
    text.time_out = 4.0f;
    for (const DeformType t : {DeformType::Bend, DeformType::Noise}) {
        Deformer d = make_deformer(t);
        d.id = next_deformer_id(text.deforms);
        text.deforms.push_back(d);
    }
    s.objects.push_back(text);
    // 質感を割り当てず、見た目の値 (M2-80) を全部使う文字
    Object look = object("text2", ObjectType::Text);
    look.text.string = "かきく";
    look.text.strings = {"さしす", "たちつ"};
    look.text.string_index = 1.0f;
    look.bevel.width = look.bevel.depth = 3.0f;
    look.style.face_material = look.style.side_material = text3d::MaterialPreset::ColorMetal;
    look.style.gradient.enabled = true;
    look.style.glow.strength = 1.0f;
    look.style.shine.strength = 1.0f;
    look.style.shine.duration = 3.0f;  // 時間で流す
    look.style.pattern_count = 1;
    look.style.patterns[0].type = text3d::PatternType::Stripe;
    look.style.anim.enabled = true;
    look.style.anim.duration = 3.0f;
    look.borders.resize(2);
    for (Border& b : look.borders) {
        b.width = 4.0f;
        b.style.material = text3d::MaterialPreset::ColorMetal;
        b.style.gradient = true;
        b.style.splits = 2;
        b.style.split_depth = 100.1f;  // 底まで切る (少し減らすと、届かなくなる)
        b.style.split_material = text3d::MaterialPreset::ColorMetal;
    }
    look.borders[1].style.split_depth = 102.0f;  // 少し変えても、底まで
    s.objects.push_back(look);
    for (const BasicShapeKind kind : {BasicShapeKind::Box, BasicShapeKind::Gem, BasicShapeKind::Quartz}) {
        Object o = object(kind == BasicShapeKind::Box ? "box1" : kind == BasicShapeKind::Gem ? "gem1" : "quartz1", ObjectType::Shape);
        o.shape.kind = kind;
        o.shape.roundness = 5.0f;
        o.shape.quartz.count = 3;
        s.objects.push_back(o);
    }
    Object model = object("model1", ObjectType::Model);
    model.model.file.path = "a.glb";
    model.model.materials = {"m1", ""};
    model.model.slots.push_back({"s1", "m1"});
    model.model.meshes.push_back({"body", "s1"});
    s.objects.push_back(model);
    Object extrude = object("extrude1", ObjectType::Extrude);
    extrude.extrude.corner = 4.0f;
    extrude.extrude.frame = 6.0f;
    s.objects.push_back(extrude);
    Object revolve = object("revolve1", ObjectType::Revolve);
    revolve.revolve.path = default_profile_path();
    s.objects.push_back(revolve);
    Object sweep = object("sweep1", ObjectType::Sweep);
    sweep.sweep.section = sweep.sweep.rail = default_profile_path();
    sweep.sweep.turns = 2.0f;
    s.objects.push_back(sweep);
    for (const LightType t : {LightType::Spot, LightType::Area}) add_light(s, t);
    s.objects.push_back(object("volume1", ObjectType::Volume));
    s.objects.back().volume.glow = 20.0f;
    s.objects.push_back(object("motes1", ObjectType::Motes));
    s.objects.back().motes.glow = 20.0f;
    s.fog.enabled = true;
    s.fog.noise = 40.0f;
    s.environment.preset = text3d::EnvPreset::Atmosphere;
    s.environment.background.show = true;
    s.effects.bloom.intensity = s.effects.glint.intensity = s.effects.ao.strength = 0.5f;
    for (int i = 0; i < kTextAnimKindCount && i < kMaxTextAnimators; ++i) {
        s.text_animators.push_back(make_text_animator(static_cast<TextAnimKind>(i), "textanim" + std::to_string(i + 1)));
        s.text_animators.back().duration = 3.0f;  // 1 秒のときは動いている途中
        s.text_animators.back().object = "text1";
    }
    return s;
}

// その時間に描くシーン (エディタの update_shown と同じ順)
Scene shown_at(const Scene& s, double time) {
    Scene shown = evaluate(s, time);
    compose_scene_texts(shown, time);
    apply_text_animators(s, time, shown);
    return shown;
}
PictureKey key_of(const Scene& shown) {
    const Camera camera = active_camera(shown).value_or(Camera{});
    PictureInput in;
    in.scene = &shown;
    in.camera = &camera;
    in.width = 640;
    in.height = 360;
    in.frame = {0, 0, 640, 360};
    in.quality = shown.render.preview;
    return picture_key(in);
}
PictureKey key_at(const Scene& s, double time) { return key_of(shown_at(s, time)); }

// 形の作り置きの鍵 (shape.cpp が形を作り直すかを決めるもの) を全部つないだもの
std::string shapes_of(const Scene& shown) {
    std::string k;
    for (const Object& o : shown.objects) {
        if (!has_shape(o)) continue;
        k += o.id + '=' + final_shape_key(o);
        if (o.type == ObjectType::Shape) k += basic_shape_key(o.shape);
        if (o.type == ObjectType::Model) k += model_shape_key(o, FileStamp{"a.svg", 1, 2}) + model_shape_key(o, FileStamp{"a.glb", 1, 2});
        append_slice_key(k, slice_plan(shape_deforms(o), text3d::Bounds{{-100, -100, -20}, {100, 100, 20}}, false));
    }
    return k;
}

// 保存する値を 1 つずつ変えて f(場所, 変えた値) を呼ぶ
void each_leaf(json::Value& v, const std::string& path, const std::function<void(const std::string&)>& f) {
    const json::Value before = v;
    if (v.is_bool()) v = json::Value(!v.as_bool());
    else if (v.is_number()) v = json::Value(v.as_number() + 1.0);
    else if (v.is_string()) v = json::Value(v.as_string() + "x");
    else {
        if (v.is_array()) {
            json::Array list = v.as_array();
            for (std::size_t i = 0; i < list.size(); ++i) {
                each_leaf(list[i], path + '/' + std::to_string(i), [&](const std::string& at) {
                    v = json::Value(list);
                    f(at);
                });
            }
        } else if (v.is_object()) {
            json::Object dict = v.as_object();
            for (json::Member& m : dict) {
                each_leaf(m.value, path + '/' + m.key, [&](const std::string& at) {
                    v = json::Value(dict);
                    f(at);
                });
            }
        }
        v = before;
        return;
    }
    f(path);
    v = before;
}

bool ends_with_any(std::string_view s, std::initializer_list<std::string_view> ends) {
    for (const std::string_view e : ends) {
        if (s.ends_with(e)) return true;
    }
    return false;
}

// 文字の見た目 (M2-80) のうち、everything() の設定では絵に出ない値。
// value: キーの行き先か、保存する場所 (/objects/<番号>/…) を「text1/look/color」の形にしたもの
bool unused_text_value(std::string_view value) {
    const auto starts = [&](std::initializer_list<std::string_view> list) {
        return std::any_of(list.begin(), list.end(), [&](std::string_view s) { return value.starts_with(s); });
    };
    // text1: 質感を割り当てたので、プリセットに掛ける値は使わない (前面のほかは、無い id なら前面と同じ)。シャインは位置で決めるので、流し方も。
    // 文字列は 1 つ
    if (starts({"text1/materials/bevel", "text1/materials/side", "text1/materials/back", "text1/look/roughness", "text1/look/color", "text1/look/shine/delay", "text1/look/shine/interval", "text1/text/string_index"})) return true;
    if (value.starts_with("text1/borders/") && ends_with_any(value, {"/material", "/glow", "/color", "/color/0", "/color/1", "/color/2"})) return true;
    // text2: 質感の id は空なので、無い id に変えても同じ。シャインは時間で決める (間隔は、1 回流れ終わってから)。出していない文字列
    return starts({"text2/materials/", "text2/look/shine/position", "text2/look/shine/interval", "text2/text/string/", "text2/text/strings/1",
                   "text2/borders/0/split_height", "text2/borders/1/split_depth"}) ||  // 底の高さは、底まで切ったときだけ
           value == "text2/text/string" || (value.starts_with("text2/borders/") && value.ends_with("/material"));
}
std::string text_value_of(std::string target) {
    std::replace(target.begin(), target.end(), '.', '/');
    for (const auto& [from, to] : {std::pair{"/objects/1/", "text1/"}, std::pair{"/objects/2/", "text2/"}}) {
        if (target.starts_with(from)) return to + target.substr(std::string_view(from).size());
    }
    return target;
}

}  // namespace

TEST_CASE("先読みの鍵: キーを打てる値は、どれを変えても鍵が変わる") {
    const Scene base = everything();
    REQUIRE(validate(base).empty());
    const PictureKey before = key_at(base, 1.0);
    CHECK(key_at(base, 1.0) == before);
    int count = 0;
    for (const std::string& target : list_properties(base)) {
        CAPTURE(target);
        if (unused_text_value(text_value_of(target)) || target == "text1.text.string") continue;
        const std::vector<float> now = read_property(base, target);
        for (std::size_t i = 0; i < now.size(); ++i) {
            CAPTURE(i);
            Scene s = base;
            std::vector<float> v = now;
            v[i] += property_info(base, target).hold_only ? 1.0f : v[i] >= 1.0f ? -0.25f : 0.25f;
            s.animation.push_back(Track{target, {Key{0.0, v}}});
            ++count;
            CHECK_FALSE(key_at(s, 1.0) == before);
        }
    }
    CHECK(count > 300);
}

TEST_CASE("先読みの鍵: 保存する値を 1 つずつ変えると、絵に出ない値のほかは鍵が変わる") {
    // 初めの値は書かれないので、キーを打てる値を全部少しずらしてから書く
    Scene base = everything();
    for (const std::string& target : list_properties(base)) {
        std::vector<float> v = read_property(base, target);
        for (float& x : v) x += x >= 1.0f ? -0.25f : 0.25f;
        const PropertyRef ref = find_property(base, target);
        for (std::size_t i = 0; i < v.size(); ++i) *ref.components[i] = v[i];
    }
    json::Value root = scene_to_json(base);
    Scene loaded;
    REQUIRE(scene_from_json(root, loaded).ok);
    const PictureKey before = key_at(loaded, 1.0);
    const std::string shapes_before = shapes_of(shown_at(loaded, 1.0));
    const PictureKey shape_before = shape_key(shown_at(loaded, 1.0), {});
    int changed = 0;
    std::vector<std::string> same;
    each_leaf(root, "", [&](const std::string& path) {
        Scene s;
        if (!scene_from_json(root, s).ok) return;
        if (write_scene(s) == write_scene(loaded)) return;  // 読むときに直された (範囲の外・知らない名前)
        const Scene shown = shown_at(s, 1.0);
        if (key_of(shown) == before) same.push_back(path);
        else ++changed;
        // 形の作り置きの鍵が変わるなら、形の頼み直しの鍵も変わる
        if (shapes_of(shown) != shapes_before) {
            CAPTURE(path);
            CHECK_FALSE(shape_key(shown, {}) == shape_before);
        }
    });
    CHECK(changed > 500);
    for (const std::string& path : same) {
        CAPTURE(path);
        // 絵に出ない値だけ。文字アニメの変形は、弧 (2)・ゆらぎ (3) では使わないものがある
        const std::initializer_list<std::string_view> unused{"/2/seed", "/2/position/0", "/2/position/1", "/2/position/2", "/2/rotation/0", "/2/rotation/1",
                                                             "/2/rotation/2", "/2/scale", "/2/opacity", "/3/scale", "/3/opacity"};
        const bool hidden = path.starts_with("/render/final/") || path.starts_with("/settings/") ||
                            path == "/next_id" || path == "/format" ||
                            (path.starts_with("/text_animators/") && ends_with_any(path, unused)) || unused_text_value(text_value_of(path)) ||
                            path == "/objects/1/look/shine/position" ||  // 上でずらした後は、流れる時間がある
                            ends_with_any(path, {"/name", "/preset", "/locked", "/time_in", "/time_out", "/smooth", "/id", "/size_link"});
        CHECK(hidden);
    }
}

TEST_CASE("先読みの鍵: 同じ文字アニメでも、掛ける文字を替えると鍵が変わる (M2-81)") {
    Scene s = everything();
    s.text_animators.resize(1);
    Scene moved = s;
    moved.text_animators[0].object = "text2";
    REQUIRE(validate(s).empty());
    REQUIRE(validate(moved).empty());
    CHECK_FALSE(key_at(moved, 1.0) == key_at(s, 1.0));
    PictureSource a, b;
    a.scene = &s;
    b.scene = &moved;
    CHECK_FALSE(source_key(a) == source_key(b));
}

// 絵の元の鍵 (M2-78) は、どの時間の絵が変わる値でも変わる。漏れると、タイムラインの青い線が古いままになる
TEST_CASE("絵の元の鍵: 保存する値を 1 つずつ変えると、絵に出ない値のほかは変わる") {
    Scene base = everything();
    for (const std::string& target : list_properties(base)) {
        std::vector<float> v = read_property(base, target);
        for (float& x : v) x += x >= 1.0f ? -0.25f : 0.25f;
        const PropertyRef ref = find_property(base, target);
        for (std::size_t i = 0; i < v.size(); ++i) *ref.components[i] = v[i];
    }
    Key eased{0.5, {10, 20, 30}, Ease::Elastic, {0.1f, 0.2f, 0.3f, 0.4f}, {CurvePoint{}}};
    eased.reverse = true;
    eased.elastic = {0.2f, 0.5f, 0.6f};
    Key bounced{0.75, {15, 20, 30}, Ease::Bounce};
    bounced.bounce = {0.5f, 0.6f};
    Key curved{1.0, {20, 20, 30}, Ease::Bezier, {0.1f, 0.2f, 0.3f, 0.4f}, {CurvePoint{}}};
    base.animation.push_back(Track{"box1.position", {eased, bounced, curved, Key{2.0, {0, 0, 0}}}});
    base.controls.push_back({"c1", "動き", 10.0f, 1.0f, 90.0f, {{"gem1.position", 0, 2.0f, 3.0f}}});
    json::Value root = scene_to_json(base);
    Scene loaded;
    REQUIRE(scene_from_json(root, loaded).ok);
    const auto of = [](const Scene& s) {
        PictureSource in;
        in.scene = &s;
        return source_key(in);
    };
    const PictureKey before = of(loaded);
    int changed = 0;
    std::vector<std::string> same;
    each_leaf(root, "", [&](const std::string& path) {
        Scene s;
        if (!scene_from_json(root, s).ok) return;
        if (write_scene(s) == write_scene(loaded)) return;
        if (of(s) == before) same.push_back(path);
        else ++changed;
    });
    CHECK(changed > 500);
    for (const std::string& path : same) {
        CAPTURE(path);
        CHECK((path.starts_with("/render/final/") || path == "/next_id" || path == "/format" ||
               ends_with_any(path, {"/name", "/preset", "/locked", "/smooth", "/id", "/size_link", "/curve/0/6"})));  // 最後は中継点の split (ハンドルの動かし方)
    }
}

TEST_CASE("絵の元の鍵: 見る側・ダイアログの文字・本体の時間が変われば変わる。進み具合だけなら変わらない") {
    const Scene scene = everything();
    TextLook look;
    look.anim.enabled = true;
    look.shine.duration = 1.0f;
    PictureSource base;
    base.scene = &scene;
    base.look = &look;
    base.text_time = PictureSource::TextTime{TimeMode::Elapsed, 0.0, 100.0, 5.0, 1.0};
    base.width = 640;
    base.height = 360;
    std::vector<PictureKey> seen{source_key(base)};
    CHECK(source_key(base) == seen[0]);
    const auto with = [&](const std::function<void(PictureSource&, TextLook&)>& f) {
        PictureSource in = base;
        TextLook other = look;
        in.look = &other;
        f(in, other);
        const PictureKey k = source_key(in);
        for (const PictureKey& old : seen) CHECK_FALSE(k == old);
        seen.push_back(k);
    };
    const Camera camera;
    Solo solo;
    solo.ids = {"box1"};
    const float control = 4.0f;
    with([](PictureSource& in, TextLook&) { in.width = 641; });
    with([](PictureSource& in, TextLook&) { in.height = 361; });
    with([](PictureSource& in, TextLook&) { in.frame.width = 3; });
    with([](PictureSource& in, TextLook&) { in.framed = true; });
    with([](PictureSource& in, TextLook&) { in.uv_checker = true; });
    with([](PictureSource& in, TextLook&) { in.with_depth = true; });
    with([](PictureSource& in, TextLook&) { in.outside.a = 1; });
    with([](PictureSource& in, TextLook&) { in.fps = 30.0; });
    with([](PictureSource& in, TextLook&) { in.text_pivot.x = 1.0f; });
    with([](PictureSource& in, TextLook&) { in.look = nullptr; });
    with([&](PictureSource& in, TextLook&) { in.camera = &camera; });
    with([&](PictureSource& in, TextLook&) {
        in.camera = &camera;
        in.host_camera = true;
    });
    with([&](PictureSource& in, TextLook&) { in.controls = {&control, 1}; });
    with([&](PictureSource& in, TextLook&) { in.solo = &solo; });
    solo.lights = true;
    with([&](PictureSource& in, TextLook&) { in.solo = &solo; });
    with([](PictureSource& in, TextLook&) { in.text_time->offset = 1.0; });
    with([](PictureSource& in, TextLook&) { in.text_time->speed = 50.0; });
    with([](PictureSource& in, TextLook&) { in.text_time->total = 6.0; });
    with([](PictureSource& in, TextLook&) { in.text_time->mode = TimeMode::Loop; });
    with([](PictureSource& in, TextLook&) {
        in.text_time->mode = TimeMode::Loop;
        in.text_time->now = 9.0;  // 繰り返しでは、近い周が変わる
    });
    with([](PictureSource& in, TextLook&) { in.text_time.reset(); });
    with([](PictureSource&, TextLook& l) { l.text.string += "x"; });
    with([](PictureSource&, TextLook& l) { l.transform.position.x += 1.0f; });
    with([](PictureSource&, TextLook& l) { l.borders[0].width += 1.0f; });
    with([](PictureSource&, TextLook& l) { l.patterns[0].scale += 1.0f; });
    with([](PictureSource&, TextLook& l) { l.gradient.stops[1].position += 0.1f; });
    with([](PictureSource&, TextLook& l) { l.shine.delay += 1.0f; });
    with([](PictureSource&, TextLook& l) { l.anim.timing += 1.0f; });
    // 本体のカーソルを動かしただけ: 進み具合は、エディタの時間から決め直すので関係ない
    PictureSource moved = base;
    TextLook later = look;
    later.anim.active = true;
    later.anim.progress = 0.3f;
    later.shine.position = 0.9f;
    moved.look = &later;
    moved.text_time->now = 2.0;
    CHECK(source_key(moved) == seen[0]);
    moved.text_time.reset();  // 決め直せないときは、届いた値のまま出る
    CHECK_FALSE(source_key(moved) == seen[0]);
}

TEST_CASE("先読みの鍵: 保存しない値 (その時間に決まる値・ダイアログの文字の効果) でも変わる") {
    const Scene base = shown_at(everything(), 1.0);
    const PictureKey before = key_of(base);
    const auto changes = [&](const char* what, const std::function<void(Scene&)>& f) {
        CAPTURE(what);
        Scene s = base;
        f(s);
        CHECK_FALSE(key_of(s) == before);
    };
    const auto of = [](Scene& s, ObjectType type) -> Object& {
        for (Object& o : s.objects) {
            if (o.type == type) return o;
        }
        FAIL("無い");
        return s.objects.front();
    };
    const auto text = [&](Scene& s) -> Object& { return of(s, ObjectType::Text); };
    changes("霧の流れ", [](Scene& s) { s.fog.noise_moved.x += 1.0f; });
    changes("霧の変化", [](Scene& s) { s.fog.noise_turned += 1.0f; });
    changes("煙の流れ", [&](Scene& s) { of(s, ObjectType::Volume).volume.noise_moved.y += 1.0f; });
    changes("煙の変化", [&](Scene& s) { of(s, ObjectType::Volume).volume.noise_turned += 1.0f; });
    changes("粒の流れ", [&](Scene& s) { of(s, ObjectType::Motes).motes.flow_moved.z += 1.0f; });
    changes("粒のゆらぎ", [&](Scene& s) { of(s, ObjectType::Motes).motes.sway_turned += 1.0f; });
    changes("粒のまたたき", [&](Scene& s) { of(s, ObjectType::Motes).motes.twinkle_turned += 1.0f; });
    changes("出す範囲", [&](Scene& s) { text(s).in_range = false; });
    changes("ソロ", [&](Scene& s) { text(s).solo_hidden = true; });
    changes("側面の段", [&](Scene& s) { text(s).borders[0].steps.count = 2; });
    changes("グラデーション", [&](Scene& s) { text(s).effects.gradient.enabled = true; });
    changes("グラデーションの色", [&](Scene& s) { text(s).effects.gradient.stops[1].color.y = 0.3f; });
    changes("縁取りのグラデーション", [&](Scene& s) { text(s).effects.border_gradients[1].angle_deg = 20.0f; });
    changes("縁取りの発光", [&](Scene& s) { text(s).effects.border_glow[2] = 1.0f; });
    changes("発光", [&](Scene& s) { text(s).effects.glow.strength = 1.0f; });
    changes("溝", [&](Scene& s) { text(s).effects.grooves[1].count = 3; });
    changes("溝の底", [&](Scene& s) { text(s).effects.inlays[1].material.roughness = 0.9f; });
    changes("シャイン", [&](Scene& s) { text(s).effects.shine.position = 0.7f; });
    changes("模様", [&](Scene& s) { text(s).effects.patterns[0].scale = 3.0f; });
    changes("文字アニメ", [&](Scene& s) { text(s).effects.anim.progress = 0.5f; });
    changes("文字アニメの変形", [&](Scene& s) { text(s).effects.anim.params.transform.opacity = 0.5f; });
    changes("文字アニメのカーブ", [&](Scene& s) { text(s).effects.anim.params.custom_curve = {0.0f, 1.0f}; });
    REQUIRE_FALSE(base.objects.empty());
    Scene layered = base;
    REQUIRE_FALSE(text(layered).effects.anim.layers.empty());
    changes("重ねる文字アニメ", [&](Scene& s) { text(s).effects.anim.layers[0].progress += 0.25f; });
    changes("ディレイ", [&](Scene& s) { text(s).effects.anim.layers[0].by_rank.push_back({}); });
    changes("弧", [&](Scene& s) { text(s).effects.anim.layers[0].arc_params.bend_deg += 1.0f; });
    changes("自分の順番だけ (M2-83)", [&](Scene& s) { text(s).effects.anim.layers[0].only_ranks = {2}; });
    changes("文字の場所", [&](Scene& s) { text(s).text.offset.z += 1.0f; });
    changes("元の文字列の範囲", [&](Scene& s) { text(s).part = text3d::TextPart{{-10.0f, 0.0f, 0.0f}, {}, {1, 4}, {0, 1}, {0, 1}}; });
    changes("変形の範囲", [&](Scene& s) { text(s).deforms[0].range_hi.x += 5.0f; });
    changes("範囲", [&](Scene& s) { text(s).effects.anim.layers[0].range_params.offset += 0.1f; });
    changes("くり抜きのグループ", [&](Scene& s) { of(s, ObjectType::Shape).boolean = true; });
}

TEST_CASE("先読みの鍵: 文字分解の値でも変わる (M2-84)") {
    Scene base = shown_at(everything(), 1.0);
    const auto text = [](Scene& s) -> Object& {
        return *std::find_if(s.objects.begin(), s.objects.end(), [](const Object& o) { return o.type == ObjectType::Text && !o.effects.anim.layers.empty(); });
    };
    text(base).pieces.enabled = true;
    const PictureKey before = key_of(base);
    const auto changes = [&](const char* what, const std::function<void(Scene&)>& f) {
        CAPTURE(what);
        Scene s = base;
        f(s);
        CHECK_FALSE(key_of(s) == before);
    };
    changes("オン", [&](Scene& s) { text(s).pieces.enabled = false; });
    changes("順番", [&](Scene& s) { text(s).pieces.order = text3d::PieceOrder::Large; });
    changes("数え方", [&](Scene& s) { text(s).pieces.restart = true; });
    changes("中心", [&](Scene& s) { text(s).pieces.letter_pivot = true; });
    changes("縁取り", [&](Scene& s) { text(s).pieces.letter_borders = true; });
    changes("まとめる", [&](Scene& s) { text(s).pieces.merge = 5.0f; });
    changes("手直し", [&](Scene& s) { text(s).pieces.letters = {{0, {0, 0}}}; });
    changes("段の数え方", [&](Scene& s) { text(s).effects.anim.layers[0].delay_params.pieces.on = true; });
    changes("元の文字列のパーツ", [&](Scene& s) {
        text(s).part = text3d::TextPart{};
        text(s).part->pieces.count = 3;
    });
    // オフの間は、残っている設定を変えても同じ絵
    Scene off = base;
    text(off).pieces.enabled = false;
    const PictureKey plain = key_of(off);
    text(off).pieces.merge = 5.0f;
    CHECK(key_of(off) == plain);
}

TEST_CASE("先読みの鍵: 2 つ目の文字の効果でも変わる") {
    // 文字ごとに自分の効果で描く (M2-79)。どの文字の効果が変わっても、古い絵を出さない
    Scene s = shown_at(everything(), 1.0);
    const auto first = std::find_if(s.objects.begin(), s.objects.end(), [](const Object& o) { return o.type == ObjectType::Text; });
    REQUIRE(first != s.objects.end());
    Object second = *first;
    second.id = "text2";
    s.objects.push_back(second);
    const PictureKey before = key_of(s);
    const auto changes = [&](const char* what, const std::function<void(TextEffects&)>& f) {
        CAPTURE(what);
        Scene t = s;
        f(t.objects.back().effects);
        CHECK_FALSE(key_of(t) == before);
    };
    changes("グラデーション", [](TextEffects& e) { e.gradient.enabled = true; });
    changes("縁取りのグラデーション", [](TextEffects& e) { e.border_gradients[0].angle_deg = 20.0f; });
    changes("縁取りの発光", [](TextEffects& e) { e.border_glow[0] = 1.0f; });
    changes("発光", [](TextEffects& e) { e.glow.strength = 1.0f; });
    changes("溝", [](TextEffects& e) { e.grooves[1].count = 3; });
    changes("溝の底", [](TextEffects& e) { e.inlays[1].material.roughness = 0.9f; });
    changes("シャイン", [](TextEffects& e) { e.shine.position = 0.7f; });
    changes("模様", [](TextEffects& e) { e.patterns[0].scale = 3.0f; });
}

TEST_CASE("先読みの鍵: 見る側と外のものが変われば変わる") {
    const Scene scene = shown_at(everything(), 1.0);
    const Camera camera = *active_camera(scene);
    PictureInput base;
    base.scene = &scene;
    base.camera = &camera;
    base.width = 640;
    base.height = 360;
    base.frame = {16, 16, 600, 320};
    std::vector<PictureKey> seen{picture_key(base)};
    CHECK(picture_key(base) == seen[0]);
    const auto differs = [&](const PictureInput& in) {
        const PictureKey k = picture_key(in);
        for (const PictureKey& old : seen) CHECK_FALSE(k == old);
        seen.push_back(k);
    };
    const auto with = [&](const std::function<void(PictureInput&)>& f) {
        PictureInput in = base;
        f(in);
        differs(in);
    };
    with([](PictureInput& in) { in.width = 641; });
    with([](PictureInput& in) { in.height = 361; });
    with([](PictureInput& in) { in.frame.x = 32; });
    with([](PictureInput& in) { in.frame.height = 319; });
    with([](PictureInput& in) { in.framed = true; });
    with([](PictureInput& in) { in.uv_checker = true; });
    with([](PictureInput& in) { in.moving = true; });
    with([](PictureInput& in) { in.with_depth = true; });
    with([](PictureInput& in) { in.outside.a = 1; });
    with([](PictureInput& in) { in.outside.b = 1; });
    with([](PictureInput& in) { in.quality.msaa = 1; });
    with([](PictureInput& in) { in.quality.shadow_map = 1024; });
    with([](PictureInput& in) { in.quality.dof = DofQuality::Light; });
    with([](PictureInput& in) { in.quality.crystal = CrystalQuality::High; });
    with([](PictureInput& in) { in.quality.reflection = ReflectionQuality::High; });
    with([](PictureInput& in) { in.quality.fog = FogQuality::High; });
    for (float Camera::* const v : {&Camera::fov, &Camera::roll, &Camera::focus_depth}) {
        Camera c = camera;
        c.*v += 1.0f;
        with([&](PictureInput& in) { in.camera = &c; });
    }
    for (Vec3 Camera::* const v : {&Camera::position, &Camera::target}) {
        Camera c = camera;
        (c.*v).z += 1.0f;
        with([&](PictureInput& in) { in.camera = &c; });
    }
    Camera lens = camera;
    lens.f_stop += 1.0f;
    with([&](PictureInput& in) { in.camera = &lens; });

    // 外のファイル: 置き換えた・消えた・別の場所で見つかった・プロジェクトの場所・フォント
    const std::vector<OutsideFile> files{{"C:\\a.png", true, 100, 5}, {"C:\\b.glb", true, 200, 6}};
    const PictureKey outside = outside_key(files, "C:\\p.aup2", 1);
    CHECK(outside_key(files, "C:\\p.aup2", 1) == outside);
    for (const auto& f : std::vector<std::function<void(OutsideFile&)>>{[](OutsideFile& o) { o.write_time = 101; }, [](OutsideFile& o) { o.size = 7; },
                                                                        [](OutsideFile& o) { o.found = false; }, [](OutsideFile& o) { o.path = "D:\\a.png"; }}) {
        std::vector<OutsideFile> other = files;
        f(other[0]);
        CHECK_FALSE(outside_key(other, "C:\\p.aup2", 1) == outside);
    }
    CHECK_FALSE(outside_key(files, "C:\\q.aup2", 1) == outside);
    CHECK_FALSE(outside_key(files, "C:\\p.aup2", 2) == outside);
}

TEST_CASE("先読みの鍵: 3 秒のキーを直しても、値の変わらない 0〜2 秒のコマは残る") {
    Scene s = everything();
    s.animation.push_back(Track{"box1.position", {Key{0.0, {0, 0, 0}}, Key{2.0, {100, 0, 0}}, Key{3.0, {200, 0, 0}}}});
    Scene edited = s;
    edited.animation.back().keys[2].v = {300, 50, 0};
    int same = 0, different = 0;
    for (int f = 0; f <= 180; ++f) {
        const double t = f / 60.0;
        const bool equal = key_at(s, t) == key_at(edited, t);
        CAPTURE(f);
        CHECK(equal == (f <= 120));
        (equal ? same : different) += 1;
    }
    CHECK(same == 121);
    CHECK(different == 60);
    // 名前とロックを変えただけ・キーの無い所が続くコマも同じ
    Scene named = s;
    for (Object& o : named.objects) {
        o.name += "2";
        o.locked = true;
    }
    CHECK(key_at(named, 1.0) == key_at(s, 1.0));
    Scene still = make_default_stage(Settings{});
    add_shape(still, BasicShapeKind::Box);
    CHECK(key_at(still, 0.5) == key_at(still, 3.0));
}

TEST_CASE("先読みの鍵: 形を頼み直すのは、形に効く値が変わったときだけ") {
    const Scene base = shown_at(everything(), 1.0);
    const PictureKey before = shape_key(base, {});
    const auto same_after = [&](const std::function<void(Scene&)>& f) {
        Scene s = base;
        f(s);
        return shape_key(s, {}) == before;
    };
    const auto find = [](Scene& s, std::string_view id) -> Object& {
        for (Object& o : s.objects) {
            if (o.id == id) return o;
        }
        FAIL("無い");
        return s.objects.front();
    };
    CHECK(same_after([&](Scene& s) { find(s, "box1").transform.position.x = 50.0f; }));
    CHECK(same_after([&](Scene& s) { find(s, "text1").transform.rotation.y = 50.0f; }));
    CHECK(same_after([&](Scene& s) { s.materials[0].base_color.x = 0.2f; }));
    CHECK(same_after([&](Scene& s) { find(s, "text1").effects.anim.progress = 0.3f; }));
    CHECK_FALSE(same_after([&](Scene& s) { find(s, "text1").text.string = "え"; }));
    CHECK_FALSE(same_after([&](Scene& s) { find(s, "text1").deforms[0].amount = 10.0f; }));
    CHECK_FALSE(same_after([&](Scene& s) { find(s, "text1").borders[0].steps.count = 2; }));
    CHECK_FALSE(shape_key(base, PictureKey{1, 1}) == before);
    // くり抜き・合体に入っている形は、場所・表示でも作り直す。全体を動かすのと、入っていない形を動かすのでは変わらない
    Scene cut = base;
    Deformer d = make_deformer(DeformType::Boolean);
    d.id = "d9";
    d.object = "gem1";
    find(cut, "box1").deforms.push_back(d);
    find(cut, "gem1").parent = "box1";
    const PictureKey cut_before = shape_key(cut, {});
    Scene moved = cut;
    find(moved, "gem1").transform.position.x += 1.0f;
    CHECK_FALSE(shape_key(moved, {}) == cut_before);
    moved = cut;
    find(moved, "text1").transform.position.x += 1.0f;
    CHECK(shape_key(moved, {}) == cut_before);
    moved = cut;
    find(moved, "box1").transform.position.x += 1.0f;
    CHECK(shape_key(moved, {}) == cut_before);
    find(moved, "gem1").visible = false;
    CHECK_FALSE(shape_key(moved, {}) == cut_before);
    moved = cut;
    find(moved, "box1").visible = false;
    CHECK_FALSE(shape_key(moved, {}) == cut_before);
    Scene relief = base;
    relief.materials[0].relief = true;
    const PictureKey relief_before = shape_key(relief, {});
    relief.materials[0].height_scale += 0.01f;
    CHECK_FALSE(shape_key(relief, {}) == relief_before);
    // 高さの画像で彫る質感があれば、質感の値と割り当ても。場所は効かない
    Scene shifted = relief;
    find(shifted, "box1").transform.position.x += 1.0f;
    CHECK(shape_key(shifted, {}) == shape_key(relief, {}));
    find(shifted, "box1").materials.front = "other";
    CHECK_FALSE(shape_key(shifted, {}) == shape_key(relief, {}));
}

TEST_CASE("先読みの鍵: 混ぜ方は MurmurHash3 で、並びと長さの違いを区別する") {
    const auto of = [](std::initializer_list<std::uint64_t> words) {
        KeyHash h;
        for (const std::uint64_t w : words) h.word(w);
        return h.result();
    };
    const auto text = [](std::initializer_list<std::string_view> list) {
        KeyHash h;
        for (const std::string_view s : list) h.text(s);
        return h.result();
    };
    CHECK_FALSE(of({1, 2}) == of({2, 1}));
    CHECK_FALSE(of({1}) == of({1, 0}));
    CHECK_FALSE(of({}) == of({0}));
    CHECK_FALSE(text({"ab", "c"}) == text({"a", "bc"}));
    CHECK_FALSE(text({"12345678"}) == text({"123456789"}));
    std::set<std::pair<std::uint64_t, std::uint64_t>> seen;
    for (std::uint64_t i = 0; i < 20000; ++i) {
        const PictureKey k = of({i, i * 3});
        seen.insert({k.a, k.b});
        CHECK_FALSE((k.a == 0 && k.b == 0));
    }
    CHECK(seen.size() == 20000);
}
