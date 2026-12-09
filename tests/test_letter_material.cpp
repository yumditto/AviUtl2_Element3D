#include <doctest.h>

#include "text3d/letter_material.hpp"

using namespace text3d;

TEST_CASE("文字ごとの質感: 何文字目の指定を読む") {
    using R = std::array<int, 2>;
    CHECK(parse_letter_positions(U"1,3-5") == std::vector<R>{{1, 1}, {3, 5}});
    CHECK(parse_letter_positions(U"２、４〜６") == std::vector<R>{{2, 2}, {4, 6}});  // 全角
    CHECK(parse_letter_positions(U" 7 - 3 ") == std::vector<R>{{7, 7}, {3, 3}});    // 空白をはさむと別の数
    CHECK(parse_letter_positions(U"5-3") == std::vector<R>{{3, 5}});                // 逆向きは入れ替え
    CHECK(parse_letter_positions(U"0,abc,2") == std::vector<R>{{2, 2}});            // 0 と読めない所は飛ばす
    CHECK(parse_letter_positions(U"").empty());
}

TEST_CASE("文字ごとの質感: 位置ごとの番号表 (文字で指定・何文字目で指定・後ろが優先)") {
    LetterMaterials lm{};
    lm[0].select = LetterSelect::Characters;
    lm[0].spec = U"確 ";
    const std::u32string text = U"確定 確変";
    std::vector<std::uint8_t> ids = letter_material_ids(text, lm);
    CHECK(ids == std::vector<std::uint8_t>{1, 0, 0, 1, 0});  // 空白は指定に書いても当たらない
    lm[1].select = LetterSelect::Positions;
    lm[1].spec = U"3-4";  // 空白を数えないので「確」(2 つ目) と「変」
    ids = letter_material_ids(text, lm);
    CHECK(ids == std::vector<std::uint8_t>{1, 0, 0, 2, 2});
    lm[0].select = LetterSelect::None;
    ids = letter_material_ids(text, lm);
    CHECK(ids == std::vector<std::uint8_t>{0, 0, 0, 2, 2});
    // 長い文字列は上限まで
    const std::u32string long_text(kMaxLetterMaterialLetters + 10, U'あ');
    CHECK(letter_material_ids(long_text, lm).size() == kMaxLetterMaterialLetters);
}

TEST_CASE("文字ごとの質感: 文字そのものの面だけ変える") {
    LetterMaterials lm{};
    lm[0].select = LetterSelect::Characters;
    lm[0].spec = U"確";
    lm[0].materials = uniform_face_materials(preset_material(MaterialPreset::RedMetal));
    lm[0].materials.side = preset_material(MaterialPreset::Gold);
    MeshMaterials mm;
    mm.text = uniform_face_materials(preset_material(MaterialPreset::Silver));
    mm.borders[0] = uniform_face_materials(preset_material(MaterialPreset::BlackPlastic));
    const std::vector<std::uint8_t> ids = letter_material_ids(U"確定", lm);
    const PbrMaterial red = preset_material(MaterialPreset::RedMetal);
    const PbrMaterial gold = preset_material(MaterialPreset::Gold);
    const PbrMaterial silver = preset_material(MaterialPreset::Silver);
    CHECK(letter_mesh_material(mm, lm, ids, {FaceGroup::Front, 0, 0}, 0).base_color.x == red.base_color.x);
    CHECK(letter_mesh_material(mm, lm, ids, {FaceGroup::Side, 0, 0}, 0).base_color.y == gold.base_color.y);
    CHECK(letter_mesh_material(mm, lm, ids, {FaceGroup::Front, 0, 0}, 1).base_color.y == silver.base_color.y);  // 「定」
    // 縁取り (文字ごとの縁取りでも) と、位置の無い頂点は元のまま
    CHECK(letter_material_id(ids, {FaceGroup::Front, 0, 1}, 0) == 0);
    CHECK(letter_material_id(ids, {FaceGroup::Front, 0, 0}, kNoLetter) == 0);
    CHECK(letter_mesh_material(mm, lm, ids, {FaceGroup::Front, 0, 1}, 0).base_color.x ==
          preset_material(MaterialPreset::BlackPlastic).base_color.x);
}
