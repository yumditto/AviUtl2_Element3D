#pragma once
// 3Dシーン core: シーンの文字を分ける・パスにする (M2-83、docs/m3-text.md の「PR 6」)
//
//   1文字ずつに分解: 文字列を、1 文字 1 つの 3Dテキストに分けて、グループに入れる。
//   輪郭をパスに変換: 字の輪郭を、押し出しのパスにする。1 つにまとめるか、1 文字ずつ (グループ) か。
//   パーツずつに分解 (M2-84): 「い」を 2 つのように、つながっていない部分ごとの押し出しにする。
//
// 見た目の位置は変えない。分けた文字の頂点は、元の文字列の中にあった所のまま (TextShape::offset・パスの座標) で、
// 文字列全体にかかるもの (グラデーション・シャイン・画像・変形・文字アニメの順番) は、元の範囲 (Object::part・Deformer::range_lo) を
// 覚えておく。だから描き方は変えずに、分ける前と同じ絵になる。
//
// 元の文字のオブジェクトは、そのままの id でグループ (1 つにまとめるときは押し出し) に変わる。位置・回転・拡大率のキー、親子、
// カメラのピントなどは、そのまま続く。
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/scene.hpp"
#include "scene3d/shape.hpp"

namespace scene3d {

enum class TextSplit {
    Letters,      // 1文字ずつに分解 (3Dテキスト)
    LetterPaths,  // 輪郭をパスに変換: 1文字ずつ
    OnePath,      // 輪郭をパスに変換: 1つのパス
    Pieces,       // パーツずつに分解 (M2-84): 文字ごとのグループの中に、つながっていない部分 1 つずつの押し出し
};

inline constexpr int kMaxSplitLetters = 500;  // 1 度に分ける文字 (パーツ) の数の上限

// できない理由 (UTF-8。画面に出す)。できるなら null。shown はその時間のシーン (文字列をキーで切り替えているときは、出ている文字列で決める)。
// 形は作らないので、メニューを開いている間、毎フレーム呼んでよい
const char* text_split_problem(const Scene& shown, const Object& text, TextSplit kind);

struct TextSplitResult {
    bool ok = false;
    std::string error;               // できなかった理由 (UTF-8)
    std::vector<std::string> parts;   // 分けた文字・パーツの id (前から)。1 つにまとめたときは空
    std::vector<std::string> groups;  // パーツに分けた文字ごとのグループの id
    bool stopped_keys = false;       // 大きさ・字間・行間・カーニング・文字列のキーを、その時間の値で止めた
    // パスにして無くなったもの。押し出しには無い効果 (「グラデーション」「文字の発光」「文字アニメ」など)
    std::vector<std::string> lost;
};

// scene の文字 id を、時間 time の形で分ける。できなければ scene は変えない。
// コントロールの値 controls は、止める値を決めるのに使う。字の形は fonts から読む (ベベルや縁取りは作らないので、数 ms で終わる)
TextSplitResult split_text(Scene& scene, std::string_view id, TextSplit kind, double time, std::span<const float> controls,
                           GlyphSourceFactory& fonts);

}  // namespace scene3d
