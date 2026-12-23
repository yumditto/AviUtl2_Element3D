#pragma once
// 3Dシーン core: 配光 (IES ファイル。M2-23)
//
// IES ファイル (IESNA LM-63) は、照明器具がどの向きにどれだけの強さ (光度、カンデラ) で光るかを測った表。
// ポイントライト・スポットライトの光に、向きごとの割合として掛ける。
//
// 向きの取り方 (ライトの座標): 光の中心 = ライトの照らす向き (forward)。
//   theta = 中心からの角度 (0〜180 度)、phi = 中心のまわりの角度 (0 度 = 右、90 度 = 上)。
//   タイプ C (ふつうの照明器具) の「真下」(0 度) と、タイプ A・B (車のライト・投光器) の「正面」が、照らす向きになる。
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/asset_path.hpp"
#include "text3d/math.hpp"

namespace scene3d {

struct LightProfile {
    // 向きごとの割合 (一番明るい向き = 1)。行 = theta、列 = phi。どちらもマスの真ん中の値 (GPU のテクスチャと同じ)
    static constexpr int kColumns = 128;
    static constexpr int kRows = 256;
    std::vector<float> table;
    float max_candela = 0.0f;  // 一番明るい向きの光度 (cd)
    float lumens = 0.0f;       // 全部の向きに出る光の合計 (光束、lm)。表から計算したもの
    float beam_angle = 0.0f;   // 明るさが半分になるまでの開き (度。phi 0 度と 180 度の面で測る)
    std::uint64_t id = 0;      // 読むたびに違う番号 (GPU へ送り直すかの判定用)
    std::string error;         // 読めなかった理由 (空なら読めた)

    bool ok() const { return error.empty() && !table.empty(); }
    // theta・phi はラジアン。シェーダの light_profile と同じ (となりのマスとの線形補間)
    float at(float theta, float phi) const;
    // 光の進む向き (長さ 1) の、ライトの右・上・照らす向きの成分から
    float sample(float right, float up, float forward) const;
};

// IES ファイルの中身を読む。LM-63-1986 / 1991 / 1995 / 2002 / 2019 の形式、タイプ A・B・C。
// 倍率・安定器の係数は掛ける。TILT (器具を傾けたときの補正) は読み飛ばす
LightProfile parse_ies(std::string_view text);

// ファイルを探して読む (最後に使った 32 個は、ファイルが変わるまで読み直さない)。見つからない・読めないときも error 入りで返す。
// file が空なら null
std::shared_ptr<const LightProfile> load_light_profile(const AssetPath& file, std::string_view project_file);

}  // namespace scene3d
