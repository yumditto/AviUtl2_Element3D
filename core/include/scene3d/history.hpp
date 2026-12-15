#pragma once
// 3Dシーン core: エディタの「元に戻す / やり直す」
//
// シーンの中身は本体の Undo では戻らない (シーンはファイルにあるため) ので、エディタが自分で持つ。
// シーンは小さい (数 KB〜数十 KB) ので、操作 1 回ごとに「操作の前のシーン」を丸ごと覚える。
// ドラッグ中は覚えず、離したときに 1 回だけ覚える (エディタ側で commit を呼ぶ時機を決める)。
#include <cstddef>
#include <deque>
#include <optional>

#include "scene3d/scene.hpp"

namespace scene3d {

// シーンの外にある値 (本体のダイアログの文字の配置 = 位置・回転・拡大率)。一緒に覚えて一緒に戻す。
// 分からない (本体がまだ文字を描いていない) ときは nullopt
using TextPlace = std::optional<Transform>;

class History {
public:
    explicit History(std::size_t limit = 200) : limit_(limit) {}

    // 操作を 1 つ確定した。before は操作の前のシーン (と、その時のダイアログの文字の配置)。やり直しの履歴は捨てる
    void commit(const Scene& before, const TextPlace& before_place = std::nullopt);
    // current を 1 つ前に戻す / やり直す。できなければ false (current は変えない)。
    // place: 今のダイアログの文字の配置を渡すと一緒に覚え、戻した先の配置 (分からなければ nullopt) に変える
    bool undo(Scene& current, TextPlace* place = nullptr);
    bool redo(Scene& current, TextPlace* place = nullptr);
    void clear();

    bool can_undo() const { return !past_.empty(); }
    bool can_redo() const { return !future_.empty(); }
    std::size_t undo_count() const { return past_.size(); }

private:
    std::size_t limit_;
    struct Entry {
        Scene scene;
        TextPlace place;
    };
    std::deque<Entry> past_;    // 末尾が直前
    std::deque<Entry> future_;  // 末尾が次
};

}  // namespace scene3d
