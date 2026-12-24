// 質感の総点検 (M1-10): 質感の全部の項目 × 保存・描画・キー・複製・コピー・プリセット、
// 質感を持てる全部の形 × 割り当て・保存・描画・複製・Undo。
// Material・TextureSlot・PbrMaterial に項目を足すと、下の構造化束縛の数が合わずコンパイルできなくなる。
// そのときは束縛に名前を足し、kFields にも 1 行足す (保存・描画・キーのつなぎ忘れをここで見つける)
#include <doctest.h>

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/history.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/model.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/user_preset.hpp"

using namespace scene3d;

namespace {

struct Field {
    const char* name;                 // テストの表示と、キーの名前 (key が true のとき)
    bool key;                         // キーを打てるか (数値・色)
    std::function<void(Material&)> set;  // base() と違う値にする
    ShaderType shader = ShaderType::Standard;  // この種類のときだけ効く値
};

// 全部のスロットに画像があり、切り抜きで、ほかは既定値の質感 (強さ・しきい値などが全部効く状態)
Material base(ShaderType shader = ShaderType::Standard) {
    Material m;
    m.shader = shader;
    m.id = "m1";
    m.name = "点検";
    m.alpha_mode = AlphaMode::Mask;
    for (std::size_t i = 0; i < m.textures.size(); ++i) m.textures[i].file.path = "t" + std::to_string(i) + ".png";
    return m;
}

const std::vector<Field>& fields() {
    static const std::vector<Field> list = [] {
        std::vector<Field> f = {
            {"base_color", true, [](Material& m) { m.base_color = {0.1f, 0.2f, 0.3f}; }},
            {"opacity", true, [](Material& m) { m.opacity = 0.6f; }},
            {"metallic", true, [](Material& m) { m.metallic = 0.3f; }},
            {"roughness", true, [](Material& m) { m.roughness = 0.7f; }},
            {"specular", true, [](Material& m) { m.specular = 0.4f; }},
            {"ior", true, [](Material& m) { m.ior = 1.9f; }},
            {"occlusion", true, [](Material& m) { m.occlusion = 0.35f; }},
            {"normal_scale", true, [](Material& m) { m.normal_scale = 2.5f; }},
            {"height_scale", true, [](Material& m) { m.height_scale = 0.12f; }},
            {"relief", false, [](Material& m) { m.relief = true; }},
            {"transmission", true, [](Material& m) { m.transmission = 0.8f; }},
            {"refraction", true, [](Material& m) { m.refraction = 0.45f; }},
            {"dispersion", true, [](Material& m) { m.dispersion = 0.05f; }},
            {"thickness", true, [](Material& m) { m.thickness = 80.0f; }},
            {"see_through", true, [](Material& m) { m.see_through = 0.9f; }},
            {"iridescence", true, [](Material& m) { m.iridescence = 0.75f; }},
            {"film_thickness", true, [](Material& m) { m.film_thickness = 620.0f; }},
            {"emission", true, [](Material& m) { m.emission = {0.9f, 0.5f, 0.1f}; }},
            // 発光の強さは発光色に掛けるので、発光色も入れておく (発光色だけの差は上で見ている)
            {"emission_strength", true,
             [](Material& m) {
                 m.emission = {1.0f, 1.0f, 1.0f};
                 m.emission_strength = 3.0f;
             }},
            {"emission_edge", true, [](Material& m) { m.emission_edge = 0.55f; }},
            {"alpha_cutoff", true, [](Material& m) { m.alpha_cutoff = 0.2f; }},
            {"alpha_mode", false, [](Material& m) { m.alpha_mode = AlphaMode::Blend; }},
            {"double_sided", false, [](Material& m) { m.double_sided = true; }},
            {"projection", false, [](Material& m) { m.projection = UvProjection::Box; }},
            // シェーダーの種類 (M2-26)。種類の値は、その種類を選んでいるときだけ描画とキーの一覧に出る
            {"shader", false, [](Material& m) { m.shader = ShaderType::Flat; }},
            {"toon.steps", false, [](Material& m) { m.toon.steps = 5; }, ShaderType::Toon},
            {"toon.border", true, [](Material& m) { m.toon.border = 1.2f; }, ShaderType::Toon},
            {"toon.softness", true, [](Material& m) { m.toon.softness = 0.6f; }, ShaderType::Toon},
            {"toon.highlight", true, [](Material& m) { m.toon.highlight = 0.25f; }, ShaderType::Toon},
            {"toon.shadow_color", true, [](Material& m) { m.toon.shadow_color = {0.1f, 0.0f, 0.5f}; }, ShaderType::Toon},
            {"fresnel.color", true, [](Material& m) { m.fresnel.color = {1.0f, 0.2f, 0.1f}; }, ShaderType::Fresnel},
            {"fresnel.brightness", true, [](Material& m) { m.fresnel.brightness = 4.0f; }, ShaderType::Fresnel},
            {"fresnel.strength", true, [](Material& m) { m.fresnel.strength = 0.5f; }, ShaderType::Fresnel},
            {"fresnel.power", true, [](Material& m) { m.fresnel.power = 1.5f; }, ShaderType::Fresnel},
            {"velvet.color", true, [](Material& m) { m.velvet.color = {0.9f, 0.3f, 0.5f}; }, ShaderType::Velvet},
            {"velvet.strength", true, [](Material& m) { m.velvet.strength = 2.0f; }, ShaderType::Velvet},
            {"velvet.roughness", true, [](Material& m) { m.velvet.roughness = 0.9f; }, ShaderType::Velvet},
            // M2-27
            {"clearcoat.color", true, [](Material& m) { m.clearcoat.color = {0.8f, 0.1f, 0.2f}; }, ShaderType::Clearcoat},
            {"clearcoat.strength", true, [](Material& m) { m.clearcoat.strength = 0.4f; }, ShaderType::Clearcoat},
            {"clearcoat.roughness", true, [](Material& m) { m.clearcoat.roughness = 0.3f; }, ShaderType::Clearcoat},
            {"hairline.anisotropy", true, [](Material& m) { m.hairline.anisotropy = 0.35f; }, ShaderType::Hairline},
            {"hairline.angle", true, [](Material& m) { m.hairline.angle = 30.0f; }, ShaderType::Hairline},
            {"hairline.streak", true, [](Material& m) { m.hairline.streak = 0.9f; }, ShaderType::Hairline},
            {"hairline.size", true, [](Material& m) { m.hairline.size = 7.5f; }, ShaderType::Hairline},
            {"hairline.shape", false, [](Material& m) { m.hairline.shape = text3d::HairlineShape::CircleY; }, ShaderType::Hairline},
            {"glitter.color", true, [](Material& m) { m.glitter.color = {1.0f, 0.8f, 0.2f}; }, ShaderType::Glitter},
            {"glitter.density", true, [](Material& m) { m.glitter.density = 0.8f; }, ShaderType::Glitter},
            {"glitter.size", true, [](Material& m) { m.glitter.size = 12.5f; }, ShaderType::Glitter},
            {"glitter.strength", true, [](Material& m) { m.glitter.strength = 3.0f; }, ShaderType::Glitter},
            {"glitter.spread", true, [](Material& m) { m.glitter.spread = 0.2f; }, ShaderType::Glitter},
            {"subsurface.color", true, [](Material& m) { m.subsurface.color = {0.2f, 0.9f, 0.4f}; }, ShaderType::Subsurface},
            {"subsurface.strength", true, [](Material& m) { m.subsurface.strength = 0.6f; }, ShaderType::Subsurface},
            {"subsurface.spread", true, [](Material& m) { m.subsurface.spread = 0.9f; }, ShaderType::Subsurface},
            {"subsurface.through", true, [](Material& m) { m.subsurface.through = 1.75f; }, ShaderType::Subsurface},
            {"halftone.color", true, [](Material& m) { m.halftone.color = {0.4f, 0.0f, 0.1f}; }, ShaderType::Halftone},
            {"halftone.size", true, [](Material& m) { m.halftone.size = 20.0f; }, ShaderType::Halftone},
            {"halftone.angle", true, [](Material& m) { m.halftone.angle = 15.0f; }, ShaderType::Halftone},
            {"halftone.border", true, [](Material& m) { m.halftone.border = 2.5f; }, ShaderType::Halftone},
            {"halftone.highlight", true, [](Material& m) { m.halftone.highlight = 0.25f; }, ShaderType::Halftone},
        };
        return f;
    }();
    return list;
}

// 描くときに使う値を全部並べる (scene.hlsl へ渡る PbrMaterial と画像の設定)
std::vector<float> drawn(const Material& material) {
    const text3d::PbrMaterial p = resolve_material(material);
    const auto& [base_color, metallic, roughness, emission, transmission, ior, dispersion, see_through, iridescence,
                 film_thickness, opacity, specular, refraction, alpha_mode, alpha_cutoff, double_sided, projection, occlusion,
                 textures, alpha_image, thickness, emission_edge, shader, shader_color, shader_params] = p;
    std::vector<float> v = {base_color.x, base_color.y, base_color.z, metallic, roughness, emission.x, emission.y, emission.z,
                            transmission, ior, dispersion, see_through, iridescence, film_thickness, opacity, specular, refraction,
                            static_cast<float>(alpha_mode), alpha_cutoff, double_sided ? 1.0f : 0.0f,
                            static_cast<float>(projection), occlusion, static_cast<float>(textures), alpha_image ? 1.0f : 0.0f,
                            thickness, emission_edge, static_cast<float>(shader), shader_color.x, shader_color.y, shader_color.z};
    v.insert(v.end(), shader_params.begin(), shader_params.end());
    for (const text3d::TextureMap& map : resolve_texture_maps(material)) {
        const auto& [on, uv, strength, channel, invert, wrap, relief] = map;
        v.insert(v.end(), {on ? 1.0f : 0.0f, uv.u0, uv.u1, uv.u2, uv.v0, uv.v1, uv.v2, strength, static_cast<float>(channel),
                           invert ? 1.0f : 0.0f, static_cast<float>(wrap), relief ? 1.0f : 0.0f});
    }
    return v;
}

Scene scene_with(Material m) {
    Scene s;
    s.materials.push_back(std::move(m));
    return s;
}

// 値の全部 (保存する文字列で比べる。id はそろえる)
std::string text_of(Material m) {
    m.id = "m1";
    return write_scene_compact(scene_with(std::move(m)));
}

void check_everywhere(const Material& m) {
    const std::string text = text_of(m);
    // 保存と読み込み
    Scene back;
    const LoadResult r = parse_scene(text, back);
    REQUIRE(r.ok);
    CHECK(r.warnings.empty());
    REQUIRE(back.materials.size() == 1);
    CHECK((text_of(back.materials[0]) == text));
    CHECK((drawn(back.materials[0]) == drawn(m)));
    // 一覧の複製・コピーと貼り付け
    Scene s = scene_with(m);
    const std::string copy = duplicate_material(s, "m1");
    REQUIRE_FALSE(copy.empty());
    CHECK((drawn(*find_material(s, copy)) == drawn(m)));
    const std::vector<std::string> ids{"m1"};
    const std::vector<std::string> pasted = paste_materials(s, copy_materials(s, ids));
    REQUIRE(pasted.size() == 1);
    CHECK((text_of(*find_material(s, pasted[0])) == text));
    // 自作のプリセット・質感の値の入れ替え
    const std::optional<Material> preset = read_user_preset(write_user_preset(m, "", [](const std::string&) { return true; }), "");
    REQUIRE(preset);
    CHECK((drawn(*preset) == drawn(m)));
    Material replaced;
    replace_material_values(replaced, m);
    CHECK((drawn(replaced) == drawn(m)));
}

}  // namespace

TEST_CASE("質感の総点検: 項目を足したらこのテストに足す") {
    const Material m;
    const auto& [id, name, preset, base_color, opacity, metallic, roughness, specular, ior, occlusion, normal_scale, height_scale,
                 relief, transmission, refraction, dispersion, thickness, see_through, iridescence, film_thickness, emission, emission_strength,
                 emission_edge, alpha_mode, alpha_cutoff, double_sided, projection, textures, shader, toon, fresnel, velvet,
                 clearcoat, hairline, glitter, subsurface, halftone] = m;
    CHECK(id.empty());
    const auto& [file, enabled, strength, scale_x, scale_y, offset_x, offset_y, rotation, wrap, channel, invert] = textures[0];
    CHECK(file.empty());
    const auto& [steps, border, softness, highlight, shadow_color] = toon;
    const auto& [rim_color, brightness, rim_strength, power] = fresnel;
    const auto& [fuzz_color, fuzz_strength, fuzz_roughness] = velvet;
    CHECK(shader == ShaderType::Standard);
    const auto& [coat_color, coat_strength, coat_roughness] = clearcoat;
    const auto& [anisotropy, hair_angle, streak, hair_size, hair_shape] = hairline;
    const auto& [flake_color, density, flake_size, flake_strength, spread] = glitter;
    const auto& [scatter_color, scatter_strength, scatter_spread, through] = subsurface;
    const auto& [dot_color, dot_size, dot_angle, dot_border, dot_highlight] = halftone;
    CHECK((steps > 0 && brightness > 0.0f && fuzz_strength > 0.0f && coat_strength > 0.0f && anisotropy > 0.0f && density > 0.0f &&
           scatter_strength > 0.0f && dot_size > 0.0f));
    // id・name・preset・textures のほかの項目と、シェーダーの種類の値が全部 fields() にある
    CHECK(fields().size() == (37 - 4 - 8) + (5 + 4 + 3) + (3 + 5 + 5 + 4 + 5));
}

TEST_CASE("質感の総点検: 全部の項目が、保存・描画・複製・コピー・プリセットで残る") {
    const Material plain = base();
    check_everywhere(plain);
    for (const Field& f : fields()) {
        CAPTURE(std::string(f.name));
        const Material from = base(f.shader);
        Material m = from;
        f.set(m);
        CHECK((text_of(m) != text_of(from)));  // 保存する
        CHECK((drawn(m) != drawn(from)));      // 描画に届く
        check_everywhere(m);
    }
}

namespace {

std::vector<float> value_of(Scene& s, const std::string& target) {
    const PropertyRef p = find_property(s, target);
    std::vector<float> v;
    for (int i = 0; i < p.info.dims; ++i) v.push_back(*p.components[static_cast<std::size_t>(i)]);
    return v;
}

}  // namespace

TEST_CASE("質感の総点検: 数値と色の項目は全部キーを打てる") {
    for (const Field& f : fields()) {
        CAPTURE(std::string(f.name));
        Scene s = scene_with(base(f.shader));
        const std::string target = std::string("m1.") + f.name;
        const std::vector<std::string> all = list_properties(s);
        CHECK((std::find(all.begin(), all.end(), target) != all.end()) == f.key);
        CHECK(static_cast<bool>(find_property(s, target)) == f.key);
        if (f.shader != ShaderType::Standard && f.key) {  // ほかの種類のときは一覧に出さない (打ってあるキーは動く)
            const std::vector<std::string> other = list_properties(scene_with(base()));
            CHECK(std::find(other.begin(), other.end(), target) == other.end());
        }
        if (!f.key) continue;
        // set の値を 1 秒のキーに打つと、その時間に同じ絵になる
        Scene to = s;
        f.set(to.materials[0]);
        Track t;
        t.target = target;
        t.keys = {Key(0.0, value_of(s, target)), Key(1.0, value_of(to, target))};
        if (target == "m1.emission_strength") s.materials[0].emission = to.materials[0].emission;
        s.animation.push_back(t);
        CHECK((drawn(evaluate(s, 1.0).materials[0]) == drawn(to.materials[0])));
        CHECK((drawn(evaluate(s, 0.5).materials[0]) != drawn(to.materials[0])));
        CHECK(validate(s).empty());
    }
}

TEST_CASE("質感の総点検: 画像の全部のスロットの設定が残り、強さ・ずらしなどはキーを打てる") {
    const std::vector<std::pair<const char*, std::function<void(TextureSlot&)>>> sets = {
        {"file", [](TextureSlot& t) { t.file = {}; }},
        {"enabled", [](TextureSlot& t) { t.enabled = false; }},
        {"strength", [](TextureSlot& t) { t.strength = 0.3f; }},
        {"scale", [](TextureSlot& t) { t.scale_x = 2.0f; t.scale_y = 3.0f; }},
        {"offset", [](TextureSlot& t) { t.offset_x = 0.25f; t.offset_y = 0.5f; }},
        {"rotation", [](TextureSlot& t) { t.rotation = 30.0f; }},
        {"wrap", [](TextureSlot& t) { t.wrap = TextureWrap::Clamp; }},
        {"channel", [](TextureSlot& t) { t.channel = 2; }},
        {"invert", [](TextureSlot& t) { t.invert = true; }},
    };
    for (int k = 0; k < kTextureKindCount; ++k) {
        const auto kind = static_cast<TextureKind>(k);
        for (const auto& [name, set] : sets) {
            CAPTURE(k);
            const std::string field = name;
            CAPTURE(field);
            Material m = base();
            set(m.texture(kind));
            CHECK((text_of(m) != text_of(base())));
            // 法線・AO・高さの強さは質感の項目 (normal_scale・occlusion・height_scale) を使う
            const bool unused = field == "strength" && (kind == TextureKind::Normal || kind == TextureKind::Occlusion ||
                                                        kind == TextureKind::Height);
            CHECK((drawn(m) != drawn(base())) == !unused);
            check_everywhere(m);

            const Scene s = scene_with(base());
            const std::string target = "m1.tex." + std::string(texture_key(kind)) + "." + field;
            const std::vector<std::string> all = list_properties(s);
            const bool key = (field == "strength" && !unused) || field == "scale" || field == "offset" || field == "rotation";
            CHECK((std::find(all.begin(), all.end(), target) != all.end()) == key);
        }
    }
}

namespace {

Object& object(Scene& s, const std::string& id) {
    const auto it = std::find_if(s.objects.begin(), s.objects.end(), [&](const Object& o) { return o.id == id; });
    REQUIRE(it != s.objects.end());
    return *it;
}

struct Kind {
    const char* name;
    std::function<std::string(Scene&)> add;  // オブジェクトを足して id を返す
};

// 質感を持てる形を全部 (くり抜き・合体のグループは中身の形が質感を持つ)
std::vector<Kind> kinds() {
    const auto border = [](Scene& s, const std::string& id) {
        Object& o = object(s, id);
        o.borders.push_back({});
        o.borders.back().width = 6.0f;
        return id;
    };
    return {
        {"図形", [](Scene& s) { return add_shape(s, BasicShapeKind::Box); }},
        {"押し出し", [border](Scene& s) { return border(s, add_extrude(s, ProfileKind::Star)); }},
        {"パス", [border](Scene& s) { return border(s, add_extrude(s, ProfileKind::Path)); }},
        {"回転体", [](Scene& s) { return add_revolve(s); }},
        {"スイープ", [](Scene& s) { return add_sweep(s); }},
        {"モデル",
         [](Scene& s) {
             ModelFile file;
             file.materials.resize(2);
             const std::string id = add_model(s, AssetPath{}, file);
             Object& o = object(s, id);
             const std::vector<std::string> mesh{"部品"};
             REQUIRE(assign_mesh_slot(o, mesh, add_model_slot(o)));  // 追加した質感スロットも (使うメッシュがあるときだけ描く)
             return id;
         }},
        {"くり抜きの中身",
         [](Scene& s) {
             const std::string group = add_boolean_group(s);
             const std::string id = add_shape(s, BasicShapeKind::Sphere);
             object(s, id).parent = group;
             return id;
         }},
    };
}

// 描くときに使う面ごとの質感の色 (全部の面・縁・モデルの質感)
std::vector<float> drawn_colors(const Scene& s, const std::string& id) {
    const Object& o = *find_object(s, id);
    std::vector<float> out;
    if (o.type == ObjectType::Model) {
        for (const text3d::PbrMaterial& m : model_materials(s, o)) out.push_back(m.base_color.x);
        return out;
    }
    const text3d::MeshMaterials mm = object_materials(s, o);
    const auto add = [&](const text3d::FaceMaterials& f) {
        out.insert(out.end(), {f.front.base_color.x, f.bevel.base_color.x, f.side.base_color.x, f.back.base_color.x});
    };
    add(mm.text);
    for (std::size_t i = 0; i < o.borders.size(); ++i) add(mm.borders[i]);
    return out;
}

}  // namespace

TEST_CASE("質感の総点検: 全部の形の全部の枠に割り当てでき、保存・複製・コピー・Undo で残る") {
    for (const Kind& k : kinds()) {
        CAPTURE(std::string(k.name));
        Scene s;
        const std::string id = k.add(s);
        const std::vector<int> slots = material_slots_of(object(s, id));
        REQUIRE_FALSE(slots.empty());
        // 枠ごとに違う質感 (基本色の赤 = 0.01, 0.02, ...)
        for (std::size_t i = 0; i < slots.size(); ++i) {
            CAPTURE(slots[i]);
            Material m;
            m.base_color.x = 0.01f * static_cast<float>(i + 1);
            const std::vector<float> before = drawn_colors(s, id);
            Scene old = s;
            History history;
            history.commit(old);
            const std::vector<int> one{slots[i]};
            REQUIRE_FALSE(drop_material(s, object(s, id), one, {}, &m).empty());
            const std::vector<float> after = drawn_colors(s, id);
            CHECK(std::find(after.begin(), after.end(), m.base_color.x) != after.end());  // 描画に届く
            Scene undone = s;
            REQUIRE(history.undo(undone));
            CHECK((drawn_colors(undone, id) == before));
            REQUIRE(history.redo(undone));
            CHECK((drawn_colors(undone, id) == after));
        }
        const std::vector<float> colors = drawn_colors(s, id);
        for (std::size_t i = 0; i < slots.size(); ++i) {
            CHECK(std::find(colors.begin(), colors.end(), 0.01f * static_cast<float>(i + 1)) != colors.end());
        }
        Scene back;
        const LoadResult r = parse_scene(write_scene_compact(s), back);
        REQUIRE(r.ok);
        CHECK(r.warnings.empty());
        CHECK((drawn_colors(back, id) == colors));
        const std::string copy = duplicate_object(s, id);
        REQUIRE_FALSE(copy.empty());
        CHECK((drawn_colors(s, copy) == colors));
        const std::vector<std::string> ids{id};
        Scene other;
        const std::vector<std::string> pasted = paste_objects(other, copy_objects(s, ids));
        REQUIRE(pasted.size() == 1);
        CHECK((drawn_colors(other, pasted[0]) == colors));
        // 視点へのドロップ (Shift)・まとめて割り当て: 全部の枠が 1 つの質感になる
        Material last;
        last.base_color.x = 0.9f;
        REQUIRE_FALSE(assign_material_to_objects(s, ids, {}, &last).empty());
        for (const float c : drawn_colors(s, id)) CHECK(c == 0.9f);
    }
}
