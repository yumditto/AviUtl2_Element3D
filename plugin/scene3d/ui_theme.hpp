#pragma once
// 3Dシーン エディタの見た目の値 (docs/UI_GUIDE.md の「2. 見た目の値は 1 か所に集める」)
//
// 色・余白・角の丸み・文字の大きさ・部品の大きさは、ここの定数だけを使う。ほかのファイルに色や px の数値を
// 直接書かない。新しい値が要るときは、ここに名前を付けて足す。
// px の値は 100% 表示のときの大きさ。使うときは必ず px() (= 値 × scale()) を通す (高 DPI)。
#include <cstdint>

#include "imgui.h"

namespace scene3d::plugin::ui {

// 0xRRGGBB → ImGui の色
constexpr ImU32 hex(std::uint32_t rgb, std::uint32_t alpha = 255) {
    return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, alpha);
}

//---------------------------------------------------------------------
//	色 (UI_GUIDE の「色」の表)。区切りは灰色の濃さの違いで見せる。色付きはアクセント・種類の色・軸の色だけ (と注意・エラー)
//---------------------------------------------------------------------
namespace color {
// 表の色
constexpr ImU32 bg = hex(0x17181B);          // 一番奥、タイムラインの行
constexpr ImU32 panel = hex(0x1F2125);       // 一覧・右の設定・上の帯
constexpr ImU32 panel_dark = hex(0x191B1E);  // 右の設定のタブの列、下の区画の上の行
constexpr ImU32 raised = hex(0x282B30);      // カード・ボタン・小さなメニュー (周りより明るく浮かせる)
constexpr ImU32 frame = hex(0x141518);       // 数値・文字の入力欄 (周りより暗く沈める)
constexpr ImU32 view_bg = hex(0x2F3237);     // 視点の何も無い所 (初めの値)
constexpr ImU32 border = hex(0x2C2F35);      // 見出しの上の線
constexpr ImU32 text = hex(0xE8E9EB);        // 文字
constexpr ImU32 text_weak = hex(0x9DA3AB);   // 単位・説明・使えない項目
constexpr ImU32 accent = hex(0x4C9AFF);      // 選択中・オン・押してほしいボタン
constexpr ImU32 accent_bg = hex(0x2B3D55);   // 選んだ行、数値の塗り (塗りつぶし。中身より先に描く)
constexpr ImU32 on_accent = hex(0x0B1A2E);   // accent で塗った上の文字とアイコン
constexpr ImU32 warn = hex(0xE5A84B);        // 注意 (計算が古い など)
constexpr ImU32 error = hex(0xE5534B);       // エラー (ファイルが見つからない など)
// 軸の色 (X・Y・Z。どの 3D ソフトでも赤・緑・青)
constexpr ImU32 axis_x = hex(0xD9625B);
constexpr ImU32 axis_y = hex(0x82B85C);
constexpr ImU32 axis_z = hex(0x5B8FD9);

// 表の色の、マウスが乗っている・押している間の色
constexpr ImU32 raised_hover = hex(0x33373D);  // ボタン・行・メニューの項目
constexpr ImU32 raised_active = hex(0x3E434A);
constexpr ImU32 card_button = raised_hover;    // カード・設定を並べるメニューの中のボタン (同じ raised だと、地に溶けて見えない)
constexpr ImU32 card_button_hover = raised_active;
constexpr ImU32 card_button_active = hex(0x4A4F57);
constexpr ImU32 frame_hover = hex(0x1A1C20);  // 入力欄 (panel より暗いまま)
constexpr ImU32 frame_active = hex(0x1D2024);
constexpr ImU32 accent_bg_hover = hex(0x344A67);  // 選んだ行
constexpr ImU32 accent_bg_active = hex(0x3D5778);
constexpr ImU32 accent_hover = hex(0x6BACFF);  // 押してほしいボタン (accent で塗ったもの)
constexpr ImU32 accent_active = hex(0x3D86E8);
constexpr std::uint32_t weak_icon_alpha = 120;  // 薄くした行 (隠している物など) の、種類のアイコンの濃さ

// 中身の上に重ねる半透明の色 (accent_bg は塗りつぶしなので、上に重ねると中身が読めなくなる)
constexpr ImU32 accent_veil = hex(0x4C9AFF, 80);         // 落とす先の印・視点の選んだカメラの枠の面
constexpr ImU32 camera_frame_fill = hex(0xE8E9EB, 56);  // 視点のカメラの枠の面 (文字の色を薄く)
constexpr ImU32 shade = hex(0x000000, 128);             // 窓の後ろを暗くする

// 線と部品の細かい色
constexpr ImU32 graph_line = hex(0x34383E);       // グラフ・パスの窓・時間の目盛りの線 (bg の上で見える濃さ)
constexpr ImU32 graph_line_fine = hex(0x222428);  // 細かい目盛りの線
constexpr ImU32 mark_line = hex(0x6B7079);        // 色見本・背景の見本の枠 (地と近い色でも、panel・bg の上で見えるように、3:1 以上)
constexpr ImU32 switch_off = raised_active;       // スイッチの、オフの溝 (丸は text_weak なので、オフでも見分けられる)
constexpr ImU32 switch_off_hover = hex(0x50565E);
constexpr ImU32 scroll_grab = hex(0x3A3E45);      // スクロールバーのつまみ
constexpr ImU32 timeline_outside = hex(0x17181B, 150);  // 再生範囲の外を薄くする (bg を重ねる。M2-75)
constexpr ImU32 kept_half = hex(0x4C9AFF, 120);         // 描いてあるコマの線の、縦横半分の大きさの所 (ふつうは accent。M2-78)
constexpr ImU32 tree_line = hex(0x3A3E45);        // 一覧・タイムラインの親子の線
// 視点のグリッド (12/22。文字の色を薄く。軸の線は軸の色を薄く。端ほどさらに薄くする)
constexpr ImU32 grid = hex(0xE8E9EB, 28);
constexpr ImU32 grid_major = hex(0xE8E9EB, 60);
constexpr std::uint32_t grid_axis_alpha = 150;
// 明るい背景の上の暗い線 (M2-66。プレビューの背景が白など。グリッド・出力の枠・枠の文字)
constexpr ImU32 grid_dark = hex(0x141518, 46);
constexpr ImU32 grid_major_dark = hex(0x141518, 96);
constexpr ImU32 axis_x_dark = hex(0xA83A33);
constexpr ImU32 axis_z_dark = hex(0x2C5FA8);
// 視点の出力の枠 (M2-66)。線と文字は、下の背景の明るさで明るい方か暗い方を使う
constexpr ImU32 view_line = hex(0xE8E9EB, 130);
constexpr ImU32 view_line_dark = hex(0x141518, 150);
constexpr ImU32 view_label = hex(0xC9CDD2);
constexpr ImU32 view_label_dark = hex(0x24262A);
constexpr std::uint32_t view_outside_alpha = 90;  // 枠の外を暗くする黒の濃さ (0〜255)
constexpr ImU32 view_outside = hex(0x000000, view_outside_alpha);
constexpr ImU32 view_tools = hex(0x1F2125, 214);  // 視点の上に重ねる道具の下地 (panel を少し透かす)
// プレビューの背景「市松模様」の 2 色
constexpr ImU32 checker_dark = hex(0x9A9FA6);
constexpr ImU32 checker_light = hex(0xC4C7CC);
// 色を選ぶ窓の、四角と印の白と黒 (画面の色ではなく、選ぶ色そのもの)
constexpr ImU32 pick_white = hex(0xFFFFFF);
constexpr ImU32 pick_black = hex(0x000000);
constexpr ImU32 pick_clear = hex(0x000000, 0);
// タイムラインのバーの種類の色 (12/23 ゆむさん。くすませて、選んだ物は同じ色を明るく)
constexpr ImU32 kind_solid = hex(0x3B6E66);  // 立体物 (文字・モデルも)
constexpr ImU32 kind_solid_picked = hex(0x4E9186);
constexpr ImU32 kind_camera = hex(0x5C5192);
constexpr ImU32 kind_camera_picked = hex(0x7A6CC0);
constexpr ImU32 kind_light = hex(0x7A6430);
constexpr ImU32 kind_light_picked = hex(0xA38742);
constexpr ImU32 kind_group = hex(0x4A515A);
constexpr ImU32 kind_group_picked = hex(0x6F7B88);  // まとまりの線も同じ
constexpr ImU32 kind_boolean = hex(0x844C68);       // くり抜き・合体のグループ
constexpr ImU32 kind_boolean_picked = hex(0xB86E93);  // まとまりの線・組み合わせ方の文字も同じ
constexpr ImU32 kind_group_band = hex(0x6F7B88, 30);    // まとまりの帯 (中身の行の背景に薄く重ねる)
constexpr ImU32 kind_boolean_band = hex(0xB86E93, 34);
// 一覧とタイムラインのアイコンの色 (バーの色を明るくしたもの)
constexpr ImU32 kind_solid_icon = hex(0x72BBAE);
constexpr ImU32 kind_camera_icon = hex(0xA396E8);
constexpr ImU32 kind_light_icon = hex(0xD9B45A);
constexpr ImU32 kind_group_icon = hex(0xA3AEBA);
constexpr ImU32 kind_boolean_icon = hex(0xD08BAE);

// 色 c の濃さだけを替える (alpha 0〜255)
constexpr ImU32 with_alpha(ImU32 c, std::uint32_t alpha) { return (c & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT); }
}  // namespace color

//---------------------------------------------------------------------
//	余白・角の丸み・線 (px)
//---------------------------------------------------------------------
namespace space {
// 余白は 4 の倍数。設定の行と行の間は 4、横に並ぶ部品の間は 8、まとまりの間は 16
constexpr float xs = 4.0f;  // 行と行の間
constexpr float s = 8.0f;   // 横に並ぶ部品の間
constexpr float m = 12.0f;
constexpr float l = 16.0f;  // まとまりの間
}  // namespace space

constexpr float kRadiusFrame = 5.0f;   // 入力欄
constexpr float kRadiusButton = 6.0f;  // ボタンと行
constexpr float kRadiusCard = 8.0f;    // カード・メニュー・窓
constexpr float kLine = 1.0f;          // 枠・区切り線の太さ
constexpr float kLineBold = 2.0f;      // 曲線・今の時間の線の太さ
constexpr float kIconGrid = 24.0f;     // アイコンのマス (ui_icons。1 辺 24)
constexpr float kIconStroke = 1.6f;    // アイコンの線の太さ (マスの中の値。大きさに合わせて変わる)

//---------------------------------------------------------------------
//	動きと時間 (秒)
//---------------------------------------------------------------------
constexpr float kMessageSeconds = 6.0f;  // 注意の文を出しておく時間 (エラーは直るまで残す)
constexpr float kBusySeconds = 0.3f;     // 「形を作っています」は、これより長くかかるときだけ出す
constexpr float kMotionSeconds = 0.12f;  // スイッチの丸の動き。画面の動きはこれより長くしない (下の視点の向きだけ別)
constexpr float kTurnSeconds = 0.2f;     // 視点の向きの印を押したときの、向きの動き (どちらへ回ったか分かる長さ。M2-66)

//---------------------------------------------------------------------
//	文字の大きさ (px)
//---------------------------------------------------------------------
constexpr float kFontBody = 14.0f;     // 本文
constexpr float kFontHeading = 15.0f;  // 見出し (太字)
constexpr float kFontNote = 13.0f;     // 説明

//---------------------------------------------------------------------
//	画面の区画・部品の大きさ (px)
//---------------------------------------------------------------------
constexpr float kRowHeight = 28.0f;         // 一覧とタイムラインの行
constexpr float kFrameHeight = 28.0f;       // 入力欄・ボタン
constexpr float kSmallButtonHeight = 20.0f;  // 小さなボタン (行の中の「上へ」「削除」など)
constexpr float kSwitchWidth = 28.0f;       // オンとオフのスイッチの溝 (押せる高さは kFrameHeight)
constexpr float kSwitchHeight = 16.0f;
constexpr float kSwitchPad = 2.0f;          // 溝の端と丸の間
constexpr float kAxisLine = 2.0f;           // X・Y・Z の欄の左端の、軸の色の線
constexpr float kChoiceHeight = 52.0f;      // 形を選ぶ部品の 1 マス (絵の下に名前)
constexpr float kChoiceIcon = 24.0f;        // その絵の大きさ
constexpr float kIconButton = 32.0f;        // アイコンのボタン・縦のタブ (絵は kToolGlyph)
constexpr float kToolGlyph = 18.0f;
constexpr float kChevronSize = 14.0f;       // 見出し・選ぶ一覧の右の ⌄ ›
// 区画の割り付け (scene3d/editor_layout.hpp の LayoutRules に渡す。区画はすき間なく並べる)
constexpr float kTopBarHeight = 44.0f;     // 上の帯 (変えない)
constexpr float kToolsWidth = 48.0f;       // 左の道具の列 (変えない)
constexpr float kToolButtonMin = 24.0f;    // 道具のボタンの一番小さい大きさ (窓が低いとき。初めは kIconButton)
// 追加メニュー (窓が小さければ、入る大きさまで縮める。格子は中で流れる)
constexpr float kAddMenuWidth = 640.0f;
constexpr float kAddMenuHeight = 548.0f;   // 「図形」が流れずに全部入る高さ
constexpr float kAddMenuList = 112.0f;     // 左の、分類の列
constexpr int kAddMenuColumns = 4;
constexpr float kMenuCellHeight = 68.0f;   // 1 マス (絵の下に名前)
constexpr float kMenuCellIcon = 26.0f;     // その絵の大きさ
constexpr float kMenuCellImage = 40.0f;    // 絵の代わりの小さな画像 (モデルのプリセット)
// 初めの大きさと、境目のドラッグで変えられる範囲
constexpr float kOutlinerWidth = 248.0f;  // 左: 一覧
constexpr float kOutlinerMin = 180.0f;
constexpr float kOutlinerMax = 420.0f;
constexpr float kInspectorWidth = 392.0f;  // 右: 設定 (タブの列 44 と名前の列 112 を除いて、X・Y・Z の 3 つに「-1200.0」が収まる幅)
constexpr float kInspectorMin = 300.0f;
constexpr float kInspectorMax = 560.0f;
constexpr float kInspectorTabs = 44.0f;    // その左端の、タブの列
constexpr float kBottomHeight = 240.0f;  // 下: タイムライン・質感・モデル
constexpr float kBottomAnime = 360.0f;   // 作業「アニメ」のとき
constexpr float kBottomMin = 120.0f;
constexpr float kBottomMaxRatio = 0.6f;  // 窓の高さに対する割合
constexpr float kViewMinWidth = 320.0f;  // 視点の幅。足りなければ、一覧、右の設定の順に縮める
constexpr float kMainMinHeight = 236.0f;  // 上の段の高さ (道具 7 つが kToolButtonMin で入る)。足りなければ下の区画を縮める
constexpr float kSplitterGrab = 8.0f;     // 区画の境目をつかめる幅
constexpr float kSplitterInside = 2.0f;   // そのうち、一覧・右の設定・下の区画の側に入る分 (残りは視点の側)
constexpr float kTopSwitchWidth = 88.0f;  // 上の帯の、作業の切り替えの 1 つの幅
constexpr float kSettingsWidth = 760.0f;   // 「エディタの設定」の窓 (窓が小さければ、入る大きさまで縮める)
constexpr float kSettingsHeight = 600.0f;
constexpr float kSettingsList = 184.0f;    // その左の、分類の列 (「ショートカットキー」が入る幅)
constexpr float kKeyCap = 20.0f;           // ショートカットキーの札の高さ (と一番狭い幅)
constexpr float kKeyCapPad = 6.0f;         // その文字の左右の余白
constexpr float kKeyNoteRatio = 0.46f;     // 補足 (「初めは W」) を書き始める所 (行の幅の割合)
constexpr float kChangedDot = 3.0f;        // 初めから変えた印の点の半径
constexpr float kPlaceRow = 52.0f;         // プリセットの参照先の 1 行 (場所と、その下に様子)
constexpr float kPlaceGap = 6.0f;          // その行の間
constexpr float kPlaceSaveTag = 56.0f;     // 「保存先」「読むだけ」の幅
constexpr float kSweepSeconds = 1.6f;      // 読んでいる途中の線が、端から端まで動く時間
constexpr float kShelfSearch = 180.0f;     // プリセットの一覧の、検索の欄の幅
constexpr float kShelfSearchMin = 96.0f;   // 狭いときに、そこまで縮める幅
constexpr float kMessageWidth = 560.0f;    // 視点の下に重ねる知らせの、一番広い幅
constexpr float kTaskBoxWidth = 440.0f;    // 途中の作業の箱 (進み具合と、続け方の選択) の、一番広い幅 (M2-78)
constexpr float kProgressHeight = 4.0f;    // その進み具合の棒の太さ
constexpr float kLabelWidth = 112.0f;       // 右の設定の名前の列 (全画面でそろえる)
constexpr float kKeyMarkWidth = 20.0f;      // 名前の左のキーの印 (◇◆) の列
constexpr float kKeyMarkRadius = 5.0f;      // キーの印の大きさ
constexpr float kTimelineKeyRadius = 6.0f;  // タイムラインのキーの大きさ
constexpr float kTimelineKeyRing = 8.0f;    // 選んだキーの外枠の大きさ
constexpr float kTimelineRangeHandle = 8.0f;  // タイムラインの出す範囲のバーの端をつかむ幅 (M2-5)。再生範囲の帯のつまみも
constexpr float kPlayRangeHeight = 16.0f;     // 目盛りの上の、再生範囲の帯の行の高さ (M2-75)
constexpr float kPlayRangeInset = 2.0f;       // その行の上下と、帯の間
constexpr float kKeptRow = 6.0f;              // 目盛りの下の、描いてあるコマの青い線の段の高さ (M2-78)
constexpr float kKeptLine = 3.0f;             // その線の太さ
constexpr float kTimelineHoldDash = 4.0f;   // 「止める」の区間の破線の、線の長さ
constexpr float kTimelineHoldGap = 4.0f;    // 「止める」の区間の破線の、すき間の長さ
constexpr float kEaseComboEm = 9.0f;        // タイムラインのイージングの選択の幅 (文字の高さの何倍か)
constexpr float kEaseGraphRatio = 1.6f;     // その右の、形の絵の横幅 (高さの何倍か)
constexpr float kKeyPopupWidth = 320.0f;    // 選んだキーの設定の窓 (狭いとき) の幅 (イージングの名前が 4 列で切れない)
constexpr float kTooltipEm = 24.0f;         // 説明の吹き出しの折り返し幅 (文字の高さの何倍か)
constexpr float kHelpMarkEm = 36.0f;        // 説明がこの幅 (文字の高さの何倍か) より長いと、名前の右にヘルプマーク (?) を出す
constexpr float kTimelineTickGap = 96.0f;     // タイムラインの目盛りの数字の最小の間隔
constexpr float kTimeMarkHeight = 18.0f;      // 再生位置の線の上の、時間を書いた札の高さ
constexpr float kIconSize = 16.0f;            // 一覧の行の小さな印 (表示・ロック) の大きさ
constexpr float kGizmoLength = 80.0f;         // ギズモの軸の長さ・リングの半径
constexpr float kGizmoHit = 7.0f;             // ギズモの持ち手をつかめる距離
constexpr float kGizmoCenter = 6.0f;          // ギズモの真ん中の四角の半分
constexpr float kGizmoTip = 6.0f;             // 矢印・四角の先の大きさ
constexpr float kSnapRadius = 12.0f;          // 吸着: マウスからこの距離に写る角・面の中心に吸い付く
constexpr float kSnapMark = 5.0f;             // 吸い付いた所の印の大きさ
constexpr float kDragLabelOffset = 16.0f;     // ギズモのドラッグ中の量の表示 (マウスからずらす)
constexpr float kCardGap = 8.0f;              // 縦に積むカードの間
constexpr float kPopupWidth = 280.0f;         // 設定を並べる小さな窓 (スナップの刻みなど) の幅
// 視点の出力の枠と、視点の上の道具 (M2-66)
constexpr float kViewMargin = 28.0f;       // 枠のまわりに最低限空ける幅 (下に「出力 1920 × 1080」が入る)
constexpr float kViewMarginRatio = 0.08f;  // 小さな区画での、その幅 (短い方の辺の割合)
constexpr float kViewMenuMax = 180.0f;     // 左上の「カメラ」のボタンの一番広い幅 (長い名前は切る)
constexpr float kAxisMark = 84.0f;         // 右上の向きの印の直径
constexpr float kAxisReach = 29.0f;        // その真ん中から丸までの長さ
constexpr float kAxisBall = 9.0f;          // 丸の半径
constexpr float kAxisFont = 11.0f;         // 丸の中の X・Y・Z
constexpr float kViewToolButton = 28.0f;   // 右下のボタン
constexpr float kSoloNameMax = 260.0f;     // 上の真ん中の「ソロ: 名前」の一番広い幅 (長い名前は切る)
constexpr float kLightMark = 7.0f;            // 視点のライトの印の半径 (クリックで選べる範囲もこれの倍)
constexpr float kLightAim = 48.0f;            // 視点のライトの向きの線の長さ
constexpr float kPolarPlot = 72.0f;           // 配光曲線の半径
constexpr float kPivotDot = 3.5f;             // ピボットの点の半径
constexpr float kOrbitDot = 4.0f;             // 回り込みの中心の点の半径 (M2-74)
constexpr float kWheelHold = 8.0f;            // ホイールを続けて回す間、カーソルがこれより動いたら中心を決め直す
constexpr float kMinArea = 48.0f;              // 窓が小さいときの、区画・グラフの最小の幅と高さ
constexpr float kScrollbar = 12.0f;
constexpr float kGrabMin = 12.0f;
constexpr float kDragThreshold = 2.0f;  // キーをドラッグとみなす動き
// 浮かべる窓 (イージングの曲線・パス・エディタの設定。M2-72)
constexpr float kWindowBar = 40.0f;          // 題の行の高さ
constexpr float kWindowAt = 60.0f;           // 初めの場所 (エディタの左上から。道具の列と上の帯の内側)
constexpr float kCurveWindowWidth = 440.0f;  // 「イージングの曲線」の初めの大きさと、一番小さい大きさ
constexpr float kCurveWindowHeight = 480.0f;
constexpr float kCurveWindowMinWidth = 440.0f;  // 種類 4 つと「反転」が 1 行に入る幅
constexpr float kCurveWindowMinHeight = 280.0f;
constexpr float kCurvePadLeft = 44.0f;  // 曲線のグラフの左 (目盛りの数字の分)
constexpr float kCurvePad = 16.0f;      // 曲線のグラフの上下右
constexpr float kCurveAnchor = 5.0f;    // 曲線の点 (四角) の半径
constexpr float kCurveHandle = 4.5f;    // 曲線のハンドル (丸) の半径
constexpr float kCurveEnd = 3.5f;       // 曲線の両端 (動かせない) の半径
constexpr float kCurveHit = 9.0f;       // 点をつかめる距離
constexpr float kCurveLineHit = 5.0f;   // 線をつかめる距離
constexpr float kCurveFineGrid = 6.0f;  // 細かいグリッドを出す最小の間隔
constexpr float kCurveClipMargin = 6.0f;  // 曲線のグラフの左端から外へ描いてよい幅 (端の点が切れないように)
constexpr float kPathWindowWidth = 520.0f;   // 「パス」の窓 (S6-2) の初めの大きさと、一番小さい大きさ (道具と点の設定が 1 行ずつに入る幅)
constexpr float kPathWindowHeight = 560.0f;
constexpr float kPathWindowMinWidth = 420.0f;
constexpr float kPathWindowMinHeight = 280.0f;
constexpr float kPathPad = 24.0f;            // 「全体を表示」のとき、形のまわりに空ける幅
constexpr float kPathGridGap = 40.0f;        // パスの窓のグリッドの線の最小の間隔
constexpr std::uint32_t kPathFillAlpha = 40;  // パスの窓の形の塗り (アクセントの濃さ 0〜255)
constexpr std::uint32_t kPathCutAlpha = 150;  // 回転体の断面の窓で、使わない軸の左を暗くする濃さ (0〜255。S6-3)
constexpr float kPathOriginMark = 5.0f;      // スイープの断面の窓の原点 (レールの上の点) の印の半径 (S6-4)
// 質感の窓 (M1-3)
constexpr int kMeshListRows = 8;              // モデルのメッシュの一覧の高さ (行の数)
constexpr float kThumbSize = 96.0f;           // 質感の一覧のサムネイル (初めの大きさ)
constexpr float kThumbMin = 64.0f;            // サムネイルの大きさの範囲
constexpr float kThumbMax = 160.0f;
constexpr float kThumbPlaceholder = 0.38f;    // 描いている途中の灰色の丸の半径 (画像の大きさに対する割合)
constexpr float kThumbSizeFieldEm = 5.0f;     // 「サムネイルの大きさ」の欄の幅 (文字の高さの何倍か)
constexpr float kGridHeading = 112.0f;        // 横 1 列の格子の、まとまりの題の幅
constexpr float kMaterialListWidth = 128.0f;  // 質感の一覧の左の細い列 (シーン / プリセット / 未使用。右に数「10,000」まで入る幅)
constexpr float kEnvThumbMin = 88.0f;         // 環境の格子の 1 マスの一番狭い幅 (幅いっぱいに並ぶように広げる)
constexpr int kEnvGridRows = 4;               // 環境の格子が縦に流れ始める段の数
constexpr int kEnvOverviewRows = 2;           // 同じく、シーンの「概要」の小さな格子
constexpr int kEnvOverviewColumns = 3;        // その 1 段の数
// プレビューの背景 (M2-66)
constexpr float kBackdropCell = 10.0f;        // 視点の市松模様の 1 マス
constexpr float kBackdropCellSmall = 5.0f;    // 見本の絵の中の 1 マス
constexpr float kPictureRatio = 0.5625f;      // 見本の絵の高さ / 幅
constexpr int kTextAreaMin = 2;               // 複数行の文字の欄の、行の数 (少ないときと、これより多いと中で流す数)
constexpr int kTextAreaMax = 8;
constexpr float kSwatchSize = 20.0f;          // 好きな色の色見本
// 色を選ぶ窓 (M2-72)
constexpr float kPickerWidth = 232.0f;        // 中身の幅
constexpr float kPickerSquare = 148.0f;       // 彩度と明度の四角の高さ (窓が小さければ縮める)
constexpr float kPickerSquareMin = 48.0f;
constexpr float kPickerHue = 14.0f;           // 色相の帯の高さ
constexpr float kPickerKnob = 6.0f;           // その上の印 (丸) の半径
constexpr float kPickerLabel = 32.0f;         // 「RGB」「HSV」の幅
// 何も無い区画の案内 (empty_state)
constexpr float kEmptyIcon = 40.0f;
constexpr float kEmptyWidth = 440.0f;         // 説明の一番広い幅
constexpr float kPreviewSize = 200.0f;        // 右の設定の質感のプレビューの最大の大きさ

//---------------------------------------------------------------------
//	高 DPI
//---------------------------------------------------------------------
// 画面の拡大率 (100% 表示 = 1)
inline float scale() { return ImGui::GetStyle().FontScaleDpi; }
// 100% 表示の px → 今の画面の px
inline float px(float v) { return v * scale(); }
inline ImVec4 vec4(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

//---------------------------------------------------------------------
//	用意
//---------------------------------------------------------------------
struct Fonts {
    ImFont* body = nullptr;     // 本文 (説明も同じ書体で小さく)
    ImFont* heading = nullptr;  // 見出し (太字。太字の書体が無ければ本文と同じ)
};
const Fonts& fonts();

// 色・余白・角の丸みを ImGui に設定する (dpi = 画面の拡大率)
void apply_style(float dpi);
// 日本語の読みやすい書体を読み込む (Noto Sans JP → BIZ UDPゴシック → 游ゴシック → メイリオ → MS ゴシック)
void load_fonts();

// 見出しの書体・説明の大きさで書く間 (Push〜Pop)
inline void push_heading_font() { ImGui::PushFont(fonts().heading, kFontHeading); }
inline void push_note_font() { ImGui::PushFont(nullptr, kFontNote); }
inline void pop_font() { ImGui::PopFont(); }

}  // namespace scene3d::plugin::ui
