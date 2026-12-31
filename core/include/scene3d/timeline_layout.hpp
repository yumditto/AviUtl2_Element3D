#pragma once
// 3Dシーン core: タイムラインの置き場所の計算 (M2-69。docs/m3-ui.md の「PR 8」)
//
// ImGui には頼らない。長さはどれも、呼ぶ側と同じ単位 (画面の px)
namespace scene3d {

// 上の 1 行: 左 = 下の区画のタブ、中央 = 再生と時間、右 = 選んだキーの設定。
// キーを選んでいるかでは変えない (選ぶたびに再生のボタンが動かないように、右の分はいつも空けておく)
struct TimelineBar {
    float center = 0.0f;         // 中央のまとまりの左端
    float keys = 0.0f;           // キーの設定の左端
    float keys_width = 0.0f;     // その幅 (とても狭い窓では button より小さい)
    bool keys_as_button = false;  // 並べると入らないので、1 つのボタンにまとめる
};
// width: 行の幅、left: タブの右端、center: 中央のまとまりの幅、keys・button: キーの設定を並べたとき・ボタンにまとめたときの幅、
// gap: まとまりの間
TimelineBar layout_timeline_bar(float width, float left, float center, float keys, float button, float gap);

// 名前の列の右端 (窓の左から): 上の一覧の右端にそろえる。一覧を隠しているときは without_outliner。
// 小さな窓でも、時間の目盛りに幅の半分は残す
float timeline_names_right(float width, float outliner_right, bool outliner_hidden, float without_outliner);

// 時間の目盛り: 数字を出す間隔 (秒) と、その間を分ける数 (分けた所には短い線だけを引く)
struct TimeRuler {
    double step = 1.0;
    int parts = 1;
};
// length 秒を幅 width に並べる。数字の間は min_gap 以上空ける
TimeRuler time_ruler(double length, float width, float min_gap);

// 幅 w の札を、x が真ん中になるように置いたときの左端。lo〜hi からはみ出さないように寄せる
float centered_label(float x, float w, float lo, float hi);

// 再生範囲の帯 (M2-75): 端の場所 x0・x1 に、幅 grip のつまみを付ける。つまみは帯の内側に置き、
// 帯が短ければ外側へずらして、真ん中 (帯) をつかむ所を 3 分の 1 残す。1 コマの範囲でも、つまみはつかめる
struct RangeBand {
    float start0 = 0.0f, start1 = 0.0f;  // 始めのつまみ
    float end0 = 0.0f, end1 = 0.0f;      // 終わりのつまみ (その間が帯)
};
RangeBand range_band(float x0, float x1, float grip);

}  // namespace scene3d
