#pragma once
// 3Dシーン core: 文字分解 (M2-84、docs/m3-text.md の「PR 7」)
//
// 文字を、つながっていない部分 (パーツ) ごとに文字アニメで動かす。分け方・順番の計算は text3d の pieces.hpp。
// ここは、文字のオブジェクト (Object::pieces) から、どう分けるかの表 (text3d::PieceTable) を作る。
//
// 表は、字形だけを決まった大きさで読んで作る。文字の大きさ・字間・奥行き・ベベルが変わっても同じなので、動かしても作り直さない。
// 形を作る前に数と順番が分かるので、文字アニメ (apply_text_animators) も、右の設定の「42 パーツ」も、視点の線も、この表を使う。
#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "scene3d/scene.hpp"
#include "scene3d/shape.hpp"
#include "text3d/pieces.hpp"

namespace scene3d {

// 文字のオブジェクト (その時間の値) の、パーツの表を作る。作れなければ null。
// 同じ文字列・フォント・まとめ方なら前に作ったものを返す (別のオブジェクトでも)。1 つのスレッドから使う
class PieceCache {
public:
    std::shared_ptr<const text3d::PieceTable> get(const Object& text, GlyphSourceFactory& fonts);
    // フォントを読み直したとき
    void clear();
    // 字形を分けた回数 (テスト・ログ用)
    int split_glyphs = 0;

private:
    struct Made {
        std::shared_ptr<const text3d::PieceTable> table;
        std::uint64_t used = 0;
    };
    std::unordered_map<std::string, std::shared_ptr<const text3d::GlyphPieces>> glyphs_;
    std::unordered_map<std::string, Made> tables_;
    std::uint64_t clock_ = 0;
};
// apply_text_animators に渡す、表の元
using PieceTables = std::function<std::shared_ptr<const text3d::PieceTable>(const Object&)>;

// 分け方を決める値 (順番・数え方など、形に効かない値は入れない) を、形の鍵の後ろに足す
void append_piece_key(std::string& key, const TextPieces& pieces);

// 文字分解を使えない理由 (UTF-8)。使えるなら null
const char* text_pieces_problem(const Scene& scene, const Object& text, const SceneIds* ids = nullptr);
// くり抜き・合体に使っている文字か (自分の段・組み合わせるグループ・相手の形)
bool is_combined_text(const Scene& scene, const Object& text, const SceneIds* ids = nullptr);

//---------------------------------------------------------------------
//	手で直す (視点で選んだパーツを、まとめる・分ける)
//---------------------------------------------------------------------
// 文字列が pieces.text から now に変わったとき、文字の番号を合わせる (カーニングと同じ。前と同じ所は同じ文字)
void remap_pieces(TextPieces& pieces, std::u32string_view now);
// 選んだパーツ
struct PieceRef {
    int letter = 0;  // 制御文字を除いた文字列での位置
    int piece = 0;   // まとめた後の番号
    bool operator==(const PieceRef&) const = default;
};
// 選んだパーツを、文字ごとに 1 つにまとめる / 元のパーツへ戻す。変わったら true。
// table は今の表 (pieces から作ったもの)。pieces.text は表の文字列 (now) にそろえる
bool join_pieces(TextPieces& pieces, const text3d::PieceTable& table, std::span<const PieceRef> picked, std::u32string_view now);
bool break_pieces(TextPieces& pieces, const text3d::PieceTable& table, std::span<const PieceRef> picked, std::u32string_view now);
// まとめる・分けるが使えるか
bool can_join(const text3d::PieceTable& table, std::span<const PieceRef> picked);
bool can_break(const text3d::PieceTable& table, std::span<const PieceRef> picked);
// 手で直した文字のうち、字形のパーツの数が変わって使えなくなったもの (自動に戻っている文字の位置)
std::vector<int> stale_piece_letters(const TextPieces& pieces, const text3d::PieceTable& table, std::u32string_view now);

}  // namespace scene3d
