#pragma once
// 3Dシーン エディタの線のアイコン (docs/UI_GUIDE.md の「1. 目指す見た目」。M2-63)
//
// 24×24 のマスに太さ 1.6 の線で描く。塗りは使わない。画像やフォントは足さず、ここのコードだけで描く。
// 足すとき: Icon に名前を足し、ui_icons.cpp の draw_icon にマスの座標 (左上 0・右下 24) で線を書く。
#include "imgui.h"

namespace scene3d::plugin::ui {

enum class Icon {
    // 一覧・カードの印
    Visible,   // 目 (表示している)
    Hidden,    // 目に斜めの線 (隠している・オフ)
    Lock,      // 錠
    Unlock,    // 開いた錠
    Grip,      // つまみ (ドラッグで順番を変える)
    // 操作
    Down,      // ⌄ 選ぶ一覧・開いている見出し
    Right,     // › 閉じている見出し
    Plus,      // ＋ 追加
    // 右の設定のタブ
    Shape,     // 配置と形
    Material,  // 質感
    Modifier,  // モディファイア
    TextAnim,  // 文字アニメ
    Effect,    // 効果
};

// c を真ん中に、1 辺 size (px) のマスに描く。線の太さは大きさに合わせて変わる (細くなりすぎないように、最低 1 px 分)
void draw_icon(ImDrawList* dl, Icon icon, ImVec2 c, float size, ImU32 col);
// 1 辺 size のアイコンの線の太さ (アイコンと並べる線の絵を、同じ太さにするとき)
float icon_line(float size);

}  // namespace scene3d::plugin::ui
