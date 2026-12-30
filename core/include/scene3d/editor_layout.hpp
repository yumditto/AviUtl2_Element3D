#pragma once
// 3Dシーン core: エディタの画面の割り付けと、覚えておく区画の状態 (M2-64。docs/m3-ui.md の「PR 3」)
//
// 窓の大きさと、覚えている区画の大きさから、各区画の四角を決める。ImGui には頼らない。
// 値はどれも 100% 表示の px。拡大率を掛けるのは画面の側 (大きさの決まりは plugin の ui_theme.hpp)
#include <array>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/inspector_tabs.hpp"

namespace scene3d {

struct PanelRect {
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
};

// 境目のドラッグで変えられる大きさ
struct PanelSizes {
    float outliner = 0.0f;   // 一覧の幅
    float inspector = 0.0f;  // 右の設定の幅
    float bottom = 0.0f;     // 下の区画の高さ
    bool operator==(const PanelSizes&) const = default;
};

// 大きさの決まり
struct LayoutRules {
    float top_bar = 0.0f;  // 上の帯の高さ
    float tools = 0.0f;    // 左の道具の列の幅
    PanelSizes initial, min, max;    // max.bottom は使わない (下の割合で決める)
    float bottom_max_ratio = 1.0f;   // 下の区画の上限 (窓の高さに対する割合)
    float bottom_anime = 0.0f;       // 作業「アニメ」の下の区画の初めの高さ
    float view_min_width = 0.0f;     // 視点の幅をこれより狭くしない (足りなければ一覧・右の設定を縮める)
    float main_min_height = 0.0f;    // 上の段 (道具・一覧・視点・右の設定) の高さ。足りなければ下の区画を min まで縮める
};

struct EditorLayout {
    PanelRect top_bar, tools, outliner, view, inspector, bottom;  // 出さない区画は幅か高さが 0
    // 幅が足りないので一覧を隠した。道具の列に開くボタンを出し、押したら視点の上に重ねて出す (場所は outliner_over)
    bool outliner_hidden = false;
    PanelRect outliner_over;
    PanelSizes limit;  // 境目のドラッグで今広げられる上限 (ほかの区画を縮めない)
};

// view_wide: 視点を広げている (一覧・右の設定・下の区画を隠す)
EditorLayout layout_editor(float width, float height, const PanelSizes& sizes, bool view_wide, const LayoutRules& rules);

// 上の帯: 真ん中の「作業の切り替え」の置き方。left・right: 左右のまとまりの幅、tabs・menu: 並べたとき・1 つのメニューにしたときの幅
struct TopBarLayout {
    bool as_menu = false;  // 並べると入らないので、1 つのメニューにまとめる
    float x = 0.0f;        // 左端
};
TopBarLayout layout_top_bar(float width, float left, float right, float tabs, float menu, float gap);

// 道具の列: ボタン 1 つの大きさ。高さに入りきらなければ、min まで小さくする。
// fixed: ボタンのほかに使う高さ (余白・まとまりの間)、gap: ボタンの間
float tool_button_size(float height, int count, float gap, float fixed, float size, float min);

// 追加メニューの格子を矢印で動く (M2-65)。sections: 見出しごとのマスの数 (見出しの始めで行を改める)、at: 今のマス (全体の番号)。
// 端から出るときは at のまま、出る側を返す (左 = 分類の列へ、下 = 「最近」の列へ)
enum class GridExit { None, Left, Up, Down };
struct GridStep {
    int at = 0;
    GridExit exit = GridExit::None;
};
GridStep step_in_grid(std::span<const int> sections, int columns, int at, int dx, int dy);

//---------------------------------------------------------------------
//	覚えておく区画の状態 (%APPDATA%\scene3d\editor_layout.json。シーンには入れない)
//---------------------------------------------------------------------
enum class Workspace { Layout, Material, Anime };  // 作業の切り替え: レイアウト・質感・アニメ
inline constexpr int kWorkspaceCount = 3;
enum class BottomTab { Timeline, Materials, Models };  // 下の区画のタブ
inline constexpr int kBottomTabCount = 3;

// 作業ごとに覚えるもの
struct WorkspacePanels {
    PanelSizes sizes;
    BottomTab tab = BottomTab::Timeline;
    ObjectTab object_tab = ObjectTab::Place;  // 右の設定で最後に選んだタブ (選んだ物に無ければ一番上を出す。shown_tab)
    bool operator==(const WorkspacePanels&) const = default;
};
struct EditorArrangement {
    Workspace workspace = Workspace::Layout;
    std::array<WorkspacePanels, kWorkspaceCount> spaces;
    bool view_wide = false;                // 視点を広げている
    std::map<std::string, bool> sections;  // 見出しの開閉 (名前 → 開いているか)。初めの状態と同じものは入れない
    std::vector<std::string> recent_adds;  // 追加メニューの「最近」 (新しい順。add_catalog.hpp の remember_added)
    bool operator==(const EditorArrangement&) const = default;

    WorkspacePanels& now() { return spaces[static_cast<std::size_t>(workspace)]; }
    const WorkspacePanels& now() const { return spaces[static_cast<std::size_t>(workspace)]; }
};

EditorArrangement initial_arrangement(const LayoutRules& rules);
std::string write_arrangement(const EditorArrangement& a);
// 壊れていれば初めの値。分からない項目・範囲の外の大きさは、その項目だけ初めの値・範囲の端にする
EditorArrangement read_arrangement(std::string_view text, const LayoutRules& rules);

}  // namespace scene3d
