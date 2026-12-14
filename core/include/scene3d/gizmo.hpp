#pragma once
// 3Dシーン core: 視点でオブジェクトを動かす道具 (ギズモ) の計算 (S4-3)
//
// 描くのはエディタ (ImGui)。ここでは、画面のどこに軸・リングを出すか、マウスがどの持ち手の上か、
// ドラッグした量でオブジェクトの位置・回転・拡大率・ピボットがどう変わるかだけを求める (D3D11・ImGui に依存しない)。
//
// - 移動: ワールドの X・Y・Z 軸。真ん中の四角は画面に平行な面で動かす
// - 回転: オイラー角 (X → Y → Z の順に回す) の 3 つの角度を 1 つずつ変える軸 (ジンバル)。
//         Z はワールド (親) の Z、Y は Z で回した Y、X は Z・Y で回した X。角度をそのまま変えるので、キーと合う
// - 拡大縮小: オブジェクトの軸。真ん中の四角は 3 つとも同じ割合で
// ギズモの原点はピボット (Transform::pivot) の置き場所 = position (親の座標)。
// 親があれば、ワールドで動かした量を親の座標に直す。
#include <array>
#include <vector>

#include "scene3d/frame.hpp"
#include "text3d/outline.hpp"

namespace scene3d {

enum class GizmoMode { Move, Rotate, Scale };
enum class GizmoHandle { None, X, Y, Z, All };

// 画面に出すギズモ (座標は視点の px、左上が原点)
struct GizmoFrame {
    bool visible = false;  // 原点が視点の後ろなら false
    text3d::Vec3 origin_world{};
    text3d::Vec2 origin{};    // 原点の画面の位置
    float length_world = 0.0f;  // 軸の長さ (ワールドの単位。画面ではいつも同じ px に見える長さ)
    std::array<text3d::Vec3, 3> axes{};  // X・Y・Z の持ち手の向き (ワールド、長さ 1)
    std::array<text3d::Vec2, 3> tips{};  // 移動・拡大縮小: 軸の先の画面の位置
    std::array<bool, 3> tip_visible{};
    // 回転: リングの点 (画面)。視点の後ろの点は NaN
    std::array<std::vector<text3d::Vec2>, 3> rings;
};

// 画面の点 (視点の px) を通る視線 (ワールド)。ok == false なら求められない
struct ViewRay {
    text3d::Vec3 origin{};
    text3d::Vec3 dir{0.0f, 0.0f, 1.0f};
    bool ok = false;
};
ViewRay view_ray(const FrameCamera& camera, float width, float height, text3d::Vec2 p);

// 親の座標 → ワールドの向きの行列 (親が無ければ単位行列)
text3d::Mat3 parent_linear(const Scene& scene, const Object& object);

// ギズモを作る。size_px: 軸の長さ (画面の px)
GizmoFrame make_gizmo(const Scene& scene, const Object& object, GizmoMode mode, const FrameCamera& camera,
                      float width, float height, float size_px);

// マウスの下の持ち手。tolerance_px: 線からの距離、center_px: 真ん中の四角の半分の大きさ
GizmoHandle hit_gizmo(const GizmoFrame& gizmo, GizmoMode mode, text3d::Vec2 mouse, float tolerance_px, float center_px);

// スナップ (視点の上の「スナップ」か、Ctrl を押しながら)。
// 移動はワールドのグリッド (ピボットの置き場所のワールドの座標を刻みに合わせる)、回転は回した角度、拡大縮小は倍率を刻みに合わせる
struct GizmoSnap {
    bool on = false;
    float move = 10.0f;   // 位置の刻み (単位 = px)
    float angle = 15.0f;  // 角度の刻み (度)
    float scale = 0.1f;   // 拡大率の刻み
};

// ドラッグ 1 回分
struct GizmoDrag {
    GizmoMode mode = GizmoMode::Move;
    GizmoHandle handle = GizmoHandle::None;
    Transform start;            // ドラッグを始めたときの値
    GizmoFrame frame;           // 始めたときのギズモ
    text3d::Mat3 parent{};      // parent_linear
    text3d::Vec2 mouse_start{};
    // 回転: 前のマウスの角度と、回した角度の合計 (1 周を越えても続けて回せるように)
    float last_angle = 0.0f;
    float turned = 0.0f;
};

GizmoDrag begin_gizmo_drag(const Scene& scene, const Object& object, GizmoMode mode, GizmoHandle handle,
                           const GizmoFrame& frame, text3d::Vec2 mouse);
// 今のマウスの位置での値 (drag の回転の角度を進める)
Transform drag_gizmo(GizmoDrag& drag, const FrameCamera& camera, float width, float height, text3d::Vec2 mouse,
                     const GizmoSnap& snap);

// ドラッグ中に数値を打ったときの値 (初めの値から)。移動: 軸の向き (ワールド) へ amount、回転: amount 度、
// 拡大縮小: 初めの倍率の amount 倍 (真ん中の四角は 3 つとも)。真ん中の四角の移動は向きが無いので初めの値のまま
Transform typed_gizmo(const GizmoDrag& drag, float amount);

// 複数選んでいるとき、ギズモで動かしているオブジェクト (lead) に合わせてほかのオブジェクトも動かす。
// lead_now: lead の今の値。start・parent: ほかのオブジェクトの初めの値と parent_linear
// 移動 = ワールドで同じ量、回転 = 同じ角度を足す (それぞれのピボットで)、拡大縮小 = 同じ倍率を掛ける
Transform follow_gizmo(const GizmoDrag& lead, const Transform& lead_now, const Transform& start,
                       const text3d::Mat3& parent);

// ワールドで動かす量 → 親の座標で動かす量 (parent: parent_linear)
text3d::Vec3 world_to_parent(const text3d::Mat3& parent, text3d::Vec3 world_delta);

// ピボットを new_pivot (オブジェクトの座標) へ移し、見た目の場所は変えないよう position を直す
void move_pivot_keep_place(Transform& transform, text3d::Vec3 new_pivot);

// 形の外接直方体の 12 本の辺を画面に写す。視点の後ろにかかる辺と、直方体の奥にある辺 (隣の 2 面がどちらも
// 視点に背を向けている = オブジェクトの向こう側) は visible = false
struct ScreenEdge {
    text3d::Vec2 a{}, b{};
    bool visible = false;
};
std::array<ScreenEdge, 12> bounds_edges(const text3d::Mat4& world, const text3d::Bounds& bounds,
                                        const FrameCamera& camera, float width, float height);

}  // namespace scene3d
