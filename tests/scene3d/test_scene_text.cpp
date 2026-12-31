// シーンの文字 (M2-80、docs/m3-text.md の「PR 2」): ダイアログの文字と同じ見た目の値の、保存・キー・描く形
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/scene_text.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/text_style_fields.hpp"

using namespace scene3d;
using text3d::MaterialPreset;

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kNan = std::numeric_limits<float>::quiet_NaN();

// 値を、初めの値と違う物にする
struct Change {
    template <class T>
    void operator()(std::string_view, T& v) const {
        if constexpr (std::is_same_v<T, float>) v = v >= 1.0f ? v - 0.25f : v + 0.25f;
        else if constexpr (std::is_same_v<T, Vec3>) v = {v.x - 0.25f, v.y + 0.5f, v.z + 0.125f};
        else if constexpr (std::is_same_v<T, bool>) v = !v;
        else if constexpr (std::is_same_v<T, std::optional<MaterialPreset>>) v = MaterialPreset::Silver;
        else if constexpr (std::is_same_v<T, MaterialPreset>) v = MaterialPreset::ColorMetal;
        else if constexpr (std::is_enum_v<T>) v = v == static_cast<T>(1) ? static_cast<T>(0) : static_cast<T>(1);
        else v += 2;
    }
};

// 全部の値を初めの値から変えた文字
Object full_text(std::string id = "t1") {
    Object o;
    o.id = std::move(id);
    o.name = "文字";
    o.type = ObjectType::Text;
    o.text.string = "大当り<s80,Impact>777";
    o.text.font = "Meiryo";
    o.text.size = 180.0f;
    o.text.letter_spacing = 3.0f;
    o.bevel.width = o.bevel.depth = 5.0f;
    TextStyle& s = o.style;
    for_each_face_field(s, Change{});
    s.side_material = MaterialPreset::Chrome;
    for_each_gradient_field(s.gradient, Change{});
    s.gradient.count = 4;
    for (text3d::GradientStop& stop : s.gradient.stops) for_each_stop_field(stop, Change{});
    for_each_glow_field(s.glow, Change{});
    for_each_shine_field(s.shine, Change{});
    s.pattern_count = 2;
    for (PatternLook& p : s.patterns) for_each_pattern_field(p, Change{});
    s.patterns[1].type = text3d::PatternType::Hex;
    for_each_anim_field(s.anim, Change{});
    s.anim.easing = text3d::Easing::Custom;
    s.anim.custom_curve = {0.0f, 0.25f, 1.0f};
    for (int i = 0; i < 3; ++i) {
        Border b;
        b.width = 6.0f + static_cast<float>(i);
        b.step_back = 2.0f;
        b.thickness = 20.0f;
        b.bevel = 1.5f;
        if (i < 2) for_each_border_field(b.style, Change{});
        o.borders.push_back(b);
    }
    o.borders[1].style.split_depth = 100.0f;  // 底まで切る (本物の段差)
    return o;
}

Scene scene_with(std::vector<Object> texts) {
    Scene s = make_default_stage(Settings{});
    for (Object& o : texts) s.objects.push_back(std::move(o));
    return s;
}

const Object& at(const Scene& s, std::string_view id = "t1") {
    const Object* o = find_object(s, id);
    REQUIRE(o);
    return *o;
}
Object& edit(Scene& s, std::string_view id = "t1") { return const_cast<Object&>(at(s, id)); }

Scene reload(const Scene& s) {
    Scene back;
    const LoadResult r = parse_scene(write_scene_compact(s), back);
    REQUIRE(r.ok);
    for (const std::string& w : r.warnings) FAIL_CHECK(w);
    return back;
}

Scene drawn(const Scene& base, double time) {
    Scene shown = evaluate_frame(base, time);
    compose_scene_texts(shown, time);
    return shown;
}

// 描く値: 形の鍵・効果・面ごとの質感
std::string draw_values(const Scene& shown, std::string_view id) {
    const Object& o = at(shown, id);
    std::string out = final_shape_key(o) + text_effects_key(o.effects);
    const text3d::MeshMaterials m = object_materials(shown, o);
    const auto add = [&](const text3d::PbrMaterial& p) {
        for (const float f : {p.base_color.x, p.base_color.y, p.base_color.z, p.metallic, p.roughness, p.emission.x, p.emission.y, p.emission.z, p.transmission, p.ior,
                              p.dispersion, p.see_through, p.opacity, p.specular, p.refraction, p.thickness}) {
            out += std::to_string(f) + ",";
        }
    };
    const auto faces = [&](const text3d::FaceMaterials& f) {
        for (const auto* p : {&f.front, &f.bevel, &f.side, &f.back}) add(*p);
    };
    faces(m.text);
    for (std::size_t i = 0; i < o.borders.size(); ++i) faces(m.borders[i]);
    return out;
}

const json::Value* text_json(const json::Value& root, std::string_view id = "t1") {
    for (const json::Value& o : root.find("objects")->as_array()) {
        if (o.find("id")->as_string() == id) return &o;
    }
    return nullptr;
}

std::vector<std::string> keys_of(const json::Value& v) {
    std::vector<std::string> out;
    for (const json::Member& m : v.as_object()) out.push_back(m.key);
    return out;
}

}  // namespace

TEST_CASE("シーンの文字: 初めの値は書かない (前の版と同じデータのまま)") {
    Object o;
    o.id = "t1";
    o.type = ObjectType::Text;
    o.text.string = "3D";
    o.borders.resize(1);
    const json::Value root = scene_to_json(scene_with({o}));
    CHECK(root.find("format")->as_number() == 7);
    const json::Value* v = text_json(root);
    REQUIRE(v);
    CHECK(v->find("look") == nullptr);
    CHECK(keys_of(*v->find("text")) == std::vector<std::string>{"string", "font", "size", "depth", "letter_spacing", "line_spacing", "align"});
    CHECK(keys_of(v->find("borders")->as_array()[0]) == std::vector<std::string>{"width", "step_back", "thickness", "bevel", "bevel_profile", "material"});
    // 変えた値だけを書く
    o.style.glow.strength = 1.5f;
    o.borders[0].style.splits = 2;
    const json::Value changed = scene_to_json(scene_with({o}));
    v = text_json(changed);
    REQUIRE(v->find("look"));
    CHECK(json::write(*v->find("look"), 0) == json::write(json::parse(R"({"glow":{"strength":1.5}})"), 0));
    CHECK(keys_of(v->find("borders")->as_array()[0]).back() == "splits");
}

TEST_CASE("シーンの文字: 全部の値が、保存と読み込みで残る") {
    Object o = full_text();
    o.text.strings = {"二つ目", "三つ目\n改行"};
    o.text.string_index = 2.0f;
    const Scene s = scene_with({o});
    const Scene back = reload(s);
    CHECK(write_scene(back) == write_scene(s));
    const Object& b = at(back);
    CHECK(b.text.strings == o.text.strings);
    CHECK(b.text.string_index == 2.0f);
    // 表の値を 1 つずつ比べる
    std::vector<std::string> want, got;
    const auto collect = [](const Object& x, std::vector<std::string>& out) {
        const auto field = [&](std::string_view name, const auto& v) {
            using T = std::remove_cvref_t<decltype(v)>;
            std::string line(name);
            if constexpr (std::is_same_v<T, Vec3>) line += std::to_string(v.x) + "," + std::to_string(v.y) + "," + std::to_string(v.z);
            else if constexpr (std::is_same_v<T, std::optional<MaterialPreset>>) line += v ? std::to_string(static_cast<int>(*v)) : "-";
            else if constexpr (std::is_enum_v<T>) line += std::to_string(static_cast<int>(v));
            else line += std::to_string(v);
            out.push_back(line);
        };
        for_each_face_field(x.style, field);
        for_each_gradient_field(x.style.gradient, field);
        for (int i = 0; i < x.style.gradient.count; ++i) for_each_stop_field(x.style.gradient.stops[static_cast<std::size_t>(i)], field);
        for_each_glow_field(x.style.glow, field);
        for_each_shine_field(x.style.shine, field);
        for (int i = 0; i < x.style.pattern_count; ++i) for_each_pattern_field(x.style.patterns[static_cast<std::size_t>(i)], field);
        for_each_anim_field(x.style.anim, field);
        for (const Border& border : x.borders) for_each_border_field(border.style, field);
    };
    collect(o, want);
    collect(b, got);
    CHECK(want == got);
    CHECK(want.size() == 91);  // 値を足したら、ここと文書 (docs/scene-format.md) も直す
    CHECK(b.style.gradient.count == 4);
    CHECK(b.style.pattern_count == 2);
    CHECK(b.style.anim.custom_curve == o.style.anim.custom_curve);
    // 色 0・模様 0 も残る
    Scene none = s;
    edit(none).style.gradient.count = 0;
    edit(none).style.pattern_count = 0;
    none = reload(none);
    CHECK(at(none).style.gradient.count == 0);
    CHECK(at(none).style.pattern_count == 0);
}

TEST_CASE("シーンの文字: 知らない値・多すぎる値は、警告して読み飛ばす") {
    json::Value root = scene_to_json(scene_with({full_text()}));
    std::string text = json::write(root, 0);
    const auto swap = [&](std::string_view from, std::string_view to) {
        const std::size_t i = text.find(from);
        REQUIRE(i != std::string::npos);
        text.replace(i, from.size(), to);
    };
    swap("\"look\":{", "\"look\":{\"future\":1,");
    swap("\"front\":\"colorMetal\"", "\"front\":\"unobtainium\"");
    std::string stops = "\"stops\":[", patterns = "\"patterns\":[";
    for (int i = 0; i < 12; ++i) stops += "{\"color\":[1,0,0],\"position\":0.5},";
    for (int i = 0; i < 12; ++i) patterns += "{\"type\":\"dot\"},";
    swap("\"stops\":[", stops);
    swap("\"patterns\":[", patterns);
    Scene back;
    const LoadResult r = parse_scene(text, back);
    REQUIRE(r.ok);
    CHECK(r.warnings.size() >= 4);
    const TextStyle& s = at(back).style;
    CHECK(s.face_material == kUnassignedLook);
    CHECK(s.gradient.count == text3d::kMaxGradientStops);
    CHECK(s.pattern_count == text3d::kMaxSurfacePatterns);
    CHECK(s.patterns[0].type == text3d::PatternType::Dot);
    // 型の違う値・シーンの文字でない物の look でも落ちない
    for (const char* look : {"1", "[]", R"({"gradient":3,"glow":[],"shine":{"strength":"x","color":[1]},"patterns":{"a":1},"anim":{"curve":["a",1],"seed":-5}})"}) {
        for (const char* what : {R"("id":"t1","type":"text")", R"("id":"_text","type":"text")", R"("id":"b1","type":"shape")"}) {
            Scene odd;
            const std::string data = std::string(R"({"format":7,"objects":[{)") + what + R"(,"text":{"strings":[1,"b"],"string_index":"x"},"look":)" + look + "}]}";
            CAPTURE(data);
            CHECK(parse_scene(data, odd).ok);
            (void)drawn(odd, 1.0);
        }
    }
}

TEST_CASE("シーンの文字: 連続した値は全部キーを打てて、一覧に並ぶ") {
    const Scene s = scene_with({full_text()});
    const std::vector<std::string> listed = list_properties(s);
    const std::set<std::string> all(listed.begin(), listed.end());
    CHECK(all.size() == listed.size());
    int count = 0;
    const auto check = [&](const std::string& target, int dims, bool heavy) {
        CAPTURE(target);
        const PropertyInfo info = property_info(s, target);
        CHECK(info.dims == dims);
        CHECK(info.affects_shape == heavy);
        CHECK(all.contains(target));
        CHECK_FALSE(info.hold_only);
        ++count;
        // 値を書くと、その値だけが変わり、保存しても残る
        Scene moved = s;
        PropertyRef ref = find_property(moved, target);
        for (int i = 0; i < dims; ++i) *ref.components[static_cast<std::size_t>(i)] += 0.5f + static_cast<float>(i);
        CHECK_FALSE(write_scene_compact(moved) == write_scene_compact(s));
        CHECK(read_property(reload(moved), target) == read_property(moved, target));
    };
    const auto fields = [&](const std::string& prefix) {
        return [&, prefix](std::string_view name, const auto& v) {
            using T = std::remove_cvref_t<decltype(v)>;
            const std::string target = prefix + std::string(name);
            if constexpr (kTextFieldKeyable<T>) {
                check(target, std::is_same_v<T, float> ? 1 : 3, name == "split_width" || name == "split_depth" || name == "split_height");
            } else {
                CAPTURE(target);
                CHECK(property_info(s, target).dims == 0);
                CHECK_FALSE(all.contains(target));
            }
        };
    };
    const TextStyle& style = at(s).style;
    for_each_face_field(style, fields("t1.look."));
    for_each_gradient_field(style.gradient, fields("t1.look.gradient."));
    for (int i = 0; i < 4; ++i) for_each_stop_field(style.gradient.stops[0], fields("t1.look.gradient.stops." + std::to_string(i) + "."));
    for_each_glow_field(style.glow, fields("t1.look.glow."));
    for_each_shine_field(style.shine, fields("t1.look.shine."));
    for (int i = 0; i < 2; ++i) for_each_pattern_field(style.patterns[0], fields("t1.look.patterns." + std::to_string(i) + "."));
    for_each_anim_field(style.anim, fields("t1.look.anim."));
    for (int i = 0; i < 2; ++i) for_each_border_field(style.pattern_count ? at(s).borders[0].style : BorderStyle{}, fields("t1.borders." + std::to_string(i) + "."));
    for (const char* n : {"text.size", "text.depth", "text.letter_spacing", "text.line_spacing", "bevel.width", "bevel.depth", "borders.0.width", "borders.0.step_back",
                          "borders.0.thickness", "borders.2.bevel"}) {
        check(std::string("t1.") + n, 1, true);
    }
    CHECK(count == 64);  // 見た目 38・縁取り 8 × 2・形 10
    // オフの物は並べないが、キーは残る (探せる)
    CHECK_FALSE(all.contains("t1.borders.2.gradient_angle"));
    CHECK_FALSE(all.contains("t1.borders.2.split_width"));
    CHECK(property_info(s, "t1.borders.2.split_width").dims == 1);
    Scene off = s;
    edit(off).style.gradient.enabled = false;
    edit(off).style.anim.enabled = false;
    for (const std::string& t : list_properties(off)) {
        CHECK(t.find("look.gradient") == std::string::npos);
        CHECK(t.find("look.anim") == std::string::npos);
    }
    CHECK(property_info(off, "t1.look.gradient.angle").dims == 1);
    // 無い番号・壊れた名前
    for (const char* n : {"look.gradient.stops.4.color", "look.gradient.stops..color", "look.gradient.stops.99999999999.color", "look.patterns.2.scale", "look.patterns.x.scale",
                          "look.", "look.glow", "borders.3.glow", "borders..glow", "borders.0", "borders.0.", "borders.0.steps"}) {
        CAPTURE(n);
        CHECK(property_info(s, std::string("t1.") + n).dims == 0);
    }
}

TEST_CASE("シーンの文字: ダイアログの文字 (_text) と、ほかの種類には、新しい値が無い") {
    Scene s = scene_with({full_text(), full_text("x1")});
    edit(s, "x1").type = ObjectType::Extrude;
    add_dialog_text(s);
    edit(s, kTextObjectId).borders.resize(2);
    edit(s, kTextObjectId).style = full_text().style;
    for (const std::string& id : {std::string(kTextObjectId), std::string("x1")}) {
        for (const char* n : {".look.color", ".look.glow.strength", ".text.string", ".borders.0.step_back", ".borders.0.glow"}) CHECK(property_info(s, id + n).dims == 0);
        for (const std::string& t : list_properties(s)) {
            if (t.starts_with(id + ".")) CHECK(t.find(".look.") == std::string::npos);
        }
    }
    const json::Value root = scene_to_json(s);
    for (const std::string& id : {std::string(kTextObjectId), std::string("x1")}) {
        const std::string text = json::write(*text_json(root, id));
        for (const char* key : {"\"look\"", "\"splits\"", "\"strings\""}) CHECK(text.find(key) == std::string::npos);
    }
}

TEST_CASE("シーンの文字: キーで動かした値が描く値になり、元のシーンは変わらない") {
    Object o = full_text();
    o.style.anim.enabled = false;
    Scene s = scene_with({o});
    const float one[] = {1.0f}, three[] = {3.0f};
    REQUIRE(set_key(s, "t1.look.glow.strength", 0.0, one, 0.001) >= 0);
    REQUIRE(set_key(s, "t1.look.glow.strength", 2.0, three, 0.001) >= 0);
    REQUIRE(set_key(s, "t1.borders.1.split_height", 0.0, one, 0.001) >= 0);
    REQUIRE(set_key(s, "t1.borders.1.split_height", 2.0, three, 0.001) >= 0);
    s = reload(s);
    const std::string before = write_scene(s);
    // 順に・逆に・飛び飛びに描いても、同じ時間は同じ値
    std::vector<std::string> shown;
    for (const double t : {0.0, 0.5, 1.0, 1.5, 2.0}) shown.push_back(draw_values(drawn(s, t), "t1"));
    CHECK(std::set<std::string>(shown.begin(), shown.end()).size() == shown.size());
    CHECK(draw_values(drawn(s, 1.5), "t1") == shown[3]);
    CHECK(draw_values(drawn(s, 0.0), "t1") == shown[0]);
    CHECK(draw_values(drawn(s, 1.0), "t1") == shown[2]);
    CHECK(at(drawn(s, 1.0)).effects.glow.strength == doctest::Approx(2.0f));
    CHECK(at(drawn(s, 1.0)).borders[1].steps.height == doctest::Approx(2.0f));
    CHECK(write_scene(s) == before);
}

TEST_CASE("シーンの文字: 選ぶだけ・見るだけではシーンデータが変わらず、値を変えるとキーが増える") {
    Object o = full_text();
    o.text.strings = {"二つ目"};
    Scene s = scene_with({o, full_text("t2")});
    const float a[] = {10.0f}, b[] = {50.0f}, zero[] = {0.0f}, one[] = {1.0f};
    set_key(s, "t1.look.gradient.angle", 0.0, a, 0.001);
    set_key(s, "t1.look.gradient.angle", 2.0, b, 0.001);
    set_key(s, "t1.text.string", 0.0, zero, 0.001);
    set_key(s, "t1.text.string", 1.0, one, 0.001);
    s.controls.push_back({"k1", "動き", 5.0f, 0.0f, 10.0f, {{"t2.look.shine.width", 0, 2.0f, 0.0f}}});
    s = reload(s);
    const Scene seen = evaluate(s, 1.0);
    CHECK(write_scene(apply_edit(s, seen, seen, 1.0, 0.001)) == write_scene(s));
    // 別の値を変えても、キーのある値・コントロールの値・文字列は元のまま
    Scene after = seen;
    edit(after).style.glow.strength = 9.0f;
    const Scene glowed = apply_edit(s, seen, after, 1.0, 0.001);
    Scene want = s;
    edit(want).style.glow.strength = 9.0f;
    CHECK(write_scene(glowed) == write_scene(want));
    // キーのある値を変えると、その時間のキーになる
    after = seen;
    edit(after).style.gradient.angle = 33.0f;
    const Scene keyed = apply_edit(s, seen, after, 1.0, 0.001);
    REQUIRE(find_track(keyed, "t1.look.gradient.angle")->keys.size() == 3);
    CHECK(find_track(keyed, "t1.look.gradient.angle")->keys[1].v[0] == 33.0f);
    CHECK(at(keyed).style.gradient.angle == at(s).style.gradient.angle);
    // グラデーションをオフにすると一覧には並ばないが、キーと元の値は残る
    after = seen;
    edit(after).style.gradient.enabled = false;
    const Scene off = apply_edit(s, seen, after, 1.0, 0.001);
    CHECK(find_track(off, "t1.look.gradient.angle")->keys.size() == 2);
    CHECK(at(off).style.gradient.angle == at(s).style.gradient.angle);
}

TEST_CASE("シーンの文字: 文字列のキーは「止める」だけで、時間で切り替わる") {
    Object o = full_text();
    o.style.anim.enabled = false;
    o.text.string = "リーチ";
    Scene s = scene_with({o});
    CHECK(property_info(s, "t1.text.string").hold_only);
    CHECK(property_info(s, "t1.text.string").affects_shape);
    CHECK(set_text_string_key(s, "t1", 0.0, "リーチ", 0.001) == 0);
    CHECK(at(s).text.strings.empty());  // 同じ文字列は足さない
    CHECK(set_text_string_key(s, "t1", 1.0, "大当り", 0.001) == 1);
    CHECK(set_text_string_key(s, "t1", 2.0, "リーチ", 0.001) == 2);
    CHECK(at(s).text.strings == std::vector<std::string>{"大当り"});
    CHECK(set_text_string_key(s, "t1", 2.0, "確変", 0.001) == 2);  // 0 番はほかのキーが使うので、足す
    CHECK(at(s).text.strings == std::vector<std::string>{"大当り", "確変"});
    CHECK(set_text_string_key(s, "t1", 2.0, "激熱", 0.001) == 2);  // そのキーだけが使う番号は書き換える
    CHECK(at(s).text.strings == std::vector<std::string>{"大当り", "激熱"});
    CHECK(at(s).text.string == "リーチ");
    for (const Key& k : find_track(s, "t1.text.string")->keys) CHECK(k.ease == Ease::Hold);
    const auto text_at = [](const Scene& x, double t) { return at(drawn(x, t)).text.string; };
    const auto check = [&](const Scene& x) {
        for (const double t : {2.5, 0.0, 1.0, 0.999, 1.5, 2.0, -1.0}) {
            CAPTURE(t);
            CHECK(text_at(x, t) == (t >= 2.0 ? "激熱" : t >= 1.0 ? "大当り" : "リーチ"));
        }
    };
    check(s);
    check(reload(s));
    // 手で書いた「直線」のキーでも、間の番号にならない
    for (Track& t : s.animation) {
        for (Key& k : t.keys) k.ease = Ease::Linear;
    }
    check(s);
    const Scene back = reload(s);
    for (const Key& k : find_track(back, "t1.text.string")->keys) CHECK(k.ease == Ease::Hold);
    // 前のキーが別の動き方でも「止める」
    const float two[] = {2.0f};
    const int added = set_key(s, "t1.text.string", 3.0, two, 0.001);
    CHECK(find_track(s, "t1.text.string")->keys[static_cast<std::size_t>(added)].ease == Ease::Hold);
    // 失敗: 無い id・ダイアログの文字・時間でない
    CHECK(set_text_string_key(s, "nothing", 0.0, "x", 0.001) == -1);
    CHECK(set_text_string_key(s, kTextObjectId, 0.0, "x", 0.001) == -1);
    CHECK(set_text_string_key(s, "t1", std::nan(""), "x", 0.001) == -1);
    // 番号の範囲の外・数でない値
    TextShape t;
    t.string = "a";
    t.strings = {"b", "c"};
    for (const auto& [index, want] : std::initializer_list<std::pair<float, const char*>>{{-3.0f, "a"}, {0.4f, "a"}, {1.0f, "b"}, {2.0f, "c"}, {99.0f, "c"}, {kNan, "a"}, {kInf, "a"}}) {
        CHECK(text_string(t, index) == want);
    }
}

TEST_CASE("シーンの文字: 画面で文字列を書き換えると、その時間のキーだけが変わる (M2-82)") {
    Object o = full_text();
    o.style.anim.enabled = false;
    o.text.string = "リーチ";
    Scene s = scene_with({o});
    // 画面の編集 1 回 (time の文字列を string にする)
    const auto type_in = [](const Scene& base, double time, const char* string) {
        const Scene seen = evaluate(base, time);
        Scene after = seen;
        shown_text_string(edit(after).text) = string;
        return apply_edit(base, seen, after, time, 0.001);
    };
    // キーが無ければ、文字列をそのまま変える
    s = type_in(s, 1.0, "激熱");
    CHECK(at(s).text.string == "激熱");
    CHECK(at(s).text.strings.empty());
    CHECK(s.animation.empty());
    // キーがあれば、その時間のキーの文字列だけ (同じ番号を使うほかのキーは変わらない)
    set_text_string_key(s, "t1", 0.0, "激熱", 0.001);
    set_text_string_key(s, "t1", 1.0, "大当り", 0.001);
    set_text_string_key(s, "t1", 2.0, "激熱", 0.001);
    const auto strings = [](const Scene& x) {
        std::string out;
        for (const double t : {0.0, 1.0, 1.5, 2.0}) out += at(drawn(x, t)).text.string + "/";
        return out;
    };
    CHECK(strings(s) == "激熱/大当り/大当り/激熱/");
    const Scene same = type_in(s, 1.5, "大当り");  // 変えていない
    CHECK(write_scene(same) == write_scene(s));
    CHECK(strings(type_in(s, 2.0, "確変")) == "激熱/大当り/大当り/確変/");
    CHECK(strings(type_in(s, 1.0, "1 行目\n2 行目")) == "激熱/1 行目\n2 行目/1 行目\n2 行目/激熱/");
    const Scene added = type_in(s, 1.5, "確変");  // キーの無い時間は、キーが増える
    CHECK(strings(added) == "激熱/大当り/確変/激熱/");
    CHECK(find_track(added, "t1.text.string")->keys.size() == 4);
    // 1 文字ずつ打っても、文字列の一覧は増え続けない
    Scene typed = s;
    for (const char* step : {"確", "確変", "確変中"}) typed = type_in(typed, 1.5, step);
    CHECK(strings(typed) == "激熱/大当り/確変中/激熱/");
    CHECK(at(typed).text.strings.size() == at(added).text.strings.size());
    CHECK(strings(reload(typed)) == strings(typed));
}

TEST_CASE("シーンの文字: 見た目だけを入れる (文字列・キーの一覧は変えない。M2-82)") {
    Object o = full_text();
    o.text.string = "一";
    o.text.strings = {"二", "三"};
    TextLook look = text_look_of(full_text("t2"));
    look.text.string = "別";
    look.text.size = 55.0f;
    look.border_count = 1;
    set_text_look_values(o, look);
    CHECK(o.text.string == "一");
    CHECK(o.text.strings == std::vector<std::string>{"二", "三"});
    CHECK(o.text.size == 55.0f);
    CHECK(o.borders.size() == 1);
    // 読んで、変えずに入れ直しても、1 つの値も変わらない (変わると、キーのある値に余計なキーが付く)
    for (Object same : {full_text(), Object{}}) {
        same.id = "t1";
        same.type = ObjectType::Text;
        same.style.color = {0.1f, 0.2f, 0.3f};
        same.borders.resize(2);  // 質感を決めていない (文字と同じ) 縁取りも
        same.borders[0].width = 0.1f;
        const Scene before = scene_with({same});
        set_text_look_values(same, text_look_of(same));
        CHECK(write_scene(scene_with({same})) == write_scene(before));
    }
    o.text.string_index = 2.0f;
    shown_text_string(o.text) = "参";
    CHECK(o.text.strings == std::vector<std::string>{"二", "参"});
    o.text.string_index = 0.0f;
    shown_text_string(o.text) = "壱";
    CHECK(o.text.string == "壱");
}

TEST_CASE("シーンの文字: 画面から足す (いくつでも。M2-82)") {
    Scene s;
    const TextLook look = text_look_of(full_text());
    const std::string a = add_text(s, look), b = add_text(s, look);
    CHECK(a != b);
    REQUIRE(s.objects.size() == 2);
    CHECK(s.objects.back().id == b);
    for (const Object& o : s.objects) {
        CHECK(is_scene_text(o));
        CHECK(o.name == "3Dテキスト");
        CHECK(o.text.string == look.text.string);
        CHECK(o.borders.size() == 3);
    }
    CHECK(add_dialog_text(s));  // ダイアログの文字も一緒に置ける
    CHECK(write_scene(reload(s)) == write_scene(s));
}

TEST_CASE("シーンの文字: グラデーションの色を増やす・消すと、キーとコントロールも付いて動く (M2-82)") {
    Object o = full_text();
    TextGradientLook& g = o.style.gradient;
    g.count = 3;
    g.stops[0] = {{1.0f, 0.0f, 0.0f}, 0.0f};
    g.stops[1] = {{0.0f, 0.0f, 1.0f}, 1.0f};
    g.stops[2] = {{0.0f, 1.0f, 0.0f}, 0.25f};
    Scene s = scene_with({o});
    const auto positions = [](const Scene& x) {
        std::vector<float> out;
        const TextGradientLook& v = at(x).style.gradient;
        for (int i = 0; i < v.count; ++i) out.push_back(v.stops[static_cast<std::size_t>(i)].position);
        return out;
    };
    CHECK(add_gradient_stop(s, "t1"));
    CHECK(positions(s) == std::vector<float>{0.0f, 1.0f, 0.25f, 0.625f});  // 一番空いている 0.25〜1 の真ん中
    const Vec3 mixed = at(s).style.gradient.stops[3].color;
    CHECK(std::vector<float>{mixed.x, mixed.y, mixed.z} == std::vector<float>{0.0f, 0.5f, 0.5f});
    for (int i = 0; i < 4; ++i) CHECK(add_gradient_stop(s, "t1"));
    CHECK_FALSE(add_gradient_stop(s, "t1"));  // 8 つまで
    CHECK(positions(s).size() == static_cast<std::size_t>(text3d::kMaxGradientStops));

    s = scene_with({o});
    const auto key = [&](const char* name, double time) { return set_key(s, std::string("t1.look.gradient.") + name, time, read_property(s, std::string("t1.look.gradient.") + name), 0.001); };
    for (const char* name : {"stops.0.position", "stops.1.position", "stops.2.position", "stops.2.color", "angle"}) REQUIRE(key(name, 1.0) >= 0);
    s.controls.push_back({"k1", "場所", 1.0f, 0.0f, 1.0f, {{"t1.look.gradient.stops.1.color", 0, 1.0f, 0.0f}, {"t1.look.gradient.stops.2.color", 1, 1.0f, 0.0f}}});
    CHECK(remove_gradient_stop(s, "t1", 1));
    CHECK(positions(s) == std::vector<float>{0.0f, 0.25f});
    std::set<std::string> targets;
    for (const Track& t : s.animation) targets.insert(t.target);
    CHECK(targets == std::set<std::string>{"t1.look.gradient.stops.0.position", "t1.look.gradient.stops.1.position", "t1.look.gradient.stops.1.color",
                                           "t1.look.gradient.angle"});
    CHECK(find_track(s, "t1.look.gradient.stops.1.position")->keys[0].v[0] == 0.25f);
    REQUIRE(s.controls[0].bindings.size() == 1);
    CHECK(s.controls[0].bindings[0].target == "t1.look.gradient.stops.1.color");
    CHECK_FALSE(remove_gradient_stop(s, "t1", 2));  // 無い番号
    CHECK(remove_gradient_stop(s, "t1", 0));
    CHECK_FALSE(remove_gradient_stop(s, "t1", 0));  // 最後の 1 つ
    CHECK(add_gradient_stop(s, "t1"));               // 1 つだけなら、遠い方の端
    CHECK(positions(s) == std::vector<float>{0.25f, 1.0f});
    CHECK_FALSE(add_gradient_stop(s, "nothing"));
}

TEST_CASE("シーンの文字: コントロールで動かす文字列の番号は、使い回さない") {
    Object o = full_text();
    o.text.string = "一";
    o.text.strings = {"二"};
    Scene s = scene_with({o});
    s.controls.push_back({"k1", "番号", 1.0f, 0.0f, 1.0f, {{"t1.text.string", 0, 1.0f, 0.0f}}});
    CHECK(at(drawn(s, 0.0)).text.string == "二");
    CHECK(set_text_string_key(s, "t1", 0.0, "三", 0.001) == 0);
    CHECK(at(s).text.string == "一");
    CHECK(at(s).text.strings == std::vector<std::string>{"二", "三"});
}

TEST_CASE("シーンの文字: 同じ値のダイアログの文字と、同じ描く値になる") {
    Object o = full_text();
    o.style.shine.duration = 2.0f;
    for (const float duration : {1.5f, -1.5f}) {
        for (const double time : {0.0, 0.4, 1.0, 1.9, 2.0}) {
            CAPTURE(duration);
            CAPTURE(time);
            o.style.anim.duration = duration;
            Scene s = scene_with({o});
            s.settings.duration = 2.0;
            // ダイアログの文字: 項目の値から、本体のオブジェクトの時間と長さで
            TextLook look = text_look_of(o);
            resolve_shine_time(look, time);
            resolve_text_anim(look, time, 2.0);
            Scene stage = s;
            add_dialog_text(stage);
            const Scene dialog = compose_text_scene(evaluate_frame(stage, time), look);
            const Scene scene = drawn(s, time);
            CHECK(draw_values(scene, "t1") == draw_values(dialog, kTextObjectId));
            CHECK(at(scene).borders[1].steps.count == at(dialog, kTextObjectId).borders[1].steps.count);
            CHECK(at(scene).borders[1].steps.count > 0);
        }
    }
    // 項目の値 → シーンの文字 → 項目の値 (変換で使う)
    Object copy;
    copy.id = "t2";
    copy.type = ObjectType::Text;
    copy.text.strings = {"残らない"};
    copy.transform.pivot = {1, 2, 3};
    set_text_look(copy, text_look_of(o));
    CHECK(copy.text.strings.empty());
    CHECK(copy.transform.pivot.y == 2.0f);
    Object same = o;
    same.id = "t2";
    same.name.clear();
    same.transform.pivot = {1, 2, 3};
    CHECK(json::write(*text_json(scene_to_json(scene_with({copy})), "t2")) == json::write(*text_json(scene_to_json(scene_with({same})), "t2")));
}

TEST_CASE("シーンの文字: 新しい値を使わない文字は、前と同じ描く値") {
    Scene s = make_default_scene(Settings{});  // 金の質感を割り当てた文字
    std::string id;
    for (const Object& o : s.objects) {
        if (is_scene_text(o)) id = o.id;
    }
    REQUIRE_FALSE(id.empty());
    Material silver = make_preset_material("m_silver", MaterialPreset::Silver, 1.0f, {1, 1, 1}, {});
    s.materials.push_back(silver);
    const std::string gold = at(s, id).materials.front;
    REQUIRE_FALSE(gold.empty());
    // front・bevel・side・back・縁取りの、割り当ての組み合わせ
    for (int bits = 0; bits < 64; ++bits) {
        CAPTURE(bits);
        Object& o = edit(s, id);
        o.materials = {bits & 1 ? gold : "", bits & 2 ? "m_silver" : "", bits & 4 ? "m_silver" : "", bits & 8 ? gold : ""};
        o.borders.assign(2, Border{});
        o.borders[0].width = o.borders[1].width = 5.0f;
        if (bits & 16) o.borders[0].material = "m_silver";
        if (bits & 32) o.borders[1].material = "消えた質感";
        Scene before = evaluate_frame(s, 0.0);
        CHECK(draw_values(drawn(s, 0.0), id) == draw_values(before, id));
    }
}

TEST_CASE("シーンの文字: 何度組み立てても同じで、使う質感だけを足す") {
    Object plain = full_text("t2");
    plain.style = {};
    plain.borders.clear();
    plain.materials.front = "m1";
    Scene s = scene_with({full_text(), plain});
    Material m;
    m.id = "m1";
    s.materials.push_back(m);
    const Scene once = drawn(s, 0.7);
    Scene twice = once;
    compose_scene_texts(twice, 0.7);
    CHECK(twice.materials.size() == once.materials.size());
    CHECK(draw_values(twice, "t1") == draw_values(once, "t1"));
    CHECK(draw_values(twice, "t2") == draw_values(once, "t2"));
    std::vector<std::string> ids;
    for (const Material& x : once.materials) {
        if (x.id.starts_with(kSceneTextMaterialPrefix)) ids.push_back(x.id);
        if (x.id.starts_with(kSceneTextMaterialPrefix)) CHECK(is_reserved_material(x.id));
    }
    // t2 は割り当てた質感だけ、t1 の 3 本目の縁取りは文字と同じ
    CHECK(ids == std::vector<std::string>{"_look_t1_front", "_look_t1_side", "_look_t1_border1", "_look_t1_border2"});
    CHECK(at(once).borders[2].material == "_look_t1_front");
    CHECK(at(once, "t2").materials.side == "m1");
}

TEST_CASE("シーンの文字: 設定の違う 20 個で、効果が混ざらない") {
    std::vector<Object> texts;
    std::vector<std::string> alone;
    for (int i = 0; i < 20; ++i) {
        Object o = full_text("t" + std::to_string(i));
        const float v = static_cast<float>(i);
        o.style.glow.strength = v;
        o.style.color = {v / 20.0f, 0.5f, 1.0f - v / 20.0f};
        o.style.gradient.enabled = i % 2 == 0;
        o.style.gradient.angle = v * 10.0f;
        o.style.pattern_count = i % 5;
        o.borders.resize(static_cast<std::size_t>(i % 4));
        for (Border& b : o.borders) b.style.splits = i % 3;
        o.time_in = v * 0.1f;
        alone.push_back(draw_values(drawn(scene_with({o}), 2.0), o.id));
        texts.push_back(std::move(o));
    }
    const Scene all = drawn(scene_with(texts), 2.0);
    for (int i = 0; i < 20; ++i) CHECK(draw_values(all, "t" + std::to_string(i)) == alone[static_cast<std::size_t>(i)]);
    CHECK(std::set<std::string>(alone.begin(), alone.end()).size() == 20);
}

TEST_CASE("シーンの文字: 同じ文字が 100 個あっても、形は 1 つ") {
    std::vector<Object> texts;
    for (int i = 0; i < 100; ++i) {
        Object o = full_text("t" + std::to_string(i));
        o.style.glow.strength = static_cast<float>(i);  // 形に効かない値は違ってよい
        o.transform.position.x = static_cast<float>(i) * 10.0f;
        o.time_in = static_cast<float>(i) * 0.01f;
        texts.push_back(std::move(o));
    }
    std::set<std::string> keys;
    const Scene shown = drawn(scene_with(texts), 1.0);
    for (const Object& o : shown.objects) {
        if (is_scene_text(o)) keys.insert(final_shape_key(o));
    }
    CHECK(keys.size() == 1);
}

TEST_CASE("シーンの文字: シャインと文字アニメの時間は、出す範囲から測る") {
    Object o = full_text();
    o.time_in = 2.0f;
    o.time_out = 6.0f;
    o.style.shine.duration = 2.0f;
    o.style.shine.delay = 0.5f;
    o.style.shine.interval = 0.0f;
    o.style.anim.duration = 1.0f;
    o.style.anim.timing = 0.0f;
    Scene s = scene_with({o});
    const auto shine = [&](double t) { return at(drawn(s, t)).effects.shine.position; };
    const auto anim = [&](double t) { return at(drawn(s, t)).effects.anim; };
    CHECK(shine(2.0) == doctest::Approx(0.0f));
    CHECK(shine(3.5) == doctest::Approx(0.5f));
    CHECK(shine(4.5) == doctest::Approx(1.0f));
    CHECK(anim(2.0).progress == doctest::Approx(0.0f));
    CHECK(anim(2.25).progress == doctest::Approx(0.25f));
    CHECK(anim(3.0).progress == doctest::Approx(1.0f));
    // 退場は、出す範囲の終わりで動き終わる
    edit(s).style.anim.duration = -1.0f;
    CHECK(anim(5.0).progress == doctest::Approx(0.0f));
    CHECK(anim(5.75).progress == doctest::Approx(0.75f));
    CHECK(anim(5.75).params.direction == text3d::AnimDirection::Out);
    // 終わりを決めていなければ、シーンの長さまで。それも無ければ、退場は始まらない
    edit(s).time_out = -1.0f;
    s.settings.duration = 10.0;
    CHECK(anim(9.5).progress == doctest::Approx(0.5f));
    s.settings.duration = 0.0;
    for (const double t : {2.0, 5.5, 9.5, 1.0e6}) CHECK(anim(t).progress == 0.0f);
    // 数でない時間でも落ちない
    const TextTime odd = scene_text_time(at(s), std::nan(""), std::nan(""));
    CHECK(std::isinf(odd.length));
    edit(s).time_in = kNan;
    (void)drawn(s, std::nan(""));
}

TEST_CASE("シーンの文字: 複製・コピーと貼り付け・分割") {
    Object o = full_text();
    o.text.strings = {"二つ目"};
    o.time_in = 1.0f;
    o.time_out = 5.0f;
    o.style.shine.duration = 1.5f;
    o.style.shine.interval = 0.0f;
    o.style.anim.duration = 3.0f;
    o.style.anim.timing = 0.5f;
    Scene s = scene_with({o});
    const float zero[] = {0.0f}, one[] = {1.0f}, nine[] = {9.0f};
    set_key(s, "t1.text.string", 1.0, zero, 0.001);
    set_key(s, "t1.text.string", 3.0, one, 0.001);
    set_key(s, "t1.look.glow.strength", 1.0, one, 0.001);
    set_key(s, "t1.look.glow.strength", 4.0, nine, 0.001);
    // 複製・貼り付け: 値もキーも写る
    Scene d = s;
    const std::string copy = duplicate_object(d, "t1");
    REQUIRE_FALSE(copy.empty());
    const std::vector<std::string> one_id{"t1"};
    const std::vector<std::string> pasted = paste_objects(d, copy_objects(s, one_id));
    REQUIRE(pasted.size() == 1);
    for (const double t : {1.0, 2.0, 3.5}) {
        const Scene shown = drawn(d, t);
        CHECK(draw_values(shown, copy) == draw_values(shown, "t1"));
        CHECK(draw_values(shown, pasted[0]) == draw_values(shown, "t1"));
    }
    // 分割: 分ける前と同じ絵が続く (登場も退場も、出す範囲から測る値はずらす)
    for (const float duration : {3.0f, -3.0f}) {
        for (const bool open_end : {false, true}) {
            for (const bool keyed : {false, true}) {
                CAPTURE(duration);
                CAPTURE(open_end);
                CAPTURE(keyed);
                Scene whole = s;
                edit(whole).style.anim.duration = duration;
                if (open_end) edit(whole).time_out = -1.0f;
                whole.settings.duration = 6.0;
                if (keyed) {
                    set_key(whole, "t1.look.anim.timing", 1.0, zero, 0.001);
                    set_key(whole, "t1.look.anim.timing", 5.0, one, 0.001);
                }
                Scene cut = whole;
                const std::string back = split_object(cut, "t1", 2.5);
                REQUIRE_FALSE(back.empty());
                for (const double t : {1.0, 1.7, 2.4, 2.6, 3.0, 4.2, 4.9}) {
                    CAPTURE(t);
                    const Scene a = drawn(whole, t), b = drawn(cut, t);
                    const Object& before = at(a);
                    const Object& after = at(b, t < 2.5 ? std::string_view("t1") : std::string_view(back));
                    CHECK(after.in_range);
                    CHECK(after.text.string == before.text.string);
                    CHECK(after.effects.shine.position == doctest::Approx(before.effects.shine.position).epsilon(0.001));
                    CHECK(after.effects.anim.progress == doctest::Approx(before.effects.anim.progress).epsilon(0.001));
                    CHECK(after.effects.glow.strength == doctest::Approx(before.effects.glow.strength).epsilon(0.001));
                }
            }
        }
    }
}

TEST_CASE("シーンの文字: 使うフォントの名前") {
    Object o = full_text();
    o.text.strings = {"<s,Arial>a", "<s40,Meiryo>b", "<s40>c"};
    Object none = full_text("t2");
    none.text.string = "x";
    none.text.font.clear();
    Scene s = scene_with({o, none});
    add_dialog_text(s);
    edit(s, kTextObjectId).text.font = "ダイアログ";
    CHECK(scene_text_fonts(s) == std::vector<std::string>{"Meiryo", "Impact", "Arial"});
}
