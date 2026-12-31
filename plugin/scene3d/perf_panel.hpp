#pragma once
// 3Dシーン エディタ: 「エディタの設定」の「計測」 (M2-59。docs/performance.md)
#include <functional>

namespace scene3d::plugin {

// 終わった計測の結果をログに出す (窓のスレッドから毎フレーム。「計測」を出していなくても)
void poll_perf();
// 中身を描く (窓のスレッド)。redraw: 進み具合が変わったときに裏のスレッドから呼ぶ (窓を描き直させる)。
// このフレームで計測を始めたら true (エディタの再生を止める)
bool draw_perf_panel(const std::function<void()>& redraw);
bool perf_busy();  // 計測している途中
// 中止する (本体の再生・出力が始まったとき)
void cancel_perf();
// 中止して、裏のスレッドが終わるまで待つ (プラグインの終わり)
void shutdown_perf();

}  // namespace scene3d::plugin
