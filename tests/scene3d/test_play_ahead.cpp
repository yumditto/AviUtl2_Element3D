// 再生範囲を先に描く段取りと、描かずに出せるコマ (M2-78)
#include <doctest.h>

#include <cstdint>
#include <ostream>  // MSVC: shared_ptr を CHECK で調べるときに要る
#include <set>
#include <vector>

#include "scene3d/play_ahead.hpp"

using namespace scene3d;

namespace {

PictureKey key(std::uint64_t n) { return {n, n * 31 + 7}; }

KeptPicture picture(std::size_t bytes) {
    KeptPicture p;
    p.color.width = p.color.height = 1;
    p.color.bytes.resize(bytes);
    return p;
}
constexpr std::size_t kBytes = 1000;
const std::size_t kFull = picture(kBytes).memory(), kHalf = picture(kBytes / 4).memory();

std::vector<long long> frames(long long start, long long end) {
    std::vector<long long> out;
    for (long long f = start; f < end; ++f) out.push_back(f);
    return out;
}

// 画面のスレッドの代わり: 言われたとおりに描いて残す。残し終わるのは lag 枚ぶん遅れる
struct Machine {
    PlayCache cache;
    FrameKeys keys;
    std::uint64_t salt = 0;
    long long same_from = 1'000'000;  // このコマから後ろは動かない (同じ絵)
    std::size_t lag = 3;
    double grow = 0.0;                // 後のコマほど大きくなる割合 (1 コマあたり)
    std::vector<AheadPlan::Next> drawn;
    std::vector<AheadPlan::Next> waiting;
    std::size_t most = 0;

    PictureKey full_key(long long f) const { return key(static_cast<std::uint64_t>(std::min(f, same_from)) + salt); }
    void settle() {
        const AheadPlan::Next n = waiting.front();
        waiting.erase(waiting.begin());
        const auto bytes = static_cast<std::size_t>(static_cast<double>(n.size == PictureSize::Half ? kBytes / 4 : kBytes) * (1.0 + grow * static_cast<double>(n.frame)));
        cache.keep(n.frame, sized_key(full_key(n.frame), n.size), picture(bytes));
        most = std::max(most, cache.stats().bytes);
    }
    // Ask か Done まで進める
    AheadPlan::Step run(AheadPlan& plan) {
        for (int guard = 0; guard < 100000; ++guard) {
            const AheadPlan::Next n = plan.next(keys, cache, static_cast<int>(waiting.size()));
            switch (n.step) {
                case AheadPlan::Step::Key: keys.set(n.frame, full_key(n.frame)); break;
                case AheadPlan::Step::Draw:
                    if (waiting.size() > lag) {
                        settle();
                        break;
                    }
                    drawn.push_back(n);
                    waiting.push_back(n);
                    plan.drawn(keys);
                    break;
                case AheadPlan::Step::Wait: settle(); break;
                case AheadPlan::Step::Ask:
                case AheadPlan::Step::Done: return n.step;
            }
        }
        return AheadPlan::Step::Wait;
    }
    AheadPlan plan(std::vector<long long> list, bool quiet = false, PictureSize size = PictureSize::Full) {
        const FrameSpan span{list.front(), list.back() + 1};
        cache.set_position(span, span.start - 1);
        return AheadPlan({std::move(list), kFull, quiet, size});
    }
};

}  // namespace

TEST_CASE("先に描く: 全部入るなら聞かずに、残っていないコマだけを始めから描く") {
    Machine m;
    m.cache.set_limit(kFull * 100);
    AheadPlan first = m.plan(frames(10, 70));
    CHECK(m.run(first) == AheadPlan::Step::Done);
    REQUIRE(m.drawn.size() == 60);
    for (std::size_t i = 0; i < 60; ++i) CHECK(m.drawn[i].frame == 10 + static_cast<long long>(i));
    CHECK(first.result(m.keys, m.cache).frames == 60);
    CHECK_FALSE(first.result(m.keys, m.cache).chosen);
    CHECK(kept_runs(m.keys, m.cache) == std::vector<KeptRun>{{{10, 70}, PictureSize::Full}});
    // もう一度: 描くものが無い
    m.drawn.clear();
    AheadPlan again = m.plan(frames(10, 70));
    CHECK(m.run(again) == AheadPlan::Step::Done);
    CHECK(m.drawn.empty());
    CHECK(again.result(m.keys, m.cache).frames == 60);
    // 範囲を延ばしたら、延ばした分だけ
    AheadPlan more = m.plan(frames(5, 75));
    CHECK(m.run(more) == AheadPlan::Step::Done);
    CHECK(m.drawn.size() == 10);
    CHECK(more.result(m.keys, m.cache).frames == 70);
}

TEST_CASE("先に描く: 動かないコマが続いても、同じ絵は 1 枚だけ描く") {
    Machine m;
    m.cache.set_limit(kFull * 30);
    m.same_from = 20;
    AheadPlan plan = m.plan(frames(0, 600));
    CHECK(m.run(plan) == AheadPlan::Step::Done);
    CHECK(m.drawn.size() == 21);
    CHECK(plan.result(m.keys, m.cache).frames == 600);
    CHECK(plan.progress(0).done == 600);
    CHECK(plan.progress(0).total == 600);
    CHECK(plan.progress(0).left == 0);
}

TEST_CASE("先に描く: 入らないときは、測ってから何コマ分かを聞く") {
    Machine m;
    m.cache.set_limit(kFull * 40 + kFull / 2);
    AheadPlan plan = m.plan(frames(0, 100));
    REQUIRE(m.run(plan) == AheadPlan::Step::Ask);
    CHECK(m.drawn.size() == 8);  // 今の大きさで 5 枚、半分で 3 枚
    const AheadPlan::Question q = plan.question();
    CHECK(q.all == 100);
    CHECK(q.full >= 38);
    CHECK(q.full <= 40);
    CHECK(q.half == 100);
    CHECK_FALSE(plan.progress(0).drawing);

    SUBCASE("入る所まで") {
        plan.choose_part();
        CHECK(m.run(plan) == AheadPlan::Step::Done);
        const AheadPlan::Result r = plan.result(m.keys, m.cache);
        CHECK(r.size == PictureSize::Full);
        CHECK(r.chosen);
        CHECK(r.frames >= 39);
        CHECK(r.frames <= 40);
        CHECK(m.drawn.size() <= 8 + 45);  // いっぱいになったら、残りは描かない
        const std::vector<KeptRun> runs = kept_runs(m.keys, m.cache);
        REQUIRE_FALSE(runs.empty());
        CHECK(runs[0].frames == FrameSpan{0, r.frames});
    }
    SUBCASE("縦横を半分") {
        plan.choose_half();
        CHECK(m.run(plan) == AheadPlan::Step::Done);
        const AheadPlan::Result r = plan.result(m.keys, m.cache);
        CHECK(r.size == PictureSize::Half);
        CHECK(r.frames == 100);
        CHECK(m.drawn.size() == 5 + 100);  // 半分で測った 3 枚も使う
        // もう一度押したら、聞かずにそれを出す
        m.drawn.clear();
        AheadPlan again = m.plan(frames(0, 100), false, PictureSize::Half);
        CHECK(m.run(again) == AheadPlan::Step::Done);
        CHECK(m.drawn.empty());
        CHECK(again.result(m.keys, m.cache).size == PictureSize::Half);
        CHECK(again.result(m.keys, m.cache).frames == 100);
        // 範囲を短くして今の大きさで入るようになっても、そろっている半分の絵を出す。値が変われば、今の大きさで描く
        m.salt = 5000;
        m.keys.set_source(key(1));
        AheadPlan small = m.plan(frames(0, 30), false, PictureSize::Half);
        CHECK(m.run(small) == AheadPlan::Step::Done);
        CHECK(m.drawn.size() == 30);
        CHECK(small.result(m.keys, m.cache).size == PictureSize::Full);
    }
    CHECK(m.most <= m.cache.limit());
}

TEST_CASE("先に描く: 半分でも入らなければ、半分で入る所まで") {
    Machine m;
    m.cache.set_limit(kFull * 20);
    AheadPlan plan = m.plan(frames(0, 300));
    REQUIRE(m.run(plan) == AheadPlan::Step::Ask);
    const long long fits = static_cast<long long>(kFull * 20 / kHalf);
    CHECK(plan.question().half < 300);
    CHECK(plan.question().half >= fits * 9 / 10);
    CHECK(plan.question().half <= fits);
    plan.choose_half();
    CHECK(m.run(plan) == AheadPlan::Step::Done);
    const AheadPlan::Result r = plan.result(m.keys, m.cache);
    CHECK(r.size == PictureSize::Half);
    CHECK(r.frames >= plan.question().half);
    CHECK(r.frames <= fits);
    CHECK(plan.progress(0).total >= r.frames);
    CHECK(m.most <= m.cache.limit());
}

TEST_CASE("先に描く: 見込みより大きくて入りきらなくても、上限を超えず、描き続けない") {
    Machine m;
    m.grow = 0.02;  // 100 コマ目は 3 倍
    m.cache.set_limit(kFull * 60);
    AheadPlan plan = m.plan(frames(0, 100), true);
    CHECK(m.run(plan) == AheadPlan::Step::Done);
    const AheadPlan::Result r = plan.result(m.keys, m.cache);
    CHECK(r.frames > 20);
    CHECK(r.frames < 60);
    CHECK(static_cast<long long>(m.drawn.size()) <= r.frames + 15);
    CHECK(m.most <= m.cache.limit());
}

TEST_CASE("先に描く: 手を止めている間は聞かず、渡した順に、入る所まで") {
    Machine m;
    m.cache.set_limit(kFull * 30);
    std::vector<long long> order = frames(50, 100);
    for (const long long f : frames(0, 50)) order.push_back(f);
    m.cache.set_position({0, 100}, 49);
    AheadPlan plan({order, kFull, true, PictureSize::Full});
    CHECK(m.run(plan) == AheadPlan::Step::Done);
    CHECK(m.drawn.front().frame == 50);
    const std::vector<KeptRun> runs = kept_runs(m.keys, m.cache);
    REQUIRE(runs.size() == 1);
    CHECK(runs[0].frames.start == 50);
    CHECK(runs[0].frames.end >= 78);
    CHECK(m.drawn.size() <= 40);
}

TEST_CASE("先に描く: 上限が 0 でも終わる") {
    Machine m;
    m.cache.set_limit(0);
    AheadPlan plan = m.plan(frames(0, 50));
    REQUIRE(m.run(plan) == AheadPlan::Step::Ask);
    CHECK(plan.question().full == 0);
    CHECK(plan.question().half == 0);
    plan.choose_part();
    CHECK(m.run(plan) == AheadPlan::Step::Done);
    CHECK(plan.result(m.keys, m.cache).frames == 0);
}

TEST_CASE("青い線: 値を変えると消え、元に戻すと、描かずに戻る") {
    Machine m;
    m.cache.set_limit(kFull * 100);
    m.keys.set_source(key(1));
    AheadPlan plan = m.plan(frames(0, 40));
    REQUIRE(m.run(plan) == AheadPlan::Step::Done);
    REQUIRE(kept_runs(m.keys, m.cache).size() == 1);
    // 値を変えた: 確かめ直すまで、どこも出せるとは言わない
    m.keys.set_source(key(2));
    CHECK(kept_runs(m.keys, m.cache).empty());
    REQUIRE(m.keys.unknown() == 0);
    // 10〜19 だけが変わる値
    const auto recheck = [&](bool changed) {
        while (const std::optional<long long> f = m.keys.unknown()) m.keys.set(*f, changed && *f >= 10 && *f < 20 ? key(static_cast<std::uint64_t>(*f) + 900) : m.full_key(*f));
    };
    recheck(true);
    const std::vector<KeptRun> two{{{0, 10}, PictureSize::Full}, {{20, 40}, PictureSize::Full}};
    CHECK(kept_runs(m.keys, m.cache) == two);
    m.keys.set_source(key(1));
    recheck(false);
    CHECK(kept_runs(m.keys, m.cache) == std::vector<KeptRun>{{{0, 40}, PictureSize::Full}});
    // 半分の大きさのコマは、別のつながりになる
    m.keys.set(40, key(5001));
    m.cache.keep(40, sized_key(key(5001), PictureSize::Half), picture(10));
    CHECK(kept_runs(m.keys, m.cache).back() == KeptRun{{40, 41}, PictureSize::Half});
    // 両方の大きさで残っているコマは、再生で先に出す方
    m.cache.keep(39, sized_key(m.full_key(39), PictureSize::Half), picture(10));
    CHECK(kept_runs(m.keys, m.cache).size() == 2);
    CHECK(kept_runs(m.keys, m.cache, PictureSize::Half).back() == KeptRun{{39, 41}, PictureSize::Half});
    const unsigned before = m.cache.version();
    m.cache.clear();
    CHECK(m.cache.version() != before);
    CHECK(kept_runs(m.keys, m.cache).empty());
}

TEST_CASE("先に描く: 測るコマは等間隔に選ぶ") {
    CHECK(spread(100, 5) == std::vector<std::size_t>{10, 30, 50, 70, 90});
    CHECK(spread(3, 5) == std::vector<std::size_t>{0, 1, 2});
    CHECK(spread(0, 5).empty());
}

TEST_CASE("先に描く: 残り時間は、近い数秒の速さで見積もる") {
    AheadPace pace;
    CHECK_FALSE(pace.seconds_left(10).has_value());
    for (int i = 0; i <= 5; ++i) pace.add(i * 0.1, i);
    CHECK_FALSE(pace.seconds_left(10).has_value());  // まだ 0.5 秒
    for (int i = 6; i <= 100; ++i) pace.add(i * 0.1, i);
    REQUIRE(pace.seconds_left(50).has_value());
    CHECK(*pace.seconds_left(50) == doctest::Approx(5.0));
    // 途中から 4 倍重くなったら、数秒でそれに合う
    for (int i = 1; i <= 20; ++i) pace.add(10.0 + i * 0.4, 100 + i);
    CHECK(*pace.seconds_left(10) == doctest::Approx(4.0));
    CHECK(*pace.seconds_left(0) == doctest::Approx(0.0));
    CHECK(about_time(0.2) == "約 1 秒");
    CHECK(about_time(9.1) == "約 10 秒");
    CHECK(about_time(11.0) == "約 15 秒");
    CHECK(about_time(55.0) == "約 55 秒");
    CHECK(about_time(56.0) == "約 1 分");
    CHECK(about_time(61.0) == "約 1 分 10 秒");
    CHECK(about_time(600.0) == "約 10 分");
    CHECK(about_time(601.0) == "約 11 分");
}
