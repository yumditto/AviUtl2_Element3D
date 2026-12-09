#pragma once
// 3Dテキスト コア: 独立した仕事を複数のスレッドで並べて行う
//
// 形の作成 (文字ごとの三角形分割・ベベルの段ごとの輪郭・縁取りごとのベベル) は互いに独立なので、
// CPU のコアに分けて行う。各仕事は結果を自分の置き場所 (添字 i) にだけ書くこと。
// 結果は 1 スレッドで順に行ったときと同じになる (並べ方は結果に影響しない)
#include <cstddef>
#include <functional>

namespace text3d {

// fn(0) 〜 fn(count - 1) を行う。スレッドは入れ子の呼び出しも合わせて最大でコア数まで
// (空きがなければ呼び出し元のスレッドだけで順に行う)。
// 仕事の中で例外が出たら、全部終わったあとで最初の 1 つを投げ直す
void parallel_for(std::size_t count, const std::function<void(std::size_t)>& fn);

}  // namespace text3d
