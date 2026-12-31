#pragma once
// 3Dシーン core: キーフレームの編集 (エディタのタイムライン・キーのボタンから使う)
//
// エディタは「その瞬間のシーン」(evaluate の結果) を画面に出して編集させ、変わった値を apply_edit で
// 元のシーンへ戻す。アニメしているプロパティはその時間のキーに、していないものは元の値に入る。
// 時間はシーン時間 (秒)。「同じ時間」とみなす幅 tolerance はエディタが半フレームを渡す。
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "scene3d/animation.hpp"
#include "scene3d/scene.hpp"

namespace scene3d {

// target のトラック。無ければ null
Track* find_track(Scene& scene, std::string_view target);
const Track* find_track(const Scene& scene, std::string_view target);

// time から tolerance 以内のキーの番号 (いちばん近いもの)。無ければ -1
int find_key(const Track& track, double time, double tolerance);

// プロパティの今の値 (成分の数だけ)。無いプロパティなら空
std::vector<float> read_property(const Scene& scene, std::string_view target);

// target の time にキーを置く。tolerance 以内にキーがあれば値だけ置き換える (イージングは残す)。
// トラックが無ければ作る。値の数がプロパティと合わなければ何もしない。返り値: キーの番号 (-1 = 失敗)
int set_key(Scene& scene, std::string_view target, double time, std::span<const float> value, double tolerance);

// キーを消す。最後のキーだったら、その値をプロパティの値にしてトラックごと消す (アニメをやめる)
bool remove_key(Scene& scene, std::string_view target, int index);

// キーの時間を変える (0 秒より前には動かさない)。動かした先の tolerance 以内にある別のキーは消す。
// 返り値: 動かした後のキーの番号 (-1 = 失敗)
int move_key(Scene& scene, std::string_view target, int index, double time, double tolerance);

// すべてのトラックのキーのうち、time より前 (後) でいちばん近いキーの時間
std::optional<double> previous_key_time(const Scene& scene, double time, double tolerance);
std::optional<double> next_key_time(const Scene& scene, double time, double tolerance);

// target の index 番目の成分がコントロールに結び付いているか (その成分はコントロールの値が勝つ)
bool is_control_bound(const Scene& scene, std::string_view target, int index);

// 無いプロパティを指すトラックと結び付けを消す (カメラなどを消したとき)。消した数を返す
int prune_animation(Scene& scene);

// エディタの編集を取り込む。
//   base: 元のシーン (キーフレームを持つ)。before: 編集の前に画面に出していた evaluate(base, time)。
//   after: 編集の後 (before を画面で書き換えたもの)。
// 返り値は after の中身 (名前・種類・追加・削除などはそのまま) に、次の決まりで値を入れたもの:
//   - アニメしているプロパティ: 元の値のまま。before から変わっていれば time にキーを置く (無ければ足す)
//     (文字列のキーは、番号ではなく、その番号の文字列が変わったとき。M2-82)
//   - コントロールに結び付いた成分: 元の値のまま (画面の値はコントロールから来ているため)
//   - それ以外: after の値 (= 新しい元の値)
Scene apply_edit(const Scene& base, const Scene& before, const Scene& after, double time, double tolerance);

// シーン時間 → オブジェクトの時間 (scene_time の逆)。本体のカーソルを動かすのに使う。
// 直接指定では求められないので nullopt。繰り返しは current_object_time にいちばん近い周回を選ぶ。
// 速さ 0 も nullopt。0 秒より前になるときも nullopt
std::optional<double> object_time_for_scene_time(TimeMode mode, double scene_t, double offset, double speed_percent,
                                                 double duration, double current_object_time);

}  // namespace scene3d
