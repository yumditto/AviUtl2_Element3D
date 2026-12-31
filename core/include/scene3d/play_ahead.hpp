#pragma once
// 3Dシーン core: 再生範囲を先に描く段取り (M2-78。docs/m3-operation.md の「PR 5」)
//
// どのコマを描くか・全部入らないときに何秒分と聞くか・どこで止めるか、だけを決める。描く・残すのは呼ぶ側 (editor_play_ahead.cpp)。
// タイムラインの青い線 (描かずに出せるコマ) も、ここの FrameKeys から作る。
// 画面のスレッドだけが使う
#include <cstddef>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "scene3d/picture_key.hpp"
#include "scene3d/play_cache.hpp"
#include "scene3d/play_range.hpp"

namespace scene3d {

// 先に描く絵の大きさ。Half = 縦横半分 (メモリはおよそ 4 分の 1)
enum class PictureSize { Full, Half };
inline int half_of(int px) { return (px + 1) / 2; }
// full (画面の大きさの絵の鍵) と同じ場面を、size の大きさで描いた絵の鍵
PictureKey sized_key(const PictureKey& full, PictureSize size);

// コマごとの、今の値で描いたときの絵の鍵。
// 値の元 (source_key) が変わったら鍵は忘れるが、どのコマを見たかは残す (少しずつ確かめ直すため)
class FrameKeys {
public:
    void set_source(const PictureKey& source);
    void set(long long frame, const PictureKey& full);
    const PictureKey* find(long long frame) const;  // 確かめていなければ null
    std::optional<long long> unknown() const;       // 確かめ直すコマの 1 つ。無ければ nullopt
    const std::map<long long, PictureKey>& known() const { return known_; }
    unsigned version() const { return version_; }  // 中身が変わるたびに増える
    void clear();

private:
    PictureKey source_;
    std::map<long long, PictureKey> known_;
    std::set<long long> unknown_;
    unsigned version_ = 0;
};

// 描かずに出せるコマのつながり (青い線 1 本)
struct KeptRun {
    FrameSpan frames;
    PictureSize size = PictureSize::Full;
    bool operator==(const KeptRun&) const = default;
};
// first: 両方の大きさで残っているとき、出す方 (再生で出す絵と同じにする)
std::vector<KeptRun> kept_runs(const FrameKeys& keys, const PlayCache& cache, PictureSize first = PictureSize::Full);

// 0〜count-1 から、等間隔に most 個まで
std::vector<std::size_t> spread(std::size_t count, std::size_t most);

class AheadPlan {
public:
    struct Setup {
        std::vector<long long> frames;  // 描く順 (重なりなし)
        std::size_t raw_bytes = 0;      // 詰める前の 1 枚の大きさ (画面の大きさの絵)。詰めた絵は、これより大きくならないとみなす
        // 全部がメモリに入らないときに聞かず、入る所で止める (手を止めている間の先読み)
        bool quiet = false;
        // 前に使っていた大きさ。quiet ならこの大きさで描く。聞くときは、Half で全部そろっていればそれを使う
        PictureSize size = PictureSize::Full;
    };
    explicit AheadPlan(Setup setup);

    enum class Step {
        Key,   // frame の鍵を FrameKeys に入れる
        Draw,  // frame を size の大きさで描いて残し、drawn() を呼ぶ
        Wait,  // 残している途中の絵が終わるのを待つ
        Ask,   // 全部は入らない。question() を見せて、choose_half か choose_part を待つ
        Done,  // 終わり。result() を見る
    };
    struct Next {
        Step step = Step::Done;
        long long frame = 0;
        PictureSize size = PictureSize::Full;
    };
    // 次にすること。pending: 描いたが、まだ PlayCache に入っていない絵の数
    Next next(const FrameKeys& keys, const PlayCache& cache, int pending);
    void drawn(const FrameKeys& keys);  // 直前の next が返した Draw を描いた

    // どれもコマの数 (始めから数えて、メモリに入る所まで)
    struct Question {
        long long all = 0, full = 0, half = 0;
    };
    const Question& question() const { return question_; }
    void choose_half();  // 縦横を半分にして、全部 (入らなければ、入る所まで)
    void choose_part();  // 今の大きさで、入る所まで

    struct Progress {
        bool drawing = false;     // 描き始めた (false: 鍵や大きさを調べている)
        long long done = 0;       // そろったコマ
        long long total = 0;      // そろえるコマ
        long long pictures = 0;   // 描いた絵の数
        long long left = 0;       // 残りの絵の数 (同じ絵のコマは 1 枚)
    };
    Progress progress(int pending) const;

    struct Result {
        PictureSize size = PictureSize::Full;
        long long frames = 0;  // 始めから続けて残っているコマの数
        bool chosen = false;   // 「入る所まで」か「縦横を半分」を選んだ
    };
    Result result(const FrameKeys& keys, const PlayCache& cache) const;

private:
    enum class Stage { Keys, MeasureFull, MeasureHalf, Ask, Draw, Done };
    struct Fit {
        long long frames = 0;    // 始めから、上限に入るコマの数
        long long pictures = 0;  // そこまでに、これから描く絵の数
    };
    Fit fit(const FrameKeys& keys, const PlayCache& cache, PictureSize size, std::size_t picture_bytes) const;
    bool all_kept(const FrameKeys& keys, const PlayCache& cache, PictureSize size) const;
    std::size_t typical_bytes(const FrameKeys& keys, const PlayCache& cache, PictureSize size) const;
    void begin_measure(const FrameKeys& keys, const PlayCache& cache, PictureSize size);
    void begin_draw(PictureSize size, const Fit& fit);
    void decide(const FrameKeys& keys, const PlayCache& cache);
    bool lost(const PlayCache& cache, int pending);

    Setup setup_;
    Stage stage_ = Stage::Keys;
    PictureSize size_ = PictureSize::Full;
    std::size_t cursor_ = 0;
    std::vector<long long> samples_;  // 大きさを測るために先に描くコマ
    std::size_t sample_ = 0;
    std::unordered_set<PictureKey, PictureKeyHash> made_;  // この段で描いた絵
    std::deque<PictureKey> unsure_;                        // そのうち、残ったかをまだ見ていないもの (描いた順)
    long long pictures_ = 0;
    Fit half_fit_, full_fit_, expected_;
    Question question_;
    long long last_frame_ = 0;
    bool chosen_ = false;
};

// 残り時間の見積もり。場面によって重さが違うので、近い数秒の速さで見る
class AheadPace {
public:
    void reset() { marks_.clear(); }  // 休んだ後
    void add(double now, long long pictures);  // now: 秒、pictures: 描いた絵の数の合計
    std::optional<double> seconds_left(long long left) const;  // 速さがまだ分からなければ nullopt

private:
    std::deque<std::pair<double, long long>> marks_;
};
std::string about_time(double seconds);  // 「約 12 秒」「約 1 分 30 秒」。短く言い過ぎないように切り上げる

}  // namespace scene3d
