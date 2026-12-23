#pragma once
// 3Dシーン コア: 大気 (太陽の高さと空気の濃さから計算で作る空。M2-22)
//
// 太陽の光が、空気の分子 (レイリー散乱。青)・もや (ミー散乱。白)・オゾン (吸収。夕方の青) で散らばる様子を、
// 目から空へ向かう線に沿って足し合わせる (Nishita 1993)。何度も散らばる光は Hillaire 2020 の近似 (表) で足す。
// 係数も Hillaire 2020 (地球) の値。向きの取り方は environment.hpp と同じ (上 = -y)。
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "text3d/environment.hpp"
#include "text3d/math.hpp"

namespace text3d {

struct Atmosphere {
    float sun_elevation = 35.0f;  // 太陽の高さ (度)。0 = 地平線、90 = 真上、負 = 沈んだ後
    float sun_size = 1.0f;        // 太陽の直径 (度。本物は約 0.53)。0 なら描かない
    float air = 1.0f;             // 空気の濃さ (倍率)。濃いほど青く、夕方は赤い
    float dust = 1.0f;            // もやの濃さ (倍率)。濃いほど白くかすみ、太陽のまわりが明るい
    float ozone = 1.0f;           // オゾンの濃さ (倍率)。濃いほど夕方の空が青い
    Vec3 ground{0.16f, 0.13f, 0.10f};  // 地面の色 (リニア)
    friend bool operator==(const Atmosphere& a, const Atmosphere& b) {
        return a.sun_elevation == b.sun_elevation && a.sun_size == b.sun_size && a.air == b.air && a.dust == b.dust &&
               a.ozone == b.ozone && a.ground.x == b.ground.x && a.ground.y == b.ground.y && a.ground.z == b.ground.z;
    }
};
// 数でない値・範囲の外の値を直したもの
Atmosphere sanitized(const Atmosphere& a);

// 地表から太陽へ向かう向き (景色の向き。回転・傾きの前)。回転 0 で左手前 (既定のキーライトと同じ側)
Vec3 atmosphere_sun_direction(const Atmosphere& a);
// 地表に届く太陽の光 (この光に正面を向いた白い面の明るさ。ライトの「色 × 強さ」と同じ単位)。沈めば 0
Vec3 atmosphere_sun_light(const Atmosphere& a);

// 空と地面の明るさ。何度も読むために表を作っておく
class AtmosphereSky {
public:
    explicit AtmosphereSky(const Atmosphere& a);
    // 向き dir (景色の向き、長さ 1) の明るさ。地平線より下は地面。太陽の円盤は入らない
    Vec3 radiance(Vec3 dir) const;
    // 上に太陽の円盤を足したもの。pixel: 1 画素の広さ (rad。円盤と地平線の縁をならす幅)、scale: 画面に出すときに掛ける明るさ
    // (縁は画面に出る明るさでならす。円盤が桁外れに明るく、そのままならすと縁がギザギザに見えるため)。background.hlsl の atmosphere と同じ
    Vec3 pixel(Vec3 dir, float pixel, float scale = 1.0f) const;
    // width × width/2 の環境の画像 (太陽の円盤あり)
    EnvImage image(int width) const;

    struct Entry {
        Vec3 rayleigh, mie, multi;  // 散らばった光 (rayleigh・mie は散らばる向きの割合を掛ける前)
    };
    static constexpr int kRows = 48;     // 高さ 0〜90 度 (地平線の近くほど細かい)
    static constexpr int kColumns = 33;  // 太陽からの方位 0〜180 度 (左右対称)
    // 画面の細かさで空を描くための値 (background.hlsl へ渡す)。どれも景色の向き
    struct Drawing {
        Vec3 sun;                  // 太陽へ向かう向き
        Vec2 sun_side;             // その水平の向き (x, z。長さ 1。真上・真下でも決まる)
        float gain = 1.0f;         // 表の値 → 明るさ
        Vec3 disc;                 // 円盤の明るさ (空に足す)
        float disc_radius = 0.0f;  // 円盤の半径 (向きの差の長さ。0 なら描かない)
        Vec3 ground;               // 地面の明るさ
        Vec3 haze;                 // 真下を見たときに地面までに減る割合 (下向きの成分で割って使う)
    };
    const Drawing& drawing() const { return drawing_; }
    const std::vector<Entry>& table() const { return table_; }  // kRows 行 × kColumns 列
    std::uint64_t id() const { return id_; }                    // 作るたびに違う番号 (GPU へ送り直すかの判定用)

private:
    using Row = std::array<Entry, kColumns>;
    Row row(float elevation) const;
    float azimuth(Vec3 dir) const;  // 太陽からの方位 (0〜π)
    Vec3 sky(const Row& row, float azimuth, float cos_sun) const;
    Vec3 ground(Vec3 horizon, float down) const;
    float disc_cover(float pixel) const;              // 円盤が 1 画素より小さいときに、覆う広さの割合 (大きければ 1)
    float disc_edge(float away, float pixel) const;  // 太陽の中心から away (向きの差の長さ) の所が、円盤の中なら 1
    std::vector<Entry> table_;
    Drawing drawing_;
    std::uint64_t id_ = 0;
};

// width × width/2 の環境の画像 (太陽の円盤・地面あり)
EnvImage make_atmosphere_environment(const Atmosphere& a, int width);
// 物を照らす・映り込む環境 (ぼかした段まで。横 1024) と、背景に描く空。
// 太陽を動かすたびに作り直すので、ぼかす段は小さく計算する
struct AtmosphereEnvironment {
    explicit AtmosphereEnvironment(const Atmosphere& a);
    AtmosphereSky sky;
    EnvMips mips;
};
// 最後に使った 4 つは作り直さずに返す (プレビューと出力・質感の小さな絵で同じ空を使うため)
std::shared_ptr<const AtmosphereEnvironment> shared_atmosphere_environment(const Atmosphere& a);

}  // namespace text3d
