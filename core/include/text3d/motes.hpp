#pragma once
// 空気中の浮遊物 (ほこり・光の粒・雪。M2-56。docs/m2-volume.md)
//
// 粒の場所・大きさ・濃さは、番号と乱数だけで決まる (どのフレームから描いても同じ)。流れは範囲の中を回り込み、
// 縁のぼかしで消えてから反対側に出る。並べる所までを CPU で行い、描き方 (plugin/render/shaders/motes.hlsl) は粒の並びだけを読む
// (粒の場所の決め方が違う物も、同じ描き方を使える)
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "text3d/camera.hpp"
#include "text3d/depth_of_field.hpp"
#include "text3d/math.hpp"
#include "text3d/volume.hpp"

namespace text3d {

inline constexpr int kMaxMotes = 20000;  // 1 つの浮遊物の粒の数の上限

struct MotesParams {
    VolumeShape shape = VolumeShape::Box;
    Vec3 half{200.0f, 200.0f, 200.0f};  // 範囲の大きさの半分
    float edge = 0.2f;                  // 縁のぼかし (0〜1)
    int count = 0;
    std::uint32_t seed = 1;
    float size = 3.0f;         // 粒の直径 (px)
    float size_random = 0.0f;  // 大きさのばらつき (0〜1。1 = 0〜2 倍)
    float opacity = 1.0f;
    Vec3 moved;                // 流れた量 (px)
    float move_random = 0.0f;  // 粒ごとの速さのばらつき (0〜1。1 = 0〜2 倍)
    float sway = 0.0f;         // ゆらぎの幅 (px。どの向きにも ± この長さまで)
    float sway_phase = 0.0f;   // ゆらぎが進んだ量 (rad)
    float twinkle = 0.0f;      // またたき (0〜1。1 = 消えるまで暗くなる)
    float twinkle_phase = 0.0f;
};

struct Mote {
    Vec3 position;  // 物の座標 (範囲の真ん中が原点)
    float size;     // 直径
    float alpha;
};
// 範囲の中にある粒 (見えない粒は省く)。番号の順
std::vector<Mote> make_motes(const MotesParams& m);

// 描く粒 1 つ。シェーダの MoteDot と同じ並び
struct MoteDot {
    Vec3 position;       // ワールド
    float radius;        // ワールドの長さ
    float alpha;
    float depth;         // 視点からの奥行き
    float blur;          // 被写界深度のぼけの半径 (出力の px。手前のぼけは負)
    std::uint32_t look;  // 質感の番号
};

struct MoteView {
    Mat4 view_proj;
    float width = 0.0f, height = 0.0f;  // 出力の大きさ (px)
    float focus_z = 0.0f;
    DofParams dof;
};
// 粒をワールドに置いて、写るものを dots の後ろに足す
void place_motes(const std::vector<Mote>& motes, const Mat4& world, const MoteView& view, std::uint32_t look, std::vector<MoteDot>& dots);
// 奥から順に並べる
void sort_motes(std::vector<MoteDot>& dots);

// ---- 空気の物 (煙・雲と粒) を描く順 ----
struct AirVolume {
    std::size_t before = 0;  // 描く物のこの番号の前に描く
    float depth = 0.0f;      // 範囲の真ん中の奥行き
};
struct AirItem {
    std::size_t index = 0;  // 後ろが透ける物の、描く物の番号と奥行き。描く順
    float depth = 0.0f;
};
// 描く 1 回分: 煙・雲の番号 volume、または粒の first から count 個 (volume < 0)
struct AirPass {
    std::size_t before = 0;
    int volume = -1;
    std::uint32_t first = 0, count = 0;
};
// 奥行き depth の物を、後ろが透ける物のどれの前に描くか (その物の番号。どれよりも手前なら item_count)
std::size_t air_before(std::span<const AirItem> items, std::size_t item_count, float depth);
// 描く順に並べる。dots は奥から並んでいること
std::vector<AirPass> air_passes(std::span<const AirVolume> volumes, std::span<const MoteDot> dots, std::span<const AirItem> items, std::size_t item_count);

}  // namespace text3d
