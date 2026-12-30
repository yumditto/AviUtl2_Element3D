#pragma once
// 3Dシーン core: 下の区画の「質感」「モデル」の上の行の置き場所の計算 (M2-72。docs/m3-ui.md の「PR 11」)
//
// ImGui には頼らない。長さはどれも、呼ぶ側と同じ単位 (画面の px)
namespace scene3d {

// 左から: 作る (新規など)・選んだ物の操作。右端から: 大きさ・探す。
// 選んだ物・開いている一覧では変えない (押すたびにボタンが動かないように)。変わるのは窓の幅だけ
struct LibraryBarSizes {
    float make = 0.0f;         // 作るボタンのまとまり
    float edit = 0.0f;         // 選んだ物の操作を並べたとき
    float edit_button = 0.0f;  // それを 1 つのボタンにまとめたとき
    float find = 0.0f;         // 探す欄と参照先 (無い一覧では 0)
    float find_min = 0.0f;     // それを縮めたとき
    float size = 0.0f;         // サムネイルの大きさ (名前の付いた欄)
    float size_min = 0.0f;     // その欄だけにしたとき
};
struct LibraryBar {
    float make = 0.0f, edit = 0.0f, find = 0.0f, size = 0.0f;  // それぞれの左端 (行の左から)
    float find_width = 0.0f;
    bool edit_as_button = false;
    bool size_short = false;
    bool find_below = false;  // 探す欄は次の行に置く (find・find_width は、その行での値)
};
// width: 行の幅、left: タブの右端、gap: まとまりの間。
// 入りきらなければ、操作を 1 つのボタンに → 探す欄を縮める → 大きさの名前を省く → 探す欄を次の行へ、の順に詰める
LibraryBar layout_library_bar(float width, float left, float gap, const LibraryBarSizes& sizes);

}  // namespace scene3d
