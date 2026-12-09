#pragma once
// 3Dテキスト コア: 側面の溝 (厚い側面をぐるっと回る細い線)
//
// 遊技文字の厚い側面に入っている溝を、形は変えずに「法線の傾き」と「溝の奥の暗さ」で描く (形を作り直さないので軽い)。
// 側面の奥行きの範囲 [z0, z1] (TextMesh::side_z) を本数 + 1 に等分した所に溝を置く。溝の断面は
//   h(u) = cos²(πu/2) (u = 溝の中心からの距離 / 幅の半分、-1〜1)、深さ depth だけ内側へへこんだ形とみなし、
//   法線を n + ez × depth × dh/dz (正規化) に傾ける (手前側の壁は奥を、奥側の壁は手前を向く)。
//   溝の奥は 1 - darkness × h(u) を光 (映り込み・ハイライト・拡散) に掛けて暗くする (発光は暗くしない)。
// 位置は文字アニメで動かす前の座標 (MeshVertex::rest) の z で測るので、文字と一緒に動く。
// B方式のシェーダ (scene.hlsl の apply_side_groove) はここの式を写したもの。変えるときは両方をそろえる。
#include <cstdint>

#include "text3d/math.hpp"
#include "text3d/mesh.hpp"
#include "text3d/outline.hpp"

namespace text3d {

inline constexpr int kMaxSideGrooves = 8;

struct SideGrooveParams {
    int count = 0;           // 溝の本数 (0 ならなし、最大 kMaxSideGrooves)
    float width = 6.0f;      // 溝の幅 (奥行きの向き、文字の座標の px)。溝の間隔より広くはならない
    float depth = 2.0f;      // 溝の深さ (px)。大きいほど壁の傾きが強く、線がくっきりする
    float darkness = 0.6f;   // 溝の奥の暗さ 0〜1
    std::uint32_t slot_mask = 0;  // 当てる面 (mesh_material_slot のビット。側面のビットだけが意味を持つ)
};

// 当てる所: 0 = 文字と縁取りの側面、1 = 文字の側面、2 = 縁取りの側面、3〜6 = 縁取り 1〜4 の側面
inline constexpr int kSideGrooveTargetCount = 7;
std::uint32_t side_groove_slot_mask(int target);

struct SideGrooveShade {
    float tilt = 0.0f;       // 法線に足す z の成分 (depth × dh/dz)
    float occlusion = 1.0f;  // 光に掛ける倍率
};

// 奥行き z (動かす前) での溝の傾きと暗さ。z0 < z1 は側面の範囲。溝の外・なしなら tilt 0, occlusion 1
SideGrooveShade side_groove_shade(float z, float z0, float z1, const SideGrooveParams& p);

// slot の面の点 (動かす前の z) に溝をかける。n (回転前、単位) を傾け、光に掛ける倍率を返す
float apply_side_groove(const SideGrooveParams& p, int slot, float z, Vec2 range, Vec3& n);

}  // namespace text3d
