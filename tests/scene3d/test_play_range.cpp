// 再生範囲と、エディタの再生の進み方 (M2-75)
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <string>
#include <vector>

#include "scene3d/play_range.hpp"

using namespace scene3d;

namespace {

constexpr double kNan = std::numeric_limits<double>::quiet_NaN();

Object box(const char* id, float in, float out, const char* parent = "") {
    Object o;
    o.id = id;
    o.parent = parent;
    o.time_in = in;
    o.time_out = out;
    return o;
}

// 画面を描く時刻 times (秒) に出したコマ。続けて同じコマなら 1 つにまとめる (画面の方が速いときは、同じコマを何回か描く)
std::vector<long long> shown(const Playback& p, const std::vector<double>& times) {
    std::vector<long long> out;
    long long passed = -1;
    for (const double t : times) {
        const PlayPosition at = play_position(p, t);
        if (at.passed != passed) out.push_back(at.frame);
        passed = at.passed;
    }
    return out;
}

}  // namespace

TEST_CASE("再生範囲: 60 fps の 1 秒を 10 周して、重なるコマも抜けるコマも無い") {
    const FrameSpan whole = whole_frames(5.0, 60.0), span = play_frames(PlayRange{0.5, 1.5}, whole, 60.0);
    REQUIRE(span == FrameSpan{30, 90});
    // 画面の速さと、描く時刻の揺れ (秒。半コマより小さい)
    for (const double hz : {60.0, 120.0, 144.0, 240.0}) {
        for (const double jitter : {0.0, 0.004, 0.0079}) {
            for (const long long from : {30LL, 47LL, 89LL}) {
                CAPTURE(hz);
                CAPTURE(jitter);
                CAPTURE(from);
                const Playback p = start_play(span, from, 60.0, false, false);
                std::vector<double> times;
                for (int i = 0; i < static_cast<int>(hz * 10.0); ++i) times.push_back(i / hz + jitter * std::sin(i * 12.9898));
                std::sort(times.begin(), times.end());
                const std::vector<long long> frames = shown(p, times);
                CHECK(frames.size() >= 599);
                bool steps = frames.front() == from;
                for (std::size_t i = 1; i < frames.size(); ++i) steps = steps && frames[i] == (frames[i - 1] == 89 ? 30 : frames[i - 1] + 1);
                CHECK(steps);
            }
        }
    }
}

TEST_CASE("再生範囲: 間に合わないコマは飛ばし、範囲の外のコマは出さない") {
    const Playback p = start_play({30, 90}, 30, 60.0, false, false);
    long long lowest = 1000, highest = -1000;
    for (int i = 0; i < 5000; ++i) {
        const PlayPosition at = play_position(p, i * 0.0417);
        lowest = std::min(lowest, at.frame);
        highest = std::max(highest, at.frame);
        CHECK_FALSE(at.ended);
    }
    CHECK(lowest == 30);
    CHECK(highest == 89);
    // 時間だけで決まる: 何周目かに関係なく、同じ場所は同じコマ
    CHECK(play_position(p, 0.25).frame == 45);
    CHECK(play_position(p, 7.25).frame == 45);
    CHECK(play_position(p, 7.25).passed == 435);
    // 1 コマの範囲・時計が戻った・壊れた時間
    CHECK(play_position(start_play({12, 13}, 12, 60.0, false, false), 3.3).frame == 12);
    CHECK(play_position(p, -1.0).frame == 30);
    CHECK(play_position(p, kNan).frame == 30);
}

TEST_CASE("再生範囲: 決めていないときは、長さの全部を今までと同じ周期で回す") {
    const FrameSpan whole = whole_frames(2.0, 30.0);
    CHECK(whole == FrameSpan{0, 60});
    const Playback p = start_play(play_frames({}, whole, 30.0), 15, 30.0, false, false);
    CHECK(p.from == 15);
    CHECK(play_position(p, 1.0).frame == 45);
    CHECK(play_position(p, 1.5).frame == 0);
    CHECK(play_position(p, 2.0).frame == 15);
    // 終わりにいるときは、先頭から
    CHECK(start_play(whole, 60, 30.0, false, false).from == 0);
}

TEST_CASE("再生範囲: 範囲の外から再生すると、範囲の始めに移る") {
    const FrameSpan span{30, 90};
    CHECK(start_play(span, 0, 60.0, false, false).from == 30);
    CHECK(start_play(span, 29, 60.0, false, false).from == 30);
    CHECK(start_play(span, 30, 60.0, false, false).from == 30);
    CHECK(start_play(span, 89, 60.0, false, false).from == 89);
    CHECK(start_play(span, 90, 60.0, false, false).from == 30);  // 終わりは含まない
}

TEST_CASE("再生範囲: 1 回で止まるときは、最後のコマも 1 コマ分出してから止まる") {
    Playback p = start_play({30, 90}, 45, 60.0, true, false);
    CHECK(p.from == 45);
    PlayPosition at = play_position(p, 44.0 / 60.0);
    CHECK(at.frame == 89);
    CHECK_FALSE(at.ended);
    at = play_position(p, 45.0 / 60.0);
    CHECK(at.frame == 89);
    CHECK(at.ended);
    at = play_position(p, 100.0);
    CHECK(at.frame == 89);
    CHECK(at.ended);
    // 止まった所からもう一度再生すると、始めから
    CHECK(start_play({30, 90}, 89, 60.0, true, false).from == 30);
    // 長さが最後のキーまでのときは、最後のキーのコマまで出す
    p = start_play({0, 60}, 0, 60.0, true, true);
    CHECK(play_position(p, 1.0).frame == 60);
    CHECK_FALSE(play_position(p, 1.0).ended);
    CHECK(play_position(p, 61.0 / 60.0).ended);
    CHECK(start_play({0, 60}, 60, 60.0, true, true).from == 0);
}

TEST_CASE("再生範囲: シーンが短くなったら収まる所まで縮め、長さが戻れば戻る") {
    const std::optional<PlayRange> range = PlayRange{1.0, 4.0};
    CHECK(play_frames(range, whole_frames(5.0, 60.0), 60.0) == FrameSpan{60, 240});
    CHECK(play_frames(range, whole_frames(2.0, 60.0), 60.0) == FrameSpan{60, 120});
    CHECK(play_frames(range, whole_frames(5.0, 60.0), 60.0) == FrameSpan{60, 240});
    // 重なる所が無ければ全体
    CHECK(play_frames(range, whole_frames(1.0, 60.0), 60.0) == FrameSpan{0, 60});
    CHECK(play_frames(range, whole_frames(0.0, 60.0), 60.0).empty());
    // フレームレートが変わっても、同じ時間
    CHECK(play_frames(range, whole_frames(5.0, 24.0), 24.0) == FrameSpan{24, 96});
    // とても短い範囲でも 1 コマ
    CHECK(play_frames(PlayRange{1.0, 1.001}, whole_frames(5.0, 60.0), 60.0) == FrameSpan{60, 61});
    CHECK(whole_frames(0.001, 60.0) == FrameSpan{0, 1});
    CHECK(whole_frames(kNan, 60.0).empty());
}

TEST_CASE("再生範囲: 覚える形に直して読むと、同じコマになる") {
    for (const double fps : {23.976, 24.0, 29.97, 30.0, 59.94, 60.0, 144.0}) {
        const FrameSpan whole = whole_frames(600.0, fps);
        CAPTURE(fps);
        for (const FrameSpan span : {FrameSpan{0, 1}, FrameSpan{1, 2}, FrameSpan{17, 1001}, FrameSpan{whole.end - 1, whole.end}}) {
            CHECK(play_frames(play_range_of(span, whole, fps), whole, fps) == span);
        }
        CHECK_FALSE(play_range_of(whole, whole, fps).has_value());
    }
}

TEST_CASE("再生範囲: つまみと帯のドラッグ") {
    const FrameSpan whole{0, 300}, span{60, 120};
    CHECK(drag_start(span, whole, 80) == FrameSpan{80, 120});
    CHECK(drag_start(span, whole, 500) == FrameSpan{119, 120});  // 一番短くて 1 コマ
    CHECK(drag_start(span, whole, -5) == FrameSpan{0, 120});
    CHECK(drag_end(span, whole, 90) == FrameSpan{60, 90});
    CHECK(drag_end(span, whole, 10) == FrameSpan{60, 61});
    CHECK(drag_end(span, whole, 999) == FrameSpan{60, 300});
    CHECK(slide_span(span, whole, 100) == FrameSpan{100, 160});
    CHECK(slide_span(span, whole, -40) == FrameSpan{0, 60});
    CHECK(slide_span(span, whole, 290) == FrameSpan{240, 300});
    CHECK(slide_span(whole, whole, 40) == whole);
}

TEST_CASE("再生範囲: 始め・終わりを今の時間に") {
    const FrameSpan whole{0, 300}, span{60, 120};
    CHECK(start_at(span, whole, 90) == FrameSpan{90, 120});
    CHECK(start_at(span, whole, 0) == FrameSpan{0, 120});
    CHECK(start_at(span, whole, 120) == FrameSpan{120, 300});  // 終わりを越えたら、終わりは全体の端へ
    CHECK_FALSE(start_at(span, whole, 300).has_value());
    CHECK(end_at(span, whole, 90) == FrameSpan{60, 90});
    CHECK(end_at(span, whole, 200) == FrameSpan{60, 200});
    CHECK(end_at(span, whole, 60) == FrameSpan{0, 60});  // 始めより前なら、始めは 0 へ
    CHECK(end_at(span, whole, 400) == FrameSpan{60, 300});
    CHECK_FALSE(end_at(span, whole, 0).has_value());
    // 1 秒と 2 秒で押すと、ちょうど 60 コマ
    CHECK(end_at(*start_at(whole, whole, 60), whole, 120)->count() == 60);
}

TEST_CASE("再生範囲: 選んだ物の出す範囲に合わせる") {
    Scene s;
    s.objects = {box("a", 1.0f, 2.0f), box("b", 1.5f, 3.1f), box("open", 4.0f, -1.0f), box("late", 9.0f, 12.0f),
                 box("group", 1.0f, 2.5f), box("child", 0.0f, -1.0f, "group"), box("out", 3.0f, 4.0f, "group")};
    const FrameSpan whole = whole_frames(5.0, 60.0);
    const auto of = [&](std::initializer_list<std::string> ids) { return frames_of_objects(s, std::vector<std::string>(ids), whole, 60.0); };
    CHECK(of({"a"}) == FrameSpan{60, 120});
    CHECK(of({"b"}) == FrameSpan{90, 186});  // float の 3.1 秒でも、端のコマがずれない
    CHECK(of({"a", "b"}) == FrameSpan{60, 186});
    CHECK(of({"open"}) == FrameSpan{240, 300});  // 終わりなし = 長さの終わりまで
    CHECK(of({"child"}) == FrameSpan{60, 150});  // 親の範囲の外では出ない
    CHECK_FALSE(of({"out"}).has_value());
    CHECK_FALSE(of({"late"}).has_value());
    CHECK(of({"late", "a"}) == FrameSpan{60, 120});
    CHECK_FALSE(of({}).has_value());
    CHECK_FALSE(of({"none"}).has_value());
    // 端のコマは、実際に出るコマと同じ (フレームに合っていない範囲も)
    for (const float in : {0.0f, 0.1f, 0.333f, 1.0f / 3.0f, 2.01f}) {
        for (const double fps : {24.0, 29.97, 60.0}) {
            s.objects = {box("a", in, in + 0.77f)};
            const std::optional<FrameSpan> span = frames_of_objects(s, std::vector<std::string>{"a"}, whole_frames(5.0, fps), fps);
            REQUIRE(span.has_value());
            CAPTURE(in);
            CAPTURE(fps);
            for (long long f = 0; f < whole_frames(5.0, fps).end; ++f) {
                CHECK(span->contains(f) == object_in_range(s.objects[0], static_cast<double>(f) / fps));
            }
        }
    }
    // 親が輪になった壊れたシーンでも止まらない
    s.objects = {box("a", 1.0f, 2.0f, "b"), box("b", 0.0f, -1.0f, "a")};
    CHECK(of({"a"}) == FrameSpan{60, 120});
}

TEST_CASE("再生範囲: 選んだキーに合わせる") {
    const FrameSpan whole = whole_frames(5.0, 60.0);
    Track t;
    t.keys = {Key(0.5, {0.0f}), Key(1.0, {1.0f}), Key(2.5, {0.0f}), Key(6.0, {0.0f}), Key(8.0, {0.0f})};
    CHECK(frames_of_key(t, 0, whole, 60.0) == FrameSpan{30, 60});
    CHECK(frames_of_key(t, 1, whole, 60.0) == FrameSpan{60, 150});
    CHECK(frames_of_key(t, 2, whole, 60.0) == FrameSpan{150, 300});  // 長さの終わりまで
    CHECK_FALSE(frames_of_key(t, 3, whole, 60.0).has_value());
    CHECK_FALSE(frames_of_key(t, 5, whole, 60.0).has_value());
    CHECK_FALSE(frames_of_key(t, -1, whole, 60.0).has_value());
    t.keys.resize(3);
    CHECK(frames_of_key(t, 2, whole, 60.0) == FrameSpan{60, 150});  // 最後のキーは、前のキーから
    t.keys.resize(1);
    CHECK_FALSE(frames_of_key(t, 0, whole, 60.0).has_value());
}

TEST_CASE("再生の長さ: 「設定」の長さ。0 なら最後のキーまで") {
    Scene s;
    s.settings.duration = 5.0;
    s.animation.resize(2);
    s.animation[0].keys = {Key(0.0, {0.0f}), Key(7.0, {0.0f})};
    s.animation[1].keys = {Key(3.0, {0.0f})};
    CHECK(play_length(s) == 5.0);
    s.settings.duration = 0.0;
    CHECK(play_length(s) == 7.0);
    s.animation.clear();
    CHECK(play_length(s) == 0.0);
}
