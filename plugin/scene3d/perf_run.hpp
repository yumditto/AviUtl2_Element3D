#pragma once
// 3Dシーン プラグイン: 重さの計測 (M2-59。docs/performance.md)
//
// 代表の 5 つの場面 (core の perf_scenes) を、計測だけに使う D3D11 のデバイスで順に描き、GPU 時間・1 フレームの合計時間・
// GPU メモリを測る。本体・エディタの描画とは別のデバイスなので、作り置きや設定に影響しない・されない。
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "scene3d/perf_report.hpp"
#include "scene3d/perf_scenes.hpp"

namespace scene3d::plugin {

struct PerfOptions {
    bool warp = false;  // GPU でなく WARP (CPU) で描く (CI での動作の確認)
    int width = kPerfWidth;
    int height = kPerfHeight;
    // 慣らし: 初めは作り置き・シェーダ・GPU の動作の速さが落ち着いていないので、この回数か時間の長い方まで描いて捨てる
    int warm_frames = 10;
    double warm_seconds = 0.5;
    int frames = kPerfFrames;   // 測る回数
    int min_frames = 5;         // 遅い PC でも最低この回数は測る
    double max_seconds = 10.0;  // 1 つの場面 (慣らしも合わせて) がこの時間を超えたら、min_frames まで測って次へ進む
};

struct PerfProgress {
    int scene = 0;    // 0〜kPerfSceneCount - 1
    int percent = 0;  // 全体の進み具合
};

struct PerfResult {
    PerfMachine machine;
    std::vector<PerfSceneResult> scenes;
    bool cancelled = false;
    std::wstring error;  // 計測できなかった理由 (空なら計測できた)
};

// 測り終わるまで戻らない。1 回描くごとに step を呼び、false を返されたら中止する
PerfResult run_perf(const PerfOptions& options, const std::function<bool(const PerfProgress&)>& step);

// run_perf を裏のスレッドで行う (エディタ用。画面を止めない)
class PerfJob {
public:
    ~PerfJob() { stop(); }
    // 始める (前の結果は消す)。changed: 進み具合が変わった・終わったとき、裏のスレッドから呼ぶ (間引いてある)
    void start(const PerfOptions& options, std::function<void()> changed);
    void cancel() { cancel_ = true; }  // 今の 1 回を描き終えたら止まる
    void stop();                       // 中止して、終わるまで待つ
    bool running() const { return running_; }
    bool cancelling() const { return cancel_; }
    PerfProgress progress() const;
    std::shared_ptr<const PerfResult> result() const;  // 無ければ null

private:
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> cancel_{false};
    mutable std::mutex mutex_;
    PerfProgress progress_;
    std::shared_ptr<const PerfResult> result_;
};

}  // namespace scene3d::plugin
