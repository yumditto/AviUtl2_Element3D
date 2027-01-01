#pragma once
// 3Dシーン core: 視点でパーツを囲む線と、パーツの選択 (M2-84、文字分解)。エディタだけで使い、絵には出ない
//
// 線は、分け方の表 (PieceTable) の輪郭を、形の中の文字の場所に合わせたもの。形を作り直さずに済み、文字アニメで動いていても
// 動いた所に出る。選ぶときは、画面に出ている線の内側かどうかで決めるので、見えている線と選べる所が必ず合う
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "scene3d/frame.hpp"
#include "scene3d/scene.hpp"
#include "scene3d/scene_copies.hpp"
#include "scene3d/text_pieces.hpp"
#include "text3d/text_mesh.hpp"

namespace scene3d {

// パーツ 1 つの輪郭 (オブジェクトの座標。文字の側面が始まる奥行きに置く)
struct PieceOutline {
    PieceRef ref;
    int number = 0;         // 文字列を通しての番号 (線の色を決める)
    std::size_t glyph = 0;  // 動きを決める文字 (TextMesh::glyphs の番号)
    std::vector<std::vector<Vec3>> contours;
};
// 形 mesh (パーツに分けたものでも、文字ごとのものでもよい) と表から作る。形か表が変わったときだけ呼ぶ
std::vector<PieceOutline> piece_outlines(const text3d::TextMesh& mesh, const text3d::PieceTable& table);

// 画面に写したもの
struct ScreenPiece {
    PieceRef ref;
    int number = 0;
    float depth = 0.0f;  // 手前ほど小さい
    std::vector<std::vector<text3d::Vec2>> contours;
};
// 視点に写す (width × height の px)。文字アニメと変形で動いた所に置く。散布している文字は、1 つ目の写し。
// 見えないパーツ (不透明度 0・カメラの後ろ) は入れない
std::vector<ScreenPiece> screen_pieces(const Scene& scene, const Object& object, const text3d::TextMesh& mesh, std::u32string_view text,
                                       std::span<const PieceOutline> outlines, const FrameCamera& camera, float width, float height,
                                       const ShapeLookup& shape_of = {});
// 点のあるパーツ (重なっていれば手前)
std::optional<PieceRef> pick_piece(std::span<const ScreenPiece> pieces, text3d::Vec2 at);

}  // namespace scene3d
