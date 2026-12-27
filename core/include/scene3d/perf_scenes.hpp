#pragma once
// 3Dシーン core: 重さの計測に使う、代表の場面 (M2-59。docs/performance.md)
//
// 場面はシーンデータの JSON (core/src/scene3d/perf_scenes/*.json) で、ビルドのときに中へ入れる。モデル・画像のファイルは使わず、
// 図形と内蔵の画像だけで作ってある。どの PC でも同じ仕事になるよう、時間・大きさ・品質もここで決める。
// 場面を変えると前の計測と比べられなくなるので、変えない (足すときは最後に足す)。
#include <string_view>

#include "scene3d/scene.hpp"
#include "scene3d/text_look.hpp"

namespace scene3d {

enum class PerfScene { Text, Models, Crystal, Fog, Scatter };  // 文字だけ・モデルと影・クリスタルと映り込み・霧と煙・散布 1 万個
inline constexpr int kPerfSceneCount = 5;

inline constexpr int kPerfWidth = 1920;   // 描く大きさ
inline constexpr int kPerfHeight = 1080;
inline constexpr double kPerfFps = 30.0;  // 1 回描くごとに進めるシーン時間 = 1/30 秒
inline constexpr int kPerfFrames = 60;    // 場面の長さ (2 秒) の分。物とカメラが動き続けるので、毎回描き直しになる

const char* perf_scene_label(PerfScene scene);
std::string_view perf_scene_json(PerfScene scene);

// JSON を読んだシーン (キーを持つ)。品質は render.final
Scene load_perf_scene(PerfScene scene);
// 「文字だけ」の文字。文字の見た目はダイアログの値で、シーンデータに入らないため
TextLook perf_text_look();
// frame 回目に描くシーン。本体のメディアオブジェクトが出力で描くときと同じ道 (キーの計算・文字・散布の全部の写し) で作る
Scene perf_scene_frame(PerfScene scene, const Scene& base, int frame);

}  // namespace scene3d
