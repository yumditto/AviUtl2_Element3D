// 先読み: 描いた絵を残す・出す・捨てる (M2-76)
#include <doctest.h>

#include <cstdint>
#include <ostream>  // MSVC: shared_ptr を CHECK で調べるときに要る
#include <set>
#include <vector>

#include "scene3d/play_cache.hpp"

using namespace scene3d;

namespace {

PictureKey key(std::uint64_t n) { return {n, n * 31 + 7}; }

// 大きさが決まった絵 (中身は見ない)
KeptPicture picture(std::size_t bytes = 1000) {
    KeptPicture p;
    p.color.width = p.color.height = 1;
    p.color.bytes.resize(bytes);
    return p;
}
const std::size_t kOne = picture().memory();  // 1 枚分

// frame を 1 コマ再生する。残した絵が無ければ描いて残す。描いたら true
bool play(PlayCache& c, const FrameSpan& span, long long frame, const PictureKey& k) {
    c.set_position(span, frame);
    if (c.find(frame, k)) return false;
    if (c.wants(frame)) c.keep(frame, k, picture());
    return true;
}
// 範囲を 1 周して、描いたコマの数
int lap(PlayCache& c, const FrameSpan& span, std::uint64_t salt = 0) {
    int drawn = 0;
    for (long long f = span.start; f < span.end; ++f) drawn += play(c, span, f, key(static_cast<std::uint64_t>(f) + salt)) ? 1 : 0;
    return drawn;
}

}  // namespace

TEST_CASE("先読み: 2 周目は描かずに、残した絵を出す") {
    PlayCache c;
    c.set_limit(kOne * 100);
    const FrameSpan span{30, 90};
    CHECK(lap(c, span) == 60);
    CHECK(lap(c, span) == 0);
    const PlayCacheStats s = c.stats();
    CHECK(s.kept == 60);
    CHECK(s.used == 60);
    CHECK(s.dropped == 0);
    CHECK(s.pictures == 60);
    CHECK(s.bytes == kOne * 60);
    // 鍵が違えば出さない (値を変えた 10 コマだけを描き直す)
    int drawn = 0;
    for (long long f = 30; f < 90; ++f) drawn += play(c, span, f, key(static_cast<std::uint64_t>(f) + (f < 40 ? 1000 : 0))) ? 1 : 0;
    CHECK(drawn == 10);
}

TEST_CASE("先読み: 鍵が同じコマは、1 枚の絵を共有する") {
    PlayCache c;
    c.set_limit(kOne * 3);
    const FrameSpan span{0, 300};
    for (long long f = 0; f < 300; ++f) CHECK(play(c, span, f, key(1)) == (f == 0));
    CHECK(c.stats().pictures == 1);
    CHECK(c.stats().bytes == kOne);
}

TEST_CASE("先読み: 上限を超えず、範囲が入りきらないときも、入る分は毎周使える") {
    PlayCache c;
    c.set_limit(kOne * 40 + kOne / 2);
    const FrameSpan span{0, 60};
    CHECK(lap(c, span) == 60);
    CHECK(c.stats().bytes <= c.limit());
    // 遠い順に捨てると、ここで 60 (1 枚も当たらない) になる
    CHECK(lap(c, span) == 20);
    CHECK(lap(c, span) == 20);
    CHECK(c.stats().pictures == 40);
    CHECK(c.stats().bytes <= c.limit());
    CHECK_FALSE(c.wants(59));  // いっぱい: 残してもすぐ捨てるので、詰める手間も掛けない
    // 上限を下げたら、その場で捨てる
    c.set_limit(kOne * 10);
    CHECK(c.stats().pictures == 10);
    CHECK(c.stats().dropped >= 30);
    c.set_limit(0);
    CHECK(c.stats().bytes == 0);
    CHECK_FALSE(c.wants(0));
}

TEST_CASE("先読み: 捨てる順は、使われない絵・範囲の外・次に出すまでが長いコマ") {
    PlayCache c;
    c.set_limit(kOne * 10);
    const FrameSpan all{0, 10};
    REQUIRE(lap(c, all) == 10);
    // コマ 4・5 の値を変えた: 前の絵はどのコマからも使われないので、先に捨てる
    const FrameSpan span{3, 8};
    c.set_position(span, 4);
    CHECK_FALSE(c.find(4, key(104)));
    c.set_position(span, 5);
    CHECK_FALSE(c.find(5, key(105)));
    CHECK(c.wants(5));
    c.keep(4, key(104), picture());
    CHECK_FALSE(c.has(key(4)));
    CHECK(c.has(key(5)));
    c.keep(5, key(105), picture());
    CHECK_FALSE(c.has(key(5)));
    CHECK(c.stats().pictures == 10);
    // 次は範囲の外 (3〜7 のほか) を、遠い方から
    c.set_limit(kOne * 7);
    CHECK_FALSE(c.has(key(0)));
    CHECK_FALSE(c.has(key(1)));
    CHECK(c.has(key(2)));
    CHECK(c.has(key(8)));
    CHECK_FALSE(c.has(key(9)));
    c.set_limit(kOne * 5);
    CHECK_FALSE(c.has(key(2)));
    CHECK_FALSE(c.has(key(8)));
    // 範囲の中: 今が 5 なら、次に出すのは 6・7・3・4・5 の順。後ろから捨てる
    c.set_limit(kOne * 3);
    CHECK(c.has(key(6)));
    CHECK(c.has(key(7)));
    CHECK(c.has(key(3)));
    CHECK_FALSE(c.has(key(104)));
    CHECK_FALSE(c.has(key(105)));
}

TEST_CASE("先読み: 使われない絵も、あふれるまでは残り、元に戻せばまた使える") {
    PlayCache c;
    c.set_limit(kOne * 12);
    const FrameSpan span{0, 5};
    REQUIRE(lap(c, span) == 5);
    REQUIRE(lap(c, span, 100) == 5);  // 値を変えた
    CHECK(lap(c, span) == 0);         // 元に戻した
    CHECK(lap(c, span, 100) == 0);
    REQUIRE(lap(c, span, 200) == 5);  // 15 枚目まで。古い方 (100 より前に使った、元の絵) から捨てる
    CHECK(c.stats().pictures == 12);
    CHECK(lap(c, span, 100) == 0);
}

TEST_CASE("先読み: 全部捨てた後も、数え直して使える") {
    PlayCache c;
    c.set_limit(kOne * 20);
    const FrameSpan span{0, 10};
    REQUIRE(lap(c, span) == 10);
    c.clear();
    CHECK(c.stats().bytes == 0);
    CHECK(c.stats().pictures == 0);
    CHECK(c.stats().dropped == 10);
    CHECK(c.wants(3));
    CHECK(lap(c, span) == 10);
    CHECK(lap(c, span) == 0);
    // 1 枚が上限より大きくても、上限は超えない
    c.keep(11, key(11), picture(kOne * 50));
    CHECK(c.stats().bytes <= c.limit());
}

TEST_CASE("先読み: 使ってよいメモリは、設定の上限と、パソコンの空きの少ない方") {
    constexpr std::uint64_t kG = 1024ull * 1024 * 1024;
    CHECK(play_cache_limit(kG, 0, 20 * kG, 32 * kG) == kG);
    CHECK(play_cache_limit(8 * kG, 0, 6 * kG, 32 * kG) == 2 * kG);      // 4 GB は残す
    CHECK(play_cache_limit(8 * kG, 2 * kG, 4 * kG, 32 * kG) == 2 * kG);  // 自分が使っている分は空きに数える
    CHECK(play_cache_limit(kG, 0, kG, 8 * kG) == 0);                     // 1 GB は残す
    CHECK(play_cache_limit(kG, 0, 0, 0) == kG);                          // 分からないときは設定のまま
    CHECK(play_cache_limit(kG, kG, kG / 2, 16 * kG) == 0);
}
