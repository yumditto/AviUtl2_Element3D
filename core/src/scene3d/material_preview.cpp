#include "scene3d/material_preview.hpp"

#include <cmath>

#include "scene3d/scene_io.hpp"
#include "text3d/refraction.hpp"

namespace scene3d {

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kFov = 30.0f;          // 縦の画角 (度)。狭めにして形のゆがみを抑える
constexpr float kShapeFill = 0.70f;    // 形の大きさ / シーンの高さ
}  // namespace

PreviewShape resolve_preview_shape(PreviewShape shape, const Material& material) {
    if (shape != PreviewShape::Auto) return shape;
    return text3d::light_passes(resolve_material(material)) ? PreviewShape::Gem : PreviewShape::Sphere;
}

Scene make_material_preview_scene(const Scene& source, const Material& material, PreviewShape shape,
                                  std::string_view font) {
    Scene s;
    s.settings.width = kPreviewSceneSize;
    s.settings.height = kPreviewSceneSize;
    s.settings.fps = source.settings.fps;
    s.settings.duration = 0.0;
    // 映り込みと明るさは元のシーンと同じにする (同じ質感が視点と同じ見え方になるように)。ライトは既定のキーライト
    s.environment = source.environment;
    s.environment.background = {};  // 小さな絵の背景は一覧の色のまま
    s.environment.atmosphere.sun_light = false;  // 夜の空でも質感が見えるように、既定のキーライトで照らす
    s.effects.exposure = source.effects.exposure;
    // 光が通らない質感では絵が変わらないので、品質を変えたときに描き直さないよう入れない
    const RenderSettings& quality = source.render;
    if (text3d::light_passes(resolve_material(material)) &&
        (quality.preview.crystal != CrystalQuality::Light || quality.final.crystal != CrystalQuality::Light)) {
        s.render.preview.crystal = CrystalQuality::Standard;
    }
    // 質感の値 (キーは持たない。呼び出し側がその時間の値を渡す)
    Material m = material;
    s.materials.push_back(std::move(m));

    Object o;
    o.id = std::string(kPreviewObjectId);
    o.name = "プレビュー";
    o.materials.front = material.id;
    const float size = static_cast<float>(kPreviewSceneSize) * kShapeFill;
    switch (resolve_preview_shape(shape, material)) {
        case PreviewShape::Auto:
        case PreviewShape::Sphere:
            o.type = ObjectType::Shape;
            o.shape.kind = BasicShapeKind::Sphere;
            o.shape.size = {size, size, size};
            o.shape.segments = 64;
            o.shape.rings = 32;
            break;
        case PreviewShape::Box: {
            o.type = ObjectType::Shape;
            o.shape.kind = BasicShapeKind::Box;
            const float b = size * 0.62f;  // 斜めから見ても収まる大きさ
            o.shape.size = {b, b, b};
            o.shape.roundness = b * 0.06f;
            o.shape.round_segments = 4;
            o.transform.rotation = {-25.0f, 35.0f, 0.0f};
            break;
        }
        case PreviewShape::Gem: {
            const GemDefaults gem = gem_defaults(GemCut::Round);
            o.type = ObjectType::Shape;
            o.shape.kind = BasicShapeKind::Gem;
            o.shape.gem = gem.shape;
            o.shape.size = gem.size * (size * 1.12f / gem.size.x);
            o.transform.rotation = {-28.0f, 14.0f, 0.0f};
            break;
        }
        case PreviewShape::Text:
            // ベベル・側面も同じ質感で、斜めから見て縁の映り込みが分かるように
            o.type = ObjectType::Text;
            o.text.string = "Aa";
            o.text.font = std::string(font);
            o.text.size = size * 0.72f;
            o.text.depth = size * 0.14f;
            o.bevel.width = size * 0.025f;
            o.bevel.depth = size * 0.025f;
            o.transform.rotation = {0.0f, -25.0f, 0.0f};
            break;
    }
    s.objects.push_back(std::move(o));

    // カメラ: 原点の面でシーンの高さがちょうど写る距離 (シーンの単位 = その面の px)。
    // カメラはオブジェクト (M2-1)。プレビューの立体の後ろに置く
    Object cam = default_camera_object("_preview_camera");
    cam.camera.fov = kFov;
    const float distance = static_cast<float>(kPreviewSceneSize) * 0.5f / std::tan(kFov * 0.5f * kPi / 180.0f);
    cam.transform.position = {0.0f, 0.0f, -distance};
    cam.camera.target = {0.0f, 0.0f, 0.0f};
    s.active_camera = cam.id;
    s.objects.push_back(std::move(cam));
    s.next_id = 1;
    return s;
}

std::string material_preview_key(const Scene& preview) { return write_scene_compact(preview); }

}  // namespace scene3d
