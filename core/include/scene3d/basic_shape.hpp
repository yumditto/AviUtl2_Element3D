#pragma once
// 3Dシーン core: 基本図形 (立方体・球・円柱・円錐・平面・円環、宝石・水晶) の形を作る (S4-2、宝石・水晶は M2-43)
//
// 座標は文字と同じ x 右・y 下・z 奥、単位はシーンの単位 (視点距離の面で 1px)。図形の中心が原点。
//   立方体: 幅 x 高さ x 奥行き = size。角の丸み (roundness) は半径
//   球:     size を直径とする楕円体
//   円柱:   y が軸 (上下に立つ)。size.x・size.z が直径、size.y が高さ。角の丸みは上下の縁
//   円錐:   y が軸、とがった先が上 (-y)。size.x・size.z が底の直径、size.y が高さ。角の丸みは底の縁
//   平面:   xy の面で、カメラ (-z) の方を向く。size.x × size.y。裏からも見える (表と裏の 2 枚)
//   円環:   xy の面に置いた輪 (正面から穴が見える)。size.x・size.y が外の直径、size.z が輪の太さ
//   宝石・水晶: gem_shape.hpp
// 法線は外向き、頂点の順は文字と同じ規約 (core の check_triangle_winding: 表から見て時計回り)。
// 面は全部 FaceGroup::Front・縁 0 (質感は 1 つ = Object::materials.front)。
#include <string>

#include "scene3d/gem_shape.hpp"
#include "text3d/text_mesh.hpp"

namespace scene3d {

enum class BasicShapeKind { Box, Sphere, Cylinder, Cone, Plane, Torus, Gem, Quartz };
inline constexpr int kBasicShapeKindCount = 8;

inline constexpr int kMinShapeSegments = 3;
inline constexpr int kMaxShapeSegments = 256;

struct BasicShape {
    BasicShapeKind kind = BasicShapeKind::Box;
    text3d::Vec3 size{200.0f, 200.0f, 200.0f};
    int segments = 48;        // まわりの分割 (球・円柱・円錐・円環・宝石の輪郭の丸い所)
    int rings = 24;           // 縦の分割 (球)・輪の太さのまわりの分割 (円環)
    float roundness = 0.0f;   // 角の丸みの半径 (立方体・円柱・円錐)。大きすぎる値は収まる大きさに縮める
    int round_segments = 6;   // 角の丸みの分割
    bool size_link = false;   // 大きさのリンク (エディタで 1 つを変えるとほかも同じ比率で動く。形には効かない。M2-11)
    GemShape gem;             // 宝石だけで使う
    QuartzShape quartz;       // 水晶だけで使う
};

// 図形の大きさの初めの値 (宝石はカットごと)
text3d::Vec3 default_shape_size(BasicShapeKind kind, GemCut cut = GemCut::Round);

// その図形で使う値か (エディタで使わない項目を薄くするため)
bool shape_uses_segments(const BasicShape& shape);
bool shape_uses_rings(BasicShapeKind kind);
bool shape_uses_roundness(BasicShapeKind kind);

// 形を作る。glyphs[0].walls に全部の三角形を入れ、bounds などを付けて返す (文字と同じ描き方で描ける)
text3d::TextMesh build_basic_shape_mesh(const BasicShape& shape);

// 同じ形になるか (形に効かない値は比べない)
bool same_basic_shape(const BasicShape& a, const BasicShape& b);
// 形の鍵 (値が同じなら同じ形)
std::string basic_shape_key(const BasicShape& shape);

}  // namespace scene3d
