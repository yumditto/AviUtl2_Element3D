#pragma once
// 3Dテキスト コア: 1 点の明るさの計算 (環境マップの映り込み + キーライト + 拡散)
//
// GPU のシェーダ (plugin/bcommon/shaders/scene.hlsl の psmain) はこの関数を HLSL に写したもの。
// CPU の試し描きと単体テストの基準になる。
#include "text3d/environment.hpp"
#include "text3d/pbr.hpp"

namespace text3d {

struct LightingParams {
    float env_rotation_deg = 0.0f;  // 環境を縦軸まわりに回す角度
    float env_intensity = 1.0f;     // 環境の明るさ
    float key_light = 1.0f;         // キーライト (左上手前の点光源) の強さ。0 で消す
    Vec3 key_dir{-0.45f, -0.8f, -0.55f};  // 表面からキーライトへ向かう向き (正規化しなくてよい)
    float exposure = 1.0f;          // 最後に掛ける露出
};

// n: 法線 (外向き)、v: 表面から視点へ向かう向き。どちらも正規化しなくてよい。
// 裏から見ている (dot(n, v) < 0) ときは法線を裏返す (両面描画用)。戻り値はリニアの HDR 値。
// 透ける材質 (see_through) では、後ろが透ける分を含まない乗算済みの値。αは surface_coverage() で求める
Vec3 shade_surface(const PbrMaterial& m, Vec3 n, Vec3 v, const EnvMips& env, const LightingParams& p);

}  // namespace text3d
