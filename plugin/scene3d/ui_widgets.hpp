#pragma once
// 3Dシーン エディタの共通部品 (docs/UI_GUIDE.md の「3. 部品は共通の関数で作る」)
//
// 右の設定の 1 行 = prop_row (左: キーの印 + 名前、幅は全画面で同じ) + 値の部品 (数値・選択・スイッチなど)。
//   if (ui::prop_row("画角", "大きくすると広角", mark)) { キーを打つ・消す }
//   ui::Edit e = ui::drag_number("##画角", &fov, {0.1f, 1.0f, 170.0f, "%.1f", "°"}, 40.0f);
// 値の部品は、値が変わったか (changed) と、変え終わったか (finished: ドラッグを離した・選んだ) を返す。
// 色・余白・大きさは ui_theme.hpp の値だけを使う。ImGui を直接呼ばず、足りない部品はここに足す。
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "imgui.h"
#include "ui_icons.hpp"
#include "ui_theme.hpp"

namespace scene3d::plugin::ui {

// 値の部品の結果
struct Edit {
    bool changed = false;   // 値が変わった
    bool finished = false;  // 変え終わった (元に戻すの履歴に積む・本体へ書き戻す時)
    explicit operator bool() const { return changed; }
};

//---------------------------------------------------------------------
//	1 行の項目: キーの印と名前
//---------------------------------------------------------------------
// 名前の左のキーの印
enum class KeyMark {
    None,      // キーを打てない値 (印の分だけ空ける)
    Off,       // ◇ 灰色: アニメしていない
    Animated,  // ◇ アクセント色: アニメしているが、今の時間にキーが無い
    OnKey,     // ◆ アクセント色: 今の時間にキーがある
    Control,   // C1〜C4: 本体のコントロールで動かしている (キーは打てない)
};

// 行を始める。名前にマウスを乗せると help を出す (名前が列に収まらないときは名前も)。
// help が長い (is_long_help) ときは、名前の列の右端にヘルプマーク (?) を出し、そこにマウスを乗せても出す。
// 続けて値の部品を 1 つ置く (部品は行の残りの幅を使う)。キーの印が押されたら true
bool prop_row(const char* label, const char* help = nullptr, KeyMark mark = KeyMark::None, int control = 0);

// 直前の部品にマウスを乗せたときの説明 (1〜2 文)。使えない部品にも出る
void help(const char* text);
// ヘルプマーク (?)。直前の部品と同じ行の右に置き、マウスを乗せると text を出す (長い説明用。UI_GUIDE 3 章)
void help_mark(const char* text);
float help_mark_width();
// ヘルプマークを出す長さの説明か (吹き出しで kHelpMarkEm より長い)
bool is_long_help(const char* text);

//---------------------------------------------------------------------
//	値の部品 (prop_row の後に置く。id は "##名前" のように見えない名前)
//---------------------------------------------------------------------
// 見せる値の範囲 (lo < hi でなければ「無い」)
struct Range {
    float lo = 0.0f;
    float hi = 0.0f;
};
// 数値の見せ方。lo < hi なら範囲に収める。ratio: 見せる値 = 中の値 × ratio (割合を % で見せるとき 100)
struct Num {
    float speed = 1.0f;
    float lo = 0.0f;
    float hi = 0.0f;
    const char* fmt = "%.1f";
    const char* unit = nullptr;  // 欄の中の右に薄く出す単位 (px・°・%・秒)
    float ratio = 1.0f;
    // よく使う範囲 (見せる値)。その割合だけ欄を左から塗る。打てる範囲 lo〜hi とは別で、値は変えない。
    // 位置のように範囲の無い値・＋と−のある値には決めない (塗らない)。0〜100 % の値は、決めなくても塗る
    Range usual = {};

    // よく使う範囲を決めたもの: ui::Num{0.5f, 0.0f, 100000.0f, "%.1f", "px"}.use(0, 500)
    Num use(float a, float b) const {
        Num n = *this;
        n.usual = {a, b};
        return n;
    }
};
// ドラッグで変える・ダブルクリックか Ctrl+クリックで直接入力 (計算式も)・右クリックで初めの値 (reset、中の値) に戻す
Edit drag_number(const char* id, float* v, const Num& n, float reset);
Edit drag_int(const char* id, int* v, float speed, int lo, int hi, const char* unit, int reset, Range usual = {});
// 次に置く値の部品 (数値・一覧など) の右に、width だけ空ける (同じ行の右端に check を置くとき。check_width)
void reserve_right(float width);
// 次に置く値の部品 1 つを「複数の値」と出す (選んだ物で値が違うとき)。何かを打つ・選ぶ・動かすと、その値になる
// (今の値と同じ物を選んでも changed になる)。効く部品: drag_number・drag_int・combo・search_combo・begin_combo・check・color_edit・
// text_input・text_area・choice_grid。begin_combo は、並べる側でも「今の値と同じ物」を選べるようにする
void mixed(bool on);
// 部品を作る側: 「複数の値」と出すか (読むと下りる)・右に空ける幅 (reserve_right。読むと 0 に戻る)
bool take_mixed();
float take_reserve();
inline constexpr const char* kMixedText = "複数の値";
// 3 つの数値 (X・Y・Z)。欄の左端に軸の色の線を付ける。右クリックで 3 つとも初めの値に戻す。
// link を渡すと値の左にリンクのアイコン (押すとオン・オフ)。オンなら 1 つを変えるとほかの 2 つも同じ比率で動く
// (scene3d::scale_linked)。リンクのオン・オフも変更 (changed・finished) として返す
Edit drag_vec3(const char* id, float v[3], const Num& n, const float reset[3], bool* link = nullptr);
// 2 つの数値 (幅・高さ、最小・最大 など)
Edit drag_int2(const char* id, int v[2], float speed, int lo, int hi, const char* unit, const int reset[2]);
Edit drag_float2(const char* id, float v[2], const Num& n, const float reset[2]);

// 一覧から選ぶ (names の cur 番目)
Edit combo(const char* id, int* cur, const char* const* names, int count);
// 長い一覧から選ぶ (上の欄で絞り込む。フォントなど)。選んだら value を変えて changed・finished
Edit search_combo(const char* id, std::string* value, const std::vector<std::string>& list);
// 一覧から選ぶ (自分で項目を並べる。begin_combo が true なら中で menu_item を並べて end_combo)
bool begin_combo(const char* id, const char* preview);
bool begin_combo_width(const char* id, const char* preview, float width);  // 行の外 (道具の並び) で幅を決めて置く
void end_combo();
// 一覧・メニューの 1 項目。押されたら true
bool menu_item(const char* label, const char* help = nullptr, bool selected = false);
// ボタンで開くメニュー (open_menu で開き、begin_menu が true なら menu_item を並べて end_menu)
void open_menu(const char* id);
void open_menu_below(const char* id);  // 直前に置いたボタンの、すぐ下に開く
bool begin_menu(const char* id);
void end_menu();
// 設定の行 (prop_row) を並べるメニュー (width: 100% 表示の px)。中のボタンは、カードの中と同じ地に溶けない色
bool begin_panel_menu(const char* id, float width = kPopupWidth);
void end_panel_menu();
// オン・オフのスイッチ。値の列の右端に置く (同じ行の左に値の部品を置くときは、先に reserve_right(check_width()))
Edit check(const char* id, bool* v);
// 色 (sRGB の 0〜1)。16 進の欄と、右の四角 (押すと色を選ぶ窓)。右クリックで初めの値に戻す。中身は ui_color.cpp
Edit color_edit(const char* id, float rgb[3], const float reset[3]);
// グラデーションの見本の帯 (変えられない)。colors: 左から右へ、同じ間隔の色 (sRGB の 0〜1)
void gradient_bar(const char* id, const std::vector<ImVec4>& colors);
// 文字の入力
Edit text_input(const char* id, std::string* s);
// 複数行の文字の入力。Enter は改行、Ctrl+Enter か欄の外を押すと確定、Esc でやめる。高さは行の数に合わせる (kTextAreaMin〜Max 行)
Edit text_area(const char* id, std::string* s);
// 次に置く text_input・text_area に入力を移し、中の文字を全部選ぶ (見える所まで流す)
void focus_next_text();
// 値の列に文字を出す (変えられない値・ファイルの名前など。折り返す)
void value_text(const char* text);
// 変えられない数値の小さな表 (幅いっぱい。1 列目は名前で左、ほかは数値で右にそろえる)。details: 行にマウスを乗せたときの説明 (行の数だけ)
void value_table(const char* id, const std::vector<std::string>& headers, const std::vector<std::vector<std::string>>& rows,
                 const std::vector<std::string>& details);

//---------------------------------------------------------------------
//	行の外 (タイムライン・曲線の窓などの道具の並び) の部品
//---------------------------------------------------------------------
// 名前付きのオン・オフ (名前の右にスイッチ)
bool check_inline(const char* label, bool* v, const char* help = nullptr);
// 説明を 1 行で (並びの途中に置ける。printf と同じ書き方)
void note_inline(const char* fmt, ...) IM_FMTARGS(1);
// 注意を 1 行で (同じ高さ)
void warn_inline(const char* text);
float note_width(const char* text);  // その 2 つの文字の幅

//---------------------------------------------------------------------
//	一覧 (左のオブジェクト一覧)
//---------------------------------------------------------------------
// 一覧の行の高さ (kRowHeight から行の間を引いたもの。行の左右に並べる部品もこの高さにする)
float row_height();
// 種類のアイコンの付いた一覧の 1 行 (幅いっぱい)。押されたら true。直後に drag_source・drop_target・begin_item_menu を置ける
struct IconRow {
    Icon icon;
    ImU32 icon_color;
    bool selected = false;
    bool weak = false;            // 行を薄く (隠している物・検索に合わない親)
    const char* badge = nullptr;  // 名前の右の短い印 (名前が長ければ、その手前で切る)
    ImU32 badge_color = 0;
    const Icon* mark = nullptr;   // その右の小さな絵 (文字アニメがある、など)。マウスを乗せると mark_help
    const char* mark_help = nullptr;
    int buttons = 0;              // 右端に空ける row_button の数
};
bool icon_row(const char* label, const IconRow& row);
// 直前の icon_row の上 (右端の印も) にマウスがあるか、その行のボタン button を押している間。乗せたときだけ出すボタンに使う
bool row_hovered(const char* button);
// 直前の icon_row の右端から place 番目 (0 = 右端) の印のボタン。押されたら true
bool row_button(const char* id, int place, Icon icon, const char* help = nullptr);
// 直前の icon_row の名前の所に、名前を打つ欄を重ねる (icon_row には空の名前を渡す)
Edit row_rename_input(const char* id, std::string* text);
// 一覧の 1 行で、右端に sub を薄く出すもの (メッシュの一覧の、割り当てた質感など)。長い名前は切って吹き出しに出す
bool list_item_sub(const char* label, const char* sub, bool selected);
// 行の多い一覧の枠: max_rows 行までの高さで、それより多ければ中で流れる。見えている行だけ row(番号) を呼ぶ
void row_list(const char* id, int count, int max_rows, const std::function<void(int)>& row);
// 一覧の字下げ (ほかの行に属する行: 文字の下の文字アニメ・親の下の子など)
void begin_indent();
void end_indent();
// 行の左の開く・閉じる三角 (子のある行だけ描く。子の無い行も同じ幅を空けて名前の位置をそろえる)。
// 続けて行の中身を同じ行に置く。押されたら true
bool tree_toggle(const char* id, bool open, bool has_children);
// 直前の行をドラッグで運べるようにする。type: 運ぶ物の種類、payload: 中身 (id など)、label: ドラッグ中に出す名前
void drag_source(const char* type, const std::string& payload, const char* label);
// 直前の行に type の物が落とされたら true (payload に中身)。落とせる行はアクセント色の枠で示す
bool drop_target(const char* type, std::string* payload);
// 並べ替え (M2-15): type の物を運んでいる間、mn〜mx の行のどこに乗っているか。上の端・下の端 = その前・後ろ、
// into なら真ん中の半分 = 中へ。前・中は行の頭 (高さ head_h) だけで、その下は後ろ。落とされたら dropped = true (payload に中身)
enum class DropSpot { None, Before, Into, After };
DropSpot drop_spot(const char* id, const char* type, ImVec2 mn, ImVec2 mx, float head_h, bool into, std::string* payload,
                   bool* dropped);
// 入る場所の印: 行の間の線 (allowed が false なら、置けない所として注意の色) / 中へ入る行の枠
void drop_line(float x0, float x1, float y, bool allowed = true);
void drop_frame(ImVec2 mn, ImVec2 mx);
// type の物を運んでいる間、マウスが今の窓の上下の端に近ければ、窓をスクロールする
void drag_scroll(const char* type);
// type の物をドラッグしている間だけ出る、何も無い所へ落とすための行 (hint を薄く出す)。落とされたら true
bool drop_space(const char* id, const char* type, const char* hint, std::string* payload);
// 行の三角・印 1 つ分の幅
float icon_width();
// 視点のライトの印 (太陽の形: 丸と光の線)。r: 半径 (px)
void light_glyph(ImDrawList* dl, ImVec2 center, float r, ImU32 col, float line, bool filled);
// 視点のカメラの印 (箱と右のレンズ。M2-1)。r: 半分の幅 (px)。
// filled: 描画カメラ (塗る)
void camera_glyph(ImDrawList* dl, ImVec2 center, float r, ImU32 col, float line, bool filled);
// 窓の何も無い所の右クリックのメニュー (begin_area_menu が true なら command・begin_submenu を並べて end_menu)
bool begin_area_menu(const char* id);
// メニューの中の入れ子のメニュー (true なら中に command を並べて end_submenu)
bool begin_submenu(const char* label, bool enabled = true);
void end_submenu();
// 直前の行の右クリックのメニュー (begin_item_menu が true なら command を並べて end_menu)
bool begin_item_menu(const char* id);
// メニューの操作 1 つ (右に近道のキーを薄く出す。使えなければ薄くして help に理由)。押されたら true
bool command(const char* label, const char* shortcut = nullptr, const char* help = nullptr, bool enabled = true);
// メニューの中の、どれか 1 つを選ぶ項目 (checked なら左に印)。押されたら true
bool command_check(const char* label, bool checked, const char* help = nullptr, bool enabled = true);
// メニューの中の区切り線
void menu_separator();

//---------------------------------------------------------------------
//	浮かべる窓と、何も無い画面 (M2-72。ui_window.cpp)
//---------------------------------------------------------------------
// 浮かべる窓の枠: 題の行 (アイコン・名前・何を編集しているか・(?)・右端に ×) と、その下に中身。題の行と空いた所をドラッグで動かす。
// いつもエディタの中に収まるように、大きさを縮め、場所を寄せる (エディタの大きさか拡大率が変わったときも)
struct WindowFrame {
    Icon icon;
    const char* title = "";      // 窓の名前 (画面に 1 つだけ)
    const char* sub = nullptr;   // 名前の右に薄く (何を編集しているか)
    const char* help = nullptr;  // その右の (?) に出す、操作の説明
    float width = 0.0f, height = 0.0f;          // 初めの大きさ (100% 表示の px)
    float min_width = 0.0f, min_height = 0.0f;  // 角のドラッグで変えられる、一番小さい大きさ。0 なら変えられず、真ん中に開く
    float list = 0.0f;           // 左に暗い列を敷く幅 (設定の分類など)。中身の余白は付けないので、begin_strip などで敷く
};
// true なら中身を置いて end_window。× を押すと *open を false にする
bool begin_window(const WindowFrame& frame, bool* open);
void end_window();
// 何も無い区画 (空の一覧・見つからないとき・何も選んでいないエディタ) の真ん中に出す案内: 大きなアイコン・見出し・説明
void empty_state(Icon icon, const char* title, const char* text);

//---------------------------------------------------------------------
//	探す欄と、絵の並ぶメニュー (M2-65。ui_list.cpp)
//---------------------------------------------------------------------
// 探す欄 (左に虫めがね)。打ってあれば右端に ×。Esc でも消す。幅 width (今の画面の px)。文字が変わったら true。
// keep: 開いている間、いつでも打てるようにしておく (メニューの中の欄)
bool search_input(const char* id, std::string* text, const char* hint, float width, bool keep = false);
// 押してほしいボタン (アクセント色で塗る。1 つの区画に 1 つだけ)。マウスを乗せると説明とショートカットキー
bool primary_button(const char* id, Icon icon, const char* label, const char* help = nullptr, const char* shortcut = nullptr);
float primary_button_width(const char* label);

// 場所と大きさ (今の画面の px) を決めて開くメニュー。画面からはみ出さないように寄せる・縮める。
// 中の部品への矢印での移動は切ってある (take_menu_keys で、自分で動かす)
bool begin_sized_menu(const char* id, ImVec2 pos, ImVec2 size);
// メニューの間、矢印・Tab・Enter・Esc を探す欄に渡さず、ここで受け取る。探す欄より前に呼ぶ
struct MenuKeys {
    int dx = 0, dy = 0;  // 矢印
    int tab = 0;         // Tab = 1、Shift+Tab = -1
    bool enter = false, escape = false;
};
MenuKeys take_menu_keys();
void close_menu();
// メニューの 1 マス (絵の下に名前) と、横に並べる 1 つ (絵の右に名前)
struct MenuCell {
    Icon icon;
    ImU32 icon_color;
    const char* name;  // 改行を入れると 2 行 (マスだけ)
    const char* help = nullptr;
    bool selected = false;
    bool enabled = true;
    ImTextureID image{};  // 絵の代わりの小さな画像 (マスだけ)
};
bool menu_cell(const char* id, const MenuCell& cell, ImVec2 size);
bool menu_chip(const char* id, const MenuCell& cell, float width);
float menu_chip_width(const char* name);
// 種類を選んで足すメニュー (右の設定の「追加」。M2-68)。右上の角の場所 (今の画面の px) を決めて開く。幅は kPopupWidth。
// true なら menu_entry・begin_entry_submenu を並べて end_menu
bool begin_entry_menu(const char* id, ImVec2 right_top);
// その 1 項目: アイコン・名前・下に 1 行の説明 (note が null なら名前だけ)。使えないときは enabled を false にして、note に短い理由を書く
struct MenuEntry {
    Icon icon;
    ImU32 icon_color;
    const char* name;
    const char* note = nullptr;
    const char* help = nullptr;  // マウスを乗せたときの説明
    bool enabled = true;
};
bool menu_entry(const char* id, const MenuEntry& entry);
// 同じ見た目の、入れ子のメニュー (true なら中に menu_entry を並べて end_submenu)
bool begin_entry_submenu(const char* id, const MenuEntry& entry);
// 直前の部品の上でマウスを動かした (キーボードで選んでいる所を、マウスに合わせる)
bool item_pointed();
// 直前の部品が見えるように、窓を流す
void keep_item_visible();

//---------------------------------------------------------------------
//	ショートカットキーの割り当て (エディタの設定。M2-70。ui_keys.cpp)
//---------------------------------------------------------------------
using KeyCaps = std::vector<std::string>;  // キーの札 (「Ctrl」「D」)
// 一覧のまとまりの題 (太字。右に sub を薄く)。line: 上に区切りの線、weak: 名前も薄く (使えないまとまり)
void list_heading(const char* name, const char* sub = nullptr, bool line = true, bool weak = false);
// キーを待っている欄 (アクセント色の枠)。text: 押しているキー (空なら「キーを押してください」)
void key_field(const char* id, const char* text);
float key_field_width(const char* text);
// 命令の 1 行: 変えた印 (青い点)・アイコン・名前・薄い補足・右端にキーの札 (2 つまで)。1 つだけなら、乗せたときに「＋」を出す
struct KeyRow {
    const char* name = "";
    const char* note = "";        // 初めのキー・効く場所
    const Icon* icon = nullptr;
    bool changed = false;
    const KeyCaps* keys[2] = {};  // null か空なら無し
    int waiting = -1;             // キーを待っている欄 (0 か 1)。そこを key_field にして、行を明るくする
    const char* caught = "";      // その欄に出す文字
    bool joined = false;          // 下に key_answers を続ける (下地をつなげる)
};
struct KeyRowResult {
    int pressed = -1;   // 押された欄 (「＋」は空いている欄、名前の所は 0)
    bool menu = false;  // 右クリックされた
};
KeyRowResult key_row(const char* id, const KeyRow& row);
// key_row の下に続ける注意: 文と、答えのボタン (使える初めの 1 つをアクセント色で塗る)。押された番号か -1
struct KeyAnswer {
    const char* name;
    const char* help = nullptr;
    bool enabled = true;
};
int key_answers(const char* text, const KeyAnswer* answers, int count);

//---------------------------------------------------------------------
//	プリセットの参照先 (エディタの設定。M2-71。ui_places.cpp)
//---------------------------------------------------------------------
// 参照先の 1 行 (カードの形): つまみ・アイコン・場所・その下に様子・右に 保存先か読むだけ・スイッチ・場所を開く
struct PlaceRow {
    bool folder = true;
    const char* path = "";
    const char* note = "";   // 下の行 (件数など)
    bool warn = false;       // それを注意の色に
    bool busy = false;       // 読んでいる途中 (下に動く線)
    bool on = true;
    bool weak = false;       // 場所を薄く (見つからない・オフ)
    bool save = false;       // 保存先 (青い札)。でなければ「読むだけ」
    bool selected = false;
    const char* drag_type = nullptr;  // つまみをドラッグして運ぶ物の種類。null なら動かせない (つまみを出さない)
    std::string drag_payload;
};
struct PlaceRowResult {
    bool pressed = false;
    bool menu = false;     // 右クリックされた
    bool toggled = false;  // スイッチが押された
    bool opened = false;   // 「場所を開く」が押された
    ImVec2 mn, mx;
};
PlaceRowResult place_row(const char* id, const PlaceRow& row);

//---------------------------------------------------------------------
//	質感の窓 (M1-3): 区画のタブ・サムネイルの格子・画像
//---------------------------------------------------------------------
// 区画のタブ (下の区画の「タイムライン」「質感」)。見た目は segmented と同じで、幅は名前に合わせる。押されたら true
bool tab(const char* label, bool active, const char* help = nullptr);
// 画像を正方形 size px で描く (サムネイル・プレビュー)。tex が 0 なら描いている途中として灰色の丸
void image(ImTextureID tex, float size);
// 格子の 1 マス: 画像の下に名前、名前の右に sub を薄く (使用中の数)。selected はアクセント色の枠。押されたら true。
// 直後に drag_source・drop_target・begin_item_menu を置ける (直前の部品はマス全体)
bool thumbnail_cell(const char* id, ImTextureID tex, float size, const char* name, const char* sub, bool selected);
// 正方形でない画像 (環境の HDRI は横長) の 1 マス。help_text があれば、切れた名前の代わりに吹き出しへ出す
bool thumbnail_cell(const char* id, ImTextureID tex, ImVec2 size, const char* name, const char* sub, bool selected,
                    const char* help_text = nullptr);
// 格子の 1 マスの大きさ (画像 size px の下に名前の行)
ImVec2 thumbnail_cell_size(float size);
ImVec2 thumbnail_cell_size(ImVec2 size);
// 幅いっぱいの格子を始める・終わる (中に thumbnail_cell を並べる)。height を超えたら縦に流れる
void begin_thumbnail_grid(const char* id, float height);
void end_thumbnail_grid();
// マスの格子 (今の窓の中に、今の場所から並べる)。見えている行のマスだけを作るので、何千個あっても重くならない (M2-71)
class CellGrid {
public:
    // cell: 1 マスの大きさ (今の画面の px)、gap: 横の間、columns: 1 段の数。0 なら横 1 列に並べる (低い窓で横に流すとき)
    // row_gap: 段の間 (負なら、ふつうの行の間)
    CellGrid(ImVec2 cell, float gap, int columns, float row_gap = -1.0f);
    ~CellGrid() { close(); }
    CellGrid(const CellGrid&) = delete;
    CellGrid& operator=(const CellGrid&) = delete;
    // count 個を続きに並べる。cell(番号) は、マスを 1 つ置く (PushID は済んでいる)。keep: 見えていなくても作る番号 (名前を打っているマス
    // など。無ければ -1)。reveal: それが見える所まで流す
    void cells(int count, const std::function<void(int)>& cell, int keep = -1, bool reveal = false);
    // まとまりの題 (参照先など) を置き、次のマスを新しい段から並べる。横 1 列なら、題も 1 つのマスにする
    void heading(const char* name, const std::string& sub, bool weak = false);
    bool empty() const { return count_ == 0; }

private:
    void close();  // ここまでの大きさを窓に知らせ、続きを次の段の頭からにする
    ImVec2 at(int index) const;
    ImVec2 cell_, origin_;
    float gap_, row_gap_, x_ = 0.0f;  // x_: 横 1 列のときの、次のマスの場所
    int columns_, n_ = 0, count_ = 0, sections_ = 0;
};
// 画像の小さなボタン (質感の枠の行の左のサムネイル。高さは入力欄と同じ)。押されたら true
bool image_button(const char* id, ImTextureID tex, const char* help = nullptr);
// 画像の無いスロットの小さなボタン (＋。押すと画像を選ぶ)。大きさは image_button と同じ
bool add_image_button(const char* id, const char* help = nullptr);
// 名前を変える欄 (出した初めのフレームで入力を始める)。Enter・ほかをクリックで finished。
// Esc なら元の文字に戻して finished (changed は false)
Edit rename_input(const char* id, std::string* s, float width);
// type の物をドラッグして直前の部品の上にある間、中身を返す (落とす前から。落とす先を明るく見せるため)。
// dropped: その上で離した
struct DropPeek {
    bool hovering = false;
    bool dropped = false;
};
DropPeek drop_peek(const char* type, std::string* payload);
// 行の外 (道具の並び) の数値。幅を決めて置く
Edit drag_number_width(const char* id, float* v, const Num& n, float reset, float width);

//---------------------------------------------------------------------
//	まとまり・ボタン・文
//---------------------------------------------------------------------
// 折りたためる見出し (太字と、上の線)。よく使うものは開いて、細かい設定は「詳細」として閉じておく。
// summary: 閉じているときに右へ薄く出す、中身の要点 (縁取り「1本」、影「落とす・受ける」など。短く)
bool section(const char* title, bool default_open = true, const std::string& summary = {});
// ここから置く見出しの開閉を memory に覚える (鍵は「place/見出し」。初めの状態と同じなら入れない)。memory が null なら覚えない。
// 物ごとに変わる見出し (番号や名前の付くもの。PushID の中か、題に ### がある) は入れず、窓が開いている間だけ覚える
void remember_sections(std::map<std::string, bool>* memory, const char* place = "");
// 次に置く見出しを開く / 今の場所が窓の上に来るまで流す (ほかの区画から、その中身を見せるとき)
void open_next_section();
void scroll_here();

// 形を選ぶ部品: 絵と名前のボタンを、幅いっぱいの格子に columns 列で並べて 1 つ選ぶ。
// draw: 絵を描く (index = items の番号、c = 絵の真ん中、size = 1 辺、col = 線の色)
struct Choice {
    const char* name;
    int value;
};
using ChoiceDraw = std::function<void(ImDrawList* dl, int index, ImVec2 c, float size, ImU32 col)>;
Edit choice_grid(const char* id, int* value, const Choice* items, int count, int columns, const ChoiceDraw& draw, const char* help = nullptr);

// 絵の見本から 1 つを選ぶ部品 (プレビューの背景など): 幅いっぱいに columns 列で並べる。絵の高さは幅の kPictureRatio 倍。
// names: 絵の下に名前も出す (出さないときは、マウスを乗せると出る)。draw: 絵を四角 mn〜mx に描く (index = items の番号)
using PictureDraw = std::function<void(ImDrawList* dl, int index, ImVec2 mn, ImVec2 mx)>;
Edit picture_grid(const char* id, int* value, const Choice* items, int count, int columns, bool names, const PictureDraw& draw);
// 色見本を並べて 1 つを選ぶ (色は 0xRRGGBB)。最後に「+」を置き、押すと color_edit と同じ、色を選ぶ窓を開く。selected: 今の色 (-1 なら選んでいない)。
// 入りきらなければ次の行へ送る
struct Swatches {
    int pressed = -1;     // 押した見本
    bool opened = false;  // 「+」の窓を開いた
    Edit edit;            // 窓で *made を変えた
};
Swatches color_swatches(const char* id, const std::uint32_t* colors, int count, int selected, std::uint32_t* made);
// 行の外に置く小さな題 (右に sub を薄く)
void caption(const char* name, const char* sub = nullptr, const char* help = nullptr);
// 視点の絵の上に重ねる道具の箱 (場所と大きさは今の画面の px。back: 下地。0 なら無し)。後ろの視点には、箱の上のマウスが届かない
void begin_overlay(const char* id, ImVec2 pos, ImVec2 size, ImU32 back = 0);
void end_overlay();
// 視点の下に重ねる、時間のかかる作業の箱 (M2-78): 題と右に残り時間・進み具合の棒・説明・ボタン。
// ふつうは説明とボタンが横に並ぶ。ask: 続け方を選んでもらう (説明は折り返し、ボタンはその下。使える初めの 1 つをアクセント色で塗る)
struct TaskButton {
    const char* name;
    const char* help = nullptr;
    bool enabled = true;
};
struct TaskBox {
    const char* title = "";
    const char* right = "";  // 題の右端に薄く
    float progress = -1.0f;  // 0〜1。負なら棒を出さない
    const char* text = "";
    const TaskButton* buttons = nullptr;
    int button_count = 0;
    bool ask = false;
};
ImVec2 task_box_size(const TaskBox& box, float width);  // 幅 width (今の画面の px) のときの大きさ
int task_box(const char* id, const TaskBox& box, ImVec2 pos, ImVec2 size);  // size: task_box_size の答え。押されたボタンの番号か -1

// アイコンのボタン。マウスを乗せると名前とショートカットキー (右に薄く)、その下に説明を出す。
// size: 1 辺 (100% 表示の px。0 なら kIconButton)。使えないときは begin_disabled で薄くし、理由を help に書く。押されたら true
enum class ButtonLook {
    Plain,  // 押すだけ
    On,     // オンにしてある (スナップなど。青い下地に青い絵)
    Tool,   // 使っている道具 (アクセント色で塗る。並びの中で 1 つだけ)
    Primary,  // 押してほしいボタン (アクセント色で塗る。1 つの区画に 1 つだけ。「再生」)
};
bool icon_button(const char* id, Icon icon, const char* name, const char* shortcut = nullptr, ButtonLook look = ButtonLook::Plain,
                 const char* help = nullptr, float size = 0.0f);
// 横に並べて 1 つを選ぶボタン (作業の切り替え・プレビューの品質のまとめ)。幅 width px (今の画面の px) を等分する。
// cur: 選んでいる番号 (どれでもなければ -1)。押されたら true (同じものを押しても true)。
// grooved: 後ろに溝を敷く (同じ行に続けて置くとき、どこまでが 1 組か分かるように)
struct SegmentItem {
    const char* name;
    const char* shortcut = nullptr;
    const char* help = nullptr;
};
bool segmented(const char* id, int* cur, const SegmentItem* items, int count, float width, bool grooved = false);
// 押すとメニューを開くボタン (名前の右に ⌄)。幅 width (今の画面の px)。長い名前は切る。押されたら true
bool menu_button(const char* id, const char* text, float width, const char* name, const char* shortcut = nullptr, const char* help = nullptr);
float menu_button_width(const char* text);
// 窓の左に縦に並べる分類の 1 行 (アイコンと名前、または名前だけ)。押されたら true
bool nav_item(Icon icon, const char* label, bool selected);
bool nav_item(const char* label, bool selected);
// 縦のタブ (アイコンだけを縦に並べる)。マウスを乗せると名前とショートカットキーを出す。cur (items の番号) が変わったら true。
// 物をドラッグしたまま乗せておくと、そのタブに替わる (質感を枠へ落とすとき)。size: 1 つの大きさ (今の画面の px。0 なら kIconButton)
struct TabItem {
    Icon icon;
    const char* name;
    const char* shortcut = nullptr;
};
bool vertical_tabs(const char* id, int* cur, const TabItem* items, int count, float size = 0.0f);

// 区画の中を分ける四角 (流れる棒は無い。大きさは今の画面の px、0 なら残り全部)。縦のタブの列など。padded: まわりに余白を空ける
void begin_strip(const char* id, ImVec2 size, ImU32 back, bool padded = false);
void end_strip();
// begin_strip の中に縦に並べる: 上に動かない 1 行 (title_row)、その下に縦に流れる中身
void begin_title_area();
void end_title_area();
void begin_scroll_body(const char* id);
void end_scroll_body();
// 右の設定の一番上の行: アイコン・名前 (見出しの書体)・右端に薄く種類。名前が長ければ切る
struct TitleRow {
    Icon icon;
    ImU32 icon_color = color::text_weak;
    const char* name = "";
    const char* kind = "";
    const char* name_help = nullptr;  // 名前にマウスを乗せたときの説明
    const char* mark_help = nullptr;  // 右端に (?) を置き、そこに出す長い説明
    std::string* rename = nullptr;    // 名前の所に、名前を打つ欄を重ねる
    float reserve = 0.0f;             // 右端に空けておく幅 (今の画面の px。呼ぶ側がボタンを置く)
};
struct TitleResult {
    bool double_clicked = false;  // 名前の行がダブルクリックされた
    Edit rename;                  // 名前を打つ欄 (rename_input と同じ)
};
TitleResult title_row(const char* id, const TitleRow& row);

// オンとオフのまとめの 1 行: 名前を押すと詳しい設定へ移り、右端のスイッチでその場で切り替える。スイッチの左に今の値を薄く出す
struct SwitchRow {
    bool opened = false;  // 名前が押された
    Edit toggled;         // on が変わった
};
SwitchRow switch_row(const char* name, const char* value, bool* on, const char* help = nullptr);

// カード: 1 つの物の設定をまとめて縦に積む枠 (モディファイア・文字アニメの 1 段)。頭の行に 開閉・アイコン・名前・目・つまみ を並べる。
// 並べ替え・右クリックのメニュー・選ぶ操作まで付いたものは editor_cards.cpp の draw_cards。
//   const ui::CardHead head = ui::begin_card(id, card);
//   if (head.open) { 項目 }
//   const ui::CardBox box = ui::end_card();
struct Card {
    const char* name = "";
    const char* sub = nullptr;      // 名前の右に薄く (組み合わせる形の名前など)。入りきらなければ切って、吹き出しに出す
    Icon icon = Icon::Modifier;
    ImU32 icon_color = color::text_weak;
    const bool* enabled = nullptr;  // オンとオフの目 (オフなら名前も薄く)。null なら目を出さない
    const char* eye_help = nullptr;  // 目の説明 (オフにするとどうなるか)
    bool selected = false;          // 選んでいる (アクセント色の枠。Delete で消す相手)
    const char* drag_type = nullptr;  // つまみをドラッグして運ぶ物の種類 (drop_spot の type)。null ならつまみを出さない
    std::string drag_payload;
    std::string drag_label;  // 運んでいる間、マウスの横に出す文字
    bool default_open = true;
    bool reveal = false;  // 開いて、見える所まで流す (次のフレームで動くので、呼ぶ側で描き直しを頼む)
};
struct CardHead {
    bool open = false;     // 中の項目を出す
    bool toggled = false;  // 目が押された (呼ぶ側で enabled を反転する)
    bool menu = false;     // 頭の行 (目・つまみの上も) が右クリックされた
};
struct CardBox {
    ImVec2 mn, mx;  // カード全体の四角
};
CardHead begin_card(const char* id, const Card& card);
CardBox end_card();
// ボタン (名前は短く体言止め: 「再生」「追加」「カメラの注視点へ」)。help はマウスを乗せたときの説明
bool button(const char* label, const char* help = nullptr);
// 押してほしいボタン (アクセント色で塗る。アイコン付きは primary_button)
bool accent_button(const char* label, const char* help = nullptr);
// 前の部品と同じ行に続ける。幅 next_width の部品が入らなければ次の行へ折り返す (道具の並びが窓の幅を超えるとき)。
// spacing: 前の部品との間 (負なら既定)
void same_line_or_wrap(float next_width, float spacing = -1.0f);
// ボタン・スイッチの幅 (名前の分も。check_width() はスイッチだけ)
float button_width(const char* label);
float check_width(const char* label = "");
// 次に置く button の幅で same_line_or_wrap
void same_line_button(const char* next_label);
bool small_button(const char* label, const char* help = nullptr);
// 説明 (薄い色・小さい文字、折り返す)
void note(const char* text);
// 注意・エラー (折り返す)
void warn(const char* text);
void error(const char* text);
// 使えない部品の始まり・終わり (消さずに薄くする。理由は help に書く)
void begin_disabled(bool disabled);
void end_disabled();

// 区画の境目のつまみ (ふだんは見えない帯。マウスを乗せると線を出す)。隣の区画の上に重ねるので、区画より後に置く。
// vertical = 縦の境目 (左右に動かす)。pos・size: つかめる帯 (画面の座標)、edge: 境目の場所 (縦なら x、横なら y)。
// ドラッグしている間 true を返し、edge をマウスの場所に合わせる
bool splitter(const char* id, bool vertical, ImVec2 pos, ImVec2 size, float* edge);

//---------------------------------------------------------------------
//	描く
//---------------------------------------------------------------------
// 今のフレームに、動いている途中の部品 (スイッチの丸) がある。エディタは入力が来るまで描かないので、true の間は描き続ける
bool animating();
void keep_animating();  // このフレームに、動いている部品がある (部品の中から呼ぶ)
// 説明のある部品の上にマウスがあり、吹き出しがまだ出ていない。ImGui は待ち時間を描いたフレームで数えるので、true の間は描き続ける (M2-77)
bool tooltip_waiting();
// mn〜mx に入らない分を「…」にした文字 (1 行)。描く命令を分けないので、欄や行ごとに使ってよい (PushClipRect は命令が増える)
void clipped_text(ImDrawList* dl, ImVec2 mn, ImVec2 mx, ImVec2 pos, ImU32 col, const char* text, const char* end = nullptr);
// ◇ (filled なら ◆)
void draw_diamond(ImDrawList* dl, ImVec2 c, float r, ImU32 col, bool filled);
// 横の破線 (x0 から x1 まで。線 dash とすき間 gap を繰り返す。見えない所は描かない)
void draw_dashed_hline(ImDrawList* dl, float x0, float x1, float y, float dash, float gap, ImU32 col, float thickness);
// 極座標のグラフ (配光曲線。M2-23)。幅いっぱいに置く。main・sub: 真下からの角度 (-π〜π。正 = 右) → 0〜1
void polar_plot(const char* id, const std::function<float(float)>& main, const std::function<float(float)>& sub);

}  // namespace scene3d::plugin::ui
