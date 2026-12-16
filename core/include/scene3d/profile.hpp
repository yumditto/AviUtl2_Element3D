#pragma once
// 3Dシーン core: モデリングの 2D の形 (押し出しの元。S6-1)
//
// 長方形・楕円・多角形・星・ハートを値で作り、角の丸め・枠 (中を抜く) をかけた平らな輪郭にする。
// 座標は文字と同じ x 右・y 下 (px)、形の中心が原点。
//   長方形・楕円・ハート: 幅 × 高さに収まる (外接矩形 = 幅 × 高さ)
//   多角形・星: 頂点が「幅 × 高さの楕円」(外接円) の上に乗る。最初の頂点が真上。回したときに形の中心で回るように、
//               外接矩形ではなく外接円の中心を原点にする (5 角形なら下側が少し短い)
// 角の丸め: 出た角も凹んだ角も、その半径の円弧にする (半径より細い所は丸く削れる)。
// 枠: 外の輪郭から内側へその太さだけ残し、中を抜く (額縁・リング)。0 なら中まで塗る。
#include <cstdint>
#include <string>

#include "text3d/outline.hpp"

namespace scene3d {

enum class ProfileKind : std::uint8_t { Rectangle, Ellipse, Polygon, Star, Heart };
inline constexpr int kProfileKindCount = 5;

inline constexpr int kMinProfileSides = 3;
inline constexpr int kMaxProfileSides = 64;

struct ProfileParams {
    ProfileKind kind = ProfileKind::Star;
    float width = 240.0f;
    float height = 240.0f;
    int sides = 5;         // 多角形の辺の数・星の角の数
    float inner = 45.0f;   // 星の内側の半径 (外側に対する %)
    float corner = 0.0f;   // 角の丸めの半径 (px)
    float frame = 0.0f;    // 枠の太さ (px)。0 なら中まで塗る
};

// その形で使う値か (エディタで使わない項目を薄くするため)
bool profile_uses_sides(ProfileKind kind);
bool profile_uses_inner(ProfileKind kind);
bool profile_uses_corner(ProfileKind kind);

// 平らな輪郭 (外は時計回り、穴は反時計回り。塗りは NonZero)。tolerance: 曲線・円弧を折れ線にするときの最大のずれ (px)。
// 大きさが無い・値が壊れているときは、ある程度の大きさに直して作る (空は返さない)
text3d::Outline build_profile_outline(const ProfileParams& params, float tolerance);

// 輪郭の、原点から一番遠い x・y (外接矩形を原点で対称にした半分の大きさ)
text3d::Vec2 profile_half_extent(const text3d::Outline& outline);

// 形の鍵に足す (値が同じなら同じ輪郭)
void append_profile_key(std::string& key, const ProfileParams& params);

}  // namespace scene3d
