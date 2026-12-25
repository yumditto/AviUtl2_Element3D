#pragma once
// 散布 (M2-50・M2-51) のテストの部品
#include <doctest.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "scene3d/frame.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_copies.hpp"
#include "scene3d/shape.hpp"

namespace scatter_test {

using namespace scene3d;
using text3d::Mat4;
using text3d::Vec3;

inline Object& object_of(Scene& scene, const std::string& id) {
    for (Object& o : scene.objects) {
        if (o.id == id) return o;
    }
    throw std::runtime_error("no object");
}

inline std::string add(Scene& scene, BasicShapeKind kind, Vec3 size, Vec3 at = {}, const std::string& parent = {}) {
    const std::string id = add_shape(scene, kind);
    Object& o = object_of(scene, id);
    o.shape.size = size;
    o.transform.position = at;
    o.parent = parent;
    return id;
}

// id の写しを on の表面に置く。ランダムな回転・大きさは無し
inline ScatterSettings& scatter_on(Scene& scene, const std::string& id, const std::string& on, float count = 200.0f) {
    Object& o = object_of(scene, id);
    REQUIRE_FALSE(add_scatter_step(o).empty());
    ScatterSettings& s = o.deforms.back().scatter;
    s.area = ScatterArea::Surface;
    s.surface = on;
    s.count = count;
    s.rotation_random = {};
    s.scale_min = s.scale_max = 100.0f;
    return s;
}

class NoGlyphs : public GlyphSourceFactory {
public:
    std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
};

// 1 フレーム分の形。builder を渡すと、前のフレームの形を使い回す
struct Built {
    std::shared_ptr<ShapeBuilder> builder;
    NoGlyphs glyphs;
    const Scene& scene;
    SceneIds ids;
    SceneShapes shapes;
    explicit Built(const Scene& s, std::shared_ptr<ShapeBuilder> b = std::make_shared<ShapeBuilder>())
        : builder(std::move(b)), scene(s), ids(s), shapes(*builder, s, ShapeQuality::Final, glyphs, &ids) {}
    std::shared_ptr<const CopyList> copies(const std::string& id) {
        const Object& o = *find_object(scene, id);
        const auto shape = shapes.get(o);
        return SceneCopies(scene, [this](const Object& x) { return shapes.get(x); }, &ids).get(o, *shape->mesh);
    }
    // 写しごとの行列 (形の座標 → ワールド)
    std::vector<Mat4> worlds(const std::string& id) {
        const auto list = copies(id);
        REQUIRE(list);
        std::vector<Mat4> out;
        for (const CopyMatrix& c : list->items) out.push_back(world_matrix(scene, *find_object(scene, id)) * text3d::to_mat4(c));
        return out;
    }
};

inline Vec3 move(const Mat4& m, Vec3 p) {
    const text3d::Vec4 q = m * text3d::Vec4{p.x, p.y, p.z, 1.0f};
    return {q.x, q.y, q.z};
}
inline Vec3 turn(const Mat4& m, Vec3 v) { return move(m, v) - move(m, {}); }
inline Vec3 unit_turn(const Mat4& m, Vec3 v) { return text3d::normalize(turn(m, v)); }
inline bool near_to(Vec3 a, Vec3 b, float eps = 0.01f) { return text3d::length(a - b) <= eps; }
inline const Vec3 kUp{0.0f, -1.0f, 0.0f};

}  // namespace scatter_test
