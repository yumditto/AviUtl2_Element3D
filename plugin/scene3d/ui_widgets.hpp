#pragma once
// 3Dシーン エディタの共通部品 (docs/UI_GUIDE.md の「3. 部品は共通の関数で作る」)
//
// 右の設定の 1 行 = prop_row (左: キーの印 + 名前、幅は全画面で同じ) + 値の部品 (数値・選択・スイッチなど)。
//   if (ui::prop_row("画角", "大きくすると広角", mark)) { キーを打つ・消す }
//   ui::Edit e = ui::drag_number("##画角", &fov, {0.1f, 1.0f, 170.0f, "%.1f", "°"}, 40.0f);
// 値の部品は、値が変わったか (changed) と、変え終わったか (finished: ドラッグを離した・選んだ) を返す。
// 色・余白・大きさは ui_theme.hpp の値だけを使う。ImGui を直接呼ばず、足りない部品はここに足す。
#include <functional>
#include <string>
#include <vector>

#include "imgui.h"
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
// ヘルプマークを出す長さの説明か (吹き出しで kHelpMarkEm より長い)
bool is_long_help(const char* text);

//---------------------------------------------------------------------
//	値の部品 (prop_row の後に置く。id は "##名前" のように見えない名前)
//---------------------------------------------------------------------
// 数値の見せ方。lo < hi なら範囲に収める。ratio: 見せる値 = 中の値 × ratio (割合を % で見せるとき 100)
struct Num {
    float speed = 1.0f;
    float lo = 0.0f;
    float hi = 0.0f;
    const char* fmt = "%.1f";
    const char* unit = nullptr;  // 右に薄く出す単位 (px・°・%・秒)
    float ratio = 1.0f;
};
// ドラッグで変える・ダブルクリックで直接入力・右クリックで初めの値 (reset、中の値) に戻す
Edit drag_number(const char* id, float* v, const Num& n, float reset);
Edit drag_int(const char* id, int* v, float speed, int lo, int hi, const char* unit, int reset);
// 3 つの数値 (X・Y・Z)。右クリックで 3 つとも初めの値に戻す。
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
bool begin_menu(const char* id);
// 設定の行 (prop_row) を並べるメニュー (幅は kPopupWidth)
bool begin_panel_menu(const char* id);
void end_menu();
// オン・オフ
Edit check(const char* id, bool* v);
// 色 (sRGB の 0〜1)。右の四角を押すと色を選ぶ窓。右クリックで初めの値に戻す
Edit color_edit(const char* id, float rgb[3], const float reset[3]);
// 文字の入力
Edit text_input(const char* id, std::string* s);
// 値の列に文字を出す (変えられない値・ファイルの名前など。折り返す)
void value_text(const char* text);
// 変えられない数値の小さな表 (幅いっぱい。1 列目は名前で左、ほかは数値で右にそろえる)。details: 行にマウスを乗せたときの説明 (行の数だけ)
void value_table(const char* id, const std::vector<std::string>& headers, const std::vector<std::vector<std::string>>& rows,
                 const std::vector<std::string>& details);

//---------------------------------------------------------------------
//	行の外 (タイムライン・曲線の窓などの道具の並び) の部品
//---------------------------------------------------------------------
// 名前付きのオン・オフ (名前は右)
bool check_inline(const char* label, bool* v, const char* help = nullptr);
// 矢印のボタン (前へ・次へ)
bool arrow_button(const char* id, ImGuiDir dir);
// いくつかから 1 つを選ぶ丸
bool radio(const char* label, bool active);
// 説明を 1 行で (並びの途中に置ける。printf と同じ書き方)
void note_inline(const char* fmt, ...) IM_FMTARGS(1);

//---------------------------------------------------------------------
//	一覧 (左のオブジェクト一覧)
//---------------------------------------------------------------------
// 一覧の行の高さ (kRowHeight から行の間を引いたもの。行の左右に並べる部品もこの高さにする)
float row_height();
// 一覧の 1 行。right_space: 行の右に残す幅 (後に icon_toggle を並べる分)。押されたら true
// badge: 行の右の端に出す短い印 (名前が長ければ、その手前で切る)
bool list_item(const char* label, bool selected, float right_space = 0.0f, const char* badge = nullptr, ImU32 badge_color = 0);
// 一覧の 1 行で、右端に sub を薄く出すもの (メッシュの一覧の、割り当てた質感など)。長い名前は切って吹き出しに出す
bool list_item_sub(const char* label, const char* sub, bool selected);
// 行の多い一覧の枠: max_rows 行までの高さで、それより多ければ中で流れる。見えている行だけ row(番号) を呼ぶ
void row_list(const char* id, int count, int max_rows, const std::function<void(int)>& row);
// 一覧の字下げ (ほかの行に属する行: 文字の下の文字アニメ・親の下の子など)
void begin_indent();
void end_indent();
// 行の左の開く・閉じる三角 (子のある行だけ描く。子の無い行も同じ幅を空けて名前の位置をそろえる)。
// 続けて list_item を同じ行に置く。押されたら true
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
// 入る場所の印: 行の間の線 / 中へ入る行の枠 (どちらもアクセント色)
void drop_line(float x0, float x1, float y);
void drop_frame(ImVec2 mn, ImVec2 mx);
// type の物を運んでいる間、マウスが今の窓の上下の端に近ければ、窓をスクロールする
void drag_scroll(const char* type);
// type の物をドラッグしている間だけ出る、何も無い所へ落とすための行 (hint を薄く出す)。落とされたら true
bool drop_space(const char* id, const char* type, const char* hint, std::string* payload);
// 一覧の行の右に並べる小さな印
enum class Icon {
    Visible,  // 目 (表示する・隠す)
    Lock,     // 錠 (ロックする・外す)
};
// 印のボタン。on: 目が開いている・錠が閉じている。押されたら true
bool icon_toggle(const char* id, Icon icon, bool on, const char* help = nullptr);
// 印 1 つ分の幅 (right_space を決めるため)
float icon_width();
// 一覧の上に並べる追加のアイコン
// Extrude* = 押し出しの 2D の形 (S6-1。scene3d::ProfileKind と同じ並び)、Revolve = 回転体 (S6-3)、Sweep = スイープ (S6-4)
enum class ToolIcon { Box, Sphere, Cylinder, Cone, Plane, Torus, Text, Light, Model,
                      ExtrudeRectangle, ExtrudeEllipse, ExtrudePolygon, ExtrudeStar, ExtrudeHeart, ExtrudePath, Revolve, Sweep,
                      Camera, Gem, Quartz, Cloud, Motes };
// ライトの印 (太陽の形: 丸と光の線)。一覧の上のアイコンと視点のライトの印で共通。r: 半径 (px)
void light_glyph(ImDrawList* dl, ImVec2 center, float r, ImU32 col, float line, bool filled);
// カメラの印 (箱と右のレンズ)。一覧の上のアイコンと視点のカメラの印で共通 (M2-1)。r: 半分の幅 (px)。
// filled: 描画カメラ (塗る)
void camera_glyph(ImDrawList* dl, ImVec2 center, float r, ImU32 col, float line, bool filled);
// アイコンのボタン (前のボタンと同じ行に並べるときは same_line。幅が足りなければ次の行へ折り返す)。押したボタン: 0 なし・1 左・2 右
int tool_icon(const char* id, ToolIcon icon, const char* help = nullptr, bool enabled = true, bool same_line = false);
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
//	質感の窓 (M1-3): 区画のタブ・サムネイルの格子・画像
//---------------------------------------------------------------------
// 区画のタブ (下の区画の「タイムライン」「質感」)。選んでいるものは文字を明るくしてアクセント色の下線。押されたら true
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
// 右の設定の一番上の、種類と名前 (何を設定しているか。種類は薄く、名前は見出しの書体)。sub は名前の右に薄く
void title(const char* kind, const char* name, const char* sub = nullptr);
// 行の外 (道具の並び) の数値。幅を決めて置く
Edit drag_number_width(const char* id, float* v, const Num& n, float reset, float width);

//---------------------------------------------------------------------
//	まとまり・ボタン・文
//---------------------------------------------------------------------
// 折りたためる見出し (太字)。よく使うものは開いて、細かい設定は「詳細」として閉じておく
bool section(const char* title, bool default_open = true);
// ボタン (名前は短く体言止め: 「再生」「追加」「カメラの注視点へ」)。help はマウスを乗せたときの説明
bool button(const char* label, const char* help = nullptr);
// 前の部品と同じ行に続ける。幅 next_width の部品が入らなければ次の行へ折り返す (道具の並びが窓の幅を超えるとき)。
// spacing: 前の部品との間 (負なら既定)
void same_line_or_wrap(float next_width, float spacing = -1.0f);
// 次に置く button の幅で same_line_or_wrap
void same_line_button(const char* next_label);
// 次に置く radio・check_inline の幅で same_line_or_wrap
void same_line_check(const char* next_label, float spacing = -1.0f);
bool small_button(const char* label, const char* help = nullptr);
// 説明 (薄い色・小さい文字、折り返す)
void note(const char* text);
// 注意・エラー (折り返す)
void warn(const char* text);
void error(const char* text);
// 使えない部品の始まり・終わり (消さずに薄くする。理由は help に書く)
void begin_disabled(bool disabled);
void end_disabled();

// 区画の境目のつまみ (ふだんは見えない帯。マウスを乗せると線を出す)。ドラッグした量 (px) を返す。
// vertical = 縦の境目 (左右に動かす)
float splitter(const char* id, bool vertical, ImVec2 size);

//---------------------------------------------------------------------
//	描く
//---------------------------------------------------------------------
// ◇ (filled なら ◆)
void draw_diamond(ImDrawList* dl, ImVec2 c, float r, ImU32 col, bool filled);
// 横の破線 (x0 から x1 まで。線 dash とすき間 gap を繰り返す。見えない所は描かない)
void draw_dashed_hline(ImDrawList* dl, float x0, float x1, float y, float dash, float gap, ImU32 col, float thickness);
// 極座標のグラフ (配光曲線。M2-23)。幅いっぱいに置く。main・sub: 真下からの角度 (-π〜π。正 = 右) → 0〜1
void polar_plot(const char* id, const std::function<float(float)>& main, const std::function<float(float)>& sub);

}  // namespace scene3d::plugin::ui
