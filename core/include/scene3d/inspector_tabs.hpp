#pragma once
// 3Dシーン core: 右の設定のタブ (M2-67。docs/m3-ui.md の「PR 6」、表は docs/UI_GUIDE.md の「右の設定のタブ」)
//
// 選んだ物の種類から、出すタブとその順を決める。見出しをどのタブに置くかは、プラグインの各 draw_*_sections が
// 「このタブか」を見て決める (見出しの中身を作る関数は、タブを知らない)
#include <span>
#include <string_view>

#include "scene3d/scene.hpp"

namespace scene3d {

// 番号は変えてよい (editor_layout.json には名前で書く)。シーンのタブは「一覧で選んでいる行」そのものなので、ここには無い
enum class ObjectTab { Place, Material, Modifier, TextAnim, Effect, Light, Shadow, Lens, Blur, Look };
inline constexpr int kObjectTabCount = 10;

// 出すタブ (上から順)。空にはならない
std::span<const ObjectTab> object_tabs(ObjectType type);

// 使う人が最後に選んだタブ wanted があればそれ。無ければ一番上。wanted は変えないので、タブの無い物を選んだ後に
// 元の種類の物を選ぶと、元のタブに戻る
ObjectTab shown_tab(ObjectType type, ObjectTab wanted);

// 画面の名前。ライト・カメラには「形」が無いので「配置」
const char* object_tab_label(ObjectType type, ObjectTab tab);

// 3Dテキストのダイアログの項目のグループ (見出しの名前) を置くタブ。知らない名前は「配置と形」
ObjectTab text_group_tab(std::string_view label);

}  // namespace scene3d
