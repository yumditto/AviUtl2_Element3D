#pragma once
// 3Dシーン core: 回転体 (S6-3)
//
// パス (profile.hpp の ProfilePath) を断面にして、Y 軸 (パスの x = 0 の縦の線) のまわりに回した形を作る。
// 座標は文字と同じ x 右・y 下・z 奥 (px)。断面の x = 軸からの距離、y = 高さ。断面の x < 0 の所は軸で切り落とす。
// 回す向き: 角度 θ の断面の点 (x, y) は (x cosθ, y, -x sinθ)。0 度は描いた所 (+X) で、そこから手前 (-Z) へ回る。
//
//   閉じた輪郭: 中の詰まった立体 (重なった輪郭は穴 = 偶奇)。角度が 360 より小さければ切り口 (断面) にふたをする
//   開いた輪郭: 厚みの無い面。表と裏の 2 枚 (裏から見えるように)。表 = 軸から外を向く側 (水平な線なら上を向く側)
//
// 面: 表 = FaceGroup::Front、裏 (開いた輪郭の裏側) = FaceGroup::Back、切り口のふた = FaceGroup::Side。縁 0。
// 法線: 断面の向きが kRevolveSmoothAngle より大きく折れる所は角にする (分けた法線)。まわりの向きも、1 区間の角度が
// それより大きければ平らな面 (多角形の柱・宝石のような形)。
// 頂点は共有する形 (ExtrudedGlyph::indices。S4-8) で作る (glyphs[0] = まわりの面、glyphs[1] = 切り口のふた)。
#include <string>

#include "scene3d/profile.hpp"
#include "text3d/text_mesh.hpp"

namespace scene3d {

inline constexpr int kMinRevolveSegments = 3;
inline constexpr int kMaxRevolveSegments = 512;
inline constexpr float kRevolveSmoothAngle = 30.0f;  // 度 (押し出しの側面と同じ)

struct RevolveParams {
    ProfilePath path;
    float angle = 360.0f;  // 回す角度 (度、0〜360)
    int segments = 64;     // 一周の分割 (角度が小さければ、その割合だけ)
};

// 回転体の形。tolerance: 曲線を折れ線にするときの最大のずれ (px)。
// 断面が無い (面積・長さのある輪郭が無い・全部が軸の左) か角度が 0 なら空
text3d::TextMesh build_revolve_mesh(const RevolveParams& params, float tolerance);

// 実際に使うまわりの分割 (角度の割合。1 以上)
int revolve_cells(const RevolveParams& params);

// 形の鍵に足す (値が同じなら同じ形)
void append_revolve_key(std::string& key, const RevolveParams& params);

// 回転体を足したときの初めの断面 (つぼ: 口 → くびれ → 胴 → 底の中心 の開いた線)
ProfilePath default_revolve_path();

}  // namespace scene3d
