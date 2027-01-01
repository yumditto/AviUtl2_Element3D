#pragma once
// 3Dシーン core: 文字ごとのカーニング (M2-10)
//
// 文字オブジェクトの Kerning (scene.hpp) に、制御文字を除いた文字列の位置ごとのずれを持つ。
//   - x: その文字から行の終わりまでをずらす (AE のカーニング。後ろの文字も一緒に動く)
//   - y: その文字だけを上下にずらす (ベースラインシフト)
// 形は文字を並べたあとにずらして作る (制御文字 <p> と同じ。揃えは並べたときのまま)。縁取りもずらした文字でつながる。
// 文字列が変わったら (ダイアログで文字を打ち直したなど)、前と同じ所は同じ番号のまま、変わった所より後ろは
// 増えた・減った文字の数だけ番号をずらす。変わった所の中は、新しい文字の数より後ろの番号を消す。
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/scene.hpp"
#include "text3d/rich_text.hpp"

namespace scene3d {

// UTF-32 → UTF-8 (Kerning::text に入れる形)
std::string kerning_text(std::u32string_view display);

// 文字の番号の付け替え: 文字列が before から now (制御文字を除いた文字列) に変わったとき、前の番号 → 今の番号 (無くなれば -1)。
// before が空 (文字列を覚えていない) なら、番号はそのまま。カーニングと文字分解 (text_pieces.hpp) で使う
std::function<int(int)> letter_remap(const std::string& before, std::u32string_view now);

// 文字列が k.text から now (制御文字を除いた文字列) に変わったとき、番号を合わせて k.text を now にする。
// 消した文字の id を返す (キーは prune_animation で消える)
std::vector<std::string> remap_kerning(Kerning& k, std::u32string_view now);

// 文字列の位置ごとのずれ (now の長さ。x は行の中で前からの合計)。番号は now に合わせてから使う。
// ずれが 1 つも無ければ空
std::vector<text3d::Offset3> kerning_offsets(const Kerning& k, std::u32string_view now);

// index の文字のカーニング。無ければ null
const LetterKern* find_kern(const Kerning& k, int index);
LetterKern* find_kern(Kerning& k, int index);
// index の文字のカーニング。無ければ新しい id で足す (番号の順に並べる)
LetterKern& kern_at(Kerning& k, int index);
// 選んだ文字 (letters: 制御文字を除いた文字列 text の位置) を (dx, dy) 動かす (エディタのギズモ)。
// 縦は選んだ文字ごとに足し、横は行ごとに一番前の選んだ文字にだけ足す (後ろの文字は一緒に動くので、選んだ文字はどれも
// 同じだけ動く)。k の番号は text に合わせてから呼ぶ
void move_letters(Kerning& k, std::span<const int> letters, std::u32string_view text, float dx, float dy);
// 使っていない id ("k" + 今までの最大 + 1)
std::string next_kern_id(std::span<const LetterKern> list);

}  // namespace scene3d
