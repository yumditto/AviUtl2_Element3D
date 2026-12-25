#pragma once
// 3Dテキスト コア: 環境マップ (金属に映り込む周囲の景色) の生成と、粗さごとのぼかし (プリフィルタ)
//
// 環境マップは正距円筒図法 (横 = 方位 360°, 縦 = 真上〜真下 180°) の HDR 画像。
// 方位と上下の取り方 (座標は core と同じ x右/y下/z奥):
//   - 上 = -y。v = 0 が真上、v = 1 が真下
//   - u = 0.5 が視点の方向 (-z、カメラのいる側)、u = 0 と 1 が奥 (+z)、u = 0.75 が右 (+x)
// GPU のシェーダ (scene.hlsl の env_uv) も同じ取り方をする。
//
// プリフィルタは GGX の重点サンプリングで、レベル i が粗さ i / (レベル数 - 1) に対応する。
// 各レベルの大きさは 1 つ前の半分なので、そのまま GPU テクスチャのミップマップになる。
#include <cstdint>
#include <string>
#include <vector>

#include "text3d/camera.hpp"
#include "text3d/math.hpp"
#include "text3d/outline.hpp"

namespace text3d {

struct EnvImage {
    int width = 0;
    int height = 0;
    std::vector<Vec3> texels;  // 行優先 (y * width + x)、リニアの HDR 値

    bool empty() const { return texels.empty(); }
    Vec3 at(int x, int y) const { return texels[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)]; }
    // バイリニア。u は折り返し、v は端で止める (GPU の WRAP / CLAMP サンプラと同じ)
    Vec3 sample_uv(float u, float v) const;
    Vec3 sample(Vec3 dir) const;
};

// 向き → 環境マップの座標 (u, v)。dir は正規化されていなくてもよい
Vec2 direction_to_equirect(Vec3 dir);
// 環境マップの座標 → 単位ベクトル
Vec3 equirect_to_direction(float u, float v);

// 環境を縦軸 (y) まわりに回す。シェーダの環境の回転と同じ向き
Vec3 rotate_environment_direction(Vec3 dir, float degrees);

// 環境の詳しい調節 (M2-21)。初めの値なら何も変えない
struct EnvAdjust {
    float tilt_x = 0.0f;      // 景色の傾き (度)。オブジェクトの回転と同じ向きに X → Z の順で傾け、その後で縦軸まわりに回す
    float tilt_z = 0.0f;
    float reflection = 1.0f;  // 映り込みの強さ (倍率。物の映り込みだけ)
    float diffuse = 1.0f;     // 拡散の強さ (倍率。金属でない面が受ける周りの光だけ)
    // 景色の色。映り込み・拡散・屈折の奥・背景のどれにも掛かる。順番は コントラスト → 彩度 → 色
    Vec3 tint{1.0f, 1.0f, 1.0f};  // リニア
    float saturation = 1.0f;      // 0 = 白黒
    float contrast = 1.0f;        // 0 = 全部が平均の明るさ。平均の明るさ (EnvMips::average) を中心に明暗の差を変える
    friend bool operator==(const EnvAdjust& a, const EnvAdjust& b) {
        return a.tilt_x == b.tilt_x && a.tilt_z == b.tilt_z && a.reflection == b.reflection && a.diffuse == b.diffuse &&
               a.tint.x == b.tint.x && a.tint.y == b.tint.y && a.tint.z == b.tint.z && a.saturation == b.saturation &&
               a.contrast == b.contrast;
    }

    bool tilts() const { return tilt_x != 0.0f || tilt_z != 0.0f; }
    bool colors() const { return saturation != 1.0f || contrast != 1.0f || tint.x != 1.0f || tint.y != 1.0f || tint.z != 1.0f; }
};
// 数でない値・範囲の外の値を直したもの
EnvAdjust sanitized(const EnvAdjust& a);
// 傾きの行列 (回した後の向き → 傾ける前の景色の向き)
Mat3 environment_tilt(const EnvAdjust& a);
// ワールドの向き → 環境マップを読む向き (回転と傾き)。シェーダの rotate_env と同じ
Vec3 environment_direction(Vec3 dir, float rotation_deg, const EnvAdjust& a);
// 上の逆: 景色の向き → ワールドの向き (大気の太陽の向きなど)
Vec3 environment_world_direction(Vec3 dir, float rotation_deg, const EnvAdjust& a);
// 読んだ景色の色に コントラスト・彩度・色 を掛ける。average: EnvMips::average。シェーダの adjust_env と同じ
// (scene.hlsl と background.hlsl の両方にある)
Vec3 adjust_environment_color(Vec3 c, const EnvAdjust& a, float average);
inline constexpr float kEnvContrastGain = 16.0f;  // コントラストで明るくする倍率の上限 (太陽などが桁外れに明るくならないように)

// 画面の位置 → 見ている向き (環境を背景に描くため。M2-20)。向き = center + right * x + down * y
// (x・y は画面の -1〜1、左上が -1。長さは 1 ではない)
struct ViewRays {
    Vec3 center{0.0f, 0.0f, 1.0f};
    Vec3 right{1.0f, 0.0f, 0.0f};
    Vec3 down{0.0f, 1.0f, 0.0f};
    Vec3 at(float x, float y) const { return center + right * x + down * y; }
};
// ワールド → クリップの行列から求める。環境の回転と傾きを掛けた座標で返す (そのまま環境マップを読める)。
// 行列から向きが決まらなければ false (out は変えない)
bool view_rays(const Mat4& view_proj, float env_rotation_deg, const EnvAdjust& adjust, ViewRays& out);

// 撮影スタジオ風の手続き的な環境 (ソフトボックス・ストリップライト・グラデーション板)。
// 遊技文字の金属に、強い明暗の帯が映り込むように置いている
Vec3 studio_radiance(Vec3 dir);
// studio_radiance を width × width/2 の画像に焼く (width は 2 以上の偶数)
EnvImage make_studio_environment(int width);

// 用意してある環境 (どれも手続き的に作る)
enum class EnvPreset {
    Studio = 0,  // 撮影スタジオ (白いソフトボックスとストリップライト)。従来の既定
    Warm = 1,    // 暖色スタジオ (琥珀色の光。金がより濃く見える)
    Neon = 2,    // ネオン (暗い部屋に桃・水色・紫のネオン管。遊技機の筐体の映り込み風)
    Sky = 3,     // 屋外 (青空・太陽・地面)
    Dark = 4,    // 黒バック (ほぼ黒に鋭い白い線だけ。クロームの明暗がくっきり)
    Atmosphere = 5,  // 大気 (太陽の高さと空気の濃さから計算で作る空。atmosphere.hpp。ここでは初めの値で作る)
    Count,
};
inline constexpr int kEnvPresetCount = static_cast<int>(EnvPreset::Count);
Vec3 preset_radiance(EnvPreset preset, Vec3 dir);
EnvImage make_preset_environment(EnvPreset preset, int width);

// Radiance HDR (.hdr / RGBE。平らな形式と新しい RLE) を読む。向きは -Y +X (上から下、左から右) のみ。
// shrink_width: 0 でなければ、横がこの値を下回らない範囲で 1/2・1/4… に縮めながら読む (8K・16K の HDRI のメモリを減らす。
// 結果は全部読んでから downsample を繰り返したものと同じ)。失敗したら false と error (日本語の理由)
bool parse_radiance_hdr(const std::vector<std::uint8_t>& bytes, EnvImage& out, std::string* error = nullptr, int shrink_width = 0);
// 8 ビットの sRGB 画像 (RGBA、行優先) をリニアの環境にする (PNG・JPEG などを読んだ結果用)
EnvImage environment_from_srgb8(const std::uint8_t* rgba, int width, int height, int stride_bytes);
// 8 ビットの画像は白が 1.0 で頭打ちのため、金属に映すと光が弱く平板になる。
// 白に近い所 (最大の成分が 0.6〜1.0) だけを最大 1 + gain 倍まで持ち上げ、光源らしい強さにする (逆トーンマップの簡易版)
void expand_ldr_highlights(EnvImage& img, float gain);
// 正距円筒の画像を width × width/2 に作り直す (バイリニア。縮めるときは先に半分ずつ縮める)
EnvImage resample_equirect(const EnvImage& src, int width);

// 縦横半分に縮める (2×2 の平均)
EnvImage downsample(const EnvImage& src);
// 一番明るい成分が peak を超える色を、色合いを保って peak まで下げる。1 画素でも変えたら true
bool limit_peak(EnvImage& img, float peak);

// 1 画素が映す環境の範囲: 隣の画素での向きとの差 (右・下。シェーダの ddx / ddy)
struct EnvFootprint {
    Vec3 dx{0.0f, 0.0f, 0.0f};
    Vec3 dy{0.0f, 0.0f, 0.0f};
};
// 向き dir が d だけ変わるときの、環境マップの座標 (u, v) の変化。真上・真下では横に限りなく伸びるので 4 倍で止める
// (伸びたまま読むと、縦までぼけすぎる)
Vec2 equirect_gradient(Vec3 dir, Vec3 d);
inline constexpr int kEnvAnisotropy = 4;  // 細長い範囲を、長い方に沿って何点まで読むか (GPU の異方性フィルタの上限)

inline constexpr float kMirrorMipPeak = 1000.0f;  // 鏡の縮小版に入れる明るさの上限

struct EnvMips {
    std::vector<EnvImage> levels;  // [0] = 鏡 (粗さ 0) … [n-1] = 粗さ 1
    // levels[0] を半分ずつ縮めたもの ([0] = 1/2、[1] = 1/4 …)。粗さとは別で、小さな鏡面のちらつきを抑えるために読む。
    // 縮める前に、一番明るい成分を kMirrorMipPeak で抑える (色合いはそのまま)
    std::vector<EnvImage> mirror_mips;
    float average = 1.0f;          // 全方向の平均の明るさ (輝度。コントラストの中心。M2-21)
    std::uint64_t id = 0;          // 作るたびに違う番号 (GPU へ送り直すかの判定用。prefilter_environment が付ける)

    bool empty() const { return levels.empty(); }
    float level_for_roughness(float roughness) const;
    // 粗さに応じて 2 つのレベルを線形補間して読む (GPU の SampleLevel と同じ)
    Vec3 sample(Vec3 dir, float roughness) const;
    // 上と同じで、鏡の段 (levels[0]) だけは、1 画素が映す範囲 (footprint) をならして読む (scene.hlsl の sample_env_footprint)。
    // 粗さ 1 段目 (6 段なら 0.2) から上は十分ぼけているので、上の sample と同じ
    Vec3 sample(Vec3 dir, float roughness, const EnvFootprint& footprint) const;
};

// levels: 作るレベル数 (2 以上。src の幅を 2^(levels-1) で割り切れる範囲に丸める)
// samples: 1 画素あたりのサンプル数
// soft_width: 0 でなければ、粗さ 1 段目を横 soft_width、その次を半分… (32 まで) の大きさで計算してから、段の大きさに引き伸ばす。
// なめらかな景色 (大気) を何度も作り直すときに速い。細かい光のある景色では、粗さの小さい所が少しぼける
EnvMips prefilter_environment(const EnvImage& src, int levels, int samples, int soft_width = 0);

// 全方向の平均の色 (色の調節を掛けた後。強さは掛けない)。霧が周りの光を散らす色 (M2-54)
Vec3 environment_mean(const EnvMips& env, const EnvAdjust& adjust);

}  // namespace text3d
