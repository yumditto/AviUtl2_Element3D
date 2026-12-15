#pragma once
// 3Dシーン core: エディタの「元に戻す / やり直す」
//
// シーンの中身は本体の Undo では戻らない (シーンはファイルにあるため) ので、エディタが自分で持つ。
// シーンは小さい (数 KB〜数十 KB) ので、操作 1 回ごとに「操作の前のシーン」を丸ごと覚える。
// ドラッグ中は覚えず、離したときに 1 回だけ覚える (エディタ側で commit を呼ぶ時機を決める)。
#include <cstddef>
#include <deque>
#include <any>

#include "scene3d/scene.hpp"

namespace scene3d {

// 操作 1 つ分の、シーンの外にある値 (本体のダイアログの文字の項目の操作の前と後など)。中身はエディタが決める
// (core は本体のダイアログを知らないので std::any)。無い操作は空
using HostState = std::any;

class History {
public:
    explicit History(std::size_t limit = 200) : limit_(limit) {}

    // 操作を 1 つ確定した。before は操作の前のシーン、host はその操作のシーンの外の値。やり直しの履歴は捨てる
    void commit(const Scene& before, HostState host = {});
    // current を 1 つ前に戻す / やり直す。できなければ false (current は変えない)。
    // host: 戻した・やり直した操作のシーンの外の値 (commit で渡したもの。戻す・やり直すで同じものが返る)
    bool undo(Scene& current, HostState* host = nullptr);
    bool redo(Scene& current, HostState* host = nullptr);
    void clear();

    bool can_undo() const { return !past_.empty(); }
    bool can_redo() const { return !future_.empty(); }
    std::size_t undo_count() const { return past_.size(); }

private:
    std::size_t limit_;
    struct Entry {
        Scene scene;
        HostState host;
    };
    std::deque<Entry> past_;    // 末尾が直前
    std::deque<Entry> future_;  // 末尾が次
};

}  // namespace scene3d
