#include <doctest.h>

#include "text3d/material_draw.hpp"

using namespace text3d;

namespace {

PbrMaterial blend(float opacity) {
    PbrMaterial m;
    m.alpha_mode = AlphaMode::Blend;
    m.opacity = opacity;
    return m;
}

ExtrudedGlyph glyph(std::size_t triangles, std::uint32_t material) {
    ExtrudedGlyph g;
    g.walls.resize(triangles * 3);
    g.material = material;
    return g;
}

}  // namespace

TEST_CASE("描き分け: 質感から描き方 (不透明・半透明・見えない・両面)") {
    PbrMaterial m;
    CHECK(draw_state(m) == SegmentState{DrawPass::Opaque, true});
    m.double_sided = true;
    CHECK(draw_state(m) == SegmentState{DrawPass::Opaque, false});
    CHECK(draw_state(blend(0.5f)).pass == DrawPass::Blend);
    CHECK(draw_state(blend(1.0f)).pass == DrawPass::Opaque);  // 不透明度 1 の半透明は不透明として描く
    CHECK(draw_state(blend(0.0f)).pass == DrawPass::Hidden);
    PbrMaterial mask;
    mask.alpha_mode = AlphaMode::Mask;
    mask.opacity = 0.2f;
    CHECK(draw_state(mask).pass == DrawPass::Hidden);
    mask.opacity = 0.8f;
    CHECK(draw_state(mask).pass == DrawPass::Opaque);
    // クリスタルの透けて見える割合は不透明の範囲 (物ごとに奥から重ねる今までの描き方)
    CHECK(draw_state(preset_material(MaterialPreset::Crystal)).pass == DrawPass::Opaque);
}

TEST_CASE("描き分け: 使っている枠の描き方が同じなら全体を 1 回 (並びを変えない)") {
    MeshMaterials mm;
    mm.text = uniform_face_materials(preset_material(MaterialPreset::Gold));
    for (auto& b : mm.borders) b = mm.text;
    SlotStates st = slot_states(mm);
    CHECK(slot_states_uniform(st));
    auto segs = plan_slot_segments(st, 300, nullptr);
    REQUIRE(segs.size() == 1);
    CHECK(segs[0] == DrawSegment{0, 300, kSlotMaterial, SegmentState{}, false});

    // 使っていない枠 (縁取り) だけ半透明: 三角形を調べて、使っていなければ 1 回
    mm.borders[3].front = blend(0.5f);
    st = slot_states(mm);
    CHECK_FALSE(slot_states_uniform(st));
    const std::vector<std::uint8_t> tri_slots = {2, 0, 2, 1, 0, 3};  // 側面・前面・側面・ベベル・前面・背面
    const SlotSort sort = sort_triangles_by_slot(tri_slots);
    CHECK(sort.present == 0b1111u);
    segs = plan_slot_segments(st, 18, &sort);
    REQUIRE(segs.size() == 1);
    CHECK_FALSE(segs[0].sorted);
}

TEST_CASE("描き分け: フェード中の文字は、画像・見えない枠・両面の混ざりがあるときだけ枠ごとに描く (M1-10)") {
    MeshMaterials mm;
    mm.text = uniform_face_materials(preset_material(MaterialPreset::Gold));
    for (auto& b : mm.borders) b = mm.text;
    CHECK_FALSE(letters_need_slots(slot_states(mm)));
    mm.borders[0].side = blend(0.5f);  // 半透明が混ざるだけなら 1 回 (文字全体を 1 枚の板のように薄くする)
    CHECK_FALSE(letters_need_slots(slot_states(mm)));

    MeshMaterials hidden = mm;
    hidden.text.front = blend(0.0f);
    CHECK(letters_need_slots(slot_states(hidden)));
    MeshMaterials both = mm;
    both.text.side.double_sided = true;
    CHECK(letters_need_slots(slot_states(both)));
    MeshMaterials image = mm;
    image.text.front.textures = 1;
    CHECK(letters_need_slots(slot_states(image)));

    const SegmentState solid = draw_state(mm.text.front);
    CHECK(same_letter_group(solid, draw_state(mm.borders[0].side)));  // 不透明と半透明はまとめる
    CHECK_FALSE(same_letter_group(solid, draw_state(hidden.text.front)));
    CHECK_FALSE(same_letter_group(solid, draw_state(both.text.side)));
    CHECK_FALSE(same_letter_group(solid, draw_state(image.text.front)));
}

TEST_CASE("描き分け: 枠の順の並べ替え (数え上げ) と描き方ごとの範囲") {
    const std::vector<std::uint8_t> tri_slots = {2, 0, 2, 1, 0, 3, 200};  // 200 は最後の枠 (35)
    const SlotSort sort = sort_triangles_by_slot(tri_slots);
    CHECK(sort.order == std::vector<std::uint32_t>{1, 4, 3, 0, 2, 5, 6});  // 同じ枠の中は元の順
    CHECK(sort.start[0] == 0);
    CHECK(sort.start[1] == 2);
    CHECK(sort.start[2] == 3);
    CHECK(sort.start[3] == 5);
    CHECK(sort.start[kMeshMaterialSlots] == 7);
    CHECK(((sort.present >> 35) & 1u) == 1u);

    MeshMaterials mm;
    mm.text = uniform_face_materials(preset_material(MaterialPreset::Gold));
    for (auto& b : mm.borders) b = mm.text;
    mm.text.side = blend(0.4f);  // 側面だけ半透明
    mm.text.back.double_sided = true;
    const SlotStates st = slot_states(mm);
    const std::vector<DrawSegment> segs = order_segments(plan_slot_segments(st, 21, &sort));
    // 不透明 (前面・ベベル) → 不透明の両面 (背面) → 不透明 (枠 35) → 半透明 (側面)
    REQUIRE(segs.size() == 4);
    CHECK(segs[0] == DrawSegment{0, 9, kSlotMaterial, SegmentState{DrawPass::Opaque, true}, true});
    CHECK(segs[1] == DrawSegment{15, 3, kSlotMaterial, SegmentState{DrawPass::Opaque, false}, true});
    CHECK(segs[2] == DrawSegment{18, 3, kSlotMaterial, SegmentState{DrawPass::Opaque, true}, true});
    CHECK(segs[3] == DrawSegment{9, 6, kSlotMaterial, SegmentState{DrawPass::Blend, true}, true});
}

TEST_CASE("描き分け: 中を通る光を追うときは、光が通る質感を全部、屈折として描く") {
    MeshMaterials mm;
    mm.text = uniform_face_materials(preset_material(MaterialPreset::Gold));
    for (auto& b : mm.borders) b = mm.text;
    mm.text.front = preset_material(MaterialPreset::Crystal);
    mm.text.front.thickness = 0.0f;  // 厚みが無くても
    CHECK_FALSE(slot_states(mm)[0].refract);
    const SlotStates st = slot_states(mm, true);
    CHECK(st[0].refract);
    CHECK_FALSE(st[1].refract);  // ベベルは金
    const std::vector<MaterialRange> ranges = {{0, 6, 0}, {6, 3, 1}};
    const std::vector<PbrMaterial> mats = {mm.text.front, mm.text.bevel};
    const auto segs = plan_range_segments(ranges, mats, kMeshMaterialSlots, 9, {}, true);
    REQUIRE(segs.size() == 2);
    CHECK(segs[0].state.refract);
    CHECK_FALSE(segs[1].state.refract);
}

TEST_CASE("描き分け: 見えない範囲は描かない") {
    std::vector<DrawSegment> segs = {{0, 6, kSlotMaterial, {DrawPass::Hidden, true}, true},
                                     {6, 3, kSlotMaterial, {DrawPass::Opaque, true}, true}};
    const auto out = order_segments(segs);
    REQUIRE(out.size() == 1);
    CHECK(out[0].first == 6);
}

TEST_CASE("描き分け: モデルの塊の質感の範囲 (36 個の上限なし)") {
    TextMesh mesh;
    mesh.glyphs.push_back(glyph(2, 0));
    mesh.glyphs.push_back(glyph(1, 0));   // 隣の同じ質感はまとめる
    mesh.glyphs.push_back(glyph(4, 40));  // 41 個目の質感
    mesh.glyphs.push_back(glyph(0, 3));   // 空の塊は飛ばす
    mesh.glyphs.push_back(glyph(1, 1));
    const std::vector<MaterialRange> ranges = material_ranges(mesh, false);
    REQUIRE(ranges.size() == 3);
    CHECK(ranges[0].first == 0);
    CHECK(ranges[0].count == 9);
    CHECK(ranges[0].material == 0);
    CHECK(ranges[1].first == 9);
    CHECK(ranges[1].count == 12);
    CHECK(ranges[1].material == 40);
    CHECK(ranges[2].first == 21);
    CHECK(ranges[2].material == 1);

    // 番号で描く形: 番号の数 + caps
    TextMesh indexed;
    ExtrudedGlyph g = glyph(0, 2);
    g.walls.resize(4);
    g.indices = {0, 1, 2, 0, 2, 3, 9};  // 3 つずつに満たない余りは数えない
    indexed.glyphs.push_back(g);
    const auto ir = material_ranges(indexed, true);
    REQUIRE(ir.size() == 1);
    CHECK(ir[0].count == 6);

    // どの塊も質感の番号を持たない (文字・図形) なら空
    TextMesh text;
    text.glyphs.push_back(glyph(3, kNoGlyphMaterial));
    CHECK(material_ranges(text, false).empty());

    // 計画: 36 個目までは枠の値 (まとめられる)、それより後は範囲の質感。半透明は後に
    std::vector<PbrMaterial> mats(41);
    mats[1] = blend(0.5f);
    const auto segs =
        order_segments(plan_range_segments(ranges, mats, kMeshMaterialSlots, 1000, SegmentState{}));
    REQUIRE(segs.size() == 3);
    CHECK(segs[0] == DrawSegment{0, 9, kSlotMaterial, SegmentState{}, false});
    CHECK(segs[1] == DrawSegment{9, 12, 40, SegmentState{}, false});
    CHECK(segs[2].material == kSlotMaterial);
    CHECK(segs[2].state.pass == DrawPass::Blend);
    // limit で切る (文字アニメの不透明な所まで)
    const auto cut = plan_range_segments(ranges, mats, kMeshMaterialSlots, 10, SegmentState{});
    REQUIRE(cut.size() == 2);
    CHECK(cut[1].count == 1);
}
