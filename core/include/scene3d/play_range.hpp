#pragma once
// 3Dシーン core: タイムラインの再生範囲と、エディタの再生の進み方 (M2-75。docs/m3-operation.md の「PR 3」)
//
// 再生はコマの番号で数える (時間の小数で回すと、つなぎ目に範囲の外のコマが混ざる)。
// 範囲は始めを含み、終わりは含まない。シーンデータには入れず、エディタが本体のオブジェクトごとに覚える
#include <optional>
#include <span>
#include <string>

#include "scene3d/scene.hpp"

namespace scene3d {

// 覚えておく範囲 (シーン時間の秒)。コマの番号で覚えないのは、本体のフレームレートが後から分かる・変わるため
struct PlayRange {
    double start = 0.0, end = 0.0;
    bool operator==(const PlayRange&) const = default;
};

// コマの並び [start, end)
struct FrameSpan {
    long long start = 0, end = 0;
    bool operator==(const FrameSpan&) const = default;
    long long count() const { return end - start; }
    bool empty() const { return end <= start; }
    bool contains(long long frame) const { return frame >= start && frame < end; }
};

// 再生の長さ (秒): 「設定」の長さ。0 なら最後のキーまで (キーも無ければ 0 = 再生できない)
double play_length(const Scene& scene);

// 長さの全部のコマ。長さがあれば 1 コマはある
FrameSpan whole_frames(double length, double fps);
// 今使う範囲: 覚えた範囲を、長さに収めたもの (一番短くて 1 コマ)。
// 範囲を決めていないか、長さが縮んで重なる所が無くなったら全体。range は書き換えないので、長さを戻せば範囲も戻る
FrameSpan play_frames(const std::optional<PlayRange>& range, const FrameSpan& whole, double fps);
// 覚える形に直す。全体と同じなら nullopt (範囲を決めていない)
std::optional<PlayRange> play_range_of(const FrameSpan& span, const FrameSpan& whole, double fps);

// 端を frame へ動かす。もう一方の端は動かさず、1 コマは残す (つまみのドラッグ)
FrameSpan drag_start(const FrameSpan& span, const FrameSpan& whole, long long frame);
FrameSpan drag_end(const FrameSpan& span, const FrameSpan& whole, long long frame);
// 長さを変えずに、始めを frame へ動かす (帯のドラッグ)。全体からはみ出さない
FrameSpan slide_span(const FrameSpan& span, const FrameSpan& whole, long long frame);
// 始め・終わりを今のコマにする (命令)。もう一方の端を越えたら、そちらを全体の端まで広げる。
// 今のコマが全体の外で、1 コマも残らなければ nullopt
std::optional<FrameSpan> start_at(const FrameSpan& span, const FrameSpan& whole, long long frame);
std::optional<FrameSpan> end_at(const FrameSpan& span, const FrameSpan& whole, long long frame);

// 選んだ物が出ているコマ (親の出す範囲の中だけ。2 つ以上なら、全部が入る範囲)。全体の中に 1 コマも無ければ nullopt
std::optional<FrameSpan> frames_of_objects(const Scene& scene, std::span<const std::string> ids, const FrameSpan& whole, double fps);
// index 番目のキーから次のキーまで (= そのキーのイージングが効く所)。最後のキーなら前のキーから。
// キーが 1 つだけか、全体の外なら nullopt
std::optional<FrameSpan> frames_of_key(const Track& track, int index, const FrameSpan& whole, double fps);

// エディタの再生。始めてからの経過時間だけから、出すコマが決まる (間に合わないコマは飛ばす)
struct Playback {
    FrameSpan span;       // 繰り返すコマ
    long long from = 0;   // 始めたコマ (span の中)
    double fps = 60.0;
    // 1 回で止まるとき: 最後に出すコマ。空なら繰り返す
    std::optional<long long> last;
    bool operator==(const Playback&) const = default;
};
struct PlayPosition {
    long long frame = 0;   // 出すコマ
    long long passed = 0;  // 始めてから進んだコマの数 (飛ばした数を数えるため。周をまたいでも増え続ける)
    bool ended = false;    // 1 回で止まる再生が、最後のコマまで出し終わった
};
PlayPosition play_position(const Playback& playback, double elapsed);

// 今のコマ now から再生を始める。範囲の外なら範囲の始めから。1 回で止まるときは、最後のコマからでも始めに戻る。
// to_last_key: 長さが最後のキーまでで、範囲を決めていない (1 回で止まるときは、最後のキーのコマまで出す)
Playback start_play(const FrameSpan& span, long long now, double fps, bool once, bool to_last_key);

}  // namespace scene3d
