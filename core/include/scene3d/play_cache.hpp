#pragma once
// 3Dシーン core: 再生で描いた絵を残す所 (M2-76 の先読み。docs/m3-operation.md の「PR 4」)
//
// 絵は鍵 (picture_key.hpp) で引く。鍵が同じなら同じ絵なので、動かない所が続くシーンでは、何コマあっても 1 枚で済む。
// コマの番号は、メモリが足りないときに捨てる順を決めるためだけに使う:
//   1. どのコマからも使われなくなった絵 (値を変えた・視点を動かした)。最後に使ったのが古い順
//   2. 再生範囲の外のコマの絵。範囲から遠い順
//   3. 範囲の中では、次に出すまでが一番長いコマの絵。再生は範囲を繰り返すので、いま出したばかりのコマが一番後になる。
//      (「今の時間から遠い順」に捨てると、範囲が上限に入りきらないとき、どのコマも次の周の前に捨てられて 1 枚も使えない)
// 画面のスレッドだけが使う (詰めるのは別のスレッド)。
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>

#include "scene3d/picture_key.hpp"
#include "scene3d/picture_pack.hpp"
#include "scene3d/play_range.hpp"

namespace scene3d {

// 残した絵 1 枚
struct KeptPicture {
    PackedPicture color;  // 描き上がり (乗算済みα)
    PackedPicture depth;  // グリッドを物で隠すための奥行き。グリッドを出していなければ空
    std::size_t memory() const { return sizeof(KeptPicture) + color.memory() + depth.memory(); }
};

struct PlayCacheStats {
    long long kept = 0;     // 残した数
    long long used = 0;     // 描かずに出した数
    long long dropped = 0;  // 捨てた数
    std::size_t pictures = 0;
    std::size_t bytes = 0;
};

class PlayCache {
public:
    // 上限を変える。今より小さければ、その場で捨てる
    void set_limit(std::size_t bytes);
    std::size_t limit() const { return limit_; }
    // 再生範囲と今のコマ (捨てる順を決める)
    void set_position(const FrameSpan& span, long long now);

    // frame を鍵 key で出す。残していなければ null。どちらでも、frame が今どの絵かを覚え直す
    std::shared_ptr<const KeptPicture> find(long long frame, const PictureKey& key);
    bool has(const PictureKey& key) const { return pictures_.count(key) != 0; }
    std::size_t bytes_of(const PictureKey& key) const;  // その絵の大きさ。残していなければ 0
    unsigned version() const { return version_; }       // 残している絵が増える・減るたびに増える
    // frame の絵を残す意味があるか (いっぱいで、残してもすぐ捨てることになるなら false。詰める手間を掛けない)
    bool wants(long long frame) const;
    void keep(long long frame, const PictureKey& key, KeptPicture picture);
    void clear();

    PlayCacheStats stats() const;

private:
    struct Entry {
        std::shared_ptr<const KeptPicture> picture;
        std::size_t bytes = 0;
        std::uint64_t last_used = 0;
        int frames = 0;  // この絵を使うコマの数
    };
    using Pictures = std::unordered_map<PictureKey, Entry, PictureKeyHash>;
    // 捨てる順。大きいほど先に捨てる
    struct Rank {
        int group = 0;  // 2 = どのコマからも使われない、1 = 範囲の外、0 = 範囲の中
        std::uint64_t order = 0;
        auto operator<=>(const Rank&) const = default;
    };
    Rank rank_of(long long frame) const;
    void point(long long frame, const PictureKey* key);  // frame が使う絵を替える (null ならなし)
    void trim();

    Pictures pictures_;
    std::map<long long, PictureKey> at_;  // コマ → 最後に出した (残した) 絵
    FrameSpan span_;
    long long now_ = 0;
    std::size_t limit_ = 0, bytes_ = 0;
    std::size_t unused_ = 0;  // どのコマからも使われない絵の数
    std::uint64_t clock_ = 0;
    long long kept_ = 0, used_ = 0, dropped_ = 0;
    unsigned version_ = 0;
};

// 使ってよいメモリの量。設定の上限と、パソコンの空きの少ない方。
// used: 今使っている量、available・total: パソコンの空きと全部 (0 なら分からない = 設定の上限のまま)。
// 空きを使い切ると本体やほかのソフトが遅くなるので、全部の 8 分の 1 (1〜4 GB) は残す
std::size_t play_cache_limit(std::size_t setting, std::size_t used, std::uint64_t available, std::uint64_t total);

}  // namespace scene3d
