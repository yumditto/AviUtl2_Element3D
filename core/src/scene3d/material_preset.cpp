#include "scene3d/material_preset.hpp"

#include <array>
#include <utility>

#include "text3d/builtin_image.hpp"

namespace scene3d {

namespace {

using text3d::BuiltinImage;
using text3d::MaterialPreset;

constexpr std::array kListed = {
    // 金属
    MaterialPreset::Gold, MaterialPreset::Silver, MaterialPreset::Copper, MaterialPreset::Chrome, MaterialPreset::Aluminum,
    MaterialPreset::ColorMetal, MaterialPreset::PinkGold,
    // 金属でない物
    MaterialPreset::WhitePlastic, MaterialPreset::BlackPlastic, MaterialPreset::Plastic, MaterialPreset::Rubber,
    MaterialPreset::Ceramic, MaterialPreset::Wood, MaterialPreset::Concrete,
    // 透明
    MaterialPreset::Glass, MaterialPreset::Crystal,
    // 宝石 (ダイヤのほかは色の順)
    MaterialPreset::Diamond, MaterialPreset::Ruby, MaterialPreset::Garnet, MaterialPreset::PinkSapphire, MaterialPreset::RoseQuartz,
    MaterialPreset::Topaz, MaterialPreset::Citrine, MaterialPreset::Peridot, MaterialPreset::Emerald, MaterialPreset::Paraiba,
    MaterialPreset::Aquamarine, MaterialPreset::Sapphire, MaterialPreset::Tanzanite, MaterialPreset::Amethyst,
    MaterialPreset::SmokyQuartz,
    // 光る物
    MaterialPreset::Emissive, MaterialPreset::Hologram};

// 発光の強さ (発光色 × 強さ = preset_material の発光。色は 1 までに収め、明るさは強さで変えられるように)
float emission_strength_of(MaterialPreset p) {
    return p == MaterialPreset::Emissive || p == MaterialPreset::Hologram ? 4.0f : 1.0f;
}

void set_builtin_images(Material& m, BuiltinImage color, BuiltinImage roughness, BuiltinImage normal) {
    const auto put = [&m](TextureKind kind, BuiltinImage image) {
        m.texture(kind) = TextureSlot{};
        m.texture(kind).file.path = text3d::builtin_image_path(image);
    };
    put(TextureKind::BaseColor, color);
    put(TextureKind::Roughness, roughness);
    put(TextureKind::Normal, normal);
    // 立体のどの面でも模様の大きさがそろい、UV の無いモデルにも貼れるように
    m.projection = UvProjection::Box;
}

// 前のプリセットが入れた画像を外す
void clear_builtin_images(Material& m) {
    bool cleared = false;
    for (TextureSlot& t : m.textures) {
        if (!text3d::is_builtin_image_path(t.file.path)) continue;
        t = TextureSlot{};
        cleared = true;
    }
    if (cleared && !has_textures(m)) m.projection = Material{}.projection;
}

}  // namespace

std::string_view preset_label(MaterialPreset preset) {
    switch (preset) {
        case MaterialPreset::Gold: return "金";
        case MaterialPreset::Silver: return "銀";
        case MaterialPreset::Copper: return "銅";
        case MaterialPreset::Chrome: return "クローム";
        case MaterialPreset::RedMetal: return "赤メタル";
        case MaterialPreset::BlueMetal: return "青メタル";
        case MaterialPreset::GreenMetal: return "緑メタル";
        case MaterialPreset::PinkGold: return "ピンクゴールド";
        case MaterialPreset::WhitePlastic: return "白 (非金属)";
        case MaterialPreset::BlackPlastic: return "黒 (非金属)";
        case MaterialPreset::Crystal: return "クリスタル";
        case MaterialPreset::Diamond: return "ダイヤ";
        case MaterialPreset::ColorMetal: return "カラーメタル";
        case MaterialPreset::Aluminum: return "アルミ";
        case MaterialPreset::Glass: return "ガラス";
        case MaterialPreset::Plastic: return "プラスチック";
        case MaterialPreset::Rubber: return "ゴム";
        case MaterialPreset::Ceramic: return "セラミック";
        case MaterialPreset::Wood: return "木目";
        case MaterialPreset::Concrete: return "コンクリート";
        case MaterialPreset::Emissive: return "発光";
        case MaterialPreset::Hologram: return "ホログラム";
        case MaterialPreset::Ruby: return "ルビー";
        case MaterialPreset::Garnet: return "ガーネット";
        case MaterialPreset::PinkSapphire: return "ピンクサファイア";
        case MaterialPreset::RoseQuartz: return "ローズクォーツ";
        case MaterialPreset::Topaz: return "トパーズ";
        case MaterialPreset::Citrine: return "シトリン";
        case MaterialPreset::Peridot: return "ペリドット";
        case MaterialPreset::Emerald: return "エメラルド";
        case MaterialPreset::Paraiba: return "パライバトルマリン";
        case MaterialPreset::Aquamarine: return "アクアマリン";
        case MaterialPreset::Sapphire: return "サファイア";
        case MaterialPreset::Tanzanite: return "タンザナイト";
        case MaterialPreset::Amethyst: return "アメジスト";
        case MaterialPreset::SmokyQuartz: return "スモーキークォーツ";
        case MaterialPreset::Count: break;
    }
    return "プリセット";
}

Material make_named_preset(MaterialPreset preset, std::string name) {
    Material m;
    apply_preset_values(m, preset);
    m.name = name.empty() ? std::string(preset_label(preset)) : std::move(name);
    return m;
}

std::span<const MaterialPreset> listed_presets() { return kListed; }

bool is_gem_preset(MaterialPreset p) {
    return p == MaterialPreset::Diamond || (p >= MaterialPreset::Ruby && p <= MaterialPreset::SmokyQuartz);
}

void apply_preset_values(Material& m, MaterialPreset preset) {
    const text3d::PbrMaterial p = text3d::preset_material(preset);
    m.preset = preset;
    m.base_color = p.base_color;
    m.opacity = p.opacity;
    m.metallic = p.metallic;
    m.roughness = p.roughness;
    m.specular = p.specular;
    m.ior = p.ior;
    m.transmission = p.transmission;
    m.refraction = p.refraction;
    m.dispersion = p.dispersion;
    m.thickness = p.thickness;
    m.see_through = p.see_through;
    m.iridescence = p.iridescence;
    m.film_thickness = p.film_thickness;
    m.emission_strength = emission_strength_of(preset);
    m.emission = p.emission * (1.0f / m.emission_strength);
    m.emission_edge = p.emission_edge;
    m.alpha_mode = p.alpha_mode;
    m.alpha_cutoff = p.alpha_cutoff;
    m.double_sided = p.double_sided;
    // 描く値 (PbrMaterial) に無い項目は既定値に戻す
    const Material d;
    m.occlusion = d.occlusion;
    m.normal_scale = d.normal_scale;
    m.height_scale = d.height_scale;
    m.relief = d.relief;
    m.shader = d.shader;
    m.toon = d.toon;
    m.fresnel = d.fresnel;
    m.velvet = d.velvet;
    m.clearcoat = d.clearcoat;
    m.hairline = d.hairline;
    m.glitter = d.glitter;
    m.subsurface = d.subsurface;
    m.halftone = d.halftone;
    // 画像 (M1-8)
    clear_builtin_images(m);
    if (preset == MaterialPreset::Wood) {
        set_builtin_images(m, BuiltinImage::WoodColor, BuiltinImage::WoodRoughness, BuiltinImage::WoodNormal);
    } else if (preset == MaterialPreset::Concrete) {
        set_builtin_images(m, BuiltinImage::ConcreteColor, BuiltinImage::ConcreteRoughness, BuiltinImage::ConcreteNormal);
    } else if (preset == MaterialPreset::Hologram) {
        // 走査線: 形の正面から 1 枚。横向きの線なので、奥行きの向きに伸びる側面でも線がつながる
        m.texture(TextureKind::Opacity) = TextureSlot{};
        m.texture(TextureKind::Opacity).file.path = text3d::builtin_image_path(BuiltinImage::Scanlines);
        m.projection = UvProjection::Planar;
    }
}

}  // namespace scene3d
