#pragma once
// 3Dテキスト コア: シャイン (文字の上を流れる光の帯)
//
// 文字の座標 (メッシュの x 右 / y 下、回転をかける前) で、向き dir に沿った位置 s = dot(p.xy, dir) を測り、
// 帯の中心 center からの距離で明るさを決める。帯の中では一定、ぼかしの範囲で 0 まで滑らかに落ちる。
// 明るさは HDR の光として面の色に足す (ブルームを使えば帯もにじむ)。
//   角度 0 = 縦の帯が左から右へ流れる。正の角度で帯が「/」の向きに傾く (y 下の座標で dir = (cos, sin))。
//
// B方式のシェーダ (plugin/bcommon/shaders/scene.hlsl の shine_light) はここの式を写したもの。式を変えるときは両方をそろえる。
#include <cstdint>

#include "text3d/math.hpp"
#include "text3d/mesh.hpp"
#include "text3d/outline.hpp"

namespace text3d {

struct ShineParams {
    float strength = 0.0f;   // 帯の明るさ (HDR, 1 = 白の明るさを足す)。0 ならなし
    float position = 0.5f;   // 0 = 帯が文字の手前 (左) の外、1 = 奥 (右) の外。0〜1 で文字の上を通り過ぎる
    float angle_deg = 30.0f; // 帯の傾き
    float width = 40.0f;     // 帯の幅 (px)
    float softness = 0.5f;   // 0 = くっきり、1 = 全体がぼける
    Vec3 color{1.0f, 1.0f, 1.0f};  // 帯の色 (リニア)
    // 当てる面: mesh_material_slot() の番号ごとのビット (bit i = 縁 i/4 の 面 i%4)
    std::uint32_t slot_mask = 0x3;
};

// 当てる面の選び方
enum class ShineTarget : std::uint8_t {
    TextFrontBevel = 0,     // 文字の前面とベベル
    AllFrontBevel = 1,      // 文字と縁取りの前面とベベル
    Everything = 2,         // すべての面
};
std::uint32_t shine_slot_mask(ShineTarget target);

// 帯が流れる向き (単位ベクトル、xy)
Vec2 shine_direction(float angle_deg);

// 帯の中心。bounds (文字全体の外接直方体) を向きに沿って測った範囲 [smin, smax] の外側から外側まで
float shine_center(const Bounds& bounds, const ShineParams& params);

// 位置 p (文字の座標) での帯の強さ 0〜1 (strength・色は掛けない)
float shine_profile(Vec3 p, Vec2 dir, float center, float width, float softness);

// 自動で流すときの位置: interval 秒ごとに、duration 秒かけて 0 → 1。それ以外の時間は 1 (流れ終わり)。
// time はオブジェクトの始まりからの秒、delay 秒たってから始める。interval <= 0 なら 1 回だけ
float shine_auto_position(double time, double delay, double interval, double duration);

}  // namespace text3d
