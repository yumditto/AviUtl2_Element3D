#pragma once
// 3Dテキスト コア: 1 点の明るさの計算 (環境マップの映り込み + キーライト + 拡散)
//
// GPU のシェーダ (plugin/bcommon/shaders/scene.hlsl の psmain) はこの関数を HLSL に写したもの。
// CPU の試し描きと単体テストの基準になる。
#include <vector>

#include "text3d/environment.hpp"
#include "text3d/pbr.hpp"

namespace text3d {

// 1 つのライトがその点へ届ける光 (3Dシーンの複数ライト。scene3d::sample_light で求める)。
// GPU のシェーダ (scene.hlsl の light_terms) と同じ計算
struct DirectLight {
    Vec3 diffuse_dir;   // 表面から光へ向かう向き (拡散)
    Vec3 specular_dir;  // 表面から光へ向かう向き (ハイライト。面の光では映り込みの向きに一番近い点)
    Vec3 radiance;      // 色 (リニア) × 強さ × 減衰
    float specular_scale = 1.0f;  // ハイライトの強さの補正 (面の光でハイライトが広がる分を割る)
};

struct LightingParams {
    float env_rotation_deg = 0.0f;  // 環境を縦軸まわりに回す角度
    float env_intensity = 1.0f;     // 環境の明るさ
    EnvAdjust env_adjust;           // 環境の詳しい調節 (M2-21)
    float key_light = 1.0f;         // キーライト (左上手前の点光源) の強さ。0 で消す
    Vec3 key_dir{-0.45f, -0.8f, -0.55f};  // 表面からキーライトへ向かう向き (正規化しなくてよい)
    float exposure = 1.0f;          // 最後に掛ける露出
    // 3Dシーンで追加 (S4-5): キーライトのほかのライト (GGX ハイライト + 拡散) と、拡散に足す環境光 (リニア)
    std::vector<DirectLight> lights;
    Vec3 ambient{0.0f, 0.0f, 0.0f};
};

// n: 法線 (外向き)、v: 表面から視点へ向かう向き。どちらも正規化しなくてよい。
// 裏から見ている (dot(n, v) < 0) ときは法線を裏返す (両面描画用)。戻り値はリニアの HDR 値。
// 透ける材質 (see_through) では、後ろが透ける分を含まない乗算済みの値。αは surface_coverage() で求める。
// 半透明 (AlphaMode::Blend) は不透明度を掛けた乗算済みの値 (material_alpha)。
// 1 点だけの計算なので、隣の画素との差でならす所 (EnvMips::sample の footprint・画像の縮小版) は入らない
Vec3 shade_surface(const PbrMaterial& m, Vec3 n, Vec3 v, const EnvMips& env, const LightingParams& p);

}  // namespace text3d
