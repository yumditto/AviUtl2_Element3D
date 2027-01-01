#include "scene3d/scene_io.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <optional>
#include <set>
#include <type_traits>
#include <unordered_map>

#include "scene3d/animation.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/kerning.hpp"
#include "scene3d/light.hpp"
#include "scene3d/model.hpp"
#include "scene3d/scene_text.hpp"
#include "scene3d/shader_fields.hpp"
#include "scene3d/text_anim_edit.hpp"
#include "scene3d/text_style_fields.hpp"

namespace scene3d {

namespace {

//---------------------------------------------------------------------
//	enum の名前 (シーンファイルに書く名前。並びは enum と同じ)
//---------------------------------------------------------------------
constexpr std::array<std::string_view, kBooleanOpCount> kBooleanOpNames = {"subtract", "union", "intersect"};
constexpr std::array<std::string_view, 11> kObjectTypeNames = {"empty", "text", "shape", "light", "model", "extrude", "revolve",
                                                               "sweep", "camera", "volume", "motes"};
constexpr std::array<std::string_view, 3> kVolumeShapeNames = {"box", "sphere", "cylinder"};
constexpr std::array<std::string_view, kSweepSectionKindCount> kSweepSectionNames = {"path", "circle"};
constexpr std::array<std::string_view, kProfileKindCount> kProfileKindNames = {"rectangle", "ellipse", "polygon", "star", "heart",
                                                                                     "path"};
constexpr std::array<std::string_view, kBasicShapeKindCount> kShapeKindNames = {"box", "sphere", "cylinder", "cone", "plane", "torus", "gem", "quartz"};
constexpr std::array<std::string_view, kGemCutCount> kGemCutNames = {"round", "princess", "emerald", "cushion", "marquise",
                                                                     "pear", "heart", "trilliant", "rose", "briolette"};
constexpr std::array<std::string_view, 3> kAlignNames = {"left", "center", "right"};
constexpr std::array<std::string_view, 8> kBevelNames = {"flat", "round", "concave", "step", "double", "ogee", "groove", "bead"};
constexpr std::array<std::string_view, 6> kEnvNames = {"studio", "warm", "neon", "sky", "dark", "atmosphere"};
constexpr std::array<std::string_view, 36> kMaterialPresetNames = {
    "gold",      "silver",       "copper",       "chrome",  "redMetal", "blueMetal",
    "greenMetal", "pinkGold", "whitePlastic", "blackPlastic", "crystal", "diamond", "colorMetal",
    "aluminum", "glass", "plastic", "rubber", "ceramic", "wood", "concrete", "emissive", "hologram",
    "ruby", "garnet", "pinkSapphire", "roseQuartz", "topaz", "citrine", "peridot", "emerald", "paraiba", "aquamarine",
    "sapphire", "tanzanite", "amethyst", "smokyQuartz"};
constexpr std::array<std::string_view, 3> kBevelSidesNames = {"none", "front", "both"};
constexpr std::array<std::string_view, 3> kBevelQualityNames = {"standard", "high", "highest"};
constexpr std::array<std::string_view, 3> kJoinNames = {"round", "miter", "square"};
constexpr std::array<std::string_view, kFocusTargetCount> kFocusTargetNames = {"none", "look_at", "distance", "object"};
constexpr std::array<std::string_view, kBlurModeCount> kBlurModeNames = {"amount", "lens"};
constexpr std::array<std::string_view, kApertureShapeCount> kApertureShapeNames = {"circle", "polygon"};
constexpr std::array<std::string_view, kDofQualityCount> kDofQualityNames = {"light", "standard", "high"};
constexpr std::array<std::string_view, kCrystalQualityCount> kCrystalQualityNames = {"light", "standard", "high"};
constexpr std::array<std::string_view, kReflectionQualityCount> kReflectionQualityNames = {"off", "standard", "high"};
constexpr std::array<std::string_view, kFogQualityCount> kFogQualityNames = {"light", "standard", "high"};
constexpr std::array<std::string_view, kLightTypeCount> kLightNames = {"directional", "point", "spot", "area", "ambient"};
constexpr std::array<std::string_view, kLightFalloffCount> kFalloffNames = {"none", "smooth", "inverseSquare"};
constexpr std::array<std::string_view, 2> kAreaShapeNames = {"rectangle", "disc"};
constexpr std::array<std::string_view, kDeformTypeCount> kDeformTypeNames = {"bend", "twist", "taper", "wave", "noise", "boolean", "scatter"};
constexpr std::array<std::string_view, 2> kNoiseKindNames = {"smooth", "ridged"};
constexpr std::array<std::string_view, 3> kDeformAxisNames = {"x", "y", "z"};
constexpr std::array<std::string_view, kScatterAreaCount> kScatterAreaNames = {"box", "cylinder", "sphere", "surface"};
constexpr std::array<std::string_view, kSurfaceFacingCount> kSurfaceFacingNames = {"all", "up", "front"};
constexpr std::array<std::string_view, kSurfaceContactCount> kSurfaceContactNames = {"bottom", "back", "pivot"};
constexpr std::array<std::string_view, 2> kScatterByNames = {"count", "density"};
constexpr std::array<std::string_view, kTextAnimKindCount> kTextAnimKindNames = {"entrance", "delay",   "arc",   "wiggle",
                                                                                "wave",     "scatter", "range", "typewriter"};
constexpr std::array<std::string_view, text3d::kRangeShapeCount> kRangeShapeNames = {"square",   "rampUp", "rampDown",
                                                                                     "triangle", "round",  "smooth"};
constexpr std::array<std::string_view, 5> kAnimUnitNames = {"characters", "charactersExcludingSpaces", "words", "lines",
                                                             "whole"};
constexpr std::array<std::string_view, 5> kAnimOrderNames = {"forward", "reverse", "random", "centerOut", "outsideIn"};
constexpr std::array<std::string_view, text3d::kPieceOrderCount> kPieceOrderNames = {"left", "top", "large", "random"};
constexpr std::array<std::string_view, 2> kAnimDirectionNames = {"in", "out"};
constexpr std::array<std::string_view, 8> kAnimEasingNames = {"linear", "easeIn", "easeOut", "easeInOut",
                                                              "backOut", "elasticOut", "bounceOut", "custom"};
// 文字の見た目 (M2-80)
constexpr std::array<std::string_view, 2> kGradientRangeNames = {"whole", "perGlyph"};
constexpr std::array<std::string_view, 4> kGradientTargetNames = {"front", "frontAndSide", "side", "all"};
constexpr std::array<std::string_view, 2> kGradientBlendNames = {"multiply", "replace"};
constexpr std::array<std::string_view, 2> kGlowModeNames = {"color", "surface"};
constexpr std::array<std::string_view, 3> kShineTargetNames = {"front", "allFronts", "all"};
constexpr std::array<std::string_view, text3d::kPatternTypeCount> kPatternTypeNames = {"none",   "hairline", "scratch", "satin",
                                                                                       "stripe", "checker",  "dot",     "hex"};
constexpr std::array<std::string_view, 10> kPatternTargetNames = {"front",   "bevel",   "side",    "text",    "border1",
                                                                  "border2", "border3", "border4", "borders", "all"};
static_assert(kGradientTargetNames.size() == static_cast<std::size_t>(text3d::GradientTarget::Count));
static_assert(kPatternTargetNames.size() == static_cast<std::size_t>(text3d::PatternTarget::Count));
static_assert(kBevelNames.size() == static_cast<std::size_t>(text3d::kBevelProfileCount));
static_assert(kBevelQualityNames.size() == static_cast<std::size_t>(text3d::BevelQuality::Count));
constexpr std::array<std::string_view, 2> kBevelNotchNames = {"round", "sharp"};
static_assert(kBevelNotchNames.size() == static_cast<std::size_t>(text3d::BevelNotch::Count));
static_assert(kEnvNames.size() == static_cast<std::size_t>(text3d::kEnvPresetCount));
static_assert(kMaterialPresetNames.size() == static_cast<std::size_t>(text3d::kMaterialPresetCount));
constexpr std::array<std::string_view, kAlphaModeCount> kAlphaModeNames = {"opaque", "mask", "blend"};
constexpr std::array<std::string_view, text3d::kUvProjectionCount> kUvProjectionNames = {"uv", "planar", "box"};
constexpr std::array<std::string_view, text3d::kTextureWrapCount> kTextureWrapNames = {"repeat", "mirror", "clamp"};
constexpr std::array<std::string_view, 4> kChannelNames = {"r", "g", "b", "a"};

template <std::size_t N>
std::optional<int> index_of(const std::array<std::string_view, N>& names, std::string_view name) {
    for (std::size_t i = 0; i < N; ++i) {
        if (names[i] == name) return static_cast<int>(i);
    }
    return std::nullopt;
}

template <class E, std::size_t N>
std::string_view name_of(const std::array<std::string_view, N>& names, E e) {
    const auto i = static_cast<std::size_t>(e);
    return i < N ? names[i] : names[0];
}

//---------------------------------------------------------------------
//	読む
//---------------------------------------------------------------------
// 1 つの JSON オブジェクトを読む。読んだキーを覚えておき、最後に知らないキーを警告する
class Reader {
public:
    Reader(const json::Value& v, std::string path, std::vector<std::string>& warnings)
        : v_(v), path_(std::move(path)), warnings_(warnings) {
        if (!v.is_object()) warn(path_ + " がオブジェクトではありません");
    }
    ~Reader() {
        for (const json::Member& m : v_.as_object()) {
            if (std::find(seen_.begin(), seen_.end(), m.key) == seen_.end()) warn("知らない項目 " + at(m.key) + " (読み飛ばします)");
        }
    }
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;

    const json::Value* get(std::string_view key) {
        seen_.emplace_back(key);
        return v_.find(key);
    }
    std::string at(std::string_view key) const { return path_.empty() ? std::string(key) : path_ + "." + std::string(key); }
    void warn(std::string message) { warnings_.push_back(std::move(message)); }
    std::vector<std::string>& warnings() { return warnings_; }

    void read(std::string_view key, std::string& out) {
        if (const json::Value* v = get(key)) {
            if (v->is_string()) out = v->as_string();
            else type_warning(key, "文字列");
        }
    }
    void read(std::string_view key, bool& out) {
        if (const json::Value* v = get(key)) {
            if (v->is_bool()) out = v->as_bool();
            else type_warning(key, "true / false");
        }
    }
    void read(std::string_view key, double& out) {
        if (const json::Value* v = get(key)) {
            if (v->is_number()) out = v->as_number();
            else type_warning(key, "数");
        }
    }
    void read(std::string_view key, float& out) {
        double d = out;
        read(key, d);
        out = to_float(d);
    }
    void read(std::string_view key, int& out) {
        double d = out;
        read(key, d);
        if (d >= -2147483648.0 && d <= 2147483647.0) out = static_cast<int>(std::lround(d));
    }
    void read(std::string_view key, float& x, float& y) {
        if (const json::Value* v = get(key)) {
            const json::Array& a = v->as_array();
            if (a.size() == 2 && a[0].is_number() && a[1].is_number()) {
                x = to_float(a[0].as_number());
                y = to_float(a[1].as_number());
            } else {
                type_warning(key, "数 2 つの配列");
            }
        }
    }
    void read(std::string_view key, Vec3& out) {
        if (const json::Value* v = get(key)) {
            const json::Array& a = v->as_array();
            if (a.size() == 3 && a[0].is_number() && a[1].is_number() && a[2].is_number()) {
                out = {to_float(a[0].as_number()), to_float(a[1].as_number()), to_float(a[2].as_number())};
            } else {
                type_warning(key, "数 3 つの配列");
            }
        }
    }
    template <class E, std::size_t N>
    void read_enum(std::string_view key, const std::array<std::string_view, N>& names, E& out) {
        if (const json::Value* v = get(key)) {
            const std::optional<int> i = index_of(names, v->as_string());
            if (i) out = static_cast<E>(*i);
            else warn(at(key) + " の「" + v->as_string() + "」は知らない種類です (既定のままにします)");
        }
    }

private:
    const json::Value& v_;
    std::string path_;
    std::vector<std::string>& warnings_;
    std::vector<std::string> seen_;

    static float to_float(double d) {
        if (!std::isfinite(d)) return 0.0f;
        return static_cast<float>(std::clamp(d, -1e30, 1e30));
    }
    void type_warning(std::string_view key, const char* expected) {
        warn(at(key) + " は" + expected + "ではありません (既定のままにします)");
    }
};

// 文字の見た目の値 (text_style_fields.hpp) の、種類ごとの名前の表
constexpr const auto& names_of(text3d::GradientRange) { return kGradientRangeNames; }
constexpr const auto& names_of(text3d::GradientTarget) { return kGradientTargetNames; }
constexpr const auto& names_of(text3d::GradientBlend) { return kGradientBlendNames; }
constexpr const auto& names_of(text3d::TextGlowColor) { return kGlowModeNames; }
constexpr const auto& names_of(text3d::ShineTarget) { return kShineTargetNames; }
constexpr const auto& names_of(text3d::PatternType) { return kPatternTypeNames; }
constexpr const auto& names_of(text3d::PatternTarget) { return kPatternTargetNames; }
constexpr const auto& names_of(text3d::AnimUnit) { return kAnimUnitNames; }
constexpr const auto& names_of(text3d::AnimOrder) { return kAnimOrderNames; }
constexpr const auto& names_of(text3d::Easing) { return kAnimEasingNames; }
constexpr const auto& names_of(text3d::MaterialPreset) { return kMaterialPresetNames; }

// 読むほう: r の今のオブジェクトの項目 key から value へ
struct FieldReader {
    Reader& r;
    template <class T>
    void operator()(std::string_view key, T& value) const {
        if constexpr (std::is_enum_v<T>) {
            r.read_enum(key, names_of(T{}), value);
        } else if constexpr (std::is_same_v<T, std::optional<text3d::MaterialPreset>>) {
            text3d::MaterialPreset preset = text3d::MaterialPreset::Count;
            r.read_enum(key, kMaterialPresetNames, preset);
            if (preset != text3d::MaterialPreset::Count) value = preset;
        } else if constexpr (std::is_same_v<T, std::uint32_t>) {
            double n = value;
            r.read(key, n);
            value = static_cast<std::uint32_t>(std::clamp(n, 0.0, 4294967295.0));
        } else {
            r.read(key, value);
        }
    }
};

std::string index_path(std::string_view list, std::size_t i) { return std::string(list) + "[" + std::to_string(i) + "]"; }

// 配列の要素ごとに f(要素, パス) を呼ぶ
template <class F>
void each(Reader& r, std::string_view key, F&& f) {
    const json::Value* v = r.get(key);
    if (!v) return;
    if (!v->is_array()) {
        r.warn(r.at(key) + " が配列ではありません (読み飛ばします)");
        return;
    }
    const json::Array& a = v->as_array();
    for (std::size_t i = 0; i < a.size(); ++i) f(a[i], index_path(r.at(key), i));
}

// パス (S6-2): [{"points": [[x, y, 入る x, 入る y, 出る x, 出る y, なめらか 0/1], ...]}, ...]
ProfilePath read_profile_path(const json::Value& v, const std::string& path, std::vector<std::string>& w) {
    ProfilePath out;
    if (!v.is_array()) {
        w.push_back(path + " が配列ではありません (読み飛ばします)");
        return out;
    }
    const json::Array& contours = v.as_array();
    for (std::size_t ci = 0; ci < contours.size(); ++ci) {
        if (static_cast<int>(out.size()) >= kMaxPathContours) {
            w.push_back(path + " は輪郭の上限 (" + std::to_string(kMaxPathContours) + " 個) を超えています (残りは読み飛ばします)");
            break;
        }
        const std::string cp = index_path(path, ci);
        Reader r(contours[ci], cp, w);
        PathContour c;
        if (const json::Value* pts = r.get("points")) {
            const json::Array& a = pts->as_array();
            for (std::size_t i = 0; i < a.size(); ++i) {
                if (static_cast<int>(c.points.size()) >= kMaxPathPoints) {
                    w.push_back(cp + ".points は点の上限 (" + std::to_string(kMaxPathPoints) + " 個) を超えています (残りは読み飛ばします)");
                    break;
                }
                const json::Array& q = a[i].as_array();
                bool ok = q.size() == 6 || q.size() == 7;
                float f[7] = {};
                for (std::size_t k = 0; ok && k < q.size(); ++k) {
                    const double d = q[k].as_number(std::nan(""));
                    if (!q[k].is_number() || !std::isfinite(d)) ok = false;
                    else f[k] = static_cast<float>(std::clamp(d, -1e7, 1e7));
                }
                if (!ok) {
                    w.push_back(index_path(cp + ".points", i) + " は数 6〜7 つの配列ではありません (読み飛ばします)");
                    continue;
                }
                c.points.push_back({{f[0], f[1]}, {f[2], f[3]}, {f[4], f[5]}, f[6] != 0.0f});
            }
        }
        r.read("closed", c.closed);  // 開いた輪郭 (回転体の断面。S6-3)。書いていなければ閉じている
        out.push_back(std::move(c));
    }
    return out;
}

json::Value write_profile_path(const ProfilePath& p) {
    json::Array contours;
    for (const PathContour& c : p) {
        json::Array pts;
        for (const PathPoint& q : c.points) {
            json::Array a{json::Value(q.p.x), json::Value(q.p.y), json::Value(q.in.x), json::Value(q.in.y),
                          json::Value(q.out.x), json::Value(q.out.y)};
            if (q.smooth) a.emplace_back(1);
            pts.push_back(std::move(a));
        }
        json::Value cv;
        cv.set("points", std::move(pts));
        if (!c.closed) cv.set("closed", false);
        contours.push_back(std::move(cv));
    }
    return contours;
}

Transform read_transform(const json::Value& v, const std::string& path, std::vector<std::string>& w) {
    Transform t;
    Reader r(v, path, w);
    r.read("position", t.position);
    r.read("rotation", t.rotation);
    r.read("scale", t.scale);
    r.read("pivot", t.pivot);
    return t;
}

AssetPath read_asset_path(const json::Value& v, const std::string& path, std::vector<std::string>& w);
json::Value asset_path_json(const AssetPath& a);

// 質感の画像 1 枚 (M1-5)
TextureSlot read_texture(const json::Value& v, const std::string& path, std::vector<std::string>& w) {
    TextureSlot t;
    Reader r(v, path, w);
    if (const json::Value* f = r.get("file")) t.file = read_asset_path(*f, r.at("file"), w);
    r.read("enabled", t.enabled);
    r.read("strength", t.strength);
    r.read("scale", t.scale_x, t.scale_y);
    r.read("offset", t.offset_x, t.offset_y);
    r.read("rotation", t.rotation);
    r.read_enum("wrap", kTextureWrapNames, t.wrap);
    r.read_enum("channel", kChannelNames, t.channel);
    r.read("invert", t.invert);
    return t;
}

json::Value texture_json(const TextureSlot& t) {
    // ファイルのほかは既定値と違うときだけ書く (質感の項目と同じ)
    const TextureSlot d;
    json::Value v;
    v.set("file", asset_path_json(t.file));
    if (!t.enabled) v.set("enabled", false);
    if (t.strength != d.strength) v.set("strength", t.strength);
    if (t.scale_x != d.scale_x || t.scale_y != d.scale_y) {
        v.set("scale", json::Array{json::Value(t.scale_x), json::Value(t.scale_y)});
    }
    if (t.offset_x != d.offset_x || t.offset_y != d.offset_y) {
        v.set("offset", json::Array{json::Value(t.offset_x), json::Value(t.offset_y)});
    }
    if (t.rotation != d.rotation) v.set("rotation", t.rotation);
    if (t.wrap != d.wrap) v.set("wrap", name_of(kTextureWrapNames, t.wrap));
    if (t.channel != d.channel) v.set("channel", name_of(kChannelNames, t.channel));
    if (t.invert) v.set("invert", true);
    return v;
}

// シェーダーの種類と、種類ごとの値 (M2-26)
constexpr std::array<std::string_view, text3d::kHairlineShapeCount> kHairlineShapeNames = {"straight", "circle_z", "circle_y"};
template <class T>
void read_shader_value(Reader& r, std::string_view key, T& value) {
    if constexpr (std::is_enum_v<T>) r.read_enum(key, kHairlineShapeNames, value);
    else r.read(key, value);
}
void read_shader(Reader& r, Material& m, std::vector<std::string>& w) {
    r.read_enum("shader", kShaderTypeNames, m.shader);
    for (int i = 0; i < text3d::kShaderTypeCount; ++i) {
        const std::string_view name = kShaderTypeNames[static_cast<std::size_t>(i)];
        bool any = false;  // 値の無い種類 (標準・フラット) の名前は、知らない項目として扱う
        for_each_shader_field(m, static_cast<ShaderType>(i), [&](std::string_view, auto&) { any = true; });
        const json::Value* values = any ? r.get(name) : nullptr;
        if (!values) continue;
        Reader vr(*values, r.at(name), w);
        for_each_shader_field(m, static_cast<ShaderType>(i), [&](std::string_view key, auto& value) { read_shader_value(vr, key, value); });
    }
}

// 質感。版 5 は全部の値を書く (preset は表示用のラベル)。版 4 以前は preset の全部の値 (透過・屈折率・分散・
// 透けて見える割合・虹色も) から始めて、書かれた基本の 4 つで上書きする (版 4 の resolve_material と同じ値になる)
Material read_material(const json::Value& v, const std::string& path, std::vector<std::string>& w, int from_version) {
    Material m;
    Reader r(v, path, w);
    r.read("id", m.id);
    r.read("name", m.name);
    if (json::has_unicode_escape(m.name)) m.name = json::unescape(m.name);  // 前は glTF の質感の名前が「\u8d64」のままだった
    if (const json::Value* p = r.get("preset")) {
        const std::optional<int> i = index_of(kMaterialPresetNames, p->as_string());
        if (i) {
            const auto preset = static_cast<text3d::MaterialPreset>(*i);
            if (from_version < 5) {
                apply_preset_values(m, preset);
            } else {
                m.preset = preset;
            }
        } else if (!p->is_null()) {
            r.warn(r.at("preset") + " の「" + p->as_string() + "」は知らないプリセットです");
        }
    }
    r.read("base_color", m.base_color);
    r.read("metallic", m.metallic);
    r.read("roughness", m.roughness);
    r.read("emission", m.emission);
    if (from_version >= 5) {
        r.read("opacity", m.opacity);
        r.read("specular", m.specular);
        r.read("ior", m.ior);
        r.read("occlusion", m.occlusion);
        r.read("normal_scale", m.normal_scale);
        r.read("height_scale", m.height_scale);
        r.read("relief", m.relief);
        r.read("transmission", m.transmission);
        r.read("refraction", m.refraction);
        r.read("dispersion", m.dispersion);
        r.read("thickness", m.thickness);
        r.read("see_through", m.see_through);
        r.read("iridescence", m.iridescence);
        r.read("film_thickness", m.film_thickness);
        r.read("emission_strength", m.emission_strength);
        r.read("emission_edge", m.emission_edge);
        r.read_enum("alpha_mode", kAlphaModeNames, m.alpha_mode);
        r.read("alpha_cutoff", m.alpha_cutoff);
        r.read("double_sided", m.double_sided);
        r.read_enum("projection", kUvProjectionNames, m.projection);
        read_shader(r, m, w);
        if (const json::Value* t = r.get("textures")) {
            Reader tr(*t, r.at("textures"), w);
            for (std::size_t i = 0; i < m.textures.size(); ++i) {
                const std::string_view key = texture_key(static_cast<TextureKind>(i));
                if (const json::Value* one = tr.get(key)) m.textures[i] = read_texture(*one, tr.at(key), w);
            }
        }
    }
    return m;
}

bool is_gltf(const AssetPath& file) { return model_format_of(file.path.empty() ? file.absolute : file.path) == ModelFormat::Gltf; }

// シーンの文字の見た目 (M2-80)
TextStyle read_text_style(const json::Value& v, const std::string& path, std::vector<std::string>& w) {
    TextStyle s;
    Reader r(v, path, w);
    for_each_face_field(s, FieldReader{r});
    // 並び list を values に読む。書いてある数が、使う数になる
    const auto read_list = [&w](Reader& from, const char* list, int& count, auto& values, const char* what, auto&& for_each_field) {
        if (!from.get(list)) return;
        count = 0;
        each(from, list, [&](const json::Value& one, const std::string& at) {
            if (count >= static_cast<int>(values.size())) {
                w.push_back(at + " は" + what + "の上限 (" + std::to_string(values.size()) + " つ) を超えています (読み飛ばします)");
                return;
            }
            Reader er(one, at, w);
            for_each_field(values[static_cast<std::size_t>(count++)], FieldReader{er});
        });
    };
    if (const json::Value* g = r.get("gradient")) {
        Reader gr(*g, r.at("gradient"), w);
        for_each_gradient_field(s.gradient, FieldReader{gr});
        read_list(gr, "stops", s.gradient.count, s.gradient.stops, "グラデーションの色", [](auto& stop, const auto& f) { for_each_stop_field(stop, f); });
    }
    if (const json::Value* g = r.get("glow")) {
        Reader gr(*g, r.at("glow"), w);
        for_each_glow_field(s.glow, FieldReader{gr});
    }
    if (const json::Value* sv = r.get("shine")) {
        Reader sr(*sv, r.at("shine"), w);
        for_each_shine_field(s.shine, FieldReader{sr});
    }
    read_list(r, "patterns", s.pattern_count, s.patterns, "模様", [](auto& pattern, const auto& f) { for_each_pattern_field(pattern, f); });
    if (const json::Value* a = r.get("anim")) {
        Reader ar(*a, r.at("anim"), w);
        for_each_anim_field(s.anim, FieldReader{ar});
        if (const json::Value* c = ar.get("curve")) {
            for (const json::Value& e : c->as_array()) {
                if (e.is_number() && std::isfinite(e.as_number())) s.anim.custom_curve.push_back(static_cast<float>(e.as_number()));
            }
        }
    }
    return s;
}

Object read_object(const json::Value& v, const std::string& path, std::vector<std::string>& w) {
    Object o;
    Reader r(v, path, w);
    r.read("id", o.id);
    r.read("name", o.name);
    r.read_enum("type", kObjectTypeNames, o.type);
    r.read("parent", o.parent);
    r.read("visible", o.visible);
    r.read("time_in", o.time_in);    // 出す範囲 (M2-5)
    r.read("time_out", o.time_out);
    r.read("locked", o.locked);
    r.read("boolean", o.boolean);
    r.read_enum("boolean_op", kBooleanOpNames, o.boolean_op);
    if (const json::Value* t = r.get("transform")) o.transform = read_transform(*t, r.at("transform"), w);
    if (const json::Value* t = r.get("text")) {
        Reader tr(*t, r.at("text"), w);
        tr.read("string", o.text.string);
        tr.read("font", o.text.font);
        tr.read("size", o.text.size);
        tr.read("depth", o.text.depth);
        tr.read("letter_spacing", o.text.letter_spacing);
        tr.read("line_spacing", o.text.line_spacing);
        tr.read_enum("align", kAlignNames, o.text.align);
        // 時間で切り替わる文字列 (M2-80)
        if (const json::Value* list = tr.get("strings")) {
            for (const json::Value& one : list->as_array()) o.text.strings.push_back(one.as_string());
        }
        tr.read("string_index", o.text.string_index);
        if (is_scene_text(o)) tr.read("offset", o.text.offset);  // 分けた文字の場所 (M2-83)
    }
    // 文字列から分けた文字・押し出しの、元の文字列での場所 (M2-83)
    if (const json::Value* pv = is_scene_text(o) || o.type == ObjectType::Extrude ? r.get("part") : nullptr) {
        Reader pr(*pv, r.at("part"), w);
        text3d::TextPart part;
        pr.read("lo", part.lo);
        pr.read("hi", part.hi);
        const auto place = [&](const char* key, text3d::UnitPlace& out) {
            float index = 0.0f, count = 0.0f;
            pr.read(key, index, count);
            constexpr float kMaxUnits = 100000.0f;
            out.count = static_cast<int>(std::clamp(count, 0.0f, kMaxUnits));
            out.index = static_cast<int>(std::clamp(index, 0.0f, std::max(static_cast<float>(out.count) - 1.0f, 0.0f)));
        };
        place("letter", part.letter);
        place("word", part.word);
        place("line", part.line);
        pr.read("own", o.part_own);
        // 文字分解 (M2-84): パーツの番号 [数, 1 文字の一番多い数, 先頭から, 真ん中から, 外から]・縁取りの段
        if (const json::Value* list = pr.get("pieces"); list && list->is_array()) {
            const json::Array& a = list->as_array();
            const std::array<int*, 5> to{&part.pieces.count, &part.pieces.most, &part.pieces.first, &part.pieces.center, &part.pieces.outside};
            for (std::size_t i = 0; i < std::min(a.size(), to.size()); ++i) *to[i] = static_cast<int>(std::clamp(a[i].as_number(), 0.0, 1000000.0));
        }
        pr.read("border_step", part.border_step);
        part.border_step = std::clamp(part.border_step, 0, 1000);
        o.part = part;
    }
    if (const json::Value* b = r.get("bevel")) {
        Reader br(*b, r.at("bevel"), w);
        br.read_enum("profile", kBevelNames, o.bevel.profile);
        br.read("width", o.bevel.width);
        br.read("depth", o.bevel.depth);
        br.read("segments", o.bevel.segments);
        br.read_enum("sides", kBevelSidesNames, o.bevel.sides);
        br.read_enum("quality", kBevelQualityNames, o.bevel.quality);
        br.read_enum("notch", kBevelNotchNames, o.bevel.notch);
    }
    r.read_enum("border_join", kJoinNames, o.border_join);
    each(r, "borders", [&](const json::Value& bv, const std::string& bpath) {
        Border b;
        Reader br(bv, bpath, w);
        br.read("width", b.width);
        br.read("step_back", b.step_back);
        br.read("thickness", b.thickness);
        br.read("bevel", b.bevel);
        br.read_enum("bevel_profile", kBevelNames, b.bevel_profile);
        br.read("material", b.material);
        if (is_scene_text(o)) for_each_border_field(b.style, FieldReader{br});
        o.borders.push_back(std::move(b));
    });
    if (const json::Value* look = is_scene_text(o) ? r.get("look") : nullptr) o.style = read_text_style(*look, r.at("look"), w);
    if (const json::Value* m = r.get("materials")) {
        Reader mr(*m, r.at("materials"), w);
        mr.read("front", o.materials.front);
        mr.read("bevel", o.materials.bevel);
        mr.read("side", o.materials.side);
        mr.read("back", o.materials.back);
    }
    if (const json::Value* sv = r.get("shape")) {
        Reader sr(*sv, r.at("shape"), w);
        sr.read_enum("kind", kShapeKindNames, o.shape.kind);
        sr.read("size", o.shape.size);
        sr.read("segments", o.shape.segments);
        sr.read("rings", o.shape.rings);
        sr.read("roundness", o.shape.roundness);
        sr.read("round_segments", o.shape.round_segments);
        sr.read("size_link", o.shape.size_link);
        if (const json::Value* gv = sr.get("gem")) {
            Reader gr(*gv, sr.at("gem"), w);
            gr.read_enum("cut", kGemCutNames, o.shape.gem.cut);
            gr.read("table", o.shape.gem.table);
            gr.read("crown", o.shape.gem.crown);
            gr.read("girdle", o.shape.gem.girdle);
        }
        if (const json::Value* qv = sr.get("quartz")) {
            Reader qr(*qv, sr.at("quartz"), w);
            QuartzShape& q = o.shape.quartz;
            qr.read("sides", q.sides);
            qr.read("tip", q.tip);
            qr.read("double_ended", q.double_ended);
            qr.read("irregular", q.irregular);
            qr.read("count", q.count);
            qr.read("spread", q.spread);
            qr.read("seed", q.seed);
        }
    }
    if (const json::Value* ev = r.get("extrude")) {
        Reader er(*ev, r.at("extrude"), w);
        ExtrudeProps& e = o.extrude;
        er.read_enum("kind", kProfileKindNames, e.kind);
        er.read("size", e.size);
        er.read("sides", e.sides);
        er.read("inner", e.inner);
        er.read("corner", e.corner);
        er.read("frame", e.frame);
        if (const json::Value* pv = er.get("path")) e.path = read_profile_path(*pv, er.at("path"), w);
    }
    if (const json::Value* rv = r.get("revolve")) {
        Reader rr(*rv, r.at("revolve"), w);
        RevolveProps& rp = o.revolve;
        if (const json::Value* pv = rr.get("path")) rp.path = read_profile_path(*pv, rr.at("path"), w);
        rr.read("angle", rp.angle);
        rr.read("segments", rp.segments);
    }
    if (const json::Value* sv = r.get("sweep")) {
        Reader sr(*sv, r.at("sweep"), w);
        SweepProps& sp = o.sweep;
        if (const json::Value* pv = sr.get("section")) sp.section = read_profile_path(*pv, sr.at("section"), w);
        if (const json::Value* pv = sr.get("rail")) sp.rail = read_profile_path(*pv, sr.at("rail"), w);
        sr.read("start", sp.start);
        sr.read("end", sp.end);
        sr.read("twist", sp.twist);
        sr.read("scale", sp.scale);
        sr.read_enum("section_kind", kSweepSectionNames, sp.section_kind);
        sr.read("radius", sp.radius);
        sr.read("round_ends", sp.round_ends);
        sr.read("depth", sp.depth);
        sr.read("turns", sp.turns);
        sr.read("coil_start", sp.coil_start);
        sr.read("coil_end", sp.coil_end);
        sr.read("coil_start_range", sp.coil_start_range);
        sr.read("coil_end_range", sp.coil_end_range);
    }
    if (const json::Value* mv = r.get("model")) {
        Reader mr(*mv, r.at("model"), w);
        ModelProps& m = o.model;
        if (const json::Value* f = mr.get("file")) m.file = read_asset_path(*f, mr.at("file"), w);
        mr.read("fit", m.fit);
        mr.read("size", m.size);
        mr.read("units", m.units);
        mr.read("double_sided", m.double_sided);
        mr.read("depth", m.depth);
        if (const json::Value* ms = mr.get("materials")) {
            for (const json::Value& id : ms->as_array()) m.materials.push_back(id.is_string() ? id.as_string() : std::string());
        }
        // 追加した質感スロットとメッシュの割り当て (M1-7)
        each(mr, "slots", [&](const json::Value& sv, const std::string& sp) {
            Reader sr(sv, sp, w);
            ModelSlot s;
            sr.read("id", s.id);
            sr.read("material", s.material);
            if (s.id.empty() || model_slot_index(m, s.id) >= 0) {
                sr.warn(sp + ": 質感スロットの id が無いか、重なっています (読み飛ばします)");
                return;
            }
            m.slots.push_back(std::move(s));
        });
        // glTF のメッシュの名前は、前は JSON に書いてある形 (「赤」が \u8d64) のまま割り当てに書いていた。
        // 今の名前 (エスケープを直したもの) に読み替えて、保存済みの割り当てが外れないようにする
        bool plain_names = false;
        mr.read("plain_names", plain_names);
        const bool escaped = !plain_names && is_gltf(m.file);
        std::set<std::string> seen;  // 同じメッシュの 2 つめは読み飛ばす
        each(mr, "meshes", [&](const json::Value& hv, const std::string& hp) {
            Reader hr(hv, hp, w);
            ModelMeshSlot h;
            hr.read("mesh", h.mesh);
            if (escaped) h.mesh = json::unescape(h.mesh);
            hr.read("slot", h.slot);
            if (model_slot_index(m, h.slot) < 0 || !seen.insert(h.mesh).second) {
                hr.warn(hp + ": 質感スロットが無いか、メッシュが重なっています (読み飛ばします)");
                return;
            }
            m.meshes.push_back(std::move(h));
        });
    }
    if (const json::Value* cv = r.get("camera")) {
        // カメラ (M2-1)。場所はオブジェクトの位置
        Reader cr(*cv, r.at("camera"), w);
        CameraProps& c = o.camera;
        cr.read("target", c.target);
        cr.read("aim", c.aim);
        cr.read("fov", c.fov);
        cr.read("roll", c.roll);
        cr.read("focus", c.focus);
        cr.read("aperture", c.aperture);
        cr.read("focus_range", c.focus_range);
        cr.read("focus_falloff", c.focus_falloff);
        // M2-25b。無ければ初めの値 (前の版と同じ意味)
        cr.read("dof", c.dof);
        cr.read_enum("focus_target", kFocusTargetNames, c.focus_target);
        cr.read("focus_object", c.focus_object);
        cr.read("focus_offset", c.focus_offset);
        cr.read_enum("pull_target", kFocusTargetNames, c.pull_target);
        cr.read("pull_focus", c.pull_focus);
        cr.read("pull_object", c.pull_object);
        cr.read("pull", c.pull);
        cr.read_enum("blur_mode", kBlurModeNames, c.blur_mode);
        cr.read("f_stop", c.f_stop);
        cr.read("blur_max", c.blur_max);
        cr.read("blur_near", c.blur_near);
        // M2-25c
        cr.read_enum("aperture_shape", kApertureShapeNames, c.aperture_shape);
        cr.read("blades", c.blades);
        cr.read("blade_rotation", c.blade_rotation);
        cr.read("blade_round", c.blade_round);
        cr.read("bokeh_aspect", c.bokeh_aspect);
        cr.read("bokeh_rim", c.bokeh_rim);
    }
    if (const json::Value* vv = r.get("volume")) {  // 煙・雲 (M2-55)
        Reader vr(*vv, r.at("volume"), w);
        VolumeProps& c = o.volume;
        vr.read_enum("shape", kVolumeShapeNames, c.shape);
        vr.read("size", c.size);
        vr.read("color", c.color);
        vr.read("density", c.density);
        vr.read("edge", c.edge);
        vr.read("noise", c.noise);
        vr.read("noise_size", c.noise_size);
        vr.read("detail", c.detail);
        vr.read("puff", c.puff);
        vr.read("noise_speed", c.noise_speed);
        vr.read("noise_change", c.noise_change);
        vr.read("light", c.light);
        vr.read("anisotropy", c.anisotropy);
        vr.read("ambient", c.ambient);
        vr.read("shadow", c.shadow);
        vr.read("glow_color", c.glow_color);
        vr.read("glow", c.glow);
    }
    if (const json::Value* mv = r.get("motes")) {  // 空気中の浮遊物 (M2-56)
        Reader mr(*mv, r.at("motes"), w);
        MotesProps& c = o.motes;
        mr.read_enum("shape", kVolumeShapeNames, c.shape);
        mr.read("size", c.size);
        mr.read("edge", c.edge);
        mr.read("count", c.count);
        mr.read("seed", c.seed);
        mr.read("mote_size", c.mote_size);
        mr.read("size_random", c.size_random);
        mr.read("color", c.color);
        mr.read("opacity", c.opacity);
        mr.read("soft", c.soft);
        mr.read("flow", c.flow);
        mr.read("flow_random", c.flow_random);
        mr.read("sway", c.sway);
        mr.read("sway_speed", c.sway_speed);
        mr.read("twinkle", c.twinkle);
        mr.read("twinkle_speed", c.twinkle_speed);
        mr.read("light", c.light);
        mr.read("anisotropy", c.anisotropy);
        mr.read("ambient", c.ambient);
        mr.read("glow_color", c.glow_color);
        mr.read("glow", c.glow);
    }
    if (const json::Value* lv = r.get("light")) {
        Reader lr(*lv, r.at("light"), w);
        LightProps& l = o.light;
        lr.read_enum("type", kLightNames, l.type);
        lr.read("color", l.color);
        lr.read("intensity", l.intensity);
        lr.read("cone", l.cone);
        lr.read("feather", l.feather);
        lr.read_enum("area_shape", kAreaShapeNames, l.area_shape);
        lr.read("width", l.width);
        lr.read("height", l.height);
        lr.read_enum("falloff", kFalloffNames, l.falloff);
        lr.read("radius", l.radius);
        lr.read("falloff_distance", l.falloff_distance);
        lr.read("aim", l.aim);
        lr.read("target", l.target);
        lr.read("fog", l.fog);
        if (const json::Value* f = lr.get("ies")) l.ies = read_asset_path(*f, lr.at("ies"), w);
        if (const json::Value* sv = lr.get("shadow")) {
            Reader sr(*sv, lr.at("shadow"), w);
            sr.read("cast", l.casts_shadows);
            sr.read("darkness", l.shadow_darkness);
            sr.read("diffusion", l.shadow_diffusion);
            sr.read("caustics", l.caustics);
        }
    }
    if (const json::Value* sv = r.get("shadow")) {
        Reader sr(*sv, r.at("shadow"), w);
        sr.read("cast", o.shadow.cast);
        sr.read("receive", o.shadow.receive);
        sr.read("only", o.shadow.only);
    }
    // 変形 (S6-5)。id が無い・重なるものには新しい id を付ける (キーはその id で指す)
    each(r, "deforms", [&](const json::Value& dv, const std::string& dp) {
        Reader dr(dv, dp, w);
        Deformer d;
        dr.read("id", d.id);
        dr.read_enum("type", kDeformTypeNames, d.type);
        d = [&] {
            Deformer def = make_deformer(d.type);
            def.id = d.id;
            return def;
        }();
        dr.read_enum("axis", kDeformAxisNames, d.axis);
        dr.read("enabled", d.enabled);
        dr.read("amount", d.amount);
        if (d.combines()) {  // くり抜き・合体の段 (M2-46)。amount は前の版のための値 (0)
            dr.read_enum("op", kBooleanOpNames, d.op);
            dr.read("object", d.object);
        }
        if (d.scatters()) {  // 散布 (M2-49)。amount は前の版のための値 (0)
            ScatterSettings& s = d.scatter;
            dr.read_enum("area", kScatterAreaNames, s.area);
            dr.read("size", s.size);
            int by = s.by_density ? 1 : 0;
            dr.read_enum("by", kScatterByNames, by);
            s.by_density = by == 1;
            dr.read("count", s.count);
            dr.read("density", s.density);
            dr.read("spacing", s.spacing);
            dr.read("seed", s.seed);
            dr.read("rotation", s.rotation);
            dr.read("rotation_random", s.rotation_random);
            dr.read("scale_min", s.scale_min);
            dr.read("scale_max", s.scale_max);
            // オブジェクトの表面 (M2-50)
            dr.read("surface", s.surface);
            dr.read_enum("facing", kSurfaceFacingNames, s.facing);
            dr.read("slope", s.slope);
            dr.read("align", s.align);
            dr.read_enum("contact", kSurfaceContactNames, s.contact);
            dr.read("lift", s.lift);
            // グループの中の物を混ぜる (M2-51)
            dr.read("mix", s.mix);
            each(dr, "weights", [&](const json::Value& wv, const std::string& wp) {
                Reader wr(wv, wp, w);
                MixWeight m;
                wr.read("object", m.object);
                wr.read("weight", m.weight);
                if (!m.object.empty()) s.weights.push_back(std::move(m));
            });
            dr.read("preview", s.preview);  // プレビューの数 (M2-53)
        }
        dr.read("direction", d.direction);
        dr.read("base", d.base);
        dr.read("wavelength", d.wavelength);
        dr.read("phase", d.phase);
        if (d.type == DeformType::Noise) {
            dr.read_enum("noise", kNoiseKindNames, d.noise);
            dr.read("detail", d.detail);
            d.detail = std::clamp(d.detail, 1, text3d::kMaxNoiseDetail);
            dr.read("axes", d.axes);
            dr.read("offset", d.offset);
        }
        if (d.deforms()) {  // 範囲を広げる量 (M2-83)
            dr.read("range_lo", d.range_lo);
            dr.read("range_hi", d.range_hi);
        }
        const bool taken = std::any_of(o.deforms.begin(), o.deforms.end(), [&](const Deformer& x) { return x.id == d.id; });
        if (d.id.empty() || taken) d.id = next_deformer_id(o.deforms);
        // 変形・くり抜き・合体・散布の段は別に数える
        const auto same = std::count_if(o.deforms.begin(), o.deforms.end(), [&](const Deformer& x) {
            return x.combines() == d.combines() && x.scatters() == d.scatters();
        });
        if (const int limit = d.combines() ? kMaxBooleanSteps : (d.scatters() ? kMaxScatterSteps : kMaxDeformers); same >= limit) {
            dr.warn(dp + (d.combines() ? ": くり抜き・合体は " : (d.scatters() ? ": 散布は " : ": 変形は ")) + std::to_string(limit) +
                    " つまでです (読み飛ばします)");
            return;
        }
        o.deforms.push_back(std::move(d));
    });
    // 文字ごとのカーニング (M2-10)。id が無い・重なるものには新しい id、同じ番号の 2 つめは読み飛ばす
    if (const json::Value* kv = r.get("kerning")) {
        Reader kr(*kv, r.at("kerning"), w);
        kr.read("text", o.kerning.text);
        each(kr, "letters", [&](const json::Value& lv, const std::string& lp) {
            Reader lr(lv, lp, w);
            LetterKern l;
            lr.read("id", l.id);
            lr.read("index", l.index);
            lr.read("x", l.x);
            lr.read("y", l.y);
            if (l.index < 0 || find_kern(o.kerning, l.index)) {
                lr.warn(lp + ": 文字の番号が負か、同じ番号が 2 つあります (読み飛ばします)");
                return;
            }
            const bool taken = std::any_of(o.kerning.letters.begin(), o.kerning.letters.end(),
                                           [&](const LetterKern& x) { return x.id == l.id; });
            if (l.id.empty() || taken) l.id = next_kern_id(o.kerning.letters);
            o.kerning.letters.push_back(std::move(l));
        });
    }
    // 文字分解 (M2-84)
    if (const json::Value* pv = o.type == ObjectType::Text ? r.get("pieces") : nullptr) {
        Reader pr(*pv, r.at("pieces"), w);
        TextPieces& p = o.pieces;
        pr.read("enabled", p.enabled);
        pr.read_enum("order", kPieceOrderNames, p.order);
        pr.read("restart", p.restart);
        pr.read("letter_pivot", p.letter_pivot);
        pr.read("letter_borders", p.letter_borders);
        pr.read("merge", p.merge);
        p.merge = std::clamp(p.merge, 0.0f, kMaxPieceMerge);
        pr.read("text", p.text);
        each(pr, "letters", [&](const json::Value& lv, const std::string& lp) {
            Reader lr(lv, lp, w);
            LetterGroups l;
            lr.read("index", l.index);
            if (l.index < 0 || std::any_of(p.letters.begin(), p.letters.end(), [&](const LetterGroups& x) { return x.index == l.index; })) {
                lr.warn(lp + ": 文字の番号が負か、同じ番号が 2 つあります (読み飛ばします)");
                return;
            }
            each(lr, "groups", [&](const json::Value& g, const std::string&) { l.groups.push_back(static_cast<int>(std::clamp(g.as_number(), 0.0, 100000.0))); });
            p.letters.push_back(std::move(l));
        });
        std::sort(p.letters.begin(), p.letters.end(), [](const LetterGroups& a, const LetterGroups& b) { return a.index < b.index; });
    }
    return o;
}

Camera read_camera(const json::Value& v, const std::string& path, std::vector<std::string>& w) {
    Camera c;
    Reader r(v, path, w);
    r.read("id", c.id);
    r.read("name", c.name);
    r.read("position", c.position);
    r.read("target", c.target);
    r.read("fov", c.fov);
    r.read("roll", c.roll);
    r.read("focus", c.focus);
    r.read("aperture", c.aperture);
    r.read("focus_range", c.focus_range);
    r.read("focus_falloff", c.focus_falloff);
    return c;
}

// 版 5 以前のカメラ (cameras[] の 1 つ) をオブジェクトにする (M2-1)。id・名前はそのまま (キーの行き先も同じ名前)
Object camera_object_from(const Camera& c) {
    Object o = default_camera_object(c.id);
    o.name = c.name;
    o.transform.position = c.position;
    o.camera.target = c.target;
    o.camera.fov = c.fov;
    o.camera.roll = c.roll;
    static_cast<DofProps&>(o.camera) = c;
    return o;
}

// 版 3 以前のライト (lights[] の 1 つ)。読み込み後に migrate_lights でオブジェクトにする
struct LegacyLight {
    std::string id;
    std::string name;
    LightType type = LightType::Directional;
    Vec3 color{1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
    Vec3 position{0.0f, -500.0f, -500.0f};
    Vec3 direction{0.0f, 0.5f, 1.0f};  // 光の進む向き
    float cone = 30.0f;
};

LegacyLight read_legacy_light(const json::Value& v, const std::string& path, std::vector<std::string>& w) {
    LegacyLight l;
    Reader r(v, path, w);
    r.read("id", l.id);
    r.read("name", l.name);
    if (const json::Value* t = r.get("type")) {
        const std::string_view name = t->as_string();
        if (name == "point") l.type = LightType::Point;
        else if (name == "spot") l.type = LightType::Spot;
        else if (name != "directional") r.warn(r.at("type") + " の「" + t->as_string() + "」は知らない種類です (既定のままにします)");
    }
    r.read("color", l.color);
    r.read("intensity", l.intensity);
    r.read("position", l.position);
    r.read("direction", l.direction);
    r.read("cone", l.cone);
    return l;
}

// 動き方 (キーと文字アニメの登場・退場で共通)
void read_ease_curve(Reader& r, EaseCurve& c) {
    if (const json::Value* e = r.get("ease")) {
        if (const std::optional<Ease> ease = ease_from_name(e->as_string())) c.ease = *ease;
        else r.warn(r.at("ease") + " の「" + e->as_string() + "」は知らないイージングです (直線にします)");
    }
    if (const json::Value* b = r.get("bezier")) {
        const json::Array& a = b->as_array();
        if (a.size() == 4) {
            for (std::size_t i = 0; i < 4; ++i) c.bezier[i] = static_cast<float>(a[i].as_number(c.bezier[i]));
        } else {
            r.warn(r.at("bezier") + " は数 4 つの配列ではありません");
        }
    }
    // ベジェ曲線の中継点: [[x, y, 入るハンドルの x, y, 出るハンドルの x, y, 分離 (0/1)], ...]
    if (const json::Value* cv = r.get("curve")) {
        for (const json::Value& e : cv->as_array()) {
            const json::Array& a = e.as_array();
            if (a.size() < 6) {
                r.warn(r.at("curve") + " の中継点は数 6〜7 個の配列です (読み飛ばします)");
                continue;
            }
            CurvePoint p;
            float* dst[6] = {&p.x, &p.y, &p.in_x, &p.in_y, &p.out_x, &p.out_y};
            bool ok = true;
            for (std::size_t i = 0; i < 6; ++i) {
                const double d = a[i].as_number(std::nan(""));
                ok = ok && std::isfinite(d);
                *dst[i] = static_cast<float>(d);
            }
            if (a.size() > 6) p.split = a[6].as_number(0.0) != 0.0 || a[6].as_bool(false);
            if (ok) c.curve.push_back(p);
        }
        std::stable_sort(c.curve.begin(), c.curve.end(), [](const CurvePoint& p1, const CurvePoint& p2) { return p1.x < p2.x; });
    }
    r.read("reverse", c.reverse);
    if (const json::Value* e = r.get("elastic")) {
        Reader er(*e, r.at("elastic"), r.warnings());
        er.read("peak", c.elastic.peak);
        er.read("decay", c.elastic.decay);
        er.read("amplitude", c.elastic.amplitude);
    }
    if (const json::Value* b = r.get("bounce")) {
        Reader br(*b, r.at("bounce"), r.warnings());
        br.read("x", c.bounce.x);
        br.read("y", c.bounce.y);
    }
}

TextAnimator read_text_animator(const json::Value& v, const std::string& path, std::vector<std::string>& w) {
    TextAnimator a;
    Reader r(v, path, w);
    r.read_enum("kind", kTextAnimKindNames, a.kind);
    a = make_text_animator(a.kind, "");
    r.read("id", a.id);
    r.read("object", a.object);  // 無ければダイアログの文字 (M2-81 より前のデータ)
    r.read("name", a.name);
    r.read("enabled", a.enabled);
    r.read_enum("unit", kAnimUnitNames, a.unit);
    r.read_enum("order", kAnimOrderNames, a.order);
    r.read("by_letter", a.by_letter);
    r.read("seed", a.seed);
    r.read_enum("direction", kAnimDirectionNames, a.direction);
    r.read("start", a.start);
    r.read("duration", a.duration);
    r.read("overlap", a.overlap);
    read_ease_curve(r, a.curve);
    // 前の形式 (12/10 の試作): "easing" = ダイアログの文字アニメと同じ名前
    text3d::Easing legacy = text3d::Easing::Custom;
    r.read_enum("easing", kAnimEasingNames, legacy);
    switch (legacy) {
        case text3d::Easing::Linear: a.curve.ease = Ease::Linear; break;
        case text3d::Easing::EaseIn: a.curve.ease = Ease::InCubic; break;
        case text3d::Easing::EaseOut: a.curve.ease = Ease::OutCubic; break;
        case text3d::Easing::EaseInOut: a.curve.ease = Ease::InOutCubic; break;
        case text3d::Easing::BackOut: a.curve.ease = Ease::OutBack; break;
        case text3d::Easing::ElasticOut: a.curve.ease = Ease::Elastic; break;
        case text3d::Easing::BounceOut: a.curve.ease = Ease::Bounce; break;
        case text3d::Easing::Custom:
        case text3d::Easing::Hold: break;  // 前の形式には無い
    }
    r.read("delay", a.delay);
    r.read("bend", a.bend);
    r.read("bend_direction", a.bend_direction);
    r.read("arc_rotate", a.arc_rotate);
    r.read("arc_align", a.arc_align);
    r.read("wiggle_speed", a.wiggle_speed);
    r.read("wiggle_correlation", a.wiggle_correlation);
    r.read("wiggle_scale", a.wiggle_scale);
    r.read("wave_length", a.wave_length);
    r.read("scatter_opacity", a.scatter_opacity);
    r.read("range_start", a.range_start);
    r.read("range_end", a.range_end);
    r.read("range_offset", a.range_offset);
    r.read_enum("range_shape", kRangeShapeNames, a.range_shape);
    r.read("type_speed", a.type_speed);
    r.read("type_fade", a.type_fade);
    r.read("position", a.position);
    r.read("rotation", a.rotation);
    r.read("scale", a.scale);
    r.read("opacity", a.opacity);
    r.read("pivot", a.pivot);
    return a;
}

RenderQuality read_quality(const json::Value& v, const std::string& path, std::vector<std::string>& w, RenderQuality q) {
    Reader r(v, path, w);
    r.read("msaa", q.msaa);
    r.read("ssaa", q.ssaa);
    r.read("shadow_map", q.shadow_map);
    r.read_enum("dof", kDofQualityNames, q.dof);
    r.read("dof_views", q.dof_views);
    r.read("ray_passes", q.ray_passes);
    r.read_enum("crystal", kCrystalQualityNames, q.crystal);
    r.read_enum("reflection", kReflectionQualityNames, q.reflection);
    r.read_enum("fog", kFogQualityNames, q.fog);
    return q;
}

Track read_track(const json::Value& v, const std::string& path, std::vector<std::string>& w) {
    Track t;
    Reader r(v, path, w);
    r.read("target", t.target);
    each(r, "keys", [&](const json::Value& kv, const std::string& kpath) {
        Key k;
        Reader kr(kv, kpath, w);
        kr.read("t", k.t);
        if (const json::Value* val = kr.get("v")) {
            // 1 次元の値は数のまま書いてもよい
            if (val->is_number()) {
                k.v = {static_cast<float>(val->as_number())};
            } else {
                for (const json::Value& e : val->as_array()) {
                    if (e.is_number() && std::isfinite(e.as_number())) k.v.push_back(static_cast<float>(e.as_number()));
                }
            }
        }
        read_ease_curve(kr, k);
        if (!std::isfinite(k.t) || k.v.empty()) {
            kr.warn(kpath + " は時間か値が無いので読み飛ばします");
            return;
        }
        t.keys.push_back(std::move(k));
    });
    std::stable_sort(t.keys.begin(), t.keys.end(), [](const Key& a, const Key& b) { return a.t < b.t; });
    return t;
}

Control read_control(const json::Value& v, const std::string& path, std::vector<std::string>& w) {
    Control c;
    Reader r(v, path, w);
    r.read("id", c.id);
    r.read("name", c.name);
    r.read("default", c.default_value);
    r.read("min", c.min);
    r.read("max", c.max);
    each(r, "bindings", [&](const json::Value& bv, const std::string& bpath) {
        ControlBinding b;
        Reader br(bv, bpath, w);
        br.read("target", b.target);
        br.read("index", b.index);
        br.read("scale", b.scale);
        br.read("offset", b.offset);
        c.bindings.push_back(std::move(b));
    });
    return c;
}

//---------------------------------------------------------------------
//	書く
//---------------------------------------------------------------------
void write_ease_curve(json::Value& v, const EaseCurve& c) {
    v.set("ease", ease_name(c.ease));
    if (c.ease == Ease::Bezier) {
        v.set("bezier", json::Array{json::Value(c.bezier[0]), json::Value(c.bezier[1]), json::Value(c.bezier[2]),
                                     json::Value(c.bezier[3])});
        if (!c.curve.empty()) {
            json::Value& curve = v.set("curve", json::Array{});
            for (const CurvePoint& p : c.curve) {
                curve.push(json::Array{json::Value(p.x), json::Value(p.y), json::Value(p.in_x), json::Value(p.in_y),
                                       json::Value(p.out_x), json::Value(p.out_y), json::Value(p.split ? 1 : 0)});
            }
        }
    }
    if (c.reverse) v.set("reverse", true);
    if (c.ease == Ease::Elastic) {
        json::Value e;
        e.set("peak", c.elastic.peak);
        e.set("decay", c.elastic.decay);
        e.set("amplitude", c.elastic.amplitude);
        v.set("elastic", std::move(e));
    }
    if (c.ease == Ease::Bounce) {
        json::Value b;
        b.set("x", c.bounce.x);
        b.set("y", c.bounce.y);
        v.set("bounce", std::move(b));
    }
}

json::Value vec3(const Vec3& v) { return json::Array{json::Value(v.x), json::Value(v.y), json::Value(v.z)}; }

json::Value shader_value(const Vec3& v) { return vec3(v); }
json::Value shader_value(const text3d::HairlineShape& v) { return name_of(kHairlineShapeNames, v); }
template <class T>
json::Value shader_value(const T& v) {
    return json::Value(v);
}
void write_shader(json::Value& v, const Material& m) {
    // 標準でないとき・種類の値を初めの値から変えたときだけ書く (種類を切り替えて戻しても値が残るように、使っていない種類の値も書く)
    if (m.shader != ShaderType::Standard) v.set("shader", name_of(kShaderTypeNames, m.shader));
    const Material def;
    const auto values = [](const Material& from, ShaderType type) {
        json::Value out;
        for_each_shader_field(from, type, [&](std::string_view key, const auto& value) { out.set(key, shader_value(value)); });
        return out;
    };
    for (int i = 0; i < text3d::kShaderTypeCount; ++i) {
        const auto type = static_cast<ShaderType>(i);
        json::Value now = values(m, type);
        if (json::write(now) != json::write(values(def, type))) v.set(kShaderTypeNames[static_cast<std::size_t>(i)], std::move(now));
    }
}

// 文字の見た目の値 (M2-80) 1 つ
template <class T>
json::Value field_json(const T& value) {
    if constexpr (std::is_enum_v<T>) return name_of(names_of(T{}), value);
    else if constexpr (std::is_same_v<T, std::optional<text3d::MaterialPreset>>) return value ? json::Value(name_of(kMaterialPresetNames, *value)) : json::Value();
    else if constexpr (std::is_same_v<T, Vec3>) return vec3(value);
    else if constexpr (std::is_same_v<T, std::uint32_t>) return json::Value(static_cast<double>(value));
    else return json::Value(value);
}
// 初めの値と違う値だけ out に入れる。for_each_field(構造体, f) は text_style_fields.hpp の表
template <class S, class ForEach>
void set_changed(json::Value& out, const S& now, ForEach&& for_each_field) {
    std::vector<json::Value> base;
    for_each_field(S{}, [&](std::string_view, const auto& value) { base.push_back(field_json(value)); });
    std::size_t i = 0;
    for_each_field(now, [&](std::string_view key, const auto& value) {
        json::Value one = field_json(value);
        if (!(one == base[i++])) out.set(key, std::move(one));
    });
}

void set_changed_border(json::Value& out, const BorderStyle& style) {
    set_changed(out, style, [](const auto& b, const auto& f) { for_each_border_field(b, f); });
}

// シーンの文字の見た目 (M2-80)。初めのままなら null
json::Value text_style_json(const TextStyle& s) {
    json::Value out;
    const auto group = [&out](const char* key, json::Value v) {
        if (v.is_object()) out.set(key, std::move(v));
    };
    set_changed(out, s, [](const auto& x, const auto& f) { for_each_face_field(x, f); });
    {
        json::Value v;
        set_changed(v, s.gradient, [](const auto& x, const auto& f) { for_each_gradient_field(x, f); });
        const auto stops = [](const TextGradientLook& g) {
            json::Value list = json::Array{};
            const int count = std::clamp(g.count, 0, static_cast<int>(g.stops.size()));
            for (int i = 0; i < count; ++i) {
                json::Value one;
                for_each_stop_field(g.stops[static_cast<std::size_t>(i)], [&](std::string_view key, const auto& value) { one.set(key, field_json(value)); });
                list.push(std::move(one));
            }
            return list;
        };
        json::Value now = stops(s.gradient);
        if (!(now == stops(TextGradientLook{}))) v.set("stops", std::move(now));
        group("gradient", std::move(v));
    }
    {
        json::Value v;
        set_changed(v, s.glow, [](const auto& x, const auto& f) { for_each_glow_field(x, f); });
        group("glow", std::move(v));
    }
    {
        json::Value v;
        set_changed(v, s.shine, [](const auto& x, const auto& f) { for_each_shine_field(x, f); });
        group("shine", std::move(v));
    }
    if (const int count = std::clamp(s.pattern_count, 0, static_cast<int>(s.patterns.size())); count > 0) {
        json::Value list;
        for (int i = 0; i < count; ++i) {
            json::Value one = json::Object{};
            set_changed(one, s.patterns[static_cast<std::size_t>(i)], [](const auto& x, const auto& f) { for_each_pattern_field(x, f); });
            list.push(std::move(one));
        }
        out.set("patterns", std::move(list));
    }
    {
        json::Value v;
        set_changed(v, s.anim, [](const auto& x, const auto& f) { for_each_anim_field(x, f); });
        if (!s.anim.custom_curve.empty()) {
            json::Array curve;
            for (const float y : s.anim.custom_curve) curve.emplace_back(y);
            v.set("curve", std::move(curve));
        }
        group("anim", std::move(v));
    }
    return out;
}

AssetPath read_asset_path(const json::Value& v, const std::string& path, std::vector<std::string>& w) {
    AssetPath a;
    if (v.is_string()) {
        // 版 1: 文字列 1 つ (絶対パスか、相対)
        a.path = v.as_string();
        if (is_absolute_path(a.path)) a.absolute = a.path;
        return a;
    }
    Reader r(v, path, w);
    r.read("path", a.path);
    r.read("abs", a.absolute);
    r.read("image", a.image);
    if (a.absolute.empty() && is_absolute_path(a.path)) a.absolute = a.path;
    return a;
}

json::Value asset_path_json(const AssetPath& a) {
    json::Value v;
    v.set("path", a.path);
    if (!a.absolute.empty() && a.absolute != a.path) v.set("abs", a.absolute);
    if (a.image >= 0) v.set("image", a.image);
    return v;
}

// id の末尾の数 (無ければ 0)
std::uint32_t id_serial(const std::string& id) {
    std::size_t i = id.size();
    while (i > 0 && id[i - 1] >= '0' && id[i - 1] <= '9') --i;
    if (i == id.size() || id.size() - i > 9) return 0;
    return static_cast<std::uint32_t>(std::stoul(id.substr(i)));
}

std::uint32_t smallest_free_serial(const Scene& s) {
    std::uint32_t m = 0;
    const auto see = [&](const std::string& id) { m = std::max(m, id_serial(id)); };
    for (const auto& x : s.materials) see(x.id);
    for (const auto& x : s.objects) see(x.id);
    for (const auto& x : s.controls) see(x.id);
    for (const auto& x : s.text_animators) see(x.id);
    return m + 1;
}

// 版 1 → 2。版 1 ではシーンデータの文字のオブジェクトは使われず (描くのはダイアログの文字だけ)、
// 最初の既定のシーンの「3D」(o1) などが残っていることがある。版 2 ではエディタで足した文字として出てしまうので、消す
// (その文字のキーも消す)。ダイアログの文字 (_text) の項目は版 1 には無い
void migrate_from_v1(Scene& s) {
    std::vector<std::string> removed;
    std::erase_if(s.objects, [&](const Object& o) {
        if (o.type != ObjectType::Text || o.id == kTextObjectId) return false;
        removed.push_back(o.id);
        return true;
    });
    if (removed.empty()) return;
    for (Object& o : s.objects) {
        if (std::find(removed.begin(), removed.end(), o.parent) != removed.end()) o.parent.clear();
    }
    std::erase_if(s.animation, [&](const Track& t) {
        const std::string owner = t.target.substr(0, t.target.find('.'));
        return std::find(removed.begin(), removed.end(), owner) != removed.end();
    });
}

// 版 2 以前 → 3。版 3 からは、ダイアログの文字はシーンデータに項目 (_text) があるときだけ描く (一覧の「3Dテキスト」で
// 追加・削除できる)。版 2 以前は項目が無くても先頭に描いていたので、項目を足して今までどおり描く
void migrate_text_slot(Scene& s) {
    for (const Object& o : s.objects) {
        if (o.id == kTextObjectId) return;
    }
    Object text;
    text.id = kTextObjectId;
    text.type = ObjectType::Text;
    s.objects.insert(s.objects.begin(), std::move(text));
}

// 版 6 以前 → 7。質感を割り当てていない前面 (表) は金で描いていた。版 7 からは白 (非金属) なので、金の質感を 1 つ作って
// 割り当て、見た目を保つ (ダイアログの文字 _text の空の枠はダイアログの質感なので、そのまま)。モデルはファイルの 1 つ目の質感の枠
void migrate_unassigned_materials(Scene& s) {
    std::string gold;
    for (Object& o : s.objects) {
        if (o.id == kTextObjectId) continue;
        std::string* front = nullptr;
        switch (o.type) {
            case ObjectType::Text:
            case ObjectType::Shape:
            case ObjectType::Extrude:
            case ObjectType::Revolve:
            case ObjectType::Sweep: front = &o.materials.front; break;
            case ObjectType::Model: front = o.model.materials.empty() ? nullptr : &o.model.materials.front(); break;
            default: break;
        }
        if (!front || find_material(s, *front)) continue;
        if (gold.empty()) {
            Material m;
            m.id = gold = make_unique_id(s, "m");
            m.name = "金";
            apply_preset_values(m, text3d::MaterialPreset::Gold);
            s.materials.push_back(std::move(m));
        }
        *front = gold;
    }
}

// 版 3 以前 → 4。ライトを lights[] からオブジェクト (type light) へ。id はそのままにし、キーとコントロールの
// 結び付けの名前を直す (color → light.color など)。向き (direction) は回転 (rotation) にする。
// 版 3 以前は減衰が無かった (描くのは最初の平行光源だけ) ので、減衰はなしにする
void migrate_lights(Scene& s, const std::vector<LegacyLight>& lights, std::vector<std::string>& w) {
    for (const LegacyLight& old : lights) {
        Object o;
        o.id = old.id;
        o.name = old.name.empty() ? light_type_label(old.type) : old.name;
        o.type = ObjectType::Light;
        o.transform.position = old.position;
        o.transform.rotation = rotation_toward(old.direction);
        o.light.type = old.type;
        o.light.color = old.color;
        o.light.intensity = old.intensity;
        o.light.cone = old.cone;
        o.light.falloff = LightFalloff::None;
        s.objects.push_back(std::move(o));
        const std::string prefix = old.id + ".";
        for (Track& t : s.animation) {
            if (t.target.rfind(prefix, 0) != 0) continue;
            const std::string name = t.target.substr(prefix.size());
            if (name == "color" || name == "intensity" || name == "cone") {
                t.target = prefix + "light." + name;
            } else if (name == "direction") {
                t.target = prefix + "rotation";
                for (Key& k : t.keys) {
                    if (k.v.size() != 3) continue;
                    const Vec3 r = rotation_toward({k.v[0], k.v[1], k.v[2]});
                    k.v = {r.x, r.y, r.z};
                }
            }
        }
        for (Control& c : s.controls) {
            std::erase_if(c.bindings, [&](const ControlBinding& b) {
                if (b.target.rfind(prefix, 0) != 0) return false;
                const std::string name = b.target.substr(prefix.size());
                if (name == "direction") {
                    w.push_back("コントロール「" + c.name + "」のライトの向きへの結び付けは、回転に直せないので外しました");
                    return true;
                }
                return false;
            });
            for (ControlBinding& b : c.bindings) {
                if (b.target.rfind(prefix, 0) != 0) continue;
                const std::string name = b.target.substr(prefix.size());
                if (name == "color" || name == "intensity" || name == "cone") b.target = prefix + "light." + name;
            }
        }
    }
}

// M2-25b より前の (dof の無い) カメラ cameras の被写界深度の決まりを、今の項目に直す (どちらも描く絵は変わらない)。
// キーやコントロールで動かす値はそのまま
void migrate_camera_dof(Scene& s, const std::set<std::string>& cameras) {
    const auto moves = [&](const std::string& target) {
        return std::any_of(s.animation.begin(), s.animation.end(), [&](const Track& t) { return t.target == target; }) ||
               std::any_of(s.controls.begin(), s.controls.end(), [&](const Control& k) {
                   return std::any_of(k.bindings.begin(), k.bindings.end(), [&](const ControlBinding& b) { return b.target == target; });
               });
    };
    for (Object& o : s.objects) {
        if (o.type != ObjectType::Camera || !cameras.count(o.id)) continue;
        CameraProps& c = o.camera;
        // 距離 0 は注視点に合わせる決まりだった
        if (c.focus_target == FocusTarget::Distance && c.focus <= 0.0f && !moves(o.id + ".focus")) c.focus_target = FocusTarget::LookAt;
        // ぼけの強さ 0 は被写界深度なしだった。オフにして、オンにしたときは新しいカメラと同じくレンズの値でぼけるように
        if (c.dof && c.blur_mode == BlurMode::Amount && c.aperture <= 0.0f && !moves(o.id + ".aperture")) {
            c.dof = false;
            c.blur_mode = BlurMode::Lens;
        }
    }
}

// 削除したプロパティ (効果の「影」effects.shadow.*) を指すキーとコントロールの結び付けを捨てる
void drop_removed_targets(Scene& s) {
    const auto removed = [](const std::string& target) { return target.rfind("effects.shadow.", 0) == 0; };
    std::erase_if(s.animation, [&](const Track& t) { return removed(t.target); });
    for (Control& c : s.controls) std::erase_if(c.bindings, [&](const ControlBinding& b) { return removed(b.target); });
}

json::Value transform_json(const Transform& t) {
    json::Value v;
    v.set("position", vec3(t.position));
    v.set("rotation", vec3(t.rotation));
    v.set("scale", vec3(t.scale));
    if (t.pivot.x != 0.0f || t.pivot.y != 0.0f || t.pivot.z != 0.0f) v.set("pivot", vec3(t.pivot));  // 0 なら書かない
    return v;
}

}  // namespace

LoadResult scene_from_json(const json::Value& root, Scene& out) {
    LoadResult res;
    if (!root.is_object()) {
        res.error = "シーンファイルの中身がオブジェクトではありません";
        return res;
    }
    const json::Value* format = root.find("format");
    if (!format || !format->is_number()) {
        res.error = "format (ファイルの版) がありません";
        return res;
    }
    const double version = format->as_number();
    if (version > kSceneFormat) {
        res.error = "新しい版 (format " + std::to_string(static_cast<long long>(version)) +
                    ") のシーンファイルです。プラグインを新しくしてください";
        return res;
    }
    if (version < 1 || version != std::floor(version)) {
        res.error = "format の値が正しくありません";
        return res;
    }
    const int from_version = static_cast<int>(version);

    Scene s;
    std::vector<std::string>& w = res.warnings;
    std::vector<LegacyLight> legacy_lights;
    std::set<std::string> old_dof;  // 前の版の被写界深度で書かれたカメラの id (M2-25b)
    {
        Reader r(root, "", w);
        r.get("format");
        double next_id = 0.0;
        r.read("next_id", next_id);
        if (next_id >= 1.0 && next_id < 4294967295.0) s.next_id = static_cast<std::uint32_t>(next_id);
        if (const json::Value* st = r.get("settings")) {
            Reader sr(*st, "settings", w);
            sr.read("width", s.settings.width);
            sr.read("height", s.settings.height);
            sr.read("fps", s.settings.fps);
            sr.read("duration", s.settings.duration);
        }
        each(r, "materials", [&](const json::Value& v, const std::string& p) { s.materials.push_back(read_material(v, p, w, from_version)); });
        each(r, "objects", [&](const json::Value& v, const std::string& p) {
            s.objects.push_back(read_object(v, p, w));
            const json::Value* camera = v.find("camera");
            if (camera && !camera->find("dof")) old_dof.insert(s.objects.back().id);
        });
        // 版 5 以前のカメラ (版 6 からはオブジェクト。M2-1)。一覧の後ろに足す
        each(r, "cameras", [&](const json::Value& v, const std::string& p) {
            s.objects.push_back(camera_object_from(read_camera(v, p, w)));
            old_dof.insert(s.objects.back().id);
        });
        r.read("active_camera", s.active_camera);
        // 版 3 以前のライト (版 4 からはオブジェクト)
        each(r, "lights", [&](const json::Value& v, const std::string& p) { legacy_lights.push_back(read_legacy_light(v, p, w)); });
        if (const json::Value* e = r.get("environment")) {
            Reader er(*e, "environment", w);
            er.read_enum("preset", kEnvNames, s.environment.preset);
            if (const json::Value* f = er.get("file")) s.environment.file = read_asset_path(*f, er.at("file"), w);
            er.read("resolution", s.environment.resolution);
            // 1024・2048・4096 の近い方 (小さい方) にそろえる
            s.environment.resolution = s.environment.resolution >= 4096 ? 4096 : s.environment.resolution >= 2048 ? 2048 : 1024;
            er.read("intensity", s.environment.intensity);
            er.read("rotation", s.environment.rotation);
            if (const json::Value* a = er.get("adjust")) {
                Reader ar(*a, "environment.adjust", w);
                text3d::EnvAdjust& ad = s.environment.adjust;
                ar.read("tilt_x", ad.tilt_x);
                ar.read("tilt_z", ad.tilt_z);
                ar.read("reflection", ad.reflection);
                ar.read("diffuse", ad.diffuse);
                ar.read("color", ad.tint);
                ar.read("saturation", ad.saturation);
                ar.read("contrast", ad.contrast);
            }
            if (const json::Value* a = er.get("atmosphere")) {
                Reader ar(*a, "environment.atmosphere", w);
                EnvironmentAtmosphere& at = s.environment.atmosphere;
                ar.read("sun_elevation", at.sky.sun_elevation);
                ar.read("sun_size", at.sky.sun_size);
                ar.read("air", at.sky.air);
                ar.read("dust", at.sky.dust);
                ar.read("ozone", at.sky.ozone);
                ar.read("ground", at.sky.ground);
                ar.read("sun_light", at.sun_light);
                ar.read("sun_intensity", at.sun_intensity);
                ar.read("sun_shadows", at.sun_shadows);
            }
            if (const json::Value* b = er.get("background")) {
                Reader br(*b, "environment.background", w);
                br.read("show", s.environment.background.show);
                br.read("blur", s.environment.background.blur);
                br.read("brightness", s.environment.background.brightness);
                br.read("opacity", s.environment.background.opacity);
            }
        }
        if (const json::Value* e = r.get("fog")) {  // M2-54
            Reader fr(*e, "fog", w);
            Fog& f = s.fog;
            fr.read("enabled", f.enabled);
            fr.read("color", f.color);
            fr.read("density", f.density);
            fr.read("start", f.start);
            fr.read("range", f.range);
            fr.read("height_base", f.height_base);
            fr.read("height_fade", f.height_fade);
            fr.read("noise", f.noise);
            fr.read("noise_size", f.noise_size);
            fr.read("noise_speed", f.noise_speed);
            fr.read("noise_change", f.noise_change);
            fr.read("light", f.light);
            fr.read("anisotropy", f.anisotropy);
            fr.read("ambient", f.ambient);
            fr.read("glow", f.glow);
        }
        if (const json::Value* e = r.get("effects")) {
            Reader er(*e, "effects", w);
            er.read("exposure", s.effects.exposure);
            if (const json::Value* b = er.get("bloom")) {
                Reader br(*b, "effects.bloom", w);
                br.read("enabled", s.effects.bloom.enabled);
                br.read("intensity", s.effects.bloom.intensity);
                br.read("threshold", s.effects.bloom.threshold);
                br.read("scatter", s.effects.bloom.scatter);
            }
            if (const json::Value* g = er.get("glint")) {
                Reader gr(*g, "effects.glint", w);
                gr.read("enabled", s.effects.glint.enabled);
                gr.read("intensity", s.effects.glint.intensity);
                gr.read("threshold", s.effects.glint.threshold);
                gr.read("rays", s.effects.glint.rays);
                gr.read("angle", s.effects.glint.angle);
                gr.read("length", s.effects.glint.length);
                gr.read("spacing", s.effects.glint.spacing);
            }
            if (const json::Value* a = er.get("ao")) {
                Reader ar(*a, "effects.ao", w);
                ar.read("enabled", s.effects.ao.enabled);
                ar.read("strength", s.effects.ao.strength);
                ar.read("radius", s.effects.ao.radius);
            }
            (void)er.get("shadow");  // 削除した効果の「影」。警告せずに捨てる
        }
        if (const json::Value* rv = r.get("render")) {
            Reader rr(*rv, "render", w);
            if (const json::Value* q = rr.get("preview")) s.render.preview = read_quality(*q, "render.preview", w, s.render.preview);
            if (const json::Value* q = rr.get("final")) s.render.final = read_quality(*q, "render.final", w, s.render.final);
        }
        each(r, "animation", [&](const json::Value& v, const std::string& p) { s.animation.push_back(read_track(v, p, w)); });
        for (Track& t : s.animation) {
            if (!t.target.ends_with(kTextStringProperty)) continue;  // 文字列のキー (M2-80) は「止める」だけ
            for (Key& k : t.keys) k.hold();
        }
        each(r, "controls", [&](const json::Value& v, const std::string& p) { s.controls.push_back(read_control(v, p, w)); });
        std::unordered_map<std::string, int> anim_count;  // 文字ごとの数
        each(r, "text_animators", [&](const json::Value& v, const std::string& p) {
            TextAnimator a = read_text_animator(v, p, w);
            if (++anim_count[a.object] <= kMaxTextAnimators) {
                s.text_animators.push_back(std::move(a));
            } else {
                w.push_back(p + " は 1 つの文字に掛ける文字アニメの上限 (" + std::to_string(kMaxTextAnimators) + " つ) を超えています (読み飛ばします)");
            }
        });
    }
    if (from_version < 2) migrate_from_v1(s);
    if (from_version < 3) migrate_text_slot(s);
    migrate_lights(s, legacy_lights, w);
    drop_removed_targets(s);
    migrate_camera_dof(s, old_dof);
    // next_id は今ある id の番号より大きくする (手で書いたファイルや古い版のため)
    s.next_id = std::max(s.next_id, smallest_free_serial(s));
    for (std::string& problem : validate(s)) w.push_back(std::move(problem));
    if (from_version < 7) migrate_unassigned_materials(s);  // 無い質感の警告を出した後に
    // 無い親・輪になった親子は外す (警告は validate で出した。S4-4)
    repair_parents(s);
    for (Object& o : s.objects) order_scatter_step(o);
    prune_boolean_steps(s);  // 指す形の無いくり抜き・合体の段 (警告は validate で出した。M2-46)
    prune_text_animators(s);  // 掛ける文字の無い文字アニメ (警告は validate で出した。M2-81)
    out = std::move(s);
    res.ok = true;
    return res;
}

json::Value scene_to_json(const Scene& s) {
    json::Value root;
    root.set("format", kSceneFormat);
    root.set("next_id", static_cast<double>(s.next_id));
    {
        json::Value st;
        st.set("width", s.settings.width);
        st.set("height", s.settings.height);
        st.set("fps", s.settings.fps);
        st.set("duration", s.settings.duration);
        root.set("settings", std::move(st));
    }
    json::Value& materials = root.set("materials", json::Array{});
    for (const Material& m : s.materials) {
        json::Value v;
        v.set("id", m.id);
        v.set("name", m.name);
        if (m.preset) v.set("preset", name_of(kMaterialPresetNames, *m.preset));
        v.set("base_color", vec3(m.base_color));
        v.set("metallic", m.metallic);
        v.set("roughness", m.roughness);
        v.set("emission", vec3(m.emission));
        // ほかの項目 (版 5) は既定値と違うときだけ書く (シーンデータを短く)
        const Material d;
        const auto num = [&](const char* key, float value, float def) {
            if (value != def) v.set(key, value);
        };
        num("opacity", m.opacity, d.opacity);
        num("specular", m.specular, d.specular);
        num("ior", m.ior, d.ior);
        num("occlusion", m.occlusion, d.occlusion);
        num("normal_scale", m.normal_scale, d.normal_scale);
        num("height_scale", m.height_scale, d.height_scale);
        if (m.relief) v.set("relief", true);
        num("transmission", m.transmission, d.transmission);
        num("refraction", m.refraction, d.refraction);
        num("dispersion", m.dispersion, d.dispersion);
        num("thickness", m.thickness, d.thickness);
        num("see_through", m.see_through, d.see_through);
        num("iridescence", m.iridescence, d.iridescence);
        num("film_thickness", m.film_thickness, d.film_thickness);
        num("emission_strength", m.emission_strength, d.emission_strength);
        num("emission_edge", m.emission_edge, d.emission_edge);
        if (m.alpha_mode != d.alpha_mode) v.set("alpha_mode", name_of(kAlphaModeNames, m.alpha_mode));
        num("alpha_cutoff", m.alpha_cutoff, d.alpha_cutoff);
        if (m.double_sided) v.set("double_sided", true);
        if (m.projection != d.projection) v.set("projection", name_of(kUvProjectionNames, m.projection));
        write_shader(v, m);
        // 画像 (M1-5): 既定のままのスロットは書かない (画像を外しても、変えた設定は残す)
        json::Value textures;
        for (std::size_t i = 0; i < m.textures.size(); ++i) {
            if (m.textures[i] == TextureSlot{}) continue;
            textures.set(std::string(texture_key(static_cast<TextureKind>(i))), texture_json(m.textures[i]));
        }
        if (textures.is_object()) v.set("textures", std::move(textures));
        materials.push(std::move(v));
    }
    json::Value& objects = root.set("objects", json::Array{});
    for (const Object& o : s.objects) {
        json::Value v;
        v.set("id", o.id);
        v.set("name", o.name);
        v.set("type", name_of(kObjectTypeNames, o.type));
        if (!o.parent.empty()) v.set("parent", o.parent);
        v.set("visible", o.visible);
        if (o.locked) v.set("locked", true);
        // 出す範囲 (M2-5): 既定 (0 から終わりなし) と違うときだけ書く
        if (o.time_in != 0.0f) v.set("time_in", o.time_in);
        if (o.time_out >= 0.0f) v.set("time_out", o.time_out);
        // くり抜き・合体 (S6-6): グループのオン・中の形の組み合わせ方 (既定の「引く」でないときだけ)
        if (o.boolean) v.set("boolean", true);
        if (o.boolean_op != BooleanOp::Subtract) v.set("boolean_op", std::string(boolean_op_name(o.boolean_op)));
        if (o.type != ObjectType::Light) {
            // 影 (S4-6): 既定 (落とす・受ける・影だけでない) と違うときだけ書く
            const ShadowFlags def;
            if (o.shadow.cast != def.cast || o.shadow.receive != def.receive || o.shadow.only != def.only) {
                json::Value sv;
                sv.set("cast", o.shadow.cast);
                sv.set("receive", o.shadow.receive);
                sv.set("only", o.shadow.only);
                v.set("shadow", std::move(sv));
            }
            if (!o.deforms.empty()) {
                json::Array list;
                for (const Deformer& d : o.deforms) {
                    json::Value dv;
                    dv.set("id", d.id);
                    dv.set("type", std::string(kDeformTypeNames[static_cast<std::size_t>(d.type)]));
                    if (d.scatters()) {  // 散布 (M2-49)
                        const ScatterSettings& f = d.scatter;
                        if (!d.enabled) dv.set("enabled", false);
                        dv.set("area", std::string(kScatterAreaNames[static_cast<std::size_t>(f.area)]));
                        dv.set("size", vec3(f.size));
                        dv.set("by", std::string(kScatterByNames[f.by_density ? 1 : 0]));
                        dv.set("count", f.count);
                        dv.set("density", f.density);
                        dv.set("spacing", f.spacing);
                        dv.set("seed", f.seed);
                        dv.set("rotation", vec3(f.rotation));
                        dv.set("rotation_random", vec3(f.rotation_random));
                        dv.set("scale_min", f.scale_min);
                        dv.set("scale_max", f.scale_max);
                        static const ScatterSettings kDef;
                        if (f.on_surface() || f.surface != kDef.surface || f.facing != kDef.facing || f.slope != kDef.slope || f.align != kDef.align ||
                            f.contact != kDef.contact || f.lift != kDef.lift) {  // オブジェクトの表面 (M2-50)
                            dv.set("surface", f.surface);
                            dv.set("facing", std::string(kSurfaceFacingNames[static_cast<std::size_t>(f.facing)]));
                            dv.set("slope", f.slope);
                            dv.set("align", f.align);
                            dv.set("contact", std::string(kSurfaceContactNames[static_cast<std::size_t>(f.contact)]));
                            dv.set("lift", f.lift);
                        }
                        if (f.mix) dv.set("mix", true);  // グループの中の物を混ぜる (M2-51)
                        if (!f.weights.empty()) {
                            json::Array weights;
                            for (const MixWeight& m : f.weights) {
                                json::Value mv;
                                mv.set("object", m.object);
                                mv.set("weight", m.weight);
                                weights.push_back(std::move(mv));
                            }
                            dv.set("weights", std::move(weights));
                        }
                        if (f.preview != kDef.preview) dv.set("preview", f.preview);  // プレビューの数 (M2-53)
                        dv.set("amount", 0.0f);  // くり抜き・合体と同じく、前の版で曲がらないように
                        list.push_back(std::move(dv));
                        continue;
                    }
                    if (d.combines()) {  // くり抜き・合体の段 (M2-46)
                        dv.set("op", std::string(boolean_op_name(d.op)));
                        dv.set("object", d.object);
                        if (!d.enabled) dv.set("enabled", false);
                        // この種類を知らない前の版は「曲げ」として読む。既定の 90 度で曲がらないように 0 を書いておく
                        dv.set("amount", 0.0f);
                        list.push_back(std::move(dv));
                        continue;
                    }
                    const bool noise = d.type == DeformType::Noise;
                    if (!noise) dv.set("axis", std::string(kDeformAxisNames[static_cast<std::size_t>(d.axis)]));
                    if (!d.enabled) dv.set("enabled", false);
                    dv.set("amount", d.amount);
                    if (d.type == DeformType::Bend || d.type == DeformType::Wave) dv.set("direction", d.direction);
                    if (!noise) dv.set("base", d.base);
                    if (d.type == DeformType::Wave || noise) {
                        dv.set("wavelength", d.wavelength);
                        dv.set("phase", d.phase);
                    }
                    if (noise) {
                        dv.set("noise", std::string(kNoiseKindNames[static_cast<std::size_t>(d.noise)]));
                        dv.set("detail", d.detail);
                        dv.set("axes", vec3(d.axes));
                        dv.set("offset", vec3(d.offset));
                    }
                    if (d.widened()) {
                        dv.set("range_lo", vec3(d.range_lo));
                        dv.set("range_hi", vec3(d.range_hi));
                    }
                    list.push_back(std::move(dv));
                }
                v.set("deforms", std::move(list));
            }
        }
        if (o.type == ObjectType::Text && !o.kerning.empty()) {
            // 文字ごとのカーニング (M2-10。ダイアログの文字も)
            json::Value kv;
            kv.set("text", o.kerning.text);
            json::Array list;
            for (const LetterKern& l : o.kerning.letters) {
                json::Value lv;
                lv.set("id", l.id);
                lv.set("index", l.index);
                lv.set("x", l.x);
                lv.set("y", l.y);
                list.push_back(std::move(lv));
            }
            kv.set("letters", std::move(list));
            v.set("kerning", std::move(kv));
        }
        if (o.type == ObjectType::Text) {  // 文字分解 (M2-84。ダイアログの文字も)。初めの値は書かない
            const TextPieces& p = o.pieces;
            json::Value pv;
            if (p.enabled) pv.set("enabled", true);
            if (p.order != text3d::PieceOrder::Left) pv.set("order", name_of(kPieceOrderNames, p.order));
            if (p.restart) pv.set("restart", true);
            if (p.letter_pivot) pv.set("letter_pivot", true);
            if (p.letter_borders) pv.set("letter_borders", true);
            if (p.merge != 0.0f) pv.set("merge", p.merge);
            if (!p.letters.empty()) {
                pv.set("text", p.text);
                json::Array list;
                for (const LetterGroups& l : p.letters) {
                    json::Value lv;
                    lv.set("index", l.index);
                    json::Array groups;
                    for (const int g : l.groups) groups.emplace_back(g);
                    lv.set("groups", std::move(groups));
                    list.push_back(std::move(lv));
                }
                pv.set("letters", std::move(list));
            }
            if (pv.is_object()) v.set("pieces", std::move(pv));
        }
        if (o.id == kTextObjectId) {
            // ダイアログの文字: 並び・名前・親・表示・ピボットと質感の割り当てだけ (位置や文字はダイアログのもの)
            const Vec3& pv = o.transform.pivot;
            if (pv.x != 0.0f || pv.y != 0.0f || pv.z != 0.0f) {
                json::Value t;
                t.set("pivot", vec3(pv));
                v.set("transform", std::move(t));
            }
            // 割り当てた一覧の質感 (M1-10)。割り当てた枠だけ書く
            json::Value faces;
            const auto face = [&](const char* key, const std::string& id) {
                if (!id.empty()) faces.set(key, id);
            };
            face("front", o.materials.front);
            face("bevel", o.materials.bevel);
            face("side", o.materials.side);
            face("back", o.materials.back);
            if (faces.is_object()) v.set("materials", std::move(faces));
            std::size_t used = o.borders.size();
            while (used > 0 && o.borders[used - 1].material.empty()) --used;
            if (used > 0) {
                json::Array list;
                for (std::size_t i = 0; i < used; ++i) {
                    json::Value one;
                    one.set("material", o.borders[i].material);
                    list.push_back(std::move(one));
                }
                v.set("borders", std::move(list));
            }
            objects.push(std::move(v));
            continue;
        }
        v.set("transform", transform_json(o.transform));
        if (o.type == ObjectType::Text || o.type == ObjectType::Extrude) {
            if (o.type == ObjectType::Text) {
                json::Value t;
                t.set("string", o.text.string);
                t.set("font", o.text.font);
                t.set("size", o.text.size);
                t.set("depth", o.text.depth);
                t.set("letter_spacing", o.text.letter_spacing);
                t.set("line_spacing", o.text.line_spacing);
                t.set("align", name_of(kAlignNames, o.text.align));
                if (!o.text.strings.empty()) {
                    json::Array list;
                    for (const std::string& one : o.text.strings) list.emplace_back(one);
                    t.set("strings", std::move(list));
                }
                if (o.text.string_index != 0.0f) t.set("string_index", o.text.string_index);
                if (const Vec3& f = o.text.offset; f.x != 0.0f || f.y != 0.0f || f.z != 0.0f) t.set("offset", vec3(f));
                v.set("text", std::move(t));
            } else {
                const ExtrudeProps& e = o.extrude;
                json::Value ev;
                ev.set("kind", name_of(kProfileKindNames, e.kind));
                ev.set("size", vec3(e.size));
                ev.set("sides", e.sides);
                ev.set("inner", e.inner);
                ev.set("corner", e.corner);
                ev.set("frame", e.frame);
                if (e.kind == ProfileKind::Path) ev.set("path", write_profile_path(e.path));
                v.set("extrude", std::move(ev));
            }
            if (o.part) {  // 文字列から分けたもの (M2-83)
                json::Value pv;
                pv.set("lo", vec3(o.part->lo));
                pv.set("hi", vec3(o.part->hi));
                const auto place = [&](const char* key, const text3d::UnitPlace& u) {
                    if (u.count > 0) pv.set(key, json::Array{json::Value(u.index), json::Value(u.count)});
                };
                place("letter", o.part->letter);
                place("word", o.part->word);
                place("line", o.part->line);
                if (o.part_own) pv.set("own", true);
                if (const text3d::PiecePlace& p = o.part->pieces; p.count > 0) {  // 文字分解 (M2-84)
                    json::Array list;
                    for (const int n : {p.count, p.most, p.first, p.center, p.outside}) list.emplace_back(n);
                    pv.set("pieces", std::move(list));
                }
                if (o.part->border_step > 0) pv.set("border_step", o.part->border_step);
                v.set("part", std::move(pv));
            }
            json::Value b;
            b.set("profile", name_of(kBevelNames, o.bevel.profile));
            b.set("width", o.bevel.width);
            b.set("depth", o.bevel.depth);
            b.set("segments", o.bevel.segments);
            b.set("sides", name_of(kBevelSidesNames, o.bevel.sides));
            b.set("quality", name_of(kBevelQualityNames, o.bevel.quality));
            b.set("notch", name_of(kBevelNotchNames, o.bevel.notch));
            v.set("bevel", std::move(b));
            v.set("border_join", name_of(kJoinNames, o.border_join));
            json::Value& borders = v.set("borders", json::Array{});
            for (const Border& br : o.borders) {
                json::Value bv;
                bv.set("width", br.width);
                bv.set("step_back", br.step_back);
                bv.set("thickness", br.thickness);
                bv.set("bevel", br.bevel);
                bv.set("bevel_profile", name_of(kBevelNames, br.bevel_profile));
                bv.set("material", br.material);
                if (o.type == ObjectType::Text) set_changed_border(bv, br.style);
                borders.push(std::move(bv));
            }
            json::Value m;
            m.set("front", o.materials.front);
            m.set("bevel", o.materials.bevel);
            m.set("side", o.materials.side);
            m.set("back", o.materials.back);
            v.set("materials", std::move(m));
            if (o.type == ObjectType::Text) {
                if (json::Value look = text_style_json(o.style); look.is_object()) v.set("look", std::move(look));
            }
        } else if (o.type == ObjectType::Revolve) {
            const RevolveProps& rp = o.revolve;
            json::Value rv;
            rv.set("path", write_profile_path(rp.path));
            rv.set("angle", rp.angle);
            rv.set("segments", rp.segments);
            v.set("revolve", std::move(rv));
            json::Value m;
            m.set("front", o.materials.front);
            m.set("side", o.materials.side);
            m.set("back", o.materials.back);
            v.set("materials", std::move(m));
        } else if (o.type == ObjectType::Sweep) {
            const SweepProps& sp = o.sweep;
            json::Value sv;
            sv.set("section", write_profile_path(sp.section));
            sv.set("rail", write_profile_path(sp.rail));
            sv.set("start", sp.start);
            sv.set("end", sp.end);
            sv.set("twist", sp.twist);
            sv.set("scale", sp.scale);
            // 断面の円・端の丸め (M2-7)。使うときだけ書く
            if (sp.section_kind != SweepSectionKind::Path) {
                sv.set("section_kind", name_of(kSweepSectionNames, sp.section_kind));
                sv.set("radius", sp.radius);
            }
            if (sp.round_ends) sv.set("round_ends", true);
            // 奥行き・巻き数 (12/22 螺旋)。初めの値でなければ書く
            if (sp.depth != 0.0f) sv.set("depth", sp.depth);
            if (sp.turns != 1.0f) sv.set("turns", sp.turns);
            // 巻く半径 (M2-16)。同じく初めの値でなければ書く
            const SweepProps initial;
            if (sp.coil_start != initial.coil_start) sv.set("coil_start", sp.coil_start);
            if (sp.coil_end != initial.coil_end) sv.set("coil_end", sp.coil_end);
            if (sp.coil_start_range != initial.coil_start_range) sv.set("coil_start_range", sp.coil_start_range);
            if (sp.coil_end_range != initial.coil_end_range) sv.set("coil_end_range", sp.coil_end_range);
            v.set("sweep", std::move(sv));
            json::Value m;
            m.set("front", o.materials.front);
            m.set("side", o.materials.side);
            m.set("back", o.materials.back);
            v.set("materials", std::move(m));
        } else if (o.type == ObjectType::Shape) {
            json::Value sv;
            sv.set("kind", name_of(kShapeKindNames, o.shape.kind));
            sv.set("size", vec3(o.shape.size));
            sv.set("segments", o.shape.segments);
            sv.set("rings", o.shape.rings);
            sv.set("roundness", o.shape.roundness);
            sv.set("round_segments", o.shape.round_segments);
            if (o.shape.size_link) sv.set("size_link", true);  // オンのときだけ書く
            // 宝石・水晶の値 (M2-43)。その図形か、値を変えてあるときだけ書く (種類を戻したときに値が残るように)
            if (o.shape.kind == BasicShapeKind::Gem || !(o.shape.gem == GemShape{})) {
                json::Value gv;
                gv.set("cut", name_of(kGemCutNames, o.shape.gem.cut));
                gv.set("table", o.shape.gem.table);
                gv.set("crown", o.shape.gem.crown);
                gv.set("girdle", o.shape.gem.girdle);
                sv.set("gem", std::move(gv));
            }
            if (const QuartzShape& q = o.shape.quartz; o.shape.kind == BasicShapeKind::Quartz || !(q == QuartzShape{})) {
                json::Value qv;
                qv.set("sides", q.sides);
                qv.set("tip", q.tip);
                qv.set("double_ended", q.double_ended);
                qv.set("irregular", q.irregular);
                qv.set("count", q.count);
                qv.set("spread", q.spread);
                qv.set("seed", q.seed);
                sv.set("quartz", std::move(qv));
            }
            v.set("shape", std::move(sv));
            json::Value m;
            m.set("front", o.materials.front);
            v.set("materials", std::move(m));
        } else if (o.type == ObjectType::Model) {
            const ModelProps& m = o.model;
            json::Value mv;
            mv.set("file", asset_path_json(m.file));
            mv.set("fit", m.fit);
            mv.set("size", m.size);
            mv.set("units", m.units);
            if (m.double_sided) mv.set("double_sided", true);
            mv.set("depth", m.depth);
            json::Value& ids = mv.set("materials", json::Array{});
            for (const std::string& id : m.materials) ids.push(id);
            if (!m.slots.empty()) {
                json::Value& slots = mv.set("slots", json::Array{});
                for (const ModelSlot& slot : m.slots) {
                    json::Value sv;
                    sv.set("id", slot.id);
                    if (!slot.material.empty()) sv.set("material", slot.material);
                    slots.push(std::move(sv));
                }
            }
            if (!m.meshes.empty()) {
                if (is_gltf(m.file)) mv.set("plain_names", true);  // エスケープを直した名前で書いている (無ければ前の形。read_object)
                json::Value& meshes = mv.set("meshes", json::Array{});
                for (const ModelMeshSlot& h : m.meshes) {
                    json::Value hv;
                    hv.set("mesh", h.mesh);
                    hv.set("slot", h.slot);
                    meshes.push(std::move(hv));
                }
            }
            v.set("model", std::move(mv));
            json::Value b;  // SVG のベベル (文字と同じ書き方)
            b.set("profile", name_of(kBevelNames, o.bevel.profile));
            b.set("width", o.bevel.width);
            b.set("depth", o.bevel.depth);
            b.set("segments", o.bevel.segments);
            b.set("sides", name_of(kBevelSidesNames, o.bevel.sides));
            b.set("quality", name_of(kBevelQualityNames, o.bevel.quality));
            b.set("notch", name_of(kBevelNotchNames, o.bevel.notch));
            v.set("bevel", std::move(b));
        } else if (o.type == ObjectType::Camera) {
            const CameraProps& c = o.camera;
            json::Value cv;
            cv.set("target", vec3(c.target));
            if (!c.aim) cv.set("aim", false);
            cv.set("fov", c.fov);
            if (c.roll != 0.0f) cv.set("roll", c.roll);
            cv.set("focus", c.focus);
            cv.set("aperture", c.aperture);
            cv.set("focus_range", c.focus_range);
            cv.set("focus_falloff", c.focus_falloff);
            // M2-25b。dof はいつも書く (無ければ前の版のデータ)。ほかは初めの値と違うときだけ
            static const DofProps kDof;
            cv.set("dof", c.dof);
            if (c.focus_target != kDof.focus_target) cv.set("focus_target", name_of(kFocusTargetNames, c.focus_target));
            if (!c.focus_object.empty()) cv.set("focus_object", c.focus_object);
            if (c.focus_offset != kDof.focus_offset) cv.set("focus_offset", c.focus_offset);
            if (c.pull_target != kDof.pull_target) cv.set("pull_target", name_of(kFocusTargetNames, c.pull_target));
            if (c.pull_focus != kDof.pull_focus) cv.set("pull_focus", c.pull_focus);
            if (!c.pull_object.empty()) cv.set("pull_object", c.pull_object);
            if (c.pull != kDof.pull) cv.set("pull", c.pull);
            if (c.blur_mode != kDof.blur_mode) cv.set("blur_mode", name_of(kBlurModeNames, c.blur_mode));
            if (c.f_stop != kDof.f_stop) cv.set("f_stop", c.f_stop);
            if (c.blur_max != kDof.blur_max) cv.set("blur_max", c.blur_max);
            if (c.blur_near != kDof.blur_near) cv.set("blur_near", c.blur_near);
            if (c.aperture_shape != kDof.aperture_shape) cv.set("aperture_shape", name_of(kApertureShapeNames, c.aperture_shape));
            if (c.blades != kDof.blades) cv.set("blades", c.blades);
            if (c.blade_rotation != kDof.blade_rotation) cv.set("blade_rotation", c.blade_rotation);
            if (c.blade_round != kDof.blade_round) cv.set("blade_round", c.blade_round);
            if (c.bokeh_aspect != kDof.bokeh_aspect) cv.set("bokeh_aspect", c.bokeh_aspect);
            if (c.bokeh_rim != kDof.bokeh_rim) cv.set("bokeh_rim", c.bokeh_rim);
            v.set("camera", std::move(cv));
        } else if (o.type == ObjectType::Volume) {
            const VolumeProps& c = o.volume;
            json::Value vv;
            vv.set("shape", name_of(kVolumeShapeNames, c.shape));
            vv.set("size", vec3(c.size));
            vv.set("color", vec3(c.color));
            vv.set("density", c.density);
            vv.set("edge", c.edge);
            vv.set("noise", c.noise);
            vv.set("noise_size", c.noise_size);
            vv.set("detail", c.detail);
            vv.set("puff", c.puff);
            vv.set("noise_speed", vec3(c.noise_speed));
            vv.set("noise_change", c.noise_change);
            vv.set("light", c.light);
            vv.set("anisotropy", c.anisotropy);
            vv.set("ambient", c.ambient);
            vv.set("shadow", c.shadow);
            vv.set("glow_color", vec3(c.glow_color));
            vv.set("glow", c.glow);
            v.set("volume", std::move(vv));
        } else if (o.type == ObjectType::Motes) {
            const MotesProps& c = o.motes;
            json::Value mv;
            mv.set("shape", name_of(kVolumeShapeNames, c.shape));
            mv.set("size", vec3(c.size));
            mv.set("edge", c.edge);
            mv.set("count", c.count);
            mv.set("seed", c.seed);
            mv.set("mote_size", c.mote_size);
            mv.set("size_random", c.size_random);
            mv.set("color", vec3(c.color));
            mv.set("opacity", c.opacity);
            mv.set("soft", c.soft);
            mv.set("flow", vec3(c.flow));
            mv.set("flow_random", c.flow_random);
            mv.set("sway", c.sway);
            mv.set("sway_speed", c.sway_speed);
            mv.set("twinkle", c.twinkle);
            mv.set("twinkle_speed", c.twinkle_speed);
            mv.set("light", c.light);
            mv.set("anisotropy", c.anisotropy);
            mv.set("ambient", c.ambient);
            mv.set("glow_color", vec3(c.glow_color));
            mv.set("glow", c.glow);
            v.set("motes", std::move(mv));
        } else if (o.type == ObjectType::Light) {
            const LightProps& l = o.light;
            json::Value lv;
            lv.set("type", name_of(kLightNames, l.type));
            lv.set("color", vec3(l.color));
            lv.set("intensity", l.intensity);
            if (l.type == LightType::Spot) {
                lv.set("cone", l.cone);
                lv.set("feather", l.feather);
            }
            if (l.type == LightType::Area) {
                lv.set("area_shape", name_of(kAreaShapeNames, l.area_shape));
                lv.set("width", l.width);
                lv.set("height", l.height);
            }
            if (l.type == LightType::Point || l.type == LightType::Spot || l.type == LightType::Area) {
                lv.set("falloff", name_of(kFalloffNames, l.falloff));
                lv.set("radius", l.radius);
                lv.set("falloff_distance", l.falloff_distance);
            }
            // 注視点 (M2-3): 使うか、値があるときだけ書く (前の版と同じ文字のまま)
            if (l.aim) lv.set("aim", true);
            if (l.aim || l.target.x != 0.0f || l.target.y != 0.0f || l.target.z != 0.0f) lv.set("target", vec3(l.target));
            if (!l.ies.empty()) lv.set("ies", asset_path_json(l.ies));
            if (l.type != LightType::Ambient) {
                json::Value sv;
                sv.set("cast", l.casts_shadows);
                sv.set("darkness", l.shadow_darkness);
                sv.set("diffusion", l.shadow_diffusion);
                if (l.caustics != 100.0f) sv.set("caustics", l.caustics);  // 初めの値なら書かない (前の版と同じ文字のまま)
                lv.set("shadow", std::move(sv));
                if (l.fog != 100.0f) lv.set("fog", l.fog);  // 初めの値なら書かない
            }
            v.set("light", std::move(lv));
        }
        objects.push(std::move(v));
    }
    root.set("active_camera", s.active_camera);
    {
        json::Value e;
        e.set("preset", name_of(kEnvNames, s.environment.preset));
        if (!s.environment.file.empty()) e.set("file", asset_path_json(s.environment.file));
        if (s.environment.resolution != Environment{}.resolution) e.set("resolution", s.environment.resolution);
        e.set("intensity", s.environment.intensity);
        e.set("rotation", s.environment.rotation);
        if (const text3d::EnvAdjust& ad = s.environment.adjust; ad != text3d::EnvAdjust{}) {
            json::Value a;
            a.set("tilt_x", ad.tilt_x);
            a.set("tilt_z", ad.tilt_z);
            a.set("reflection", ad.reflection);
            a.set("diffuse", ad.diffuse);
            a.set("color", vec3(ad.tint));
            a.set("saturation", ad.saturation);
            a.set("contrast", ad.contrast);
            e.set("adjust", std::move(a));
        }
        if (const EnvironmentAtmosphere& at = s.environment.atmosphere; at != EnvironmentAtmosphere{}) {
            json::Value a;
            a.set("sun_elevation", at.sky.sun_elevation);
            a.set("sun_size", at.sky.sun_size);
            a.set("air", at.sky.air);
            a.set("dust", at.sky.dust);
            a.set("ozone", at.sky.ozone);
            a.set("ground", vec3(at.sky.ground));
            a.set("sun_light", at.sun_light);
            a.set("sun_intensity", at.sun_intensity);
            a.set("sun_shadows", at.sun_shadows);
            e.set("atmosphere", std::move(a));
        }
        if (const EnvironmentBackground& bg = s.environment.background; bg != EnvironmentBackground{}) {
            json::Value b;
            b.set("show", bg.show);
            b.set("blur", bg.blur);
            b.set("brightness", bg.brightness);
            b.set("opacity", bg.opacity);
            e.set("background", std::move(b));
        }
        root.set("environment", std::move(e));
    }
    {
        Fog f = s.fog;
        f.noise_moved = {};  // 時間で決まる値は書かない
        f.noise_turned = 0.0f;
        if (f != Fog{}) {
            json::Value e;
            e.set("enabled", f.enabled);
            e.set("color", vec3(f.color));
            e.set("density", f.density);
            e.set("start", f.start);
            e.set("range", f.range);
            e.set("height_base", f.height_base);
            e.set("height_fade", f.height_fade);
            e.set("noise", f.noise);
            e.set("noise_size", f.noise_size);
            e.set("noise_speed", vec3(f.noise_speed));
            e.set("noise_change", f.noise_change);
            e.set("light", f.light);
            e.set("anisotropy", f.anisotropy);
            e.set("ambient", f.ambient);
            e.set("glow", f.glow);
            root.set("fog", std::move(e));
        }
    }
    {
        json::Value e;
        e.set("exposure", s.effects.exposure);
        // オンとオフは、オフのときだけ書く (前のデータには無い。無ければオン)
        json::Value b;
        if (!s.effects.bloom.enabled) b.set("enabled", false);
        b.set("intensity", s.effects.bloom.intensity);
        b.set("threshold", s.effects.bloom.threshold);
        b.set("scatter", s.effects.bloom.scatter);
        e.set("bloom", std::move(b));
        json::Value g;
        if (!s.effects.glint.enabled) g.set("enabled", false);
        g.set("intensity", s.effects.glint.intensity);
        g.set("threshold", s.effects.glint.threshold);
        g.set("rays", s.effects.glint.rays);
        g.set("angle", s.effects.glint.angle);
        g.set("length", s.effects.glint.length);
        g.set("spacing", s.effects.glint.spacing);
        e.set("glint", std::move(g));
        json::Value a;
        if (!s.effects.ao.enabled) a.set("enabled", false);
        a.set("strength", s.effects.ao.strength);
        a.set("radius", s.effects.ao.radius);
        e.set("ao", std::move(a));
        root.set("effects", std::move(e));
    }
    {
        const auto quality = [](const RenderQuality& q) {
            json::Value v;
            v.set("msaa", q.msaa);
            v.set("ssaa", q.ssaa);
            v.set("shadow_map", q.shadow_map);
            if (q.dof != DofQuality::Standard) v.set("dof", name_of(kDofQualityNames, q.dof));
            if (q.dof_views != RenderQuality{}.dof_views) v.set("dof_views", q.dof_views);
            if (q.ray_passes != 0) v.set("ray_passes", q.ray_passes);
            if (q.crystal != CrystalQuality::Light) v.set("crystal", name_of(kCrystalQualityNames, q.crystal));
            if (q.reflection != ReflectionQuality::Off) v.set("reflection", name_of(kReflectionQualityNames, q.reflection));
            if (q.fog != FogQuality::Standard) v.set("fog", name_of(kFogQualityNames, q.fog));
            return v;
        };
        json::Value r;
        r.set("preview", quality(s.render.preview));
        r.set("final", quality(s.render.final));
        root.set("render", std::move(r));
    }
    json::Value& animation = root.set("animation", json::Array{});
    for (const Track& t : s.animation) {
        json::Value v;
        v.set("target", t.target);
        json::Value& keys = v.set("keys", json::Array{});
        for (const Key& k : t.keys) {
            json::Value kv;
            kv.set("t", k.t);
            json::Value& val = kv.set("v", json::Array{});
            for (const float f : k.v) val.push(f);
            write_ease_curve(kv, k);
            keys.push(std::move(kv));
        }
        animation.push(std::move(v));
    }
    json::Value& controls = root.set("controls", json::Array{});
    for (const Control& c : s.controls) {
        json::Value v;
        v.set("id", c.id);
        v.set("name", c.name);
        v.set("default", c.default_value);
        v.set("min", c.min);
        v.set("max", c.max);
        json::Value& bindings = v.set("bindings", json::Array{});
        for (const ControlBinding& b : c.bindings) {
            json::Value bv;
            bv.set("target", b.target);
            bv.set("index", b.index);
            bv.set("scale", b.scale);
            bv.set("offset", b.offset);
            bindings.push(std::move(bv));
        }
        controls.push(std::move(v));
    }
    if (!s.text_animators.empty()) {  // 無ければ書かない (前の版のシーンデータと同じ中身になるように)
        json::Value& anims = root.set("text_animators", json::Array{});
        for (const TextAnimator& a : s.text_animators) {
            json::Value v;
            v.set("id", a.id);
            if (a.object != kTextObjectId) v.set("object", a.object);  // ダイアログの文字なら書かない (前の版と同じ中身)
            v.set("name", a.name);
            v.set("enabled", a.enabled);
            v.set("kind", name_of(kTextAnimKindNames, a.kind));
            v.set("unit", name_of(kAnimUnitNames, a.unit));
            v.set("order", name_of(kAnimOrderNames, a.order));
            if (a.by_letter) v.set("by_letter", true);  // 文字分解 (M2-84)
            v.set("seed", a.seed);
            if (a.kind == TextAnimKind::Entrance) {
                v.set("direction", name_of(kAnimDirectionNames, a.direction));
                v.set("start", a.start);
                v.set("duration", a.duration);
                v.set("overlap", a.overlap);
                write_ease_curve(v, a.curve);
            } else if (a.kind == TextAnimKind::Arc) {
                v.set("bend", a.bend);
                v.set("bend_direction", a.bend_direction);
                v.set("arc_rotate", a.arc_rotate);
                v.set("arc_align", a.arc_align);
            } else if (a.kind == TextAnimKind::Wiggle) {
                v.set("wiggle_speed", a.wiggle_speed);
                v.set("wiggle_correlation", a.wiggle_correlation);
                v.set("wiggle_scale", a.wiggle_scale);
            } else if (a.kind == TextAnimKind::Wave) {
                v.set("wiggle_speed", a.wiggle_speed);
                v.set("wave_length", a.wave_length);
                v.set("wiggle_scale", a.wiggle_scale);
            } else if (a.kind == TextAnimKind::Scatter) {
                v.set("wiggle_scale", a.wiggle_scale);
                v.set("scatter_opacity", a.scatter_opacity);
            } else if (a.kind == TextAnimKind::Range) {
                v.set("range_start", a.range_start);
                v.set("range_end", a.range_end);
                v.set("range_offset", a.range_offset);
                v.set("range_shape", name_of(kRangeShapeNames, a.range_shape));
            } else if (a.kind == TextAnimKind::Typewriter) {
                v.set("direction", name_of(kAnimDirectionNames, a.direction));
                v.set("start", a.start);
                v.set("type_speed", a.type_speed);
                v.set("type_fade", a.type_fade);
            } else {
                v.set("delay", a.delay);
            }
            v.set("position", vec3(a.position));
            v.set("rotation", vec3(a.rotation));
            v.set("scale", a.scale);
            v.set("opacity", a.opacity);
            v.set("pivot", vec3(a.pivot));
            anims.push(std::move(v));
        }
    }
    return root;
}

LoadResult parse_scene(std::string_view text, Scene& out) {
    json::ParseError err;
    const json::Value root = json::parse(text, &err);
    if (!err.message.empty()) {
        LoadResult res;
        res.error = "JSON を読めません (" + std::to_string(err.line) + " 行 " + std::to_string(err.column) + " 文字目): " +
                    err.message;
        return res;
    }
    return scene_from_json(root, out);
}

std::string write_scene(const Scene& scene) { return json::write(scene_to_json(scene), 2) + "\n"; }

std::string write_scene_compact(const Scene& scene) { return json::write(scene_to_json(scene), 0); }

}  // namespace scene3d
