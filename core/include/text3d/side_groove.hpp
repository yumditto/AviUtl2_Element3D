#pragma once
// 3Dテキスト コア: 側面の溝 (厚い側面をぐるっと回る細い線)
//
// 遊技文字の厚い側面に入っている溝を、形は変えずに「法線の傾き」と「溝の奥の暗さ」で描く (形を作り直さないので軽い)。
// 側面の奥行きの範囲 [z0, z1] (TextMesh::side_z) を本数 + 1 に等分した所に溝を置く。溝の断面は
//   h(u) = cos²(πu/2) (u = 溝の中心からの距離 / 幅の半分、-1〜1)、深さ depth だけ内側へへこんだ形とみなし、
//   法線を n + ez × depth × dh/dz (正規化) に傾ける (手前側の壁は奥を、奥側の壁は手前を向く)。
//   溝の奥は 1 - darkness × h(u) を光 (映り込み・ハイライト・拡散) に掛けて暗くする (発光は暗くしない)。
// 「底まで切る」(cut) にすると、溝の底は平らで別の質感 (inlay) を見せ、両端の壁 (幅の半分の kGrooveCutWall) だけ傾ける。
//   厚みを違う素材の層に見せる (3Dシーン 12/10 ゆむさん: 深さ 100% で下の質感が見える)。
// 位置は文字アニメで動かす前の座標 (MeshVertex::rest) の z で測るので、文字と一緒に動く。
// B方式のシェーダ (scene.hlsl の apply_side_groove) はここの式を写したもの。変えるときは両方をそろえる。
#include <cstdint>

#include "text3d/math.hpp"
#include "text3d/mesh.hpp"
#include "text3d/outline.hpp"
#include "text3d/pbr.hpp"

namespace text3d {

inline constexpr int kMaxSideGrooves = 8;

struct SideGrooveParams {
    int count = 0;           // 溝の本数 (0 ならなし、最大 kMaxSideGrooves)
    float width = 6.0f;      // 溝の幅 (奥行きの向き、文字の座標の px)。溝の間隔より広くはならない
    float depth = 2.0f;      // 溝の深さ (px)。大きいほど壁の傾きが強く、線がくっきりする
    float darkness = 0.6f;   // 溝の奥の暗さ 0〜1
    std::uint32_t slot_mask = 0;  // 当てる面 (mesh_material_slot のビット。側面のビットだけが意味を持つ)
    bool cut = false;        // 底まで切る: 溝の底を別の質感にし、壁だけ傾ける
};

// 底まで切った溝の底の質感。from_inner なら 1 つ内側の縁 (縁取り 1 なら文字) の側面と同じ (グラデーション・発光も。M2-19)
struct SideGrooveInlay {
    bool from_inner = true;
    PbrMaterial material;
};

// 底が「1 つ内側と同じ」のとき、質感・グラデーション・発光を借りる面 = 1 つ内側の縁の側面 (縁取り 1 なら文字の側面)。
// 内側の縁が無い (文字の面) なら -1
int groove_inner_slot(int slot);

// 溝 k 番目 (1〜本数) の奥行きの範囲 {手前の端, 奥の端}。側面の範囲 z0〜z1 を本数 + 1 に等分した所が中心、
// 幅は間隔より広くならない。side_groove_shade と同じ置き方 (縁取りの段 SideStepParams もこれで帯を置く)
Vec2 side_groove_band(int k, int count, float width, float z0, float z1);

// 側面の三角形の FaceId::segment の意味 (側面では段番号を使わないので、溝・段の部品の印にする)
inline constexpr std::uint8_t kSideSegmentPlain = 0;      // ふつうの側面 (溝の陰影を当てる)
inline constexpr std::uint8_t kSideSegmentStepBand = 1;   // 段の帯 (外へ出した・内へ下げた面) と、出した帯の上下の面。底の質感
inline constexpr std::uint8_t kSideSegmentStepWall = 2;   // 下げた帯の上下の壁 (縁の質感)
inline constexpr std::uint8_t kSideSegmentInnerWall = 3;  // 縁取りの溝の壁 (内側の外形に沿って内側を向いた壁)
// 溝の陰影を当てる側面か (ふつうの側面だけ。段の部品・溝の壁には当てない)
inline bool side_groove_face(FaceId f) { return f.group == FaceGroup::Side && f.segment == kSideSegmentPlain; }

// 縁取りの段 (3Dシーンで追加 12/10): 厚みの分割を底まで切った帯を、側面から外へ出す・内へ下げる (本物の形)。
// 帯の置き方は溝と同じ (side_groove_band)。帯の面と上下の面は FaceId::segment で印を付ける
struct SideStepParams {
    int count = 0;        // 帯の数 (0 ならなし、最大 kMaxSideGrooves)
    float width = 0.0f;   // 帯の幅 (奥行きの向き、px)
    float height = 0.0f;  // 帯の面を側面から外へ出す量 (px)。負なら内へ下げる。0 なら作らない
};
bool side_steps_active(const SideStepParams& p);

// 底まで切る溝の壁の割合 (幅の半分に対して)。残りが平らな底
inline constexpr float kGrooveCutWall = 0.3f;

// 当てる所: 0 = 文字と縁取りの側面、1 = 文字の側面、2 = 縁取りの側面、3〜6 = 縁取り 1〜4 の側面
inline constexpr int kSideGrooveTargetCount = 7;
std::uint32_t side_groove_slot_mask(int target);

struct SideGrooveShade {
    float tilt = 0.0f;       // 法線に足す z の成分 (depth × dh/dz)
    float occlusion = 1.0f;  // 光に掛ける倍率
    float inlay = 0.0f;      // 1 = 溝の底 (底まで切ったとき。別の質感を使う)
};

// 奥行き z (動かす前) での溝の傾きと暗さ。z0 < z1 は側面の範囲。溝の外・なしなら tilt 0, occlusion 1
SideGrooveShade side_groove_shade(float z, float z0, float z1, const SideGrooveParams& p);

// slot の面の点 (動かす前の z) に溝をかける。n (回転前、単位) を傾け、光に掛ける倍率を返す。
// inlay を渡すと、溝の底 (別の質感を使う所) なら 1、それ以外は 0 を入れる
float apply_side_groove(const SideGrooveParams& p, int slot, float z, Vec2 range, Vec3& n, float* inlay = nullptr);

}  // namespace text3d
