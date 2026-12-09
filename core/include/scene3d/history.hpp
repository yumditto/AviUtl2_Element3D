#pragma once
// 3Dシーン core: エディタの「元に戻す / やり直す」
//
// シーンの中身は本体の Undo では戻らない (シーンはファイルにあるため) ので、エディタが自分で持つ。
// シーンは小さい (数 KB〜数十 KB) ので、操作 1 回ごとに「操作の前のシーン」を丸ごと覚える。
// ドラッグ中は覚えず、離したときに 1 回だけ覚える (エディタ側で commit を呼ぶ時機を決める)。
#include <cstddef>
#include <deque>

#include "scene3d/scene.hpp"

namespace scene3d {

class History {
public:
    explicit History(std::size_t limit = 200) : limit_(limit) {}

    // 操作を 1 つ確定した。before は操作の前のシーン。やり直しの履歴は捨てる
    void commit(const Scene& before);
    // current を 1 つ前に戻す / やり直す。できなければ false (current は変えない)
    bool undo(Scene& current);
    bool redo(Scene& current);
    void clear();

    bool can_undo() const { return !past_.empty(); }
    bool can_redo() const { return !future_.empty(); }
    std::size_t undo_count() const { return past_.size(); }

private:
    std::size_t limit_;
    std::deque<Scene> past_;    // 末尾が直前
    std::deque<Scene> future_;  // 末尾が次
};

}  // namespace scene3d
