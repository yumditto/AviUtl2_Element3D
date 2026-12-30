#pragma once
// 3Dシーン core: エディタの視点の区画に、出力の枠と描く絵をどう置くか (M2-66。docs/m3-ui.md の「PR 5」)
//
// 視点は区画いっぱいに描き、その中に「出力の枠」を置く。枠の中の絵は、枠の大きさだけで描いたときと同じにする。
// そのために、描く絵は枠と真ん中をそろえ (画面の中央が光軸のまま)、枠の左上は 16 px の倍数に置く
// (2×2 画素の組や、縮めてぼかす処理の格子が、枠だけで描いたときとそろう)。区画からはみ出した分 (16 px まで) は切り取る。
#include <algorithm>

namespace scene3d {

struct PixelRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int right() const { return x + width; }
    int bottom() const { return y + height; }
    bool operator==(const PixelRect&) const = default;
};

// 枠の左上を置く刻み
inline constexpr int kViewFrameStep = 16;

struct ViewFrame {
    PixelRect frame;   // 出力の枠 (区画の左上から px)
    PixelRect canvas;  // 描く絵 (区画の左上から px。区画を全部覆い、左と上は 0 以下)
    // 絵の左上から見た枠
    PixelRect frame_in_canvas() const { return {frame.x - canvas.x, frame.y - canvas.y, frame.width, frame.height}; }
    bool operator==(const ViewFrame&) const = default;
};

// area: 視点の区画の大きさ、out: 出力の大きさ (縦横比だけを使う)、margin: 枠のまわりに最低限空ける幅。
// 枠は区画の真ん中に、余白を残して入る一番大きな大きさにする。どの大きさも 1 px 以上
ViewFrame layout_view_frame(int area_width, int area_height, int out_width, int out_height, int margin);

// 枠のまわりに空ける幅。most を、小さな区画では短い方の辺の割合 ratio まで縮める
int view_frame_margin(int area_width, int area_height, float most, float ratio);

}  // namespace scene3d
