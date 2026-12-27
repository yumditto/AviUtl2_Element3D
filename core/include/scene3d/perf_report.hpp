#pragma once
// 3Dシーン core: 重さの計測の集計と、結果の表 (M2-59。docs/performance.md)
#include <span>
#include <string>
#include <vector>

namespace scene3d {

// 1 つの場面で何回も測った値のまとめ。1 回も測れていなければ count = 0
struct PerfStat {
    int count = 0;
    double median = 0.0;
    double max = 0.0;
};
// 負の値 (測れなかった回) は除く。数が偶数なら真ん中の 2 つの平均
PerfStat perf_stat(std::vector<double> values);

struct PerfSceneResult {
    std::string label;
    PerfStat gpu_ms;     // GPU が描いていた時間
    PerfStat total_ms;   // 1 フレームの合計 (キーの計算・形・描く準備・描画・GPU を待つ)
    PerfStat memory_mb;  // 使っている GPU メモリ (場面を描く前から増えた分)
    double first_ms = -1.0;     // 初めの 1 回の合計 (形を作る・GPU へ送る・シェーダを作るを含む)。負なら描けていない
    std::size_t triangles = 0;  // 描いた三角形の数
    int frames = 0;             // 測った回数
    std::string note;           // 描けなかった物・測れなかった値とその理由 (無ければ空)
};

// 測った PC と条件
struct PerfMachine {
    std::string gpu;      // GPU の名前
    std::string driver;   // ドライバの版
    std::string version;  // プラグインの版
    std::string date;     // 測った日時
    int width = 0;
    int height = 0;
};

// Markdown の表。docs/performance.md にそのまま貼れる形
std::string perf_table(const PerfMachine& machine, std::span<const PerfSceneResult> scenes);
// 描けたのに GPU メモリの量を取れなかった場面があるか (WARP などでは取れない)
bool perf_memory_missing(std::span<const PerfSceneResult> scenes);
// 表の数値 (10 以上は小数 1 桁、小さい値は 2 桁)。count == 0 なら "—"
std::string perf_ms_text(const PerfStat& stat, double value);
std::string perf_mb_text(const PerfStat& stat, double value);

}  // namespace scene3d
