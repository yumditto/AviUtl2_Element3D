#pragma once
// 3Dシーン core: エディタの文字アニメの一覧 (Scene::text_animators) を、掛ける文字ごとに扱う所 (M2-81。docs/m3-text.md の「PR 3」)
//
// 一覧はシーンに 1 本のまま、1 つずつが相手の文字の id (TextAnimator::object) を持つ。順番に意味があるのは同じ文字の中だけ
// (上から順に掛かる)。1 つの文字に kMaxTextAnimators まで。
// 相手の id はオブジェクトと一緒に付け替え・片付けをする (複製・貼り付け・分割は object_edit.cpp、削除は remove_object)
#include <cstddef>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "scene3d/scene.hpp"

namespace scene3d {

// 文字 object に掛かる文字アニメの、scene.text_animators の番号 (上から順)
std::vector<std::size_t> text_animators_of(const Scene& scene, std::string_view object);

// 文字の id → 掛かる文字アニメの番号 (上から順)。文字の数だけ引くときに、一覧を毎回先頭から調べないため。
// scene の id を指すので、一覧を変えたら作り直すこと
using TextAnimatorTable = std::unordered_map<std::string_view, std::vector<std::size_t>>;
TextAnimatorTable text_animator_table(const Scene& scene);

// 文字 object の from 番目 (上から) を、to 番目へ動かす。ほかの文字のものは動かない。番号が範囲の外なら何もしない (false)
bool move_text_animator(Scene& scene, std::string_view object, std::size_t from, std::size_t to);

// 文字 object に掛かるものを、そのキー・コントロールの結び付けごと消す (文字を消すとき)。消した数を返す
int remove_text_animators_of(Scene& scene, std::string_view object);
// 掛ける文字が無い (オブジェクトが無い・文字でない) ものを、同じように消す (読み込んだとき)。消した数を返す
int prune_text_animators(Scene& scene);

}  // namespace scene3d
