#pragma once
// ソロ表示 (M2-73、docs/m3-operation.md): 選んだ物だけを、エディタの視点に出す
//
// 目 (Object::visible) は変えず、視点を描くための写し (その瞬間のシーン) にだけ印 (Object::solo_hidden) を付ける。
// 編集中のシーンには何も書かないので、シーンデータ・元に戻すの履歴・本体の絵には入らない。
// - 形のソロ: 選んだ物・その子・くり抜きと合体の相手を出す。親は場所だけを使い、形は出さない。カメラとライトは残す
// - ライトだけのソロ: 形は全部残し、選んだライトだけで照らす (ほかのライトと大気の太陽を消す。環境の光は残す)
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

#include "scene3d/scene.hpp"

namespace scene3d {

struct Solo {
    bool lights = false;                    // ライトだけのソロ。始めたときに決め、途中で変えない
    std::vector<std::string> ids;           // 選んだ物とその子・後から足した物。消しても残す (元に戻すで帰ってきたら、また出す)
    std::unordered_set<std::string> known;  // ソロの間に見たことのある id (これに無い物 = 後から足した物)
};

// picked (選んでいる物) のソロを始める。形もライトも無い (カメラ・空のグループだけ) なら nullopt
std::optional<Solo> start_solo(const Scene& scene, std::span<const std::string> picked);

// 後から足した物をソロに加える (前からある物をまとめた新しいグループは、中身を増やさないように加えない)。
// 出す物が 1 つも残っていなければ false (ソロを終える)
bool follow_solo(Solo& solo, const Scene& scene);

// scene.objects と同じ並びの「隠れている」。形の無いグループは、中に出ている物があれば隠れにしない
std::vector<char> solo_hidden(const Solo& solo, const Scene& scene);

// shown (描くためのその瞬間のシーン) に印を付ける。編集中のシーンには使わない
void apply_solo(const Solo& solo, Scene& shown);

// ソロにしている物のうち、画面に名前を出すもの (一番上のものだけ。中の物は入れない)
std::vector<std::string> solo_tops(const Solo& solo, const Scene& scene);

}  // namespace scene3d
