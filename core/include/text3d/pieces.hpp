#pragma once
// 3Dテキスト コア: 文字をつながっていない部分 (パーツ) ごとに分ける (3Dシーンの M2-84、文字分解)
//
// 「い」は 2 つ、「三」は 3 つ、「回」は 2 つ。分け方は、塗りの規則で重なりを合わせた輪郭の、外側 1 つにつき 1 パーツ。
// 穴は囲んでいる塊のもの、穴の中の島は別のパーツ、点だけで触れている所は切る。
//
// 三角形の作り方は変えない。文字の形 (build_text_mesh) は「どの三角形がどのパーツか」を決めて ExtrudedGlyph を分けるだけで、
// どう分けるか (まとめ方・数・並び) は、形とは別に作った表 (PieceTable) で決める。だから、形を作る前に数と順番が分かる。
// 表の座標は字の大きさによらない (文字の大きさを 1 とする)。大きさを動かしても、表は作り直さない
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "text3d/outline.hpp"

namespace text3d {

enum class AnimOrder : std::uint8_t;

// 1 つの塊
struct Piece {
    std::vector<Contour> contours;  // 外側、そのあとに穴 (見えないほど小さい塊を足したときは、その輪郭も)
    Vec2 lo, hi;                    // 外接矩形
    float area = 0.0f;              // 塗られている面積
};

// 重なりを合わせた輪郭 (FlatShape::boundaries の向きの決まり) を塊ごとに分ける。塗りの面積が min_area に足りない塊は、近い塊に足す。
// 並びは上から (同じ高さなら左から)。大きさを変えても同じ並びになるように、高さは全体の 1/50 に丸めて比べる
std::vector<Piece> find_pieces(const std::vector<Contour>& boundaries, float min_area = 0.0f);

// 点が塊の中か (穴は外)
bool inside(const Piece& piece, Vec2 p);
// 点のある塊の番号。どの中でもなければ一番近いもの (塊が無ければ -1)
int piece_at(const std::vector<Piece>& pieces, Vec2 p);
// 塊どうしのすき間。limit 以上なら limit を返す (途中で止める)
float piece_gap(const Piece& a, const Piece& b, float limit);

// 見えないほど小さい塊の面積 (文字の大きさの 2 乗に対する割合)
inline constexpr float kTinyPiece = 1.0e-5f;

// 1 つの字形を分けたもの (まとめる前)。文字の大きさを 1 とした座標で、原点は字形の原点
struct GlyphPieces {
    std::vector<Piece> pieces;
    Vec2 lo, hi;  // 字形全体の外接矩形
};
GlyphPieces split_glyph(const Outline& outline, float font_size);

// 文字列の中の 1 文字
struct LetterPieces {
    std::size_t text_index = 0;                  // 制御文字を除いた文字列での位置
    std::shared_ptr<const GlyphPieces> glyph;
    std::vector<int> group_of;                   // 元のパーツ → まとめた後の番号 (0〜。元のパーツの並びの順)
    std::vector<Piece> groups;                   // まとめた後のパーツ (contours は空。範囲と面積だけ)
    int first = 0;                               // 前の文字までのパーツの数
};
struct PieceTable {
    std::vector<LetterPieces> letters;  // 形のある文字だけ。文字列の順
    int total = 0;                      // パーツの数
    int most = 0;                       // 1 文字のパーツの数の一番多いもの
    const LetterPieces* find(std::size_t text_index) const;
};

// 元のパーツを番号 group_of の組にまとめる (番号は 0 から詰め直す)。数が合わなければ、まとめない
void set_groups(LetterPieces& letter, const std::vector<int>& group_of);
// すき間が gap (文字の大きさに対する割合) 以下のパーツをまとめる組
std::vector<int> near_groups(const GlyphPieces& glyph, float gap);
// first・total・most を決める
void count_pieces(PieceTable& table);

// 文字の中の順番
enum class PieceOrder : std::uint8_t {
    Left = 0,
    Top = 1,
    Large = 2,
    Random = 3,
};
inline constexpr int kPieceOrderCount = 4;

// 文字列から分けた文字 (TextPart) が覚えておく、元の文字列でのパーツの番号。count が 0 なら覚えていない
struct PiecePlace {
    int count = 0;    // 元の文字列のパーツの数
    int most = 0;     // 1 文字のパーツの数の一番多いもの
    int first = 0;    // 自分より前の文字のパーツの数 (順番が「先頭から」のとき)
    int center = 0;   // 「真ん中から外へ」のとき
    int outside = 0;  // 「外から真ん中へ」のとき
    bool operator==(const PiecePlace&) const = default;
};
// 表の letter 番目の文字の場所
PiecePlace piece_place(const PieceTable& table, std::size_t letter);

// 文字アニメの 1 段が、パーツをどう数えるか
struct PieceRule {
    bool on = false;            // オフなら文字ごと
    PieceOrder order = PieceOrder::Left;
    bool restart = false;       // 1文字ごとに始めから数える (全部の文字が同時に始まる)
    bool letter_pivot = false;  // 回転と拡大の中心を、文字の中心にする
    bool numbered = false;      // 順番ではなく通し番号を使う (ゆらぎ・ばらつき)。restart は見ない
    bool border_last = false;   // 文字ごとの縁取りを、最後に動くパーツに合わせる (退場)。初めは最初に動くもの
    bool operator==(const PieceRule&) const = default;
};

// パーツの動く順番。ranks はパーツの通し番号 (LetterPieces::first + まとめた後の番号) → 何番目か
struct PieceRanks {
    std::vector<int> ranks;
    int count = 0;  // 順番の数 (restart なら most)
};
// 文字どうしの順番は order、文字の中は rule.order。order がランダムなら、文字をまたいで混ぜる (restart なら文字の中で混ぜる)。
// place: 文字列から分けた文字なら、元の文字列での場所。letter はその文字の、元の文字列での番号 (乱数に使う)
PieceRanks piece_ranks(const PieceTable& table, AnimOrder order, std::uint32_t seed, const PieceRule& rule, const PiecePlace* place = nullptr,
                       int letter = 0);

}  // namespace text3d
