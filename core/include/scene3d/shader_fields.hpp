#pragma once
// シェーダーの種類ごとの値の表 (M2-27)。保存・読み込み・キー・プリセットが、同じ表を回って全部の値を扱う。
// 種類や値を足すときは、Material に構造体、ここに行、resolve_shader (scene.cpp) に描く値、設定画面に行を足す
// (足し忘れは tests/scene3d/test_material_audit.cpp で見つかる)
#include <array>
#include <string_view>

#include "scene3d/scene.hpp"

namespace scene3d {

// 種類の名前 (ShaderType の順)。JSON の "shader" の値で、種類ごとの値を入れるオブジェクトとキーの名前の前半にも使う
inline constexpr std::array<std::string_view, text3d::kShaderTypeCount> kShaderTypeNames = {
    "standard", "clearcoat", "hairline", "glitter", "velvet", "subsurface", "fresnel", "toon", "halftone", "flat"};

// 種類 type の値を全部、f(値の名前, 値) で呼ぶ。値は float・Vec3 (リニアの色。どちらもキーを打てる)・int・HairlineShape (キーなし)
template <class MaterialT, class F>
void for_each_shader_field(MaterialT& m, ShaderType type, F&& f) {
    switch (type) {
        case ShaderType::Standard:
        case ShaderType::Flat: return;
        case ShaderType::Clearcoat:
            f("color", m.clearcoat.color);
            f("strength", m.clearcoat.strength);
            f("roughness", m.clearcoat.roughness);
            return;
        case ShaderType::Hairline:
            f("anisotropy", m.hairline.anisotropy);
            f("angle", m.hairline.angle);
            f("streak", m.hairline.streak);
            f("size", m.hairline.size);
            f("shape", m.hairline.shape);
            return;
        case ShaderType::Glitter:
            f("color", m.glitter.color);
            f("density", m.glitter.density);
            f("size", m.glitter.size);
            f("strength", m.glitter.strength);
            f("spread", m.glitter.spread);
            return;
        case ShaderType::Velvet:
            f("color", m.velvet.color);
            f("strength", m.velvet.strength);
            f("roughness", m.velvet.roughness);
            return;
        case ShaderType::Subsurface:
            f("color", m.subsurface.color);
            f("strength", m.subsurface.strength);
            f("spread", m.subsurface.spread);
            f("through", m.subsurface.through);
            return;
        case ShaderType::Fresnel:
            f("color", m.fresnel.color);
            f("brightness", m.fresnel.brightness);
            f("strength", m.fresnel.strength);
            f("power", m.fresnel.power);
            return;
        case ShaderType::Toon:
            f("steps", m.toon.steps);
            f("border", m.toon.border);
            f("softness", m.toon.softness);
            f("highlight", m.toon.highlight);
            f("shadow_color", m.toon.shadow_color);
            return;
        case ShaderType::Halftone:
            f("color", m.halftone.color);
            f("size", m.halftone.size);
            f("angle", m.halftone.angle);
            f("border", m.halftone.border);
            f("highlight", m.halftone.highlight);
            return;
    }
}

}  // namespace scene3d
