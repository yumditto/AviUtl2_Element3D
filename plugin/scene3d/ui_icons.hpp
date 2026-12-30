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
    Shadow,    // 影 (物と、その下の影)
    Blur,      // ぼけ (レンズの絞り)
    Overview,  // シーンの概要 (まとめの札)
    // 上の帯
    Undo,      // 元に戻す
    Redo,      // やり直す
    Expand,    // 視点を広げる (外へ向く 2 つの矢印)
    Shrink,    // 元の広さに戻す (内へ向く 2 つの矢印)
    Sliders,   // エディタの設定
    Close,     // ×
    // 左の道具
    Select,    // 選択 (矢印のカーソル)
    Move,      // 移動 (十字の矢印)
    Rotate,    // 回転
    Scale,     // 拡大縮小 (斜めの両矢印)
    Snap,      // スナップ (格子)
    Magnet,    // 吸着 (磁石)
    List,      // 一覧を開く
    // エディタの設定の分類
    General,   // 全般 (縦のつまみ)
    Gauge,     // 計測 (目盛り)
    Keyboard,  // ショートカットキー
    Warn,      // 注意 (三角に !)
    // 探す欄
    Search,    // 虫めがね
    // オブジェクトの種類 (一覧の行・追加メニュー。どの物がどの絵かは editor_add_menu.cpp の kind_icon)
    Box, Sphere, Cylinder, Cone, Plane, Torus, Gem, Quartz,  // 立体
    Rectangle, Ellipse, Polygon, Star, Heart, Path,          // 押し出しの 2D の形
    Revolve, Sweep, Helix,
    Text,
    Model,         // 網目のある立体
    LightSun,      // ディレクショナルライト (一覧の「ライティング」も)
    LightPoint, LightSpot, LightArea, LightAmbient,
    Camera,
    Smoke, Cloud,
    Dust, Glow, Snow,
    Folder,        // グループ・フォルダ
    File,          // ファイル (角を折った紙)
    OpenOutside,   // 外で開く (枠から外へ出る矢印)
    Boolean,       // くり抜き・合体 (重なった 2 つの丸)
    // 一覧の「シーン」
    ViewFrame,     // 視点 (枠の四隅)
    FloorGrid,     // 床のグリッド (奥へ狭まる格子)
    Solo,          // ソロ表示 (大きな丸と、両どなりの小さな丸)
    Picture,       // 画像 (山と太陽)
    Globe,         // 環境
    Fog,           // 霧
    // モディファイアの種類 (くり抜き・合体は Boolean)。Wave・Scatter は文字アニメにも使う
    Bend, Twist, Taper, Wave, Noise,
    Scatter,       // 散布・ばらつき (散らばった小さな四角)
    // 文字アニメの種類
    Entrance,      // 登場・退場 (線まで進む矢印)
    Typewriter,    // タイプライター (文字のカーソル)
    Delay,         // ディレイ (段々に遅れる線)
    Range,         // 範囲 (両側のかぎかっこ)
    Wiggle,        // ゆらぎ (両側に揺れる線)
    ArcText,       // 弧に並べる (弧の上に立つ線)
    // タイムライン
    Play, Stop,    // 再生・停止
    PreviousKey, NextKey,  // 前・次のキー (縦線で止まる三角)
    Trash,         // 削除 (ごみ箱)
    // 質感・モデルの一覧、パス・曲線の窓
    Duplicate,     // 複製 (重なった 2 枚と ＋)
    Copy,          // コピー (重なった 2 枚)
    Paste,         // 貼り付け (書類ばさみ)
    Save,          // プリセットとして保存 (受け皿に入る矢印)
    Curve,         // イージングの曲線 (両端に点のある S 字)
    Fit,           // 全体を表示 (枠の四隅と、真ん中の物)
};

// c を真ん中に、1 辺 size (px) のマスに描く。線の太さは大きさに合わせて変わる (細くなりすぎないように、最低 1 px 分)
void draw_icon(ImDrawList* dl, Icon icon, ImVec2 c, float size, ImU32 col);
// 1 辺 size のアイコンの線の太さ (アイコンと並べる線の絵を、同じ太さにするとき)
float icon_line(float size);

}  // namespace scene3d::plugin::ui
