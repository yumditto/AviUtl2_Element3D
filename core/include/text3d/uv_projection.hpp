#pragma once
// 3Dシーン M1-4: 画像の貼り方 (投影)。質感ごとに選ぶ
//
// UV = 形が持つ座標 (MeshVertex::uv)。平面・三面投影は、形の座標 (動かす・変形する前の位置 MeshVertex::rest) と
// 面の向きからその場で作るので、UV の無いモデルにも貼れ、縦横比も変わらない。
// 式は scene.hlsl の material_uv に写してある (変えるときは両方をそろえる)
#include <cstdint>

#include "text3d/mesh.hpp"

namespace text3d {

enum class UvProjection : std::uint8_t {
    Uv = 0,      // 形の UV
    Planar = 1,  // 平面: 正面 (-z) から 1 枚。側面は奥行きの向きに伸びる
    Box = 2,     // 三面投影: 面の向きに一番近い軸 (前後・左右・上下) から。6 面とも外から見て左右が裏返らない
};
inline constexpr int kUvProjectionCount = 3;

// 投影の端がちょうど 0・1 にならないように、画像のわずかに内側に収める。平面で伸びる側面は u か v がどこでも同じ値なので、
// 端の値だと画像の反対の端と混ざってちらつく
inline constexpr float kProjectionFill = 1.0f - 1.0f / 512.0f;

// 平面・三面投影の範囲。形 (文字なら縁取りを除く) の外接直方体の中心が画像の中心、一番長い辺が画像 1 枚
struct ProjectionFrame {
    Vec3 center{};
    float inv_planar = 1.0f;  // kProjectionFill / 横・縦の長い方
    float inv_box = 1.0f;     // kProjectionFill / 横・縦・奥行きの一番長い辺
};
ProjectionFrame projection_frame(const Bounds& bounds);

// normal: 形の座標での面の向き (長さは 1 でなくてよい)
Vec2 projected_uv(UvProjection projection, Vec2 uv, Vec3 rest, Vec3 normal, const ProjectionFrame& frame);

}  // namespace text3d
