#pragma once
// 3Dシーン M1-2: 質感ごとに描き分ける計画 (docs/m1-material-design.md 5.1・5.2)
//
// 形の三角形を「描き方」(透明の扱い・両面) が同じものどうしでまとめ、1 回の Draw にする範囲を決める。
// D3D11 には依存しない (plugin/render の d3d_renderer が使う)。
//
// - 頂点の面の枠 (mesh_material_slot。文字・縁取り × 前面・ベベル・側面・背面の 36) で質感が決まる形 (文字・図形・押し出し…):
//   使っている枠の描き方がみな同じなら、今までどおり形全体を 1 回で描く (並びを変えないので見た目は前と同じ)。
//   違うときだけ、三角形を枠の順に並べ替えた番号 (sort_triangles_by_slot) で、描き方ごとの範囲に分ける。
// - 塊に質感の番号を持つ形 (読み込んだモデル。ExtrudedGlyph::material): 塊の並びのまま質感ごとの範囲 (material_ranges) で描く。
//   36 個目までの質感は頂点の面の枠の値で描け、37 個目以降は範囲ごとに質感を渡す (36 個の上限をなくす)。
// - 描く順: 不透明 (両面の範囲は裏面カリングなし) → 半透明 (乗算済みαで重ねる)。切り抜きで見えない範囲は描かない (影も落とさない)。
#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "text3d/pbr.hpp"
#include "text3d/text_mesh.hpp"

namespace text3d {

// 描き方の種類。Hidden = 描かない (切り抜きで見えない・不透明度 0)、Opaque = 不透明 (クリスタルの透けて見える割合も
// こちら。物ごとに奥から重ねる DrawItem::blend で混ぜる)、Blend = 半透明 (不透明の後に重ねる)
enum class DrawPass : std::uint8_t { Hidden, Opaque, Blend };

struct SegmentState {
    DrawPass pass = DrawPass::Opaque;
    bool cull = true;  // 裏面カリング (両面の質感は false)
    // テクスチャ (M1-5): 画像の組 (PbrMaterial::textures) が違えば別に描く。
    // clip: 不透明度が画素ごとに変わるので、影も画像で切り抜く
    bool clip = false;
    // 後ろの物を屈折させて見せる (M1-6。refracts_scene)。そこまでに描いた絵の写しを読むので、物の中で最後の不透明として描く
    bool refract = false;
    // 裏からも描く形 (MaterialRange::double_sided)。混ぜて描くとき (半透明・透けて見えるガラス) は、表の面 → 裏の面の順に 2 回で描く
    // (1 回だと、表の面の奥にある裏の面が、三角形の並びしだいで透けたり隠れたりする)。cull は false
    bool front_first = false;
    std::uint32_t textures = 0;
    bool operator==(const SegmentState&) const = default;
};
// crystal: 中を通る光を光線で追う (M2-35)。厚みによらず、光が中を通る質感は全部、屈折 (refract) として描く
SegmentState draw_state(const PbrMaterial& m, bool crystal = false);

// 面の枠 (mesh_material_slot の番号) ごとの描き方
using SlotStates = std::array<SegmentState, kMeshMaterialSlots>;
SlotStates slot_states(const MeshMaterials& m, bool crystal = false);
// present: 使っている枠のビット (bit i = 枠 i)。使っている枠の描き方がみな同じか
bool slot_states_uniform(const SlotStates& states, std::uint64_t present);
// 36 枠すべての描き方が同じか (三角形を調べずに分かる速い場合)
bool slot_states_uniform(const SlotStates& states);
// 半透明の文字 (文字アニメのフェード) を、文字の中でも面の枠ごとに描き分けるか (M1-10)。画像がある・見えない枠がある・
// 両面と片面が混ざるとき。どれも無ければ文字ごとに 1 回で描ける (深度だけ → 手前の面の色、なので半透明かどうかは関係ない)
bool letters_need_slots(const SlotStates& states);
// letters_need_slots の描き分けで、隣の枠とまとめて描けるか
bool same_letter_group(const SegmentState& a, const SegmentState& b);

// 質感の範囲 (塊の質感の番号から)。first・count は描く要素 (番号で描く形は番号、でなければ頂点) の位置
struct MaterialRange {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::uint32_t material = kNoGlyphMaterial;  // 質感の番号 (kNoGlyphMaterial なら頂点の面の枠で決める)
    bool double_sided = false;  // 質感に関係なく裏からも描く (ExtrudedGlyph::double_sided)
};
// 形の塊 (文字 → 縁取り) の質感の範囲。どの塊も質感の番号を持たなければ空。隣り合う同じ質感はまとめる。
// indexed: 番号で描く (renderer_meshes.cpp の to_gpu_vertices(mesh, indices) で番号ができる形)。位置の数え方は to_gpu_vertices と同じ
// (番号で描くとき: 塊ごとに番号 (無ければ walls の頂点) + caps の頂点。でなければ塊ごとに三角形の数 × 3)
std::vector<MaterialRange> material_ranges(const TextMesh& mesh, bool indexed);

// 三角形を枠の順に並べ替えた結果 (数え上げの並べ替え。O(N))。order: 三角形の番号を枠の順に。
// start[s]〜start[s + 1]: 枠 s の三角形 (order の位置)。present: 使っている枠のビット
struct SlotSort {
    std::vector<std::uint32_t> order;
    std::array<std::uint32_t, kMeshMaterialSlots + 1> start{};
    std::uint64_t present = 0;
};
// tri_slots: 三角形ごとの枠の番号 (kMeshMaterialSlots 以上は最後の枠にする)
SlotSort sort_triangles_by_slot(std::span<const std::uint8_t> tri_slots);

// 1 回の Draw の範囲。first・count は要素の位置 (sorted なら並べ替えた番号の位置)。
// material: 質感の番号 (kSlotMaterial なら頂点の面の枠の値で描く)
inline constexpr std::uint32_t kSlotMaterial = 0xffffffffu;
struct DrawSegment {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::uint32_t material = kSlotMaterial;
    SegmentState state;
    bool sorted = false;
    bool operator==(const DrawSegment&) const = default;
};

// 枠で質感が決まる形: 使っている枠の描き方が同じなら全体 [0, count) を 1 つ、違えば sort (要素は三角形 × 3) の範囲で
std::vector<DrawSegment> plan_slot_segments(const SlotStates& states, std::uint32_t count, const SlotSort* sort);
// 塊に質感の番号を持つ形: 範囲ごと (limit より後は切る)。質感の番号が slot_materials より小さければ頂点の面の枠の値で描ける
// (kSlotMaterial にして隣とまとめる)。番号が materials の外 (kNoGlyphMaterial など) は fallback の描き方で枠の値
std::vector<DrawSegment> plan_range_segments(std::span<const MaterialRange> ranges, std::span<const PbrMaterial> materials,
                                             std::uint32_t slot_materials, std::uint32_t limit, SegmentState fallback, bool crystal = false);
// 描く順に並べる: 見えないものを外し、不透明 → 屈折 (SegmentState::refract) → 半透明 (それぞれ元の順)。隣り合い、描き方・質感・並べ替えが同じものはまとめる
// blend: 物ごと混ぜて描く (DrawItem::blend)。混ぜて描く front_first の範囲は、範囲ごとに表 → 裏と描くのでまとめない
std::vector<DrawSegment> order_segments(std::vector<DrawSegment> segments, bool blend = false);

}  // namespace text3d
