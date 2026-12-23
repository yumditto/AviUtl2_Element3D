#pragma once
// テスト用: 質感の割り当て
#include <string>

#include "scene3d/object_edit.hpp"

namespace scene3d::test {

// 足したオブジェクトに金の質感を作って割り当てる (足しただけでは割り当てなし。M2-12)。id をそのまま返す
inline std::string golden(Scene& s, const std::string& id) {
    for (Object& o : s.objects) {
        if (o.id == id) shape_material(s, o);
    }
    return id;
}

// 描く値の基本 (色・金属感・粗さ) が同じか
inline bool same_look(const text3d::PbrMaterial& a, const text3d::PbrMaterial& b) {
    return a.base_color.x == b.base_color.x && a.base_color.y == b.base_color.y && a.base_color.z == b.base_color.z &&
           a.metallic == b.metallic && a.roughness == b.roughness;
}

}  // namespace scene3d::test
